/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * P8 suite: strict JSON, canonical descriptor codec, share links, folder
 * objects, and the HTTP behaviour that external players depend on.
 */
#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include "pudn_format.h"
#include "pudn_http.h"
#include "pudn_net.h"

#define ROOT "/tmp/pudn_p8"
#define BLOCK 1024u
#define ENVELOPE "packages/player/native/pudn_player/security_lab/fixtures/core_envelope.pudn"

static void write_file(const char *path, size_t len, uint8_t seed) {
  FILE *fp = fopen(path, "wb");

  assert(fp != NULL);

  for (size_t i = 0u; i < len; ++i) {
    (void)fputc((int)((i * 31u + seed) & 0xFFu), fp);
  }

  assert(fclose(fp) == 0);
}

static void make_folder(void) {
  assert(system("rm -rf " ROOT) == 0);
  assert(mkdir(ROOT, 0755) == 0 && mkdir(ROOT "/Show", 0755) == 0 && mkdir(ROOT "/Show/extras", 0755) == 0);
  write_file(ROOT "/Show/a \"quoted\" one.mp4", 3000u, 1u);
  write_file(ROOT "/Show/b.bin", 0u, 2u);
  write_file(ROOT "/Show/extras/\xC3\xB1 notes.txt", 1500u, 3u);
}

static void expect_json(const char *text, int valid) {
  pudn_json_doc *doc = pudn_json_parse(text, strlen(text));

  assert((doc != NULL) == valid);
  pudn_json_free(doc);
}

static void test_json(void) {
  expect_json("{\"a\":[1,-2.5e3,true,false,null,\"\\u00e9\\ud83d\\ude00\"]}", 1);
  expect_json("{\"a\":1,\"a\":2}", 0);
  expect_json("{\"a\":1} x", 0);
  expect_json("{\"a\":01}", 0);
  expect_json("[1,]", 0);
  expect_json("\"\\u0000\"", 0);
  expect_json("\"\\ud800\"", 0);
  expect_json("\"\xC0\xAF\"", 0);
  expect_json("\"open", 0);

  char deep[128];

  memset(deep, '[', 64u);
  memset(deep + 64, ']', 63u);
  deep[127] = '\0';
  expect_json(deep, 0);

  pudn_buf buf = { NULL, 0u, 0u, 0 };

  pudn_buf_json(&buf, "a\"\\\n\xFF");
  assert(strcmp(buf.data, "\"a\\\"\\\\\\u000a\xEF\xBF\xBD\"") == 0);
  pudn_buf_free(&buf);
  printf("  [OK] P8-FMT-01: strict JSON rejects duplicates, bad UTF-8, NUL, and trailing data\n");
}

static void expect_edit_rejected(const pudn_buf *json, const char *from, const char *to) {
  char *copy = (char *)malloc(json->len + 512u);

  assert(copy != NULL);

  char *hit = strstr(json->data, from);

  assert(hit != NULL);

  size_t head = (size_t)(hit - json->data);
  int len = snprintf(copy, json->len + 512u, "%.*s%s%s", (int)head, json->data, to, hit + strlen(from));
  pudn_descriptor *desc = NULL;

  assert(pudn_descriptor_parse(copy, (size_t)len, &desc) != PUDN_PLAYER_OK && desc == NULL);
  free(copy);
}

static void test_descriptor(void) {
  uint8_t seed[32];

  memset(seed, 7, sizeof(seed));

  pudn_publish_options options = { BLOCK, NULL, seed, NULL, NULL, NULL };
  pudn_descriptor *desc = NULL;
  pudn_descriptor *again = NULL;
  pudn_buf json = { NULL, 0u, 0u, 0 };
  pudn_buf json2 = { NULL, 0u, 0u, 0 };

  assert(pudn_publish_build(ROOT "/Show", &options, &desc) == PUDN_PLAYER_OK);
  assert(desc->file_count == 3u && desc->total_bytes == 4500u && desc->block_count == 5u && desc->is_signed);
  assert(strcmp(desc->name, "Show") == 0);
  assert(pudn_descriptor_encode(desc, &json) == PUDN_PLAYER_OK);
  assert(pudn_descriptor_parse(json.data, json.len, &again) == PUDN_PLAYER_OK);
  assert(again->is_signed && strcmp(again->files[2].rel_path, "extras/\xC3\xB1 notes.txt") == 0);
  assert(pudn_descriptor_encode(again, &json2) == PUDN_PLAYER_OK);
  assert(json.len == json2.len && memcmp(json.data, json2.data, json.len) == 0);
  expect_edit_rejected(&json, "\"name\":\"Show\"", "\"name\":\"Fake\"");
  expect_edit_rejected(&json, "\"path\":\"b.bin\"", "\"path\":\"c.bin\"");
  expect_edit_rejected(&json, "\"path\":\"b.bin\"", "\"path\":\"../b.bin\"");
  expect_edit_rejected(&json, "\"path\":\"b.bin\"", "\"path\":\"/etc/b\"");
  expect_edit_rejected(&json, "\"path\":\"b.bin\"", "\"path\":\"extras\"");
  expect_edit_rejected(&json, "\"totalSize\":4500", "\"totalSize\":4501");
  expect_edit_rejected(&json, "\"blockCount\":5", "\"blockCount\":4");
  expect_edit_rejected(&json, "\"formatVersion\":1", "\"formatVersion\":2");
  pudn_descriptor_free(desc);
  pudn_descriptor_free(again);
  pudn_buf_free(&json);
  pudn_buf_free(&json2);
  assert(pudn_auto_block_size(0u) == 16384u && pudn_auto_block_size(1ull << 30) == 262144u);
  assert(pudn_auto_block_size(1ull << 40) == PUDN_PLAYER_MAX_BLOCK_BYTES);
  printf("  [OK] P8-FMT-02: signed folder descriptor round-trips; every edited field is rejected\n");
}

/* A manifest the protocol core wrote must open here, with its type known */
static void test_core_envelope(void) {
  pudn_descriptor *desc = NULL;

  assert(pudn_descriptor_load(ENVELOPE, NULL, NULL, &desc) == PUDN_PLAYER_OK);
  assert(desc->file_count == 1u && desc->total_bytes == 60697u && strcmp(desc->name, "clip.mp4") == 0);
  assert(strcmp(desc->files[0].mime_type, "video/mp4") == 0 && desc->files[0].kind == PUDN_MEDIA_VIDEO);
  pudn_descriptor_free(desc);
  printf("  [OK] P8-FMT-03: signed manifest envelopes from the protocol core are read natively\n");
}

static void test_link(void) {
  pudn_publish_result pub;
  pudn_parsed_uri uri;
  pudn_endpoint ep;
  char *json = NULL;
  size_t len = 0u;
  pudn_descriptor *desc = NULL;

  assert(pudn_publish_path(ROOT "/Show", ROOT "/show.pudn", BLOCK, &pub) == PUDN_PLAYER_OK);
  assert(pudn_uri_parse(pub.share_link, &uri) == PUDN_PLAYER_OK);
  assert(strcmp(uri.meta_hex, pub.meta_hex) == 0 && strcmp(uri.name, "Show") == 0);
  assert(pudn_descriptor_load(ROOT "/show.pudn", &json, &len, &desc) == PUDN_PLAYER_OK);
  assert(pudn_verify_descriptor(json, len, uri.root_hex, uri.meta_hex) == PUDN_PLAYER_OK);

  char *name = strstr(json, "\"name\":\"Show\"");

  assert(name != NULL);
  name[8] = 'X';

  /* Root alone cannot see a renamed file; the meta digest can */
  assert(pudn_verify_descriptor(json, len, uri.root_hex, NULL) == PUDN_PLAYER_OK);
  assert(pudn_verify_descriptor(json, len, uri.root_hex, uri.meta_hex) == PUDN_PLAYER_ERR_INTEGRITY);
  free(json);
  pudn_descriptor_free(desc);

  snprintf(uri.peers[0], sizeof(uri.peers[0]), "[2001:db8::1]:7001");
  snprintf(uri.peers[1], sizeof(uri.peers[1]), "seed.example.org:7002");
  uri.peer_count = 2u;
  snprintf(uri.relays[0], sizeof(uri.relays[0]), "relay.example.org:47790");
  uri.relay_count = 1u;
  snprintf(uri.name, sizeof(uri.name), "A & B = 100%% \xC3\xB1.mp4");

  pudn_buf link = { NULL, 0u, 0u, 0 };
  pudn_parsed_uri back;

  assert(pudn_link_format(&uri, &link) == PUDN_PLAYER_OK);
  assert(pudn_uri_parse(link.data, &back) == PUDN_PLAYER_OK);
  assert(strcmp(back.name, uri.name) == 0 && back.peer_count == 2u && strcmp(back.peers[0], uri.peers[0]) == 0);
  assert(back.relay_count == 1u && strcmp(back.relays[0], uri.relays[0]) == 0);
  pudn_buf_text(&link, "&root=");
  pudn_buf_text(&link, uri.root_hex);
  assert(pudn_uri_parse(link.data, &back) == PUDN_PLAYER_ERR_ARG);
  pudn_buf_free(&link);
  assert(pudn_endpoint_parse("[::1]:80", &ep) == PUDN_PLAYER_OK && strcmp(ep.host, "::1") == 0);
  assert(pudn_endpoint_parse("::1:80", &ep) != PUDN_PLAYER_OK);
  assert(pudn_endpoint_parse("host:65536", &ep) != PUDN_PLAYER_OK);
  printf("  [OK] P8-LNK-01: links round-trip names, IPv6 and DNS peers, and relays; meta digest catches renamed files\n");
}

typedef struct {
  int32_t fd;
  pudn_stream_ctx *ctx;
} loop_args;

static void *run_loop(void *arg) {
  loop_args *a = (loop_args *)arg;

  assert(pudn_http_run_loop(a->fd, a->ctx) == PUDN_PLAYER_OK);

  return NULL;
}

static size_t request(uint16_t port, const char *text, char *out, size_t cap) {
  int32_t fd = pudn_net_connect(PUDN_PLAYER_LOOPBACK_HOST, port, 1000);

  assert(fd >= 0);

  size_t half = strlen(text) / 2u;

  assert(pudn_net_send_all(fd, text, half) == PUDN_PLAYER_OK);
  usleep(20000); /* A request may arrive in several segments */
  assert(pudn_net_send_all(fd, text + half, strlen(text) - half) == PUDN_PLAYER_OK);

  size_t got = 0u;
  ssize_t n;

  while (got + 1u < cap && (n = recv(fd, out + got, cap - got - 1u, 0)) > 0) {
    got += (size_t)n;
  }

  out[got] = '\0';
  close(fd);

  return got;
}

static void expect(uint16_t port, const char *text, const char *needle) {
  static char out[65536];

  (void)request(port, text, out, sizeof(out));

  if (strstr(out, needle) == NULL) {
    fprintf(stderr, "expected %s in:\n%s\n", needle, out);
    abort();
  }
}

static void test_http(void) {
  static char out[65536];
  pudn_stream_ctx *ctx = pudn_stream_open_file(ROOT "/Show", ROOT "/show.pudn", 0u);

  assert(ctx != NULL && pudn_stream_file_count(ctx) == 3u);

  uint16_t port = 0u;
  int32_t fd = pudn_http_listen(0u, &port);

  assert(fd >= 0);

  loop_args args = { fd, ctx };
  pthread_t thread;

  assert(pthread_create(&thread, NULL, run_loop, &args) == 0);

  int32_t idle = pudn_net_connect(PUDN_PLAYER_LOOPBACK_HOST, port, 1000); /* Must not block the others */

  assert(idle >= 0);

  size_t got = request(port, "GET /stream/extras/%C3%B1%20notes.txt HTTP/1.1\r\nHost: localhost\r\n\r\n", out, sizeof(out));
  char *body = strstr(out, "\r\n\r\n");

  assert(body != NULL && strstr(out, "Content-Length: 1500") != NULL);
  assert(got - (size_t)(body + 4 - out) == 1500u && (uint8_t)body[4] == 3u && (uint8_t)body[5] == 34u);
  expect(port, "GET /stream/b.bin HTTP/1.1\r\nHost: localhost\r\n\r\n", "200 OK\r\nContent-Length: 0");
  expect(port, "GET /stream/a%20%22quoted%22%20one.mp4 HTTP/1.1\r\nHost: localhost\r\nrAnGe: bytes=-100\r\n\r\n", "Content-Range: bytes 2900-2999/3000");
  expect(port, "GET /stream/missing HTTP/1.1\r\nHost: localhost\r\n\r\n", "404 Not Found");
  expect(port, "GET /stream/%2e%2e/x HTTP/1.1\r\nHost: localhost\r\n\r\n", "400 Bad Request");
  expect(port, "GET /api/status HTTP/1.1\r\nHost: evil.example\r\n\r\n", "403 Forbidden");
  expect(port, "GET /api/files HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n", "a \\\"quoted\\\" one.mp4");
  expect(port, "DELETE /api/files HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n", "405 Method Not Allowed");
  (void)request(port, "GET /api/status HTTP/1.1\r\nHost: localhost\r\nOrigin: https://evil.example\r\n\r\n", out, sizeof(out));
  assert(strstr(out, "200 OK") != NULL && strstr(out, "Access-Control-Allow-Origin") == NULL);
  expect(port, "GET /api/status HTTP/1.1\r\nHost: localhost\r\nOrigin: http://localhost:3000\r\n\r\n", "Allow-Origin: http://localhost:3000");
  close(idle);
  (void)shutdown(fd, SHUT_RDWR);
  close(fd);
  pthread_join(thread, NULL);
  pudn_stream_close(ctx);

  write_file(ROOT "/Show/extras/\xC3\xB1 notes.txt", 1500u, 9u);
  ctx = pudn_stream_open_file(ROOT "/Show", ROOT "/show.pudn", 0u);

  uint8_t byte;
  size_t n = 0u;

  assert(ctx != NULL && pudn_stream_read_range(ctx, 4000u, 1u, &byte, &n) == PUDN_PLAYER_ERR_INTEGRITY);
  pudn_stream_close(ctx);
  printf("  [OK] P8-HTTP-01: per-file routes, suffix ranges, split requests, rebinding and origin policy\n");
}

static int32_t read_zeroes(void *user, uint64_t offset, size_t len, uint8_t *out) {
  (void)user;
  (void)offset;
  memset(out, 0, len);

  return PUDN_PLAYER_OK;
}

/* A publisher picks the type, so script-capable ones must never open in place */
static void test_hostile_types(void) {
  static const struct { const char *type; int inline_ok; int sandboxed; } CASES[] = {
    { "video/mp4", 1, 1 }, { "image/png", 1, 1 }, { "text/plain; charset=utf-8", 1, 1 }, { "application/pdf", 1, 0 },
    { "text/html", 0, 1 }, { "text/HTML", 0, 1 }, { "application/xhtml+xml", 0, 1 }, { "text/xml", 0, 1 },
    { "image/SVG+xml", 0, 1 }, { "video/mp4,text/html", 0, 1 }, { "video/mp4;,text/html", 0, 1 }, { " text/html", 0, 1 }, { "", 0, 1 }
  };

  for (size_t i = 0u; i < sizeof(CASES) / sizeof(CASES[0]); ++i) {
    int fds[2];
    char out[2048];
    pudn_http_request req;
    pudn_bundle_file file;

    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0);

    static const char GET[] = "GET /stream/x HTTP/1.1\r\nHost: localhost\r\n\r\n";

    assert(pudn_net_send_all(fds[0], GET, sizeof(GET) - 1u) == PUDN_PLAYER_OK);
    assert(pudn_http_read_request(fds[1], 0u, &req) == 0);
    memset(&file, 0, sizeof(file));
    file.length = 4u;
    snprintf(file.rel_path, sizeof(file.rel_path), "x");
    snprintf(file.mime_type, sizeof(file.mime_type), "%s", CASES[i].type);
    assert(pudn_http_send_range(&req, read_zeroes, NULL, &file, 0) == PUDN_PLAYER_OK);

    ssize_t n = recv(fds[0], out, sizeof(out) - 1u, 0);

    assert(n > 0);
    out[n] = '\0';
    assert((strstr(out, "Content-Disposition: attachment") == NULL) == CASES[i].inline_ok);
    assert((strstr(out, "Content-Security-Policy: sandbox") != NULL) == CASES[i].sandboxed);
    pudn_http_request_free(&req);
    close(fds[0]);
    close(fds[1]);
  }

  printf("  [OK] P8-HTTP-02: script-capable types are always downloads, whatever their spelling\n");
}

static void test_address_sharing(void) {
  static const struct { const char *with, *what; int ok; } CASES[] = {
    { "203.0.113.9", "198.51.100.7", 1 }, { "203.0.113.9", "192.168.1.1", 0 }, { "203.0.113.9", "10.0.0.5", 0 },
    { "203.0.113.9", "127.0.0.1", 0 }, { "203.0.113.9", "169.254.169.254", 0 }, { "203.0.113.9", "::ffff:192.168.1.1", 0 },
    { "203.0.113.9", "::1", 0 }, { "203.0.113.9", "fd00::1", 0 }, { "203.0.113.9", "0.0.0.0", 0 },
    { "203.0.113.9", "router.local", 0 }, { "127.0.0.1", "localhost", 0 }, { "203.0.113.9", "2001:db8::1", 1 },
    { "192.168.1.4", "192.168.1.9", 1 }, { "192.168.1.4", "127.0.0.1", 0 }, { "192.168.1.4", "198.51.100.7", 1 },
    { "fe80::1%en0", "192.168.1.9", 1 }, { "fe80::1%en0", "fe80::2%en0", 0 }, { "127.0.0.1", "127.0.0.1", 1 }, { "", "198.51.100.7", 0 }
  };

  for (size_t i = 0u; i < sizeof(CASES) / sizeof(CASES[0]); ++i) {
    assert(pudn_net_may_share(CASES[i].with, CASES[i].what) == CASES[i].ok);
  }

  char own[PUDN_NET_HOST_BYTES], mapped[PUDN_NET_HOST_BYTES + 8u];

  /* Addresses that hide a private one, or that nobody may use */
  static const char *const HIDING[] = {
    "64:ff9b::7f00:1", "64:ff9b::10.0.0.1", "64:ff9b::a9fe:a9fe", "2002:a00:1::1", "2002:7f00:1::1",
    "64:ff9b:1::a00:1", "2001:0:1::1", "fec0::1", "::7f00:1", "::", "ff02::1"
  };

  for (size_t i = 0u; i < sizeof(HIDING) / sizeof(HIDING[0]); ++i) {
    assert(!pudn_net_may_dial("203.0.113.9", HIDING[i]));
  }

  assert(!pudn_net_may_dial("2002:7f00:1::1", "127.0.0.1") && !pudn_net_may_dial("64:ff9b::a00:1", "10.0.0.1"));
  assert(!pudn_net_may_dial("2002:a00:1::1", "1.1.1.1"));
  assert(pudn_net_may_dial("203.0.113.9", "64:ff9b::808:808") && pudn_net_may_dial("203.0.113.9", "2606:4700::1"));
  assert(pudn_net_may_dial("127.0.0.1", "127.0.0.1") && !pudn_net_may_dial("203.0.113.9", "192.168.1.1"));
  assert(pudn_net_may_dial("203.0.113.9", "198.51.100.7") && pudn_net_is_local("::ffff:127.0.0.1"));
  assert(pudn_net_is_local("0:0:0:0:0:0:0:1") == pudn_net_is_local("::1"));

  if (pudn_net_lan_address(own) == PUDN_PLAYER_OK) {
    snprintf(mapped, sizeof(mapped), "::ffff:%s", own);
    assert(!pudn_net_may_dial("10.255.255.254", own) && !pudn_net_may_dial("10.255.255.254", mapped));
    assert(pudn_net_may_dial(own, own));
  }

  printf("  [OK] P8-NET-01: peers never pass on names, or addresses narrower than their own, or ours\n");
}

static void *drip_main(void *arg) {
  int fd = *(int *)arg;

  while (pudn_net_send_all(fd, "x", 1u) == PUDN_PLAYER_OK) {
    usleep(10000);
  }

  return NULL;
}

static int32_t stop_at_once(void *user) {
  ++*(int *)user;

  return 1;
}

/* Takes its time even for one byte, as a limit shared with other peers does */
static void slow_pacer(void *user, int32_t sending, size_t bytes) {
  *(size_t *)user += sending ? 0u : bytes;
  usleep(20000);
}

static void test_slow_sender(void) {
  int fds[2], asked = 0;
  char buf[4096];
  pthread_t thread;
  struct timespec from, to;

  assert(socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0);
  pudn_net_no_sigpipe(fds[1]);
  assert(pthread_create(&thread, NULL, drip_main, &fds[1]) == 0);
  clock_gettime(CLOCK_MONOTONIC, &from);
  pudn_net_set_deadline(200u, NULL, NULL);
  assert(pudn_net_recv_all(fds[0], buf, sizeof(buf)) == PUDN_PLAYER_ERR_NET);
  clock_gettime(CLOCK_MONOTONIC, &to);
  assert(to.tv_sec - from.tv_sec < 5);

  size_t charged = 0u;

  pudn_net_set_pacer(slow_pacer, &charged);
  pudn_net_set_deadline(200u, NULL, NULL);
  clock_gettime(CLOCK_MONOTONIC, &from);
  assert(pudn_net_recv_all(fds[0], buf, sizeof(buf)) == PUDN_PLAYER_ERR_NET);
  clock_gettime(CLOCK_MONOTONIC, &to);
  assert(to.tv_sec - from.tv_sec < 5 && charged < sizeof(buf));
  pudn_net_set_deadline(10u, NULL, NULL);
  assert(pudn_net_send_all(fds[0], "ask", 3u) == PUDN_PLAYER_OK && !pudn_net_is_expired()); /* Waited for our own upload limit */
  pudn_net_set_pacer(NULL, NULL);
  pudn_net_set_deadline(60000u, stop_at_once, &asked);
  assert(pudn_net_recv_all(fds[0], buf, sizeof(buf)) == PUDN_PLAYER_ERR_NET && asked == 1);
  pudn_net_set_deadline(0u, NULL, NULL);
  assert(pudn_net_recv_all(fds[0], buf, 3u) == PUDN_PLAYER_OK);
  close(fds[0]);
  pthread_join(thread, NULL);
  close(fds[1]);
  printf("  [OK] P8-NET-02: sending one byte at a time does not outlast a deadline, with or without a speed limit\n");
}

int main(void) {
  printf("=== P8 DESCRIPTOR, LINK & HTTP CONFORMANCE SUITE ===\n");
  make_folder();
  test_json();
  test_descriptor();
  test_core_envelope();
  test_link();
  test_http();
  test_hostile_types();
  test_address_sharing();
  test_slow_sender();
  assert(system("rm -rf " ROOT) == 0);
  printf("P8 DESCRIPTOR, LINK & HTTP CONFORMANCE SUITE PASSED.\n");

  return 0;
}
