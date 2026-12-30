/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * A search for inputs that break a parser. Inputs are changed copies of known
 * ones; one that reaches code nothing reached before is kept and changed in
 * turn. The target is another program, so whatever it does ends only itself.
 */
#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "digest.h"
#include "security.h"

#define BATCH 1024u
#define EDGES 65536u
#define CORPUS_MOST 4096u
#define FINDINGS_MOST 64u
#define SHORTEN_TRIES 300u
#define HANG (10u * LAB_SECOND)
#define HOW EVIDENCE_PROCESS

typedef struct {
  uint8_t *data;
  size_t len;
} input;

typedef struct {
  const fuzz_plan *plan;
  lab_random random;
  input corpus[CORPUS_MOST];
  uint32_t corpus_count;
  char seen[CORPUS_MOST][65];
  uint32_t seen_count;
  char findings[FINDINGS_MOST][65];
  fuzz_counts counts;
  char batch[LAB_PATH_BYTES];
  char map[LAB_PATH_BYTES];
  char trial[LAB_PATH_BYTES];
} search;

/* Changes. Each takes the input in place, with room for cap bytes, and gives the new length. */
typedef size_t (*change)(search *s, uint8_t *data, size_t len, size_t cap);

static size_t place(search *s, size_t len) { return len > 0u ? lab_random_below(&s->random, (uint32_t)len) : 0u; }

static size_t flip_bit(search *s, uint8_t *data, size_t len, size_t cap) {
  (void)cap;

  if (len > 0u) {
    data[place(s, len)] ^= (uint8_t)(1u << lab_random_below(&s->random, 8u));
  }

  return len;
}

static size_t any_byte(search *s, uint8_t *data, size_t len, size_t cap) {
  (void)cap;

  if (len > 0u) {
    data[place(s, len)] = (uint8_t)lab_random_next(&s->random);
  }

  return len;
}

static size_t insert(uint8_t *data, size_t len, size_t cap, size_t at, const uint8_t *more, size_t count) {
  if (len + count > cap) {
    return len;
  }

  memmove(data + at + count, data + at, len - at);
  memcpy(data + at, more, count);

  return len + count;
}

static size_t add_bytes(search *s, uint8_t *data, size_t len, size_t cap) {
  uint8_t more[32];
  size_t count = 1u + lab_random_below(&s->random, sizeof(more));

  if (lab_random_below(&s->random, 2u) == 0u) {
    memset(more, (int)lab_random_below(&s->random, 256u), sizeof(more));
  } else {
    lab_random_fill(&s->random, more, sizeof(more));
  }

  return insert(data, len, cap, place(s, len + 1u), more, count);
}

static size_t drop_bytes(search *s, uint8_t *data, size_t len, size_t cap) {
  size_t at = place(s, len);
  size_t count = len > at ? 1u + lab_random_below(&s->random, (uint32_t)(len - at)) : 0u;

  (void)cap;
  memmove(data + at, data + at + count, len - at - count);

  return len - count;
}

static size_t repeat_part(search *s, uint8_t *data, size_t len, size_t cap) {
  uint8_t part[256];
  size_t at = place(s, len);
  size_t count = len - at < sizeof(part) ? len - at : sizeof(part);

  memcpy(part, data + at, count);

  for (uint32_t times = 1u + lab_random_below(&s->random, 8u); times > 0u; --times) {
    len = insert(data, len, cap, at, part, count);
  }

  return len;
}

/* Numbers at the borders of what a type can hold, in either order of bytes */
static size_t border_number(search *s, uint8_t *data, size_t len, size_t cap) {
  static const uint64_t BORDERS[] = {
    0u, 1u, 0x7fu, 0x80u, 0xffu, 0x100u, 0x7fffu, 0x8000u, 0xffffu, 0x10000u, 0x7fffffffu, 0x80000000u, 0xffffffffu, 0x100000000ull, 0x7fffffffffffffffull, 0xffffffffffffffffull
  };
  uint64_t number = BORDERS[lab_random_below(&s->random, LAB_COUNT(BORDERS))] - lab_random_below(&s->random, 2u);
  size_t width = (size_t)1u << lab_random_below(&s->random, 4u);
  int large_first = (int)lab_random_below(&s->random, 2u);

  (void)cap;

  if (len >= width) {
    size_t at = place(s, len - width + 1u);

    for (size_t i = 0u; i < width; ++i) {
      data[at + i] = (uint8_t)(number >> (8u * (large_first ? width - 1u - i : i)));
    }
  }

  return len;
}

static size_t written_number(search *s, uint8_t *data, size_t len, size_t cap) {
  static const char *const NUMBERS[] = { "0", "-1", "65536", "4294967296", "18446744073709551616", "1e999", "0.5", "00" };
  size_t at = place(s, len);

  while (at < len && (data[at] < '0' || data[at] > '9')) {
    ++at;
  }

  size_t end = at;

  while (end < len && data[end] >= '0' && data[end] <= '9') {
    ++end;
  }

  if (end == at) {
    return len;
  }

  const char *number = NUMBERS[lab_random_below(&s->random, LAB_COUNT(NUMBERS))];

  memmove(data + at, data + end, len - end);

  return insert(data, len - (end - at), cap, at, (const uint8_t *)number, strlen(number));
}

static size_t known_word(search *s, uint8_t *data, size_t len, size_t cap) {
  static const char *const WORDS[] = {
    "\"", "{", "}", "[", "]", "\\u0000", "\\ud800", "null", "true", "../", "/", "%00", "%2e%2e", "&peer=", "&relay=", "&web=", "pudn://v1/", "Content-Length: ", "Transfer-Encoding: chunked",
    "Range: bytes=0-", "\r\n\r\n", "\r\n", "PSW2", "PRL2", "PDR1", "ftyp", "moov", "mdat", "stco", "co64", "-->", "WEBVTT", "\xef\xbb\xbf", "\xff\xfe", "blockSize", "totalSize", "digestHex", "files", "blocks"
  };
  const char *word = WORDS[lab_random_below(&s->random, LAB_COUNT(WORDS))];

  return insert(data, len, cap, place(s, len + 1u), (const uint8_t *)word, strlen(word));
}

/* The beginning of this one and the end of another */
static size_t cross(search *s, uint8_t *data, size_t len, size_t cap) {
  const input *other = &s->corpus[lab_random_below(&s->random, s->corpus_count)];
  size_t keep = place(s, len + 1u);
  size_t from = place(s, other->len + 1u);
  size_t count = other->len - from < cap - keep ? other->len - from : cap - keep;

  memcpy(data + keep, other->data + from, count);

  return keep + count;
}

static const change CHANGES[] = { flip_bit, any_byte, add_bytes, drop_bytes, repeat_part, border_number, written_number, known_word, cross };

/* Running the target */

/* Asked once, before the first program starts, because some systems allow it only then */
const char *fuzz_open_to_all(void) {
  static int asked;
  static int walled;
  static char why[256];

  if (!asked) {
    asked = 1;
    walled = isolation_strict(why) == 0;
  }

  return walled ? NULL : why;
}

/* The time is for one input, and a batch says a character after each */
static process_state wait_for_inputs(lab_process *p) {
  size_t before = 0u;
  size_t len = 0u;
  process_state state;

  do {
    before = len;
    state = process_wait(p, HANG);
    lab_free(process_output(p, &len));
  } while (state == PROCESS_RUNNING && len > before && !platform_cancelled());

  return state;
}

static process_state run_target(const char *program, const char *const args[4], const char *folder, char **said, int *status) {
  const char *argv[] = { program, args[0], args[1], args[2], args[3], NULL };
  char room[LAB_PATH_BYTES + 16u];
  const char *const env[] = { "PATH=/usr/bin:/bin", "ASAN_OPTIONS=detect_leaks=0:allocator_may_return_null=1", "UBSAN_OPTIONS=print_stacktrace=1", room, NULL };
  const process_plan plan = { "fuzz target", argv, env, folder, NULL, { .memory = 2048ull << 20, .processor = 120u, .open_files = 256u, .file_bytes = 0u, .output = 256u << 10 }, fuzz_open_to_all() == NULL };
  char why[256] = "";
  size_t len = 0u;

  (void)lab_format(room, sizeof(room), "FUZZ_FOLDER=%s", folder);

  lab_process *p = process_start(&plan, why);

  if (p == NULL) {
    *said = lab_copy(why);
    *status = 2;

    return PROCESS_EXITED;
  }

  process_state state = wait_for_inputs(p);

  if (state == PROCESS_RUNNING) {
    process_kill(p);
  }

  *said = process_output(p, &len);
  *status = process_status(p);
  process_free(p);

  return state;
}

/* What went wrong, without addresses and numbers, so that the same bug always reads the same */
static void sign(process_state state, int status, const char *said, char signature[65], char plain[200]) {
  static const char *const SIGNS[] = { "broken promise: ", "ERROR: AddressSanitizer: ", "runtime error: ", "ERROR: UndefinedBehaviorSanitizer: ", NULL };
  lab_text text = { NULL, 0u, 0u };
  const char *what = NULL;

  for (uint32_t i = 0u; what == NULL && SIGNS[i] != NULL; ++i) {
    what = strstr(said, SIGNS[i]);
    what = what != NULL ? what + strlen(SIGNS[i]) : NULL;
  }

  if (state == PROCESS_RUNNING) {
    lab_puts(&text, "it did not end in time");
  } else if (what != NULL) {
    for (; *what != '\0' && *what != '\n' && text.len < 100u && strncmp(what, " on ", 4u) != 0 && strncmp(what, "0x", 2u) != 0; ++what) {
      if (*what < '0' || *what > '9') {
        lab_put(&text, what, 1u);
      }
    }
  } else {
    lab_printf(&text, "%s with %d", PROCESS_STATE_NAMES[state], status);
  }

  /* The innermost functions tell two bugs of one sort apart */
  const char *frame = said;

  for (uint32_t depth = 0u; state != PROCESS_RUNNING && depth < 3u && (frame = strstr(frame, " in ")) != NULL;) {
    size_t len = strcspn(frame += 4, " \n(+");

    if (len > 0u && strncmp(frame, "__", 2u) != 0 && strncmp(frame, "fuzz_broken", 11u) != 0 && strncmp(frame, "abort", 5u) != 0 && strncmp(frame, "pthread_kill", 12u) != 0) {
      lab_printf(&text, "; %.*s", (int)(len < 60u ? len : 60u), frame);
      ++depth;
    }
  }

  (void)lab_format(plain, 200u, "%.199s", text.data);
  lab_clean(plain);
  sha256_hex(text.data, text.len, signature);
  lab_text_free(&text);
}

int fuzz_replay(const char *program, const char *target, const char *path, const char *folder, char signature[65], char plain[200]) {
  const char *const args[4] = { "--one", target, path, NULL };
  char *said = NULL;
  int status = 0;
  process_state state = run_target(program, args, folder, &said, &status);
  int broken = state != PROCESS_EXITED || (status != 0 && status != 2);

  if (broken) {
    sign(state, status, said, signature, plain);
  } else {
    (void)lab_format(plain, 200u, "%.199s", status == 2 ? said : "survived");
    lab_clean(plain);
  }

  lab_free(said);

  return broken ? 1 : status == 2 ? -1 : 0;
}

char *fuzz_targets(const char *program, const char *folder) {
  const char *const args[4] = { "--list", NULL, NULL, NULL };
  char *said = NULL;
  int status = 0;

  if (run_target(program, args, folder, &said, &status) != PROCESS_EXITED || status != 0) {
    lab_free(said);

    return NULL;
  }

  return said;
}

/* Corpus */

static int is_new(search *s, const uint8_t *data, size_t len) {
  char digest[65];

  sha256_hex(data, len, digest);

  for (uint32_t i = 0u; i < s->seen_count; ++i) {
    if (strcmp(s->seen[i], digest) == 0) {
      return 0;
    }
  }

  if (s->seen_count < CORPUS_MOST) {
    memcpy(s->seen[s->seen_count++], digest, 65u);
  }

  return 1;
}

static int keep(search *s, const uint8_t *data, size_t len) {
  if (s->corpus_count >= CORPUS_MOST || !is_new(s, data, len)) {
    return 0;
  }

  input *i = &s->corpus[s->corpus_count++];

  i->data = (uint8_t *)lab_alloc(len + 1u, 1u);
  i->len = len;
  memcpy(i->data, data, len);

  return 1;
}

static int by_name(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

/* In the order of their names, as folders are read in any order and a seed must repeat */
static void load_corpus(search *s) {
  char **names = (char **)lab_alloc(CORPUS_MOST, sizeof(char *));
  uint32_t count = 0u;
  DIR *dir = s->plan->corpus != NULL ? opendir(s->plan->corpus) : NULL;
  struct dirent *e;

  while (dir != NULL && count < CORPUS_MOST && (e = readdir(dir)) != NULL) {
    if (e->d_name[0] != '.') {
      names[count++] = lab_copy(e->d_name);
    }
  }

  if (dir != NULL) {
    closedir(dir);
  }

  qsort(names, count, sizeof(char *), by_name);

  for (uint32_t i = 0u; i < count; ++i) {
    char path[LAB_PATH_BYTES];
    char *data = NULL;
    size_t len = 0u;

    lab_join(path, s->plan->corpus, names[i]);

    if (lab_read_file(path, s->plan->largest, &data, &len) == 0) {
      (void)keep(s, (const uint8_t *)data, len);
      lab_free(data);
    }

    lab_free(names[i]);
  }

  lab_free(names);

  if (s->corpus_count == 0u) {
    (void)keep(s, (const uint8_t *)"\n", 1u);
  }
}

/* Findings */

static void shorten(search *s, uint8_t *data, size_t *len, const char *signature) {
  uint32_t tries = 0u;

  for (size_t part = *len / 2u; part > 0u; part /= 2u) {
    for (size_t at = 0u; at + part <= *len && tries < SHORTEN_TRIES && !platform_cancelled();) {
      uint8_t *less = (uint8_t *)lab_alloc(*len, 1u);
      char other[65] = "";
      char plain[200];

      memcpy(less, data, at);
      memcpy(less + at, data + at + part, *len - at - part);
      ++tries;

      if (lab_write_file(s->trial, less, *len - part, 0600u) == 0 && fuzz_replay(s->plan->program, s->plan->target, s->trial, s->plan->folder, other, plain) == 1 &&
          strcmp(other, signature) == 0) {
        *len -= part;
        memcpy(data, less, *len);
      } else {
        at += part;
      }

      lab_free(less);
    }
  }
}

static void save_finding(search *s, uint8_t *data, size_t len, uint64_t run, lab_result *result) {
  char signature[65] = "";
  char again[65] = "";
  char plain[200] = "";
  char folder[LAB_PATH_BYTES];
  char path[LAB_PATH_BYTES];
  char leaf[96];
  size_t before = len;

  if (lab_write_file(s->trial, data, len, 0600u) != 0 || fuzz_replay(s->plan->program, s->plan->target, s->trial, s->plan->folder, signature, plain) != 1) {
    result_check(result, s->plan->target, CHECK_INCONCLUSIVE, HOW, "input %llu ended the target, but not when it ran alone", (unsigned long long)run);

    return;
  }

  for (uint32_t i = 0u; i < s->counts.findings; ++i) {
    if (strcmp(s->findings[i], signature) == 0) {
      s->counts.repeats++;

      return;
    }
  }

  if (s->counts.findings >= FINDINGS_MOST) {
    return;
  }

  memcpy(s->findings[s->counts.findings++], signature, 65u);

  /* A hang takes its whole time at every try, so it stays as it is */
  if (strncmp(plain, "it did not end", 14u) != 0) {
    shorten(s, data, &len, signature);
  }

  lab_join(folder, s->plan->folder, "findings");
  (void)lab_make_folder(folder);
  (void)lab_format(leaf, sizeof(leaf), "%s-%.12s", s->plan->target, signature);
  lab_join(path, folder, leaf);
  (void)lab_write_file(path, data, len, 0600u);

  int repeats = fuzz_replay(s->plan->program, s->plan->target, path, s->plan->folder, again, plain) == 1 && strcmp(again, signature) == 0;
  json *about = json_new(JSON_OBJECT);
  char digest[65];
  char system[128];
  char machine[64];
  uint32_t processors = 0u;
  uint64_t memory = 0u;
  lab_text text = { NULL, 0u, 0u };

  sha256_hex(data, len, digest);
  platform_describe(system, machine, &processors, &memory);
  json_set(about, "target", json_text(s->plan->target));
  json_set(about, "what", json_text(plain));
  json_set(about, "signature", json_text(signature));
  json_set(about, "input", json_text(digest));
  json_set(about, "bytes", json_whole(len));
  json_set(about, "bytesFound", json_whole(before));
  json_set(about, "seed", json_whole(s->plan->seed));
  json_set(about, "run", json_whole(run));
  json_set(about, "repeats", json_yes(repeats));
  json_set(about, "system", json_text(system));
  json_set(about, "machine", json_text(machine));
  json_set(about, "laboratory", json_text(LAB_VERSION));
  json_write(&text, about, 1);
  (void)lab_format(leaf, sizeof(leaf), "%s-%.12s.json", s->plan->target, signature);
  lab_join(path, folder, leaf);
  (void)lab_write_file(path, text.data, text.len, 0600u);
  lab_text_free(&text);
  json_free(about);
  result_check(result, s->plan->target, CHECK_FAILED, HOW, "%s; findings/%s-%.12s, %zu bytes, %s", plain, s->plan->target, signature, len, repeats ? "repeats" : "does not always repeat");
}

/* The search */

static size_t make_input(search *s, uint8_t *out, size_t cap) {
  /* Half of the time one of the latest, as they stand where nobody has looked yet */
  uint32_t latest = s->corpus_count < 8u ? s->corpus_count : 8u;
  uint32_t which = lab_random_below(&s->random, 2u) == 0u ? s->corpus_count - 1u - lab_random_below(&s->random, latest) : lab_random_below(&s->random, s->corpus_count);
  const input *from = &s->corpus[which];
  size_t len = from->len < cap ? from->len : cap;

  memcpy(out, from->data, len);

  for (uint32_t times = 1u + lab_random_below(&s->random, 6u); times > 0u; --times) {
    len = CHANGES[lab_random_below(&s->random, LAB_COUNT(CHANGES))](s, out, len, cap);
  }

  return len;
}

/* Runs a batch to its end, going on behind every input that ends the target. -1 when it cannot run at all. */
static int run_batch(search *s, input *inputs, uint32_t count, lab_result *result) {
  const char *const args[4] = { "--batch", s->plan->target, s->batch, s->map };
  uint32_t from = 0u;

  while (from < count && !platform_cancelled()) {
    lab_text all = { NULL, 0u, 0u };
    char *said = NULL;
    int status = 0;
    uint32_t done = 0u;

    for (uint32_t i = from; i < count; ++i) {
      uint8_t head[4] = { (uint8_t)(inputs[i].len >> 24), (uint8_t)(inputs[i].len >> 16), (uint8_t)(inputs[i].len >> 8), (uint8_t)inputs[i].len };

      lab_put(&all, head, sizeof(head));
      lab_put(&all, inputs[i].data, inputs[i].len);
    }

    int written = lab_write_file(s->batch, all.data, all.len, 0600u);

    lab_text_free(&all);

    process_state state = written == 0 ? run_target(s->plan->program, args, s->plan->folder, &said, &status) : PROCESS_EXITED;

    for (; said != NULL && from + done < count && (said[done] == '.' || said[done] == 'n'); ++done) {
      if (said[done] == 'n' && keep(s, inputs[from + done].data, inputs[from + done].len)) {
        s->counts.interesting++;
      }
    }

    lab_free(said);

    if (written != 0 || (state == PROCESS_EXITED && status == 2 && done == 0u)) {
      return -1;
    }

    s->counts.runs += done;
    from += done;

    if (from < count) {
      s->counts.runs++;
      save_finding(s, inputs[from].data, inputs[from].len, s->counts.runs, result);
      ++from;
    }
  }

  return 0;
}

static uint32_t edges_of(const search *s) {
  char *map = NULL;
  size_t len = 0u;
  uint32_t edges = 0u;

  if (lab_read_file(s->map, EDGES, &map, &len) == 0) {
    for (size_t i = 0u; i < len; ++i) {
      edges += map[i] != 0;
    }

    lab_free(map);
  }

  return edges;
}

/* What was kept goes to the corpus of the project, for the next search to begin from */
static void grow_corpus(const search *s, uint32_t first) {
  for (uint32_t i = first; i < s->corpus_count; ++i) {
    char digest[65];
    char leaf[24];
    char path[LAB_PATH_BYTES];

    sha256_hex(s->corpus[i].data, s->corpus[i].len, digest);
    (void)lab_format(leaf, sizeof(leaf), "%.16s", digest);
    lab_join(path, s->plan->corpus, leaf);
    (void)lab_write_file(path, s->corpus[i].data, s->corpus[i].len, 0644u);
  }
}

int fuzz_run(const fuzz_plan *plan, lab_result *result, fuzz_counts *counts) {
  search *s = (search *)lab_alloc(1u, sizeof(*s));
  char purpose[96];
  uint64_t end = plan->time > 0u ? lab_now_us() + plan->time : UINT64_MAX;
  input *batch = (input *)lab_alloc(BATCH, sizeof(input));
  int rc = 0;

  s->plan = plan;
  (void)lab_format(purpose, sizeof(purpose), "fuzz %s", plan->target);
  s->random = lab_random_from(plan->seed, purpose);
  lab_join(s->batch, plan->folder, "batch");
  lab_join(s->map, plan->folder, "map");
  lab_join(s->trial, plan->folder, "trial");
  (void)lab_remove_tree(s->map);
  load_corpus(s);

  uint32_t known = s->corpus_count;

  /* First what is known, so that only what is new counts as interesting afterwards */
  for (uint32_t at = 0u; rc == 0 && at < known; at += BATCH) {
    rc = run_batch(s, s->corpus + at, known - at < BATCH ? known - at : BATCH, result);
  }

  for (uint32_t i = 0u; i < BATCH; ++i) {
    batch[i].data = (uint8_t *)lab_alloc(plan->largest, 1u);
  }

  while (rc == 0 && s->counts.runs < plan->runs && lab_now_us() < end && !platform_cancelled()) {
    for (uint32_t i = 0u; i < BATCH; ++i) {
      batch[i].len = make_input(s, batch[i].data, plan->largest);
    }

    rc = run_batch(s, batch, BATCH, result);
  }

  for (uint32_t i = 0u; i < BATCH; ++i) {
    lab_free(batch[i].data);
  }

  lab_free(batch);

  if (plan->grows && plan->corpus != NULL) {
    (void)lab_make_folder(plan->corpus);
    grow_corpus(s, known);
  }

  s->counts.corpus = s->corpus_count;
  s->counts.edges = edges_of(s);

  if (rc != 0) {
    result_check(result, plan->target, CHECK_ENVIRONMENT, HOW, "the fuzz program does not run this target");
  } else if (s->counts.findings == 0u) {
    result_check(result, plan->target, platform_cancelled() ? CHECK_NOT_EXECUTED : CHECK_PASSED, HOW, "%llu inputs, %u places in the code reached, nothing broke",
                 (unsigned long long)s->counts.runs, s->counts.edges);
  }

  *counts = s->counts;

  for (uint32_t i = 0u; i < s->corpus_count; ++i) {
    lab_free(s->corpus[i].data);
  }

  (void)lab_remove_tree(s->batch);
  (void)lab_remove_tree(s->map);
  (void)lab_remove_tree(s->trial);
  lab_free(s);

  return rc;
}
