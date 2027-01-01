/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * The parts that differ between systems: usage of a program and walls around it.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <unistd.h>

#include "usage.h"

static uint32_t forget_ended(relative *list, uint32_t count) {
  uint32_t kept = 0u;

  for (uint32_t i = 0u; i < count; ++i) {
    if (usage_started(list[i].pid) == list[i].started) {
      list[kept++] = list[i];
    }
  }

  return kept;
}

static uint32_t add_relative(relative *list, uint32_t count, uint32_t cap, pid_t pid) {
  uint64_t started = pid > 1 && count < cap ? usage_started(pid) : 0u;

  for (uint32_t i = 0u; i < count; ++i) {
    started = list[i].pid == pid ? 0u : started;
  }

  if (started != 0u) {
    list[count++] = (relative){ pid, started };
  }

  return count;
}

#ifdef __APPLE__
#include <libproc.h>
#include <mach-o/dyld.h>
#include <mach/mach_time.h>
#include <sys/sysctl.h>

#define SANDBOX "/usr/bin/sandbox-exec"

int usage_of(pid_t pid, process_usage *out) {
  struct proc_taskinfo info;
  static mach_timebase_info_data_t base;

  if (proc_pidinfo(pid, PROC_PIDTASKINFO, 0u, &info, (int)sizeof(info)) != (int)sizeof(info)) {
    return -1;
  }

  if (base.denom == 0u) {
    (void)mach_timebase_info(&base);
  }

  out->processor = (double)(info.pti_total_user + info.pti_total_system) * base.numer / base.denom / 1e9;
  out->memory = info.pti_resident_size;

  struct rusage_info_v2 all;

  /* What the system pressed together or moved away is still used */
  if (proc_pid_rusage(pid, RUSAGE_INFO_V2, (rusage_info_t *)&all) == 0) {
    out->memory = all.ri_phys_footprint > out->memory ? all.ri_phys_footprint : out->memory;
    out->processor += (double)(all.ri_child_user_time + all.ri_child_system_time) * base.numer / base.denom / 1e9;
  }

  int bytes = proc_pidinfo(pid, PROC_PIDLISTFDS, 0u, NULL, 0);
  struct proc_fdinfo *list = bytes > 0 ? (struct proc_fdinfo *)lab_alloc((size_t)bytes, 1u) : NULL;

  bytes = list != NULL ? proc_pidinfo(pid, PROC_PIDLISTFDS, 0u, list, bytes) : 0;
  out->files = bytes > 0 ? (uint32_t)((size_t)bytes / sizeof(*list)) : 0u;
  lab_free(list);

  return 0;
}

uint64_t usage_started(pid_t pid) {
  struct proc_bsdinfo info;

  if (proc_pidinfo(pid, PROC_PIDTBSDINFO, 0u, &info, (int)sizeof(info)) != (int)sizeof(info)) {
    return 0u;
  }

  return info.pbi_start_tvsec * 1000000u + info.pbi_start_tvusec;
}

/* Numbers of programs of one kind, for the caller to free */
static pid_t *numbers(uint32_t kind, uint32_t of, uint32_t *count) {
  int bytes = proc_listpids(kind, of, NULL, 0);
  size_t room = bytes > 0 ? (size_t)bytes + 32u * sizeof(pid_t) : sizeof(pid_t);
  pid_t *list = (pid_t *)lab_alloc(room, 1u);

  bytes = proc_listpids(kind, of, list, (int)room);
  *count = bytes > 0 ? (uint32_t)((size_t)bytes / sizeof(pid_t)) : 0u;

  return list;
}

static uint32_t add_all(uint32_t kind, uint32_t of, relative *list, uint32_t count, uint32_t cap) {
  uint32_t found = 0u;
  pid_t *some = numbers(kind, of, &found);

  for (uint32_t i = 0u; i < found; ++i) {
    count = add_relative(list, count, cap, some[i]);
  }

  lab_free(some);

  return count;
}

uint32_t usage_relatives(pid_t leader, relative *list, uint32_t count, uint32_t cap) {
  count = add_all(PROC_PGRP_ONLY, (uint32_t)leader, list, forget_ended(list, count), cap);

  /* The list grows while it is read, which covers all generations */
  for (uint32_t i = 0u; i < count; ++i) {
    count = add_all(PROC_PPID_ONLY, (uint32_t)list[i].pid, list, count, cap);
  }

  return count;
}

static int works_in(pid_t pid, const char *folder, const char *program) {
  struct proc_vnodepathinfo where;
  char path[PROC_PIDPATHINFO_MAXSIZE];
  size_t len = strlen(folder);

  return proc_pidpath(pid, path, sizeof(path)) > 0 && strcmp(path, program) == 0 && proc_pidinfo(pid, PROC_PIDVNODEPATHINFO, 0u, &where, (int)sizeof(where)) == (int)sizeof(where) &&
         strncmp(where.pvi_cdir.vip_path, folder, len) == 0 && (where.pvi_cdir.vip_path[len] == '\0' || where.pvi_cdir.vip_path[len] == '/');
}

uint32_t usage_settlers(const char *folder, const char *program, uint64_t since, relative *list, uint32_t count, uint32_t cap) {
  uint32_t found = 0u;
  pid_t *all = numbers(PROC_UID_ONLY, (uint32_t)getuid(), &found);

  for (uint32_t i = 0u; i < found; ++i) {
    if (all[i] > 1 && usage_started(all[i]) >= since && works_in(all[i], folder, program)) {
      count = add_relative(list, count, cap, all[i]);
    }
  }

  lab_free(all);

  return count;
}

const wall *isolation_walls(uint32_t *count) {
  static const wall WALLS[] = {
    { "network limited to this computer", WALL_YES, "a sandbox profile" },
    { "files written in the folder of the run only", WALL_YES, "a sandbox profile" },
    { "limits on processor time, open files and file size", WALL_YES, "limits of the process" },
    { "limit on memory", WALL_PARTLY, "measured ten times a second and enforced by the laboratory" },
    { "network of its own", WALL_NO, "this system has no network namespaces for ordinary users" },
    { "conditions of the network set by the system", WALL_NO, "it needs an administrator; the laboratory's proxies set them instead" }
  };

  *count = LAB_COUNT(WALLS);

  return WALLS;
}

int isolation_enter(char why[256]) {
  (void)lab_format(why, 256u, "this system has no network namespaces for ordinary users");

  return -1;
}

int isolation_child(const char *folder) {
  (void)folder;

  return 0; /* The words before the command do it */
}

uint32_t isolation_words(const char *folder, char *profile, size_t cap, const char *words[4], int isolated, const uint16_t *ports, uint32_t port_count) {
  char real[LAB_PATH_BYTES];
  struct stat st;

  if (!isolated && port_count == 0u) {
    return 0u;
  }

  /* A program that ran before may have put a link in the place of its folder */
  if (lstat(folder, &st) != 0 || !S_ISDIR(st.st_mode) || access(SANDBOX, X_OK) != 0 || lab_real_path(folder, real) != 0 || strpbrk(real, "\"\\") != NULL) {
    lab_die("programs cannot be isolated here, and the scenario asks for it");
  }

  if (isolated) {
    (void)lab_format(profile, cap,
                     "(version 1)(allow default)(deny network*)(allow network-bind network-inbound (local ip \"localhost:*\"))"
                     "(deny file-write*)(allow file-write* (subpath \"%s\"))(allow file-write* (literal \"/dev/null\"))(allow file-write* (literal \"/dev/dtracehelper\"))"
                     "(deny file-write-unlink (literal \"%s\"))",
                     real, real);
  } else {
    (void)lab_format(profile, cap, "(version 1)(allow default)(deny network-outbound)");
  }

  if (port_count == 0u) {
    size_t used = strlen(profile);

    (void)lab_format(profile + used, cap - used, "(allow network-outbound (remote ip \"localhost:*\"))");
  }

  for (uint32_t i = 0u; i < port_count; ++i) {
    size_t used = strlen(profile);

    (void)lab_format(profile + used, cap - used, "(allow network-outbound (remote ip \"localhost:%u\"))", (unsigned)ports[i]);
  }

  words[0] = SANDBOX;
  words[1] = "-p";
  words[2] = profile;

  return 3u;
}

int isolation_network(uint64_t latency, uint64_t jitter, double loss, uint64_t bandwidth, char why[256]) {
  (void)latency;
  (void)jitter;
  (void)loss;
  (void)bandwidth;
  (void)lab_format(why, 256u, "only an administrator may change the network of this system");

  return -1;
}

static void machine_facts(uint32_t *processors, uint64_t *memory) {
  size_t len = sizeof(*memory);
  int count = 0;
  size_t count_len = sizeof(count);

  *memory = 0u;
  (void)sysctlbyname("hw.memsize", memory, &len, NULL, 0u);
  (void)sysctlbyname("hw.logicalcpu", &count, &count_len, NULL, 0u);
  *processors = (uint32_t)count;
}

static int self_path(char *out, size_t cap) {
  uint32_t len = (uint32_t)cap;

  return _NSGetExecutablePath(out, &len);
}

int isolation_strict(char why[256]) {
  int ready = access(SANDBOX, X_OK) == 0;

  (void)lab_format(why, 256u, "%s", ready ? "" : "this system has no sandbox for programs");

  return ready ? 0 : -1;
}

#elif defined(__linux__)
#include <dirent.h>
#include <errno.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <net/if.h>
#include <sched.h>
#include <stddef.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/wait.h>

static int g_inside;

static int proc_text(pid_t pid, const char *leaf, char *out, size_t cap) {
  char path[64];

  (void)lab_format(path, sizeof(path), "/proc/%ld/%s", (long)pid, leaf);

  int fd = open(path, O_RDONLY | O_CLOEXEC);
  ssize_t n = fd >= 0 ? read(fd, out, cap - 1u) : -1;

  if (fd >= 0) {
    close(fd);
  }

  out[n > 0 ? n : 0] = '\0';

  return n > 0 ? 0 : -1;
}

/* A field of stat counted from 3, which is the first after the name */
static unsigned long long stat_field(const char *stat, uint32_t which) {
  const char *at = strrchr(stat, ')');

  for (uint32_t i = 2u; at != NULL && i < which; ++i) {
    at = strchr(at + 1, ' ');
  }

  return at != NULL ? strtoull(at + 1, NULL, 10) : 0u;
}

int usage_of(pid_t pid, process_usage *out) {
  char stat[1024];
  char path[64];

  if (proc_text(pid, "stat", stat, sizeof(stat)) != 0) {
    return -1;
  }

  out->processor = (double)(stat_field(stat, 14u) + stat_field(stat, 15u) + stat_field(stat, 16u) + stat_field(stat, 17u)) / (double)sysconf(_SC_CLK_TCK);
  out->memory = stat_field(stat, 24u) * (uint64_t)sysconf(_SC_PAGESIZE);

  char status[4096];
  const char *swapped = proc_text(pid, "status", status, sizeof(status)) == 0 ? strstr(status, "VmSwap:") : NULL;

  /* What the system moved away is still used */
  out->memory += swapped != NULL ? strtoull(swapped + 7, NULL, 10) * 1024u : 0u;
  (void)lab_format(path, sizeof(path), "/proc/%ld/fd", (long)pid);

  DIR *dir = opendir(path);

  out->files = 0u;

  while (dir != NULL && readdir(dir) != NULL) {
    out->files++;
  }

  if (dir != NULL) {
    closedir(dir);
    out->files -= out->files >= 2u ? 2u : 0u;
  }

  return 0;
}

uint64_t usage_started(pid_t pid) {
  char stat[1024];

  return proc_text(pid, "stat", stat, sizeof(stat)) == 0 ? stat_field(stat, 22u) : 0u;
}

/* Calls for each program there is, with a context */
static void each_program(void (*look)(pid_t pid, void *context), void *context) {
  DIR *dir = opendir("/proc");
  struct dirent *e;

  while (dir != NULL && (e = readdir(dir)) != NULL) {
    long pid = strtol(e->d_name, NULL, 10);

    if (pid > 1) {
      look((pid_t)pid, context);
    }
  }

  if (dir != NULL) {
    closedir(dir);
  }
}

typedef struct {
  pid_t leader;
  relative *list;
  uint32_t count;
  uint32_t cap;
  const char *folder;
  const char *program;
  uint64_t since;
} search;

static void look_for_relative(pid_t pid, void *context) {
  search *s = (search *)context;
  char stat[1024];

  if (proc_text(pid, "stat", stat, sizeof(stat)) != 0) {
    return;
  }

  int related = (pid_t)stat_field(stat, 5u) == s->leader;

  for (uint32_t i = 0u; i < s->count; ++i) {
    related |= (pid_t)stat_field(stat, 4u) == s->list[i].pid;
  }

  s->count = related ? add_relative(s->list, s->count, s->cap, pid) : s->count;
}

uint32_t usage_relatives(pid_t leader, relative *list, uint32_t count, uint32_t cap) {
  search s = { .leader = leader, .list = list, .count = forget_ended(list, count), .cap = cap };
  uint32_t before;

  /* Repeated until a pass adds nobody, which covers all generations */
  do {
    before = s.count;
    each_program(look_for_relative, &s);
  } while (s.count > before);

  return s.count;
}

static void look_for_settler(pid_t pid, void *context) {
  search *s = (search *)context;
  char name[64];
  char path[LAB_PATH_BYTES];
  size_t len = strlen(s->folder);

  if (usage_started(pid) < s->since) {
    return;
  }

  (void)lab_format(name, sizeof(name), "/proc/%ld/exe", (long)pid);

  ssize_t n = readlink(name, path, sizeof(path) - 1u);

  path[n > 0 ? n : 0] = '\0';

  if (strcmp(path, s->program) != 0) {
    return;
  }

  (void)lab_format(name, sizeof(name), "/proc/%ld/cwd", (long)pid);
  n = readlink(name, path, sizeof(path) - 1u);
  path[n > 0 ? n : 0] = '\0';

  if (strncmp(path, s->folder, len) == 0 && (path[len] == '\0' || path[len] == '/')) {
    s->count = add_relative(s->list, s->count, s->cap, pid);
  }
}

uint32_t usage_settlers(const char *folder, const char *program, uint64_t since, relative *list, uint32_t count, uint32_t cap) {
  search s = { .list = list, .count = count, .cap = cap, .folder = folder, .program = program, .since = since };

  each_program(look_for_settler, &s);

  return s.count;
}

/* Access rules by their numbers */
#define LANDLOCK_CREATE 444
#define LANDLOCK_ADD 445
#define LANDLOCK_RESTRICT 446
#define RULES_WANTED 3 /* The first that also keeps files from being emptied */
#define MAY_WRITE (1u << 1)
#define MAY_REMOVE (3u << 4)
#define MAY_MAKE (0x7fu << 6)
#define MAY_MOVE (1u << 13)
#define MAY_CUT (1u << 14)

static long landlock_version(void) { return syscall(LANDLOCK_CREATE, NULL, (size_t)0, 1u); }

static int may_change(long rules, const char *path, int flags, uint64_t rights) {
  struct {
    uint64_t rights;
    int32_t fd;
  } __attribute__((packed)) rule = { rights, open(path, O_PATH | O_NOFOLLOW | O_CLOEXEC | flags) };

  int ok = rule.fd >= 0 && syscall(LANDLOCK_ADD, rules, 1, &rule, 0u) == 0;

  if (rule.fd >= 0) {
    close(rule.fd);
  }

  return ok;
}

/* After this the process and all it starts can change nothing outside of the folder */
static int limit_writing(const char *folder) {
  uint64_t rights = MAY_WRITE | MAY_REMOVE | MAY_MAKE | MAY_MOVE | MAY_CUT;
  long rules = landlock_version() >= RULES_WANTED ? syscall(LANDLOCK_CREATE, &rights, sizeof(rights), 0u) : -1;
  int ok = rules >= 0 && folder != NULL && may_change(rules, folder, O_DIRECTORY, rights) && may_change(rules, "/dev/null", 0, rights & (MAY_WRITE | MAY_CUT)) &&
           syscall(LANDLOCK_RESTRICT, rules, 0u) == 0;

  if (rules >= 0) {
    close((int)rules);
  }

  return ok ? 0 : -1;
}

int isolation_strict(char why[256]) {
  if (landlock_version() < RULES_WANTED) {
    (void)lab_format(why, 256u, "this system cannot limit where a program writes");

    return -1;
  }

  return isolation_enter(why);
}

const wall *isolation_walls(uint32_t *count) {
  static wall walls[] = {
    { "network of its own", WALL_YES, "a network namespace without a privilege, where the system allows it" },
    { "conditions of the network set by the system", WALL_PARTLY, "inside that namespace, when the traffic control tool is installed" },
    { "no new privileges", WALL_YES, "a setting of the process" },
    { "dangerous system calls refused", WALL_YES, "a system call filter" },
    { "limits on processor time, open files and file size", WALL_YES, "limits of the process" },
    { "limit on memory", WALL_PARTLY, "measured ten times a second and enforced by the laboratory" },
    { "files written in the folder of the run only", WALL_NO, "this system cannot limit where a program writes" }
  };

  if (landlock_version() >= RULES_WANTED) {
    walls[LAB_COUNT(walls) - 1u].state = WALL_YES;
    walls[LAB_COUNT(walls) - 1u].how = "access rules of the system for contents and names, and a call filter for permissions, owners and times";
  }

  *count = LAB_COUNT(walls);

  return walls;
}

static int put(const char *path, const char *text) {
  int fd = open(path, O_WRONLY | O_CLOEXEC);
  int ok = fd >= 0 && write(fd, text, strlen(text)) == (ssize_t)strlen(text);

  if (fd >= 0) {
    close(fd);
  }

  return ok ? 0 : -1;
}

/* Moves this process into a network of its own. 0 when it did. */
static int enter_network(char why[256]) {
  char map[64];
  char groups[64];
  struct ifreq loopback;

  (void)lab_format(map, sizeof(map), "0 %ld 1", (long)getuid());
  (void)lab_format(groups, sizeof(groups), "0 %ld 1", (long)getgid());

  if (unshare(CLONE_NEWUSER | CLONE_NEWNET) != 0) {
    (void)lab_format(why, 256u, "the system refused a network namespace: %s", strerror(errno));

    return -1;
  }

  if (put("/proc/self/setgroups", "deny") != 0 || put("/proc/self/uid_map", map) != 0 || put("/proc/self/gid_map", groups) != 0) {
    (void)lab_format(why, 256u, "the namespace could not be set up: %s", strerror(errno));

    return -1;
  }

  int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);

  memset(&loopback, 0, sizeof(loopback));
  memcpy(loopback.ifr_name, "lo", 3u);
  loopback.ifr_flags = IFF_UP | IFF_RUNNING;

  int up = fd >= 0 && ioctl(fd, SIOCSIFFLAGS, &loopback) == 0;

  if (!up) {
    (void)lab_format(why, 256u, "the network of the namespace did not start: %s", strerror(errno));
  }

  net_close(fd);

  return up ? 0 : -1;
}

/*
 * A system may permit the first step and refuse a later one, and no process can
 * go back. A process that ends at once goes first, so this one stays where it
 * is unless every step is permitted. The other one answers with its reason, or
 * with an empty text.
 */
static int try_network(char why[256]) {
  int ends[2];

  (void)lab_format(why, 256u, "a network namespace could not be tried");

  if (pipe(ends) != 0) {
    return -1;
  }

  pid_t pid = fork();

  if (pid == 0) {
    char said[256] = "";

    (void)enter_network(said);
    _exit(write(ends[1], said, sizeof(said)) == (ssize_t)sizeof(said) ? 0 : 1);
  }

  close(ends[1]);

  char answer[256] = "";
  int answered = pid > 0 && read(ends[0], answer, sizeof(answer)) == (ssize_t)sizeof(answer);

  close(ends[0]);

  if (pid > 0) {
    (void)waitpid(pid, NULL, 0);
  }

  if (!answered) {
    return -1;
  }

  memcpy(why, answer, sizeof(answer));
  why[255] = '\0';

  return why[0] == '\0' ? 0 : -1;
}

int isolation_enter(char why[256]) {
  if (g_inside) {
    return 0;
  }

  if (try_network(why) != 0 || enter_network(why) != 0) {
    return -1;
  }

  g_inside = 1;

  return 0;
}

#if defined(__x86_64__)
#define THIS_ARCH AUDIT_ARCH_X86_64
#elif defined(__aarch64__)
#define THIS_ARCH AUDIT_ARCH_AARCH64
#endif

#define REFUSE_WITH(call, error) BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (call), 0, 1), BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | ((error) & SECCOMP_RET_DATA))
#define REFUSE(call) REFUSE_WITH(call, EPERM)
#define PERMIT(value) BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (value), 0, 1), BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW)
#define CONTROLS 8u /* How many are permitted below */
#define CLONE_NEW_ANY 0x7e020000u /* Every kind of namespace */

/* Of these the older headers know no names; the numbers are the same on both processors */
#define CALL_IO_URING_SETUP 425
#define CALL_OPEN_TREE 428
#define CALL_MOVE_MOUNT 429
#define CALL_FSOPEN 430
#define CALL_FSCONFIG 431
#define CALL_FSMOUNT 432
#define CALL_CLONE3 435
#define CALL_MOUNT_SETATTR 442
#define CALL_FCHMODAT2 452
#define CALL_SETXATTRAT 463
#define CALL_REMOVEXATTRAT 466
#define CALL_FILE_SETATTR 469

int isolation_child(const char *folder) {
#ifdef THIS_ARCH
  struct sock_filter rules[] = {
    BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, arch)),
    BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, THIS_ARCH, 1, 0),
    BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS),
    BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
    /* The same calls under other numbers, for programs with short pointers */
    BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, 0x40000000u, 0, 1),
    BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS),
    REFUSE(SYS_ptrace), REFUSE(SYS_mount), REFUSE(SYS_umount2), REFUSE(SYS_pivot_root), REFUSE(SYS_chroot), REFUSE(SYS_reboot),
    REFUSE(SYS_kexec_load), REFUSE(SYS_init_module), REFUSE(SYS_finit_module), REFUSE(SYS_delete_module), REFUSE(SYS_bpf), REFUSE(SYS_perf_event_open),
    REFUSE(SYS_setns), REFUSE(SYS_unshare), REFUSE(SYS_keyctl), REFUSE(SYS_add_key), REFUSE(SYS_request_key), REFUSE(SYS_process_vm_writev),
    REFUSE(SYS_process_vm_readv), REFUSE(SYS_swapon), REFUSE(SYS_swapoff), REFUSE(SYS_sethostname), REFUSE(SYS_userfaultfd),
    REFUSE(CALL_OPEN_TREE), REFUSE(CALL_MOVE_MOUNT), REFUSE(CALL_FSOPEN), REFUSE(CALL_FSCONFIG), REFUSE(CALL_FSMOUNT), REFUSE(CALL_MOUNT_SETATTR),
    /* The access rules do not cover who may use a file and when it changed, and no program here needs to set that */
    REFUSE(SYS_fchmod), REFUSE(SYS_fchmodat), REFUSE(CALL_FCHMODAT2), REFUSE(SYS_fchown), REFUSE(SYS_fchownat), REFUSE(SYS_utimensat),
    REFUSE(SYS_setxattr), REFUSE(SYS_lsetxattr), REFUSE(SYS_fsetxattr), REFUSE(CALL_SETXATTRAT),
    REFUSE(SYS_removexattr), REFUSE(SYS_lremovexattr), REFUSE(SYS_fremovexattr), REFUSE(CALL_REMOVEXATTRAT), REFUSE(CALL_FILE_SETATTR),
#ifdef SYS_chmod
    REFUSE(SYS_chmod), REFUSE(SYS_chown), REFUSE(SYS_lchown), REFUSE(SYS_utime), REFUSE(SYS_utimes), REFUSE(SYS_futimesat),
#endif
#ifdef SYS_kexec_file_load
    REFUSE(SYS_kexec_file_load),
#endif
    /* A filter cannot read what these two are told in memory. Programs fall back to the older calls when they are not there. */
    REFUSE_WITH(CALL_CLONE3, ENOSYS), REFUSE_WITH(CALL_IO_URING_SETUP, ENOSYS),
    /* Controls of a device or file system: only to ask about a terminal and to set up a descriptor */
    BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_ioctl, 0, 2u + 2u * CONTROLS),
    BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, args) + sizeof(uint64_t)),
    PERMIT(0x5401u), PERMIT(0x802c542au), PERMIT(0x540fu), PERMIT(0x5413u),
    PERMIT(0x541bu), PERMIT(0x5421u), PERMIT(0x5450u), PERMIT(0x5451u),
    BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | (EPERM & SECCOMP_RET_DATA)),
    /* A new process is fine, a new namespace is not */
    BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_clone, 0, 3),
    BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, args)),
    BPF_JUMP(BPF_JMP | BPF_JSET | BPF_K, CLONE_NEW_ANY, 0, 1),
    BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | (EPERM & SECCOMP_RET_DATA)),
    BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW)
  };
  struct sock_fprog program = { (unsigned short)LAB_COUNT(rules), rules };

  if (prctl(PR_SET_PDEATHSIG, 9, 0, 0, 0) != 0 || prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0 || limit_writing(folder) != 0) {
    return -1;
  }

  return prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &program, 0, 0);
#else
  (void)folder;

  return -1; /* Without a filter for this processor nothing is isolated */
#endif
}

uint32_t isolation_words(const char *folder, char *profile, size_t cap, const char *words[4], int isolated, const uint16_t *ports, uint32_t port_count) {
  (void)folder;
  (void)profile;
  (void)cap;
  (void)words;
  (void)isolated;
  (void)ports;
  (void)port_count;

  return 0u;
}

int isolation_network(uint64_t latency, uint64_t jitter, double loss, uint64_t bandwidth, char why[256]) {
  static const char *const TOOLS[] = { "/usr/sbin/tc", "/sbin/tc" };
  static const char *const NO_ENV[] = { NULL };
  char delay[32];
  char spread[32];
  char lost[32];
  char rate[32];
  const char *tool = access(TOOLS[0], X_OK) == 0 ? TOOLS[0] : TOOLS[1];

  if (!g_inside || access(tool, X_OK) != 0) {
    (void)lab_format(why, 256u, "%s", g_inside ? "the traffic control tool is not installed" : "the laboratory has no network of its own");

    return -1;
  }

  (void)lab_format(delay, sizeof(delay), "%lluus", (unsigned long long)latency);
  (void)lab_format(spread, sizeof(spread), "%lluus", (unsigned long long)jitter);
  (void)lab_format(lost, sizeof(lost), "%.4f%%", loss * 100.0);
  (void)lab_format(rate, sizeof(rate), "%llubit", (unsigned long long)(bandwidth * 8u));

  const char *argv[] = { tool, "qdisc", "replace", "dev", "lo", "root", "netem", "limit", "100000", "delay", delay, spread, "loss", lost, bandwidth > 0u ? "rate" : NULL, rate, NULL };
  process_plan plan = { "traffic control", argv, NO_ENV, NULL, NULL, { 0u, 10u, 0u, 0u, 4096u }, 0, NULL, 0u };
  char *said = NULL;
  int status = process_run(&plan, 10u * LAB_SECOND, &said, why);

  if (status > 0) {
    lab_clean(said);
    (void)lab_format(why, 256u, "traffic control refused: %s", said);
  }

  lab_free(said);

  return status == 0 ? 0 : -1;
}

static void machine_facts(uint32_t *processors, uint64_t *memory) {
  *processors = (uint32_t)sysconf(_SC_NPROCESSORS_ONLN);
  *memory = (uint64_t)sysconf(_SC_PHYS_PAGES) * (uint64_t)sysconf(_SC_PAGESIZE);
}

static int self_path(char *out, size_t cap) {
  ssize_t n = readlink("/proc/self/exe", out, cap - 1u);

  out[n > 0 ? n : 0] = '\0';

  return n > 0 ? 0 : -1;
}

#else
#error "The laboratory knows macOS and Linux. Another system needs these functions."
#endif

void platform_describe(char system[128], char machine[64], uint32_t *processors, uint64_t *memory) {
  struct utsname u;

  if (uname(&u) != 0) {
    memset(&u, 0, sizeof(u));
  }

  (void)lab_format(system, 128u, "%s %s", u.sysname, u.release);
  (void)lab_format(machine, 64u, "%s", u.machine);
  machine_facts(processors, memory);
}

int platform_program(char out[LAB_PATH_BYTES]) {
  char path[LAB_PATH_BYTES];

  return self_path(path, sizeof(path)) == 0 ? lab_real_path(path, out) : -1;
}

int platform_self(char out[LAB_PATH_BYTES]) {
  char *slash = platform_program(out) == 0 ? strrchr(out, '/') : NULL;

  if (slash == NULL) {
    return -1;
  }

  *slash = '\0';

  return 0;
}

static int run_tool(const char *const argv[]) {
  pid_t pid = fork();
  int status = 0;

  if (pid == 0) {
    int none = open("/dev/null", O_WRONLY);

    if (none >= 0) {
      (void)dup2(none, 1);
      (void)dup2(none, 2);
    }

    execv(argv[0], (char *const *)argv);
    _exit(127);
  }

  if (pid < 0 || waitpid(pid, &status, 0) < 0) {
    return -1;
  }

  return WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 0 : -1;
}

#ifdef __APPLE__
int volume_open(const char *folder, uint64_t bytes, char why[256]) {
  char image[LAB_PATH_BYTES];
  char mount[LAB_PATH_BYTES];
  char size[32];
  uint64_t mib = 1024u * 1024u;
  uint64_t held = bytes < 8u * mib ? 8u * mib : ((bytes + mib - 1u) / mib) * mib;

  lab_join(image, folder, "disk.dmg");
  lab_join(mount, folder, "out");
  (void)lab_format(size, sizeof(size), "%llum", (unsigned long long)(held / mib));

  if (lab_make_folder(mount) != 0) {
    (void)lab_format(why, 256u, "the mount of a volume cannot be made");

    return -1;
  }

  const char *create[] = { "/usr/bin/hdiutil", "create", "-size", size, "-fs", "APFS", "-volname", "pssl", "-ov", image, NULL };
  const char *attach[] = { "/usr/bin/hdiutil", "attach", "-nobrowse", "-mountpoint", mount, image, NULL };

  if (access("/usr/bin/hdiutil", X_OK) != 0 || run_tool(create) != 0 || run_tool(attach) != 0) {
    (void)lab_format(why, 256u, "a volume of its own cannot be made here");
    volume_close(folder);

    return -1;
  }

  return 0;
}

void volume_close(const char *folder) {
  char mount[LAB_PATH_BYTES];
  const char *detach[] = { "/usr/bin/hdiutil", "detach", mount, NULL };

  lab_join(mount, folder, "out");
  (void)run_tool(detach);
}
#else
int volume_open(const char *folder, uint64_t bytes, char why[256]) {
  (void)folder;
  (void)bytes;
  (void)lab_format(why, 256u, "a volume of its own cannot be made here");

  return -1;
}

void volume_close(const char *folder) { (void)folder; }
#endif

int volume_fill(const char *mount) {
  char path[LAB_PATH_BYTES];
  uint8_t block[65536];
  int fd;

  lab_join(path, mount, ".pssl-filler");
  fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);

  if (fd < 0) {
    return errno == ENOSPC ? 0 : -1;
  }

  memset(block, 0xa5, sizeof(block));

  for (size_t chunk = sizeof(block); chunk > 0u; chunk /= 2u) {
    for (;;) {
      ssize_t wrote = write(fd, block, chunk);

      if (wrote < 0) {
        if (errno != ENOSPC) {
          (void)close(fd);

          return -1;
        }

        break;
      }

      if (wrote == 0) {
        (void)close(fd);

        return -1;
      }
    }
  }

  (void)close(fd);

  return 0;
}

void volume_empty(const char *mount) {
  char path[LAB_PATH_BYTES];

  lab_join(path, mount, ".pssl-filler");
  (void)unlink(path);
}
