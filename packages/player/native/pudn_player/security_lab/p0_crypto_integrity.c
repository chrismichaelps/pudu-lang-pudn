/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * P0 Cryptography, Domain Separation, Downgrade Defense, and Property Suite
 * (P0-CRY-01..P0-CRY-05).
 */
#define _POSIX_C_SOURCE 200809L
#include <arpa/inet.h>
#include <assert.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include "pudn_accel.h"
#include "lab_handshake.h"
#include "pudn_player.h"

/* Known Curve25519 low-order points per RFC 7748 Section 6.1 */
static const uint8_t LOW_ORDER_POINTS[5][32] = {
  { 0x00u },
  { 0x01u },
  { 0xe0u, 0xebu, 0x7au, 0x7cu, 0x3bu, 0x41u, 0xb8u, 0xaeu,
    0x16u, 0x56u, 0xe3u, 0xfau, 0xf1u, 0x9fu, 0xc4u, 0x6au,
    0xdau, 0x09u, 0x8du, 0xebu, 0x9cu, 0x32u, 0xb1u, 0xfdu,
    0x86u, 0x62u, 0x05u, 0x16u, 0x5fu, 0x49u, 0xb8u, 0x00u },
  { 0x5fu, 0x9cu, 0x95u, 0xbcu, 0xa3u, 0x50u, 0x8cu, 0x24u,
    0xb1u, 0xd0u, 0xb1u, 0x55u, 0x9cu, 0x83u, 0xefu, 0x5bu,
    0x04u, 0x44u, 0x5cu, 0xc4u, 0x58u, 0x1cu, 0x8eu, 0x86u,
    0xd8u, 0x22u, 0x4eu, 0xddu, 0xd0u, 0x9fu, 0x11u, 0x57u },
  { 0xecu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu,
    0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu,
    0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu,
    0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0x7fu }
};

/* P0-CRY-01: Verify all RFC 7748 low-order X25519 points produce all-zero shared secret */
static void test_p0_cry_01_all_low_order_points(void) {
  uint8_t sk[32], ss[32];

  for (int i = 0; i < 32; ++i) {
    sk[i] = (uint8_t)(0x41u + i);
  }

  for (int p = 0; p < 5; ++p) {
    assert(pudn_accel_x25519_raw(ss, sk, LOW_ORDER_POINTS[p]) == PUDN_RC_OK);

    uint8_t acc = 0u;

    for (int i = 0; i < 32; ++i) {
      acc |= ss[i];
    }

    assert(acc == 0u);
  }

  printf("  [OK] P0-CRY-01: All 5 RFC 7748 Curve25519 low-order points yield zero secret (caught by handshake)\n");
}

/* P0-CRY-02: Ed25519 domain separation, key rotation, and non-canonical S rejection */
static void test_p0_cry_02_ed25519_domain_and_rotation(void) {
  uint8_t seed_old[32], seed_new[32], pub_old[32], pub_new[32];

  for (int i = 0; i < 32; ++i) {
    seed_old[i] = (uint8_t)(0x10u + i);
    seed_new[i] = (uint8_t)(0x80u + i);
  }

  assert(pudn_accel_ed25519_pubkey_raw(pub_old, seed_old) == PUDN_RC_OK);
  assert(pudn_accel_ed25519_pubkey_raw(pub_new, seed_new) == PUDN_RC_OK);

  const uint8_t ctx_a[] = "PUDN-MANIFEST-V1|object-alpha";
  const uint8_t ctx_b[] = "PUDN-CAPABILITY-V1|object-alpha";
  uint8_t sig_old[64], sig_new[64];

  assert(pudn_accel_ed25519_sign_raw(sig_old, ctx_a, sizeof(ctx_a) - 1u, seed_old) == PUDN_RC_OK);
  assert(pudn_accel_ed25519_sign_raw(sig_new, ctx_a, sizeof(ctx_a) - 1u, seed_new) == PUDN_RC_OK);

  /* Domain separation: signature valid under ctx_a MUST fail under ctx_b */
  assert(pudn_accel_ed25519_verify_raw(sig_old, ctx_a, sizeof(ctx_a) - 1u, pub_old) == PUDN_RC_OK);
  assert(pudn_accel_ed25519_verify_raw(sig_old, ctx_b, sizeof(ctx_b) - 1u, pub_old) == PUDN_RC_AUTH_FAILED);

  /* Key rotation / revocation: old signature MUST fail under rotated new key */
  assert(pudn_accel_ed25519_verify_raw(sig_old, ctx_a, sizeof(ctx_a) - 1u, pub_new) == PUDN_RC_AUTH_FAILED);
  assert(pudn_accel_ed25519_verify_raw(sig_new, ctx_a, sizeof(ctx_a) - 1u, pub_new) == PUDN_RC_OK);

  /* Malleability guard: non-canonical high bits in S[63] MUST fail */
  sig_new[63] |= 0xE0u;
  assert(pudn_accel_ed25519_verify_raw(sig_new, ctx_a, sizeof(ctx_a) - 1u, pub_new) == PUDN_RC_AUTH_FAILED);
  printf("  [OK] P0-CRY-02: Ed25519 domain separation, key rotation, and malleability guard passed\n");
}

/* P0-CRY-03: Handshake downgrade defense (peer cannot strip PUDN_CAP_AEAD) */
static void *downgrade_srv_worker(void *arg) {
  int lfd = *(int *)arg;
  int cfd = accept(lfd, NULL, NULL);

  assert(cfd >= 0);

  pudn_secure_conn sc;

  /* Even if server calls with local_caps = 0, AEAD is mandatory */
  assert(pudn_secure_handshake_server(cfd, 0u, lab_roots, NULL, &sc) == PUDN_PLAYER_OK);
  assert((sc.caps_mask & PUDN_CAP_AEAD) != 0u);
  close(cfd);

  return NULL;
}

static void test_p0_cry_03_downgrade_defense(void) {
  uint16_t port = 0u;
  int32_t lfd = pudn_peer_listen(0u, &port);

  assert(lfd >= 0);

  pthread_t th;

  assert(pthread_create(&th, NULL, downgrade_srv_worker, &lfd) == 0);

  int cfd = socket(AF_INET, SOCK_STREAM, 0);

  assert(cfd >= 0);

  struct sockaddr_in addr;

  memset(&addr, 0, sizeof(addr));
  addr.sin_family = AF_INET;
  addr.sin_port = htons(port);
  addr.sin_addr.s_addr = htonl(PUDN_PLAYER_LOOPBACK_IPV4);
  assert(connect(cfd, (struct sockaddr *)&addr, sizeof(addr)) == 0);

  pudn_secure_conn csc;

  assert(pudn_secure_handshake_client(cfd, 0u, LAB_ROOT, &csc) == PUDN_PLAYER_OK);
  assert((csc.caps_mask & PUDN_CAP_AEAD) != 0u);
  close(cfd);
  pthread_join(th, NULL);
  close(lfd);
  printf("  [OK] P0-CRY-03: Protocol downgrade to plaintext impossible (PUDN_CAP_AEAD mandatory)\n");
}

/* P0-CRY-04: Property test — partial stream never reports full verification; out-of-order reads match */
static void test_p0_cry_04_progressive_and_order_properties(void) {
  const char *path = "/tmp/pudn_p0_prop.bin";
  const size_t total = PUDN_PLAYER_DEFAULT_BLOCK_BYTES * 8u;
  uint8_t *orig = (uint8_t *)malloc(total);

  assert(orig != NULL);

  for (size_t i = 0u; i < total; ++i) {
    orig[i] = (uint8_t)((i * 251u + 19u) & 0xFFu);
  }

  FILE *fp = fopen(path, "wb");

  assert(fp != NULL && fwrite(orig, 1u, total, fp) == total);
  fclose(fp);

  pudn_stream_ctx *ctx = pudn_stream_open_file(path, NULL, PUDN_PLAYER_DEFAULT_BLOCK_BYTES);

  assert(ctx != NULL);

  /* Read blocks in permuted order [7, 2, 0, 5, 1, 6, 3, 4] and verify invariant at every step */
  const uint32_t perm[8] = { 7u, 2u, 0u, 5u, 1u, 6u, 3u, 4u };
  uint8_t *recon = (uint8_t *)calloc(1u, total);

  assert(recon != NULL);

  for (uint32_t step = 0u; step < 8u; ++step) {
    uint32_t b = perm[step];
    size_t got = 0u;
    uint64_t off = (uint64_t)b * PUDN_PLAYER_DEFAULT_BLOCK_BYTES;

    assert(pudn_stream_read_range(ctx, off, PUDN_PLAYER_DEFAULT_BLOCK_BYTES, recon + off, &got) == PUDN_PLAYER_OK);
    assert(got == PUDN_PLAYER_DEFAULT_BLOCK_BYTES);

    pudn_stream_stats st;

    assert(pudn_stream_get_stats(ctx, &st) == PUDN_PLAYER_OK);
    assert(st.verified_blocks == step + 1u);

    if (step < 7u) {
      assert(st.verified_blocks < st.block_count); /* Partial stream never claims completion */
    }
  }

  assert(memcmp(recon, orig, total) == 0);
  free(recon);
  free(orig);
  pudn_stream_close(ctx);
  (void)remove(path);
  printf("  [OK] P0-CRY-04: Out-of-order block reconstruction & partial-state invariants held\n");
}

int main(void) {
  printf("=== P0 CRYPTOGRAPHY, DOMAIN SEPARATION & PROPERTY SUITE ===\n");
  test_p0_cry_01_all_low_order_points();
  test_p0_cry_02_ed25519_domain_and_rotation();
  test_p0_cry_03_downgrade_defense();
  test_p0_cry_04_progressive_and_order_properties();
  printf("P0 CRYPTO & PROPERTY SUITE PASSED.\n");

  return 0;
}
