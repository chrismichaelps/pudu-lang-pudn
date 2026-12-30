/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Bounded memory, text, random numbers and time.
 */
#include "base.h"

#include <signal.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define HOOKS 16u
#define MEMORY_HEAD 16u /* Keeps what follows aligned */
#define MEMORY_USUAL ((size_t)3u << 30)

static atomic_size_t g_used;
static size_t g_budget = MEMORY_USUAL;
static void (*g_hooks[HOOKS])(void);
static uint32_t g_hook_count;

void lab_at_end(void (*hook)(void)) {
  if (g_hook_count < HOOKS) {
    g_hooks[g_hook_count++] = hook;
  }
}

static volatile sig_atomic_t g_stopping;

void lab_stop(void) { g_stopping = 1; }

int lab_stopping(void) { return g_stopping != 0; }

void lab_run_hooks(void) {
  while (g_hook_count > 0u) {
    g_hooks[--g_hook_count]();
  }
}

void lab_die(const char *format, ...) {
  va_list args;

  va_start(args, format);
  fputs("pssl: ", stderr);
  vfprintf(stderr, format, args);
  fputc('\n', stderr);
  va_end(args);
  lab_run_hooks();
  exit(3);
}

void lab_memory_budget(size_t bytes) { g_budget = bytes; }

size_t lab_memory_used(void) { return atomic_load(&g_used); }

void *lab_grow(void *memory, size_t count, size_t size) {
  uint8_t *base = memory != NULL ? (uint8_t *)memory - MEMORY_HEAD : NULL;
  size_t before = 0u;

  if (base != NULL) {
    memcpy(&before, base, sizeof(before));
  }

  if (size != 0u && count > (SIZE_MAX - MEMORY_HEAD) / size) {
    lab_die("a size does not fit in memory");
  }

  size_t bytes = count * size;
  size_t used = atomic_fetch_add(&g_used, bytes) + bytes - before;

  atomic_fetch_sub(&g_used, before);

  if (used > g_budget) {
    lab_die("the memory budget of %zu MiB is spent", g_budget >> 20);
  }

  uint8_t *grown = (uint8_t *)realloc(base, bytes + MEMORY_HEAD);

  if (grown == NULL) {
    lab_die("the system has no more memory");
  }

  memcpy(grown, &bytes, sizeof(bytes));

  if (bytes > before) {
    memset(grown + MEMORY_HEAD + before, 0, bytes - before);
  }

  return grown + MEMORY_HEAD;
}

void *lab_alloc(size_t count, size_t size) { return lab_grow(NULL, count, size); }

void lab_free(void *memory) {
  if (memory != NULL) {
    size_t bytes;
    uint8_t *base = (uint8_t *)memory - MEMORY_HEAD;

    memcpy(&bytes, base, sizeof(bytes));
    atomic_fetch_sub(&g_used, bytes);
    free(base);
  }
}

char *lab_copy(const char *text) {
  size_t len = strlen(text) + 1u;

  return (char *)memcpy(lab_alloc(len, 1u), text, len);
}

void lab_put(lab_text *text, const void *data, size_t len) {
  if (text->len + len + 1u > text->cap) {
    text->cap = (text->len + len + 1u) * 2u;
    text->data = (char *)lab_grow(text->data, text->cap, 1u);
  }

  if (len > 0u) {
    memcpy(text->data + text->len, data, len);
  }

  text->len += len;
  text->data[text->len] = '\0';
}

void lab_puts(lab_text *text, const char *more) { lab_put(text, more, strlen(more)); }

void lab_printf(lab_text *text, const char *format, ...) {
  char small[512];
  va_list args;

  va_start(args, format);

  int len = vsnprintf(small, sizeof(small), format, args);

  va_end(args);

  if (len >= 0 && (size_t)len < sizeof(small)) {
    lab_put(text, small, (size_t)len);
  } else if (len > 0) {
    char *large = (char *)lab_alloc((size_t)len + 1u, 1u);

    va_start(args, format);
    (void)vsnprintf(large, (size_t)len + 1u, format, args);
    va_end(args);
    lab_put(text, large, (size_t)len);
    lab_free(large);
  }
}

void lab_text_free(lab_text *text) {
  lab_free(text->data);
  *text = (lab_text){ NULL, 0u, 0u };
}

void lab_clean(char *text) {
  for (uint8_t *c = (uint8_t *)text; *c != 0u; ++c) {
    if (*c < 0x20u || *c == 0x7fu) {
      *c = ' ';
    } else if (c[0] == 0xc2u && c[1] >= 0x80u && c[1] < 0xa0u) {
      c[0] = ' '; /* Commands of a terminal in their longer form */
      c[1] = ' ';
    }
  }
}

/* Cuts what does not fit; returns 1 when all of it fitted */
int lab_format(char *out, size_t cap, const char *format, ...) {
  va_list args;

  va_start(args, format);

  int len = vsnprintf(out, cap, format, args);

  va_end(args);

  return len >= 0 && (size_t)len < cap;
}

void lab_hex(const uint8_t *data, size_t len, char *out) {
  static const char DIGITS[] = "0123456789abcdef";

  for (size_t i = 0u; i < len; ++i) {
    out[2u * i] = DIGITS[data[i] >> 4];
    out[2u * i + 1u] = DIGITS[data[i] & 15u];
  }

  out[2u * len] = '\0';
}

static int digit_of(char c) {
  int small = c >= 'A' && c <= 'F' ? c + 32 : c;

  return c >= '0' && c <= '9' ? c - '0' : small >= 'a' && small <= 'f' ? small - 'a' + 10 : -1;
}

int lab_unhex(const char *text, size_t len, uint8_t *out) {
  for (size_t i = 0u; i < len; ++i) {
    int high = digit_of(text[2u * i]);
    int low = high >= 0 ? digit_of(text[2u * i + 1u]) : -1;

    if (low < 0) {
      return -1;
    }

    out[i] = (uint8_t)(high << 4 | low);
  }

  return 0;
}

/* Fills the state of a xoshiro256 generator from a seed and the name of its use */
lab_random lab_random_from(uint64_t seed, const char *purpose) {
  lab_random random;
  uint64_t x = seed;

  for (const char *c = purpose; *c != '\0'; ++c) {
    x = (x ^ (uint8_t)*c) * 0x100000001b3ull;
  }

  for (uint32_t i = 0u; i < 4u; ++i) {
    x += 0x9e3779b97f4a7c15ull;

    uint64_t z = x;

    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    random.state[i] = z ^ (z >> 31);
  }

  return random;
}

static uint64_t turn(uint64_t x, unsigned by) { return x << by | x >> (64u - by); }

uint64_t lab_random_next(lab_random *random) {
  uint64_t *s = random->state;
  uint64_t out = turn(s[1] * 5u, 7u) * 9u;
  uint64_t t = s[1] << 17;

  s[2] ^= s[0];
  s[3] ^= s[1];
  s[1] ^= s[2];
  s[0] ^= s[3];
  s[2] ^= t;
  s[3] = turn(s[3], 45u);

  return out;
}

uint32_t lab_random_below(lab_random *random, uint32_t bound) {
  return bound == 0u ? 0u : (uint32_t)(((lab_random_next(random) >> 32) * bound) >> 32);
}

uint64_t lab_random_span(lab_random *random, uint64_t most) {
  return most == 0u ? 0u : lab_random_next(random) % (most + 1u);
}

int lab_random_chance(lab_random *random, double share) {
  if (share <= 0.0) {
    return 0;
  }

  return (double)(lab_random_next(random) >> 11) < share * 9007199254740992.0;
}

void lab_random_fill(lab_random *random, void *out, size_t len) {
  uint8_t *at = (uint8_t *)out;

  while (len > 0u) {
    uint64_t word = lab_random_next(random);

    for (uint32_t i = 0u; i < 8u && len > 0u; ++i, --len) {
      *at++ = (uint8_t)(word >> (8u * i));
    }
  }
}

uint64_t lab_now_us(void) {
  struct timespec now;

  (void)clock_gettime(CLOCK_MONOTONIC, &now);

  return (uint64_t)now.tv_sec * LAB_SECOND + (uint64_t)now.tv_nsec / 1000u;
}

void lab_sleep_us(uint64_t us) {
  struct timespec wait = { (time_t)(us / LAB_SECOND), (long)(us % LAB_SECOND) * 1000 };

  (void)nanosleep(&wait, NULL);
}

void lab_wall_time(char out[32]) {
  time_t now = time(NULL);
  struct tm utc;

  (void)gmtime_r(&now, &utc);
  (void)strftime(out, 32u, "%Y-%m-%dT%H:%M:%SZ", &utc);
}
