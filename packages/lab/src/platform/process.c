/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Programs under test. Each runs in a process group of its own with an
 * environment written for it, and has one thread here that keeps what it
 * prints, watches what it uses and collects its end.
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#ifdef __linux__
#include <sys/syscall.h>
#endif
#include <unistd.h>

#include "platform.h"
#include "usage.h"

#define PROCESSES 1024u
#define DESCRIPTORS 65536
#define WATCH_EVERY 100
#define WORDS 64u
#define RELATIVES 128u /* A program that has more at once is over its limits */
#define LAST_WORDS (300u * LAB_MS) /* Time to wait for the end of the output */

const char *const PROCESS_STATE_NAMES[] = { "running", "ended", "stopped", "crashed", "stopped for using too much", NULL };

struct lab_process {
  pid_t pid;
  int out;
  int log;
  int asked;                     /* To end */
  int over;
  int status;
  process_state state;
  process_limits limits;
  process_usage usage;
  uint64_t started;
  uint32_t relative_count;
  relative relatives[RELATIVES]; /* The program and all it started */
  char folder[LAB_PATH_BYTES];
  char program[LAB_PATH_BYTES];
  lab_text text;
  pthread_t watcher;
  pthread_mutex_t lock;
  pthread_cond_t change;
};

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static lab_process *g_running[PROCESSES];
static uint32_t g_escaped;
static char g_ledger[LAB_PATH_BYTES];
static int g_hooked;

static void on_signal(int sig) {
  (void)sig;
  lab_stop();
}

void platform_catch_signals(void) {
  static const int SIGNALS[] = { SIGINT, SIGTERM, SIGHUP };
  struct sigaction act;

  memset(&act, 0, sizeof(act));
  act.sa_handler = on_signal;

  for (uint32_t i = 0u; i < LAB_COUNT(SIGNALS); ++i) {
    (void)sigaction(SIGNALS[i], &act, NULL);
  }

  act.sa_handler = SIG_IGN;
  (void)sigaction(SIGPIPE, &act, NULL);
}

int platform_thread(pthread_t *thread, void *(*work)(void *), void *context) {
  pthread_attr_t small;

  (void)pthread_attr_init(&small);
  (void)pthread_attr_setstacksize(&small, 256u * 1024u);

  int rc = pthread_create(thread, &small, work, context);

  (void)pthread_attr_destroy(&small);

  return rc;
}

int platform_cancelled(void) { return lab_stopping(); }

void platform_cancel(void) { lab_stop(); }

/* Whatever happens to the laboratory, its programs end with it */
static void end_all(void) {
  for (uint32_t i = 0u; i < PROCESSES; ++i) {
    if (g_running[i] != NULL && g_running[i]->state == PROCESS_RUNNING) {
      (void)kill(-g_running[i]->pid, SIGKILL);
    }
  }
}

static int listed(lab_process *p, int yes) {
  int done = 0;

  (void)pthread_mutex_lock(&g_lock);

  if (!g_hooked) {
    g_hooked = 1;
    lab_at_end(end_all);
  }

  for (uint32_t i = 0u; !done && i < PROCESSES; ++i) {
    if (g_running[i] == (yes ? NULL : p)) {
      g_running[i] = yes ? p : NULL;
      done = 1;
    }
  }

  (void)pthread_mutex_unlock(&g_lock);

  return done;
}

uint32_t process_running_count(void) {
  uint32_t count = 0u;

  (void)pthread_mutex_lock(&g_lock);

  for (uint32_t i = 0u; i < PROCESSES; ++i) {
    count += g_running[i] != NULL && g_running[i]->state == PROCESS_RUNNING;
  }

  (void)pthread_mutex_unlock(&g_lock);

  return count;
}

uint32_t process_escaped_count(void) {
  (void)pthread_mutex_lock(&g_lock);

  uint32_t count = g_escaped;

  (void)pthread_mutex_unlock(&g_lock);

  return count;
}

/* Whether a group is that of a program that runs */
static int is_ours(pid_t group) {
  int found = 0;

  (void)pthread_mutex_lock(&g_lock);

  for (uint32_t i = 0u; i < PROCESSES; ++i) {
    found |= g_running[i] != NULL && g_running[i]->pid == group;
  }

  (void)pthread_mutex_unlock(&g_lock);

  return found;
}

/* Ends the relatives of a program that are outside its group. Returns how many there were. */
static uint32_t end_escaped(lab_process *p) {
  uint32_t ended = p->relative_count == RELATIVES; /* A full list may lack some */
  uint32_t kept = 0u;

  /* The group has ended already, which leaves the room to those outside it */
  for (uint32_t i = 0u; i < p->relative_count; ++i) {
    pid_t group = getpgid(p->relatives[i].pid);

    if (group > 0 && group != p->pid) {
      p->relatives[kept++] = p->relatives[i];
    }
  }

  p->relative_count = kept;

  if (p->folder[0] != '\0') {
    p->relative_count = usage_settlers(p->folder, p->program, p->started, p->relatives, p->relative_count, RELATIVES);
  }

  for (uint32_t i = 0u; i < p->relative_count; ++i) {
    relative one = p->relatives[i];
    pid_t group = getpgid(one.pid);

    if (group > 0 && group != p->pid && !is_ours(group) && usage_started(one.pid) == one.started && kill(one.pid, SIGKILL) == 0) {
      ++ended;
    }
  }

  return ended;
}

void process_ledger(const char *path) { (void)lab_format(g_ledger, sizeof(g_ledger), "%s", path); }

static void write_down(pid_t pid) {
  if (g_ledger[0] != '\0') {
    int fd = open(g_ledger, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
    char line[64];

    (void)lab_format(line, sizeof(line), "%ld %llu\n", (long)pid, (unsigned long long)usage_started(pid));

    if (fd >= 0) {
      (void)!write(fd, line, strlen(line));
      close(fd);
    }
  }
}

/* A program is identified by its number and its start */
uint32_t process_end_leftovers(const char *path) {
  char *text = NULL;
  size_t len = 0u;
  uint32_t ended = 0u;

  if (lab_read_file(path, 1u << 20, &text, &len) != 0) {
    return 0u;
  }

  char *rest = text;

  for (char *line = strsep(&rest, "\n"); line != NULL; line = strsep(&rest, "\n")) {
    char *end = NULL;
    long pid = strtol(line, &end, 10);

    unsigned long long started = end != line ? strtoull(end, NULL, 10) : 0u;

    if (pid > 1 && started != 0u && usage_started((pid_t)pid) == started && kill((pid_t)-pid, SIGKILL) == 0) {
      ++ended;
    }
  }

  lab_free(text);

  return ended;
}

/* The system warns at the first limit, and refuses or ends the program at the second, which is that much higher */
static void set_limit(int which, uint64_t most, uint64_t more) {
  struct rlimit now;

  if (getrlimit(which, &now) == 0) {
    rlim_t top = now.rlim_max;

    now.rlim_cur = top == RLIM_INFINITY || most < top ? (rlim_t)most : top;
    now.rlim_max = top == RLIM_INFINITY || most + more < top ? (rlim_t)(most + more) : top;
    (void)setrlimit(which, &now);
  }
}

/* Closes every descriptor beyond the three standard ones */
static void close_others(void) {
#if defined(__linux__) && defined(SYS_close_range)
  if (syscall(SYS_close_range, 3u, ~0u, 0u) == 0) {
    return;
  }
#endif

  struct rlimit most;
  int last = getrlimit(RLIMIT_NOFILE, &most) == 0 && most.rlim_cur < DESCRIPTORS ? (int)most.rlim_cur : DESCRIPTORS;

  for (int fd = 3; fd < last; ++fd) {
    (void)close(fd);
  }
}

/* Between fork and exec: nothing here may take a lock or memory */
static void become(const process_plan *plan, const char *const *argv, int out, int in) {
  static const int USUAL[] = { SIGINT, SIGTERM, SIGHUP, SIGPIPE };
  sigset_t none;

  for (uint32_t i = 0u; i < LAB_COUNT(USUAL); ++i) {
    (void)signal(USUAL[i], SIG_DFL);
  }

  (void)sigemptyset(&none);
  (void)sigprocmask(SIG_SETMASK, &none, NULL);
  (void)setpgid(0, 0);
  (void)umask(077);

  if (dup2(in, 0) < 0 || dup2(out, 1) < 0 || dup2(out, 2) < 0 || (plan->folder != NULL && chdir(plan->folder) != 0)) {
    _exit(126);
  }

  close_others();
  set_limit(RLIMIT_CORE, 0u, 0u);

  if (plan->limits.processor > 0u) {
    set_limit(RLIMIT_CPU, plan->limits.processor, 1u);
  }

  if (plan->limits.open_files > 0u) {
    set_limit(RLIMIT_NOFILE, plan->limits.open_files, 0u);
  }

  if (plan->limits.file_bytes > 0u) {
    set_limit(RLIMIT_FSIZE, plan->limits.file_bytes, 0u);
  }

  if (plan->isolated && isolation_child(plan->folder) != 0) {
    _exit(126);
  }

  (void)execve(argv[0], (char *const *)(uintptr_t)argv, (char *const *)(uintptr_t)plan->env);
  _exit(127);
}

static void keep(lab_process *p, const char *data, size_t len) {
  (void)pthread_mutex_lock(&p->lock);

  size_t room = p->limits.output > p->text.len ? p->limits.output - p->text.len : 0u;
  size_t take = len < room ? len : room;

  lab_put(&p->text, data, take);

  if (p->log >= 0 && take > 0u) {
    (void)!write(p->log, data, take);
  }

  (void)pthread_cond_broadcast(&p->change);
  (void)pthread_mutex_unlock(&p->lock);
}

/* The use of a program and of all it started */
static void watch_usage(lab_process *p) {
  process_usage now = { 0.0, 0u, 0u, 0u, 0u };
  uint32_t seen = 0u;

  p->relative_count = usage_relatives(p->pid, p->relatives, p->relative_count, RELATIVES);

  for (uint32_t i = 0u; i < p->relative_count; ++i) {
    process_usage one = { 0.0, 0u, 0u, 0u, 0u };

    if (usage_of(p->relatives[i].pid, &one) == 0) {
      now.processor += one.processor;
      now.memory += one.memory;
      now.files += one.files;
      ++seen;
    }
  }

  if (seen == 0u) {
    return;
  }

  (void)pthread_mutex_lock(&p->lock);
  now.processor = now.processor > p->usage.processor ? now.processor : p->usage.processor;
  now.most_memory = now.memory > p->usage.most_memory ? now.memory : p->usage.most_memory;
  now.most_files = now.files > p->usage.most_files ? now.files : p->usage.most_files;
  p->usage = now;

  int over = p->relative_count == RELATIVES || (p->limits.memory > 0u && now.memory > p->limits.memory) || (p->limits.processor > 0u && now.processor > (double)p->limits.processor);

  if (over && !p->over) {
    p->over = 1;
    (void)kill(-p->pid, SIGKILL);
  }

  (void)pthread_mutex_unlock(&p->lock);
}

static void finish(lab_process *p) {
  struct rusage used;
  int status = 0;

  memset(&used, 0, sizeof(used));
  (void)pthread_mutex_lock(&p->lock);
  (void)wait4(p->pid, &status, 0, &used);

  double whole = (double)used.ru_utime.tv_sec + (double)used.ru_utime.tv_usec / 1e6 + (double)used.ru_stime.tv_sec + (double)used.ru_stime.tv_usec / 1e6;

  /* The larger of what the system reports and what the watch measured */
  p->usage.processor = whole > p->usage.processor ? whole : p->usage.processor;

  if (WIFEXITED(status)) {
    p->status = WEXITSTATUS(status);
    p->state = PROCESS_EXITED;
  } else {
    p->status = WTERMSIG(status);
    p->state = p->over || p->status == SIGXCPU || p->status == SIGXFSZ ? PROCESS_OVER_LIMIT : p->asked ? PROCESS_KILLED : PROCESS_CRASHED;
  }

  (void)pthread_cond_broadcast(&p->change);
  (void)pthread_mutex_unlock(&p->lock);
}

static void *watch(void *arg) {
  lab_process *p = (lab_process *)arg;
  char buffer[16384];
  uint64_t next = 0u;
  int open_end = 1;

  for (;;) {
    struct pollfd f = { p->out, POLLIN, 0 };

    if (open_end && poll(&f, 1u, WATCH_EVERY) > 0) {
      ssize_t n = read(p->out, buffer, sizeof(buffer));

      if (n > 0) {
        keep(p, buffer, (size_t)n);
      } else if (n == 0 || errno != EINTR) {
        open_end = 0;
      }
    } else if (!open_end) {
      lab_sleep_us(10000u);
    }

    if (lab_now_us() >= next) {
      watch_usage(p);
      next = lab_now_us() + WATCH_EVERY * 1000u;
    }

    siginfo_t ended;

    ended.si_pid = 0;

    /* Examined without being collected */
    if (waitid(P_PID, (id_t)p->pid, &ended, WEXITED | WNOHANG | WNOWAIT) == 0 && ended.si_pid == p->pid) {
      ssize_t n;

      p->relative_count = usage_relatives(p->pid, p->relatives, p->relative_count, RELATIVES);
      (void)kill(-p->pid, SIGKILL); /* Whatever it left behind in its group */

      uint32_t escaped = end_escaped(p);
      uint64_t deadline = lab_now_us() + LAST_WORDS;

      while (open_end && lab_now_us() < deadline) {
        if (poll(&f, 1u, 10) > 0) {
          n = read(p->out, buffer, sizeof(buffer));
          open_end = n > 0 || (n < 0 && errno == EINTR);
          keep(p, buffer, n > 0 ? (size_t)n : 0u);
        }
      }

      /* The output is still open after the wait */
      escaped += escaped == 0u && open_end;
      (void)pthread_mutex_lock(&g_lock);
      g_escaped += escaped;
      (void)pthread_mutex_unlock(&g_lock);
      finish(p);

      return NULL;
    }
  }
}

lab_process *process_start(const process_plan *plan, char why[256]) {
  const char *argv[WORDS + 5u];
  char profile[4096];
  uint32_t words = isolation_words(plan->folder, profile, sizeof(profile), argv, plan->isolated, plan->ports, plan->port_count);
  int pipe_ends[2];

  for (uint32_t i = 0u;; ++i) {
    if (words == WORDS + 4u) {
      (void)lab_format(why, 256u, "%s has too many arguments", plan->name);

      return NULL;
    }

    argv[words++] = plan->argv[i];

    if (plan->argv[i] == NULL) {
      break;
    }
  }

  if (plan->argv[0] == NULL || access(plan->argv[0], X_OK) != 0) {
    (void)lab_format(why, 256u, "%s is not a program that can run", plan->argv[0] != NULL ? plan->argv[0] : plan->name);

    return NULL;
  }

  int nothing = open("/dev/null", O_RDONLY | O_CLOEXEC);

  if (nothing < 0 || pipe(pipe_ends) != 0) {
    net_close(nothing);
    (void)lab_format(why, 256u, "%s cannot start: %s", plan->name, strerror(errno));

    return NULL;
  }

  (void)fcntl(pipe_ends[0], F_SETFD, FD_CLOEXEC);
  (void)fcntl(pipe_ends[1], F_SETFD, FD_CLOEXEC);

  lab_process *p = (lab_process *)lab_alloc(1u, sizeof(*p));

  (void)pthread_mutex_init(&p->lock, NULL);
  (void)pthread_cond_init(&p->change, NULL);
  p->limits = plan->limits;
  p->limits.output = plan->limits.output > 0u ? plan->limits.output : 1u << 20;
  p->out = pipe_ends[0];
  p->log = plan->log != NULL ? open(plan->log, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600) : -1;
  p->state = PROCESS_RUNNING;

  if (plan->folder == NULL || lab_real_path(plan->folder, p->folder) != 0 || lab_real_path(plan->argv[0], p->program) != 0) {
    p->folder[0] = '\0';
  }

  p->pid = listed(p, 1) ? fork() : -1;

  if (p->pid == 0) {
    become(plan, argv, pipe_ends[1], nothing);
  }

  close(nothing);
  close(pipe_ends[1]);

  if (p->pid > 0) {
    (void)setpgid(p->pid, p->pid);
    p->started = usage_started(p->pid);
    write_down(p->pid);
  }

  if (p->pid < 0 || pthread_create(&p->watcher, NULL, watch, p) != 0) {
    (void)lab_format(why, 256u, "%s cannot start: %s", plan->name, strerror(errno));

    if (p->pid > 0) {
      (void)kill(-p->pid, SIGKILL);
      (void)waitpid(p->pid, NULL, 0);
    }

    p->state = PROCESS_EXITED;
    p->watcher = pthread_self();
    process_free(p);

    return NULL;
  }

  return p;
}

static void wait_change(lab_process *p) {
  struct timespec until;

  (void)clock_gettime(CLOCK_REALTIME, &until);
  until.tv_nsec += WATCH_EVERY * 1000000l;
  until.tv_sec += until.tv_nsec / 1000000000l;
  until.tv_nsec %= 1000000000l;
  (void)pthread_cond_timedwait(&p->change, &p->lock, &until);
}

process_state process_wait(lab_process *p, uint64_t timeout) {
  uint64_t deadline = lab_now_us() + timeout;

  (void)pthread_mutex_lock(&p->lock);

  while (p->state == PROCESS_RUNNING && lab_now_us() < deadline) {
    wait_change(p);
  }

  process_state state = p->state;

  (void)pthread_mutex_unlock(&p->lock);

  return state;
}

process_state process_look(lab_process *p) { return process_wait(p, 0u); }

int process_status(const lab_process *p) { return p->status; }

long process_id(const lab_process *p) { return (long)p->pid; }

static void ask(lab_process *p, int sig) {
  (void)pthread_mutex_lock(&p->lock);

  if (p->state == PROCESS_RUNNING) {
    p->asked = 1;
    (void)kill(-p->pid, sig);
  }

  (void)pthread_mutex_unlock(&p->lock);
}

void process_kill(lab_process *p) {
  ask(p, SIGKILL);
  (void)process_wait(p, 10u * LAB_SECOND);
}

process_state process_stop(lab_process *p, uint64_t grace) {
  ask(p, SIGTERM);

  if (process_wait(p, grace) == PROCESS_RUNNING) {
    process_kill(p);
  }

  return process_look(p);
}

process_usage process_measure(lab_process *p) {
  (void)pthread_mutex_lock(&p->lock);

  process_usage u = p->usage;

  (void)pthread_mutex_unlock(&p->lock);

  return u;
}

char *process_output(lab_process *p, size_t *len) {
  (void)pthread_mutex_lock(&p->lock);

  char *copy = (char *)lab_alloc(p->text.len + 1u, 1u);

  if (p->text.len > 0u) {
    memcpy(copy, p->text.data, p->text.len);
  }

  if (len != NULL) {
    *len = p->text.len;
  }

  (void)pthread_mutex_unlock(&p->lock);

  return copy;
}

char *process_wait_line(lab_process *p, const char *needle, uint64_t timeout) {
  uint64_t deadline = lab_now_us() + timeout;
  char *line = NULL;

  (void)pthread_mutex_lock(&p->lock);

  for (;;) {
    int over = p->state != PROCESS_RUNNING || lab_now_us() >= deadline || platform_cancelled();
    char *at = p->text.data != NULL ? strstr(p->text.data, needle) : NULL;
    char *end = at != NULL ? strchr(at, '\n') : NULL;

    if (end != NULL) {
      while (at > p->text.data && at[-1] != '\n') {
        --at;
      }

      line = (char *)lab_alloc((size_t)(end - at) + 1u, 1u);
      memcpy(line, at, (size_t)(end - at));
    }

    if (end != NULL || over) {
      break;
    }

    wait_change(p);
  }

  (void)pthread_mutex_unlock(&p->lock);

  return line;
}

void process_free(lab_process *p) {
  if (p != NULL) {
    if (process_look(p) == PROCESS_RUNNING) {
      process_kill(p);
    }

    if (!pthread_equal(p->watcher, pthread_self())) {
      (void)pthread_join(p->watcher, NULL);
    }

    (void)listed(p, 0);
    net_close(p->out);
    net_close(p->log);
    lab_text_free(&p->text);
    (void)pthread_mutex_destroy(&p->lock);
    (void)pthread_cond_destroy(&p->change);
    lab_free(p);
  }
}

int process_run(const process_plan *plan, uint64_t timeout, char **output, char why[256]) {
  lab_process *p = process_start(plan, why);
  uint64_t deadline = lab_now_us() + timeout;
  int status = -1;

  if (p == NULL) {
    return -1;
  }

  while (process_wait(p, 100u * LAB_MS) == PROCESS_RUNNING && lab_now_us() < deadline && !platform_cancelled()) {
  }

  if (process_look(p) == PROCESS_RUNNING) {
    process_kill(p);
    (void)lab_format(why, 256u, "%s did not end in time", plan->name);
  } else if (process_look(p) != PROCESS_EXITED) {
    (void)lab_format(why, 256u, "%s was %s by signal %d", plan->name, PROCESS_STATE_NAMES[process_look(p)], process_status(p));
  } else {
    status = process_status(p);
  }

  if (output != NULL) {
    *output = process_output(p, NULL);
  }

  process_free(p);

  return status;
}
