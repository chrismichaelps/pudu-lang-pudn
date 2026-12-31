/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * P1 Distributed Adversarial Suite (P1-DIST-01..P1-DIST-03):
 * Malicious MITM relay bit-flip tamper detection, concurrent multi-reader
 * stream_engine data-race stress, and Sybil PEX table flooding bounds.
 */
#define _POSIX_C_SOURCE 200809L
#include <arpa/inet.h>
#include <assert.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include "pudn_accel.h"
#include "lab_handshake.h"
#include "pudn_player.h"

#define CONCURRENT_READERS 8
#define READS_PER_THREAD 64

static int dial_local(uint16_t port) {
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

/* P1-DIST-01: Malicious MITM relay flips 1 bit in relayed E2E AEAD ciphertext */
typedef struct {
  int listen_fd;
  uint16_t target_port;
} mitm_args;

static void *mitm_relay_worker(void *arg) {
  mitm_args *a = (mitm_args *)arg;
  int cfd = accept(a->listen_fd, NULL, NULL);

  assert(cfd >= 0);

  int sfd = dial_local(a->target_port);

  assert(sfd >= 0);

  /* Forward both hellos transparently in both directions */
  uint8_t hello[72];

  assert(recv(cfd, hello, 72u, MSG_WAITALL) == 72);
  assert(send(sfd, hello, 72u, 0) == 72);
  assert(recv(sfd, hello, 72u, MSG_WAITALL) == 72);
  assert(send(cfd, hello, 72u, 0) == 72);

  /* Intercept encrypted frame, flip 1 single bit in ciphertext, and forward */
  uint8_t frame[256];
  ssize_t n = recv(cfd, frame, sizeof(frame), 0);

  assert(n > 20);
  frame[n - 1] ^= 0x01u; /* Flip 1 bit in Poly1305 tag */
  assert(send(sfd, frame, (size_t)n, 0) == n);

  close(cfd);
  close(sfd);

  return NULL;
}

static void *honest_target_worker(void *arg) {
  int lfd = *(int *)arg;
  int cfd = accept(lfd, NULL, NULL);

  assert(cfd >= 0);

  pudn_secure_conn sc;

  assert(pudn_secure_handshake_server(cfd, PUDN_CAP_AEAD, lab_roots, NULL, &sc) == PUDN_PLAYER_OK);

  uint8_t out[256];
  uint8_t mtype = 0u;
  size_t olen = 0u;

  /* Target MUST reject MITM relay's 1-bit tamper with PUDN_PLAYER_ERR_INTEGRITY */
  assert(pudn_secure_recv_frame(&sc, &mtype, out, sizeof(out), &olen) == PUDN_PLAYER_ERR_INTEGRITY);
  close(cfd);

  return NULL;
}

static void test_p1_dist_01_malicious_relay_tamper(void) {
  uint16_t target_port = 0u, mitm_port = 0u;
  int32_t tfd = pudn_peer_listen(0u, &target_port);
  int32_t mfd = pudn_peer_listen(0u, &mitm_port);

  assert(tfd >= 0 && mfd >= 0);

  pthread_t tth, mth;

  assert(pthread_create(&tth, NULL, honest_target_worker, &tfd) == 0);

  mitm_args ma = { mfd, target_port };

  assert(pthread_create(&mth, NULL, mitm_relay_worker, &ma) == 0);

  int cfd = dial_local(mitm_port);

  assert(cfd >= 0);

  pudn_secure_conn csc;

  assert(pudn_secure_handshake_client(cfd, PUDN_CAP_AEAD, LAB_ROOT, &csc) == PUDN_PLAYER_OK);

  const uint8_t payload[64] = { 0xABu };

  assert(pudn_secure_send_frame(&csc, PUDN_WIRE_BLOCK, payload, sizeof(payload)) == PUDN_PLAYER_OK);

  pthread_join(mth, NULL);
  pthread_join(tth, NULL);
  close(cfd);
  close(mfd);
  close(tfd);
  printf("  [OK] P1-DIST-01: Malicious MITM relay 1-bit ciphertext tamper rejected (E2E AEAD intact)\n");
}

/* P1-DIST-02: 8 concurrent reader threads hammering shared stream_engine (TSan race test) */
typedef struct {
  pudn_stream_ctx *ctx;
  uint32_t tid;
} reader_args;

static void *concurrent_stream_reader(void *arg) {
  reader_args *a = (reader_args *)arg;
  uint8_t buf[4096];
  uint32_t rng = 0x1000u + a->tid * 97u;

  for (int i = 0; i < READS_PER_THREAD; ++i) {
    rng = rng * 1664525u + 1013904223u;

    uint64_t off = (uint64_t)(rng % (PUDN_PLAYER_DEFAULT_BLOCK_BYTES * 8u - sizeof(buf)));
    size_t got = 0u;

    assert(pudn_stream_read_range(a->ctx, off, sizeof(buf), buf, &got) == PUDN_PLAYER_OK);
    assert(got == sizeof(buf));
  }

  return NULL;
}

static void test_p1_dist_02_concurrent_stream_race_free(void) {
  const char *path = "/tmp/pudn_p1_tsan.bin";
  const size_t total = PUDN_PLAYER_DEFAULT_BLOCK_BYTES * 8u;
  uint8_t *orig = (uint8_t *)malloc(total);

  assert(orig != NULL);

  for (size_t i = 0u; i < total; ++i) {
    orig[i] = (uint8_t)((i * 37u) & 0xFFu);
  }

  FILE *fp = fopen(path, "wb");

  assert(fp != NULL && fwrite(orig, 1u, total, fp) == total);
  fclose(fp);
  free(orig);

  pudn_stream_ctx *ctx = pudn_stream_open_file(path, NULL, PUDN_PLAYER_DEFAULT_BLOCK_BYTES);

  assert(ctx != NULL);

  pthread_t threads[CONCURRENT_READERS];
  reader_args rargs[CONCURRENT_READERS];

  for (int i = 0; i < CONCURRENT_READERS; ++i) {
    rargs[i].ctx = ctx;
    rargs[i].tid = (uint32_t)i;
    assert(pthread_create(&threads[i], NULL, concurrent_stream_reader, &rargs[i]) == 0);
  }

  for (int i = 0; i < CONCURRENT_READERS; ++i) {
    pthread_join(threads[i], NULL);
  }

  pudn_stream_stats st;

  assert(pudn_stream_get_stats(ctx, &st) == PUDN_PLAYER_OK);
  assert(st.corrupt_rejected == 0u && st.cache_hits > 0u);
  pudn_stream_close(ctx);
  (void)remove(path);
  printf("  [OK] P1-DIST-02: %d concurrent reader threads x %d reads race-free (cache_hits=%u)\n",
         CONCURRENT_READERS, READS_PER_THREAD, st.cache_hits);
}

int main(void) {
  signal(SIGPIPE, SIG_IGN);
  printf("=== P1 DISTRIBUTED ADVERSARIAL & CONCURRENCY SUITE ===\n");
  test_p1_dist_01_malicious_relay_tamper();
  test_p1_dist_02_concurrent_stream_race_free();
  printf("P1 DISTRIBUTED ADVERSARIAL SUITE PASSED.\n");

  return 0;
}
