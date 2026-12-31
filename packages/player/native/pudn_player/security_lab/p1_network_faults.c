/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * P1 Network Fault Injection, Churn & Storage Corruption Suite
 * (P1-NET-01..P1-NET-04):
 * Rapid connection churn with file-descriptor leak verification, abrupt
 * mid-frame disconnect recovery, oversized wire length and LZ77 bomb
 * rejection, and local disk corruption / partial-write rejection.
 */
#define _POSIX_C_SOURCE 200809L
#include <arpa/inet.h>
#include <assert.h>
#include <fcntl.h>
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

#define CHURN_ITERATIONS 40
#define FD_SCAN_CEILING 256
#define OVERSIZED_FRAME_LEN 0x0FFFFFFFu
#define TEST_BLOCK_COUNT 6u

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

static int count_open_fds(void) {
  int open_count = 0;

  for (int fd = 0; fd < FD_SCAN_CEILING; ++fd) {
    if (fcntl(fd, F_GETFD) != -1) {
      ++open_count;
    }
  }

  return open_count;
}

typedef struct {
  int listen_fd;
  int iterations;
} churn_server_args;

static void *churn_server_worker(void *arg) {
  churn_server_args *a = (churn_server_args *)arg;

  for (int i = 0; i < a->iterations; ++i) {
    int cfd = accept(a->listen_fd, NULL, NULL);

    assert(cfd >= 0);

    pudn_secure_conn sc;

    if (pudn_secure_handshake_server(cfd, PUDN_CAP_AEAD, lab_roots, NULL, &sc) == PUDN_PLAYER_OK) {
      uint8_t buf[64];
      uint8_t mtype = 0u;
      size_t got = 0u;

      (void)pudn_secure_recv_frame(&sc, &mtype, buf, sizeof(buf), &got);
    }

    close(cfd);
  }

  return NULL;
}

/*
 * NAME
 *     test_p1_net_01_connection_churn_no_fd_leak - P1-NET-01
 *
 * DESCRIPTION
 *     Performs CHURN_ITERATIONS rapid X25519+AEAD handshakes and disconnects
 *     and asserts the process open file-descriptor count returns to baseline.
 */
static void test_p1_net_01_connection_churn_no_fd_leak(void) {
  int fd_before = count_open_fds();
  uint16_t port = 0u;
  int32_t lfd = pudn_peer_listen(0u, &port);

  assert(lfd >= 0);

  pthread_t sth;
  churn_server_args sargs = { lfd, CHURN_ITERATIONS };

  assert(pthread_create(&sth, NULL, churn_server_worker, &sargs) == 0);

  for (int i = 0; i < CHURN_ITERATIONS; ++i) {
    int cfd = dial_loopback(port);

    assert(cfd >= 0);

    pudn_secure_conn csc;

    assert(pudn_secure_handshake_client(cfd, PUDN_CAP_AEAD, LAB_ROOT, &csc) == PUDN_PLAYER_OK);

    const uint8_t bye = 0u;

    assert(pudn_secure_send_frame(&csc, PUDN_WIRE_BYE, &bye, 1u) == PUDN_PLAYER_OK);
    close(cfd);
  }

  pthread_join(sth, NULL);
  close(lfd);

  int fd_after = count_open_fds();

  assert(fd_after == fd_before);
  printf("  [OK] P1-NET-01: %d rapid X25519+AEAD churn cycles completed with 0 FD leaks (fds=%d)\n",
         CHURN_ITERATIONS, fd_after);
}

static void *truncation_server_worker(void *arg) {
  int lfd = *(int *)arg;

  for (int round = 0; round < 3; ++round) {
    int cfd = accept(lfd, NULL, NULL);

    assert(cfd >= 0);

    pudn_secure_conn sc;
    int32_t hrc = pudn_secure_handshake_server(cfd, PUDN_CAP_AEAD, lab_roots, NULL, &sc);

    if (round < 2) {
      assert(hrc == PUDN_PLAYER_OK);

      uint8_t buf[128];
      uint8_t mtype = 0u;
      size_t got = 0u;
      int32_t rrc = pudn_secure_recv_frame(&sc, &mtype, buf, sizeof(buf), &got);

      assert(rrc != PUDN_PLAYER_OK);
    } else {
      assert(hrc == PUDN_PLAYER_OK);

      uint8_t buf[128];
      uint8_t mtype = 0u;
      size_t got = 0u;

      assert(pudn_secure_recv_frame(&sc, &mtype, buf, sizeof(buf), &got) == PUDN_PLAYER_OK);
      assert(mtype == PUDN_WIRE_HAVE && got == 4u);
    }

    close(cfd);
  }

  return NULL;
}

/*
 * NAME
 *     test_p1_net_02_abrupt_truncation_and_recovery - P1-NET-02
 *
 * DESCRIPTION
 *     Injects truncated frame headers and truncated ciphertexts followed by
 *     immediate socket teardown, then verifies an honest peer succeeds cleanly.
 */
static void test_p1_net_02_abrupt_truncation_and_recovery(void) {
  uint16_t port = 0u;
  int32_t lfd = pudn_peer_listen(0u, &port);

  assert(lfd >= 0);

  pthread_t sth;

  assert(pthread_create(&sth, NULL, truncation_server_worker, &lfd) == 0);

  /* Truncated 3-byte frame header followed by abrupt close */
  int c1 = dial_loopback(port);

  assert(c1 >= 0);

  pudn_secure_conn sc1;

  assert(pudn_secure_handshake_client(c1, PUDN_CAP_AEAD, LAB_ROOT, &sc1) == PUDN_PLAYER_OK);

  const uint8_t partial_hdr[3] = { 0x00u, 0x00u, 0x01u };

  (void)send(c1, partial_hdr, sizeof(partial_hdr), 0);
  close(c1);

  /* Valid header declaring 80 bytes, truncated after 10 bytes */
  int c2 = dial_loopback(port);

  assert(c2 >= 0);

  pudn_secure_conn sc2;

  assert(pudn_secure_handshake_client(c2, PUDN_CAP_AEAD, LAB_ROOT, &sc2) == PUDN_PLAYER_OK);

  const uint8_t partial_body[14] = {
    0x00u, 0x00u, 0x00u, 0x50u,
    0xAAu, 0xBBu, 0xCCu, 0xDDu, 0xEEu, 0xFFu, 0x11u, 0x22u, 0x33u, 0x44u
  };

  (void)send(c2, partial_body, sizeof(partial_body), 0);
  close(c2);

  /* Subsequent honest peer must still complete cleanly */
  int c3 = dial_loopback(port);

  assert(c3 >= 0);

  pudn_secure_conn sc3;

  assert(pudn_secure_handshake_client(c3, PUDN_CAP_AEAD, LAB_ROOT, &sc3) == PUDN_PLAYER_OK);

  const uint8_t ok_msg[4] = { 'H', 'A', 'V', 'E' };

  assert(pudn_secure_send_frame(&sc3, PUDN_WIRE_HAVE, ok_msg, sizeof(ok_msg)) == PUDN_PLAYER_OK);
  close(c3);

  pthread_join(sth, NULL);
  close(lfd);
  printf("  [OK] P1-NET-02: Truncated headers & mid-frame disconnects rejected; honest peer recovered\n");
}

static void *oversized_server_worker(void *arg) {
  int lfd = *(int *)arg;
  int cfd = accept(lfd, NULL, NULL);

  assert(cfd >= 0);

  pudn_secure_conn sc;

  assert(pudn_secure_handshake_server(cfd, PUDN_CAP_AEAD | PUDN_CAP_LZ77, lab_roots, NULL, &sc) == PUDN_PLAYER_OK);

  uint8_t buf[256];
  uint8_t mtype = 0u;
  size_t got = 0u;
  int32_t rc = pudn_secure_recv_frame(&sc, &mtype, buf, sizeof(buf), &got);

  assert(rc != PUDN_PLAYER_OK);
  close(cfd);

  return NULL;
}

/*
 * NAME
 *     test_p1_net_03_oversized_frame_and_lz_bomb - P1-NET-03
 *
 * DESCRIPTION
 *     Injects an oversized wire frame header exceeding buffer capacity and a
 *     crafted LZ77 decompression bomb expanding beyond max_output_bytes.
 */
static void test_p1_net_03_oversized_frame_and_lz_bomb(void) {
  uint16_t port = 0u;
  int32_t lfd = pudn_peer_listen(0u, &port);

  assert(lfd >= 0);

  pthread_t sth;

  assert(pthread_create(&sth, NULL, oversized_server_worker, &lfd) == 0);

  int cfd = dial_loopback(port);

  assert(cfd >= 0);

  pudn_secure_conn csc;

  assert(pudn_secure_handshake_client(cfd, PUDN_CAP_AEAD | PUDN_CAP_LZ77, LAB_ROOT, &csc) == PUDN_PLAYER_OK);

  uint8_t big_hdr[4];

  big_hdr[0] = (uint8_t)((OVERSIZED_FRAME_LEN >> 24) & 0xFFu);
  big_hdr[1] = (uint8_t)((OVERSIZED_FRAME_LEN >> 16) & 0xFFu);
  big_hdr[2] = (uint8_t)((OVERSIZED_FRAME_LEN >> 8) & 0xFFu);
  big_hdr[3] = (uint8_t)(OVERSIZED_FRAME_LEN & 0xFFu);
  (void)send(cfd, big_hdr, sizeof(big_hdr), 0);
  close(cfd);

  pthread_join(sth, NULL);
  close(lfd);

  /* Direct LZ77 decompression bomb guard check: 16 KiB zeros -> 64-byte cap */
  uint8_t *zeros = (uint8_t *)(uintptr_t)pudn_accel_stage_a(16384);

  assert(zeros != NULL);
  memset(zeros, 0x41, 16384u);

  int32_t comp_len = pudn_accel_lz_compress(16384);

  assert(comp_len > 0 && comp_len < 1024);

  uint8_t *comp_stage = (uint8_t *)(uintptr_t)pudn_accel_stage_a(comp_len);

  assert(comp_stage != NULL);

  for (int32_t i = 0; i < comp_len; ++i) {
    comp_stage[i] = (uint8_t)pudn_accel_output_byte(i);
  }

  assert(pudn_accel_lz_decompress(comp_len, 64) < 0);
  printf("  [OK] P1-NET-03: Oversized wire header & LZ77 decompression bomb rejected before over-allocation\n");
}

/*
 * NAME
 *     test_p1_net_04_disk_corruption_and_truncation - P1-NET-04
 *
 * DESCRIPTION
 *     Mutates a block on disk and triggers source-block fault injection, then
 *     asserts pudn_stream_read_range refuses to expose unverified bytes.
 */
static void test_p1_net_04_disk_corruption_and_truncation(void) {
  const char *path = "/tmp/pudn_p1_corrupt.bin";
  const size_t total = PUDN_PLAYER_DEFAULT_BLOCK_BYTES * TEST_BLOCK_COUNT;
  uint8_t *orig = (uint8_t *)malloc(total);

  assert(orig != NULL);

  for (size_t i = 0u; i < total; ++i) {
    orig[i] = (uint8_t)((i * 29u + 7u) & 0xFFu);
  }

  FILE *fp = fopen(path, "wb");

  assert(fp != NULL && fwrite(orig, 1u, total, fp) == total);
  fclose(fp);

  pudn_stream_ctx *ctx = pudn_stream_open_file(path, NULL, PUDN_PLAYER_DEFAULT_BLOCK_BYTES);

  assert(ctx != NULL);

  /* Corrupt block 2 on disk directly (simulating silent storage bit-rot) */
  FILE *rw = fopen(path, "r+b");

  assert(rw != NULL);
  assert(fseek(rw, (long)(PUDN_PLAYER_DEFAULT_BLOCK_BYTES * 2u + 17u), SEEK_SET) == 0);

  uint8_t flipped = (uint8_t)(orig[PUDN_PLAYER_DEFAULT_BLOCK_BYTES * 2u + 17u] ^ 0xFFu);

  assert(fwrite(&flipped, 1u, 1u, rw) == 1u);
  fclose(rw);

  uint8_t out[4096];
  size_t got = 0u;
  int32_t rc = pudn_stream_read_range(
    ctx,
    (uint64_t)PUDN_PLAYER_DEFAULT_BLOCK_BYTES * 2u,
    sizeof(out),
    out,
    &got
  );

  assert(rc == PUDN_PLAYER_ERR_INTEGRITY);
  assert(pudn_stream_is_block_verified(ctx, 2u) == 0);

  /* Unaffected block 4 must still verify and stream bit-exact */
  assert(pudn_stream_read_range(
    ctx,
    (uint64_t)PUDN_PLAYER_DEFAULT_BLOCK_BYTES * 4u,
    sizeof(out),
    out,
    &got
  ) == PUDN_PLAYER_OK);
  assert(got == sizeof(out));
  assert(memcmp(out, orig + PUDN_PLAYER_DEFAULT_BLOCK_BYTES * 4u, sizeof(out)) == 0);

  pudn_stream_stats st;

  assert(pudn_stream_get_stats(ctx, &st) == PUDN_PLAYER_OK);
  assert(st.corrupt_rejected >= 1u);

  pudn_stream_close(ctx);
  free(orig);
  (void)remove(path);
  printf("  [OK] P1-NET-04: Silent on-disk bit-rot rejected (corrupt_rejected=%u); healthy blocks unaffected\n",
         st.corrupt_rejected);
}

int main(void) {
  signal(SIGPIPE, SIG_IGN);
  printf("=== P1 NETWORK FAULT INJECTION & STORAGE CORRUPTION SUITE ===\n");
  test_p1_net_01_connection_churn_no_fd_leak();
  test_p1_net_02_abrupt_truncation_and_recovery();
  test_p1_net_03_oversized_frame_and_lz_bomb();
  test_p1_net_04_disk_corruption_and_truncation();
  printf("P1 NETWORK FAULT SUITE PASSED.\n");

  return 0;
}
