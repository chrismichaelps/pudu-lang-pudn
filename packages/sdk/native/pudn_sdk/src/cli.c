/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * The pudn command. One background daemon owns the session; every other command
 * talks to it over the local gateway and starts it when needed.
 */
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#include "cli.h"

#define CLI_START_TRIES 100
#define CLI_POLL_US 200000
#define CLI_STOP_TRIES 600 /* Thirty seconds */
#define CLI_REPLY_SEC 90
#define DAEMON_FILE "daemon.json"

typedef struct {
  const char *name;
  size_t offset;
  int takes_value;
} cli_flag;

static const cli_flag FLAGS[] = {
  { "--note", offsetof(cli_args, note), 1 }, { "--yes", offsetof(cli_args, yes), 0 },
  { "--keep-place", offsetof(cli_args, keep_place), 0 }, { "--withdraw", offsetof(cli_args, withdraw), 0 },
  { "--end", offsetof(cli_args, end), 0 }, { "--secret", offsetof(cli_args, secret), 0 },
  { "--fetch", offsetof(cli_args, fetch), 0 }, { "--restore", offsetof(cli_args, restore), 0 },
  { "--remember", offsetof(cli_args, remember), 0 }, { "--confirm", offsetof(cli_args, confirm), 0 },
  { "--box", offsetof(cli_args, box), 0 }, { "--trust", offsetof(cli_args, trust), 0 },
  { "--ask", offsetof(cli_args, ask), 0 }, { "--forget", offsetof(cli_args, forget), 0 },
  { "--close", offsetof(cli_args, close), 0 }, { "--remove", offsetof(cli_args, remove), 1 },
  { "--to", offsetof(cli_args, to), 1 }, { "--name", offsetof(cli_args, name), 1 },
  { "--output", offsetof(cli_args, output), 1 }, { "-o", offsetof(cli_args, output), 1 },
  { "--relay", offsetof(cli_args, relay), 1 }, { "--advertise", offsetof(cli_args, advertise), 1 },
  { "--directory", offsetof(cli_args, directory), 1 },
  { "--block-size", offsetof(cli_args, block_size), 1 }, { "--port", offsetof(cli_args, port), 1 },
  { "--gateway-port", offsetof(cli_args, gateway_port), 1 }, { "--down", offsetof(cli_args, down), 1 },
  { "--up", offsetof(cli_args, up), 1 }, { "--files", offsetof(cli_args, files), 1 },
  { "--web", offsetof(cli_args, web), 1 }, { "--certificate", offsetof(cli_args, certificate), 1 },
  { "--key", offsetof(cli_args, key), 1 }, { "--rate", offsetof(cli_args, rate), 1 },
  { "--rate-per-host", offsetof(cli_args, host_rate), 1 }, { "--connections-per-host", offsetof(cli_args, host_connections), 1 },
  { "--ratio", offsetof(cli_args, ratio), 1 }, { "--seconds", offsetof(cli_args, seconds), 1 },
  { "--most", offsetof(cli_args, most), 1 }, { "--patience", offsetof(cli_args, patience), 1 },
  { "--usual", offsetof(cli_args, usual), 0 }, { "--hold", offsetof(cli_args, hold), 0 },
  { "--drain", offsetof(cli_args, drain), 1 }, { "--status-port", offsetof(cli_args, status_port), 1 },
  { "--json", offsetof(cli_args, json), 0 }, { "--sign", offsetof(cli_args, sign), 0 },
  { "--paused", offsetof(cli_args, paused), 0 }, { "--detach", offsetof(cli_args, detach), 0 },
  { "--delete", offsetof(cli_args, delete_data), 0 }, { "--print", offsetof(cli_args, print_only), 0 },
  { "--no-discovery", offsetof(cli_args, no_discovery), 0 }, { "--local-only", offsetof(cli_args, local_only), 0 }
};

volatile sig_atomic_t g_stop = 0;

void on_signal(int sig) {
  (void)sig;
  g_stop = 1;
}

int fail(const char *text) {
  fprintf(stderr, "pudn: %s\n", text);

  return 1;
}

/* Text from other people must not reach the terminal as control codes */
void print_clean(FILE *out, const char *text) {
  for (const char *p = text; *p != '\0'; ++p) {
    fputc((unsigned char)*p < 0x20u || *p == 0x7F ? '?' : *p, out);
  }
}

static char *home_path(const char *leaf) {
  const char *home = getenv("HOME");

  return home != NULL && home[0] == '/' ? sdk_join(home, leaf) : NULL;
}

static char *state_dir(void) {
  const char *set = getenv("PUDN_HOME");

  return set != NULL && set[0] == '/' ? sdk_strdup(set) : home_path(".pudn");
}

char *absolute(const char *path) {
  char cwd[PATH_MAX];

  if (path[0] == '/') {
    return sdk_strdup(path);
  }

  return getcwd(cwd, sizeof(cwd)) != NULL ? sdk_join(cwd, path) : NULL;
}

static char *read_small(const char *dir, const char *leaf) {
  char *path = sdk_join(dir, leaf);
  int fd = path != NULL ? open(path, O_RDONLY | O_CLOEXEC) : -1;
  char *text = (char *)calloc(1025u, 1u);

  free(path);

  ssize_t n = fd >= 0 && text != NULL ? read(fd, text, 1024u) : -1;

  if (fd >= 0) {
    close(fd);
  }

  if (n <= 0) {
    free(text);

    return NULL;
  }

  return text;
}

/* Send one request to the daemon; returns its status, or -1 when it is not there */
int call_daemon(const char *method, const char *path, const char *body, char **out) {
  char *dir = state_dir();
  char *token = dir != NULL ? read_small(dir, "token") : NULL;
  char *info = dir != NULL ? read_small(dir, DAEMON_FILE) : NULL;
  pudn_json_doc *doc = info != NULL ? pudn_json_parse(info, strlen(info)) : NULL;
  uint64_t port = 0u;
  int status = -1;

  if (doc != NULL) {
    (void)pudn_json_u64(doc, pudn_json_root(doc), "port", &port);
  }

  int fd = token != NULL && port > 0u && port < 65536u ? pudn_net_connect(PUDN_PLAYER_LOOPBACK_HOST, (uint16_t)port, 1000) : -1;

  if (fd >= 0) {
    struct timeval tv = { CLI_REPLY_SEC, 0 };

    (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    pudn_buf text = { NULL, 0u, 0u, 0 };
    pudn_buf reply = { NULL, 0u, 0u, 0 };
    size_t len = body != NULL ? strlen(body) : 0u;

    pudn_buf_printf(&text, "%s /v1%s HTTP/1.1\r\nHost: %s\r\nAuthorization: Bearer %s\r\nContent-Length: %zu\r\n\r\n",
                    method, path, PUDN_PLAYER_LOOPBACK_HOST, token, len);

    if (body != NULL) {
      pudn_buf_text(&text, body);
    }

    if (!text.failed && pudn_net_send_all(fd, text.data, text.len) == PUDN_PLAYER_OK) {
      char chunk[8192];
      ssize_t n;

      while ((n = recv(fd, chunk, sizeof(chunk), 0)) > 0) {
        pudn_buf_put(&reply, chunk, (size_t)n);
      }
    }

    char *blank = reply.data != NULL && !reply.failed ? strstr(reply.data, "\r\n\r\n") : NULL;

    if (blank != NULL && sscanf(reply.data, "HTTP/1.1 %d", &status) == 1 && out != NULL) {
      *out = sdk_strdup(blank + 4);
    }

    pudn_buf_free(&text);
    pudn_buf_free(&reply);
    close(fd);
  }

  pudn_json_free(doc);
  free(info);
  free(token);
  free(dir);

  return status;
}

static int own_program(char out[PATH_MAX]) {
#ifdef __APPLE__
  uint32_t cap = PATH_MAX;

  return _NSGetExecutablePath(out, &cap) == 0;
#else
  ssize_t n = readlink("/proc/self/exe", out, PATH_MAX - 1);

  out[n > 0 ? n : 0] = '\0';

  return n > 0;
#endif
}

/* Launch the daemon in the background unless one already answers */
static int ensure_daemon(void) {
  char program[PATH_MAX];

  if (call_daemon("GET", "/status", NULL, NULL) == 200) {
    return 1;
  }

  char *dir = state_dir();
  char *log = NULL;

  if (dir != NULL && (mkdir(dir, 0700) == 0 || errno == EEXIST)) {
    log = sdk_join(dir, "daemon.log");
  }

  free(dir);

  if (log == NULL || !own_program(program)) {
    free(log);

    return 0;
  }

  pid_t pid = fork();

  if (pid == 0) {
    int null_fd = open("/dev/null", O_RDONLY);
    int log_fd = open(log, O_WRONLY | O_CREAT | O_APPEND, 0600);

    (void)setsid();

    if (null_fd < 0 || log_fd < 0 || dup2(null_fd, 0) < 0 || dup2(log_fd, 1) < 0 || dup2(log_fd, 2) < 0 || fork() != 0) {
      _exit(0);
    }

    execl(program, program, "daemon", (char *)NULL);
    _exit(1);
  }

  free(log);

  if (pid < 0) {
    return 0;
  }

  (void)waitpid(pid, NULL, 0);

  for (int i = 0; i < CLI_START_TRIES; ++i) {
    if (call_daemon("GET", "/status", NULL, NULL) == 200) {
      return 1;
    }

    usleep(CLI_POLL_US / 4);
  }

  return 0;
}

static int report(int status, const char *text) {
  pudn_json_doc *doc = text != NULL ? pudn_json_parse(text, strlen(text)) : NULL;
  const char *why = doc != NULL ? pudn_json_str(doc, pudn_json_root(doc), "error") : NULL;
  int rc = status >= 200 && status < 300 ? 0 : fail(why != NULL ? why : "The daemon did not answer. See daemon.log in the state folder.");

  pudn_json_free(doc);

  return rc;
}

int request(const char *method, const char *path, const char *body, char **out) {
  *out = NULL;

  if (!ensure_daemon()) {
    return fail("Could not start the daemon. See daemon.log in the state folder.");
  }

  return report(call_daemon(method, path, body, out), *out);
}

const char *human(uint64_t bytes, char out[24]) {
  static const char *const UNITS[] = { "B", "KB", "MB", "GB", "TB" };
  double value = (double)bytes;
  size_t unit = 0u;

  while (value >= 1000.0 && unit < sizeof(UNITS) / sizeof(UNITS[0]) - 1u) {
    value /= 1000.0;
    ++unit;
  }

  snprintf(out, 24u, unit == 0u ? "%.0f %s" : "%.1f %s", value, UNITS[unit]);

  return out;
}

uint64_t number(const pudn_json_doc *doc, const pudn_json_node *node, const char *key) {
  uint64_t value = 0u;

  (void)pudn_json_u64(doc, node, key, &value);

  return value;
}

const char *text_of(const pudn_json_doc *doc, const pudn_json_node *node, const char *key) {
  const char *value = pudn_json_str(doc, node, key);

  return value != NULL ? value : "";
}

static int is_state(const char *state, int32_t wanted) {
  return strcmp(state, pudn_state_name(wanted)) == 0;
}

static void show_progress(const pudn_json_doc *doc, const pudn_json_node *o) {
  char done[24], total[24], rate[24];
  uint64_t all = number(doc, o, "totalBytes");
  uint64_t now = number(doc, o, "doneBytes");

  if (!isatty(2)) {
    return;
  }

  fprintf(stderr, "\r\033[K%s  %s", text_of(doc, o, "state"), human(now, done));

  if (all > 0u) {
    fprintf(stderr, " of %s (%d%%)", human(all, total), (int)(now * 100u / all));
  }

  fprintf(stderr, "  %s/s  %llu peers", human(number(doc, o, "downloadRate"), rate), (unsigned long long)number(doc, o, "peersActive"));
}

typedef enum { UNTIL_KNOWN = 0, UNTIL_COMPLETE = 1 } wait_goal;

/* Follow one object until it reaches the goal; the last JSON is returned */
static int follow(const char *id, wait_goal goal, char **out) {
  char path[64];

  snprintf(path, sizeof(path), "/objects/%s", id);
  signal(SIGINT, on_signal);

  while (!g_stop) {
    char *text = NULL;
    int status = call_daemon("GET", path, NULL, &text);
    pudn_json_doc *doc = status == 200 ? pudn_json_parse(text, strlen(text)) : NULL;

    if (doc == NULL) {
      free(text);

      return fail("The object is gone, or the daemon stopped.");
    }

    const pudn_json_node *o = pudn_json_root(doc);
    const char *state = text_of(doc, o, "state");
    int known = number(doc, o, "blockCount") > 0u;
    int done = is_state(state, PUDN_STATE_SEEDING) || is_state(state, PUDN_STATE_PARTIAL) || (goal == UNTIL_KNOWN && known);
    int stuck = is_state(state, PUDN_STATE_ERROR) || is_state(state, PUDN_STATE_PAUSED);

    show_progress(doc, o);

    if (done || stuck) {
      if (isatty(2)) {
        fprintf(stderr, "\r\033[K");
      }

      int rc = done ? 0 : fail(is_state(state, PUDN_STATE_PAUSED) ? "The object is paused." : text_of(doc, o, "error"));

      pudn_json_free(doc);
      *out = text;

      return rc;
    }

    pudn_json_free(doc);
    free(text);
    usleep(CLI_POLL_US);
  }

  fprintf(stderr, "\nStill running in the background. See: pudn list\n");

  return 130;
}

/* Print one member of a JSON object, or all of it with --json */
int print_member(const cli_args *a, const char *text, const char *key) {
  pudn_json_doc *doc = pudn_json_parse(text, strlen(text));

  if (doc == NULL) {
    return fail("The daemon sent something unreadable.");
  }

  print_clean(stdout, a->json ? text : text_of(doc, pudn_json_root(doc), key));
  putchar('\n');
  pudn_json_free(doc);

  return 0;
}

char *member(const char *text, const char *key) {
  pudn_json_doc *doc = text != NULL ? pudn_json_parse(text, strlen(text)) : NULL;
  char *copy = doc != NULL ? sdk_strdup(text_of(doc, pudn_json_root(doc), key)) : NULL;

  pudn_json_free(doc);

  return copy;
}

static char *read_descriptor(const char *path, size_t *len) {
  char *json = NULL;
  pudn_descriptor *desc = NULL;

  if (pudn_descriptor_load(path, &json, len, &desc) != PUDN_PLAYER_OK) {
    return NULL;
  }

  pudn_descriptor_free(desc);

  return json;
}

/* Add a path, link, or descriptor file, and return the new object's id */
static int add_source(const cli_args *a, int sharing, char **id) {
  pudn_buf body = { NULL, 0u, 0u, 0 };
  const char *source = a->operands[0];
  char *value = NULL;
  size_t len = 0u;
  const char *kind = "link";

  if (sharing) {
    kind = "path";
    value = absolute(source);
  } else if (strncmp(source, "pudn:", 5u) == 0) {
    value = sdk_strdup(source);
  } else {
    kind = "descriptor";
    value = read_descriptor(source, &len);
  }

  if (value == NULL) {
    return fail("That is neither a pudn link nor a valid .pudn file.");
  }

  pudn_buf_printf(&body, "{\"%s\":", kind);
  pudn_buf_json(&body, value);
  pudn_buf_printf(&body, ",\"sign\":%s,\"paused\":%s", a->sign ? "true" : "false", a->paused ? "true" : "false");

  if (a->hold) {
    pudn_buf_text(&body, ",\"hold\":true");
  }

  if (a->name != NULL) {
    pudn_buf_text(&body, ",\"name\":");
    pudn_buf_json(&body, a->name);
  }

  if (a->block_size != NULL) {
    pudn_buf_printf(&body, ",\"blockSize\":%lu", strtoul(a->block_size, NULL, 10));
  }

  char *to = a->to != NULL ? absolute(a->to) : NULL;

  if (to != NULL) {
    pudn_buf_text(&body, ",\"downloadDir\":");
    pudn_buf_json(&body, to);
  }

  pudn_buf_text(&body, "}");

  char *text = NULL;
  int rc = body.failed ? fail("Out of memory.") : request("POST", "/objects", body.data, &text);

  *id = rc == 0 ? member(text, "id") : NULL;
  free(text);
  free(to);
  free(value);
  pudn_buf_free(&body);

  return rc == 0 && *id == NULL ? 1 : rc;
}

/* Name a web address that keeps the same files, so the link carries it */
static int post_source(const char *id, const char *address) {
  char path[80];
  char *text = NULL;
  pudn_buf body = { NULL, 0u, 0u, 0 };

  snprintf(path, sizeof(path), "/objects/%s/sources", id);
  pudn_buf_text(&body, "{\"web\":");
  pudn_buf_json(&body, address);
  pudn_buf_text(&body, "}");

  int rc = body.failed ? 1 : request("POST", path, body.data, &text);

  pudn_buf_free(&body);
  free(text);

  return rc;
}

static int cmd_share(const cli_args *a) {
  char *id = NULL;
  char *text = NULL;
  int rc = add_source(a, 1, &id);

  rc = rc == 0 && a->web != NULL ? post_source(id, a->web) : rc;
  rc = rc == 0 ? follow(id, UNTIL_COMPLETE, &text) : rc;
  rc = rc == 0 ? print_member(a, text, "link") : rc;
  free(text);
  free(id);

  return rc;
}

static int post_files(const char *id, const char *list) {
  char path[80];
  char *text = NULL;
  pudn_buf body = { NULL, 0u, 0u, 0 };

  if (strspn(list, "0123456789,") != strlen(list)) {
    return fail("--files takes indexes separated by commas. See: pudn files");
  }

  snprintf(path, sizeof(path), "/objects/%s/select", id);
  pudn_buf_printf(&body, "{\"files\":[%s]}", list);

  int rc = body.failed ? 1 : request("POST", path, body.data, &text);

  pudn_buf_free(&body);
  free(text);

  return rc;
}

static int cmd_get(const cli_args *a) {
  char *id = NULL;
  char *text = NULL;
  int rc = add_source(a, 0, &id);

  if (rc == 0 && a->files != NULL) {
    rc = follow(id, UNTIL_KNOWN, &text);
    free(text);
    text = NULL;
    rc = rc == 0 ? post_files(id, a->files) : rc;
  }

  if (rc == 0 && (a->detach || a->paused || a->hold)) {
    printf("%s\n", id);
  } else if (rc == 0) {
    rc = follow(id, UNTIL_COMPLETE, &text);
    rc = rc == 0 ? print_member(a, text, "path") : rc;
  }

  free(text);
  free(id);

  return rc;
}

static int is_id(const char *text) {
  return strlen(text) == PUDN_SDK_ID_BYTES - 1u && strspn(text, "0123456789abcdef") == strlen(text);
}

static int cmd_play(const cli_args *a) {
  char *id = is_id(a->operands[0]) ? sdk_strdup(a->operands[0]) : NULL;
  char *text = NULL;
  int rc = id == NULL ? add_source(a, 0, &id) : ensure_daemon() ? 0 : fail("Could not start the daemon.");

  rc = rc == 0 ? follow(id, UNTIL_KNOWN, &text) : rc;

  char *url = rc == 0 ? member(text, "streamUrl") : NULL;

  if (url != NULL && a->print_only) {
    puts(url);
  } else if (url != NULL) {
#ifdef __APPLE__
    const char *opener = "open";
#else
    const char *opener = "xdg-open";
#endif
    pid_t pid = fork();

    if (pid == 0) {
      execlp(opener, opener, url, (char *)NULL);
      _exit(127);
    }

    int status = 1;

    if (pid < 0 || waitpid(pid, &status, 0) < 0 || status != 0) {
      fprintf(stderr, "Could not open a player. The address is:\n");
      puts(url);
    }
  }

  free(url);
  free(text);
  free(id);

  return rc;
}

static int cmd_list(const cli_args *a) {
  char *text = NULL;
  int rc = request("GET", "/objects", NULL, &text);
  pudn_json_doc *doc = rc == 0 ? pudn_json_parse(text, strlen(text)) : NULL;

  if (rc == 0 && a->json) {
    puts(text);
  } else if (doc != NULL) {
    const pudn_json_node *list = pudn_json_get(doc, pudn_json_root(doc), "objects");

    for (const pudn_json_node *o = pudn_json_first(doc, list); o != NULL; o = pudn_json_next(doc, o)) {
      char size[24], down[24], up[24];
      uint64_t total = number(doc, o, "totalBytes");
      int percent = total > 0u ? (int)(number(doc, o, "doneBytes") * 100u / total) : 0;

      printf("%s  %-11s %3d%%  %9s  down %9s/s  up %9s/s  ", text_of(doc, o, "id"), text_of(doc, o, "state"), percent,
             human(total, size), human(number(doc, o, "downloadRate"), down), human(number(doc, o, "uploadRate"), up));
      print_clean(stdout, text_of(doc, o, "name"));
      putchar('\n');
    }
  }

  pudn_json_free(doc);
  free(text);

  return rc;
}

/* GET or act on one object and print the answer */
static int object_call(const cli_args *a, const char *method, const char *tail, int show) {
  char path[128];
  char *text = NULL;

  if (!is_id(a->operands[0])) {
    return fail("Expected an object id. See: pudn list");
  }

  snprintf(path, sizeof(path), "/objects/%s%s", a->operands[0], tail);

  int rc = request(method, path, NULL, &text);

  if (rc == 0 && show) {
    print_clean(stdout, text);
    putchar('\n');
  }

  free(text);

  return rc;
}

static int cmd_info(const cli_args *a) { return object_call(a, "GET", "", 1); }

static int cmd_files(const cli_args *a) { return object_call(a, "GET", "/files", 1); }

static int cmd_details(const cli_args *a) { return object_call(a, "GET", "/details", 1); }

static int cmd_pause(const cli_args *a) { return object_call(a, "POST", "/pause", 0); }

static int cmd_resume(const cli_args *a) { return object_call(a, "POST", "/resume", 0); }

static int cmd_remove(const cli_args *a) { return object_call(a, "DELETE", a->delete_data ? "?data=1" : "", 0); }

static int cmd_select(const cli_args *a) {
  return is_id(a->operands[0]) ? post_files(a->operands[0], a->files != NULL ? a->files : "") : fail("Expected an object id.");
}

/* The process of the daemon as it wrote it down, 0 when there is none */
static pid_t daemon_process(void) {
  char *dir = state_dir();
  char *info = dir != NULL ? read_small(dir, DAEMON_FILE) : NULL;
  pudn_json_doc *doc = info != NULL ? pudn_json_parse(info, strlen(info)) : NULL;
  uint64_t pid = doc != NULL ? number(doc, pudn_json_root(doc), "pid") : 0u;

  pudn_json_free(doc);
  free(info);
  free(dir);

  return pid <= INT32_MAX ? (pid_t)pid : 0;
}

/* Come back only when it is gone, so that the next command starts a new one */
static int cmd_stop(const cli_args *a) {
  char *text = NULL;

  (void)a;

  pid_t pid = daemon_process();
  int status = call_daemon("POST", "/shutdown", "{}", &text);
  int rc = status == -1 ? (fprintf(stderr, "The daemon is not running.\n"), 0) : report(status, text);
  int gone = status == -1 || rc != 0 || pid <= 0;

  for (int i = 0; !gone && i < CLI_STOP_TRIES; ++i) {
    gone = kill(pid, 0) != 0;

    if (!gone) {
      usleep(CLI_POLL_US / 4);
    }
  }

  free(text);

  return gone ? rc : fail("It is still closing its transfers.");
}

static int32_t load_seed(uint8_t seed[32]) {
  char hex[PUDN_SDK_TOKEN_BYTES];
  pudn_session keys;

  memset(&keys, 0, sizeof(keys));
  keys.state_dir = state_dir();

  int32_t rc = keys.state_dir != NULL && sdk_make_folder(keys.state_dir) == PUDN_SDK_OK ? sdk_persist_secret(&keys, "publisher.key", hex)
                                                                                         : PUDN_SDK_ERR_IO;

  for (size_t i = 0u; rc == PUDN_SDK_OK && i < 32u; ++i) {
    unsigned byte = 0u;

    (void)sscanf(hex + 2u * i, "%2x", &byte);
    seed[i] = (uint8_t)byte;
  }

  free(keys.state_dir);

  return rc;
}

/* Write a descriptor without sharing anything */
static int cmd_create(const cli_args *a) {
  uint8_t seed[32];
  pudn_descriptor *desc = NULL;
  pudn_buf json = { NULL, 0u, 0u, 0 };
  pudn_buf link = { NULL, 0u, 0u, 0 };
  pudn_parsed_uri uri;
  char output[300];
  pudn_publish_options options = { a->block_size != NULL ? (uint32_t)strtoul(a->block_size, NULL, 10) : 0u, a->name, NULL, NULL, NULL, NULL };

  if (a->sign) {
    if (load_seed(seed) != PUDN_SDK_OK) {
      return fail("Could not read the publisher key.");
    }

    options.signing_seed = seed;
  }

  int32_t rc = pudn_publish_build(a->operands[0], &options, &desc);

  rc = rc == PUDN_PLAYER_OK ? pudn_descriptor_encode(desc, &json) : rc;
  rc = rc == PUDN_PLAYER_OK ? pudn_publish_link(desc, json.data, json.len, &uri) : rc;
  rc = rc == PUDN_PLAYER_OK ? pudn_link_format(&uri, &link) : rc;

  if (rc == PUDN_PLAYER_OK) {
    snprintf(output, sizeof(output), "%s.pudn", desc->name);
    rc = pudn_write_file_atomic(a->output != NULL ? a->output : output, json.data, json.len, 0644u);
  }

  if (rc == PUDN_PLAYER_OK) {
    puts(link.data);
  }

  memset(seed, 0, sizeof(seed));
  pudn_descriptor_free(desc);
  pudn_buf_free(&json);
  pudn_buf_free(&link);

  return rc == PUDN_PLAYER_OK ? 0 : fail(pudn_sdk_error_text(rc));
}

/* Compare files on disk with a descriptor */
static int cmd_verify(const cli_args *a) {
  pudn_descriptor *desc = NULL;
  uint32_t bad = 0u;

  if (a->operand_count < 2) {
    return fail("Usage: pudn verify <descriptor.pudn> <file-or-folder>");
  }

  if (pudn_descriptor_load(a->operands[0], NULL, NULL, &desc) != PUDN_PLAYER_OK) {
    return fail("The descriptor is damaged or not a PUDN descriptor.");
  }

  uint8_t *data = (uint8_t *)malloc((size_t)desc->max_block_bytes + 1u);

  for (uint32_t i = 0u; data != NULL && i < desc->block_count; ++i) {
    bad += sdk_storage_read(desc, a->operands[1], NULL, i, data) != PUDN_SDK_OK;
  }

  int sized = sdk_storage_check(desc, a->operands[1]) == PUDN_SDK_OK;

  if (data != NULL && bad == 0u && sized) {
    printf("OK  %u blocks, %llu bytes%s\n", desc->block_count, (unsigned long long)desc->total_bytes, desc->is_signed ? ", signed by " : "");

    if (desc->is_signed) {
      printf("%s\n", desc->publisher_key);
    }
  } else {
    fprintf(stderr, "pudn: %u of %u blocks do not match%s\n", bad, desc->block_count, sized ? "" : ", and file sizes differ");
  }

  int rc = data != NULL && bad == 0u && sized ? 0 : 1;

  free(data);
  pudn_descriptor_free(desc);

  return rc;
}

static uint16_t port_or(const char *text, uint32_t fallback) {
  unsigned long value = text != NULL ? strtoul(text, NULL, 10) : fallback;

  return value < 65536u ? (uint16_t)value : 0u;
}

static void wait_for_signal(const pudn_session *s) {
  signal(SIGINT, on_signal);
  signal(SIGTERM, on_signal);
  signal(SIGHUP, SIG_IGN);

  while (!g_stop && (s == NULL || !pudn_session_stop_requested(s))) {
    usleep(CLI_POLL_US);
  }
}

static int cmd_daemon(const cli_args *a) {
  char *dir = state_dir();
  char *downloads = a->to != NULL ? absolute(a->to) : getenv("PUDN_DOWNLOADS") != NULL ? sdk_strdup(getenv("PUDN_DOWNLOADS")) : home_path("Downloads");
  char *file = dir != NULL ? sdk_join(dir, DAEMON_FILE) : NULL;
  pudn_session *s = NULL;

  if (file == NULL || downloads == NULL) {
    return fail("HOME is not set.");
  }

  pudn_session_options options = {
    dir, downloads, port_or(a->port, PUDN_SDK_DEFAULT_PEER_PORT), port_or(a->gateway_port, PUDN_SDK_DEFAULT_GATEWAY_PORT),
    a->no_discovery || getenv("PUDN_NO_DISCOVERY") != NULL, a->local_only || getenv("PUDN_LOCAL_ONLY") != NULL,
    a->advertise != NULL ? a->advertise : getenv("PUDN_ADVERTISE"), a->relay != NULL ? a->relay : getenv("PUDN_RELAY"),
    a->down != NULL ? strtoull(a->down, NULL, 10) : 0u, a->up != NULL ? strtoull(a->up, NULL, 10) : 0u,
    a->directory != NULL ? a->directory : getenv("PUDN_DIRECTORY")
  };
  int32_t rc = pudn_session_open(&options, &s);

  if (rc == PUDN_SDK_ERR_NET && a->port == NULL && a->gateway_port == NULL) {
    options.peer_port = 0u; /* The usual ports are taken, any will do */
    options.gateway_port = 0u;
    rc = pudn_session_open(&options, &s);
  }

  if (rc == PUDN_SDK_OK) {
    char text[128];
    int len = snprintf(text, sizeof(text), "{\"port\":%u,\"pid\":%ld}", (unsigned)pudn_session_gateway_port(s), (long)getpid());

    rc = pudn_write_file_atomic(file, text, (size_t)len, 0600u);
    printf("PUDN %s  peers on port %u  gateway on http://%s:%u\n", PUDN_SDK_VERSION, (unsigned)pudn_session_peer_port(s),
           PUDN_PLAYER_LOOPBACK_HOST, (unsigned)pudn_session_gateway_port(s));
    fflush(stdout);

    if (rc == PUDN_SDK_OK) {
      wait_for_signal(s);
    }

    (void)unlink(file);
    pudn_session_close(s);
  }

  free(file);
  free(downloads);
  free(dir);

  return rc == PUDN_SDK_OK ? 0 : fail(rc == PUDN_SDK_ERR_NET ? "The ports are already in use." : pudn_sdk_error_text(rc));
}

static uint64_t number_or_none(const char *text) {
  return text != NULL ? strtoull(text, NULL, 10) : 0u;
}

/* Answer whoever on this machine asks how the relay does */
static void tell_status(int listener, pudn_relay *relay) {
  char asked[2048];
  char *status = NULL;
  struct timeval wait = { 1, 0 };
  int fd = accept(listener, NULL, NULL);

  if (fd < 0) {
    return;
  }

  pudn_net_no_sigpipe(fd);
  (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof(wait));
  (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &wait, sizeof(wait));

  if (recv(fd, asked, sizeof(asked), 0) > 0 && pudn_relay_status_json(relay, &status) == PUDN_SDK_OK) {
    char head[160];
    int len = snprintf(head, sizeof(head), "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nCache-Control: no-store\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n",
                       strlen(status));

    if (pudn_net_send_all(fd, head, (size_t)len) == PUDN_PLAYER_OK) {
      (void)pudn_net_send_all(fd, status, strlen(status));
    }
  }

  pudn_sdk_free(status);
  close(fd);
}

static void watch_relay(pudn_relay *relay, int listener) {
  signal(SIGINT, on_signal);
  signal(SIGTERM, on_signal);
  signal(SIGHUP, SIG_IGN);

  while (!g_stop) {
    struct pollfd asked = { listener, POLLIN, 0 };

    if (poll(&asked, 1u, CLI_POLL_US / 1000) > 0) {
      tell_status(listener, relay);
    }
  }
}

static int cmd_relay(const cli_args *a) {
  pudn_relay *relay = NULL;
  pudn_reach reach = a->no_discovery ? PUDN_REACH_QUIET : a->local_only ? PUDN_REACH_THIS_MACHINE : PUDN_REACH_OPEN;
  const char *directory = a->directory != NULL ? a->directory : getenv("PUDN_DIRECTORY");

  errno = 0;

  if (pudn_relay_open(port_or(a->port, PUDN_SDK_DEFAULT_RELAY_PORT), reach, directory, &relay) != PUDN_SDK_OK) {
    char why[160];

    snprintf(why, sizeof(why), "The relay port cannot be opened: %.100s.", errno != 0 ? strerror(errno) : "no reason given");

    return fail(why);
  }

  if ((a->certificate != NULL || a->key != NULL) && pudn_relay_secure(relay, a->certificate, a->key) != PUDN_SDK_OK) {
    pudn_relay_close(relay);

    return fail("The certificate and key cannot be used. Both are needed, as PEM files this user may read, on Linux.");
  }

  uint16_t status_port = 0u;
  int listener = a->status_port != NULL ? pudn_http_listen(port_or(a->status_port, 0u), &status_port) : -1;

  if (a->status_port != NULL && listener < 0) {
    pudn_relay_close(relay);

    return fail("The status port is already in use.");
  }

  pudn_relay_limit(relay, number_or_none(a->rate), number_or_none(a->host_rate), (uint32_t)number_or_none(a->host_connections));
  printf("PUDN relay on port %u%s\n", (unsigned)pudn_relay_port(relay), a->certificate != NULL ? ", with TLS" : "");

  if (listener >= 0) {
    printf("Status on http://%s:%u\n", PUDN_PLAYER_LOOPBACK_HOST, (unsigned)status_port);
  }

  fflush(stdout);
  watch_relay(relay, listener);

  if (listener >= 0) {
    close(listener);
  }

  if (a->drain != NULL) {
    printf("Waiting up to %s s for open transfers\n", a->drain);
    fflush(stdout);

    /* A second signal ends the wait */
    signal(SIGINT, SIG_DFL);
    signal(SIGTERM, SIG_DFL);
    (void)pudn_relay_drain(relay, (uint32_t)number_or_none(a->drain) * 1000u);
  }

  pudn_relay_close(relay);

  return 0;
}

typedef struct {
  const char *name;
  int operands;
  int (*run)(const cli_args *a);
  const char *usage;
  const char *about;
} cli_command;

static const cli_command COMMANDS[] = {
  { "share", 1, cmd_share, "share <file-or-folder> [--name N] [--sign] [--web URL]", "Share it and print its link" },
  { "get", 1, cmd_get, "get <link|file.pudn> [--to DIR] [--files 0,2] [--detach] [--hold]", "Download, then keep seeding" },
  { "play", 1, cmd_play, "play <link|file.pudn|id> [--print]", "Watch while it downloads" },
  { "list", 0, cmd_list, "list [--json]", "Show every object" },
  { "info", 1, cmd_info, "info <id>", "Show one object as JSON" },
  { "files", 1, cmd_files, "files <id>", "Show its files as JSON" },
  { "select", 1, cmd_select, "select <id> [--files 0,2]", "Choose files; none means all" },
  { "pause", 1, cmd_pause, "pause <id>", "Stop transferring" },
  { "resume", 1, cmd_resume, "resume <id>", "Continue, or retry after an error" },
  { "remove", 1, cmd_remove, "remove <id> [--delete]", "Forget it; --delete also deletes a finished download" },
  { "limit", 0, cmd_limit, "limit [id] [--down BYTES] [--up BYTES]", "Cap the speed per second, of one object or of all; no value means none" },
  { "priority", 1, cmd_priority, "priority <id> --to skip|low|normal|high [--files 0,2]", "Say which files matter more" },
  { "turn", 1, cmd_turn, "turn <id> --to first|earlier|later|last", "Change its place in the line of downloads" },
  { "start", 1, cmd_start, "start <id>", "Download it now, whatever waits" },
  { "queue", 0, cmd_queue, "queue [--most N] [--patience SECONDS]", "How many download at once, until the daemon stops" },
  { "goal", 0, cmd_goal, "goal [id] [--ratio PERCENT] [--seconds N] [--usual]", "Share a finished download this much, then pause it" },
  { "check", 1, cmd_check, "check <id>", "Read all of it again and fetch what is damaged" },
  { "move", 1, cmd_move, "move <id> --to DIR", "Take its files to another folder" },
  { "label", 1, cmd_label, "label <id> [--name TEXT]", "Give it a label; none takes it away" },
  { "details", 1, cmd_details, "details <id>", "Show its sources and what is here as JSON" },
  { "send", 0, cmd_send, "send <file-or-folder>... [--to CODE|LINK|DEVICE|CONTACT] [--note TEXT]\n        [--remember] [--confirm] [--detach] [--keep-place]", "Give it to somebody; the place a photo was taken at is left out" },
  { "receive", 0, cmd_receive, "receive [CODE|LINK] [--to DIR] [--remember] [--yes] [--box]", "Take what somebody gives; --box stays open for many" },
  { "circle", 0, cmd_circle, "circle [CODE|LINK] [--to DIR] [--yes] [--detach]", "See your devices and be seen by them, wherever they are" },
  { "drops", 0, cmd_drops, "drops [ID|CODE] [--close] [--remove DEVICE] [--json]", "Show what is open to others, close it, or remove one device" },
  { "contacts", 0, cmd_contacts, "contacts [NAME|ID] [--name N] [--trust|--ask] [--forget]", "Show or change people met before" },
  { "name", 1, cmd_name, "name <text>", "What others see when you meet" },
  { "publish", 1, cmd_publish, "publish <file-or-folder> --name CHANNEL [--keep-place]", "Make it what the link of a channel leads to; a new name makes a new channel" },
  { "follow", 1, cmd_follow, "follow <channel link> [--to DIR] [--ask]", "Take what is current there, now and later; --ask only shows it" },
  { "channels", 0, cmd_channels, "channels [NAME|KEY] [--fetch] [--withdraw] [--secret] [--end] [--forget] [--yes]\n        [--restore] [--json]", "Show or look after channels; --restore reads a kept key" },
  { "create", 1, cmd_create, "create <file-or-folder> [-o out.pudn] [--sign]", "Write a descriptor without sharing" },
  { "verify", 2, cmd_verify, "verify <file.pudn> <file-or-folder>", "Check files against a descriptor" },
  { "daemon", 0, cmd_daemon, "daemon [--relay H:P,...] [--directory H:P,...] [--no-discovery]", "Run the session in the foreground" },
  { "stop", 0, cmd_stop, "stop", "Stop the background daemon" },
  { "relay", 0, cmd_relay, "relay [--port N] [--certificate F --key F] [--rate BYTES] [--rate-per-host BYTES]\n"
    "        [--connections-per-host N] [--drain SECONDS] [--status-port N] [--no-discovery]", "Run a relay and directory entry point" }
};

static int usage(FILE *out) {
  fprintf(out, "pudn %s\n\n", PUDN_SDK_VERSION);

  for (size_t i = 0u; i < sizeof(COMMANDS) / sizeof(COMMANDS[0]); ++i) {
    fprintf(out, "  %-58s %s\n", COMMANDS[i].usage, COMMANDS[i].about);
  }

  return out == stderr ? 2 : 0;
}

static int parse_args(int argc, char **argv, cli_args *a) {
  int literal = 0;
  const cli_flag *waiting = NULL; /* A flag whose value comes next */

  for (int i = 2; i < argc; ++i) {
    const cli_flag *flag = NULL;

    if (waiting != NULL) {
      *(const char **)((char *)a + waiting->offset) = argv[i];
      waiting = NULL;
      continue;
    }

    if (!literal && strcmp(argv[i], "--") == 0) {
      literal = 1;
      continue;
    }

    for (size_t j = 0u; !literal && j < sizeof(FLAGS) / sizeof(FLAGS[0]); ++j) {
      flag = strcmp(argv[i], FLAGS[j].name) == 0 ? &FLAGS[j] : flag;
    }

    if (flag != NULL && flag->takes_value) {
      waiting = flag;
    } else if (flag != NULL) {
      *(int *)((char *)a + flag->offset) = 1;
    } else if ((!literal && argv[i][0] == '-') || a->operand_count == CLI_MOST_OPERANDS) {
      return 0;
    } else {
      a->operands[a->operand_count++] = argv[i];
    }
  }

  return waiting == NULL;
}

int main(int argc, char **argv) {
  cli_args args;

  memset(&args, 0, sizeof(args));
  signal(SIGPIPE, SIG_IGN);

  if (argc < 2 || strcmp(argv[1], "help") == 0 || strcmp(argv[1], "--help") == 0) {
    return usage(argc < 2 ? stderr : stdout);
  }

  if (strcmp(argv[1], "--version") == 0) {
    puts(PUDN_SDK_VERSION);

    return 0;
  }

  for (size_t i = 0u; i < sizeof(COMMANDS) / sizeof(COMMANDS[0]); ++i) {
    if (strcmp(argv[1], COMMANDS[i].name) == 0) {
      if (!parse_args(argc, argv, &args) || args.operand_count < COMMANDS[i].operands) {
        fprintf(stderr, "Usage: pudn %s\n", COMMANDS[i].usage);

        return 2;
      }

      return COMMANDS[i].run(&args);
    }
  }

  return usage(stderr);
}
