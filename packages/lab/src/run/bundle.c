/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Doing it again: what an experiment ran on, the bundle that carries it to
 * another computer, and the comparison of what happened then and now.
 */
#include <dirent.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "digest.h"
#include "run.h"

#define PART_MOST (8u << 20)

/* The environment */

static int trimmed_file(const char *folder, const char *name, char *out, size_t cap) {
  char path[LAB_PATH_BYTES];
  char *data = NULL;
  size_t len = 0u;

  lab_join(path, folder, name);

  if (lab_read_file(path, 4096u, &data, &len) != 0) {
    return -1;
  }

  (void)lab_format(out, cap, "%.*s", (int)strcspn(data, "\r\n"), data);
  lab_free(data);

  return 0;
}

/* The commit of a branch that is kept in the list of packed references */
static int packed_reference(const char *git, const char *name, char out[80]) {
  char path[LAB_PATH_BYTES];
  char *data = NULL;
  size_t len = 0u;
  size_t wanted = strlen(name);
  int rc = -1;

  lab_join(path, git, "packed-refs");

  if (lab_read_file(path, PART_MOST, &data, &len) != 0) {
    return -1;
  }

  for (const char *line = data; rc != 0 && line != NULL && *line != '\0';) {
    size_t long_as = strcspn(line, "\n");

    if (long_as == 41u + wanted && line[40] == ' ' && memcmp(line + 41, name, wanted) == 0) {
      (void)lab_format(out, 80u, "%.40s", line);
      rc = 0;
    }

    line += long_as + (line[long_as] == '\n');
  }

  lab_free(data);

  return rc;
}

/* The folder of a repository, for a separate checkout as well, and the one with its branches */
static void find_repository(char git[LAB_PATH_BYTES], char common[LAB_PATH_BYTES], const char *at) {
  char text[LAB_PATH_BYTES];

  lab_join(git, at, ".git");

  if (trimmed_file(at, ".git", text, sizeof(text)) == 0 && strncmp(text, "gitdir: ", 8u) == 0) {
    if (text[8] == '/') {
      (void)lab_format(git, LAB_PATH_BYTES, "%s", text + 8);
    } else {
      lab_join(git, at, text + 8);
    }
  }

  (void)lab_format(common, LAB_PATH_BYTES, "%s", git);

  if (trimmed_file(git, "commondir", text, sizeof(text)) == 0) {
    if (text[0] == '/') {
      (void)lab_format(common, LAB_PATH_BYTES, "%s", text);
    } else {
      lab_join(common, git, text);
    }
  }
}

/* The repository above a folder, and the commit it names */
static int repository_of(const char *folder, char root[LAB_PATH_BYTES], char revision[80]) {
  char at[LAB_PATH_BYTES];
  char git[LAB_PATH_BYTES];
  char common[LAB_PATH_BYTES];
  char head[256];

  (void)lab_format(revision, 80u, "unknown");
  root[0] = '\0';

  if (folder == NULL || lab_real_path(folder, at) != 0) {
    return -1;
  }

  for (char *slash = at + strlen(at); slash != NULL && slash != at; slash = strrchr(at, '/')) {
    *slash = '\0';
    find_repository(git, common, at);

    if (trimmed_file(git, "HEAD", head, sizeof(head)) == 0) {
      (void)lab_format(root, LAB_PATH_BYTES, "%s", at);

      if (strncmp(head, "ref: ", 5u) != 0) {
        (void)lab_format(revision, 80u, "%.70s", head);
      } else if (trimmed_file(common, head + 5, revision, 80u) != 0 && packed_reference(common, head + 5, revision) != 0) {
        (void)lab_format(revision, 80u, "unknown");
      }

      return 0;
    }
  }

  return -1;
}

/* Whether that repository has changes git can see */
static void tree_of(const char *root, char out[16]) {
  int pipefd[2];
  pid_t pid;
  char buf[256];
  ssize_t got;
  int changed = 0;
  int status = 0;

  (void)lab_format(out, 16u, "unknown");

  if (root == NULL || root[0] == '\0' || pipe(pipefd) != 0) {
    return;
  }

  pid = fork();

  if (pid == 0) {
    int quiet = open("/dev/null", O_WRONLY);

    (void)dup2(pipefd[1], STDOUT_FILENO);

    if (quiet >= 0) {
      (void)dup2(quiet, STDERR_FILENO);
      (void)close(quiet);
    }

    (void)close(pipefd[0]);
    (void)close(pipefd[1]);
    execl("/usr/bin/git", "git", "-C", root, "status", "--porcelain", (char *)NULL);
    _exit(127);
  }

  (void)close(pipefd[1]);

  if (pid < 0) {
    (void)close(pipefd[0]);

    return;
  }

  while ((got = read(pipefd[0], buf, sizeof(buf))) > 0) {
    changed = 1;
  }

  (void)close(pipefd[0]);

  if (waitpid(pid, &status, 0) < 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
    return;
  }

  (void)lab_format(out, 16u, "%s", changed ? "changed" : "clean");
}

json *environment_json(const run_options *options) {
  json *out = json_new(JSON_OBJECT);
  char system[128];
  char machine[64];
  char revision[80];
  char root[LAB_PATH_BYTES];
  char tree[16];
  char self[LAB_PATH_BYTES];
  char digest[65];
  uint32_t processors = 0u;
  uint64_t memory = 0u;

  platform_describe(system, machine, &processors, &memory);
  (void)repository_of(options->real.adapters, root, revision);
  tree_of(root, tree);
  json_set(out, "system", json_text(system));
  json_set(out, "machine", json_text(machine));
  json_set(out, "processors", json_whole(processors));
  json_set(out, "memoryBytes", json_whole(memory));
  json_set(out, "compiler", json_text(__VERSION__));
#ifdef __OPTIMIZE__
  json_set(out, "build", json_text("optimized"));
#else
  json_set(out, "build", json_text("not optimized"));
#endif
  json_set(out, "revision", json_text(revision));
  json_set(out, "tree", json_text(tree));
  json_set(out, "laboratory", json_text(LAB_VERSION));
  json_set(out, "program", json_text(platform_program(self) == 0 && sha256_file(self, digest) == 0 ? digest : "unreadable"));

  return out;
}

/* Secrets */

static int ends_word(char c) { return c == '\0' || strchr(" \t\r\n\"'<>", c) != NULL; }

void redact(lab_text *out, const char *text, size_t len) {
  static const struct { const char *begins; const char *instead; } SECRETS[] = {
    { "pudn://", "pudn://redacted" }, { "Bearer ", "Bearer redacted" }, { "token=", "token=redacted" }
  };
  const char *home = getenv("HOME");
  size_t home_len = home != NULL && strlen(home) > 1u ? strlen(home) : 0u;

  for (size_t at = 0u; at < len;) {
    size_t skipped = 0u;

    for (uint32_t i = 0u; skipped == 0u && i < LAB_COUNT(SECRETS); ++i) {
      size_t begins = strlen(SECRETS[i].begins);

      if (len - at >= begins && memcmp(text + at, SECRETS[i].begins, begins) == 0) {
        skipped = begins;

        while (at + skipped < len && !ends_word(text[at + skipped])) {
          ++skipped;
        }

        lab_puts(out, SECRETS[i].instead);
      }
    }

    if (skipped == 0u && home_len > 0u && len - at >= home_len && memcmp(text + at, home, home_len) == 0) {
      lab_puts(out, "~");
      skipped = home_len;
    }

    if (skipped == 0u) {
      lab_put(out, text + at, 1u);
      skipped = 1u;
    }

    at += skipped;
  }
}

/* Bundles */

/* A copy without secrets; its digest goes to the list */
static int carry(const char *from, const char *to, const char *name, json *files) {
  char *data = NULL;
  size_t len = 0u;
  char path[LAB_PATH_BYTES];
  char digest[65];
  lab_text clean = { NULL, 0u, 0u };

  if (lab_read_file(from, PART_MOST, &data, &len) != 0) {
    return -1;
  }

  redact(&clean, data, len);
  lab_free(data);
  lab_join(path, to, name);

  int rc = lab_write_file(path, clean.data != NULL ? clean.data : "", clean.len, 0600u);

  sha256_hex(clean.data != NULL ? clean.data : "", clean.len, digest);
  lab_text_free(&clean);
  json_set(files, name, json_text(digest));

  return rc;
}

json *implementations_json(const lab_scenario *s, const run_options *options) {
  json *programs = json_new(JSON_ARRAY);

  for (uint32_t g = 0u; g < s->group_count; ++g) {
    const char *name = s->groups[g].implementation;
    char digest[65];
    char why[256];
    int known = strcmp(name, "model") == 0;

    for (const json *p = programs->first; p != NULL; p = p->next) {
      known |= strcmp(json_str(p, "name", ""), name) == 0;
    }

    lab_adapter *a = known ? NULL : adapter_load(&options->real, name, why);

    if (a != NULL) {
      json *one = json_add(programs, json_new(JSON_OBJECT));
      char script[65];

      json_set(one, "name", json_text(name));
      json_set(one, "program", json_text(sha256_file(a->program, digest) == 0 ? digest : "unreadable"));
      adapter_script(a, script);
      json_set(one, "script", json_text(script));
      adapter_free(a);
    }
  }

  return programs;
}

static void carry_adapters(const json *programs, const run_options *options, const char *to, json *files) {
  for (const json *p = programs->first; p != NULL; p = p->next) {
    char leaf[LAB_NAME_BYTES + 16u];
    char path[LAB_PATH_BYTES];

    (void)lab_format(leaf, sizeof(leaf), "%s.json", json_str(p, "name", ""));
    lab_join(path, options->real.adapters, leaf);
    (void)lab_format(leaf, sizeof(leaf), "adapter-%s.json", json_str(p, "name", ""));
    (void)carry(path, to, leaf, files);
  }
}

int bundle_write(const json *report, const lab_scenario *s, const run_options *options, const char *from, const char *to) {
  static const char *const PARTS[] = { "scenario.json", "report.json", "report.txt", "events.csv" };
  json *about = json_new(JSON_OBJECT);
  json *files = json_new(JSON_OBJECT);
  char path[LAB_PATH_BYTES];
  lab_text text = { NULL, 0u, 0u };
  DIR *dir;
  struct dirent *e;
  int rc = lab_make_folder(to);

  for (uint32_t i = 0u; rc == 0 && i < LAB_COUNT(PARTS); ++i) {
    lab_join(path, from, PARTS[i]);

    /* Without events it can still be run again */
    if (carry(path, to, PARTS[i], files) != 0 && i == 0u) {
      rc = -1;
    }
  }

  /* What the programs said */
  dir = rc == 0 ? opendir(from) : NULL;

  while (dir != NULL && (e = readdir(dir)) != NULL) {
    size_t len = strlen(e->d_name);

    if (len > 4u && strcmp(e->d_name + len - 4u, ".log") == 0) {
      lab_join(path, from, e->d_name);
      (void)carry(path, to, e->d_name, files);
    }
  }

  if (dir != NULL) {
    closedir(dir);
  }

  json_set(about, "bundle", json_whole(1u));
  json_set(about, "laboratory", json_text(LAB_VERSION));
  json_set(about, "scenario", json_text(s->id));
  json_set(about, "mode", json_text(MODE_NAMES[s->mode]));
  json_set(about, "seed", json_whole(s->seed));
  json_set(about, "verdict", json_text(json_str(report, "verdict", "")));
  json_set(about, "trace", json_text(json_str(report, "trace", "")));
  json_set(about, "again", json_text("pssl replay FOLDER"));

  if (s->external[0] != '\0') {
    json_set(about, "missing", json_text("the link to the outside was left out; give it with --set object.link=LINK"));
  }

  carry_adapters(json_set(about, "implementations", implementations_json(s, options)), options, to, files);
  json_set(about, "files", files);
  json_write(&text, about, 1);
  lab_join(path, to, "bundle.json");
  rc |= lab_write_file(path, text.data, text.len, 0600u);
  lab_text_free(&text);
  json_free(about);

  return rc;
}

/* Again */

static int whole_bundle(const char *folder, const json *about, char why[256]) {
  const json *files = json_get(about, "files");

  for (const json *f = files != NULL ? files->first : NULL; f != NULL; f = f->next) {
    char path[LAB_PATH_BYTES];
    char digest[65];

    lab_join(path, folder, f->key);

    if (strchr(f->key, '/') != NULL || f->text == NULL || sha256_file(path, digest) != 0 || strcmp(digest, f->text) != 0) {
      (void)lab_format(why, 256u, "%.100s was changed or is missing", f->key);

      return -1;
    }
  }

  return 0;
}

static const char *status_of(const json *report, const char *name) {
  const json *checks = json_get(report, "checks");

  for (const json *c = checks != NULL ? checks->first : NULL; c != NULL; c = c->next) {
    if (strcmp(json_str(c, "name", ""), name) == 0) {
      return json_str(c, "status", "");
    }
  }

  return "not there";
}

static void compare(const json *before, const json *now, lab_result *r) {
  int logical = strcmp(json_str(before, "fidelity", ""), MODE_NAMES[MODE_LOGICAL]) == 0;
  evidence_kind how = logical ? EVIDENCE_SIMULATED : EVIDENCE_PROCESS;
  const json *checks = json_get(before, "checks");

  /* Events are compared for the logical mode, outcomes for all */
  if (logical) {
    int same = strcmp(json_str(before, "trace", "-"), json_str(now, "trace", "+")) == 0;
    int comparable = strcmp(json_str(before, "laboratory", ""), LAB_VERSION) == 0;

    result_check(r, "same events", same ? CHECK_PASSED : comparable ? CHECK_FAILED : CHECK_INCONCLUSIVE, how,
                 same ? "every event happened again at its time" : comparable ? "the events differ" : "another version of the laboratory made the first run");
  }

  for (const json *c = checks != NULL ? checks->first : NULL; c != NULL; c = c->next) {
    const char *name = json_str(c, "name", "");
    const char *was = json_str(c, "status", "");
    const char *is = status_of(now, name);

    result_check(r, name, strcmp(was, is) == 0 ? CHECK_PASSED : CHECK_FAILED, how, "it was %s, and now it is %s", was, is);
  }
}

/* Names the programs whose files are not those of the first run */
static void compare_programs(const json *before, const json *now, lab_result *r) {
  const json *old = json_get(before, "implementations");
  const json *new = json_get(now, "implementations");

  for (const json *a = old != NULL ? old->first : NULL; a != NULL; a = a->next) {
    for (const json *b = new != NULL ? new->first : NULL; b != NULL; b = b->next) {
      if (strcmp(json_str(a, "name", ""), json_str(b, "name", "")) == 0 && strcmp(json_str(a, "program", ""), json_str(b, "program", "")) != 0) {
        result_note(r, "%s is another build than in the first run: %.12s then, %.12s now.", json_str(a, "name", ""), json_str(a, "program", ""), json_str(b, "program", ""));
      }

      if (strcmp(json_str(a, "name", ""), json_str(b, "name", "")) == 0 && strcmp(json_str(a, "script", "none"), json_str(b, "script", "none")) != 0) {
        result_note(r, "%s ran another script than in the first run: %.12s then, %.12s now.", json_str(a, "name", ""), json_str(a, "script", "none"), json_str(b, "script", "none"));
      }
    }
  }
}

void replay_run(const char *path, const run_options *options, lab_result *r) {
  char part[LAB_PATH_BYTES];
  char why[256] = "";
  char reason[160] = "";
  run_outcome out;

  lab_join(part, path, "bundle.json");

  json *about = json_load(part, reason);

  if (about != NULL && whole_bundle(path, about, why) != 0) {
    result_check(r, "bundle", CHECK_ENVIRONMENT, EVIDENCE_UNVERIFIED, "%s", why);
    json_free(about);

    return;
  }

  json_free(about);
  lab_join(part, path, "report.json");

  json *before = json_load(part, reason);

  if (before == NULL) {
    result_check(r, "bundle", CHECK_ENVIRONMENT, EVIDENCE_UNVERIFIED, "%.150s is neither a run nor a bundle", path);

    return;
  }

  lab_join(part, path, "scenario.json");
  experiment_file(part, options, &out);
  result_set(r, "scenario", json_text(json_str(before, "scenario", "")));
  result_set(r, "fidelity", json_text(json_str(before, "fidelity", "")));
  result_set(r, "before", json_text(json_str(before, "verdict", "")));
  result_set(r, "now", json_text(STATUS_NAMES[out.verdict]));
  result_set(r, "folder", json_text(out.folder));
  compare(before, out.report, r);
  compare_programs(before, out.report, r);
  result_note(r, "Passed means that the same happened as before, which may well be a failure.");
  json_free(before);
  json_free(out.report);
}
