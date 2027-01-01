/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Which instruments work on this computer. That a compiler accepts an option
 * proves little: some of them build programs that never end. So each instrument
 * gets a small program with a fault, and it works when it notices the fault.
 */
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "platform.h"

#define PATIENCE (15u * LAB_SECOND)
#define WORDS 12u
#define FLAGS 3u

typedef struct {
  const char *what;
  const char *flags[FLAGS];
  const char *fault;             /* The program */
  const char *sign;              /* What is said about the fault */
  int by_compiler;               /* It is found while compiling, and nothing runs */
  const char *const *runner;     /* What the program runs under, or NULL */
} instrument_kind;

#ifdef __APPLE__
static const char *const CHECKER[] = { "/usr/bin/leaks", "--atExit", "--", NULL };
#define CHECKER_SIGN "1 leak for"
#else
static const char *const CHECKER[] = { "/usr/bin/valgrind", "--leak-check=full", "--error-exitcode=9", NULL };
#define CHECKER_SIGN "definitely lost: 77 bytes"
#endif

static const instrument_kind KINDS[] = {
  { "errors in the use of memory", { "-fsanitize=address" }, "#include <stdlib.h>\nint main(int c, char **v) { char *p = malloc(8); (void)v; p[7 + c] = 1; return p[0]; }\n", "heap-buffer-overflow", 0, NULL },
  { "undefined behaviour", { "-fsanitize=undefined", "-fno-sanitize-recover=all" }, "int main(int c, char **v) { (void)v; return 0x7fffffff + c > 0; }\n", "signed integer overflow", 0, NULL },
  { "races between threads", { "-fsanitize=thread" },
    "#include <pthread.h>\nstatic int g;\nstatic void *add(void *a) { for (int i = 0; i < 9999; ++i) { ++g; } return a; }\n"
    "int main(void) { pthread_t t; pthread_create(&t, 0, add, 0); add(0); pthread_join(t, 0); return 0; }\n", "data race", 0, NULL },
  { "memory that is never given back", { NULL },
    "#include <stdlib.h>\n#include <string.h>\nstatic void lose(void) { char *volatile p = malloc(77); memset(p, 1, 77); p = 0; }\nint main(void) { lose(); return 0; }\n", CHECKER_SIGN, 0, CHECKER },
  { "analysis without running", { "--analyze", "-Xclang", "-analyzer-output=text" }, "int main(int c, char **v) { int *p = 0; (void)v; if (c > 1) { *p = 1; } return 0; }\n", "null pointer", 1, NULL },
  { "places reached in the code", { "-fsanitize-coverage=trace-pc-guard" },
    "#include <stdint.h>\n#include <stdio.h>\n#define PLAIN __attribute__((no_sanitize(\"coverage\")))\n"
    "PLAIN void __sanitizer_cov_trace_pc_guard_init(uint32_t *a, uint32_t *b) { while (a < b) { *a++ = 1; } }\n"
    "PLAIN void __sanitizer_cov_trace_pc_guard(uint32_t *g) { if (*g != 0) { *g = 0; puts(\"reached\"); } }\nint main(void) { return 0; }\n", "reached", 0, NULL },
  { "a search engine of the compiler", { "-fsanitize=fuzzer" },
    "#include <stddef.h>\n#include <stdint.h>\n#include <stdlib.h>\nint LLVMFuzzerTestOneInput(const uint8_t *d, size_t n) { if (n > 1 && d[0] == 'P') { abort(); } return 0; }\n", "deadly signal", 0, NULL }
};

/* The first that notices the fault is named */
static const char *const COMPILERS[] = { "/usr/bin/clang", "/opt/homebrew/opt/llvm/bin/clang", "/usr/local/opt/llvm/bin/clang", "/usr/bin/gcc" };

static int says(const char *const *argv, const char *folder, const char *sign, int *ended) {
  char room[LAB_PATH_BYTES + 8u];
  char why[256] = "";
  char *said = NULL;

  (void)lab_format(room, sizeof(room), "TMPDIR=%s", folder);

  const char *const env[] = { "PATH=/usr/bin:/bin", "LC_ALL=C", room, NULL };
  const process_plan plan = { "instrument", argv, env, folder, NULL, { .memory = 2048ull << 20, .processor = 30u, .open_files = 256u, .output = 256u << 10 }, 0, NULL, 0u };
  int status = process_run(&plan, PATIENCE, &said, why);
  int found = said != NULL && sign != NULL && strstr(said, sign) != NULL;

  *ended = status == 0;
  lab_free(said);

  return found;
}

static int notices(const instrument_kind *kind, const char *compiler, const char *folder) {
  char source[LAB_PATH_BYTES];
  char program[LAB_PATH_BYTES];
  const char *words[WORDS] = { compiler, "-g", "-O0", "-pthread" };
  uint32_t count = 4u;
  int ended = 0;

  lab_join(source, folder, "fault.c");
  lab_join(program, folder, "fault");
  (void)unlink(program);

  if (lab_write_file(source, kind->fault, strlen(kind->fault), 0600u) != 0) {
    return 0;
  }

  for (uint32_t i = 0u; i < FLAGS && kind->flags[i] != NULL; ++i) {
    words[count++] = kind->flags[i];
  }

  words[count++] = source;
  words[count++] = "-o";
  words[count++] = program;

  int found = says(words, folder, kind->sign, &ended);

  if (kind->by_compiler || !ended) {
    return kind->by_compiler && found;
  }

  const char *run[WORDS] = { NULL };

  count = 0u;

  for (uint32_t i = 0u; kind->runner != NULL && kind->runner[i] != NULL; ++i) {
    run[count++] = kind->runner[i];
  }

  run[count] = program;

  return says(run, folder, kind->sign, &ended);
}

uint32_t instruments_look(const char *folder, instrument *out, uint32_t cap) {
  uint32_t count = 0u;

  for (; count < LAB_COUNT(KINDS) && count < cap && !platform_cancelled(); ++count) {
    const instrument_kind *kind = &KINDS[count];
    int missing = kind->runner != NULL && access(kind->runner[0], X_OK) != 0;

    out[count].what = kind->what;
    out[count].state = WALL_NO;
    (void)lab_format(out[count].how, sizeof(out[count].how), "%s%s", missing ? kind->runner[0] : "no compiler here builds one that notices a planted fault", missing ? " is not installed" : "");

    for (uint32_t i = 0u; !missing && out[count].state == WALL_NO && i < LAB_COUNT(COMPILERS) && !platform_cancelled(); ++i) {
      if (access(COMPILERS[i], X_OK) == 0 && notices(kind, COMPILERS[i], folder)) {
        out[count].state = WALL_YES;
        (void)lab_format(out[count].how, sizeof(out[count].how), "%s%s%s", COMPILERS[i], kind->runner != NULL ? " and " : "", kind->runner != NULL ? kind->runner[0] : "");
      }
    }
  }

  return count;
}
