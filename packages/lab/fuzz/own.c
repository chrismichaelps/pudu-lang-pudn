/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Targets of the laboratory itself, which reads bytes from strangers as well.
 */
#include <string.h>

#include "harness.h"
#include "scenario.h"
#include "wire.h"

static void own_json(const uint8_t *data, size_t len) {
  char why[160];
  json *value = json_read((const char *)data, len, why);

  if (value != NULL) {
    lab_text one = { NULL, 0u, 0u };
    lab_text two = { NULL, 0u, 0u };

    json_write(&one, value, 0);

    json *again = json_read(one.data, one.len, why);

    PROMISE(again != NULL);
    json_write(&two, again, 0);
    PROMISE(one.len == two.len && memcmp(one.data, two.data, one.len) == 0);
    json_free(again);
    json_free(value);
    lab_text_free(&one);
    lab_text_free(&two);
  }
}

static void own_scenario(const uint8_t *data, size_t len) {
  char why[256];
  json *value = json_read((const char *)data, len, why);

  if (value != NULL) {
    scenario_free(scenario_from(value, why));
  }
}

static void own_descriptor(const uint8_t *data, size_t len) {
  char why[160];
  wire_object object;

  if (object_read(&object, (const char *)data, len, why) == 0) {
    object_free(&object);
  }
}

static void own_link(const uint8_t *data, size_t len) {
  char why[160];
  wire_link link;
  lab_text text = { NULL, 0u, 0u };

  lab_put(&text, data, len);
  lab_put(&text, "", 1u);
  (void)link_read(text.data, &link, why);
  lab_text_free(&text);
}

static void own_invitation(const uint8_t *data, size_t len) {
  drop_invite invite;
  lab_text text = { NULL, 0u, 0u };

  lab_put(&text, data, len);
  lab_put(&text, "", 1u);

  if (drop_read(text.data, &invite) == 0) {
    drop_invite again;

    PROMISE(drop_read(invite.code, &again) == 0 && strcmp(invite.code, again.code) == 0);
  }

  lab_text_free(&text);
}

static void own_unpack(const uint8_t *data, size_t len) {
  lab_text out = { NULL, 0u, 0u };

  (void)wire_unpack(data, len, len >= 2u ? (uint32_t)data[0] | (uint32_t)data[1] << 8 : 0u, &out);
  lab_text_free(&out);
}

static void own_reply(const uint8_t *data, size_t len) {
  directory_reply reply;

  (void)directory_read_reply(data, len, &reply);
}

const fuzz_target FUZZ_TARGETS[] = {
  { "descriptor", own_descriptor }, { "invitation", own_invitation }, { "json", own_json }, { "link", own_link }, { "reply", own_reply }, { "scenario", own_scenario }, { "unpack", own_unpack }, { NULL, NULL }
};
