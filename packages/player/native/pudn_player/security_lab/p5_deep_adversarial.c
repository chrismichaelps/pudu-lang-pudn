/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * P5 Deep Adversarial, HTTP Hardening, Filesystem Trap & Side-Channel Suite
 * (P5-ADV-01..P5-ADV-05):
 * CVE-2012-2459 Merkle second-preimage & odd-leaf duplication immunity,
 * CVE-2011-3192 HTTP multi-range DoS / CL.TE smuggling / path traversal,
 * CWE-59 symlink escape / CWE-674 symlink loop / FIFO blocking defense,
 * TOCTOU mid-stream file truncation safety, and dudect-style Welch t-test
 * constant-time verification on pudn_accel_ct_equal.
 */
#define _POSIX_C_SOURCE 200809L
#include <arpa/inet.h>
#include <assert.h>
#include <math.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "pudn_accel.h"
#include "pudn_player.h"

#define DUDECT_SAMPLES 40000
#define DUDECT_MAX_ABS_T 10.0

static int dial_local_tcp(uint16_t port) {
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

static uint64_t now_ns(void) {
  struct timespec ts;

  clock_gettime(CLOCK_MONOTONIC, &ts);

  return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static void merkle_root_bytes(const char leaves[][65], int32_t count, uint8_t out[32]) {
  uint8_t *sa = (uint8_t *)(uintptr_t)pudn_accel_stage_a(count * 64);

  assert(sa != NULL);

  for (int32_t i = 0; i < count; ++i) {
    memcpy(sa + (size_t)i * 64u, leaves[i], 64u);
  }

  assert(pudn_accel_merkle_root_batch(count) == PUDN_RC_OK);
  assert(pudn_accel_output_len() == 32);

  for (int32_t i = 0; i < 32; ++i) {
    out[i] = (uint8_t)pudn_accel_output_byte(i);
  }
}

/*
 * NAME
 *     test_p5_adv_01_cve_2012_2459_merkle_immunity - P5-ADV-01
 *
 * DESCRIPTION
 *     Verifies that PUDN Merkle trees are immune to CVE-2012-2459 odd-leaf
 *     duplication collisions and leaf-vs-internal second-preimage confusion.
 */
static void test_p5_adv_01_cve_2012_2459_merkle_immunity(void) {
  char leaves4[4][65];

  assert(pudn_secure_sha256_hex((const uint8_t *)"alpha", 5u, leaves4[0]) == 0);
  assert(pudn_secure_sha256_hex((const uint8_t *)"bravo", 5u, leaves4[1]) == 0);
  assert(pudn_secure_sha256_hex((const uint8_t *)"charlie", 7u, leaves4[2]) == 0);
  memcpy(leaves4[3], leaves4[2], 65u); /* Duplicate trailing odd leaf */

  uint8_t root_odd3[32];
  uint8_t root_dup4[32];

  merkle_root_bytes(leaves4, 3, root_odd3);
  merkle_root_bytes(leaves4, 4, root_dup4);
  assert(memcmp(root_odd3, root_dup4, 32u) != 0);

  /* Domain separation: 2-leaf internal root != single leaf of that hex root */
  uint8_t root_pair[32];

  merkle_root_bytes(leaves4, 2, root_pair);

  static const char HEX[] = "0123456789abcdef";
  char forged_leaf[1][65];

  for (int i = 0; i < 32; ++i) {
    forged_leaf[0][i * 2] = HEX[(root_pair[i] >> 4) & 0x0Fu];
    forged_leaf[0][i * 2 + 1] = HEX[root_pair[i] & 0x0Fu];
  }

  forged_leaf[0][64] = '\0';

  uint8_t root_single[32];

  merkle_root_bytes(forged_leaf, 1, root_single);
  assert(memcmp(root_pair, root_single, 32u) != 0);

  printf("  [OK] P5-ADV-01: CVE-2012-2459 odd-leaf duplication & leaf/node domain separation verified\n");
}

/*
 * NAME
 *     test_p5_adv_02_http_range_dos_smuggling_traversal - P5-ADV-02
 *
 * DESCRIPTION
 *     Exercises pudn_http_serve_once against CVE-2011-3192 multi-range DoS,
 *     out-of-bounds ranges, CL.TE request smuggling, and URL path traversal.
 */
typedef struct {
  int32_t listen_fd;
  pudn_stream_ctx *ctx;
  int requests;
} http_worker_args;

static void *http_audit_server(void *arg) {
  http_worker_args *a = (http_worker_args *)arg;

  for (int i = 0; i < a->requests; ++i) {
    assert(pudn_http_serve_once(a->listen_fd, a->ctx) == PUDN_PLAYER_OK);
  }

  return NULL;
}

static void send_http_and_expect(uint16_t port, const char *raw_req, const char *expected_status) {
  int fd = dial_local_tcp(port);

  assert(fd >= 0);

  size_t rlen = strlen(raw_req);

  assert(send(fd, raw_req, rlen, 0) == (ssize_t)rlen);

  char resp[512];
  ssize_t n = recv(fd, resp, sizeof(resp) - 1u, 0);

  assert(n > 0);
  resp[n] = '\0';
  assert(strstr(resp, expected_status) != NULL);
  close(fd);
}

static void test_p5_adv_02_http_range_dos_smuggling_traversal(void) {
  const char *path = "/tmp/pudn_p5_http.bin";
  uint8_t data[4096];

  for (size_t i = 0u; i < sizeof(data); ++i) {
    data[i] = (uint8_t)(i & 0xFFu);
  }

  FILE *fp = fopen(path, "wb");

  assert(fp != NULL && fwrite(data, 1u, sizeof(data), fp) == sizeof(data));
  fclose(fp);

  pudn_stream_ctx *ctx = pudn_stream_open_file(path, NULL, PUDN_PLAYER_DEFAULT_BLOCK_BYTES);

  assert(ctx != NULL);

  uint16_t port = 0u;
  int32_t lfd = pudn_http_listen(0u, &port);

  assert(lfd >= 0);

  pthread_t th;
  http_worker_args wargs = { lfd, ctx, 6 };

  assert(pthread_create(&th, NULL, http_audit_server, &wargs) == 0);

  /* CVE-2011-3192 overlapping multi-range DoS -> 416 */
  send_http_and_expect(
    port,
    "GET /stream/pudn_p5_http.bin HTTP/1.1\r\nHost: localhost\r\nRange: bytes=0-5,0-5,0-5,0-5\r\n\r\n",
    "HTTP/1.1 416"
  );

  /* Out-of-bounds range -> 416 */
  send_http_and_expect(
    port,
    "GET /stream/pudn_p5_http.bin HTTP/1.1\r\nHost: localhost\r\nRange: bytes=999999-999999\r\n\r\n",
    "HTTP/1.1 416"
  );

  /* CL.TE HTTP Request Smuggling -> 400 */
  send_http_and_expect(
    port,
    "POST /api/signal/post HTTP/1.1\r\nHost: localhost\r\nTransfer-Encoding: chunked\r\nContent-Length: 4\r\n\r\n0\r\n\r\n",
    "HTTP/1.1 400"
  );

  /* URL path traversal -> 400 */
  send_http_and_expect(
    port,
    "GET /stream/../../etc/passwd HTTP/1.1\r\nHost: localhost\r\n\r\n",
    "HTTP/1.1 400"
  );

  /* Valid single byte range -> 206 */
  send_http_and_expect(
    port,
    "GET /stream/pudn_p5_http.bin HTTP/1.1\r\nHost: localhost\r\nRange: bytes=0-63\r\n\r\n",
    "HTTP/1.1 206"
  );

  /* A name the object does not contain -> 404, never some other file */
  send_http_and_expect(
    port,
    "GET /stream/other.bin HTTP/1.1\r\nHost: localhost\r\n\r\n",
    "HTTP/1.1 404"
  );

  pthread_join(th, NULL);
  close(lfd);
  pudn_stream_close(ctx);
  (void)remove(path);
  printf("  [OK] P5-ADV-02: HTTP CVE-2011-3192 multi-range (416), CL.TE smuggling (400), & traversal (400) defended\n");
}

/*
 * NAME
 *     test_p5_adv_03_symlink_loop_and_fifo_trap - P5-ADV-03
 *
 * DESCRIPTION
 *     Populates a bundle directory with a regular file, an escaping symlink,
 *     an infinite directory symlink loop, and a blocking FIFO, asserting that
 *     pudn_publish_path publishes only the regular file without hanging or escaping.
 */
static void test_p5_adv_03_symlink_loop_and_fifo_trap(void) {
  const char *dir = "/tmp/pudn_p5_trap_dir";
  const char *good = "/tmp/pudn_p5_trap_dir/good.bin";
  const char *esc = "/tmp/pudn_p5_trap_dir/escape_link";
  const char *loop = "/tmp/pudn_p5_trap_dir/loop_dir";
  const char *fifo = "/tmp/pudn_p5_trap_dir/blocker.fifo";
  const char *out_pudn = "/tmp/pudn_p5_trap.pudn";

  (void)unlink(good);
  (void)unlink(esc);
  (void)unlink(loop);
  (void)unlink(fifo);
  (void)rmdir(dir);
  (void)unlink(out_pudn);

  assert(mkdir(dir, 0755) == 0);

  FILE *fp = fopen(good, "wb");

  assert(fp != NULL);

  const char *msg = "legitimate-regular-file-payload";

  assert(fwrite(msg, 1u, strlen(msg), fp) == strlen(msg));
  fclose(fp);

  assert(symlink("/etc/hosts", esc) == 0);
  assert(symlink(".", loop) == 0);
  assert(mkfifo(fifo, 0600) == 0);

  pudn_publish_result res;

  assert(pudn_publish_path(dir, out_pudn, PUDN_PLAYER_DEFAULT_BLOCK_BYTES, &res) == PUDN_PLAYER_OK);
  assert(res.file_count == 1u);
  assert(res.total_bytes == strlen(msg));

  (void)unlink(good);
  (void)unlink(esc);
  (void)unlink(loop);
  (void)unlink(fifo);
  (void)rmdir(dir);
  (void)unlink(out_pudn);
  printf("  [OK] P5-ADV-03: Symlink escape, infinite loop, & blocking FIFO safely ignored (file_count=1)\n");
}

/*
 * NAME
 *     test_p5_adv_04_toctou_mid_stream_truncation - P5-ADV-04
 *
 * DESCRIPTION
 *     Opens a 64 KiB file, verifies block 0, truncates the backing file to 0
 *     bytes mid-stream, and asserts uncached block reads fail safely without
 *     SIGBUS or exposing unverified bytes.
 */
static void test_p5_adv_04_toctou_mid_stream_truncation(void) {
  const char *path = "/tmp/pudn_p5_toctou.bin";
  const size_t total = PUDN_PLAYER_DEFAULT_BLOCK_BYTES * 4u;
  uint8_t *buf = (uint8_t *)malloc(total);

  assert(buf != NULL);

  for (size_t i = 0u; i < total; ++i) {
    buf[i] = (uint8_t)((i * 53u) & 0xFFu);
  }

  FILE *fp = fopen(path, "wb");

  assert(fp != NULL && fwrite(buf, 1u, total, fp) == total);
  fclose(fp);
  free(buf);

  pudn_stream_ctx *ctx = pudn_stream_open_file(path, NULL, PUDN_PLAYER_DEFAULT_BLOCK_BYTES);

  assert(ctx != NULL);

  uint8_t out[1024];
  size_t got = 0u;

  assert(pudn_stream_read_range(ctx, 0u, sizeof(out), out, &got) == PUDN_PLAYER_OK);
  assert(got == sizeof(out));

  /* External process truncates backing file to 0 bytes mid-stream */
  assert(truncate(path, 0) == 0);

  /* Reading uncached block 3 MUST fail cleanly and never mark block 3 verified */
  int32_t rc = pudn_stream_read_range(
    ctx,
    (uint64_t)PUDN_PLAYER_DEFAULT_BLOCK_BYTES * 3u,
    sizeof(out),
    out,
    &got
  );

  assert(rc != PUDN_PLAYER_OK);
  assert(pudn_stream_is_block_verified(ctx, 3u) == 0);

  pudn_stream_close(ctx);
  (void)remove(path);
  printf("  [OK] P5-ADV-04: TOCTOU mid-stream truncation rejected safely (rc=%d, verified=0)\n", rc);
}

/*
 * NAME
 *     test_p5_adv_05_dudect_constant_time_welch_t - P5-ADV-05
 *
 * DESCRIPTION
 *     Performs a dudect-style Welch t-test across DUDECT_SAMPLES interleaved
 *     measurements of pudn_accel_ct_equal(32) comparing byte-0 mismatch vs.
 *     byte-31 mismatch to verify absence of early-exit timing side-channels.
 */
static void test_p5_adv_05_dudect_constant_time_welch_t(void) {
  uint8_t *sa = (uint8_t *)(uintptr_t)pudn_accel_stage_a(32);
  uint8_t *sb = (uint8_t *)(uintptr_t)pudn_accel_stage_b(32);

  assert(sa != NULL && sb != NULL);

  double mean[2] = { 0.0, 0.0 };
  double m2[2] = { 0.0, 0.0 };
  double count[2] = { 0.0, 0.0 };
  uint32_t rng = 0xD0DEC711u;

  for (int i = 0; i < DUDECT_SAMPLES; ++i) {
    rng = rng * 1664525u + 1013904223u;

    int cls = (int)((rng >> 31) & 1u);

    memset(sa, 0xA5, 32u);
    memset(sb, 0xA5, 32u);

    if (cls == 0) {
      sb[0] ^= 0xFFu;  /* Early-byte mismatch */
    } else {
      sb[31] ^= 0xFFu; /* Final-byte mismatch */
    }

    uint64_t t0 = now_ns();
    volatile int32_t eq = pudn_accel_ct_equal(32);
    uint64_t dt = now_ns() - t0;

    assert(eq == 0);

    /* Crop extreme OS preemption outliers (> 10 us) */
    if (dt > 10000ULL) {
      continue;
    }

    double x = (double)dt;

    count[cls] += 1.0;

    double delta = x - mean[cls];

    mean[cls] += delta / count[cls];

    double delta2 = x - mean[cls];

    m2[cls] += delta * delta2;
  }

  double var0 = m2[0] / (count[0] - 1.0);
  double var1 = m2[1] / (count[1] - 1.0);
  double denom = sqrt((var0 / count[0]) + (var1 / count[1]));
  double t_stat = (denom > 0.0) ? fabs((mean[0] - mean[1]) / denom) : 0.0;

  assert(t_stat < DUDECT_MAX_ABS_T);
  printf("  [OK] P5-ADV-05: dudect Welch t-test on ct_equal(32) passed (|t|=%.2f < %.1f, n=%d)\n",
         t_stat, DUDECT_MAX_ABS_T, DUDECT_SAMPLES);
}

int main(void) {
  signal(SIGPIPE, SIG_IGN);
  printf("=== P5 DEEP ADVERSARIAL, HTTP HARDENING & SIDE-CHANNEL SUITE ===\n");
  test_p5_adv_01_cve_2012_2459_merkle_immunity();
  test_p5_adv_02_http_range_dos_smuggling_traversal();
  test_p5_adv_03_symlink_loop_and_fifo_trap();
  test_p5_adv_04_toctou_mid_stream_truncation();
  test_p5_adv_05_dudect_constant_time_welch_t();
  printf("P5 DEEP ADVERSARIAL & SIDE-CHANNEL SUITE PASSED.\n");

  return 0;
}
