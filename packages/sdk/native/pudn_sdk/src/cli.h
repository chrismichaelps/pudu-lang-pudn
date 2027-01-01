/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * What the commands of the pudn program share.
 */
#ifndef PUDN_SDK_CLI_H
#define PUDN_SDK_CLI_H

#include <signal.h>
#include <stdio.h>
#include "engine.h"

#define CLI_MOST_OPERANDS 32

typedef struct {
  const char *operands[CLI_MOST_OPERANDS];
  int operand_count;
  const char *to;
  const char *name;
  const char *note;
  const char *output;
  const char *relay;
  const char *advertise;
  const char *directory;
  const char *block_size;
  const char *port;
  const char *gateway_port;
  const char *down;
  const char *up;
  const char *files;
  const char *web;
  const char *certificate;
  const char *key;
  const char *rate;
  const char *host_rate;
  const char *host_connections;
  const char *drain;
  const char *ratio;
  const char *seconds;
  const char *most;
  const char *patience;
  const char *remove;
  const char *status_port;
  int json;
  int sign;
  int paused;
  int detach;
  int delete_data;
  int print_only;
  int no_discovery;
  int local_only;
  int yes;
  int remember;
  int confirm;
  int box;
  int trust;
  int ask;
  int forget;
  int close;
  int keep_place;
  int withdraw;
  int end;
  int secret;
  int fetch;
  int restore;
  int usual;
  int hold;
} cli_args;

extern volatile sig_atomic_t g_stop;
void on_signal(int sig);
int fail(const char *text);
void print_clean(FILE *out, const char *text);
char *absolute(const char *path);
int call_daemon(const char *method, const char *path, const char *body, char **out);
int request(const char *method, const char *path, const char *body, char **out);
const char *human(uint64_t bytes, char out[24]);
uint64_t number(const pudn_json_doc *doc, const pudn_json_node *node, const char *key);
const char *text_of(const pudn_json_doc *doc, const pudn_json_node *node, const char *key);
int print_member(const cli_args *a, const char *text, const char *key);
char *member(const char *text, const char *key);

/* cli_send.c */
int cmd_send(const cli_args *a);
int cmd_receive(const cli_args *a);
int cmd_circle(const cli_args *a);
int cmd_drops(const cli_args *a);
int cmd_contacts(const cli_args *a);
int cmd_name(const cli_args *a);
int choose_location(const cli_args *a, int32_t *location);

/* cli_manage.c */
int cmd_limit(const cli_args *a);
int cmd_goal(const cli_args *a);
int cmd_queue(const cli_args *a);
int cmd_check(const cli_args *a);
int cmd_start(const cli_args *a);
int cmd_label(const cli_args *a);
int cmd_turn(const cli_args *a);
int cmd_move(const cli_args *a);
int cmd_priority(const cli_args *a);

/* cli_channel.c */
int cmd_publish(const cli_args *a);
int cmd_follow(const cli_args *a);
int cmd_channels(const cli_args *a);

#endif /* PUDN_SDK_CLI_H */
