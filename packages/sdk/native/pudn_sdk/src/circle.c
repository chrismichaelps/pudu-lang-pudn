/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 */
#include <stdio.h>
#include <string.h>
#include "circle.h"

/* What a screen can draw; anything else is only a device */
static const char *const KINDS[] = { "phone", "tablet", "laptop", "computer", "server" };

const char *circle_kind(const char *text) {
  for (size_t i = 0u; text != NULL && i < sizeof(KINDS) / sizeof(KINDS[0]); ++i) {
    if (strcmp(KINDS[i], text) == 0) {
      return KINDS[i];
    }
  }
  return "device";
}

void circle_id(const char *code, char id[PUDN_SDK_ID_BYTES]) {
  char text[64];
  char digest[65];
  int len = snprintf(text, sizeof(text), "PUDN-DEVICE-V1|%s", code);
  (void)pudn_secure_sha256_hex((const uint8_t *)text, (size_t)len, digest);
  memcpy(id, digest, PUDN_SDK_ID_BYTES - 1u);
  id[PUDN_SDK_ID_BYTES - 1u] = '\0';
}

int circle_make(const char *name, const char *kind, const sdk_invite *address, sdk_device *out) {
  pudn_buf link = { NULL, 0u, 0u, 0 };
  pudn_parsed_uri ways = address->hints;
  ways.name[0] = '\0';
  memset(out, 0, sizeof(*out));
  int ok = sdk_invite_link(address->code, &ways, &link) == PUDN_SDK_OK && link.len < sizeof(out->address);
  if (ok) {
    memcpy(out->address, link.data, link.len + 1u);
    circle_id(address->code, out->id);
    sdk_text_clean(out->name, sizeof(out->name), name, 0);
    snprintf(out->kind, sizeof(out->kind), "%s", circle_kind(kind));
  }
  pudn_buf_free(&link);
  return ok;
}

static uint32_t place_of(const sdk_circle *c, const char *id) {
  uint32_t i = 0u;
  while (i < c->count && strcmp(c->devices[i].id, id) != 0) {
    ++i;
  }
  return i;
}

int circle_add(sdk_circle *c, const sdk_device *device) {
  uint32_t i = place_of(c, device->id);
  if (i == CIRCLE_MOST_DEVICES - 1u) {
    return 0;
  }
  if (i == c->count || memcmp(&c->devices[i], device, sizeof(*device)) != 0) {
    c->devices[i] = *device;
    c->count += i == c->count;
    c->version++;
  }
  return 1;
}

void circle_remove(sdk_circle *c, const char *id) {
  uint32_t i = place_of(c, id);
  if (i < c->count) {
    memmove(&c->devices[i], &c->devices[i + 1u], (c->count - i - 1u) * sizeof(c->devices[0]));
    c->count--;
    c->version++;
  }
}

void circle_replace(sdk_circle *c, const sdk_device *devices, uint32_t count) {
  c->count = count < CIRCLE_MOST_DEVICES ? count : CIRCLE_MOST_DEVICES;
  memcpy(c->devices, devices, c->count * sizeof(c->devices[0]));
  c->version++;
}

const sdk_device *circle_find(const sdk_circle *c, const char *id) {
  uint32_t i = place_of(c, id);
  return i < c->count ? &c->devices[i] : NULL;
}

void circle_put(pudn_buf *b, const sdk_device *device, int for_devices) {
  pudn_buf_printf(b, "{\"device\":\"%s\",\"name\":", device->kind);
  pudn_buf_json(b, device->name);
  pudn_buf_text(b, for_devices ? ",\"address\":" : ",\"id\":");
  pudn_buf_json(b, for_devices ? device->address : device->id);
  pudn_buf_text(b, "}");
}
