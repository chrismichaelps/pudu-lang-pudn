/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Targets of the engine: everything that reads bytes from somebody else. This
 * is the only file of the laboratory that is linked with a program under test.
 */
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "harness.h"
#include "pudn_accel.h"
#include "pudn_format.h"
#include "pudn_http.h"
#include "pudn_player.h"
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

static void share_link(const uint8_t *data, size_t len) {
  char *text = as_text(data, len);
  pudn_parsed_uri uri;

  if (pudn_uri_parse(text, &uri) == PUDN_PLAYER_OK) {
    pudn_buf out = { NULL, 0u, 0u, 0 };
    pudn_parsed_uri back;

    PROMISE(pudn_link_format(&uri, &out) == PUDN_PLAYER_OK);
    PROMISE(pudn_uri_parse(out.data, &back) == PUDN_PLAYER_OK);
    PROMISE(strcmp(uri.name, back.name) == 0 && uri.peer_count == back.peer_count && uri.relay_count == back.relay_count);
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

const fuzz_target FUZZ_TARGETS[] = {
  { "descriptor", descriptor }, { "film", film }, { "handshake", handshake }, { "http", http }, { "json", json }, { "link", share_link },
  { "media", media }, { "subtitle", subtitle }, { "unpack", unpack }, { "websocket", websocket }, { NULL, NULL }
};
