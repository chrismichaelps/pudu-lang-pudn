/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Targets of the engine: everything that reads bytes from somebody else. Only
 * the engine files of this folder are linked with a program under test.
 */
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "engine_session.h"
#include "harness.h"
#include "invite.h"
#include "location.h"
#include "pudn_accel.h"
#include "pudn_format.h"
#include "pudn_http.h"
#include "pudn_player.h"
#include "pudn_sdk.h"
#include "websocket.h"

#define SMALL 4096u
#define BODY 1024u

static char *as_text(const uint8_t *data, size_t len) {
  char *text = (char *)malloc(len + 1u);

  if (text == NULL) {
    abort();
  }

  memcpy(text, data, len);
  text[len] = '\0';

  return text;
}

static void json(const uint8_t *data, size_t len) {
  char *text = as_text(data, len);

  pudn_json_free(pudn_json_parse(text, len));
  free(text);
}

/* What was read must be written, and read again to the same bytes */
static void descriptor(const uint8_t *data, size_t len) {
  char *text = as_text(data, len);
  pudn_descriptor *one = NULL;

  if (pudn_descriptor_parse(text, len, &one) == PUDN_PLAYER_OK) {
    pudn_buf first = { NULL, 0u, 0u, 0 };

    if (one->block_size > 0u && pudn_descriptor_encode(one, &first) == PUDN_PLAYER_OK) {
      pudn_descriptor *two = NULL;
      pudn_buf second = { NULL, 0u, 0u, 0 };

      PROMISE(pudn_descriptor_parse(first.data, first.len, &two) == PUDN_PLAYER_OK);
      PROMISE(pudn_descriptor_encode(two, &second) == PUDN_PLAYER_OK);
      PROMISE(strcmp(first.data, second.data) == 0);
      pudn_descriptor_free(two);
      pudn_buf_free(&second);
    }

    pudn_buf_free(&first);
    pudn_descriptor_free(one);
  }

  free(text);
}

static void same_ways(const pudn_parsed_uri *one, const pudn_parsed_uri *two) {
  PROMISE(one->peer_count == two->peer_count && one->relay_count == two->relay_count);

  for (uint32_t i = 0u; i < one->peer_count; ++i) {
    PROMISE(strcmp(one->peers[i], two->peers[i]) == 0);
  }

  for (uint32_t i = 0u; i < one->relay_count; ++i) {
    PROMISE(strcmp(one->relays[i], two->relays[i]) == 0);
  }
}

static void share_link(const uint8_t *data, size_t len) {
  char *text = as_text(data, len);
  pudn_parsed_uri uri;

  if (pudn_uri_parse(text, &uri) == PUDN_PLAYER_OK) {
    pudn_buf out = { NULL, 0u, 0u, 0 };
    pudn_parsed_uri back;

    PROMISE(pudn_link_format(&uri, &out) == PUDN_PLAYER_OK);
    PROMISE(pudn_uri_parse(out.data, &back) == PUDN_PLAYER_OK);
    PROMISE(strcmp(uri.name, back.name) == 0);
    same_ways(&uri, &back);
    pudn_buf_free(&out);
  }

  free(text);
}

static void http(const uint8_t *data, size_t len) {
  int other = -1;
  int fd = fuzz_line(data, len, &other);
  pudn_http_request request;

  if (fd >= 0) {
    (void)pudn_http_read_request(fd, BODY, &request);
    pudn_http_request_free(&request);
    close(fd);
    close(other);
  }
}

/* A link made from what was read must lead to the same place in the same ways */
static void invitation(const uint8_t *data, size_t len) {
  char *text = as_text(data, len);
  sdk_invite one;

  if (sdk_invite_read(text, &one) == PUDN_SDK_OK) {
    size_t symbols = strlen(one.code);
    pudn_buf out = { NULL, 0u, 0u, 0 };
    sdk_invite two;

    PROMISE(symbols == SDK_CODE_SHORT || symbols == SDK_CODE_LONG);
    PROMISE(sdk_invite_link(one.code, &one.hints, &out) == PUDN_SDK_OK);
    PROMISE(sdk_invite_read(out.data, &two) == PUDN_SDK_OK);
    PROMISE(strcmp(one.code, two.code) == 0 && strcmp(one.hints.name, two.hints.name) == 0);
    same_ways(&one.hints, &two.hints);
    pudn_buf_free(&out);
  }

  free(text);
}

static void film(const uint8_t *data, size_t len) {
  pudn_mp4_info info;

  (void)pudn_mp4_probe_buf(data, len, &info);
}

static void media(const uint8_t *data, size_t len) {
  pudn_media_info info;

  (void)pudn_media_probe_buf(data, len, "input.bin", &info);
}

static void subtitle(const uint8_t *data, size_t len) {
  char out[SMALL];
  size_t made = 0u;

  if (pudn_subtitle_srt_to_vtt(data, len, out, sizeof(out), &made) == PUDN_PLAYER_OK) {
    PROMISE(made <= sizeof(out));
  }
}

static void unpack(const uint8_t *data, size_t len) {
  uint8_t *stage = (uint8_t *)(uintptr_t)pudn_accel_stage_a((int32_t)len);

  if (stage != NULL) {
    memcpy(stage, data, len);
    PROMISE(pudn_accel_lz_decompress((int32_t)len, (int32_t)SMALL) <= (int32_t)SMALL);
  }
}

static int one_root(void *user, uint32_t index, char out[65]) {
  (void)user;
  memset(out, 'a', 64u);
  out[64] = '\0';

  return index == 0u;
}

static void handshake(const uint8_t *data, size_t len) {
  int other = -1;
  int fd = fuzz_line(data, len, &other);
  pudn_secure_conn conn;

  if (fd >= 0) {
    PROMISE(pudn_secure_handshake_server(fd, PUDN_CAP_AEAD, one_root, NULL, &conn) != PUDN_PLAYER_OK);
    close(fd);
    close(other);
  }
}

static void websocket(const uint8_t *data, size_t len) {
  int other = -1;
  int fd = fuzz_line(data, len, &other);

  if (fd >= 0) {
    (void)sdk_websocket_accept(fd);
    close(fd);
    close(other);
  }
}

/* Edits lie in order within the file, and what comes out can be looked through again */
static void location(const uint8_t *data, size_t len) {
  sdk_edits edits = { NULL, 0u, 0u, NULL, 0u, 0u };
  sdk_edits more = { NULL, 0u, 0u, NULL, 0u, 0u };
  location_source source = { -1, data, len };
  location_finding finding = LOCATION_UNKNOWN;
  uint8_t *after = (uint8_t *)malloc(len + 1u);

  PROMISE(after != NULL && sdk_location_look(&source, "input", 0u, &edits, &finding) == PUDN_SDK_OK);
  memcpy(after, data, len);
  sdk_edits_apply(&edits, 0u, after, len);

  for (uint32_t i = 0u; i < edits.count; ++i) {
    PROMISE(edits.list[i].len <= len && edits.list[i].at <= len - edits.list[i].len);
    PROMISE(i == 0u || edits.list[i - 1u].at + edits.list[i - 1u].len <= edits.list[i].at);
  }

  PROMISE(finding != LOCATION_NONE || edits.count == 0u);
  source.data = after;
  PROMISE(sdk_location_look(&source, "input", 0u, &more, &finding) == PUDN_SDK_OK);

  free(after);
  free(edits.list);
  free(edits.bytes);
  free(more.list);
  free(more.bytes);
}

const fuzz_target FUZZ_TARGETS[] = {
  { "calls", fuzz_calls }, { "descriptor", descriptor }, { "directory", fuzz_directory }, { "edits", fuzz_edits }, { "film", film }, { "handshake", handshake }, { "http", http }, { "invitation", invitation },
  { "json", json }, { "kept-channels", fuzz_kept_channels }, { "kept-drops", fuzz_kept_drops }, { "kept-objects", fuzz_kept_objects }, { "link", share_link }, { "location", location }, { "media", media },
  { "notice", fuzz_notice }, { "replies", fuzz_replies }, { "requests", fuzz_requests }, { "subtitle", subtitle }, { "talk", fuzz_talk }, { "unpack", unpack }, { "websocket", websocket }, { NULL, NULL }
};
