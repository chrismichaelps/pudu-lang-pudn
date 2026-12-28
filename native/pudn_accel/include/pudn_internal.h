/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Internal arena pointers and shared SHA-256 / GF(2^8) prototypes.
 */
#ifndef PUDN_INTERNAL_H
#define PUDN_INTERNAL_H

#include <stddef.h>
#include <stdint.h>
#include "pudn_accel.h"

/* Staging arenas owned by src/core/staging.c */
extern uint8_t *g_pudn_stage_a;
extern size_t g_pudn_stage_a_cap;

extern uint8_t *g_pudn_stage_b;
extern size_t g_pudn_stage_b_cap;

extern uint8_t *g_pudn_output;
extern size_t g_pudn_output_cap;
extern size_t g_pudn_output_len;

uint8_t *pudn_ensure_buffer(uint8_t **buf, size_t *cap, size_t needed);

/* Internal SHA-256 exposed by src/crypto/sha256.c */
void pudn_sha256_compute(const uint8_t *data, size_t len, uint8_t out[32]);

/* Internal GF(2^8) operations exposed by src/coding/erasure.c */
void pudn_gf256_init(void);
uint8_t pudn_gf256_mul_byte(uint8_t a, uint8_t b);
uint8_t pudn_gf256_inv_byte(uint8_t a);
void pudn_gf256_mul_add_buf(uint8_t *dst, const uint8_t *src, size_t len, uint8_t coeff);

#endif /* PUDN_INTERNAL_H */
