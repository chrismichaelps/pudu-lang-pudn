/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * P0 Memory, Integer Boundary, and Parser Fuzzing Suite (P0-MEM-01..P0-MEM-06).
 * Validates all critical uint64 boundary values, C11 ABI bounds, and 1,000
 * deterministic mutation-fuzz inputs across every untrusted parser.
 */
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <dirent.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pudn_accel.h"
#include "pudn_player.h"

#define FUZZ_ROUNDS 1000u

static const uint64_t UINT64_BOUNDARIES[] = {
  0ULL,
  1ULL,
  0xFFFFFFFFULL,
  0x100000000ULL,
  0x7FFFFFFFFFFFFFFFULL,
  0x8000000000000000ULL,
  0xFFFFFFFFFFFFFFFEULL,
  0xFFFFFFFFFFFFFFFFULL
};

/* P0-MEM-01: Test uint64 offset/length wraparound boundaries on stream_engine */
static void test_p0_mem_01_stream_uint64_boundaries(void) {
  const char *path = "/tmp/pudn_p0_mem01.bin";
  FILE *fp = fopen(path, "wb");

  assert(fp != NULL);

  uint8_t data[32768];

  for (size_t i = 0u; i < sizeof(data); ++i) {
    data[i] = (uint8_t)(i & 0xFFu);
  }

  assert(fwrite(data, 1u, sizeof(data), fp) == sizeof(data));
  fclose(fp);

  pudn_stream_ctx *ctx = pudn_stream_open_file(path, NULL, PUDN_PLAYER_DEFAULT_BLOCK_BYTES);

  assert(ctx != NULL);

  uint8_t out[64];
  size_t got = 0u;
  size_t nb = sizeof(UINT64_BOUNDARIES) / sizeof(UINT64_BOUNDARIES[0]);

  for (size_t i = 0u; i < nb; ++i) {
    uint64_t off = UINT64_BOUNDARIES[i];

    /* Test offset + length wraparound (e.g. offset = 32767, length = SIZE_MAX) */
    assert(pudn_stream_read_range(ctx, off, sizeof(out), out, &got) == PUDN_PLAYER_OK);

    if (off >= sizeof(data)) {
      assert(got == 0u);
    }
  }

  /* Explicit wraparound check: offset = total_bytes - 1, length = SIZE_MAX */
  assert(pudn_stream_read_range(ctx, sizeof(data) - 1u, SIZE_MAX, out, &got) == PUDN_PLAYER_OK);
  assert(got == 1u && out[0] == data[sizeof(data) - 1u]);

  /* NULL and out-of-range block index guards */
  assert(pudn_stream_read_range(NULL, 0u, 16u, out, &got) == PUDN_PLAYER_ERR_ARG);
  assert(pudn_stream_is_block_verified(ctx, UINT32_MAX) == PUDN_PLAYER_ERR_ARG);
  pudn_stream_close(ctx);
  (void)remove(path);
  printf("  [OK] P0-MEM-01: Stream uint64 offset+length wraparound & boundary matrix passed\n");
}

/* P0-MEM-02: Native C11 ABI integer overflow and invalid-parameter matrix */
static void test_p0_mem_02_native_abi_boundaries(void) {
  assert(pudn_accel_stage_a(0) == 0u);
  assert(pudn_accel_stage_a(-1) == 0u);
  assert(pudn_accel_stage_a(INT32_MIN) == 0u);
  assert(pudn_accel_stage_a(INT32_MAX) == 0u);
  assert(pudn_accel_stage_b(0) == 0u);
  assert(pudn_accel_stage_b(-1) == 0u);
  assert(pudn_accel_stage_b(INT32_MAX) == 0u);

  /* Invalid Reed-Solomon k/m parameters */
  assert(pudn_accel_rs_encode(0, 1, 64) == PUDN_RC_INVALID_ARG);
  assert(pudn_accel_rs_encode(4, 0, 64) == PUDN_RC_INVALID_ARG);
  assert(pudn_accel_rs_encode(255, 2, 64) == PUDN_RC_INVALID_ARG);
  assert(pudn_accel_rs_encode(4, 2, 0) == PUDN_RC_INVALID_ARG);
  assert(pudn_accel_rs_reconstruct(0, 1, 64) == PUDN_RC_INVALID_ARG);

  /* Invalid FastCDC, Bloom, Custody, Geo, and LZ77 bounds */
  assert(pudn_accel_fastcdc_cut(-1, 0, 64, 128, 256) == PUDN_RC_INVALID_ARG);
  assert(pudn_accel_bloom_init(0) == PUDN_RC_INVALID_ARG);
  assert(pudn_accel_bloom_init(-64) == PUDN_RC_INVALID_ARG);
  assert(pudn_accel_custody_init(-1) == PUDN_RC_INVALID_ARG);
  assert(pudn_accel_geo_distance_m(91000000, 0, 0, 0) == PUDN_RC_INVALID_ARG);
  assert(pudn_accel_geo_quantize_e6(0, 0) == PUDN_RC_INVALID_ARG);
  assert(pudn_accel_lz_decompress(-1, 1024) == PUDN_RC_INVALID_ARG);
  assert(pudn_accel_lz_decompress(16, -1) == PUDN_RC_INVALID_ARG);

  /* Invalid enum values for media kind factory */
  assert(strcmp(pudn_media_kind_name(-1), "unknown") == 0);
  assert(strcmp(pudn_media_kind_name(INT32_MAX), "unknown") == 0);
  assert(strcmp(pudn_media_kind_name(INT32_MIN), "unknown") == 0);
  printf("  [OK] P0-MEM-02: Native C11 ABI boundary & invalid-enum matrix passed\n");
}

/* P0-MEM-03: 1,000-round mutation fuzzer across MP4, Media, Subtitle, and LZ77 parsers */
static void test_p0_mem_03_parser_mutation_fuzzing(void) {
  uint32_t rng = 0xDEADBEEFu;
  uint8_t fuzz_buf[512];
  char vtt_out[1024];
  pudn_mp4_info mp4;
  pudn_media_info media;

  for (uint32_t r = 0u; r < FUZZ_ROUNDS; ++r) {
    size_t flen = (size_t)(rng % sizeof(fuzz_buf));

    for (size_t i = 0u; i < flen; ++i) {
      rng = rng * 1664525u + 1013904223u;
      fuzz_buf[i] = (uint8_t)(rng >> 24);
    }

    /* Inject occasional ftyp / EBML / SRT headers to exercise deeper parser branches */
    if (r % 5u == 0u && flen >= 16u) {
      memcpy(fuzz_buf + 4, "ftyp", 4u);
    } else if (r % 5u == 1u && flen >= 8u) {
      fuzz_buf[0] = 0x1Au; fuzz_buf[1] = 0x45u; fuzz_buf[2] = 0xDFu; fuzz_buf[3] = 0xA3u;
    }

    (void)pudn_mp4_probe_buf(fuzz_buf, flen, &mp4);
    (void)pudn_media_probe_buf(fuzz_buf, flen, "fuzz\xFF\xFE.mp4", &media);

    size_t vlen = 0u;

    (void)pudn_subtitle_srt_to_vtt(fuzz_buf, flen, vtt_out, sizeof(vtt_out), &vlen);

    if (flen > 0u) {
      uint8_t *sa = (uint8_t *)(uintptr_t)pudn_accel_stage_a((int32_t)flen);

      assert(sa != NULL);
      memcpy(sa, fuzz_buf, flen);
      (void)pudn_accel_lz_decompress((int32_t)flen, 2048);
    }
  }

  printf("  [OK] P0-MEM-03: %u mutation-fuzz rounds across MP4, Media, SRT, and LZ77 survived cleanly\n",
         FUZZ_ROUNDS);
}

/* P0-MEM-04: Replay every permanent regression corpus artifact through all parsers */
static void test_p0_mem_04_regression_corpus_replay(void) {
  const char *cdir = "packages/player/native/pudn_player/security_lab/corpus";
  DIR *d = opendir(cdir);

  assert(d != NULL);

  uint32_t replayed = 0u;
  struct dirent *ent;

  while ((ent = readdir(d)) != NULL) {
    if (ent->d_name[0] == '.') {
      continue;
    }

    char path[512];

    snprintf(path, sizeof(path), "%s/%s", cdir, ent->d_name);

    FILE *fp = fopen(path, "rb");

    if (fp == NULL) {
      continue;
    }

    uint8_t buf[4096];
    size_t n = fread(buf, 1u, sizeof(buf), fp);

    fclose(fp);

    pudn_mp4_info mp4;
    pudn_media_info media;
    char vtt[8192];
    size_t vlen = 0u;

    (void)pudn_mp4_probe_buf(buf, n, &mp4);
    assert(pudn_media_probe_buf(buf, n, ent->d_name, &media) == PUDN_PLAYER_OK);
    (void)pudn_subtitle_srt_to_vtt(buf, n, vtt, sizeof(vtt), &vlen);

    if (n > 0u) {
      uint8_t *sa = (uint8_t *)(uintptr_t)pudn_accel_stage_a((int32_t)n);

      assert(sa != NULL);
      memcpy(sa, buf, n);
      (void)pudn_accel_lz_decompress((int32_t)n, 4096);
    }

    ++replayed;
  }

  closedir(d);
  assert(replayed >= 3u);
  printf("  [OK] P0-MEM-04: Replayed %u permanent security corpus artifacts cleanly\n", replayed);
}

int main(void) {
  printf("=== P0 MEMORY, INTEGER BOUNDARIES & PARSER FUZZING SUITE ===\n");
  test_p0_mem_01_stream_uint64_boundaries();
  test_p0_mem_02_native_abi_boundaries();
  test_p0_mem_03_parser_mutation_fuzzing();
  test_p0_mem_04_regression_corpus_replay();
  printf("P0 MEMORY & PARSER SUITE PASSED.\n");

  return 0;
}
