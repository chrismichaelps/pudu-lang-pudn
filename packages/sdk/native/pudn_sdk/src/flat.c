/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Flat forms of the calls that take option structs, for callers that can pass
 * only scalars, text, and opaque handles. An empty text means not given.
 */
#include <string.h>
#include "engine.h"

static const char *given(const char *text) {
  return text != NULL && text[0] != '\0' ? text : NULL;
}

static int is_port(int32_t port) {
  return port >= 0 && port <= UINT16_MAX;
}

const char *pudn_sdk_text(const char *memory) {
  return memory;
}

int32_t pudn_session_open_flat(const char *state_dir, const char *download_dir, int32_t peer_port, int32_t gateway_port,
                               int32_t reach, const char *advertise, const char *relay,
                               const char *directory, pudn_session **out) {
  *out = NULL;

  if (!is_port(peer_port) || !is_port(gateway_port) || reach < PUDN_REACH_OPEN || reach > PUDN_REACH_THIS_MACHINE) {
    return PUDN_SDK_ERR_ARG;
  }

  pudn_session_options options = {
    state_dir, download_dir, (uint16_t)peer_port, (uint16_t)gateway_port,
    reach == PUDN_REACH_QUIET || (reach == PUDN_REACH_THIS_MACHINE && given(directory) == NULL),
    reach == PUDN_REACH_THIS_MACHINE, given(advertise), given(relay), 0u, 0u, given(directory)
  };

  return pudn_session_open(&options, out);
}

typedef int32_t (*source_fn)(pudn_session *s, const char *value, const pudn_add_options *options, char *id);

static int32_t add_descriptor(pudn_session *s, const char *value, const pudn_add_options *options, char *id) {
  return pudn_session_add_descriptor(s, value, strlen(value), options, id);
}

static const source_fn SOURCES[] = {
  [PUDN_SOURCE_PATH] = pudn_session_add_path,
  [PUDN_SOURCE_LINK] = pudn_session_add_link,
  [PUDN_SOURCE_DESCRIPTOR] = add_descriptor
};

int32_t pudn_session_add_flat(pudn_session *session, int32_t source, const char *value, const char *name, int64_t block_size,
                              int32_t sign, const char *download_dir, int32_t paused, int32_t location, char **out_id) {
  char id[PUDN_SDK_ID_BYTES];

  *out_id = NULL;

  if (source < 0 || (size_t)source >= sizeof(SOURCES) / sizeof(SOURCES[0]) || value == NULL || block_size < 0 ||
      block_size > PUDN_PLAYER_MAX_BLOCK_BYTES) {
    return PUDN_SDK_ERR_ARG;
  }

  pudn_add_options options = { given(name), (uint32_t)block_size, sign, given(download_dir), paused, location };
  int32_t rc = SOURCES[source](session, value, &options, id);

  if (rc != PUDN_SDK_OK) {
    return rc;
  }

  *out_id = sdk_strdup(id);

  return *out_id != NULL ? PUDN_SDK_OK : PUDN_SDK_ERR_OOM;
}

int32_t pudn_relay_open_flat(int32_t port, int32_t reach, const char *directory, pudn_relay **out) {
  *out = NULL;

  return is_port(port) ? pudn_relay_open((uint16_t)port, (pudn_reach)reach, given(directory), out) : PUDN_SDK_ERR_ARG;
}
