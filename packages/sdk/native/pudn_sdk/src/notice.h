/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * What the owner of a channel says about it, signed by the key that is its
 * name. A notice stands on its own: whoever has the key can judge it, whoever
 * brought it. The same words are always the same bytes.
 *
 *   kind 1 | key 32 | number 8 | issued 8 | expires 8 | root 32 | meta 32 |
 *   bytes 8 | files 4 | object name 1+n | channel name 1+n | signature 64
 *
 * Numbers have their highest byte first and times are seconds since 1970.
 */
#ifndef PUDN_SDK_NOTICE_H
#define PUDN_SDK_NOTICE_H

#include <stddef.h>
#include <stdint.h>

#define NOTICE_FIXED_BYTES 133u
#define NOTICE_SEAL_BYTES 64u
#define NOTICE_MOST_LABEL 64u
#define NOTICE_MOST_BYTES (NOTICE_FIXED_BYTES + 256u + 1u + NOTICE_MOST_LABEL + NOTICE_SEAL_BYTES)
#define NOTICE_MOST_NUMBER ((1ull << 53) - 1u)      /* The largest whole number every language here can hold */
#define NOTICE_LONGEST_S (366u * 24u * 60u * 60u)

typedef enum {
  NOTICE_CURRENT = 1,               /* This object, until it expires */
  NOTICE_WITHDRAWN = 2,             /* Nothing for now; names the object that is taken back */
  NOTICE_ENDED = 3                  /* Nothing signed by this key counts any more */
} notice_kind;

typedef struct {
  notice_kind kind;
  char key[65];
  uint64_t number;
  uint64_t issued;
  uint64_t expires;                 /* 0 for all but the current kind */
  char root[65];                    /* Empty when it names no object */
  char meta[65];
  uint64_t bytes;
  uint32_t files;
  char name[256];                   /* Of the object, to the letter */
  char label[NOTICE_MOST_LABEL + 1u]; /* Of the channel */
} notice;

/* Returns the length, or 0 when the words are not ones a notice may have. Sets the key. */
size_t notice_sign(notice *n, const uint8_t seed[32], uint8_t out[NOTICE_MOST_BYTES]);
/* Reads the words without judging who wrote them */
int notice_read(const uint8_t *bytes, size_t len, notice *out);
int notice_is_signed(const uint8_t *bytes, size_t len);
/*
 * Whether the first takes the place of the second: an end always does, then the
 * higher number. Two with one number are both signed, so everybody has to
 * settle on the same one whichever came first.
 */
int notice_beats(const uint8_t *a, size_t a_len, const uint8_t *b, size_t b_len);
/* Where those who know the key meet */
int notice_place(const char *key, char root_hex[65]);

#endif /* PUDN_SDK_NOTICE_H */
