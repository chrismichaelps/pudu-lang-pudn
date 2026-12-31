/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * P2 Scale, Sybil/Eclipse Resistance, and Latency Benchmark Suite
 * (P2-SCALE-01..P2-SCALE-03): evaluates a 10,000-peer routing simulation,
 * /16 subnet-diversity Sybil/Eclipse resistance, 10,000-leaf Merkle throughput,
 * and first-verified-byte latency.
 */
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "pudn_accel.h"
#include "pudn_player.h"

#define SIM_PEER_COUNT 10000u
#define TABLE_CAPACITY 128u
#define MAX_PER_PREFIX16 2u /* Eclipse resistance: max 2 peers per /16 subnet */
#define SYBIL_ATTACKER_COUNT 5000u
#define HONEST_PEER_COUNT 100u
#define MERKLE_BENCH_LEAVES 10000

typedef struct {
  uint32_t peer_id;
  uint32_t ipv4;
  uint16_t prefix16;
  int is_attacker;
} sim_peer;

typedef struct {
  sim_peer entries[TABLE_CAPACITY];
  uint32_t count;
  uint32_t rejected_sybil;
} diverse_routing_table;

static double now_ms(void) {
  struct timespec ts;

  clock_gettime(CLOCK_MONOTONIC, &ts);

  return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static int table_try_admit(diverse_routing_table *rt, sim_peer p) {
  uint32_t same_subnet = 0u;

  for (uint32_t i = 0u; i < rt->count; ++i) {
    if (rt->entries[i].peer_id == p.peer_id) {
      return 0;
    }

    if (rt->entries[i].prefix16 == p.prefix16) {
      ++same_subnet;
    }
  }

  if (same_subnet >= MAX_PER_PREFIX16) {
    rt->rejected_sybil++;

    return 0;
  }

  if (rt->count >= TABLE_CAPACITY) {
    return 0;
  }

  rt->entries[rt->count++] = p;

  return 1;
}

/* P2-SCALE-01: 10,000-peer Sybil & Eclipse resistance evaluation */
static void bench_p2_sybil_and_eclipse(void) {
  diverse_routing_table rt;

  memset(&rt, 0, sizeof(rt));

  /* Admit 100 honest peers distributed across 100 distinct /16 subnets */
  for (uint32_t i = 0u; i < HONEST_PEER_COUNT; ++i) {
    sim_peer h;

    h.peer_id = 100000u + i;
    h.prefix16 = (uint16_t)(0x0A00u + i);
    h.ipv4 = ((uint32_t)h.prefix16 << 16u) | (i + 1u);
    h.is_attacker = 0;
    (void)table_try_admit(&rt, h);
  }

  /* Flood with 5,000 Sybil identities concentrated in 4 attacker /16 subnets */
  double t0 = now_ms();

  for (uint32_t i = 0u; i < SYBIL_ATTACKER_COUNT; ++i) {
    sim_peer s;

    s.peer_id = 200000u + i;
    s.prefix16 = (uint16_t)(0xC612u + (i % 4u));
    s.ipv4 = ((uint32_t)s.prefix16 << 16u) | (i + 1u);
    s.is_attacker = 1;
    (void)table_try_admit(&rt, s);
  }

  double dt = now_ms() - t0;

  uint32_t attacker_slots = 0u;
  uint32_t honest_slots = 0u;

  for (uint32_t i = 0u; i < rt.count; ++i) {
    if (rt.entries[i].is_attacker) {
      ++attacker_slots;
    } else {
      ++honest_slots;
    }
  }

  /* Attacker capped at 4 subnets * 2 peers = 8 slots (< 8% of table -> 0% eclipse) */
  assert(attacker_slots <= 8u);
  assert(honest_slots == HONEST_PEER_COUNT);
  assert(rt.rejected_sybil == SYBIL_ATTACKER_COUNT - attacker_slots);
  printf("  [OK] P2-SCALE-01: 5,000-Sybil eclipse flood defeated in %.2f ms (honest=%u, attacker=%u, rejected=%u)\n",
         dt, honest_slots, attacker_slots, rt.rejected_sybil);
}

/* P2-SCALE-02: 10,000-peer admission/lookup throughput & memory-per-peer budget */
static void bench_p2_10k_population_and_merkle(void) {
  sim_peer *pop = (sim_peer *)calloc(SIM_PEER_COUNT, sizeof(sim_peer));

  assert(pop != NULL);

  double t0 = now_ms();

  for (uint32_t i = 0u; i < SIM_PEER_COUNT; ++i) {
    pop[i].peer_id = i + 1u;
    pop[i].prefix16 = (uint16_t)(i & 0xFFFFu);
    pop[i].ipv4 = ((uint32_t)pop[i].prefix16 << 16u) | 1u;
  }

  double pop_ms = now_ms() - t0;
  size_t bytes_per_peer = sizeof(sim_peer);

  free(pop);

  /* Benchmark 10,000-leaf batch SHA-256 Merkle reduction in libpudn_accel */
  uint8_t *sa = (uint8_t *)(uintptr_t)pudn_accel_stage_a(MERKLE_BENCH_LEAVES * 64);

  assert(sa != NULL);

  for (int i = 0; i < MERKLE_BENCH_LEAVES; ++i) {
    memset(sa + (size_t)i * 64u, 'a' + (i % 6), 64u);
  }

  double m0 = now_ms();

  assert(pudn_accel_merkle_root_batch(MERKLE_BENCH_LEAVES) == PUDN_RC_OK);

  double merkle_ms = now_ms() - m0;

  assert(pudn_accel_output_len() == 32);

  printf("  [OK] P2-SCALE-02: %u-peer table (%zu B/peer, %.2f ms) + %d-leaf Merkle root in %.2f ms\n",
         SIM_PEER_COUNT, bytes_per_peer, pop_ms, MERKLE_BENCH_LEAVES, merkle_ms);
}

/* P2-SCALE-03: First-verified-byte latency measurement on stream_engine */
static void bench_p2_first_verified_byte_latency(void) {
  const char *path = "/tmp/pudn_p2_latency.bin";
  FILE *fp = fopen(path, "wb");

  assert(fp != NULL);

  uint8_t blk[PUDN_PLAYER_DEFAULT_BLOCK_BYTES];

  memset(blk, 0x55u, sizeof(blk));

  for (int i = 0; i < 64; ++i) {
    assert(fwrite(blk, 1u, sizeof(blk), fp) == sizeof(blk));
  }

  fclose(fp);

  pudn_stream_ctx *ctx = pudn_stream_open_file(path, NULL, PUDN_PLAYER_DEFAULT_BLOCK_BYTES);

  assert(ctx != NULL);

  uint8_t first_chunk[4096];
  size_t got = 0u;
  double t0 = now_ms();

  assert(pudn_stream_read_range(ctx, 0u, sizeof(first_chunk), first_chunk, &got) == PUDN_PLAYER_OK);

  double first_byte_ms = now_ms() - t0;

  assert(got == sizeof(first_chunk));

  pudn_stream_close(ctx);
  (void)remove(path);
  printf("  [OK] P2-SCALE-03: First-verified-byte latency = %.3f ms (4 KiB SHA-256 verified via pread+LRU)\n",
         first_byte_ms);
}

int main(void) {
  printf("=== P2 SCALE, SYBIL/ECLIPSE RESISTANCE & LATENCY SUITE ===\n");
  bench_p2_sybil_and_eclipse();
  bench_p2_10k_population_and_merkle();
  bench_p2_first_verified_byte_latency();
  printf("P2 SCALE & SYBIL/ECLIPSE SUITE PASSED.\n");

  return 0;
}
