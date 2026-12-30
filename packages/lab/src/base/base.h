/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Ground of the laboratory: bounded memory, growing text, random numbers that
 * repeat, files, and clocks. It knows nothing of PUDN or of experiments.
 */
#ifndef LAB_BASE_H
#define LAB_BASE_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define LAB_VERSION "1.1.0"
#define LAB_PATH_BYTES 1024u
#define LAB_COUNT(list) (sizeof(list) / sizeof((list)[0]))
#define LAB_MS 1000ull
#define LAB_SECOND 1000000ull

/*
 * Memory comes from one budget. Running out ends the program after its cleanup
 * hooks ran, so no caller has to handle it and no experiment can take the machine.
 */
void *lab_alloc(size_t count, size_t size);
void *lab_grow(void *memory, size_t count, size_t size);
void lab_free(void *memory);
char *lab_copy(const char *text);
size_t lab_memory_used(void);
void lab_memory_budget(size_t bytes);

/* Stop everything: say why, run the hooks last in first out, and leave with status 3 */
void lab_die(const char *format, ...) __attribute__((format(printf, 1, 2), noreturn));
void lab_at_end(void (*hook)(void));
void lab_run_hooks(void);

/* Somebody asked for an orderly end. Whatever takes long looks at this. */
void lab_stop(void);
int lab_stopping(void);

typedef struct {
  char *data;
  size_t len;
  size_t cap;
} lab_text;

void lab_put(lab_text *text, const void *data, size_t len);
void lab_puts(lab_text *text, const char *more);
void lab_printf(lab_text *text, const char *format, ...) __attribute__((format(printf, 2, 3)));
void lab_text_free(lab_text *text);
/* What a terminal or a table could take for a command is replaced */
void lab_clean(char *text);
int lab_format(char *out, size_t cap, const char *format, ...) __attribute__((format(printf, 3, 4)));

void lab_hex(const uint8_t *data, size_t len, char *out);
/* Reads len bytes from twice as many characters */
int lab_unhex(const char *text, size_t len, uint8_t *out);

/* The same seed and purpose give the same numbers on every system */
typedef struct {
  uint64_t state[4];
} lab_random;

lab_random lab_random_from(uint64_t seed, const char *purpose);
uint64_t lab_random_next(lab_random *random);
uint32_t lab_random_below(lab_random *random, uint32_t bound);
uint64_t lab_random_span(lab_random *random, uint64_t most);
int lab_random_chance(lab_random *random, double share);
void lab_random_fill(lab_random *random, void *out, size_t len);

uint64_t lab_now_us(void);
void lab_sleep_us(uint64_t us);
void lab_wall_time(char out[32]);

/* All return 0 when they worked */
int lab_read_file(const char *path, size_t most, char **data, size_t *len);
int lab_write_file(const char *path, const void *data, size_t len, unsigned mode);
int lab_make_folder(const char *path);
int lab_remove_tree(const char *path);
int lab_copy_file(const char *from, const char *to);
int lab_same_file(const char *one, const char *other);
int lab_exists(const char *path);
/* The path without links and dots. Fails when it is not there or is longer than a path may be here. */
int lab_real_path(const char *path, char out[LAB_PATH_BYTES]);
int64_t lab_file_size(const char *path);
void lab_join(char out[LAB_PATH_BYTES], const char *folder, const char *name);

#endif
