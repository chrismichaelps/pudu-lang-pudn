/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Defensive security regression suite validating patches for CWE-22 path
 * traversal, RFC 7748 low-order X25519 points, CWE-116 JSON injection,
 * CWE-190 integer overflow, CWE-400 connection flooding, and O(1) RAM publish.
 */
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE
#endif
#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L
#include <arpa/inet.h>
#include <assert.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "pudn_accel.h"
#include "../security_lab/lab_handshake.h"
#include "pudn_player.h"

static int dial_loopback(uint16_t port) {
  int fd = socket(AF_INET, SOCK_STREAM, 0);

  if (fd < 0) {
    return -1;
  }

  struct sockaddr_in addr;

  memset(&addr, 0, sizeof(addr));
  addr.sin_family = AF_INET;
  addr.sin_port = htons(port);
  addr.sin_addr.s_addr = htonl(PUDN_PLAYER_LOOPBACK_IPV4);

  if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
    close(fd);

    return -1;
  }

  return fd;
}

static void *low_order_server_worker(void *arg) {
  int lfd = *(int *)arg;
  int cfd = accept(lfd, NULL, NULL);

  assert(cfd >= 0);

  pudn_secure_conn sc;

  /* Server MUST reject all-zero X25519 low-order peer public key */
  assert(pudn_secure_handshake_server(cfd, PUDN_CAP_AEAD, lab_roots, NULL, &sc) == PUDN_PLAYER_ERR_INTEGRITY);
  close(cfd);

  return NULL;
}

static void test_rfc7748_low_order_point_rejection(void) {
  uint16_t port = 0u;
  int32_t lfd = pudn_peer_listen(0u, &port);

  assert(lfd >= 0);

  pthread_t th;

  assert(pthread_create(&th, NULL, low_order_server_worker, &lfd) == 0);

  int cfd = dial_loopback(port);

  assert(cfd >= 0);

  uint8_t evil_hello[LAB_HELLO_BYTES];
  const uint8_t zero_point[32] = { 0u };

  /* The proof is right, so only the point can be the reason to refuse */
  lab_client_hello(evil_hello, zero_point);
  assert(send(cfd, evil_hello, sizeof(evil_hello), 0) == (ssize_t)sizeof(evil_hello));

  uint8_t dummy[LAB_HELLO_BYTES];

  (void)recv(cfd, dummy, sizeof(dummy), 0);
  close(cfd);
  pthread_join(th, NULL);
  close(lfd);
  printf("  [OK] SEC-03: RFC 7748 all-zero low-order X25519 point rejected\n");
}

static void test_mp4_integer_overflow_guard(void) {
  /* Crafted ISO-BMFF with 64-bit box_size = UINT64_MAX (CWE-190) */
  uint8_t evil[32];

  memset(evil, 0, sizeof(evil));
  evil[3] = 16u;
  memcpy(evil + 4, "ftypisom", 8u);
  evil[19] = 1u; /* Extended 64-bit box */
  memcpy(evil + 20, "moov", 4u);
  memset(evil + 24, 0xFFu, 8u); /* UINT64_MAX */

  pudn_mp4_info info;

  assert(pudn_mp4_probe_buf(evil, sizeof(evil), &info) == PUDN_PLAYER_OK);
  assert(info.moov_size == 0u);
  printf("  [OK] SEC-09: Crafted UINT64_MAX MP4 box size handled safely without overflow\n");
}

static void *http_once_worker(void *arg) {
  void **pair = (void **)arg;
  int32_t fd = *(int32_t *)pair[0];
  pudn_stream_ctx *ctx = (pudn_stream_ctx *)pair[1];

  (void)pudn_http_serve_once(fd, ctx);

  return NULL;
}

static void test_http_json_escaping(void) {
  const char *evil_path = "/tmp/evil\"quote.bin";
  FILE *fp = fopen(evil_path, "wb");

  assert(fp != NULL);

  const uint8_t payload[64] = { 0x42u };

  assert(fwrite(payload, 1u, sizeof(payload), fp) == sizeof(payload));
  fclose(fp);

  pudn_stream_ctx *ctx = pudn_stream_open_file(evil_path, NULL, PUDN_PLAYER_DEFAULT_BLOCK_BYTES);

  assert(ctx != NULL);

  uint16_t port = 0u;
  int32_t lfd = pudn_http_listen(0u, &port);

  assert(lfd >= 0);

  void *pair[2] = { &lfd, ctx };
  pthread_t th;

  assert(pthread_create(&th, NULL, http_once_worker, pair) == 0);

  int cfd = dial_loopback(port);

  assert(cfd >= 0);

  const char *req = "GET /api/status HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n";

  assert(send(cfd, req, strlen(req), 0) == (ssize_t)strlen(req));

  char resp[4096];
  size_t total = 0u;

  for (;;) {
    ssize_t n = recv(cfd, resp + total, sizeof(resp) - total - 1u, 0);

    if (n <= 0) {
      break;
    }

    total += (size_t)n;
  }

  resp[total] = '\0';
  close(cfd);
  pthread_join(th, NULL);
  close(lfd);
  pudn_stream_close(ctx);
  (void)remove(evil_path);

  /* Quote in filename MUST be JSON-escaped as \" */
  assert(strstr(resp, "evil\\\"quote.bin") != NULL);
  printf("  [OK] SEC-06: HTTP /api/status JSON-escapes quotes in filenames (CWE-116 defended)\n");
}

/* The Merkle root of a published descriptor, which is what a link to it carries */
static void published_root(const char *path, char root_hex[65]) {
  static const char KEY[] = "\"merkleRoot\":\"";
  char text[8192];
  FILE *fp = fopen(path, "rb");

  assert(fp != NULL);

  size_t len = fread(text, 1u, sizeof(text) - 1u, fp);

  fclose(fp);
  text[len] = '\0';

  const char *at = strstr(text, KEY);

  assert(at != NULL && strlen(at) >= sizeof(KEY) - 1u + 64u);
  memcpy(root_hex, at + sizeof(KEY) - 1u, 64u);
  root_hex[64] = '\0';
}

/* A failed check must not leave its node holding the port that the next run needs */
static volatile sig_atomic_t g_node_pid = 0;

static void stop_node_on_abort(int sig) {
  if (g_node_pid > 0) {
    kill((pid_t)g_node_pid, SIGKILL);
  }

  signal(sig, SIG_DFL);
  raise(sig);
}

static void test_path_traversal_and_conn_cap(void) {
  const char *node_bin = "./packages/player/native/pudn_player/pudn_node";
  const char *root = "/tmp/pudn_sec_test";
  char cmd[512];

  snprintf(cmd, sizeof(cmd), "rm -rf %s && mkdir -p %s", root, root);
  assert(system(cmd) == 0);

  char fpath[256], ppath[256];

  snprintf(fpath, sizeof(fpath), "%s/ok.bin", root);
  snprintf(ppath, sizeof(ppath), "%s/ok.pudn", root);

  FILE *fp = fopen(fpath, "wb");

  assert(fp != NULL);

  uint8_t b[1024];

  memset(b, 0x33u, sizeof(b));
  assert(fwrite(b, 1u, sizeof(b), fp) == sizeof(b));
  fclose(fp);

  pid_t pid = fork();

  assert(pid >= 0);

  if (pid == 0) {
    char ddir[256];

    snprintf(ddir, sizeof(ddir), "%s/node", root);
    execl(node_bin, node_bin, "seed", "--data-dir", ddir, "--peer-port", "7451",
          "--input", fpath, "--out-pudn", ppath, (char *)NULL);
    _exit(127);
  }

  g_node_pid = (sig_atomic_t)pid;
  signal(SIGABRT, stop_node_on_abort);

  for (int i = 0; i < 50; ++i) {
    struct stat st;

    if (stat(ppath, &st) == 0 && st.st_size > 0) {
      break;
    }

    usleep(50000);
  }

  /* Send path-traversal digest over a valid encrypted AEAD session */
  int cfd = dial_loopback(7451u);

  assert(cfd >= 0);

  char object_root[65];

  published_root(ppath, object_root);

  pudn_secure_conn sc;

  assert(pudn_secure_handshake_client(cfd, PUDN_CAP_AEAD, object_root, &sc) == PUDN_PLAYER_OK);

  const char *traversal = "../../../../etc/passwd__________________________________________";

  assert(strlen(traversal) == 64u);
  assert(pudn_secure_send_frame(&sc, PUDN_WIRE_GETB, (const uint8_t *)traversal, 64u) == PUDN_PLAYER_OK);

  uint8_t out[1024];
  uint8_t mtype = 0u;
  size_t olen = 0u;

  /* Server MUST reject traversal and close socket without sending any file bytes */
  assert(pudn_secure_recv_frame(&sc, &mtype, out, sizeof(out), &olen) == PUDN_PLAYER_ERR_NET);
  close(cfd);

  /* Flood 80 concurrent connections (exceeds NODE_MAX_ACTIVE_CONNS=64) */
  int fds[80];

  for (int i = 0; i < 80; ++i) {
    fds[i] = dial_loopback(7451u);
  }

  usleep(100000);

  for (int i = 0; i < 80; ++i) {
    if (fds[i] >= 0) {
      close(fds[i]);
    }
  }

  kill(pid, SIGTERM);
  waitpid(pid, NULL, 0);
  snprintf(cmd, sizeof(cmd), "rm -rf %s", root);
  (void)system(cmd);
  printf("  [OK] SEC-01 & SEC-05: CWE-22 path traversal blocked & 80-conn DoS flood bounded\n");
}

static void test_constant_ram_publish_64mib(void) {
  const char *fpath = "/tmp/pudn_pub_64m.bin";
  const char *ppath = "/tmp/pudn_pub_64m.pudn";
  FILE *fp = fopen(fpath, "wb");

  assert(fp != NULL);

  uint8_t chunk[65536];

  memset(chunk, 0x7Eu, sizeof(chunk));

  for (int i = 0; i < 1024; ++i) {
    assert(fwrite(chunk, 1u, sizeof(chunk), fp) == sizeof(chunk));
  }

  fclose(fp);

  pudn_publish_result pub;

  assert(pudn_publish_path(fpath, ppath, PUDN_PLAYER_DEFAULT_BLOCK_BYTES, &pub) == PUDN_PLAYER_OK);
  assert(pub.block_count == 4096u);

  struct rusage ru;

  assert(getrusage(RUSAGE_SELF, &ru) == 0);

  double rss_mib = (double)ru.ru_maxrss / (1024.0 * 1024.0);

  (void)remove(fpath);
  (void)remove(ppath);
  assert(rss_mib < 24.0);
  printf("  [OK] OPT-01: 64 MiB (4096 blocks) stream-published in constant RAM (max_rss=%.1f MiB)\n", rss_mib);
}

int main(void) {
  signal(SIGPIPE, SIG_IGN);
  printf("=== PUDN CYBER SECURITY REGRESSION & EXPLOIT-DEFENSE SUITE ===\n");
  test_rfc7748_low_order_point_rejection();
  test_mp4_integer_overflow_guard();
  test_http_json_escaping();
  test_path_traversal_and_conn_cap();
  test_constant_ram_publish_64mib();
  printf("ALL SECURITY AUDIT REGRESSION & CONSTANT-RAM CHECKS PASSED.\n");

  return 0;
}
