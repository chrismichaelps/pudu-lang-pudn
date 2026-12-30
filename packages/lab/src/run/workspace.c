/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Workspaces: where everything goes that the laboratory makes.
 */
#include <dirent.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "run.h"

#define MARK "pssl-workspace.json"
#define RUNS_MOST 100000u

static int is_empty(const char *path) {
  DIR *dir = opendir(path);
  struct dirent *e;
  int empty = 1;

  while (dir != NULL && empty && (e = readdir(dir)) != NULL) {
    empty = strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0;
  }

  if (dir != NULL) {
    closedir(dir);
  }

  return empty;
}

int workspace_open(lab_workspace *w, const char *folder, char why[256]) {
  char mark[LAB_PATH_BYTES];
  char reason[160] = "";

  if (lab_make_folder(folder) != 0 || lab_real_path(folder, w->folder) != 0) {
    (void)lab_format(why, 256u, "the workspace %.180s cannot be made", folder);

    return -1;
  }

  lab_join(mark, w->folder, MARK);

  if (!lab_exists(mark)) {
    if (!is_empty(w->folder)) {
      (void)lab_format(why, 256u, "%.180s holds other files and is no workspace", folder);

      return -1;
    }

    static const char TEXT[] = "{\n  \"schema\": 1,\n  \"about\": \"Workspace of the PUDN laboratory\"\n}\n";

    if (lab_write_file(mark, TEXT, sizeof(TEXT) - 1u, 0600u) != 0) {
      (void)lab_format(why, 256u, "nothing can be written to %.180s", folder);

      return -1;
    }
  }

  json *about = json_load(mark, reason);
  int known = about != NULL && json_num(about, "schema", 0.0) == 1.0;

  json_free(about);

  if (!known) {
    (void)lab_format(why, 256u, "%.180s was made by another version", folder);
  }

  return known ? 0 : -1;
}

int workspace_run(const lab_workspace *w, const char *name, char out[LAB_PATH_BYTES], char why[256]) {
  char runs[LAB_PATH_BYTES];
  char now[32];
  char day[20];
  size_t used = 0u;

  lab_wall_time(now);

  /* 2026-01-02T03:04:05Z becomes 20260102-030405, which sorts by time */
  for (const char *c = now; *c != '\0' && used + 1u < sizeof(day); ++c) {
    if (*c >= '0' && *c <= '9') {
      day[used++] = *c;
    } else if (*c == 'T') {
      day[used++] = '-';
    }
  }

  day[used] = '\0';
  lab_join(runs, w->folder, "runs");

  if (lab_make_folder(runs) != 0) {
    (void)lab_format(why, 256u, "the folder of the runs cannot be made");

    return -1;
  }

  for (uint32_t i = 1u; i < 10000u; ++i) {
    char leaf[128];

    (void)lab_format(leaf, sizeof(leaf), i == 1u ? "%s-%.64s" : "%s-%.64s-%u", day, name, i);
    lab_join(out, runs, leaf);

    if (mkdir(out, 0700) == 0) {
      return 0;
    }
  }

  (void)lab_format(why, 256u, "no folder can be made for the run");

  return -1;
}

void workspace_note(const lab_workspace *w, const char *format, ...) {
  char path[LAB_PATH_BYTES];
  char line[512];
  char now[32];
  va_list args;

  va_start(args, format);
  (void)vsnprintf(line, sizeof(line), format, args);
  va_end(args);
  lab_clean(line);
  lab_wall_time(now);
  lab_join(path, w->folder, "actions.log");

  FILE *fp = fopen(path, "ae");

  if (fp != NULL) {
    fprintf(fp, "%s %s\n", now, line);
    fclose(fp);
  }
}

clean_counts workspace_clean(const lab_workspace *w, int remove) {
  clean_counts n = { 0u, 0u };
  char runs[LAB_PATH_BYTES];
  struct dirent *e;

  lab_join(runs, w->folder, "runs");

  DIR *dir = opendir(runs);
  char **names = (char **)lab_alloc(RUNS_MOST, sizeof(char *));
  uint32_t count = 0u;

  while (dir != NULL && count < RUNS_MOST && (e = readdir(dir)) != NULL) {
    if (e->d_name[0] != '.') {
      names[count++] = lab_copy(e->d_name);
    }
  }

  if (dir != NULL) {
    closedir(dir);
  }

  for (uint32_t i = 0u; i < count; ++i) {
    char run[LAB_PATH_BYTES];
    char ledger[LAB_PATH_BYTES];

    lab_join(run, runs, names[i]);
    lab_join(ledger, run, "processes");
    n.programs += process_end_leftovers(ledger);

    if (remove && lab_remove_tree(run) == 0) {
      n.runs++;
    }

    lab_free(names[i]);
  }

  lab_free(names);

  return n;
}
