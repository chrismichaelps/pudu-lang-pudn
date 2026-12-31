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
#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#include <assert.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#include "lab_handshake.h"
#include "pudn_format.h"
#include "pudn_net.h"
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

/* Shares one small file from a store that keeps what earlier runs shared */
static pid_t seed(const char *dir, const char *leaf, uint16_t port, pudn_descriptor **desc) {
  char input[512], out[512], store[512], number[8];

  snprintf(input, sizeof(input), "%s/%s", dir, leaf);
  snprintf(out, sizeof(out), "%s/%s.pudn", dir, leaf);
  snprintf(store, sizeof(store), "%s/store", dir);
  snprintf(number, sizeof(number), "%u", (unsigned)port);

  FILE *fp = fopen(input, "wb");

  assert(fp != NULL && fprintf(fp, "the text of %s", leaf) > 0 && fclose(fp) == 0);

  pid_t pid = fork();

  assert(pid >= 0);

  if (pid == 0) {
    (void)freopen("/dev/null", "w", stdout);
    execl("./packages/player/native/pudn_player/pudn_node", "pudn_node", "seed", "--data-dir", store, "--peer-port", number, "--input",
          input, "--out-pudn", out, (char *)NULL);
    _exit(127);
  }

  for (int i = 0; i < 200 && access(out, F_OK) != 0; ++i) {
    usleep(50000);
  }

  assert(pudn_descriptor_load(out, NULL, NULL, desc) == PUDN_PLAYER_OK && (*desc)->block_count > 0u);

  return pid;
}

static void stop(pid_t pid) {
  (void)kill(pid, SIGTERM);
  (void)waitpid(pid, NULL, 0);
}

static size_t ask(pudn_secure_conn *conn, uint8_t kind, const char *key) {
  uint8_t reply[PUDN_DESC_CHUNK_BYTES + 1u], got_kind = 0u;
  size_t got = 0u;

  assert(pudn_secure_send_frame(conn, kind, (const uint8_t *)key, strlen(key)) == PUDN_PLAYER_OK);
  assert(pudn_secure_recv_frame(conn, &got_kind, reply, sizeof(reply), &got) == PUDN_PLAYER_OK);

  return kind == PUDN_WIRE_HAVE ? (size_t)(got == 1u && reply[0] == 1u) : got;
}

static int join_node(uint16_t port, const char *root, pudn_secure_conn *conn) {
  int fd = pudn_net_connect(PUDN_PLAYER_LOOPBACK_HOST, port, 2000);

  assert(fd >= 0 && pudn_secure_handshake_client(fd, CAPS, root, conn) == PUDN_PLAYER_OK);

  return fd;
}

/* The store holds two objects; a link to one must not open the other */
static void test_one_link_opens_one_object(void) {
  const uint16_t port = 7941u;
  char dir[] = "/tmp/pudn_p9_XXXXXX", command[64];
  pudn_descriptor *first = NULL, *second = NULL;
  pudn_secure_conn conn;

  assert(mkdtemp(dir) != NULL);
  stop(seed(dir, "first", port, &first));

  pid_t node = seed(dir, "second", port, &second);
  const pudn_descriptor *own[2] = { first, second };

  for (int i = 0; i < 2; ++i) {
    const pudn_descriptor *mine = own[i], *other = own[1 - i];
    int fd = join_node(port, mine->merkle_root, &conn);

    assert(ask(&conn, PUDN_WIRE_DESC, mine->merkle_root) > 0u && ask(&conn, PUDN_WIRE_DESC, other->merkle_root) == 0u);
    assert(ask(&conn, PUDN_WIRE_HAVE, mine->digests[0]) == 1u && ask(&conn, PUDN_WIRE_HAVE, other->digests[0]) == 0u);
    assert(ask(&conn, PUDN_WIRE_GETB, mine->digests[0]) > 0u && ask(&conn, PUDN_WIRE_GETB, other->digests[0]) == 0u);
    assert(ask(&conn, PUDN_WIRE_REG, i == 0 ? "127.0.0.1:41001" : "127.0.0.1:41002") == 1u);
    assert(ask(&conn, PUDN_WIRE_PEX, "") == strlen("127.0.0.1:41001")); /* Only the one that asked about this object */
    close(fd);
  }

  stop(node);
  pudn_descriptor_free(first);
  pudn_descriptor_free(second);
  snprintf(command, sizeof(command), "rm -rf %s", dir);
  assert(system(command) == 0);
  printf("  [OK] P9-ONE-01: a link to one object opens no other object of the same node\n");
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
  test_one_link_opens_one_object();
  printf("ALL P9 LINK-BOUND HANDSHAKE TESTS PASSED!\n");

  return 0;
}
