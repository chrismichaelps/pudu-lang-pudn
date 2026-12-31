/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Production-grade C11 PUDN peer daemon with persistent X25519 + HKDF +
 * ChaCha20-Poly1305 AEAD sessions, adaptive LZ77 wire compression, live Peer
 * Exchange (PEX), disk-backed resume, and automatic failover on origin death.
 */
#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L
#include <arpa/inet.h>
#include <dirent.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include "pudn_format.h"
#include "pudn_http.h"
#include "pudn_net.h"
#include "options.h"

#define NODE_MAX_PEERS 16u
#define NODE_MAX_ACTIVE_CONNS 64u /* Bound concurrent threads against DoS (CWE-400) */
#define STREAM_MAX_HTTP_CONNS 32u /* Bound concurrent HTTP 206 streaming workers */
#define NODE_MAX_PATH 1024u
#define NODE_LAN_ANNOUNCE_SEC 5
#define NODE_LAN_STEP_MS 250
#define NODE_LAN_WAIT_MS (NODE_LAN_ANNOUNCE_SEC * 1000 + 1000)
#define NODE_DEFAULT_CAPS (PUDN_CAP_AEAD | PUDN_CAP_LZ77 | PUDN_CAP_PEX)

typedef struct {
  char host[PUDN_NET_HOST_BYTES];
  uint16_t port;
  int connected;
  pudn_secure_conn conn;
  uint32_t blocks_served;
  _Atomic uint32_t failures; /* Peers with the fewest are asked first */
  pthread_mutex_t io_lock;
} peer_endpoint;

typedef struct {
  char root[65];
  char (*digests)[65]; /* Its blocks in sorted order, NULL until first asked for; kept until exit */
  uint32_t count;
} offered_object;

typedef struct {
  char root[65];
  char address[96];
} known_peer;

typedef struct {
  char data_dir[NODE_MAX_PATH];
  char blocks_dir[NODE_MAX_PATH];
  char descs_dir[NODE_MAX_PATH];
  uint16_t self_port;
  int listen_fd;
  pthread_t accept_thread;
  volatile sig_atomic_t running;
  pthread_mutex_t pex_lock;
  known_peer known_peers[NODE_MAX_PEERS]; /* Named only to those who ask about the same object */
  uint32_t known_peer_count;
  uint32_t active_conns;
  uint32_t served_count;
  offered_object *roots; /* Objects whose descriptor is stored, guarded by pex_lock */
  uint32_t root_count;
  uint32_t root_cap;
} node_server_state;

typedef struct {
  node_server_state *srv;
  int cfd;
} conn_worker_args;

static volatile sig_atomic_t g_stop = 0;
static char g_wanted_root[65]; /* The one object this process fetches; set before the first dial */

static void handle_sigterm(int sig) {
  (void)sig;
  g_stop = 1;
}

static void finish_connection(node_server_state *srv, int cfd) {
  close(cfd);
  pthread_mutex_lock(&srv->pex_lock);

  if (srv->active_conns > 0u) {
    srv->active_conns--;
  }

  pthread_mutex_unlock(&srv->pex_lock);
}

static int ensure_dir(const char *path) {
  struct stat st;

  if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
    return PUDN_PLAYER_OK;
  }

  return mkdir(path, 0755) == 0 ? PUDN_PLAYER_OK : PUDN_PLAYER_ERR_IO;
}

/* A new file only its owner may write; whatever was left at path is replaced, never followed */
static FILE *create_file(const char *path) {
  (void)unlink(path);

  int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
  FILE *fp = fd >= 0 ? fdopen(fd, "wb") : NULL;

  if (fp == NULL && fd >= 0) {
    close(fd);
  }

  return fp;
}

static int sha256_hex_buf(const uint8_t *data, size_t len, char out_hex[65]) {
  return pudn_secure_sha256_hex(data, len, out_hex);
}

/* Reject any non-hex digest to prevent CWE-22 path traversal */
static int is_valid_digest_hex(const char *s, size_t len) {
  if (s == NULL || len != 64u) {
    return 0;
  }

  for (size_t i = 0u; i < 64u; ++i) {
    char c = s[i];
    int ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');

    if (!ok) {
      return 0;
    }
  }

  return 1;
}

static int block_path_for(const char *blocks_dir, const char digest_hex[65], char out_path[NODE_MAX_PATH]) {
  if (!is_valid_digest_hex(digest_hex, 64u)) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }

  int len = snprintf(out_path, NODE_MAX_PATH, "%s/%.64s.blk", blocks_dir, digest_hex);

  return len > 0 && (size_t)len < NODE_MAX_PATH ? PUDN_PLAYER_OK : PUDN_PLAYER_ERR_ARG; /* Never a shortened path */
}

static int has_verified_block_on_disk(const char *blocks_dir, const char digest_hex[65]) {
  char path[NODE_MAX_PATH];

  if (block_path_for(blocks_dir, digest_hex, path) != PUDN_PLAYER_OK) {
    return 0;
  }

  struct stat st;
  FILE *fp = fopen(path, "rb");

  if (fp == NULL) {
    return 0;
  }

  if (fstat(fileno(fp), &st) != 0 || !S_ISREG(st.st_mode)) {
    fclose(fp);

    return 0;
  }

  size_t len = (size_t)st.st_size;
  uint8_t *buf = len > 0u ? (uint8_t *)malloc(len) : NULL;

  if (len > 0u && (buf == NULL || fread(buf, 1u, len, fp) != len)) {
    free(buf);
    fclose(fp);

    return 0;
  }

  fclose(fp);

  char actual[65];
  int ok = sha256_hex_buf(buf, len, actual) == PUDN_PLAYER_OK && memcmp(actual, digest_hex, 64u) == 0;

  free(buf);

  return ok;
}

static int read_verified_block_from_disk(
  const char *blocks_dir,
  const char digest_hex[65],
  uint8_t *out_buf,
  size_t max_len,
  size_t *out_len
) {
  char path[NODE_MAX_PATH];

  if (block_path_for(blocks_dir, digest_hex, path) != PUDN_PLAYER_OK) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }

  FILE *fp = fopen(path, "rb");

  if (fp == NULL) {
    return PUDN_PLAYER_ERR_IO;
  }

  size_t rd = fread(out_buf, 1u, max_len, fp);
  int extra = fgetc(fp);

  fclose(fp);

  if (extra != EOF) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }

  char actual[65];

  if (sha256_hex_buf(out_buf, rd, actual) != PUDN_PLAYER_OK ||
      memcmp(actual, digest_hex, 64u) != 0) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }

  *out_len = rd;

  return PUDN_PLAYER_OK;
}

static int store_verified_block(
  const char *blocks_dir,
  const char digest_hex[65],
  const uint8_t *data,
  size_t len
) {
  char actual[65];

  if (sha256_hex_buf(data, len, actual) != PUDN_PLAYER_OK || memcmp(actual, digest_hex, 64u) != 0) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }

  char path[NODE_MAX_PATH];
  char tmp_path[NODE_MAX_PATH + 32];

  if (block_path_for(blocks_dir, digest_hex, path) != PUDN_PLAYER_OK) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }

  snprintf(tmp_path, sizeof(tmp_path), "%s.tmp.%ld", path, (long)getpid());

  FILE *fp = create_file(tmp_path);

  if (fp == NULL) {
    return PUDN_PLAYER_ERR_IO;
  }

  if (len > 0u && fwrite(data, 1u, len, fp) != len) {
    fclose(fp);
    (void)remove(tmp_path);

    return PUDN_PLAYER_ERR_IO;
  }

  if (fflush(fp) != 0 || fclose(fp) != 0) {
    (void)remove(tmp_path);

    return PUDN_PLAYER_ERR_IO;
  }

  /* Atomic POSIX rename prevents torn partial blocks on sudden power loss */
  if (rename(tmp_path, path) != 0) {
    (void)remove(tmp_path);

    return PUDN_PLAYER_ERR_IO;
  }

  return PUDN_PLAYER_OK;
}

static int desc_path_for(const char *descs_dir, const char root_hex[65], char out_path[NODE_MAX_PATH]) {
  if (!is_valid_digest_hex(root_hex, 64u)) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }

  int len = snprintf(out_path, NODE_MAX_PATH, "%s/%.64s.pudn", descs_dir, root_hex);

  return len > 0 && (size_t)len < NODE_MAX_PATH ? PUDN_PLAYER_OK : PUDN_PLAYER_ERR_ARG; /* Never a shortened path */
}

static int store_verified_descriptor(
  const char *descs_dir,
  const char root_hex[65],
  const char *meta_hex,
  const char *json,
  size_t len
) {
  if (pudn_verify_descriptor(json, len, root_hex, meta_hex) != PUDN_PLAYER_OK) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }

  char path[NODE_MAX_PATH];

  if (desc_path_for(descs_dir, root_hex, path) != PUDN_PLAYER_OK) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }

  return pudn_write_file_atomic(path, json, len, 0644u);
}

static int copy_descriptor_into_store(const char *src_pudn, const char *descs_dir) {
  char *json = NULL;
  size_t len = 0u;
  pudn_descriptor *desc = NULL;
  int rc = pudn_descriptor_load(src_pudn, &json, &len, &desc);

  if (rc == PUDN_PLAYER_OK) {
    rc = store_verified_descriptor(descs_dir, desc->merkle_root, NULL, json, len);
  }

  free(json);
  pudn_descriptor_free(desc);

  return rc;
}

/* Puts a finished descriptor where others look for it, whole, and forgets the private copy */
static int reveal_descriptor(const char *ready_path, const char *public_path) {
  char *json = NULL;
  size_t len = 0u;
  pudn_descriptor *desc = NULL;
  int rc = pudn_descriptor_load(ready_path, &json, &len, &desc);

  if (rc == PUDN_PLAYER_OK) {
    rc = pudn_write_file_atomic(public_path, json, len, 0644u);
  }

  free(json);
  pudn_descriptor_free(desc);
  (void)remove(ready_path);

  return rc;
}

static void register_pex_peer(node_server_state *srv, const char *root_hex, const char *addr_str) {
  if (addr_str == NULL || addr_str[0] == '\0') {
    return;
  }

  pthread_mutex_lock(&srv->pex_lock);

  for (uint32_t i = 0; i < srv->known_peer_count; ++i) {
    if (strcmp(srv->known_peers[i].address, addr_str) == 0 && strcmp(srv->known_peers[i].root, root_hex) == 0) {
      pthread_mutex_unlock(&srv->pex_lock);

      return;
    }
  }

  if (srv->known_peer_count < NODE_MAX_PEERS) {
    known_peer *p = &srv->known_peers[srv->known_peer_count++];

    snprintf(p->root, sizeof(p->root), "%s", root_hex);
    snprintf(p->address, sizeof(p->address), "%s", addr_str);
  }

  pthread_mutex_unlock(&srv->pex_lock);
}

static int32_t offer_root(node_server_state *srv, const char *root_hex) {
  int32_t rc = PUDN_PLAYER_OK;
  uint32_t i = 0u;

  pthread_mutex_lock(&srv->pex_lock);

  while (i < srv->root_count && strcmp(srv->roots[i].root, root_hex) != 0) {
    ++i;
  }

  if (i == srv->root_count && srv->root_count == srv->root_cap) {
    uint32_t cap = srv->root_cap == 0u ? 16u : srv->root_cap * 2u;
    offered_object *next = (offered_object *)realloc(srv->roots, (size_t)cap * sizeof(*next));

    rc = next != NULL ? PUDN_PLAYER_OK : PUDN_PLAYER_ERR_OOM;
    srv->roots = next != NULL ? next : srv->roots;
    srv->root_cap = next != NULL ? cap : srv->root_cap;
  }

  if (rc == PUDN_PLAYER_OK && i == srv->root_count) {
    offered_object *o = &srv->roots[srv->root_count++];

    memset(o, 0, sizeof(*o));
    snprintf(o->root, sizeof(o->root), "%s", root_hex);
  }

  pthread_mutex_unlock(&srv->pex_lock);

  return rc;
}

static int by_digest(const void *a, const void *b) {
  return memcmp(a, b, 64u);
}

/* The sorted digests of an offered object, or NULL while its descriptor is not stored */
static char (*digests_of(node_server_state *srv, const char *root_hex, uint32_t *count))[65] {
  char path[NODE_MAX_PATH];
  pudn_descriptor *desc = NULL;

  char (*mine)[65] = NULL;

  uint32_t i = 0u;

  pthread_mutex_lock(&srv->pex_lock);

  while (i < srv->root_count && strcmp(srv->roots[i].root, root_hex) != 0) {
    ++i;
  }

  char (*found)[65] = i < srv->root_count ? srv->roots[i].digests : NULL;
  *count = i < srv->root_count ? srv->roots[i].count : 0u;

  int listed = i < srv->root_count;

  pthread_mutex_unlock(&srv->pex_lock);

  if (found != NULL || !listed || desc_path_for(srv->descs_dir, root_hex, path) != PUDN_PLAYER_OK ||
      pudn_descriptor_load(path, NULL, NULL, &desc) != PUDN_PLAYER_OK) {
    return found;
  }

  if (desc->block_count > 0u && strcmp(desc->merkle_root, root_hex) == 0) {
    mine = malloc((size_t)desc->block_count * sizeof(*mine));
  }

  if (mine != NULL) {
    memcpy(mine, desc->digests, (size_t)desc->block_count * sizeof(*mine));
    qsort(mine, desc->block_count, sizeof(*mine), by_digest);
    pthread_mutex_lock(&srv->pex_lock);

    offered_object *o = &srv->roots[i]; /* Entries are only ever added, so the place still holds */

    if (o->digests == NULL) {
      o->digests = mine;
      o->count = desc->block_count;
      mine = NULL;
    }

    found = o->digests;
    *count = o->count;
    pthread_mutex_unlock(&srv->pex_lock);
    free(mine);
  }

  pudn_descriptor_free(desc);

  return found;
}

static int is_block_of(node_server_state *srv, const char *root_hex, const char *digest_hex) {
  uint32_t count = 0u;

  char (*digests)[65] = digests_of(srv, root_hex, &count);

  return digests != NULL && bsearch(digest_hex, digests, count, sizeof(*digests), by_digest) != NULL;
}

/* Objects kept from earlier runs stay available */
static void offer_stored_roots(node_server_state *srv) {
  DIR *dir = opendir(srv->descs_dir);

  for (struct dirent *e = dir != NULL ? readdir(dir) : NULL; e != NULL; e = readdir(dir)) {
    char root[65];

    if (is_valid_digest_hex(e->d_name, strcspn(e->d_name, "."))) {
      snprintf(root, sizeof(root), "%.64s", e->d_name);
      (void)offer_root(srv, root);
    }
  }

  if (dir != NULL) {
    closedir(dir);
  }
}

static int32_t offered_root(void *user, uint32_t index, char root_hex[65]) {
  node_server_state *srv = (node_server_state *)user;

  pthread_mutex_lock(&srv->pex_lock);

  int32_t found = index < srv->root_count;

  if (found) {
    memcpy(root_hex, srv->roots[index].root, 65u);
  }

  pthread_mutex_unlock(&srv->pex_lock);

  return found;
}

/*
 * NAME
 *      serve_encrypted_peer - handle one persistent AEAD peer session
 *
 * SYNOPSIS
 *      static void *serve_encrypted_peer(void *arg);
 *
 * DESCRIPTION
 *      Performs an X25519 + HKDF-SHA256 + ChaCha20-Poly1305 handshake and
 *      serves multiple pipelined REG, PEX, HAVE, and GETB frames over the
 *      same persistent TCP socket until BYE or EOF. Every answer is about the
 *      object the caller proved a link to, and no other one in the store.
 *
 * RETURN VALUE
 *      Always returns NULL after closing the peer socket.
 */
static void *serve_encrypted_peer(void *arg) {
  conn_worker_args *wa = (conn_worker_args *)arg;
  node_server_state *srv = wa->srv;
  int cfd = wa->cfd;

  free(wa);

  pudn_secure_conn sc;

  pudn_net_no_sigpipe(cfd);

  if (pudn_secure_handshake_server(cfd, NODE_DEFAULT_CAPS, offered_root, srv, &sc) != PUDN_PLAYER_OK) {
    finish_connection(srv, cfd);

    return NULL;
  }

  uint8_t payload[2048u];

  while (srv->running && !g_stop) {
    uint8_t mtype = 0u;
    size_t plen = 0u;

    if (pudn_secure_recv_frame(&sc, &mtype, payload, sizeof(payload) - 1u, &plen) != PUDN_PLAYER_OK) {
      break;
    }

    payload[plen] = '\0';

    if (mtype == PUDN_WIRE_BYE) {
      break;
    } else if (mtype == PUDN_WIRE_REG) {
      /* A peer may only register itself: its port, at the address we see */
      pudn_endpoint claimed, seen;

      if (pudn_endpoint_parse((const char *)payload, &claimed) == PUDN_PLAYER_OK &&
          pudn_net_address(cfd, 1, &seen) == PUDN_PLAYER_OK) {
        char text[PUDN_NET_ENDPOINT_BYTES];

        seen.port = claimed.port;
        pudn_endpoint_format(&seen, text);
        register_pex_peer(srv, sc.root_hex, text);
      }

      uint8_t ack = 1u;

      (void)pudn_secure_send_frame(&sc, PUDN_WIRE_REG, &ack, 1u);
    } else if (mtype == PUDN_WIRE_PEX) {
      char csv[1024];
      size_t w = 0u;

      csv[0] = '\0';

      pudn_endpoint asker, known;
      int seen_asker = pudn_net_address(cfd, 1, &asker) == PUDN_PLAYER_OK;

      pthread_mutex_lock(&srv->pex_lock);

      for (uint32_t i = 0; seen_asker && i < srv->known_peer_count && w + 100u < sizeof(csv); ++i) {
        const known_peer *p = &srv->known_peers[i];

        if (strcmp(p->root, sc.root_hex) == 0 && pudn_endpoint_parse(p->address, &known) == PUDN_PLAYER_OK &&
            pudn_net_may_share(asker.host, known.host)) {
          w += (size_t)snprintf(csv + w, sizeof(csv) - w, "%s%s", w == 0u ? "" : ",", p->address);
        }
      }

      pthread_mutex_unlock(&srv->pex_lock);
      (void)pudn_secure_send_frame(&sc, PUDN_WIRE_PEX, (const uint8_t *)csv, w);
    } else if (mtype == PUDN_WIRE_HAVE && is_valid_digest_hex((const char *)payload, plen)) {
      uint8_t flag = is_block_of(srv, sc.root_hex, (const char *)payload) && has_verified_block_on_disk(srv->blocks_dir, (const char *)payload) ? 1u : 0u;

      (void)pudn_secure_send_frame(&sc, PUDN_WIRE_HAVE, &flag, 1u);
    } else if (mtype == PUDN_WIRE_DESC && is_valid_digest_hex((const char *)payload, plen)) {
      char dpath[NODE_MAX_PATH];

      if (desc_path_for(srv->descs_dir, (const char *)payload, dpath) != PUDN_PLAYER_OK) {
        break;
      }

      FILE *dfp = strcmp((const char *)payload, sc.root_hex) == 0 ? fopen(dpath, "rb") : NULL;

      if (dfp == NULL) {
        (void)pudn_secure_send_frame(&sc, PUDN_WIRE_DESC, NULL, 0u);
      } else {
        uint8_t chunk[PUDN_DESC_CHUNK_BYTES + 1u];
        int sent_any = 0;

        if (fseek(dfp, 0, SEEK_END) == 0) {
          long dsz = ftell(dfp);

          if (dsz > 0 && (size_t)dsz <= PUDN_MAX_DESC_BYTES && fseek(dfp, 0, SEEK_SET) == 0) {
            size_t rem = (size_t)dsz;

            while (rem > 0u) {
              size_t take = (rem > PUDN_DESC_CHUNK_BYTES) ? PUDN_DESC_CHUNK_BYTES : rem;

              if (fread(chunk + 1u, 1u, take, dfp) != take) {
                break;
              }

              rem -= take;
              chunk[0] = (rem > 0u) ? 1u : 0u; /* more_flag */

              if (pudn_secure_send_frame(&sc, PUDN_WIRE_DESC, chunk, take + 1u) != PUDN_PLAYER_OK) {
                break;
              }

              sent_any = 1;
            }
          }
        }

        if (!sent_any) {
          (void)pudn_secure_send_frame(&sc, PUDN_WIRE_DESC, NULL, 0u);
        }

        fclose(dfp);
      }
    } else if (mtype == PUDN_WIRE_GETB && is_valid_digest_hex((const char *)payload, plen)) {
      char bpath[NODE_MAX_PATH];

      if (block_path_for(srv->blocks_dir, (const char *)payload, bpath) != PUDN_PLAYER_OK) {
        break;
      }

      FILE *fp = is_block_of(srv, sc.root_hex, (const char *)payload) ? fopen(bpath, "rb") : NULL;

      if (fp == NULL) {
        (void)pudn_secure_send_frame(&sc, PUDN_WIRE_BLOCK, NULL, 0u);
      } else {
        struct stat bst;
        size_t bsz = (fstat(fileno(fp), &bst) == 0 && bst.st_size > 0 &&
                      (size_t)bst.st_size <= PUDN_PLAYER_MAX_BLOCK_BYTES)
          ? (size_t)bst.st_size
          : 0u;
        uint8_t *dyn_buf = (bsz > 0u) ? (uint8_t *)malloc(bsz) : NULL;
        size_t rd = (dyn_buf != NULL) ? fread(dyn_buf, 1u, bsz, fp) : 0u;

        fclose(fp);

        if (dyn_buf != NULL && rd == bsz &&
            pudn_secure_send_frame(&sc, PUDN_WIRE_BLOCK, dyn_buf, rd) == PUDN_PLAYER_OK) {
          pthread_mutex_lock(&srv->pex_lock);
          srv->served_count++;
          pthread_mutex_unlock(&srv->pex_lock);
        } else {
          (void)pudn_secure_send_frame(&sc, PUDN_WIRE_BLOCK, NULL, 0u);
        }

        free(dyn_buf);
      }
    } else {
      /* Reject malformed or path-traversal commands immediately */
      break;
    }
  }

  finish_connection(srv, cfd);

  return NULL;
}

static void *node_accept_loop(void *arg) {
  node_server_state *srv = (node_server_state *)arg;

  while (srv->running && !g_stop) {
    int cfd = accept(srv->listen_fd, NULL, NULL);

    if (cfd < 0) {
      if (srv->running && !g_stop && pudn_accept_should_retry()) {
        usleep(10000);
        continue;
      }

      break;
    }

    pthread_mutex_lock(&srv->pex_lock);

    if (srv->active_conns >= NODE_MAX_ACTIVE_CONNS) {
      pthread_mutex_unlock(&srv->pex_lock);
      close(cfd);
      continue;
    }

    srv->active_conns++;
    pthread_mutex_unlock(&srv->pex_lock);

    conn_worker_args *wa = (conn_worker_args *)malloc(sizeof(conn_worker_args));

    if (wa == NULL) {
      pthread_mutex_lock(&srv->pex_lock);
      srv->active_conns--;
      pthread_mutex_unlock(&srv->pex_lock);
      close(cfd);
      continue;
    }

    wa->srv = srv;
    wa->cfd = cfd;

    pthread_t th;

    if (pthread_create(&th, NULL, serve_encrypted_peer, wa) == 0) {
      pthread_detach(th);
    } else {
      free(wa);
      pthread_mutex_lock(&srv->pex_lock);
      srv->active_conns--;
      pthread_mutex_unlock(&srv->pex_lock);
      close(cfd);
    }
  }

  return NULL;
}

static int32_t is_stopping(void *user) {
  (void)user;

  return g_stop != 0;
}

static int ensure_peer_connected(peer_endpoint *ep, uint16_t self_port) {
  if (ep->connected) {
    return PUDN_PLAYER_OK;
  }

  int fd = pudn_net_connect(ep->host, ep->port, PUDN_NET_CONNECT_TIMEOUT_MS);

  if (fd < 0) {
    return PUDN_PLAYER_ERR_NET;
  }

  if (pudn_secure_handshake_client(fd, NODE_DEFAULT_CAPS, g_wanted_root, &ep->conn) != PUDN_PLAYER_OK) {
    close(fd);

    return PUDN_PLAYER_ERR_INTEGRITY;
  }

  ep->connected = 1;

  /* Register our own listening address for live Peer Exchange (PEX) */
  if (self_port > 0u) {
    char self_addr[PUDN_NET_ENDPOINT_BYTES];
    pudn_endpoint self;

    if (pudn_net_address(fd, 0, &self) != PUDN_PLAYER_OK) {
      return PUDN_PLAYER_OK;
    }

    self.port = self_port;
    pudn_endpoint_format(&self, self_addr);

    size_t slen = strlen(self_addr);
    uint8_t ack_type = 0u, ack_buf[8];
    size_t ack_len = 0u;

    if (pudn_secure_send_frame(&ep->conn, PUDN_WIRE_REG, (const uint8_t *)self_addr, slen) == PUDN_PLAYER_OK) {
      pudn_net_set_deadline(pudn_net_wait_ms(sizeof(ack_buf)), is_stopping, NULL);
      (void)pudn_secure_recv_frame(&ep->conn, &ack_type, ack_buf, sizeof(ack_buf), &ack_len);
      pudn_net_set_deadline(0u, NULL, NULL);
    }
  }

  return PUDN_PLAYER_OK;
}

static void disconnect_peer(peer_endpoint *ep) {
  if (ep->connected) {
    close(ep->conn.fd);
    ep->connected = 0;
  }
}

static void add_unique_peer(
  peer_endpoint peers[NODE_MAX_PEERS],
  uint32_t *peer_count,
  const char *host,
  uint16_t port,
  uint16_t self_port
) {
  int own_port = port == self_port && (strcmp(host, PUDN_PLAYER_LOOPBACK_HOST) == 0 || strcmp(host, "localhost") == 0);

  if (port == 0u || own_port || *peer_count >= NODE_MAX_PEERS) {
    return;
  }

  for (uint32_t i = 0; i < *peer_count; ++i) {
    if (peers[i].port == port && strcmp(peers[i].host, host) == 0) {
      return;
    }
  }

  peer_endpoint *ep = &peers[(*peer_count)++];

  memset(ep, 0, sizeof(*ep));
  snprintf(ep->host, sizeof(ep->host), "%s", host);
  ep->port = port;
}

static void add_peer_list(
  peer_endpoint peers[NODE_MAX_PEERS],
  uint32_t *peer_count,
  const char *csv,
  const char *told_by, /* The peer that sent the list, or NULL when the user did */
  uint16_t self_port
) {
  while (csv != NULL && *csv != '\0') {
    char text[PUDN_NET_ENDPOINT_BYTES];
    pudn_endpoint ep;
    size_t len = strcspn(csv, ",");

    if (len < sizeof(text)) {
      memcpy(text, csv, len);
      text[len] = '\0';

      if (pudn_endpoint_parse(text, &ep) == PUDN_PLAYER_OK && (told_by == NULL || pudn_net_may_dial(told_by, ep.host))) {
        add_unique_peer(peers, peer_count, ep.host, ep.port, self_port);
      }
    }

    csv += len + (csv[len] == ',' ? 1u : 0u);
  }
}

/* Keep listening until somebody announces this very object */
static void discover_on_lan(
  peer_endpoint peers[NODE_MAX_PEERS],
  uint32_t *peer_count,
  const char *object_id,
  uint16_t self_port
) {
  char tag[65];
  int32_t mfd = pudn_lan_tag(object_id, tag) == PUDN_PLAYER_OK ? pudn_lan_open_listener(0u) : -1;

  for (int waited = 0; mfd >= 0 && waited < NODE_LAN_WAIT_MS && *peer_count == 0u && !g_stop; waited += NODE_LAN_STEP_MS) {
    pudn_lan_peer lp;

    if (pudn_lan_discover_once(mfd, NODE_LAN_STEP_MS, &lp) == PUDN_PLAYER_OK && strcmp(lp.tag, tag) == 0) {
      add_unique_peer(peers, peer_count, lp.host, lp.peer_port, self_port);
    }
  }

  if (mfd >= 0) {
    close(mfd);
  }
}

typedef enum { ASK_STORED, ASK_ABSENT, ASK_FAILED, ASK_POISONED } ask_result;

/*
 * NAME
 *      ask_peer - fetch one block from one peer and store it once verified
 *
 * DESCRIPTION
 *      A peer closes a connection that was quiet for a few seconds, so a failure
 *      on one we had open before earns a fresh connection. A peer that ran out
 *      the time limit is not asked again here.
 */
static ask_result ask_peer(
  peer_endpoint *ep,
  uint16_t self_port,
  const char *blocks_dir,
  const char digest_hex[65],
  uint8_t *buf,
  size_t cap,
  size_t *got
) {
  int reused, expired;

  do {
    uint8_t mtype = 0u;

    reused = ep->connected;

    if (ensure_peer_connected(ep, self_port) != PUDN_PLAYER_OK) {
      break;
    }

    pudn_net_set_deadline(pudn_net_wait_ms(cap), is_stopping, NULL);

    int32_t rc = pudn_secure_send_frame(&ep->conn, PUDN_WIRE_GETB, (const uint8_t *)digest_hex, 64u);

    if (rc == PUDN_PLAYER_OK) {
      rc = pudn_secure_recv_frame(&ep->conn, &mtype, buf, cap, got);
    }

    expired = pudn_net_is_expired();
    pudn_net_set_deadline(0u, NULL, NULL);

    if (rc == PUDN_PLAYER_OK && mtype == PUDN_WIRE_BLOCK) {
      if (*got == 0u) {
        return ASK_ABSENT; /* Healthy, but does not hold this block yet */
      }

      if (store_verified_block(blocks_dir, digest_hex, buf, *got) == PUDN_PLAYER_OK) {
        ep->blocks_served++;

        return ASK_STORED;
      }

      disconnect_peer(ep);
      atomic_fetch_add(&ep->failures, 1u);

      return ASK_POISONED;
    }

    disconnect_peer(ep);
  } while (reused && !expired);

  atomic_fetch_add(&ep->failures, 1u);

  return ASK_FAILED;
}

/* The untried peer that failed least, counting round from start; -1 when none is left */
static int32_t next_peer(peer_endpoint *peers, uint32_t count, uint32_t start, uint32_t tried) {
  int32_t best = -1;
  uint32_t least = 0u;

  for (uint32_t i = 0u; i < count; ++i) {
    uint32_t at = (start + i) % count;
    uint32_t failures = atomic_load(&peers[at].failures);

    if ((tried & (1u << at)) == 0u && (best < 0 || failures < least)) {
      best = (int32_t)at;
      least = failures;
    }
  }

  return best;
}

static void discover_via_pex(
  peer_endpoint peers[NODE_MAX_PEERS],
  uint32_t *peer_count,
  uint16_t self_port
) {
  uint32_t initial = *peer_count;

  for (uint32_t i = 0; i < initial; ++i) {
    if (ensure_peer_connected(&peers[i], self_port) != PUDN_PLAYER_OK) {
      continue;
    }

    if (pudn_secure_send_frame(&peers[i].conn, PUDN_WIRE_PEX, NULL, 0u) != PUDN_PLAYER_OK) {
      disconnect_peer(&peers[i]);
      continue;
    }

    uint8_t mtype = 0u;
    uint8_t csv_buf[1024];
    size_t clen = 0u;

    pudn_net_set_deadline(pudn_net_wait_ms(sizeof(csv_buf)), is_stopping, NULL);

    int32_t rc = pudn_secure_recv_frame(&peers[i].conn, &mtype, csv_buf, sizeof(csv_buf) - 1u, &clen);

    pudn_net_set_deadline(0u, NULL, NULL);

    if (rc != PUDN_PLAYER_OK) {
      disconnect_peer(&peers[i]);
      continue;
    }

    csv_buf[clen] = '\0';

    pudn_endpoint teller;

    if (mtype == PUDN_WIRE_PEX && clen > 0u && pudn_net_address(peers[i].conn.fd, 1, &teller) == PUDN_PLAYER_OK) {
      add_peer_list(peers, peer_count, (const char *)csv_buf, teller.host, self_port);
    }
  }
}

/*
 * NAME
 *      p2p_stream_state - demand-prioritized remote P2P streaming context
 *
 * DESCRIPTION
 *      Coordinates on-demand HTTP 206 block fetches with a background
 *      sliding-window prefetcher over a pool of persistent X25519+AEAD+LZ77
 *      peer connections. Each peer carries its own io_lock so distinct peers
 *      serve concurrent requests in parallel while keeping per-socket AEAD
 *      nonces strictly monotonic.
 */
typedef struct {
  node_server_state *srv;
  pudn_stream_ctx *stream;
  pudn_descriptor *desc;
  uint32_t block_count;
  uint32_t block_size;
  peer_endpoint peers[NODE_MAX_PEERS];
  uint32_t peer_count;
  pthread_mutex_t pool_lock;
  _Atomic uint32_t priority_cursor;
  _Atomic uint32_t demand_fetches;
  _Atomic uint32_t prefetch_fetches;
  _Atomic uint32_t disk_hits;
  _Atomic uint32_t failovers;
  _Atomic uint32_t bad_blocks_rejected;
  _Atomic uint32_t dup_avoided;
  _Atomic int running;
  _Atomic uint32_t http_active;
  uint8_t *in_flight;
  char out_path[NODE_MAX_PATH];
  int out_written;
} p2p_stream_state;

typedef struct {
  p2p_stream_state *st;
  int cfd;
} stream_http_worker_args;

static int try_claim_block(p2p_stream_state *st, uint32_t bidx, int is_demand) {
  pthread_mutex_lock(&st->pool_lock);

  if (st->in_flight[bidx] != 0u) {
    pthread_mutex_unlock(&st->pool_lock);

    if (!is_demand) {
      atomic_fetch_add(&st->dup_avoided, 1u);

      return 0;
    }

    /* Wait briefly for the in-flight prefetch of this urgent block to land */
    for (int w = 0; w < 200; ++w) {
      usleep(1000);
      pthread_mutex_lock(&st->pool_lock);

      int still_busy = (st->in_flight[bidx] != 0u);

      pthread_mutex_unlock(&st->pool_lock);

      if (!still_busy) {
        return 2; /* Re-check disk store before hitting the network */
      }
    }

    pthread_mutex_lock(&st->pool_lock);
  }

  st->in_flight[bidx] = 1u;
  pthread_mutex_unlock(&st->pool_lock);

  return 1;
}

static void release_block_claim(p2p_stream_state *st, uint32_t bidx) {
  pthread_mutex_lock(&st->pool_lock);
  st->in_flight[bidx] = 0u;
  pthread_mutex_unlock(&st->pool_lock);
}

static int32_t fetch_block_from_peers(
  p2p_stream_state *st,
  uint32_t block_index,
  const char digest_hex[65],
  uint8_t *out_buf,
  size_t max_len,
  size_t *out_len,
  int is_demand
) {
  if (read_verified_block_from_disk(st->srv->blocks_dir, digest_hex, out_buf, max_len, out_len) == PUDN_PLAYER_OK) {
    atomic_fetch_add(&st->disk_hits, 1u);
    (void)pudn_stream_mark_block_verified(st->stream, block_index);

    return PUDN_PLAYER_OK;
  }

  int claim = try_claim_block(st, block_index, is_demand);

  if (claim == 0) {
    return PUDN_PLAYER_ERR_NET; /* Background prefetcher skips already in-flight block */
  }

  if (claim == 2 && read_verified_block_from_disk(st->srv->blocks_dir, digest_hex, out_buf, max_len, out_len) == PUDN_PLAYER_OK) {
    atomic_fetch_add(&st->disk_hits, 1u);
    (void)pudn_stream_mark_block_verified(st->stream, block_index);

    return PUDN_PLAYER_OK;
  }

  uint32_t pcount = st->peer_count;

  if (pcount == 0u) {
    release_block_claim(st, block_index);

    return PUDN_PLAYER_ERR_NET;
  }

  uint32_t start_idx = block_index % pcount;

  uint32_t tried = 0u, busy = 0u;

  for (;;) {
    int32_t pidx = next_peer(st->peers, pcount, start_idx, tried | busy);
    int waits = pidx < 0;

    if (waits) {
      pidx = busy != 0u ? next_peer(st->peers, pcount, start_idx, ~busy) : -1;
    }

    if (pidx < 0) {
      break;
    }

    /* A peer answering somebody else may be the slow one, so it is waited for last */
    peer_endpoint *ep = &st->peers[pidx];

    if (waits) {
      pthread_mutex_lock(&ep->io_lock);
    } else if (pthread_mutex_trylock(&ep->io_lock) != 0) {
      busy |= 1u << pidx;
      continue;
    }

    busy = 0u;
    tried |= 1u << pidx;

    size_t got = 0u;
    ask_result result = ask_peer(ep, st->srv->self_port, st->srv->blocks_dir, digest_hex, out_buf, max_len, &got);

    pthread_mutex_unlock(&ep->io_lock);

    if (result == ASK_ABSENT) {
      continue;
    }

    if (result != ASK_STORED) {
      atomic_fetch_add(&st->failovers, 1u);

      if (result == ASK_POISONED) {
        atomic_fetch_add(&st->bad_blocks_rejected, 1u);

        if (pudn_player_dev_mode()) {
          fprintf(stderr, "[DEV][P2P] POISONED block=%u from %s:%u REJECTED (failover)\n",
                  block_index, ep->host, (unsigned)ep->port);
          fflush(stderr);
        }
      }

      continue;
    }

    release_block_claim(st, block_index);
    *out_len = got;

    if (is_demand) {
      atomic_fetch_add(&st->demand_fetches, 1u);

      if (pudn_player_dev_mode()) {
        fprintf(stderr, "[DEV][P2P] DEMAND block=%u/%u digest=%.12s bytes=%zu via %s:%u (SHA-256 OK)\n",
                block_index, st->block_count, digest_hex, got, ep->host, (unsigned)ep->port);
        fflush(stderr);
      }
    } else {
      uint32_t pf = atomic_fetch_add(&st->prefetch_fetches, 1u) + 1u;

      if (pudn_player_dev_mode() && (pf <= 4u || (pf % 50u) == 0u || block_index + 1u == st->block_count)) {
        fprintf(stderr, "[DEV][P2P] PREFETCH block=%u/%u (total_prefetched=%u) bytes=%zu via %s:%u (SHA-256 OK)\n",
                block_index, st->block_count, pf, got, ep->host, (unsigned)ep->port);
        fflush(stderr);
      }
    }

    (void)pudn_stream_mark_block_verified(st->stream, block_index);

    return PUDN_PLAYER_OK;
  }

  release_block_claim(st, block_index);

  return PUDN_PLAYER_ERR_NET;
}

static int32_t stream_demand_provider(
  void *user_ctx,
  uint32_t block_index,
  const char digest_hex[65],
  uint8_t *out_buf,
  size_t max_len,
  size_t *out_len
) {
  p2p_stream_state *st = (p2p_stream_state *)user_ctx;

  /* Redirect background prefetcher immediately ahead of the playhead/seek */
  atomic_store(&st->priority_cursor, block_index);

  if (pudn_player_dev_mode()) {
    fprintf(stderr, "[DEV][STREAM] Priority cursor redirected -> block=%u\n", block_index);
    fflush(stderr);
  }

  return fetch_block_from_peers(st, block_index, digest_hex, out_buf, max_len, out_len, 1);
}

static void *stream_http_worker(void *arg) {
  stream_http_worker_args *wa = (stream_http_worker_args *)arg;

  (void)pudn_http_serve_fd(wa->cfd, wa->st->stream);
  atomic_fetch_sub(&wa->st->http_active, 1u);
  free(wa);

  return NULL;
}

static int make_parent_dirs(char *path, size_t from) {
  for (char *p = path + from; (p = strchr(p, '/')) != NULL; ++p) {
    *p = '\0';

    int rc = ensure_dir(path);

    *p = '/';

    if (rc != PUDN_PLAYER_OK) {
      return rc;
    }
  }

  return PUDN_PLAYER_OK;
}

/* Copy [offset, offset + length) of the object out of the block store */
static int copy_from_store(const char *blocks_dir, const pudn_descriptor *desc, const pudn_bundle_file *file, FILE *ofp) {
  uint8_t *buf = (uint8_t *)malloc(desc->max_block_bytes > 0u ? desc->max_block_bytes : 1u);
  int rc = buf != NULL ? PUDN_PLAYER_OK : PUDN_PLAYER_ERR_OOM;
  uint64_t cursor = file->offset;
  uint64_t end = file->offset + file->length;

  while (rc == PUDN_PLAYER_OK && cursor < end) {
    uint32_t b = pudn_descriptor_block_at(desc, cursor);
    size_t rd = 0u;

    rc = read_verified_block_from_disk(blocks_dir, desc->digests[b], buf, desc->max_block_bytes, &rd);

    size_t skip = (size_t)(cursor - desc->offsets[b]);

    if (rc != PUDN_PLAYER_OK || rd <= skip) {
      rc = PUDN_PLAYER_ERR_IO;
      break;
    }

    size_t take = rd - skip;

    if ((uint64_t)take > end - cursor) {
      take = (size_t)(end - cursor);
    }

    rc = fwrite(buf + skip, 1u, take, ofp) == take ? PUDN_PLAYER_OK : PUDN_PLAYER_ERR_IO;
    cursor += take;
  }

  free(buf);

  return rc;
}

/* One file becomes out_path itself; a folder object becomes a folder there */
static int write_output(const char *blocks_dir, const pudn_descriptor *desc, const char *out_path) {
  int single = desc->file_count == 1u && strchr(desc->files[0].rel_path, '/') == NULL;

  for (uint32_t i = 0u; i < desc->file_count; ++i) {
    size_t cap = strlen(out_path) + strlen(desc->files[i].rel_path) + 40u;
    char *path = (char *)malloc(cap);
    char *tmp = (char *)malloc(cap);

    if (path == NULL || tmp == NULL) {
      free(path);
      free(tmp);

      return PUDN_PLAYER_ERR_OOM;
    }

    snprintf(path, cap, single ? "%s" : "%s/%s", out_path, desc->files[i].rel_path);
    snprintf(tmp, cap, "%s.tmp.%ld", path, (long)getpid());

    int rc = single ? PUDN_PLAYER_OK : make_parent_dirs(path, strlen(out_path));
    FILE *ofp = rc == PUDN_PLAYER_OK ? create_file(tmp) : NULL;

    rc = ofp != NULL ? copy_from_store(blocks_dir, desc, &desc->files[i], ofp) : PUDN_PLAYER_ERR_IO;

    if (ofp != NULL && fclose(ofp) != 0) {
      rc = PUDN_PLAYER_ERR_IO;
    }

    if (rc == PUDN_PLAYER_OK && rename(tmp, path) != 0) {
      rc = PUDN_PLAYER_ERR_IO;
    }

    if (rc != PUDN_PLAYER_OK) {
      (void)remove(tmp);
    }

    free(tmp);
    free(path);

    if (rc != PUDN_PLAYER_OK) {
      return rc;
    }
  }

  return PUDN_PLAYER_OK;
}

static void reconstruct_from_store(p2p_stream_state *st) {
  if (st->out_path[0] == '\0' || st->out_written) {
    return;
  }

  if (write_output(st->srv->blocks_dir, st->desc, st->out_path) == PUDN_PLAYER_OK) {
    st->out_written = 1;
    printf("[STREAM:%u] ALL %u/%u blocks verified; reconstructed %s\n",
           (unsigned)st->srv->self_port, st->block_count, st->block_count, st->out_path);
    fflush(stdout);
  }
}

static void *stream_prefetch_worker(void *arg) {
  p2p_stream_state *st = (p2p_stream_state *)arg;
  uint8_t *buf = (uint8_t *)malloc(st->block_size);

  if (buf == NULL) {
    return NULL;
  }

  while (atomic_load(&st->running) && !g_stop) {
    uint32_t cursor = atomic_load(&st->priority_cursor);

    if (cursor >= st->block_count) {
      cursor = 0u;
    }

    uint32_t found_missing = st->block_count;

    for (uint32_t off = 0u; off < st->block_count; ++off) {
      uint32_t idx = (cursor + off) % st->block_count;

      if (pudn_stream_is_block_verified(st->stream, idx) == 0) {
        found_missing = idx;
        break;
      }
    }

    if (found_missing >= st->block_count) {
      reconstruct_from_store(st);
      usleep(50000);
      continue;
    }

    size_t got = 0u;
    int32_t rc = fetch_block_from_peers(
      st,
      found_missing,
      st->desc->digests[found_missing],
      buf,
      st->block_size,
      &got,
      0
    );

    if (rc != PUDN_PLAYER_OK) {
      usleep(25000);
    }
  }

  free(buf);

  return NULL;
}

static int32_t fetch_and_verify_descriptor(
  peer_endpoint *peers,
  uint32_t peer_count,
  uint16_t self_port,
  const char *descs_dir,
  const pudn_parsed_uri *link,
  char out_pudn_path[NODE_MAX_PATH]
) {
  const char *expected_root = link->root_hex;

  if (desc_path_for(descs_dir, expected_root, out_pudn_path) != PUDN_PLAYER_OK) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }

  char *cached = NULL;
  size_t cached_len = 0u;
  pudn_descriptor *cached_desc = NULL;

  if (pudn_descriptor_load(out_pudn_path, &cached, &cached_len, &cached_desc) == PUDN_PLAYER_OK) {
    int ok = pudn_verify_descriptor(cached, cached_len, expected_root, link->meta_hex) == PUDN_PLAYER_OK;

    free(cached);
    pudn_descriptor_free(cached_desc);

    if (ok) {
      return PUDN_PLAYER_OK;
    }
  }

  uint8_t *chunk = (uint8_t *)malloc(PUDN_DESC_CHUNK_BYTES + 1u);

  if (chunk == NULL) {
    return PUDN_PLAYER_ERR_OOM;
  }

  for (uint32_t p = 0; p < peer_count; ++p) {
    peer_endpoint *ep = &peers[p];

    if (ensure_peer_connected(ep, self_port) != PUDN_PLAYER_OK) {
      continue;
    }

    if (pudn_secure_send_frame(&ep->conn, PUDN_WIRE_DESC, (const uint8_t *)expected_root, 64u) != PUDN_PLAYER_OK) {
      disconnect_peer(ep);
      continue;
    }

    char *acc = NULL;
    size_t acc_len = 0u;
    size_t acc_cap = 0u;
    int complete = 0;

    pudn_net_set_deadline(PUDN_DESC_WAIT_SEC * 1000u, is_stopping, NULL);

    for (;;) {
      uint8_t mtype = 0u;
      size_t got = 0u;

      if (pudn_secure_recv_frame(&ep->conn, &mtype, chunk, PUDN_DESC_CHUNK_BYTES + 1u, &got) != PUDN_PLAYER_OK ||
          mtype != PUDN_WIRE_DESC || got == 0u) {
        break;
      }

      uint8_t more = chunk[0];
      size_t body_len = got - 1u;

      if (acc_len + body_len > PUDN_MAX_DESC_BYTES || (more != 0u && body_len == 0u)) { /* An empty piece never ends */
        break;
      }

      if (acc_len + body_len + 1u > acc_cap) {
        size_t ncap = (acc_cap == 0u) ? 32768u : acc_cap * 2u;

        while (ncap < acc_len + body_len + 1u) {
          ncap *= 2u;
        }

        char *next = (char *)realloc(acc, ncap);

        if (next == NULL) {
          break;
        }

        acc = next;
        acc_cap = ncap;
      }

      memcpy(acc + acc_len, chunk + 1u, body_len);
      acc_len += body_len;
      acc[acc_len] = '\0';

      if (more == 0u) {
        complete = 1;
        break;
      }
    }

    pudn_net_set_deadline(0u, NULL, NULL);

    if (complete && acc != NULL) {
      if (store_verified_descriptor(descs_dir, expected_root, link->meta_hex, acc, acc_len) == PUDN_PLAYER_OK) {
        if (pudn_player_dev_mode()) {
          fprintf(stderr, "[DEV][URI] Fetched & Merkle-verified descriptor (%zu B) from %s:%u\n",
                  acc_len, ep->host, (unsigned)ep->port);
          fflush(stderr);
        }

        free(acc);
        free(chunk);

        return PUDN_PLAYER_OK;
      }

      if (pudn_player_dev_mode()) {
        fprintf(stderr, "[DEV][URI] REJECTED tampered/mismatched descriptor from %s:%u\n",
                ep->host, (unsigned)ep->port);
        fflush(stderr);
      }

      disconnect_peer(ep);
    } else {
      disconnect_peer(ep);
    }

    free(acc);
  }

  free(chunk);

  return PUDN_PLAYER_ERR_INTEGRITY;
}

typedef struct {
  const char *data_dir;
  const char *input_path;
  const char *pudn_path;
  const char *uri_arg;
  const char *peers_csv;
  const char *out_path;
  const char *sub_path;
  const char *advertise_host;
  uint16_t peer_port;
  uint16_t http_port;
  uint32_t max_blocks;
  uint32_t req_block_size;
  uint32_t step_ms;
  int announce;
  int hold_serve;
  int allow_lan;
  int dev_mode;
} node_options;

static const option_rule OPTIONS[] = {
  { "--data-dir", OPTION_TEXT, offsetof(node_options, data_dir) },
  { "--input", OPTION_TEXT, offsetof(node_options, input_path) },
  { "--pudn", OPTION_TEXT, offsetof(node_options, pudn_path) },
  { "--out-pudn", OPTION_TEXT, offsetof(node_options, pudn_path) },
  { "--uri", OPTION_TEXT, offsetof(node_options, uri_arg) },
  { "--peers", OPTION_TEXT, offsetof(node_options, peers_csv) },
  { "--out", OPTION_TEXT, offsetof(node_options, out_path) },
  { "--sub", OPTION_TEXT, offsetof(node_options, sub_path) },
  { "--advertise", OPTION_TEXT, offsetof(node_options, advertise_host) },
  { "--peer-port", OPTION_U16, offsetof(node_options, peer_port) },
  { "--http-port", OPTION_U16, offsetof(node_options, http_port) },
  { "--max-blocks", OPTION_U32, offsetof(node_options, max_blocks) },
  { "--block-size", OPTION_U32, offsetof(node_options, req_block_size) },
  { "--step-ms", OPTION_U32, offsetof(node_options, step_ms) },
  { "--announce", OPTION_FLAG, offsetof(node_options, announce) },
  { "--hold-serve", OPTION_FLAG, offsetof(node_options, hold_serve) },
  { "--lan", OPTION_FLAG, offsetof(node_options, allow_lan) },
  { "--dev", OPTION_FLAG, offsetof(node_options, dev_mode) }
};

static void stop_serving(node_server_state *srv) {
  srv->running = 0;
  shutdown(srv->listen_fd, SHUT_RDWR);
  close(srv->listen_fd);
  pthread_join(srv->accept_thread, NULL);
}

/* Publish a file or folder and serve it until stopped */
static int run_seed(node_server_state *srv, const node_options *o) {
  if (o->input_path == NULL) {
    return 1;
  }

  /* The descriptor stays private until its blocks can be served: whoever reads it may dial at once */
  char ready_path[NODE_MAX_PATH + 32];

  snprintf(ready_path, sizeof(ready_path), "%s/publishing.pudn", srv->data_dir);

  pudn_publish_result pub;

  if (pudn_publish_path(o->input_path, ready_path, o->req_block_size, &pub) != PUDN_PLAYER_OK) {
    fprintf(stderr, "[NODE:%u] Failed publishing %s\n", (unsigned)srv->self_port, o->input_path);

    return 1;
  }

  /* Reading back through the descriptor stores exactly the bytes it names */
  pudn_stream_ctx *source = pudn_stream_open_file(o->input_path, ready_path, 0u);
  uint8_t *buf = (uint8_t *)malloc(PUDN_PLAYER_MAX_BLOCK_BYTES);
  int stored = source != NULL && buf != NULL;
  uint32_t idx = 0u;

  for (; stored && idx < pub.block_count; ++idx) {
    char dhex[65];
    uint64_t offset = 0u;
    uint32_t length = 0u;
    size_t rd = 0u;

    stored = pudn_stream_block_digest_hex(source, idx, dhex) == PUDN_PLAYER_OK &&
             pudn_stream_block_span(source, idx, &offset, &length) == PUDN_PLAYER_OK &&
             pudn_stream_read_range(source, offset, length, buf, &rd) == PUDN_PLAYER_OK && rd == length &&
             store_verified_block(srv->blocks_dir, dhex, buf, rd) == PUDN_PLAYER_OK;
  }

  free(buf);
  pudn_stream_close(source);

  if (!stored || copy_descriptor_into_store(ready_path, srv->descs_dir) != PUDN_PLAYER_OK ||
      offer_root(srv, pub.merkle_root) != PUDN_PLAYER_OK ||
      reveal_descriptor(ready_path, o->pudn_path) != PUDN_PLAYER_OK) {
    fprintf(stderr, "[NODE:%u] Failed storing blocks of %s\n", (unsigned)srv->self_port, o->input_path);

    return 1;
  }

  if (o->announce) {
    (void)pudn_lan_announce(0u, pub.object_id, srv->self_port, 0u);
  }

  printf("[NODE:%u] SEEDING %u blocks (AEAD+X25519+PEX+LZ77+DESC) | object=%s\n",
         (unsigned)srv->self_port, idx, pub.object_id);
  printf("[NODE:%u] SHARE LINK: %s&peer=%s:%u\n",
         (unsigned)srv->self_port, pub.share_link, o->advertise_host, (unsigned)srv->self_port);
  fflush(stdout);

  for (uint32_t tick = 1u; !g_stop; ++tick) {
    usleep(100000);

    if (o->announce && tick % (NODE_LAN_ANNOUNCE_SEC * 10u) == 0u) {
      (void)pudn_lan_announce(0u, pub.object_id, srv->self_port, 0u);
    }
  }

  stop_serving(srv);
  printf("[NODE:%u] Stopped after serving %u encrypted block requests.\n", (unsigned)srv->self_port, srv->served_count);

  return 0;
}

/* Fetch an object, resuming what is on disk, and write it out */
static int run_sync(node_server_state *srv, const node_options *o) {
  peer_endpoint peers[NODE_MAX_PEERS];
  uint32_t peer_count = 0u;

  add_peer_list(peers, &peer_count, o->peers_csv, NULL, srv->self_port);

  char resolved_pudn[NODE_MAX_PATH];
  const char *active_pudn = o->pudn_path;

  if (o->uri_arg != NULL) {
    pudn_parsed_uri parsed;

    if (pudn_uri_parse(o->uri_arg, &parsed) != PUDN_PLAYER_OK) {
      fprintf(stderr, "[NODE:%u] Invalid or untrusted pudn:// URI: %s\n", (unsigned)srv->self_port, o->uri_arg);

      return 1;
    }

    snprintf(g_wanted_root, sizeof(g_wanted_root), "%s", parsed.root_hex);

    for (uint32_t i = 0u; i < parsed.peer_count; ++i) {
      add_peer_list(peers, &peer_count, parsed.peers[i], NULL, srv->self_port);
    }

    if (peer_count == 0u) {
      discover_on_lan(peers, &peer_count, parsed.object_id, srv->self_port);
    }

    if (peer_count == 0u ||
        fetch_and_verify_descriptor(peers, peer_count, srv->self_port, srv->descs_dir, &parsed, resolved_pudn) != PUDN_PLAYER_OK) {
      fprintf(stderr, "[NODE:%u] Failed resolving descriptor for URI root=%s\n", (unsigned)srv->self_port, parsed.root_hex);

      return 1;
    }

    active_pudn = resolved_pudn;
  }

  pudn_descriptor *desc = NULL;

  if (pudn_descriptor_load(active_pudn, NULL, NULL, &desc) != PUDN_PLAYER_OK) {
    fprintf(stderr, "[NODE:%u] Invalid descriptor: %s\n", (unsigned)srv->self_port, active_pudn);

    return 1;
  }

  uint32_t block_count = desc->block_count;

  snprintf(g_wanted_root, sizeof(g_wanted_root), "%s", desc->merkle_root);

  /* Synced peers serve the descriptor as well as the blocks */
  if (o->uri_arg == NULL) {
    (void)copy_descriptor_into_store(active_pudn, srv->descs_dir);
  }

  (void)offer_root(srv, desc->merkle_root);

  if (peer_count == 0u) {
    pudn_descriptor_free(desc);

    return 1;
  }

  /* The peers named so far know others */
  uint32_t before_pex = peer_count;

  discover_via_pex(peers, &peer_count, srv->self_port);

  if (peer_count > before_pex) {
    printf("[NODE:%u] PEX DISCOVERED %u additional peer(s) automatically!\n",
           (unsigned)srv->self_port, peer_count - before_pex);
    fflush(stdout);
  }

  uint32_t target = (o->max_blocks > 0u && o->max_blocks < block_count) ? o->max_blocks : block_count;
  uint32_t resumed = 0u, downloaded = 0u, failovers = 0u;
  size_t sync_bsz = desc->max_block_bytes > 0u ? desc->max_block_bytes : 1u;
  uint8_t *buf = (uint8_t *)malloc(sync_bsz);

  if (buf == NULL) {
    pudn_descriptor_free(desc);

    return 1;
  }

  /* Each block is asked of one peer after another until one sends it whole */
  for (uint32_t i = 0; i < target && !g_stop; ++i) {
    if (has_verified_block_on_disk(srv->blocks_dir, desc->digests[i])) {
      ++resumed;
      continue;
    }

    int fetched = 0;
    uint32_t tried = 0u;
    int32_t pidx;

    while (!fetched && (pidx = next_peer(peers, peer_count, i, tried)) >= 0) {
      size_t got = 0u;

      tried |= 1u << pidx;

      ask_result result = ask_peer(&peers[pidx], srv->self_port, srv->blocks_dir, desc->digests[i], buf, sync_bsz, &got);

      fetched = result == ASK_STORED;
      downloaded += fetched ? 1u : 0u;
      failovers += result == ASK_FAILED || result == ASK_POISONED ? 1u : 0u;
    }

    if (!fetched) {
      fprintf(stderr, "[NODE:%u] Failed fetching block %u from any peer.\n", (unsigned)srv->self_port, i);
      free(buf);
      pudn_descriptor_free(desc);

      return 1;
    }

    if (o->step_ms > 0) {
      usleep((useconds_t)o->step_ms * 1000u);
    }
  }

  printf("[NODE:%u] ENCRYPTED SYNC DONE: %u/%u (resumed=%u, fetched=%u, failovers=%u)",
         (unsigned)srv->self_port, target, block_count, resumed, downloaded, failovers);

  for (uint32_t p = 0; p < peer_count; ++p) {
    printf(" | %s:%u=%u", peers[p].host, (unsigned)peers[p].port, peers[p].blocks_served);
    disconnect_peer(&peers[p]);
  }

  printf("\n");
  fflush(stdout);

  /* A run that was told to stop early has nothing complete to write */
  if (target == block_count && o->out_path != NULL) {
    if (write_output(srv->blocks_dir, desc, o->out_path) != PUDN_PLAYER_OK) {
      fprintf(stderr, "[NODE:%u] Failed writing %s\n", (unsigned)srv->self_port, o->out_path);
      free(buf);
      pudn_descriptor_free(desc);

      return 1;
    }

    printf("[NODE:%u] RECONSTRUCTED verified output: %s\n", (unsigned)srv->self_port, o->out_path);
    fflush(stdout);
  }

  if (o->hold_serve) {
    while (!g_stop) {
      usleep(100000);
    }
  }

  stop_serving(srv);
  free(buf);
  pudn_descriptor_free(desc);

  return 0;
}

/* Play an object over local HTTP while its blocks arrive */
static int run_stream(node_server_state *srv, const node_options *o) {
  /* Workers that outlast the wait at the end still use it, so it is on the heap and then stays there */
  p2p_stream_state *st = (p2p_stream_state *)calloc(1u, sizeof(*st));

  if (st == NULL) {
    return 1;
  }

  st->srv = srv;
  pthread_mutex_init(&st->pool_lock, NULL);
  atomic_store(&st->priority_cursor, 0u);
  atomic_store(&st->running, 1);

  if (o->out_path != NULL) {
    snprintf(st->out_path, sizeof(st->out_path), "%s", o->out_path);
  }

  /* Bootstrap peer pool from --peers and/or &peer= hints in --uri */
  add_peer_list(st->peers, &st->peer_count, o->peers_csv, NULL, srv->self_port);

  char resolved_pudn[NODE_MAX_PATH];
  const char *active_pudn = o->pudn_path;

  if (o->uri_arg != NULL) {
    pudn_parsed_uri parsed;

    if (pudn_uri_parse(o->uri_arg, &parsed) != PUDN_PLAYER_OK) {
      fprintf(stderr, "[STREAM:%u] Invalid or untrusted pudn:// URI: %s\n", (unsigned)srv->self_port, o->uri_arg);

      return 1;
    }

    if (pudn_player_dev_mode()) {
      fprintf(stderr, "[DEV][URI] Parsed object=%s root=%.12s.. hints=%u\n",
              parsed.object_id, parsed.root_hex, parsed.peer_count);
      fflush(stderr);
    }

    snprintf(g_wanted_root, sizeof(g_wanted_root), "%s", parsed.root_hex);

    for (uint32_t i = 0u; i < parsed.peer_count; ++i) {
      add_peer_list(st->peers, &st->peer_count, parsed.peers[i], NULL, srv->self_port);
    }

    /* Fallback to LAN UDP multicast discovery when URI carries no reachable peers */
    if (st->peer_count == 0u) {
      discover_on_lan(st->peers, &st->peer_count, parsed.object_id, srv->self_port);
    }

    if (st->peer_count == 0u) {
      fprintf(stderr, "[STREAM:%u] No peers found for pudn:// URI (pass &peer=host:port or --peers).\n", (unsigned)srv->self_port);

      return 1;
    }

    if (fetch_and_verify_descriptor(st->peers, st->peer_count, srv->self_port, srv->descs_dir, &parsed, resolved_pudn) != PUDN_PLAYER_OK) {
      fprintf(stderr, "[STREAM:%u] Failed fetching or Merkle-verifying descriptor for root=%s\n", (unsigned)srv->self_port, parsed.root_hex);

      return 1;
    }

    active_pudn = resolved_pudn;
  }

  if (pudn_descriptor_load(active_pudn, NULL, NULL, &st->desc) != PUDN_PLAYER_OK) {
    fprintf(stderr, "[STREAM:%u] Failed loading descriptor: %s\n", (unsigned)srv->self_port, active_pudn);

    return 1;
  }

  st->block_count = st->desc->block_count;
  snprintf(g_wanted_root, sizeof(g_wanted_root), "%s", st->desc->merkle_root);

  if (o->uri_arg == NULL) {
    (void)copy_descriptor_into_store(active_pudn, srv->descs_dir);
  }

  (void)offer_root(srv, st->desc->merkle_root);
  st->in_flight = (uint8_t *)calloc(st->block_count, 1u);

  if (st->in_flight == NULL) {
    pudn_descriptor_free(st->desc);

    return 1;
  }

  st->stream = pudn_stream_open_descriptor(active_pudn, stream_demand_provider, st);

  if (st->stream == NULL) {
    free(st->in_flight);
    pudn_descriptor_free(st->desc);

    return 1;
  }

  pudn_stream_stats sstats;

  (void)pudn_stream_get_stats(st->stream, &sstats);
  st->block_size = st->desc->max_block_bytes > 0u ? st->desc->max_block_bytes : 1u;

  if (o->sub_path != NULL && pudn_stream_attach_subtitle_file(st->stream, o->sub_path) != PUDN_PLAYER_OK) {
    fprintf(stderr, "[STREAM:%u] Warning: failed attaching subtitle: %s\n", (unsigned)srv->self_port, o->sub_path);
  }

  for (uint32_t i = 0; i < st->peer_count; ++i) {
    pthread_mutex_init(&st->peers[i].io_lock, NULL);
  }

  if (st->peer_count == 0u) {
    fprintf(stderr, "[STREAM:%u] At least one --peers host:port is required.\n", (unsigned)srv->self_port);
    pudn_stream_close(st->stream);
    free(st->in_flight);
    pudn_descriptor_free(st->desc);

    return 1;
  }

  uint32_t before_pex = st->peer_count;

  discover_via_pex(st->peers, &st->peer_count, srv->self_port);

  for (uint32_t i = before_pex; i < st->peer_count; ++i) {
    pthread_mutex_init(&st->peers[i].io_lock, NULL);
  }

  if (st->peer_count > before_pex) {
    printf("[STREAM:%u] PEX DISCOVERED %u additional peer(s) automatically!\n",
           (unsigned)srv->self_port, st->peer_count - before_pex);
    fflush(stdout);
  }

  uint16_t bound_http = 0u;
  int32_t hfd = pudn_http_listen_addr(o->http_port, o->allow_lan, &bound_http);

  if (hfd < 0) {
    fprintf(stderr, "[STREAM:%u] Failed binding HTTP listener on port %u\n", (unsigned)srv->self_port, (unsigned)o->http_port);
    pudn_stream_close(st->stream);
    pudn_descriptor_free(st->desc);

    return 1;
  }

  pthread_t prefetch_thread;

  if (pthread_create(&prefetch_thread, NULL, stream_prefetch_worker, st) != 0) {
    close(hfd);
    pudn_stream_close(st->stream);
    pudn_descriptor_free(st->desc);

    return 1;
  }

  pudn_media_info minfo;

  (void)pudn_stream_get_media_info(st->stream, &minfo);

  const char *http_host = o->allow_lan ? PUDN_PLAYER_LAN_HOST : PUDN_PLAYER_LOOPBACK_HOST;

  printf("[STREAM:%u] LIVE P2P STREAMING on http://%s:%u/\n", (unsigned)srv->self_port, http_host, (unsigned)bound_http);
  printf("  Media      : %s (%s, %llu bytes, %u blocks, peers=%u)\n",
         minfo.filename, minfo.mime_type, (unsigned long long)sstats.total_bytes,
         st->block_count, st->peer_count);
  printf("  Stream URL : http://%s:%u%s%s\n", http_host, (unsigned)bound_http, PUDN_PLAYER_ROUTE_STREAM, minfo.filename);
  fflush(stdout);

  while (!g_stop) {
    struct timeval tv = { 0, 200000 };
    fd_set rfds;

    FD_ZERO(&rfds);
    FD_SET(hfd, &rfds);

    int sel = select(hfd + 1, &rfds, NULL, NULL, &tv);

    if (sel <= 0) {
      continue;
    }

    int cfd = accept(hfd, NULL, NULL);

    if (cfd < 0) {
      continue;
    }

    if (atomic_load(&st->http_active) >= STREAM_MAX_HTTP_CONNS) {
      close(cfd);
      continue;
    }

    stream_http_worker_args *wa = (stream_http_worker_args *)malloc(sizeof(*wa));

    if (wa == NULL) {
      close(cfd);
      continue;
    }

    wa->st = st;
    wa->cfd = cfd;
    atomic_fetch_add(&st->http_active, 1u);

    pthread_t wt;

    if (pthread_create(&wt, NULL, stream_http_worker, wa) == 0) {
      pthread_detach(wt);
    } else {
      atomic_fetch_sub(&st->http_active, 1u);
      close(cfd);
      free(wa);
    }
  }

  atomic_store(&st->running, 0);
  close(hfd);
  pthread_join(prefetch_thread, NULL);

  /* Wait briefly for any in-flight HTTP 206 workers to drain cleanly */
  for (int wait_i = 0; wait_i < 50 && atomic_load(&st->http_active) > 0u; ++wait_i) {
    usleep(20000);
  }

  printf("[STREAM:%u] Stopped (demand=%u, prefetch=%u, disk_hits=%u, dup_avoided=%u, failovers=%u, bad_rejected=%u)",
         (unsigned)srv->self_port,
         atomic_load(&st->demand_fetches),
         atomic_load(&st->prefetch_fetches),
         atomic_load(&st->disk_hits),
         atomic_load(&st->dup_avoided),
         atomic_load(&st->failovers),
         atomic_load(&st->bad_blocks_rejected));

  for (uint32_t i = 0; i < st->peer_count; ++i) {
    printf(" | %s:%u=%u", st->peers[i].host, (unsigned)st->peers[i].port, st->peers[i].blocks_served);
    disconnect_peer(&st->peers[i]);
    pthread_mutex_destroy(&st->peers[i].io_lock);
  }

  printf("\n");
  fflush(stdout);

  stop_serving(srv);

  if (atomic_load(&st->http_active) > 0u) {
    return 0;
  }

  pthread_mutex_destroy(&st->pool_lock);
  pudn_stream_close(st->stream);
  free(st->in_flight);
  pudn_descriptor_free(st->desc);
  free(st);

  return 0;
}

typedef struct {
  const char *name;
  int (*run)(node_server_state *srv, const node_options *o);
  const char *usage;
} node_mode;

static const node_mode MODES[] = {
  { "seed", run_seed, "--peer-port <port> --input <file> --out-pudn <file.pudn> [--block-size <bytes>] [--advertise <host>] [--lan] [--announce] [--dev]" },
  { "sync", run_sync, "--peer-port <port> (--pudn <file.pudn> | --uri <pudn://...>) [--peers <h:p[,h:p]>] --out <file> [--max-blocks N] [--hold-serve] [--step-ms MS] [--lan] [--dev]" },
  { "stream", run_stream, "--peer-port <port> (--pudn <file.pudn> | --uri <pudn://...>) [--peers <h:p[,h:p]>] --http-port <8765> [--out <file>] [--sub <subs.srt|vtt>] [--lan] [--dev]" }
};

static const node_mode *find_mode(const char *name) {
  for (size_t i = 0u; i < sizeof(MODES) / sizeof(MODES[0]); ++i) {
    if (strcmp(name, MODES[i].name) == 0) {
      return &MODES[i];
    }
  }

  return NULL;
}

/* Prepare the folders and start answering other peers */
static int start_serving(node_server_state *srv, const node_options *o) {
  memset(srv, 0, sizeof(*srv));
  pthread_mutex_init(&srv->pex_lock, NULL);
  snprintf(srv->data_dir, sizeof(srv->data_dir), "%s", o->data_dir);
  snprintf(srv->blocks_dir, sizeof(srv->blocks_dir), "%s/blocks", o->data_dir);
  snprintf(srv->descs_dir, sizeof(srv->descs_dir), "%s/descs", o->data_dir);

  if (ensure_dir(srv->data_dir) != PUDN_PLAYER_OK || ensure_dir(srv->blocks_dir) != PUDN_PLAYER_OK ||
      ensure_dir(srv->descs_dir) != PUDN_PLAYER_OK) {
    return 0;
  }

  offer_stored_roots(srv);
  srv->listen_fd = pudn_peer_listen_addr(o->peer_port, o->allow_lan, &srv->self_port);

  if (srv->listen_fd < 0) {
    return 0;
  }

  srv->running = 1;

  if (pthread_create(&srv->accept_thread, NULL, node_accept_loop, srv) != 0) {
    close(srv->listen_fd);

    return 0;
  }

  return 1;
}

int main(int argc, char **argv) {
  static node_server_state srv; /* Connection threads may outlast main */
  node_options o = {
    .advertise_host = PUDN_PLAYER_LOOPBACK_HOST, .peer_port = 7001u, .http_port = PUDN_PLAYER_DEFAULT_HTTP_PORT
  };

  signal(SIGINT, handle_sigterm);
  signal(SIGTERM, handle_sigterm);
  signal(SIGPIPE, SIG_IGN);

  const node_mode *mode = argc > 1 ? find_mode(argv[1]) : NULL;

  if (mode == NULL) {
    fprintf(stderr, "Usage:\n");

    for (size_t i = 0u; i < sizeof(MODES) / sizeof(MODES[0]); ++i) {
      fprintf(stderr, "  %s %s --data-dir <dir> %s\n", argv[0], MODES[i].name, MODES[i].usage);
    }

    return 1;
  }

  const char *bad = options_read(argc, argv, 2, OPTIONS, sizeof(OPTIONS) / sizeof(OPTIONS[0]), &o);

  if (bad != NULL) {
    fprintf(stderr, "Unknown option, or no usable value: %s\n", bad);

    return 1;
  }

  if (o.dev_mode) {
    pudn_player_set_dev_mode(1);
    fprintf(stderr, "[DEV] Backend dev logging enabled (mode=%s)\n", mode->name);
    fflush(stderr);
  }

  if (o.data_dir == NULL || (o.pudn_path == NULL && o.uri_arg == NULL)) {
    fprintf(stderr, "Missing required --data-dir or --pudn/--out-pudn/--uri.\n");

    return 1;
  }

  return start_serving(&srv, &o) ? mode->run(&srv, &o) : 1;
}
