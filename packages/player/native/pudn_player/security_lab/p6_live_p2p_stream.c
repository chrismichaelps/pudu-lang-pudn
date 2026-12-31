/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * P6 Live P2P Demand-Streaming, Seek-Reprioritization, Poisoned-Block &
 * Concurrent HTTP 206 Stress Suite (P6-STREAM-01..P6-STREAM-04):
 * Validates lock-free remote block provider fetches, out-of-order HTTP 206
 * random seeking before download completion, whole-file open-range delivery,
 * poisoned remote block rejection, and 8-thread concurrent HTTP 206 seeking.
 */
#define _POSIX_C_SOURCE 200809L
#include <arpa/inet.h>
#include <assert.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include "pudn_accel.h"
#include "pudn_player.h"

#define STREAM_TEST_BLOCKS 96u
#define STREAM_TEST_BYTES (STREAM_TEST_BLOCKS * PUDN_PLAYER_DEFAULT_BLOCK_BYTES) /* 1536 KiB */
#define SEEK_READERS 8
#define SEEKS_PER_READER 12

typedef struct {
  const uint8_t *truth;
  size_t total_bytes;
  uint32_t block_size;
  _Atomic uint32_t fetch_calls;
  _Atomic uint32_t poison_block;
  _Atomic int poison_armed;
} mock_remote_peer;

static int32_t mock_p2p_provider(
  void *user_ctx,
  uint32_t block_index,
  const char digest_hex[65],
  uint8_t *out_buf,
  size_t max_len,
  size_t *out_len
) {
  (void)digest_hex;

  mock_remote_peer *mp = (mock_remote_peer *)user_ctx;
  uint64_t off = (uint64_t)block_index * (uint64_t)mp->block_size;

  if (off >= mp->total_bytes) {
    return PUDN_PLAYER_ERR_ARG;
  }

  size_t avail = mp->total_bytes - (size_t)off;
  size_t want = (avail > mp->block_size) ? mp->block_size : avail;

  if (want > max_len) {
    return PUDN_PLAYER_ERR_ARG;
  }

  /* Simulate brief network RTT without holding stream_engine mutex */
  struct timespec rtt = { 0, 150000 }; /* 150 us simulated RTT */

  (void)nanosleep(&rtt, NULL);
  memcpy(out_buf, mp->truth + off, want);

  if (atomic_load(&mp->poison_armed) && block_index == atomic_load(&mp->poison_block) && want > 0u) {
    out_buf[0] ^= 0xAAu;
  }

  *out_len = want;
  atomic_fetch_add(&mp->fetch_calls, 1u);

  return PUDN_PLAYER_OK;
}

static uint64_t now_us(void) {
  struct timespec ts;

  clock_gettime(CLOCK_MONOTONIC, &ts);

  return (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)(ts.tv_nsec / 1000L);
}

/*
 * NAME
 *     test_p6_stream_01_instant_seek_before_download - P6-STREAM-01
 *
 * DESCRIPTION
 *     Opens a 1.5 MiB .pudn descriptor with zero local payload bytes and jumps
 *     directly to 90%, 10%, and 50% offsets, verifying only the demanded blocks
 *     are fetched and every byte matches SHA-256 bit-exact.
 */
static void test_p6_stream_01_instant_seek_before_download(
  const char *pudn_path,
  const uint8_t *truth
) {
  mock_remote_peer mp = { truth, STREAM_TEST_BYTES, PUDN_PLAYER_DEFAULT_BLOCK_BYTES, 0u, 0u, 0 };
  pudn_stream_ctx *ctx = pudn_stream_open_descriptor(pudn_path, mock_p2p_provider, &mp);

  assert(ctx != NULL);

  const uint64_t offsets[3] = {
    (uint64_t)(STREAM_TEST_BLOCKS * 9u / 10u) * PUDN_PLAYER_DEFAULT_BLOCK_BYTES,
    (uint64_t)(STREAM_TEST_BLOCKS * 1u / 10u) * PUDN_PLAYER_DEFAULT_BLOCK_BYTES,
    (uint64_t)(STREAM_TEST_BLOCKS * 5u / 10u) * PUDN_PLAYER_DEFAULT_BLOCK_BYTES
  };
  uint8_t buf[4096];
  uint64_t t0 = now_us();

  for (int i = 0; i < 3; ++i) {
    size_t got = 0u;

    assert(pudn_stream_read_range(ctx, offsets[i], sizeof(buf), buf, &got) == PUDN_PLAYER_OK);
    assert(got == sizeof(buf));
    assert(memcmp(buf, truth + offsets[i], sizeof(buf)) == 0);
  }

  uint64_t elapsed_us = now_us() - t0;

  /* Only 3 blocks fetched out of 96 (instant seek without downloading whole file) */
  assert(atomic_load(&mp.fetch_calls) == 3u);

  pudn_stream_stats st;

  assert(pudn_stream_get_stats(ctx, &st) == PUDN_PLAYER_OK);
  assert(st.verified_blocks == 3u);
  assert(st.corrupt_rejected == 0u);
  pudn_stream_close(ctx);
  printf("  [OK] P6-STREAM-01: Instant seek (90%%->10%%->50%%) fetched only 3/96 blocks in %llu us\n",
         (unsigned long long)elapsed_us);
}

/*
 * NAME
 *     test_p6_stream_02_poisoned_remote_block_rejected - P6-STREAM-02
 *
 * DESCRIPTION
 *     Arms the remote peer to corrupt block 42 and verifies stream_engine
 *     rejects the poisoned bytes with PUDN_PLAYER_ERR_INTEGRITY without caching
 *     or marking block 42 verified, then recovers cleanly once unpoisoned.
 */
static void test_p6_stream_02_poisoned_remote_block_rejected(
  const char *pudn_path,
  const uint8_t *truth
) {
  mock_remote_peer mp = { truth, STREAM_TEST_BYTES, PUDN_PLAYER_DEFAULT_BLOCK_BYTES, 0u, 42u, 1 };
  pudn_stream_ctx *ctx = pudn_stream_open_descriptor(pudn_path, mock_p2p_provider, &mp);

  assert(ctx != NULL);

  uint8_t buf[2048];
  size_t got = 0u;
  uint64_t off42 = 42ULL * PUDN_PLAYER_DEFAULT_BLOCK_BYTES;

  assert(pudn_stream_read_range(ctx, off42, sizeof(buf), buf, &got) == PUDN_PLAYER_ERR_INTEGRITY);
  assert(got == 0u);
  assert(pudn_stream_is_block_verified(ctx, 42u) == 0);

  /* Heal peer and retry: block 42 must verify and serve bit-exact */
  atomic_store(&mp.poison_armed, 0);
  assert(pudn_stream_read_range(ctx, off42, sizeof(buf), buf, &got) == PUDN_PLAYER_OK);
  assert(got == sizeof(buf));
  assert(memcmp(buf, truth + off42, sizeof(buf)) == 0);
  assert(pudn_stream_is_block_verified(ctx, 42u) == 1);

  pudn_stream_stats st;

  assert(pudn_stream_get_stats(ctx, &st) == PUDN_PLAYER_OK);
  assert(st.corrupt_rejected == 1u);
  pudn_stream_close(ctx);
  printf("  [OK] P6-STREAM-02: Poisoned remote block 42 rejected (corrupt_rejected=1) and healed on retry\n");
}

/*
 * NAME
 *     test_p6_stream_03_open_range_cap_and_concurrent_seekers - P6-STREAM-03
 *
 * DESCRIPTION
 *     Spawns SEEK_READERS threads issuing concurrent random reads across the
 *     remote P2P stream (testing lock release across network I/O) and verifies
 *     HTTP 206 open-ended Range requests deliver the whole file.
 */
typedef struct {
  pudn_stream_ctx *ctx;
  const uint8_t *truth;
  uint32_t tid;
} seek_worker_args;

static void *concurrent_seek_worker(void *arg) {
  seek_worker_args *a = (seek_worker_args *)arg;
  uint8_t buf[8192];
  uint32_t rng = 0xCAFE0000u + a->tid * 131u;

  for (int i = 0; i < SEEKS_PER_READER; ++i) {
    rng = rng * 1664525u + 1013904223u;

    uint64_t off = (uint64_t)(rng % (STREAM_TEST_BYTES - sizeof(buf)));
    size_t got = 0u;

    assert(pudn_stream_read_range(a->ctx, off, sizeof(buf), buf, &got) == PUDN_PLAYER_OK);
    assert(got == sizeof(buf));
    assert(memcmp(buf, a->truth + off, sizeof(buf)) == 0);
  }

  return NULL;
}

static void *http_cap_server(void *arg) {
  int32_t lfd = ((int32_t *)arg)[0];
  pudn_stream_ctx *ctx = (pudn_stream_ctx *)(((uintptr_t *)arg)[1]);

  assert(pudn_http_serve_once(lfd, ctx) == PUDN_PLAYER_OK);

  return NULL;
}

static void test_p6_stream_03_open_range_cap_and_concurrent_seekers(
  const char *pudn_path,
  const uint8_t *truth
) {
  mock_remote_peer mp = { truth, STREAM_TEST_BYTES, PUDN_PLAYER_DEFAULT_BLOCK_BYTES, 0u, 0u, 0 };
  pudn_stream_ctx *ctx = pudn_stream_open_descriptor(pudn_path, mock_p2p_provider, &mp);

  assert(ctx != NULL);

  pthread_t threads[SEEK_READERS];
  seek_worker_args wargs[SEEK_READERS];

  for (int i = 0; i < SEEK_READERS; ++i) {
    wargs[i].ctx = ctx;
    wargs[i].truth = truth;
    wargs[i].tid = (uint32_t)i;
    assert(pthread_create(&threads[i], NULL, concurrent_seek_worker, &wargs[i]) == 0);
  }

  for (int i = 0; i < SEEK_READERS; ++i) {
    pthread_join(threads[i], NULL);
  }

  /* Verify open-ended "Range: bytes=0-" on 1.5 MiB delivers the whole file */
  uint16_t port = 0u;
  int32_t lfd = pudn_http_listen(0u, &port);

  assert(lfd >= 0);

  uintptr_t sargs[2] = { (uintptr_t)lfd, (uintptr_t)ctx };
  pthread_t hth;

  assert(pthread_create(&hth, NULL, http_cap_server, sargs) == 0);

  int cfd = socket(AF_INET, SOCK_STREAM, 0);

  assert(cfd >= 0);

  struct sockaddr_in addr;

  memset(&addr, 0, sizeof(addr));
  addr.sin_family = AF_INET;
  addr.sin_port = htons(port);
  addr.sin_addr.s_addr = htonl(PUDN_PLAYER_LOOPBACK_IPV4);
  assert(connect(cfd, (struct sockaddr *)&addr, sizeof(addr)) == 0);

  const char *req = "GET /stream/pudn_p6_stream.bin HTTP/1.1\r\nHost: localhost\r\nRange: bytes=0-\r\n\r\n";

  assert(send(cfd, req, strlen(req), 0) == (ssize_t)strlen(req));

  char hdr_buf[1024];
  size_t hdr_got = 0u;
  size_t body_got = 0u;
  int in_body = 0;
  uint8_t chunk[16384];

  for (;;) {
    ssize_t n = recv(cfd, chunk, sizeof(chunk), 0);

    if (n <= 0) {
      break;
    }

    if (!in_body) {
      size_t copy = ((size_t)n < sizeof(hdr_buf) - 1u - hdr_got) ? (size_t)n : (sizeof(hdr_buf) - 1u - hdr_got);

      memcpy(hdr_buf + hdr_got, chunk, copy);
      hdr_got += copy;
      hdr_buf[hdr_got] = '\0';

      char *sep = strstr(hdr_buf, "\r\n\r\n");

      if (sep != NULL) {
        in_body = 1;
        body_got = (size_t)(hdr_got - (size_t)((sep + 4) - hdr_buf));

        if ((size_t)n > copy) {
          body_got += (size_t)n - copy;
        }
      }
    } else {
      body_got += (size_t)n;
    }
  }

  close(cfd);
  pthread_join(hth, NULL);
  close(lfd);

  assert(strstr(hdr_buf, "HTTP/1.1 206 Partial Content") != NULL);
  assert(strstr(hdr_buf, "Content-Range: bytes 0-1572863/1572864") != NULL);
  assert(body_got == 1572864u);

  pudn_stream_close(ctx);
  printf("  [OK] P6-STREAM-03: %d concurrent seekers x %d seeks race-free; open Range delivered whole\n",
         SEEK_READERS, SEEKS_PER_READER);
}

/*
 * NAME
 *     test_p6_uri_01_parser_and_swap_defense - P6-URI-01
 *
 * DESCRIPTION
 *     Tests pudn_uri_parse against malformed schemes, non-hex roots, and
 *     mismatched objectId roots, and verifies pudn_verify_descriptor_root
 *     rejects both wrong-root swaps and 1-byte tampered block hashes.
 */
static void test_p6_uri_01_parser_and_swap_defense(const char *pudn_path) {
  FILE *fp = fopen(pudn_path, "rb");

  assert(fp != NULL);
  assert(fseek(fp, 0, SEEK_END) == 0);

  long sz = ftell(fp);

  assert(sz > 0 && fseek(fp, 0, SEEK_SET) == 0);

  char *json = (char *)malloc((size_t)sz + 1u);

  assert(json != NULL);

  size_t rd = fread(json, 1u, (size_t)sz, fp);

  fclose(fp);
  json[rd] = '\0';

  const char *rk = strstr(json, "\"merkleRoot\":\"");

  assert(rk != NULL);

  char root_hex[65];

  memcpy(root_hex, rk + 14, 64u);
  root_hex[64] = '\0';

  char valid_uri[384];

  snprintf(valid_uri, sizeof(valid_uri),
           "pudn://v1/pudn:obj:v1:sha256-v1:%s?root=%s&peer=127.0.0.1:7001&peer=127.0.0.1%%3A7002",
           root_hex, root_hex);

  pudn_parsed_uri parsed;

  assert(pudn_uri_parse(valid_uri, &parsed) == PUDN_PLAYER_OK);
  assert(strcmp(parsed.root_hex, root_hex) == 0);
  assert(parsed.peer_count == 2u);
  assert(strcmp(parsed.peers[0], "127.0.0.1:7001") == 0);
  assert(strcmp(parsed.peers[1], "127.0.0.1:7002") == 0);

  /* Malformed scheme, non-hex root, and objectId/root mismatch must fail */
  assert(pudn_uri_parse("http://example.com/movie.mp4", &parsed) == PUDN_PLAYER_ERR_ARG);
  assert(pudn_uri_parse("pudn://v1/obj?root=../../../../etc/passwd", &parsed) == PUDN_PLAYER_ERR_ARG);

  char fake_root[65];

  memset(fake_root, '0', 64u);
  fake_root[64] = '\0';

  char mismatch_uri[320];

  snprintf(mismatch_uri, sizeof(mismatch_uri),
           "pudn://v1/pudn:obj:v1:sha256-v1:%s?root=%s", root_hex, fake_root);
  assert(pudn_uri_parse(mismatch_uri, &parsed) == PUDN_PLAYER_ERR_INTEGRITY);

  /* Malformed peer hints must be silently ignored, never admitted */
  char bad_peers_uri[512];

  snprintf(bad_peers_uri, sizeof(bad_peers_uri),
           "pudn://v1/pudn:obj:v1:sha256-v1:%s?root=%s&peer=:9999&peer=host:0&peer=host:abc&peer=bad/host:7001&peer=127.0.0.1:7001",
           root_hex, root_hex);
  assert(pudn_uri_parse(bad_peers_uri, &parsed) == PUDN_PLAYER_OK);
  assert(parsed.peer_count == 1u && strcmp(parsed.peers[0], "127.0.0.1:7001") == 0);

  /* Genuine descriptor verifies cleanly against matching root */
  assert(pudn_verify_descriptor_root(json, rd, root_hex) == PUDN_PLAYER_OK);

  /* Descriptor-swap attack (valid JSON against wrong expected root) rejected */
  assert(pudn_verify_descriptor_root(json, rd, fake_root) == PUDN_PLAYER_ERR_INTEGRITY);

  /* Single-hex-digit tamper inside a block digestHex rejected */
  char *dk = strstr(json, "\"digestHex\":\"");

  assert(dk != NULL);
  dk[13] = (dk[13] == 'a') ? 'b' : 'a';
  assert(pudn_verify_descriptor_root(json, rd, root_hex) == PUDN_PLAYER_ERR_INTEGRITY);

  free(json);
  printf("  [OK] P6-URI-01: pudn:// URI parser, root binding, & descriptor-swap defense passed\n");
}

int main(void) {
  signal(SIGPIPE, SIG_IGN);
  printf("=== P6 LIVE P2P DEMAND-STREAMING & SEEK STRESS SUITE ===\n");

  const char *src_path = "/tmp/pudn_p6_stream.bin";
  const char *pudn_path = "/tmp/pudn_p6_stream.pudn";
  uint8_t *truth = (uint8_t *)malloc(STREAM_TEST_BYTES);

  assert(truth != NULL);

  for (size_t i = 0u; i < STREAM_TEST_BYTES; ++i) {
    truth[i] = (uint8_t)((i * 67u + 11u) & 0xFFu);
  }

  FILE *fp = fopen(src_path, "wb");

  assert(fp != NULL && fwrite(truth, 1u, STREAM_TEST_BYTES, fp) == STREAM_TEST_BYTES);
  fclose(fp);

  pudn_publish_result pub;

  assert(pudn_publish_path(src_path, pudn_path, PUDN_PLAYER_DEFAULT_BLOCK_BYTES, &pub) == PUDN_PLAYER_OK);
  assert(pub.block_count == STREAM_TEST_BLOCKS);

  /* Remove local source immediately so all tests operate strictly over remote P2P */
  (void)remove(src_path);

  test_p6_stream_01_instant_seek_before_download(pudn_path, truth);
  test_p6_stream_02_poisoned_remote_block_rejected(pudn_path, truth);
  test_p6_stream_03_open_range_cap_and_concurrent_seekers(pudn_path, truth);
  test_p6_uri_01_parser_and_swap_defense(pudn_path);

  (void)remove(pudn_path);
  free(truth);
  printf("P6 LIVE P2P DEMAND-STREAMING SUITE PASSED.\n");

  return 0;
}
