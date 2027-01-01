/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * What the laboratory asks of the system: programs of its own, sockets on this
 * computer, and walls around both. What a system cannot do is said, not hidden.
 */
#ifndef LAB_PLATFORM_H
#define LAB_PLATFORM_H

#include <pthread.h>

#include "base.h"

/* Ctrl-C and its like ask for an orderly end. Everybody who waits looks at this. */
void platform_catch_signals(void);
int platform_cancelled(void);
void platform_cancel(void);

/* Starts a thread with a small stack. 0 when it runs. */
int platform_thread(pthread_t *thread, void *(*work)(void *), void *context);

/* Sockets. Only this computer is ever reached. Deadlines are moments of lab_now_us. */

int net_listen(uint16_t port, uint16_t *bound);
int net_accept(int listener, uint64_t deadline);
int net_connect(uint16_t port, uint64_t deadline);
/* Both return 0 only when everything has passed */
int net_read(int fd, void *out, size_t len, uint64_t deadline);
int net_write(int fd, const void *data, size_t len, uint64_t deadline);
/* What there is, up to len; 0 at the end, -1 for an error or a late answer */
long net_read_some(int fd, void *out, size_t len, uint64_t deadline);
/* What fits now: 0 when nothing does, -1 when the line is gone */
long net_write_some(int fd, const void *data, size_t len);
/* Nothing more will be sent, though more may be read */
void net_finish(int fd);
/* Ends a connection for whoever waits on it; it still has to be closed */
void net_abort(int fd);
int net_udp(uint16_t port, uint16_t *bound);
int net_udp_send(int fd, uint16_t port, const void *data, size_t len);
long net_udp_read(int fd, void *out, size_t len, uint16_t *from, uint64_t deadline);
void net_close(int fd);
/* A port that was free a moment ago */
uint16_t net_free_port(void);

/* Programs */

typedef struct {
  uint64_t memory;               /* Bytes, of the program and all it started */
  uint64_t processor;            /* Seconds, of the program and all it started */
  uint64_t open_files;
  uint64_t file_bytes;           /* Largest file it may write, 0 for no limit */
  uint64_t output;               /* Kept of what it prints; the rest is dropped */
} process_limits;

typedef struct {
  const char *name;
  const char *const *argv;       /* Ends with NULL; the first is a path */
  const char *const *env;        /* All it gets: nothing is inherited */
  const char *folder;            /* The only place it may write when it is isolated */
  const char *log;               /* Where its output goes as well, or NULL */
  process_limits limits;
  int isolated;
  const uint16_t *ports;         /* When set, the only ports it may connect to */
  uint32_t port_count;
} process_plan;

typedef enum { PROCESS_RUNNING, PROCESS_EXITED, PROCESS_KILLED, PROCESS_CRASHED, PROCESS_OVER_LIMIT } process_state;
extern const char *const PROCESS_STATE_NAMES[];

typedef struct {
  double processor;              /* Seconds so far */
  uint64_t memory;
  uint64_t most_memory;
  uint32_t files;
  uint32_t most_files;
} process_usage;

typedef struct lab_process lab_process;

lab_process *process_start(const process_plan *plan, char why[256]);
/* Asks it to end, then forces it after the grace time */
process_state process_stop(lab_process *process, uint64_t grace);
void process_kill(lab_process *process);
/* What it is once it ended, or PROCESS_RUNNING when it did not in time */
process_state process_wait(lab_process *process, uint64_t timeout);
process_state process_look(lab_process *process);
int process_status(const lab_process *process); /* Exit status, or the signal */
long process_id(const lab_process *process);
process_usage process_measure(lab_process *process);
/* A copy of what it printed so far, for the caller to free */
char *process_output(lab_process *process, size_t *len);
/* Waits for a line with this in it. NULL when the program ended or time ran out. */
char *process_wait_line(lab_process *process, const char *needle, uint64_t timeout);
void process_free(lab_process *process); /* Ends it when it still runs */
/* Runs to the end. Returns its exit status, or -1 when it did not end by itself. */
int process_run(const process_plan *plan, uint64_t timeout, char **output, char why[256]);

/* The file in which every program is recorded */
void process_ledger(const char *path);
uint32_t process_end_leftovers(const char *path);
uint32_t process_running_count(void);
/* Programs found outside the group of the program that started them, since the laboratory began */
uint32_t process_escaped_count(void);

/* Walls */

typedef enum { WALL_YES, WALL_NO, WALL_PARTLY } wall_state;
typedef struct {
  const char *what;
  wall_state state;
  const char *how;
} wall;
const wall *isolation_walls(uint32_t *count);
/* Moves the laboratory itself into its own network, where the system can. 0 when it did. */
int isolation_enter(char why[256]);
/* What programs that must be isolated need before the first of them starts. 0 when it is there. */
int isolation_strict(char why[256]);
/* Called in the child just before the program: 0 to go on */
int isolation_child(const char *folder);
/* The words before a command that put it behind walls; the count of them */
uint32_t isolation_words(const char *folder, char *profile, size_t cap, const char *words[4], int isolated, const uint16_t *ports, uint32_t port_count);
/* Conditions of the system's own network, only after isolation_enter. The text is for the report. */
int isolation_network(uint64_t latency_us, uint64_t jitter_us, double loss, uint64_t bandwidth, char why[256]);

/* A volume of its own for one participant. 0 when it is mounted at folder/out. */
int volume_open(const char *folder, uint64_t bytes, char why[256]);
void volume_close(const char *folder);
/* Writes filler until the volume is full. 0 when a write failed for lack of space. */
int volume_fill(const char *mount);
void volume_empty(const char *mount);

/* Instruments */

#define INSTRUMENTS_MOST 8u

typedef struct {
  const char *what;
  wall_state state;
  char how[160];
} instrument;

/* Tries each on a small program with a fault, built in this folder. Returns how many there are. */
uint32_t instruments_look(const char *folder, instrument *out, uint32_t cap);

/* Name and version of the system, its processor and memory */
void platform_describe(char system[128], char machine[64], uint32_t *processors, uint64_t *memory);
/* The folder of this program */
int platform_self(char out[LAB_PATH_BYTES]);
/* The file of this program */
int platform_program(char out[LAB_PATH_BYTES]);

#endif
