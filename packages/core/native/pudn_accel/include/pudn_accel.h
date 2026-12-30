/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Public C11 ABI declarations for libpudn_accel.
 */
#ifndef PUDN_ACCEL_H
#define PUDN_ACCEL_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PUDN_ACCEL_ABI_VERSION 6
#define PUDN_ACCEL_MAX_STAGE_BYTES (16u * 1024u * 1024u) /* 16 MiB staging cap */
#define PUDN_ACCEL_CACHE_LINE_BYTES 64u                  /* SIMD alignment */
#define PUDN_ACCEL_L1_TILE_BYTES (32u * 1024u)           /* L1 cache strip */

#define PUDN_RC_OK 0
#define PUDN_RC_INVALID_ARG (-1)
#define PUDN_RC_OVERFLOW (-2)
#define PUDN_RC_ALLOC_FAILED (-3)
#define PUDN_RC_AUTH_FAILED (-4)

#define PUDN_HW_FLAG_NEON        (1 << 0) /* ARM64 NEON SIMD */
#define PUDN_HW_FLAG_ARM_CRYPTO  (1 << 1) /* ARMv8 SHA-256 extensions */
#define PUDN_HW_FLAG_AVX2        (1 << 2) /* x86-64 AVX2 SIMD */
#define PUDN_HW_FLAG_UNIFIED_MEM (1 << 3) /* Unified CPU/GPU memory */

/* Core staging arena and host hardware probe */
int32_t pudn_accel_abi_version(void);
uint64_t pudn_accel_stage_a(int32_t byte_len);
uint64_t pudn_accel_stage_b(int32_t byte_len);
int32_t pudn_accel_output_len(void);
int32_t pudn_accel_output_byte(int32_t index);
int32_t pudn_accel_output_copy(uint8_t *dst, size_t len);
int32_t pudn_accel_hw_cpu_cores(void);
uint64_t pudn_accel_hw_ram_bytes(void);
int32_t pudn_accel_hw_flags(void);
int32_t pudn_accel_hw_recommended_tier(void);

/* Content-defined chunking */
int32_t pudn_accel_fastcdc_cut(
  int32_t total_len,
  int32_t start_offset,
  int32_t min_size,
  int32_t avg_size,
  int32_t max_size
);

/* Cryptography, Merkle hashing, HMAC/HKDF, and AEAD */
int32_t pudn_accel_sha256_stage_a(int32_t byte_len);
int32_t pudn_accel_sha256_raw(uint8_t out[32], const uint8_t *data, size_t len); /* Reentrant */
int32_t pudn_accel_stretch_sha256(uint8_t out[32], const uint8_t *secret, size_t secret_len, const uint8_t *salt, size_t salt_len, uint32_t rounds); /* Reentrant */
int32_t pudn_accel_merkle_root_batch(int32_t leaf_count);
int32_t pudn_accel_ct_equal(int32_t byte_len);
int32_t pudn_accel_hmac_sha256(int32_t key_len, int32_t msg_len);
int32_t pudn_accel_hkdf_sha256(int32_t ikm_len, int32_t salt_len, int32_t info_len, int32_t out_len);
int32_t pudn_accel_aead_seal(int32_t pt_len, int32_t aad_len);
int32_t pudn_accel_aead_open(int32_t ct_len, int32_t aad_len);

/* RFC 7748 X25519 and RFC 8032 Ed25519 (direct C and staged FFI) */
int32_t pudn_accel_x25519_raw(uint8_t out_shared[32], const uint8_t scalar[32], const uint8_t point[32]);
int32_t pudn_accel_x25519_base_raw(uint8_t out_pub[32], const uint8_t scalar[32]);
int32_t pudn_accel_ed25519_pubkey_raw(uint8_t out_pub[32], const uint8_t seed[32]);
int32_t pudn_accel_ed25519_sign_raw(uint8_t out_sig[64], const uint8_t *msg, size_t msg_len, const uint8_t seed[32]);
int32_t pudn_accel_ed25519_verify_raw(const uint8_t sig[64], const uint8_t *msg, size_t msg_len, const uint8_t pub[32]);
int32_t pudn_accel_x25519(void);
int32_t pudn_accel_x25519_base(void);
int32_t pudn_accel_ed25519_pubkey(void);
int32_t pudn_accel_ed25519_sign(int32_t msg_len);
int32_t pudn_accel_ed25519_verify(int32_t msg_len);

/* XOR parity, GF(2^8) coding, and Cauchy Reed-Solomon */
int32_t pudn_accel_xor_parity(int32_t byte_len);
int32_t pudn_accel_gf256_mul_add(int32_t byte_len, int32_t coeff);
int32_t pudn_accel_gf256_inv(int32_t value);
int32_t pudn_accel_rs_encode(int32_t data_shards, int32_t parity_shards, int32_t shard_len);
int32_t pudn_accel_rs_reconstruct(int32_t data_shards, int32_t parity_shards, int32_t shard_len);

/* Entropy probe and bounded LZ77 block compression */
int32_t pudn_accel_compressibility_score(int32_t byte_len);
int32_t pudn_accel_lz_compress(int32_t byte_len);
int32_t pudn_accel_lz_decompress(int32_t comp_len, int32_t max_output_bytes);

/* Geographic distance and privacy grid quantization */
int32_t pudn_accel_geo_distance_m(int32_t lat1_e6, int32_t lon1_e6, int32_t lat2_e6, int32_t lon2_e6);
int32_t pudn_accel_geo_quantize_e6(int32_t coord_e6, int32_t grid_e6);

/* Bloom set reconciliation and custody bitmap */
int32_t pudn_accel_bloom_init(int32_t bit_count);
int32_t pudn_accel_bloom_insert_stage_a(int32_t byte_len);
int32_t pudn_accel_bloom_contains_stage_a(int32_t byte_len);

int32_t pudn_accel_custody_init(int32_t block_count);
int32_t pudn_accel_custody_ack_range(int32_t start_idx, int32_t count);
int32_t pudn_accel_custody_is_acked(int32_t index);
int32_t pudn_accel_custody_acked_count(void);

#ifdef __cplusplus
}
#endif

#endif /* PUDN_ACCEL_H */
