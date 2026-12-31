/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Both halves of RFC 6455, without extensions. Message boundaries carry no
 * meaning here, so frames are passed on as they arrive and never held whole.
 */
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>
#include "pudn_net.h"
#include "pudn_player.h"
#include "pudn_sdk.h"
#include "engine.h"
#include "websocket.h"

#define WS_HEAD_BYTES 8192u
#define WS_KEY_BYTES 24u
#define WS_CHUNK_BYTES 65536u
#define WS_CONTROL_BYTES 125u
#define WS_ROOM_BYTES 8u            /* Kept free in front of what is sent, for its header */
#define WS_GUID "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"

enum { WS_CONTINUE = 0, WS_BINARY = 2, WS_CLOSE = 8, WS_PING = 9, WS_PONG = 10 };

/* One frame as it comes in; its payload may take many reads */
typedef struct {
  ws_side side;
  uint8_t head[14];
  size_t have;
  int opcode;
  uint64_t left;
  uint64_t at;
  uint8_t mask[4];
  uint8_t control[WS_ROOM_BYTES + WS_CONTROL_BYTES];
} ws_frame;

static uint32_t rotate(uint32_t v, unsigned by) {
  return (v << by) | (v >> (32u - by));
}

static void sha1_block(uint32_t h[5], const uint8_t *p) {
  uint32_t w[80];

  for (size_t i = 0u; i < 16u; ++i) {
    w[i] = (uint32_t)p[4u * i] << 24 | (uint32_t)p[4u * i + 1u] << 16 | (uint32_t)p[4u * i + 2u] << 8 | p[4u * i + 3u];
  }

  for (size_t i = 16u; i < 80u; ++i) {
    w[i] = rotate(w[i - 3u] ^ w[i - 8u] ^ w[i - 14u] ^ w[i - 16u], 1u);
  }

  uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];

  for (size_t i = 0u; i < 80u; ++i) {
    uint32_t f = i < 20u ? (b & c) | (~b & d) : i < 40u ? b ^ c ^ d : i < 60u ? (b & c) | (b & d) | (c & d) : b ^ c ^ d;
    uint32_t k = i < 20u ? 0x5A827999u : i < 40u ? 0x6ED9EBA1u : i < 60u ? 0x8F1BBCDCu : 0xCA62C1D6u;
    uint32_t next = rotate(a, 5u) + f + e + k + w[i];

    e = d;
    d = c;
    c = rotate(b, 30u);
    b = a;
    a = next;
  }

  h[0] += a;
  h[1] += b;
  h[2] += c;
  h[3] += d;
  h[4] += e;
}

/* The handshake asks for SHA-1 of a 60-byte text; it protects nothing */
static void accept_value(const char key[WS_KEY_BYTES], char out[29]) {
  static const char ALPHABET[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  uint32_t h[5] = { 0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u };
  uint8_t text[128] = { 0 };
  uint8_t digest[21] = { 0 };

  memcpy(text, key, WS_KEY_BYTES);
  memcpy(text + WS_KEY_BYTES, WS_GUID, sizeof(WS_GUID) - 1u);
  text[60] = 0x80u;
  text[126] = 60u * 8u >> 8;
  text[127] = (60u * 8u) & 0xFFu;
  sha1_block(h, text);
  sha1_block(h, text + 64);

  for (size_t i = 0u; i < 20u; ++i) {
    digest[i] = (uint8_t)(h[i / 4u] >> (24u - 8u * (i % 4u)));
  }

  for (size_t i = 0u; i < 7u; ++i) {
    uint32_t v = (uint32_t)digest[3u * i] << 16 | (uint32_t)digest[3u * i + 1u] << 8 | digest[3u * i + 2u];

    for (size_t j = 0u; j < 4u; ++j) {
      out[4u * i + j] = ALPHABET[(v >> (18u - 6u * j)) & 63u];
    }
  }

  out[27] = '=';
  out[28] = '\0';
}

/* Value of one header, or NULL; names ignore case */
static const char *header_of(const char *head, const char *name, size_t *len) {
  size_t name_len = strlen(name);

  for (const char *end = strstr(head, "\r\n"); end != NULL; end = strstr(end + 2, "\r\n")) {
    const char *line = end + 2;

    if (strncasecmp(line, name, name_len) == 0 && line[name_len] == ':') {
      const char *value = line + name_len + 1u;

      value += strspn(value, " \t");
      *len = strcspn(value, "\r\n");

      while (*len > 0u && (value[*len - 1u] == ' ' || value[*len - 1u] == '\t')) {
        --*len;
      }

      return value;
    }
  }

  return NULL;
}

/* Read up to the blank line, which leaves what follows to the connection. Returns the length, or 0 */
static size_t read_head(int fd, char head[WS_HEAD_BYTES]) {
  size_t len = 0u;

  while (len < 4u || memcmp(head + len - 4u, "\r\n\r\n", 4u) != 0) {
    if (len + 1u >= WS_HEAD_BYTES || pudn_net_recv_all(fd, head + len, 1u) != PUDN_PLAYER_OK) {
      return 0u;
    }

    ++len;
  }

  head[len] = '\0';

  return len;
}

static int32_t refuse(int fd) {
  static const char TEXT[] = "HTTP/1.1 426 Upgrade Required\r\nUpgrade: websocket\r\nConnection: Upgrade, close\r\n"
                             "Content-Type: text/plain\r\nContent-Length: 34\r\n\r\nThis is a PUDN relay, not a page.\r\n";

  (void)pudn_net_send_all(fd, TEXT, sizeof(TEXT) - 1u);

  return PUDN_SDK_ERR_ARG;
}

/*
 * NAME
 *      sdk_websocket_accept - answer a page's request to open a WebSocket
 *
 * DESCRIPTION
 *      The caller sets the read timeout and a deadline.
 *
 * RETURN VALUE
 *      Returns PUDN_SDK_OK, PUDN_SDK_ERR_NET when the caller went away, or
 *      PUDN_SDK_ERR_ARG when it asked for something else.
 */
int32_t sdk_websocket_accept(int fd) {
  char head[WS_HEAD_BYTES];
  size_t len = read_head(fd, head);

  if (len == 0u) {
    return PUDN_SDK_ERR_NET;
  }

  size_t upgrade_len = 0u;
  size_t version_len = 0u;
  size_t key_len = 0u;
  const char *upgrade = header_of(head, "Upgrade", &upgrade_len);
  const char *version = header_of(head, "Sec-WebSocket-Version", &version_len);
  const char *key = header_of(head, "Sec-WebSocket-Key", &key_len);

  if (strlen(head) != len || upgrade == NULL || upgrade_len != 9u || strncasecmp(upgrade, "websocket", 9u) != 0 ||
      version == NULL || version_len != 2u || memcmp(version, "13", 2u) != 0 || key == NULL || key_len != WS_KEY_BYTES) {
    return refuse(fd);
  }

  char accept[29];
  char reply[160];

  accept_value(key, accept);

  int size = snprintf(reply, sizeof(reply),
                      "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: %s\r\n\r\n",
                      accept);

  return pudn_net_send_all(fd, reply, (size_t)size) == PUDN_PLAYER_OK ? PUDN_SDK_OK : PUDN_SDK_ERR_NET;
}

/* Ask the server named host to open a WebSocket. The caller sets a deadline */
int32_t sdk_websocket_open(int fd, const char *host) {
  static const char HEX[] = "0123456789abcdef";
  uint8_t raw[WS_KEY_BYTES - 2u];
  char key[WS_KEY_BYTES + 1u];
  char head[WS_HEAD_BYTES];
  char expected[29];

  if (sdk_random(raw, sizeof(raw)) != PUDN_SDK_OK) {
    return PUDN_SDK_ERR_IO;
  }

  /* 16 bytes in base 64; the last sign holds only two bits of them */
  for (size_t i = 0u; i < sizeof(raw); ++i) {
    key[i] = HEX[raw[i] & 15u];
  }

  memcpy(key + sizeof(raw) - 1u, "A==", 4u);

  int size = snprintf(head, sizeof(head),
                      "GET / HTTP/1.1\r\nHost: %s\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                      "Sec-WebSocket-Version: 13\r\nSec-WebSocket-Key: %s\r\nUser-Agent: pudn/%s\r\n\r\n",
                      host, key, PUDN_SDK_VERSION);

  if (size < 0 || (size_t)size >= sizeof(head) || pudn_net_send_all(fd, head, (size_t)size) != PUDN_PLAYER_OK || read_head(fd, head) == 0u) {
    return PUDN_SDK_ERR_NET;
  }

  size_t len = 0u;
  const char *accept = header_of(head, "Sec-WebSocket-Accept", &len);

  accept_value(key, expected);

  return strncmp(head, "HTTP/1.1 101", 12u) == 0 && accept != NULL && len == 28u && memcmp(accept, expected, 28u) == 0 ? PUDN_SDK_OK : PUDN_SDK_ERR_NET;
}

/*
 * Send len bytes that begin WS_ROOM_BYTES into buf. The header goes in front of
 * them, because one sent alone would wait for the other side's acknowledgement.
 */
static int send_frame(int fd, ws_side side, int opcode, uint8_t *buf, size_t len) {
  size_t wide = len > WS_CONTROL_BYTES ? 4u : 2u;
  size_t size = wide + (side == WS_CLIENT ? 4u : 0u);
  uint8_t *head = buf + WS_ROOM_BYTES - size;

  head[0] = (uint8_t)(0x80 | opcode);
  head[1] = (uint8_t)((side == WS_CLIENT ? 0x80u : 0u) | (wide == 4u ? 126u : len));

  if (wide == 4u) {
    head[2] = (uint8_t)(len >> 8);
    head[3] = (uint8_t)len;
  }

  if (side == WS_CLIENT) {
    uint8_t *mask = head + wide;

    if (sdk_random(mask, 4u) != PUDN_SDK_OK) {
      return 0;
    }

    for (size_t i = 0u; i < len; ++i) {
      buf[WS_ROOM_BYTES + i] ^= mask[i & 3u];
    }
  }

  return pudn_net_send_all(fd, head, size + len) == PUDN_PLAYER_OK;
}

/* Bytes the frame header needs in all, as far as is known now */
static size_t head_size(const ws_frame *f) {
  if (f->have < 2u) {
    return 2u;
  }

  unsigned len = f->head[1] & 0x7Fu;

  return (f->side == WS_SERVER ? 6u : 2u) + (len == 126u ? 2u : len == 127u ? 8u : 0u);
}

/* Read a complete header; only a client masks, and nobody may use extensions or text */
static int begin_frame(ws_frame *f) {
  unsigned len = f->head[1] & 0x7Fu;
  size_t wide = len == 126u ? 2u : len == 127u ? 8u : 0u;

  f->opcode = f->head[0] & 0x0Fu;
  f->left = wide == 0u ? len : 0u;

  for (size_t i = 0u; i < wide; ++i) {
    f->left = f->left << 8 | f->head[2u + i];
  }

  memset(f->mask, 0, sizeof(f->mask));

  if (f->side == WS_SERVER) {
    memcpy(f->mask, f->head + 2u + wide, 4u);
  }

  f->at = 0u;

  int control = f->opcode >= WS_CLOSE;
  int known = f->opcode == WS_CONTINUE || f->opcode == WS_BINARY || f->opcode == WS_CLOSE || f->opcode == WS_PING || f->opcode == WS_PONG;

  return known && (f->head[0] & 0x70u) == 0u && ((f->head[1] & 0x80u) != 0u) == (f->side == WS_SERVER) && f->left < (uint64_t)1 << 63 &&
         (!control || (f->left <= WS_CONTROL_BYTES && (f->head[0] & 0x80u) != 0u));
}

static int end_frame(ws_frame *f, int web) {
  int ok = f->opcode != WS_CLOSE;

  if (f->opcode == WS_CLOSE) {
    (void)send_frame(web, f->side, WS_CLOSE, f->control, f->at >= 2u ? 2u : 0u);
  } else if (f->opcode == WS_PING) {
    ok = send_frame(web, f->side, WS_PONG, f->control, (size_t)f->at);
  }

  f->have = 0u;

  return ok;
}

/* Pass on the payload of whatever frames these bytes hold */
static int unwrap(ws_frame *f, int web, int plain, uint8_t *data, size_t len) {
  while (len > 0u) {
    if (f->have < head_size(f)) {
      f->head[f->have++] = *data++;
      --len;

      if (f->have < head_size(f)) {
        continue;
      }

      if (!begin_frame(f)) {
        return 0;
      }
    }

    size_t take = f->left < len ? (size_t)f->left : len;

    for (size_t i = 0u; i < take; ++i) {
      data[i] ^= f->mask[(f->at + i) & 3u];
    }

    if (f->opcode >= WS_CLOSE) {
      memcpy(f->control + WS_ROOM_BYTES + f->at, data, take);
    } else if (take > 0u && pudn_net_send_all(plain, data, take) != PUDN_PLAYER_OK) {
      return 0;
    }

    f->at += take;
    f->left -= take;
    data += take;
    len -= take;

    if (f->left == 0u && !end_frame(f, web)) {
      return 0;
    }
  }

  return 1;
}

/* Move bytes both ways until either side closes or breaks the rules */
void sdk_websocket_carry(int web, ws_side side, int plain) {
  uint8_t *buf = (uint8_t *)malloc(WS_ROOM_BYTES + WS_CHUNK_BYTES);
  struct pollfd fds[2] = { { web, POLLIN, 0 }, { plain, POLLIN, 0 } };
  ws_frame frame;

  memset(&frame, 0, sizeof(frame));
  frame.side = side;

  int open = buf != NULL;

  while (open && poll(fds, 2u, -1) > 0) {
    if (fds[0].revents != 0) {
      ssize_t n = recv(web, buf, WS_CHUNK_BYTES, 0);

      open = n > 0 && unwrap(&frame, web, plain, buf, (size_t)n);
    }

    if (open && fds[1].revents != 0) {
      ssize_t n = recv(plain, buf + WS_ROOM_BYTES, WS_CHUNK_BYTES - 1u, 0);

      open = n > 0 && send_frame(web, side, WS_BINARY, buf, (size_t)n);

      if (n <= 0) {
        (void)send_frame(web, side, WS_CLOSE, buf, 0u);
      }
    }
  }

  free(buf);
}
