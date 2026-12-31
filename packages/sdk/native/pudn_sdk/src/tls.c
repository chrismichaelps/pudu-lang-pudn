/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * One strategy per operating system. Each checks the server's certificate
 * against the system's own list and the host name that was asked for.
 */
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "pudn_net.h"
#include "pudn_player.h"
#include "pudn_sdk.h"
#include "tls.h"

enum { TLS_AGAIN = -1, TLS_FAILED = -2 };

typedef struct {
  const char *name;
  size_t at;
} symbol;

/* Fill a table of function pointers, or fail as a whole */
static int load(const char *const *files, size_t file_count, const symbol *symbols, size_t count, void *table) {
  void *library = NULL;

  for (size_t i = 0u; i < file_count && library == NULL; ++i) {
    library = dlopen(files[i], RTLD_LAZY | RTLD_LOCAL);
  }

  for (size_t i = 0u; library != NULL && i < count; ++i) {
    void *found = dlsym(library, symbols[i].name);

    if (found == NULL) {
      return 0;
    }

    memcpy((char *)table + symbols[i].at, &found, sizeof(found));
  }

  return library != NULL;
}

#ifdef __APPLE__

#define AGAIN_STATUS (-9803)
#define CLOSED_STATUS (-9805)
#define ABORTED_STATUS (-9806)
#define CLIENT_SIDE 1
#define STREAM_TYPE 0
#define VERSION_1_2 8

typedef int32_t (*mover)(const void *user, void *data, size_t *len);

static struct {
  void *(*create)(const void *allocator, int side, int type);
  int32_t (*set_io)(void *ctx, mover read, mover write);
  int32_t (*set_user)(void *ctx, const void *user);
  int32_t (*set_host)(void *ctx, const char *host, size_t len);
  int32_t (*set_oldest)(void *ctx, int version);
  int32_t (*shake)(void *ctx);
  int32_t (*read)(void *ctx, void *out, size_t cap, size_t *got);
  int32_t (*write)(void *ctx, const void *data, size_t len, size_t *sent);
  int32_t (*close)(void *ctx);
  void (*release)(const void *ref);
} g_api;

#define SYMBOL(field, name) { name, (size_t)((char *)&g_api.field - (char *)&g_api) }

static int load_api(void) {
  static const char *const FILES[] = { "/System/Library/Frameworks/Security.framework/Security" };
  const symbol symbols[] = {
    SYMBOL(create, "SSLCreateContext"), SYMBOL(set_io, "SSLSetIOFuncs"), SYMBOL(set_user, "SSLSetConnection"),
    SYMBOL(set_host, "SSLSetPeerDomainName"), SYMBOL(set_oldest, "SSLSetProtocolVersionMin"), SYMBOL(shake, "SSLHandshake"),
    SYMBOL(read, "SSLRead"), SYMBOL(write, "SSLWrite"), SYMBOL(close, "SSLClose"), SYMBOL(release, "CFRelease")
  };

  return load(FILES, 1u, symbols, sizeof(symbols) / sizeof(symbols[0]), &g_api);
}

struct sdk_tls {
  int fd;
  int flowing;                      /* The socket no longer waits */
  int queued;                       /* The system still holds bytes it took from us */
  void *ctx;
};

static int32_t move_in(const void *user, void *data, size_t *len) {
  int fd = ((const sdk_tls *)user)->fd;
  size_t want = *len;

  *len = 0u;

  while (*len < want) {
    ssize_t n = recv(fd, (char *)data + *len, want - *len, 0);

    if (n == 0) {
      return CLOSED_STATUS;
    }

    if (n < 0 && errno != EINTR) {
      return errno == EAGAIN ? AGAIN_STATUS : ABORTED_STATUS;
    }

    *len += n > 0 ? (size_t)n : 0u;
  }

  return 0;
}

static int32_t move_out(const void *user, void *data, size_t *len) {
  const sdk_tls *t = (const sdk_tls *)user;
  size_t want = *len;

  if (!t->flowing) {
    return pudn_net_send_all(t->fd, data, want) == PUDN_PLAYER_OK ? 0 : ABORTED_STATUS;
  }

  ssize_t n;

  do {
    n = send(t->fd, data, want, 0);
  } while (n < 0 && errno == EINTR);

  *len = n > 0 ? (size_t)n : 0u;

  return *len == want ? 0 : n >= 0 || errno == EAGAIN ? AGAIN_STATUS : ABORTED_STATUS;
}

static int begin(sdk_tls *t, const char *host) {
  t->ctx = g_api.create(NULL, CLIENT_SIDE, STREAM_TYPE);

  return t->ctx != NULL && g_api.set_io(t->ctx, move_in, move_out) == 0 && g_api.set_user(t->ctx, t) == 0 &&
         g_api.set_host(t->ctx, host, strlen(host)) == 0 && g_api.set_oldest(t->ctx, VERSION_1_2) == 0;
}

static ssize_t shake(sdk_tls *t) {
  int32_t rc = g_api.shake(t->ctx);

  return rc == 0 ? 1 : rc == AGAIN_STATUS ? TLS_AGAIN : TLS_FAILED;
}

static ssize_t read_some(sdk_tls *t, void *out, size_t cap) {
  size_t got = 0u;
  int32_t rc = g_api.read(t->ctx, out, cap, &got);

  return got > 0u ? (ssize_t)got : rc == AGAIN_STATUS ? TLS_AGAIN : rc == 0 || rc == CLOSED_STATUS ? 0 : TLS_FAILED;
}

static ssize_t write_some(sdk_tls *t, const void *data, size_t len) {
  size_t sent = 0u;
  int32_t rc = g_api.write(t->ctx, data, len, &sent);

  t->queued = t->flowing && rc == AGAIN_STATUS;

  return sent > 0u ? (ssize_t)sent : rc == AGAIN_STATUS ? TLS_AGAIN : TLS_FAILED;
}

static int holds_back(const sdk_tls *t) {
  return t->queued;
}

/* Send on what the system took but could not send yet */
static ssize_t flush(sdk_tls *t) {
  size_t sent = 0u;
  int32_t rc = g_api.write(t->ctx, NULL, 0u, &sent);

  t->queued = rc == AGAIN_STATUS;

  return rc == 0 ? 1 : t->queued ? TLS_AGAIN : TLS_FAILED;
}

static void end(sdk_tls *t) {
  if (t->ctx != NULL) {
    (void)g_api.close(t->ctx);
    g_api.release(t->ctx);
  }
}

#else

#define VERIFY_PEER 1
#define SET_HOST_NAME 55
#define SET_OLDEST 123
#define SET_MODE 33
#define MODE_PARTIAL_WRITE 1
#define VERSION_1_2 0x0303
#define WANT_READ 2
#define WANT_WRITE 3
#define ZERO_RETURN 6

static struct {
  const void *(*method)(void);
  void *(*ctx_new)(const void *method);
  int (*trust_system)(void *ctx);
  void (*set_verify)(void *ctx, int mode, void *callback);
  long (*ctx_ctrl)(void *ctx, int what, long number, void *value);
  void *(*create)(void *ctx);
  int (*set_fd)(void *ssl, int fd);
  long (*ctrl)(void *ssl, int what, long number, void *value);
  int (*set_host)(void *ssl, const char *host);
  int (*shake)(void *ssl);
  int (*read)(void *ssl, void *out, int cap);
  int (*write)(void *ssl, const void *data, int len);
  int (*error)(const void *ssl, int rc);
  void (*clear)(void);
  void (*release)(void *ssl);
} g_api;
static void *g_ctx;

#define SYMBOL(field, name) { name, (size_t)((char *)&g_api.field - (char *)&g_api) }

static int load_api(void) {
  static const char *const FILES[] = { "libssl.so.3", "libssl.so.1.1", "libssl.so" };
  const symbol symbols[] = {
    SYMBOL(method, "TLS_client_method"), SYMBOL(ctx_new, "SSL_CTX_new"), SYMBOL(trust_system, "SSL_CTX_set_default_verify_paths"),
    SYMBOL(set_verify, "SSL_CTX_set_verify"), SYMBOL(ctx_ctrl, "SSL_CTX_ctrl"), SYMBOL(create, "SSL_new"), SYMBOL(set_fd, "SSL_set_fd"),
    SYMBOL(ctrl, "SSL_ctrl"), SYMBOL(set_host, "SSL_set1_host"), SYMBOL(shake, "SSL_connect"), SYMBOL(read, "SSL_read"),
    SYMBOL(write, "SSL_write"), SYMBOL(error, "SSL_get_error"), SYMBOL(clear, "ERR_clear_error"), SYMBOL(release, "SSL_free")
  };

  if (!load(FILES, 3u, symbols, sizeof(symbols) / sizeof(symbols[0]), &g_api)) {
    return 0;
  }

  g_ctx = g_api.ctx_new(g_api.method());

  if (g_ctx == NULL || g_api.trust_system(g_ctx) != 1 || g_api.ctx_ctrl(g_ctx, SET_OLDEST, VERSION_1_2, NULL) != 1) {
    return 0;
  }

  g_api.set_verify(g_ctx, VERIFY_PEER, NULL);
  (void)g_api.ctx_ctrl(g_ctx, SET_MODE, MODE_PARTIAL_WRITE, NULL);

  return 1;
}

struct sdk_tls {
  int fd;
  int flowing;
  void *ssl;
};

static int begin(sdk_tls *t, const char *host) {
  char name[PUDN_NET_HOST_BYTES * 4u];
  sigset_t pipe;

  /* The library writes without a way to turn the signal off */
  sigemptyset(&pipe);
  sigaddset(&pipe, SIGPIPE);
  (void)pthread_sigmask(SIG_BLOCK, &pipe, NULL);

  size_t len = strnlen(host, sizeof(name));

  if (len >= sizeof(name)) {
    return 0;
  }

  memcpy(name, host, len);
  name[len] = '\0';
  t->ssl = g_api.create(g_ctx);

  return t->ssl != NULL && g_api.set_fd(t->ssl, t->fd) == 1 && g_api.set_host(t->ssl, name) == 1 &&
         g_api.ctrl(t->ssl, SET_HOST_NAME, 0, name) == 1;
}

static ssize_t outcome(sdk_tls *t, int rc) {
  if (rc > 0) {
    return rc;
  }

  int why = g_api.error(t->ssl, rc);

  return why == WANT_READ || why == WANT_WRITE ? TLS_AGAIN : why == ZERO_RETURN ? 0 : TLS_FAILED;
}

static ssize_t shake(sdk_tls *t) {
  g_api.clear();

  ssize_t rc = outcome(t, g_api.shake(t->ssl));

  return rc == 0 ? TLS_FAILED : rc;
}

static ssize_t read_some(sdk_tls *t, void *out, size_t cap) {
  g_api.clear();

  return outcome(t, g_api.read(t->ssl, out, cap < 65536u ? (int)cap : 65536));
}

static ssize_t write_some(sdk_tls *t, const void *data, size_t len) {
  g_api.clear();

  ssize_t rc = outcome(t, g_api.write(t->ssl, data, len < 65536u ? (int)len : 65536));

  return rc == 0 ? TLS_FAILED : rc;
}

static int holds_back(const sdk_tls *t) {
  (void)t;

  return 0;
}

static ssize_t flush(sdk_tls *t) {
  (void)t;

  return 1;
}

static void end(sdk_tls *t) {
  if (t->ssl != NULL) {
    g_api.release(t->ssl);
  }
}

#endif

static pthread_once_t g_once = PTHREAD_ONCE_INIT;
static int g_loaded;

static void load_once(void) {
  g_loaded = load_api();
}

int32_t sdk_tls_open(int fd, const char *host, sdk_tls **out) {
  *out = NULL;
  (void)pthread_once(&g_once, load_once);

  sdk_tls *t = g_loaded ? (sdk_tls *)calloc(1u, sizeof(*t)) : NULL;

  if (t == NULL) {
    return PUDN_SDK_ERR_NET;
  }

  t->fd = fd;

  ssize_t rc = begin(t, host) ? TLS_AGAIN : TLS_FAILED;

  while (rc == TLS_AGAIN && !pudn_net_is_expired()) {
    rc = shake(t);
  }

  if (rc <= 0) {
    sdk_tls_close(t);

    return PUDN_SDK_ERR_NET;
  }

  *out = t;

  return PUDN_SDK_OK;
}

/* Returns 0 at the end of the stream and less when it broke or took too long */
ssize_t sdk_tls_read(sdk_tls *t, void *out, size_t cap) {
  ssize_t rc = TLS_AGAIN;

  while (rc == TLS_AGAIN && !pudn_net_is_expired()) {
    rc = read_some(t, out, cap);
  }

  return rc;
}

int32_t sdk_tls_write(sdk_tls *t, const void *data, size_t len) {
  const char *p = (const char *)data;

  while (len > 0u && !pudn_net_is_expired()) {
    ssize_t rc = write_some(t, p, len);

    if (rc == TLS_FAILED) {
      return PUDN_SDK_ERR_NET;
    }

    p += rc > 0 ? rc : 0;
    len -= rc > 0 ? (size_t)rc : 0u;
  }

  return len == 0u ? PUDN_SDK_OK : PUDN_SDK_ERR_NET;
}

void sdk_tls_close(sdk_tls *t) {
  if (t != NULL) {
    end(t);
    free(t);
  }
}

#define CARRY_IDLE_MS 60000
#define CARRY_BUFFER_BYTES 65536u

typedef struct {
  uint8_t data[CARRY_BUFFER_BYTES];
  size_t at, end;
} held;

static int64_t clock_ms(void) {
  struct timespec now;

  clock_gettime(CLOCK_MONOTONIC, &now);

  return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

/* Each direction has its own buffer, so one that is stuck never stops the other */
static void carry(sdk_tls *t, int plain) {
  held *in = (held *)calloc(2u, sizeof(held));
  held *out = in != NULL ? in + 1 : NULL;
  int open = in != NULL;
  int64_t moved_at = clock_ms();

  while (open) {
    int moved = 0;

    if (in->at == in->end) {
      ssize_t n = read_some(t, in->data, sizeof(in->data));

      open = n > 0 || n == TLS_AGAIN;
      in->at = 0u;
      in->end = n > 0 ? (size_t)n : 0u;
    }

    if (open && in->at < in->end) {
      ssize_t n = send(plain, in->data + in->at, in->end - in->at, MSG_DONTWAIT | MSG_NOSIGNAL);

      open = n > 0 || (n < 0 && (errno == EAGAIN || errno == EINTR));
      in->at += n > 0 ? (size_t)n : 0u;
      moved |= n > 0;
    }

    if (open && out->at == out->end) {
      ssize_t n = recv(plain, out->data, sizeof(out->data), MSG_DONTWAIT);

      open = n > 0 || (n < 0 && (errno == EAGAIN || errno == EINTR));
      out->at = 0u;
      out->end = n > 0 ? (size_t)n : 0u;
    }

    if (open && holds_back(t)) {
      open = flush(t) != TLS_FAILED;
      moved |= !holds_back(t);
    }

    if (open && out->at < out->end && !holds_back(t)) {
      ssize_t n = write_some(t, out->data + out->at, out->end - out->at);

      open = n != TLS_FAILED;
      out->at += n > 0 ? (size_t)n : 0u;
      moved |= n > 0;
    }

    if (moved) {
      moved_at = clock_ms();
      continue;
    }

    if (open) {
      /* A side nothing is asked of is left out, or its hanging up would end every wait at once */
      short outer = (short)((in->at < in->end ? 0 : POLLIN) | (out->at < out->end || holds_back(t) ? POLLOUT : 0));
      short inner = (short)((out->at < out->end ? 0 : POLLIN) | (in->at < in->end ? POLLOUT : 0));
      struct pollfd fds[2] = { { outer != 0 ? t->fd : -1, outer, 0 }, { inner != 0 ? plain : -1, inner, 0 } };
      int64_t left = CARRY_IDLE_MS - (clock_ms() - moved_at);

      open = left > 0 && poll(fds, 2u, (int)left) > 0 && (fds[0].revents & (POLLERR | POLLNVAL)) == 0;
    }
  }

  free(in);
}

/* What sdk_tls_carry() runs between; both are closed when either ends */
void sdk_tls_carry(sdk_tls *t, int plain) {
  int flags = fcntl(t->fd, F_GETFL, 0);

  if (flags >= 0 && fcntl(t->fd, F_SETFL, flags | O_NONBLOCK) == 0) {
    t->flowing = 1;
    carry(t, plain);
  }
}

#ifdef __APPLE__

int32_t sdk_tls_identity_open(const char *certificate, const char *key, sdk_tls_identity **out) {
  (void)certificate;
  (void)key;
  *out = NULL;

  return PUDN_SDK_ERR_ARG;
}

void sdk_tls_identity_close(sdk_tls_identity *identity) {
  (void)identity;
}

int sdk_tls_identity_lasts(sdk_tls_identity *identity, int64_t *left) {
  (void)identity;
  *left = 0;

  return 0;
}

void sdk_tls_serve(sdk_tls_identity *identity, int fd, int (*open_plain)(void *user), void *user) {
  (void)identity;
  (void)fd;
  (void)open_plain;
  (void)user;
}

#else

#define PEM_FILE 1
#define RENEWAL_LOOK_SEC 5
#define SERVE_SHAKE_MS 5000

static struct {
  const void *(*method)(void);
  int (*use_certificate)(void *ctx, const char *file);
  int (*use_key)(void *ctx, const char *file, int type);
  int (*check_key)(const void *ctx);
  int (*accept)(void *ssl);
  void (*release)(void *ctx);
} g_server;
/* Only to tell when a certificate ends, so a relay works without them */
static struct {
  void *(*certificate)(const void *ctx);
  const void *(*ends)(const void *certificate);
  int (*between)(int *days, int *seconds, const void *from, const void *to);
} g_dates;
static pthread_once_t g_server_once = PTHREAD_ONCE_INIT;
static int g_server_loaded;
static int g_dates_loaded;

struct sdk_tls_identity {
  pthread_mutex_t lock;
  char *certificate;
  char *key;
  void *ctx;
  struct timespec changed;          /* When the certificate in use was written */
  time_t looked;
};

static void load_server(void) {
  static const char *const FILES[] = { "libssl.so.3", "libssl.so.1.1", "libssl.so" };
  const symbol symbols[] = {
    { "TLS_server_method", (size_t)((char *)&g_server.method - (char *)&g_server) },
    { "SSL_CTX_use_certificate_chain_file", (size_t)((char *)&g_server.use_certificate - (char *)&g_server) },
    { "SSL_CTX_use_PrivateKey_file", (size_t)((char *)&g_server.use_key - (char *)&g_server) },
    { "SSL_CTX_check_private_key", (size_t)((char *)&g_server.check_key - (char *)&g_server) },
    { "SSL_accept", (size_t)((char *)&g_server.accept - (char *)&g_server) },
    { "SSL_CTX_free", (size_t)((char *)&g_server.release - (char *)&g_server) }
  };

  (void)pthread_once(&g_once, load_once);

  static const char *const MORE[] = { "libcrypto.so.3", "libcrypto.so.1.1", "libcrypto.so" };
  const symbol of_context[] = { { "SSL_CTX_get0_certificate", (size_t)((char *)&g_dates.certificate - (char *)&g_dates) } };
  const symbol of_dates[] = {
    { "X509_get0_notAfter", (size_t)((char *)&g_dates.ends - (char *)&g_dates) },
    { "ASN1_TIME_diff", (size_t)((char *)&g_dates.between - (char *)&g_dates) }
  };

  g_dates_loaded = load(FILES, 3u, of_context, 1u, &g_dates) && load(MORE, 3u, of_dates, 2u, &g_dates);
  g_server_loaded = g_api.create != NULL && load(FILES, 3u, symbols, sizeof(symbols) / sizeof(symbols[0]), &g_server);
}

static void *read_identity(const sdk_tls_identity *identity) {
  void *ctx = g_api.ctx_new(g_server.method());

  if (ctx != NULL && g_api.ctx_ctrl(ctx, SET_OLDEST, VERSION_1_2, NULL) == 1 && g_server.use_certificate(ctx, identity->certificate) == 1 &&
      g_server.use_key(ctx, identity->key, PEM_FILE) == 1 && g_server.check_key(ctx) == 1) {
    (void)g_api.ctx_ctrl(ctx, SET_MODE, MODE_PARTIAL_WRITE, NULL);

    return ctx;
  }

  g_api.clear();

  if (ctx != NULL) {
    g_server.release(ctx);
  }

  return NULL;
}

/* A renewal that cannot be read yet, or is half written, leaves the old one in use */
static void renew(sdk_tls_identity *identity) {
  struct stat st;
  struct timespec now;

  clock_gettime(CLOCK_MONOTONIC, &now);

  if (identity->ctx != NULL && now.tv_sec - identity->looked < RENEWAL_LOOK_SEC) {
    return;
  }

  identity->looked = now.tv_sec;

  if (stat(identity->certificate, &st) != 0 ||
      (identity->ctx != NULL && st.st_mtim.tv_sec == identity->changed.tv_sec && st.st_mtim.tv_nsec == identity->changed.tv_nsec)) {
    return;
  }

  void *fresh = read_identity(identity);

  if (fresh != NULL) {
    if (identity->ctx != NULL) {
      g_server.release(identity->ctx);
    }

    identity->ctx = fresh;
    identity->changed = st.st_mtim;
  }
}

void sdk_tls_identity_close(sdk_tls_identity *identity) {
  if (identity != NULL) {
    if (identity->ctx != NULL) {
      g_server.release(identity->ctx);
    }

    pthread_mutex_destroy(&identity->lock);
    free(identity->certificate);
    free(identity->key);
    free(identity);
  }
}

int sdk_tls_identity_lasts(sdk_tls_identity *identity, int64_t *left) {
  int days = 0;
  int seconds = 0;

  pthread_mutex_lock(&identity->lock);
  renew(identity);

  const void *certificate = g_dates_loaded ? g_dates.certificate(identity->ctx) : NULL;
  int known = certificate != NULL && g_dates.between(&days, &seconds, NULL, g_dates.ends(certificate)) == 1;

  pthread_mutex_unlock(&identity->lock);
  *left = (int64_t)days * 86400 + seconds;

  return known;
}

/* certificate is a PEM file with the whole chain, key its private key */
int32_t sdk_tls_identity_open(const char *certificate, const char *key, sdk_tls_identity **out) {
  *out = NULL;
  (void)pthread_once(&g_server_once, load_server);

  sdk_tls_identity *identity = (sdk_tls_identity *)calloc(1u, sizeof(*identity));

  if (!g_server_loaded || identity == NULL) {
    free(identity);

    return identity == NULL ? PUDN_SDK_ERR_OOM : PUDN_SDK_ERR_NOT_FOUND;
  }

  pthread_mutex_init(&identity->lock, NULL);
  identity->certificate = strdup(certificate);
  identity->key = strdup(key);

  if (identity->certificate != NULL && identity->key != NULL) {
    renew(identity);
  }

  if (identity->ctx == NULL) {
    sdk_tls_identity_close(identity);

    return PUDN_SDK_ERR_IO;
  }

  *out = identity;

  return PUDN_SDK_OK;
}

static ssize_t accept_client(sdk_tls *t) {
  g_api.clear();

  ssize_t rc = outcome(t, g_server.accept(t->ssl));

  return rc == 0 ? TLS_FAILED : rc;
}

void sdk_tls_serve(sdk_tls_identity *identity, int fd, int (*open_plain)(void *user), void *user) {
  sdk_tls t = { fd, 1, NULL };
  sigset_t pipe;

  sigemptyset(&pipe);
  sigaddset(&pipe, SIGPIPE);
  (void)pthread_sigmask(SIG_BLOCK, &pipe, NULL);
  pthread_mutex_lock(&identity->lock);
  renew(identity);
  t.ssl = g_api.create(identity->ctx);
  pthread_mutex_unlock(&identity->lock);

  int flags = fcntl(fd, F_GETFL, 0);
  ssize_t rc = t.ssl != NULL && flags >= 0 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0 && g_api.set_fd(t.ssl, fd) == 1 ? TLS_AGAIN : TLS_FAILED;

  pudn_net_set_deadline(SERVE_SHAKE_MS, NULL, NULL);

  while (rc == TLS_AGAIN && !pudn_net_is_expired()) {
    struct pollfd ready = { fd, POLLIN, 0 };

    rc = poll(&ready, 1u, SERVE_SHAKE_MS) > 0 ? accept_client(&t) : TLS_FAILED;
  }

  pudn_net_set_deadline(0u, NULL, NULL);

  int plain = rc > 0 ? open_plain(user) : -1;

  if (plain >= 0) {
    carry(&t, plain);
    close(plain);
  }

  end(&t);
}

#endif
