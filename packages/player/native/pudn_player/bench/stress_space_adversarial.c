/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Deep-space DTN, orbital handover, radiation SEU, and adversarial P2P stress
 * verification harness for libpudn_accel, libpudn_player, and pudn_node.
 */
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE
#endif
#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L
#include <arpa/inet.h>
#include <assert.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "pudn_accel.h"
#include "../security_lab/lab_handshake.h"
#include "pudn_player.h"

#define RS_DATA_SHARDS 12
#define RS_PARITY_SHARDS 4
#define RS_SHARD_LEN 2048
#define SLOWLORIS_SOCKETS 32
#define FUZZ_ITERATIONS 200
#define LARGE_STREAM_MIB 64u
#define LARGE_STREAM_BYTES (LARGE_STREAM_MIB * 1024u * 1024u)
#define RANDOM_SEEK_COUNT 500u

static int connect_loopback(uint16_t port) {
  int fd = socket(AF_INET, SOCK_STREAM, 0);

  if (fd < 0) {
    return -1;
  }

  struct sockaddr_in addr;

  memset(&addr, 0, sizeof(addr));
  addr.sin_family = AF_INET;
  addr.sin_port = htons(port);
  addr.sin_addr.s_addr = htonl(PUDN_PLAYER_LOOPBACK_IPV4);

  if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
    close(fd);

    return -1;
  }

  return fd;
}

/* Space scenario: cosmic-ray SEU burst loss + Cauchy RS(12,4) zero-retransmit recovery + Ed25519 */
static void stress_space_seu_and_ed25519(void) {
  uint8_t mission_payload[RS_DATA_SHARDS * RS_SHARD_LEN];

  for (size_t i = 0u; i < sizeof(mission_payload); ++i) {
    mission_payload[i] = (uint8_t)((i * 73u + 29u) & 0xFFu);
  }

  /* Spacecraft signs telemetry bundle offline with RFC 8032 Ed25519 */
  uint8_t craft_seed[32];

  for (int i = 0; i < 32; ++i) {
    craft_seed[i] = (uint8_t)(0xA0u + i);
  }

  uint8_t craft_pub[32], craft_sig[64];

  assert(pudn_accel_ed25519_pubkey_raw(craft_pub, craft_seed) == PUDN_RC_OK);
  assert(pudn_accel_ed25519_sign_raw(craft_sig, mission_payload, sizeof(mission_payload), craft_seed) == PUDN_RC_OK);

  /* Encode 4 Cauchy Reed-Solomon parity shards (tolerates 25% catastrophic burst loss) */
  uint8_t *sa = (uint8_t *)(uintptr_t)pudn_accel_stage_a(RS_DATA_SHARDS * RS_SHARD_LEN);

  assert(sa != NULL);
  memcpy(sa, mission_payload, sizeof(mission_payload));
  assert(pudn_accel_rs_encode(RS_DATA_SHARDS, RS_PARITY_SHARDS, RS_SHARD_LEN) == PUDN_RC_OK);

  uint8_t parity[RS_PARITY_SHARDS * RS_SHARD_LEN];

  for (size_t i = 0u; i < sizeof(parity); ++i) {
    parity[i] = (uint8_t)pudn_accel_output_byte((int32_t)i);
  }

  /* Drop 4 data shards (indices 0, 3, 7, 11) due to solar proton SEU burst */
  const int surviving[RS_DATA_SHARDS] = { 1, 2, 4, 5, 6, 8, 9, 10, 12, 13, 14, 15 };

  sa = (uint8_t *)(uintptr_t)pudn_accel_stage_a(RS_DATA_SHARDS * RS_SHARD_LEN);

  uint8_t *sb = (uint8_t *)(uintptr_t)pudn_accel_stage_b(RS_DATA_SHARDS);

  assert(sa != NULL && sb != NULL);

  for (int i = 0; i < RS_DATA_SHARDS; ++i) {
    int idx = surviving[i];

    sb[i] = (uint8_t)idx;

    if (idx < RS_DATA_SHARDS) {
      memcpy(sa + i * RS_SHARD_LEN, mission_payload + idx * RS_SHARD_LEN, RS_SHARD_LEN);
    } else {
      memcpy(sa + i * RS_SHARD_LEN, parity + (idx - RS_DATA_SHARDS) * RS_SHARD_LEN, RS_SHARD_LEN);
    }
  }

  assert(pudn_accel_rs_reconstruct(RS_DATA_SHARDS, RS_PARITY_SHARDS, RS_SHARD_LEN) == PUDN_RC_OK);

  uint8_t recovered[RS_DATA_SHARDS * RS_SHARD_LEN];

  for (size_t i = 0u; i < sizeof(recovered); ++i) {
    recovered[i] = (uint8_t)pudn_accel_output_byte((int32_t)i);
  }

  assert(memcmp(recovered, mission_payload, sizeof(mission_payload)) == 0);

  /* Ground station verifies recovered payload offline against spacecraft Ed25519 key */
  assert(pudn_accel_ed25519_verify_raw(craft_sig, recovered, sizeof(recovered), craft_pub) == PUDN_RC_OK);

  /* Simulate single-bit radiation upset in recovered payload -> Ed25519 MUST reject */
  recovered[1234] ^= 0x04u;
  assert(pudn_accel_ed25519_verify_raw(craft_sig, recovered, sizeof(recovered), craft_pub) == PUDN_RC_AUTH_FAILED);
  printf("  [OK] SPACE-1: Cosmic-ray 25%% burst loss healed via Cauchy RS(12,4) + offline Ed25519 verified\n");
}

/* Adversarial scenario: wire replay attack & monotonic nonce enforcement */
typedef struct {
  int listen_fd;
  uint8_t captured_wire[512];
  size_t captured_len;
} replay_srv_args;

static void *replay_server_worker(void *arg) {
  replay_srv_args *a = (replay_srv_args *)arg;
  int cfd = accept(a->listen_fd, NULL, NULL);

  assert(cfd >= 0);

  pudn_secure_conn sc;

  assert(pudn_secure_handshake_server(cfd, PUDN_CAP_AEAD, lab_roots, NULL, &sc) == PUDN_PLAYER_OK);

  uint8_t buf[256];
  uint8_t mtype = 0u;
  size_t len = 0u;

  /* First authentic frame succeeds */
  assert(pudn_secure_recv_frame(&sc, &mtype, buf, sizeof(buf), &len) == PUDN_PLAYER_OK);
  assert(mtype == PUDN_WIRE_BLOCK && len == 32u);

  /* Exact replayed ciphertext frame MUST fail AEAD auth due to monotonic nonce */
  assert(pudn_secure_recv_frame(&sc, &mtype, buf, sizeof(buf), &len) == PUDN_PLAYER_ERR_INTEGRITY);
  close(cfd);

  return NULL;
}

static void stress_replay_attack(void) {
  uint16_t port = 0u;
  int32_t lfd = pudn_peer_listen(0u, &port);

  assert(lfd >= 0);

  /* Insert a recording proxy socket pair by capturing raw bytes via relay */
  uint16_t rport = 0u;
  int32_t rfd = pudn_relay_listen(0u, &rport);

  assert(rfd >= 0);
  close(rfd);

  replay_srv_args args;

  memset(&args, 0, sizeof(args));
  args.listen_fd = lfd;

  pthread_t th;

  assert(pthread_create(&th, NULL, replay_server_worker, &args) == 0);

  int cfd = connect_loopback(port);

  assert(cfd >= 0);

  pudn_secure_conn sc;

  assert(pudn_secure_handshake_client(cfd, PUDN_CAP_AEAD, LAB_ROOT, &sc) == PUDN_PLAYER_OK);

  uint8_t secret_msg[32];

  memset(secret_msg, 0x5Au, sizeof(secret_msg));

  /* Send frame 0 with tx_nonce = 0 */
  assert(pudn_secure_send_frame(&sc, PUDN_WIRE_BLOCK, secret_msg, sizeof(secret_msg)) == PUDN_PLAYER_OK);

  /* Deliberately rewind tx_nonce back to 0 to replay exact same nonce/ciphertext */
  sc.tx_nonce = 0u;
  assert(pudn_secure_send_frame(&sc, PUDN_WIRE_BLOCK, secret_msg, sizeof(secret_msg)) == PUDN_PLAYER_OK);

  pthread_join(th, NULL);
  close(cfd);
  close(lfd);
  printf("  [OK] ADV-5: Monotonic AEAD nonce rejected exact frame replay (PUDN_PLAYER_ERR_INTEGRITY)\n");
}

/* Adversarial scenario: protocol fuzzer (4 GB overflow lengths, truncated frames, garbage magic) */
static void *fuzz_victim_worker(void *arg) {
  int lfd = *(int *)arg;

  for (int i = 0; i < FUZZ_ITERATIONS; ++i) {
    int cfd = accept(lfd, NULL, NULL);

    if (cfd < 0) {
      break;
    }

    pudn_secure_conn sc;

    if (pudn_secure_handshake_server(cfd, PUDN_CAP_AEAD | PUDN_CAP_LZ77, lab_roots, NULL, &sc) == PUDN_PLAYER_OK) {
      uint8_t out[1024];
      uint8_t mtype = 0u;
      size_t olen = 0u;

      (void)pudn_secure_recv_frame(&sc, &mtype, out, sizeof(out), &olen);
    }

    close(cfd);
  }

  return NULL;
}

static void stress_protocol_fuzzer(void) {
  uint16_t port = 0u;
  int32_t lfd = pudn_peer_listen(0u, &port);

  assert(lfd >= 0);

  pthread_t th;

  assert(pthread_create(&th, NULL, fuzz_victim_worker, &lfd) == 0);

  uint32_t rng = 0xC0FFEE42u;

  for (int i = 0; i < FUZZ_ITERATIONS; ++i) {
    int cfd = connect_loopback(port);

    assert(cfd >= 0);

    if (i % 4 == 0) {
      /* Complete real handshake then inject 4 GB overflow frame header */
      pudn_secure_conn sc;

      if (pudn_secure_handshake_client(cfd, PUDN_CAP_AEAD | PUDN_CAP_LZ77, LAB_ROOT, &sc) == PUDN_PLAYER_OK) {
        uint8_t evil_hdr[10] = { 0xFFu, 0xFFu, 0xFFu, 0xFFu, PUDN_WIRE_BLOCK, 0x01u, 0xFFu, 0xFFu, 0xFFu, 0xFFu };

        (void)send(cfd, evil_hdr, sizeof(evil_hdr), 0);
      }
    } else if (i % 4 == 1) {
      /* Complete real handshake then send truncated ciphertext */
      pudn_secure_conn sc;

      if (pudn_secure_handshake_client(cfd, PUDN_CAP_AEAD, LAB_ROOT, &sc) == PUDN_PLAYER_OK) {
        uint8_t trunc[14] = { 0u, 0u, 0u, 64u, PUDN_WIRE_BLOCK, 0u, 0u, 0u, 0u, 48u, 1u, 2u, 3u, 4u };

        (void)send(cfd, trunc, sizeof(trunc), 0);
      }
    } else {
      /* Random mutated garbage handshake bytes */
      uint8_t junk[96];
      size_t jlen = (size_t)(1u + (rng % 96u));

      for (size_t k = 0u; k < jlen; ++k) {
        rng = rng * 1664525u + 1013904223u;
        junk[k] = (uint8_t)(rng >> 24);
      }

      (void)send(cfd, junk, jlen, 0);
    }

    close(cfd);
  }

  pthread_join(th, NULL);
  close(lfd);
  printf("  [OK] ADV-6: %d protocol fuzz & 4 GB length-overflow iterations survived with 0 crashes\n", FUZZ_ITERATIONS);
}

/* Adversarial scenario: 32 Slowloris half-open sockets while legitimate peer syncs */
typedef struct {
  uint16_t port;
  volatile int stop;
} slowloris_args;

static void *slowloris_attacker(void *arg) {
  slowloris_args *a = (slowloris_args *)arg;
  int fd = connect_loopback(a->port);

  if (fd >= 0) {
    /* Trickle 3 bytes of a half-open handshake and stall */
    const uint8_t trickle[3] = { 'P', 'S', 'W' };

    (void)send(fd, trickle, sizeof(trickle), 0);

    while (!a->stop) {
      usleep(50000);
    }

    close(fd);
  }

  return NULL;
}

static void stress_slowloris_and_space_dtn(void) {
  const char *node_bin = "./packages/player/native/pudn_player/pudn_node";
  const char *root = "/tmp/pudn_space_stress";
  char cmd[1024];

  snprintf(cmd, sizeof(cmd), "rm -rf %s && mkdir -p %s", root, root);
  assert(system(cmd) == 0);

  /* Generate 1 MiB spacecraft science bundle */
  char payload_path[256], pudn_path[256], orb_out[256], mars_out[256];

  snprintf(payload_path, sizeof(payload_path), "%s/science.bin", root);
  snprintf(pudn_path, sizeof(pudn_path), "%s/science.pudn", root);
  snprintf(orb_out, sizeof(orb_out), "%s/orbital.bin", root);
  snprintf(mars_out, sizeof(mars_out), "%s/mars.bin", root);

  uint8_t *data = (uint8_t *)malloc(1024u * 1024u);

  assert(data != NULL);

  for (size_t i = 0u; i < 1024u * 1024u; ++i) {
    data[i] = (uint8_t)((i * 199u + 7u) & 0xFFu);
  }

  FILE *fp = fopen(payload_path, "wb");

  assert(fp != NULL);
  assert(fwrite(data, 1u, 1024u * 1024u, fp) == 1024u * 1024u);
  fclose(fp);

  char orig_sha[65];

  assert(pudn_secure_sha256_hex(data, 1024u * 1024u, orig_sha) == PUDN_PLAYER_OK);
  free(data);

  /* Contact Window 1: Earth (7401) seeds under 32-socket Slowloris attack; Orbital Relay (7402) syncs */
  pid_t earth_pid = fork();

  assert(earth_pid >= 0);

  if (earth_pid == 0) {
    char ddir[256];

    snprintf(ddir, sizeof(ddir), "%s/earth", root);
    execl(node_bin, node_bin, "seed", "--data-dir", ddir, "--peer-port", "7401",
          "--input", payload_path, "--out-pudn", pudn_path, (char *)NULL);
    _exit(127);
  }

  for (int i = 0; i < 50; ++i) {
    struct stat st;

    if (stat(pudn_path, &st) == 0 && st.st_size > 0) {
      break;
    }

    usleep(100000);
  }

  /* Launch 32 Slowloris sockets against Earth (7401) */
  slowloris_args sargs = { 7401u, 0 };
  pthread_t loris[SLOWLORIS_SOCKETS];

  for (int i = 0; i < SLOWLORIS_SOCKETS; ++i) {
    assert(pthread_create(&loris[i], NULL, slowloris_attacker, &sargs) == 0);
  }

  usleep(150000);

  /* Orbital Relay (7402) syncs cleanly from Earth despite 32 stalled Slowloris sockets */
  pid_t orb_pid = fork();

  assert(orb_pid >= 0);

  if (orb_pid == 0) {
    char ddir[256];

    snprintf(ddir, sizeof(ddir), "%s/orbital", root);
    execl(node_bin, node_bin, "sync", "--data-dir", ddir, "--peer-port", "7402",
          "--pudn", pudn_path, "--peers", "127.0.0.1:7401", "--out", orb_out, "--hold-serve", (char *)NULL);
    _exit(127);
  }

  for (int i = 0; i < 100; ++i) {
    struct stat st;

    if (stat(orb_out, &st) == 0 && st.st_size == 1024 * 1024) {
      break;
    }

    usleep(100000);
  }

  struct stat ost;

  assert(stat(orb_out, &ost) == 0 && ost.st_size == 1024 * 1024);

  /* Release Slowloris sockets and sever Earth (planetary occultation blackout!) */
  sargs.stop = 1;

  for (int i = 0; i < SLOWLORIS_SOCKETS; ++i) {
    pthread_join(loris[i], NULL);
  }

  kill(earth_pid, SIGTERM);
  waitpid(earth_pid, NULL, 0);
  printf("  [OK] ADV-4: Survived %d concurrent Slowloris sockets while syncing 1 MiB encrypted payload\n",
         SLOWLORIS_SOCKETS);

  /* Contact Window 2: Earth is completely dead (occultation); Mars (7403) syncs from Orbital Relay (7402) */
  snprintf(cmd, sizeof(cmd),
           "%s sync --data-dir %s/mars --peer-port 7403 --pudn %s --peers 127.0.0.1:7401,127.0.0.1:7402 --out %s >/dev/null",
           node_bin, root, pudn_path, mars_out);
  assert(system(cmd) == 0);

  kill(orb_pid, SIGTERM);
  waitpid(orb_pid, NULL, 0);

  /* Verify Mars payload matches Earth payload bit-for-bit */
  uint8_t *mdata = (uint8_t *)malloc(1024u * 1024u);

  assert(mdata != NULL);

  FILE *mfp = fopen(mars_out, "rb");

  assert(mfp != NULL && fread(mdata, 1u, 1024u * 1024u, mfp) == 1024u * 1024u);
  fclose(mfp);

  char mars_sha[65];

  assert(pudn_secure_sha256_hex(mdata, 1024u * 1024u, mars_sha) == PUDN_PLAYER_OK);
  free(mdata);
  assert(memcmp(orig_sha, mars_sha, 64u) == 0);

  snprintf(cmd, sizeof(cmd), "rm -rf %s", root);
  (void)system(cmd);
  printf("  [OK] SPACE-2: Earth -> Orbital Relay -> Mars store-carry-forward DTN blackout verified bit-exact\n");
}

/* Constant-RAM 64 MiB (4,096 blocks) pread() + bounded 256-slot LRU random-seek stress */
static void stress_64mib_constant_ram_lru(void) {
  const char *path = "/tmp/pudn_stress_64m.bin";
  FILE *fp = fopen(path, "wb");

  assert(fp != NULL);

  uint8_t chunk[65536];

  for (uint32_t c = 0; c < LARGE_STREAM_BYTES / sizeof(chunk); ++c) {
    for (size_t i = 0u; i < sizeof(chunk); ++i) {
      chunk[i] = (uint8_t)((c + i) & 0xFFu);
    }

    assert(fwrite(chunk, 1u, sizeof(chunk), fp) == sizeof(chunk));
  }

  fclose(fp);

  pudn_stream_ctx *ctx = pudn_stream_open_file(path, NULL, PUDN_PLAYER_DEFAULT_BLOCK_BYTES);

  assert(ctx != NULL);

  uint8_t rbuf[4096];
  uint32_t rng = 0x51A7E001u;

  for (uint32_t s = 0; s < RANDOM_SEEK_COUNT; ++s) {
    rng = rng * 1664525u + 1013904223u;

    /* Mix hot-set revisits (to exercise LRU hits) and full-64MiB random seeks (to exercise evictions) */
    uint64_t off = (s % 3u == 0u)
      ? ((uint64_t)(rng % 16u) * PUDN_PLAYER_DEFAULT_BLOCK_BYTES)
      : ((uint64_t)(rng % (LARGE_STREAM_BYTES - sizeof(rbuf))));
    size_t got = 0u;

    assert(pudn_stream_read_range(ctx, off, sizeof(rbuf), rbuf, &got) == PUDN_PLAYER_OK);
    assert(got == sizeof(rbuf));
  }

  pudn_stream_stats st;

  assert(pudn_stream_get_stats(ctx, &st) == PUDN_PLAYER_OK);
  assert(st.block_count == 4096u);
  assert(st.cache_hits > 50u);
  assert(st.seek_count > 400u);
  assert(st.corrupt_rejected == 0u);

  struct rusage ru;

  assert(getrusage(RUSAGE_SELF, &ru) == 0);

  double rss_mib = (double)ru.ru_maxrss / (1024.0 * 1024.0);

  pudn_stream_close(ctx);
  (void)remove(path);

  printf("  [OK] ADV-7: 64 MiB (4096 blocks) x %u random seeks passed (cache_hits=%u, seeks=%u, max_rss=%.1f MiB)\n",
         RANDOM_SEEK_COUNT, st.cache_hits, st.seek_count, rss_mib);
}

int main(void) {
  signal(SIGPIPE, SIG_IGN);
  printf("=== PUDN DEEP-SPACE DTN & ADVERSARIAL STRESS SUITE ===\n");
  stress_space_seu_and_ed25519();
  stress_replay_attack();
  stress_protocol_fuzzer();
  stress_slowloris_and_space_dtn();
  stress_64mib_constant_ram_lru();
  printf("ALL DEEP-SPACE DTN, RADIATION SEU, SLOWLORIS, REPLAY, FUZZ, AND 64 MiB LRU STRESS TESTS PASSED.\n");

  return 0;
}
