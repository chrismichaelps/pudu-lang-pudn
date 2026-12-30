/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * NAME
 *      sdk_gate - who may stay when more callers come than there are places
 *
 * DESCRIPTION
 *      A caller that proved it holds a link stays while it asks for something.
 *      When every place is taken, a newcomer gets the one of a caller that has
 *      proved nothing yet, the oldest from the address with the most of them, so
 *      one address cannot keep everybody else out. Only then does a caller that
 *      has been silent for long lose its place.
 */
#ifndef PUDN_SDK_GATE_H
#define PUDN_SDK_GATE_H

#include <pthread.h>
#include <stdint.h>

#define SDK_MAX_INBOUND 128u
#define SDK_GATE_IDLE_MS 10000u

typedef struct {
  uint64_t came_at;
  uint64_t asked_at;                /* 0 until it proved that it holds a link */
  uint8_t address[16];
  int fd;                           /* -1 while its line is still being made */
  int taken;
} sdk_place;

typedef struct {
  pthread_mutex_t lock;
  sdk_place places[SDK_MAX_INBOUND];
  uint32_t numbers[SDK_MAX_INBOUND]; /* Grows with every change of hands */
  uint32_t leaving;                 /* Told to go, and not gone yet */
} sdk_gate;

/* Names the place and its holder, so that a former holder cannot touch it. 0 is nobody. */
typedef uint64_t sdk_pass;

void sdk_gate_init(sdk_gate *gate);
void sdk_gate_destroy(sdk_gate *gate);
void sdk_gate_address(int fd, uint8_t address[16]);
/* 0 when nobody has to make room, and the newcomer has to go */
sdk_pass sdk_gate_enter(sdk_gate *gate, int fd, const uint8_t address[16], uint64_t now);
/* For a line made after its place was taken. 0 when the place is lost. */
int sdk_gate_line(sdk_gate *gate, sdk_pass pass, int fd);
/* It proved to hold a link, or asked for something */
void sdk_gate_asked(sdk_gate *gate, sdk_pass pass, uint64_t now);
/* Before its line is closed, as another line may get the same number */
void sdk_gate_leave(sdk_gate *gate, sdk_pass pass);

#endif
