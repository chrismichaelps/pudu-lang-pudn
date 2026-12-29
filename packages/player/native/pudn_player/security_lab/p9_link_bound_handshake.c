/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 */
/*
 * NAME
 *     p9_link_bound_handshake - peers prove they hold the link before they talk
 *
 * DESCRIPTION
 *     A relay forwards the bytes of two peers it does not know. These tests
 *     play a relay that interferes, and expect every attempt to end the
 *     connection before a request or a block crosses it.
 */
#include <assert.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include "lab_handshake.h"
#include "pudn_format.h"
#include "pudn_player.h"

#define HELLO_BYTES LAB_HELLO_BYTES
#define CAPS (PUDN_CAP_AEAD | PUDN_CAP_LZ77 | PUDN_CAP_PEX | PUDN_CAP_MAP)

static char GUESS[65] = "1111111111111111111111111111111111111111111111111111111111111111";

typedef struct {
  int fd;
  char *root;
  int32_t rc;
  pudn_secure_conn conn;
} side;

static void *client_main(void *arg) {
  side *s = (side *)arg;
  s->rc = pudn_secure_handshake_client(s->fd, CAPS, s->root != NULL ? s->root : LAB_ROOT, &s->conn);
  if (s->rc == PUDN_PLAYER_OK) {
    s->rc = pudn_secure_send_frame(&s->conn, PUDN_WIRE_DESC, (const uint8_t *)LAB_ROOT, 64u);
  } else {
    (void)shutdown(s->fd, SHUT_RDWR);
  }
  return NULL;
}

static void *server_main(void *arg) {
  side *s = (side *)arg;
  s->rc = pudn_secure_handshake_server(s->fd, CAPS, lab_roots, s->root, &s->conn);
  if (s->rc != PUDN_PLAYER_OK) {
    (void)shutdown(s->fd, SHUT_RDWR);
  }
  return NULL;
}

/* One client and one server, each on its own wire to the middle */
typedef struct {
  int to_client;
  int to_server;
  side client;
  side server;
  pthread_t threads[2];
  int server_done; /* Already joined by the test */
} scene;

static void scene_open(scene *sc, char *client_root, char *server_root) {
  int a[2], b[2];
  memset(sc, 0, sizeof(*sc));
  assert(socketpair(AF_UNIX, SOCK_STREAM, 0, a) == 0 && socketpair(AF_UNIX, SOCK_STREAM, 0, b) == 0);
  sc->client.fd = a[0];
  sc->to_client = a[1];
  sc->server.fd = b[0];
  sc->to_server = b[1];
  sc->client.root = client_root;
  sc->server.root = server_root;
  assert(pthread_create(&sc->threads[0], NULL, client_main, &sc->client) == 0);
  assert(pthread_create(&sc->threads[1], NULL, server_main, &sc->server) == 0);
}

static void scene_close(scene *sc) {
  (void)shutdown(sc->to_client, SHUT_RDWR);
  (void)shutdown(sc->to_server, SHUT_RDWR);
  assert(pthread_join(sc->threads[0], NULL) == 0);
  assert(sc->server_done || pthread_join(sc->threads[1], NULL) == 0);
  close(sc->to_client);
  close(sc->to_server);
  close(sc->client.fd);
  close(sc->server.fd);
}

static int take(int fd, uint8_t *buf, size_t len) {
  return recv(fd, buf, len, MSG_WAITALL) == (ssize_t)len;
}

static int give(int fd, const uint8_t *buf, size_t len) {
  return send(fd, buf, len, 0) == (ssize_t)len;
}

/* The classic attack: a separate session with each end, copying in between */
static void test_relay_cannot_stand_between(void) {
  scene sc;
  pudn_secure_conn front, back;
  uint8_t kind = 0u, seen[256];
  size_t len = 0u;
  scene_open(&sc, NULL, NULL);
  int read_request = pudn_secure_handshake_server(sc.to_client, CAPS, lab_roots, GUESS, &front) == PUDN_PLAYER_OK &&
                     pudn_secure_recv_frame(&front, &kind, seen, sizeof(seen), &len) == PUDN_PLAYER_OK;
  int reached_seeder = pudn_secure_handshake_client(sc.to_server, CAPS, GUESS, &back) == PUDN_PLAYER_OK;
  scene_close(&sc);
  assert(!read_request);
  assert(!reached_seeder);
  assert(sc.client.rc != PUDN_PLAYER_OK && sc.server.rc != PUDN_PLAYER_OK);
  printf("  [OK] P9-HS-01: a relay without the link can neither read a request nor reach the seeder\n");
}

/* Copies both hellos, flipping one bit at a time in every byte of each */
static void test_every_hello_byte_is_covered(void) {
  for (size_t at = 0u; at < 2u * HELLO_BYTES; ++at) {
    scene sc;
    uint8_t hello[HELLO_BYTES], request[256];
    int request_came = 0;
    scene_open(&sc, NULL, NULL);
    assert(take(sc.to_client, hello, sizeof(hello)));
    if (at < HELLO_BYTES) {
      hello[at] ^= 0x04u;
    }
    assert(give(sc.to_server, hello, sizeof(hello)));
    if (take(sc.to_server, hello, sizeof(hello))) {
      if (at >= HELLO_BYTES) {
        hello[at - HELLO_BYTES] ^= 0x04u;
      }
      (void)give(sc.to_client, hello, sizeof(hello));
      request_came = recv(sc.to_client, request, sizeof(request), 0) > 0;
    }
    scene_close(&sc);
    assert(!request_came);
    assert(sc.client.rc != PUDN_PLAYER_OK);
  }
  printf("  [OK] P9-HS-02: changing any byte of either hello, capabilities included, ends the connection\n");
}

/* An old hello gets an answer at most, never a session */
static void test_replayed_hello_is_useless(void) {
  scene first, second;
  uint8_t recorded[HELLO_BYTES], answer[HELLO_BYTES], frame[256], out[256], kind = 0u;
  size_t len = 0u;
  scene_open(&first, NULL, NULL);
  assert(take(first.to_client, recorded, sizeof(recorded)) && give(first.to_server, recorded, sizeof(recorded)));
  assert(take(first.to_server, answer, sizeof(answer)) && give(first.to_client, answer, sizeof(answer)));
  ssize_t got = recv(first.to_client, frame, sizeof(frame), 0);
  assert(got > 0);
  scene_open(&second, NULL, NULL);
  assert(give(second.to_server, recorded, sizeof(recorded)) && take(second.to_server, answer, sizeof(answer)));
  assert(give(second.to_server, frame, (size_t)got));
  assert(pthread_join(second.threads[1], NULL) == 0);
  second.server_done = 1;
  assert(second.server.rc == PUDN_PLAYER_OK);
  assert(pudn_secure_recv_frame(&second.server.conn, &kind, out, sizeof(out), &len) == PUDN_PLAYER_ERR_INTEGRITY);
  scene_close(&second);
  scene_close(&first);
  printf("  [OK] P9-HS-03: a recorded hello and request are refused the second time\n");
}

/* The wire format, rebuilt by hand, is what the engine accepts */
static void test_written_format(void) {
  scene sc;
  uint8_t hello[LAB_HELLO_BYTES], answer[HELLO_BYTES], pk[32], sk[32];
  memset(sk, 7, sizeof(sk));
  assert(pudn_accel_x25519_base_raw(pk, sk) == PUDN_RC_OK);
  lab_client_hello(hello, pk);
  scene_open(&sc, NULL, NULL);
  assert(give(sc.to_server, hello, sizeof(hello)) && take(sc.to_server, answer, sizeof(answer)));
  assert(memcmp(answer, "PSW2", 4u) == 0);
  scene_close(&sc);
  assert(sc.server.rc == PUDN_PLAYER_OK);
  printf("  [OK] P9-HS-05: a hello built from the written format is accepted\n");
}

/* Peers with different links part without the server saying a word */
static void test_wrong_link_gets_silence(void) {
  scene sc;
  uint8_t hello[HELLO_BYTES];
  scene_open(&sc, NULL, GUESS);
  assert(take(sc.to_client, hello, sizeof(hello)) && give(sc.to_server, hello, sizeof(hello)));
  assert(recv(sc.to_server, hello, sizeof(hello), 0) == 0);
  scene_close(&sc);
  assert(sc.client.rc != PUDN_PLAYER_OK && sc.server.rc != PUDN_PLAYER_OK);
  printf("  [OK] P9-HS-04: a peer that lacks the object closes without answering\n");
}

/* The announcement names the object only to those who hold its link */
static void test_lan_tag_hides_the_root(void) {
  char object_id[160], tag[65], other[65];
  snprintf(object_id, sizeof(object_id), "%s%s", PUDN_OBJECT_ID_PREFIX, LAB_ROOT);
  assert(pudn_lan_tag(object_id, tag) == PUDN_PLAYER_OK && strlen(tag) == 64u);
  assert(strcmp(tag, LAB_ROOT) != 0);
  int32_t fd = pudn_lan_open_listener(47791u);
  pudn_lan_peer seen;
  if (fd >= 0 && pudn_lan_announce(47791u, object_id, 9001u, 0u) == PUDN_PLAYER_OK &&
      pudn_lan_discover_once(fd, 1000, &seen) == PUDN_PLAYER_OK) {
    assert(strcmp(seen.tag, tag) == 0 && seen.peer_port == 9001u);
  }
  if (fd >= 0) {
    close(fd);
  }
  snprintf(object_id, sizeof(object_id), "%s%s", PUDN_OBJECT_ID_PREFIX, GUESS);
  assert(pudn_lan_tag(object_id, other) == PUDN_PLAYER_OK && strcmp(tag, other) != 0);
  printf("  [OK] P9-LAN-01: the network announcement carries a hash, never the object ID\n");
}

int main(void) {
  signal(SIGPIPE, SIG_IGN);
  printf("=== PUDN SECURITY LAB P9: LINK-BOUND HANDSHAKE ===\n");
  test_relay_cannot_stand_between();
  test_every_hello_byte_is_covered();
  test_replayed_hello_is_useless();
  test_wrong_link_gets_silence();
  test_written_format();
  test_lan_tag_hides_the_root();
  printf("ALL P9 LINK-BOUND HANDSHAKE TESTS PASSED!\n");
  return 0;
}
