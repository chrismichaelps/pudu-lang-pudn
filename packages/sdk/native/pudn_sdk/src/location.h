/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Where a photo or film was taken, as cameras write it into the file. The file
 * itself is never changed: what differs is kept beside it and laid over its
 * bytes whenever they are read.
 */
#ifndef PUDN_SDK_LOCATION_H
#define PUDN_SDK_LOCATION_H

#include <stddef.h>
#include <stdint.h>
#include "pudn_format.h"

typedef enum {
  LOCATION_NONE = 0,       /* The file names no place */
  LOCATION_FOUND = 1,      /* It did, and the edits take it out */
  LOCATION_UNKNOWN = 2     /* Nobody can say; the edits take out what was found */
} location_finding;

typedef struct {
  uint64_t at;             /* Counted over the whole object */
  uint32_t len;
  uint32_t from;           /* Where its bytes begin among all of them */
} location_edit;

/* Ordered by place, without overlaps */
typedef struct {
  location_edit *list;
  uint32_t count;
  uint32_t cap;
  uint8_t *bytes;
  size_t used;
  size_t room;
} sdk_edits;

/* An open file, or bytes in memory when data is set */
typedef struct {
  int fd;
  const uint8_t *data;
  uint64_t size;
} location_source;

int32_t sdk_location_look(const location_source *source, const char *name, uint64_t offset, sdk_edits *edits, location_finding *finding);
typedef int32_t (*location_told_fn)(void *user, const char *path, location_finding finding);
int32_t sdk_location_survey(const char *path, location_told_fn told, void *user);

void sdk_edits_apply(const sdk_edits *edits, uint64_t offset, uint8_t *data, size_t len);
int32_t sdk_edits_save(const sdk_edits *edits, const char *path);
int32_t sdk_edits_load(const char *path, uint64_t total, sdk_edits **out);
void sdk_edits_free(sdk_edits *edits);

/* The pudn_location a request names: KEEP when it names none, -1 when it is not one */
int32_t sdk_location_asked(const pudn_json_doc *doc, const pudn_json_node *request);
int32_t sdk_location_named(const char *name);
const char *sdk_location_name(int32_t location);

#endif /* PUDN_SDK_LOCATION_H */
