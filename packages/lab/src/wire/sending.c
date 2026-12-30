/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Sending as the specification states it: codes, places, and the first words
 * of a conversation between the devices of two people.
 */
#include <stdlib.h>
#include <string.h>

#include "digest.h"
#include "wire.h"

#define MARK "drop/v1/"
#define ROUNDS 600000u
#define PIECE 1800u
#define MESSAGE (64u * 1024u)

static const char SYMBOLS[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";

static char check_symbol(const char *code, size_t len) {
  uint32_t sum = 0u;

  for (size_t i = 0u; i < len; ++i) {
    sum += (uint32_t)(2u * i + 1u) * (uint32_t)(strchr(SYMBOLS, code[i]) - SYMBOLS);
  }

  return SYMBOLS[sum % 32u];
}

static int read_code(const char *text, size_t len, char out[DROP_CODE_LONG + 1u]) {
  size_t n = 0u;

  for (size_t i = 0u; i < len; ++i) {
    char c = text[i];

    if (strchr(" -\t\r\n", c) != NULL && c != '\0') {
      continue;
    }

    c = c >= 'a' && c <= 'z' ? (char)(c - 32) : c;
    c = c == 'O' ? '0' : c == 'I' || c == 'L' ? '1' : c;

    if (c == '\0' || strchr(SYMBOLS, c) == NULL || n == DROP_CODE_LONG) {
      return -1;
    }

    out[n++] = c;
  }

  out[n] = '\0';

  return (n == DROP_CODE_SHORT || n == DROP_CODE_LONG) && check_symbol(out, n - 1u) == out[n - 1u] ? 0 : -1;
}

static int digit_of(char c) {
  static const char HEX[] = "0123456789abcdef";
  char low = c >= 'A' && c <= 'F' ? (char)(c + 32) : c;
  const char *at = low != '\0' ? strchr(HEX, low) : NULL;

  return at != NULL ? (int)(at - HEX) : -1;
}

/* 0 for a value that fits and whose escapes are whole */
static int unescape(const char *text, size_t len, char out[WIRE_ENDPOINT]) {
  size_t n = 0u;

  for (size_t i = 0u; i < len; ++i) {
    int c = (unsigned char)text[i];

    if (c == '%') {
      int high = i + 2u < len ? digit_of(text[i + 1u]) : -1;
      int low = high >= 0 ? digit_of(text[i + 2u]) : -1;

      if (low < 0) {
        return -1;
      }

      c = high * 16 + low;
      i += 2u;
    }

    if (c == 0 || n + 1u >= WIRE_ENDPOINT) {
      return -1;
    }

    out[n++] = (char)c;
  }

  out[n] = '\0';

  return 0;
}

static void read_hint(drop_invite *out, const char *key, size_t len, const char *value) {
#define IS(word) (len == strlen(word) && memcmp(key, (word), len) == 0)
  if (IS("name")) {
    memcpy(out->name, value, sizeof(out->name));
  } else if (IS("circle")) {
    out->circle = strcmp(value, "1") == 0;
  } else if (IS("peer") && out->peer_count < 8u && endpoint_port(value) != 0u) {
    memcpy(out->peers[out->peer_count++], value, WIRE_ENDPOINT);
  } else if (IS("relay") && out->relay_count < 4u && endpoint_port(value) != 0u) {
    memcpy(out->relays[out->relay_count++], value, WIRE_ENDPOINT);
  }
#undef IS
}

int drop_read(const char *text, drop_invite *out) {
  const char *mark = strstr(text, MARK);
  const char *at = mark != NULL ? mark + strlen(MARK) : text;
  size_t len = mark != NULL ? strcspn(at, "?# \t\r\n") : strlen(at);

  memset(out, 0, sizeof(*out));

  if (read_code(at, len, out->code) != 0) {
    return -1;
  }

  at += len;

  while (mark != NULL && (*at == '?' || *at == '&')) {
    size_t item = strcspn(++at, "&# \t\r\n");
    const char *equal = (const char *)memchr(at, '=', item);
    char value[WIRE_ENDPOINT] = "";

    if (equal != NULL && unescape(equal + 1, item - (size_t)(equal - at) - 1u, value) == 0) {
      read_hint(out, at, (size_t)(equal - at), value);
    }

    at += item;
  }

  return 0;
}

void drop_code(lab_random *random, char out[DROP_CODE_LONG + 1u]) {
  for (uint32_t i = 0u; i + 1u < DROP_CODE_LONG; ++i) {
    out[i] = SYMBOLS[lab_random_below(random, 32u)];
  }

  out[DROP_CODE_LONG - 1u] = check_symbol(out, DROP_CODE_LONG - 1u);
  out[DROP_CODE_LONG] = '\0';
}

/* PBKDF2 with one block. A code is shorter than a key, and a shorter key is filled with zeros. */
void drop_place(const char *code, char out[65]) {
  static const uint8_t FIRST[] = { 0u, 0u, 0u, 1u };
  uint8_t key[32] = { 0u };
  uint8_t turn[32];
  uint8_t sum[32];
  digest_part salt[] = { { "PUDN-DROP-V1", 12u }, { FIRST, sizeof(FIRST) } };
  digest_part last[] = { { turn, sizeof(turn) } };

  memcpy(key, code, strlen(code) < sizeof(key) ? strlen(code) : sizeof(key));
  hmac_sha256(key, salt, 2u, turn);
  memcpy(sum, turn, sizeof(sum));

  for (uint32_t i = 1u; i < ROUNDS; ++i) {
    uint8_t next[32];

    hmac_sha256(key, last, 1u, next);
    memcpy(turn, next, sizeof(turn));

    for (uint32_t k = 0u; k < sizeof(sum); ++k) {
      sum[k] ^= turn[k];
    }
  }

  lab_hex(sum, sizeof(sum), out);
}

static void labelled(char out[65], const char *format, const char *a, const char *b) {
  char text[256];

  if (!lab_format(text, sizeof(text), format, a, b)) {
    lab_die("a label of a conversation is too long");
  }

  sha256_hex(text, strlen(text), out);
}

void drop_device(const char *code, char out[DROP_ID]) {
  char whole[65];

  labelled(whole, "PUDN-DEVICE-V1|%s%s", code, "");
  memcpy(out, whole, DROP_ID - 1u);
  out[DROP_ID - 1u] = '\0';
}

void drop_commit(const char *number, char out[65]) { labelled(out, "PUDN-DROP-COMMIT-V1|%s%s", number, ""); }

void drop_seal(const char *root, const char *meta, char out[65]) { labelled(out, "PUDN-DROP-SEAL-V1|%s|%s", root, meta); }

void drop_check(const uint8_t caller_key[32], const uint8_t host_key[32], const char *caller, const char *host, char out[7]) {
  char one[65];
  char two[65];
  char text[320];
  char digest[65];

  lab_hex(caller_key, 32u, one);
  lab_hex(host_key, 32u, two);
  (void)lab_format(text, sizeof(text), "PUDN-DROP-CHECK-V1|%s|%s|%s|%s", one, two, caller, host);
  sha256_hex(text, strlen(text), digest);
  digest[8] = '\0';
  (void)lab_format(out, 7u, "%06lu", strtoul(digest, NULL, 16) % 1000000ul);
}

int drop_say(wire_session *s, const char *text, size_t len, uint64_t deadline) {
  uint8_t piece[PIECE + 1u];

  for (size_t at = 0u; at < len;) {
    size_t take = len - at < PIECE ? len - at : PIECE;

    memcpy(piece + 1, text + at, take);
    at += take;
    piece[0] = at < len;

    if (session_send(s, KIND_DROP, piece, take + 1u, deadline) != 0) {
      return -1;
    }
  }

  return 0;
}

json *drop_hear(wire_session *s, uint64_t deadline) {
  lab_text whole = { NULL, 0u, 0u };
  lab_text piece = { NULL, 0u, 0u };
  char why[160];
  int more = 1;

  while (more == 1) {
    int kind = session_receive(s, &piece, deadline);
    int fits = kind == KIND_DROP && piece.len > 1u && (uint8_t)piece.data[0] <= 1u && whole.len + piece.len <= MESSAGE;

    more = fits ? piece.data[0] : -1;

    if (fits) {
      lab_put(&whole, piece.data + 1, piece.len - 1u);
    }
  }

  json *said = more == 0 ? json_read(whole.data, whole.len, why) : NULL;

  lab_text_free(&whole);
  lab_text_free(&piece);

  if (said != NULL && (said->kind != JSON_OBJECT || json_str(said, "say", NULL) == NULL)) {
    json_free(said);
    said = NULL;
  }

  return said;
}

int drop_greet(wire_session *s, const char *way, const char *name, int false_number, char check[7], uint64_t deadline) {
  char number[65];
  char commit[65];
  char host[65] = "";
  uint8_t secret[32];
  lab_text text = { NULL, 0u, 0u };

  /* The keys of the line are as new as the line is, and nobody has to guess this number */
  sha256_of(s->tx, sizeof(s->tx), secret);
  lab_hex(secret, sizeof(secret), number);
  drop_commit(number, commit);
  lab_printf(&text, "{\"say\":\"hello\",\"way\":\"%s\",\"commit\":\"%s\",\"name\":", way, commit);
  json_quote(&text, name);
  lab_puts(&text, ",\"relays\":[]}");

  json *said = drop_say(s, text.data, text.len, deadline) == 0 ? drop_hear(s, deadline) : NULL;
  int welcome = said != NULL && strcmp(json_str(said, "say", ""), "welcome") == 0 && lab_format(host, sizeof(host), "%s", json_str(said, "number", ""));

  json_free(said);
  text.len = 0u;

  if (false_number) {
    number[0] = number[0] == 'a' ? 'b' : 'a';
  }

  lab_printf(&text, "{\"say\":\"number\",\"number\":\"%s\"}", number);

  int rc = welcome ? drop_say(s, text.data, text.len, deadline) : -1;

  lab_text_free(&text);

  if (rc == 0) {
    drop_check(s->tx, s->rx, number, host, check);
  }

  return rc;
}
