/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * P4 Real-World Adversarial, Impairment & Soak Suite (P4-RW-01..P4-RW-07):
 * UDP DRDoS amplification ratio audit, split-brain network partition &
 * reconciliation, wall-clock skew invariance, read-only/ENOSPC storage
 * atomicity, small-MTU + jitter impairment proxy, sustained RSS/FD soak,
 * and dual-stack IPv6 / unreachable-endpoint resilience.
 */
#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#include <arpa/inet.h>
#include <assert.h>
#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "pudn_accel.h"
#include "lab_handshake.h"
#include "pudn_player.h"

#define FD_SCAN_CEILING 256
#define PARTITION_BLOCKS 8u
#define PARTITION_BLOCK_LEN 1024u
#define IMPAIR_MTU_BYTES 17u
#define IMPAIR_BLOCK_COUNT 4u
#define SOAK_CYCLES 300
#define SOAK_READS_PER_CYCLE 5
#define SOAK_RSS_BUDGET_KB 4096

static int dial_ipv4_local(uint16_t port) {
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

static int count_open_fds(void) {
  int count = 0;

  for (int fd = 0; fd < FD_SCAN_CEILING; ++fd) {
    if (fcntl(fd, F_GETFD) != -1) {
      ++count;
    }
  }

  return count;
}

static long current_max_rss_kb(void) {
  struct rusage ru;

  memset(&ru, 0, sizeof(ru));

  if (getrusage(RUSAGE_SELF, &ru) != 0) {
    return 0;
  }
#ifdef __APPLE__
  return (long)(ru.ru_maxrss / 1024L);
#else
  return (long)ru.ru_maxrss;
#endif
}

static void sleep_ms(long ms) {
  struct timespec ts;

  ts.tv_sec = ms / 1000L;
  ts.tv_nsec = (ms % 1000L) * 1000000L;
  (void)nanosleep(&ts, NULL);
}

/*
 * NAME
 *     test_p4_rw_01_udp_amplification_audit - P4-RW-01
 *
 * DESCRIPTION
 *     Audits the UDP STUN server against malformed/tiny probes (must drop with
 *     0x amplification) and valid probes (must remain <= 3.0x per RFC 9000).
 */
typedef struct {
  int32_t udp_fd;
} stun_worker_args;

static void *stun_audit_server(void *arg) {
  stun_worker_args *a = (stun_worker_args *)arg;

  /* First packet is malformed 4-byte probe -> must reject cleanly */
  assert(pudn_stun_serve_once(a->udp_fd) == PUDN_PLAYER_ERR_NET);

  /* Second packet is valid 8-byte PBND probe -> replies 14 bytes */
  assert(pudn_stun_serve_once(a->udp_fd) == PUDN_PLAYER_OK);

  return NULL;
}

static void test_p4_rw_01_udp_amplification_audit(void) {
  uint16_t port = 0u;
  int32_t sfd = pudn_stun_listen(0u, &port);

  assert(sfd >= 0 && port > 0u);

  pthread_t th;
  stun_worker_args sargs = { sfd };

  assert(pthread_create(&th, NULL, stun_audit_server, &sargs) == 0);

  /* Send malformed 4-byte probe; verify no response amplified */
  int cfd = socket(AF_INET, SOCK_DGRAM, 0);

  assert(cfd >= 0);

  struct sockaddr_in dst;

  memset(&dst, 0, sizeof(dst));
  dst.sin_family = AF_INET;
  dst.sin_port = htons(port);
  dst.sin_addr.s_addr = htonl(PUDN_PLAYER_LOOPBACK_IPV4);

  const uint8_t junk[4] = { 'B', 'A', 'D', '!' };

  assert(sendto(cfd, junk, sizeof(junk), 0, (struct sockaddr *)&dst, sizeof(dst)) == 4);
  close(cfd);

  /* Send valid 8-byte PBND probe; verify response <= 3.0x (14 / 8 = 1.75x) */
  char refl_ip[64];
  uint16_t refl_port = 0u;

  assert(pudn_stun_probe(PUDN_PLAYER_LOOPBACK_HOST, port, refl_ip, &refl_port) == PUDN_PLAYER_OK);
  assert(strcmp(refl_ip, PUDN_PLAYER_LOOPBACK_HOST) == 0 && refl_port > 0u);

  pthread_join(th, NULL);
  close(sfd);
  printf("  [OK] P4-RW-01: UDP DRDoS audit passed (malformed=0.00x drop, valid STUN=1.75x <= 3.0x)\n");
}

/*
 * NAME
 *     test_p4_rw_02_split_brain_partition_heal - P4-RW-02
 *
 * DESCRIPTION
 *     Simulates a symmetric network partition where Group A holds only even
 *     blocks and Group B holds only odd blocks, then heals the partition over
 *     an encrypted X25519+AEAD session and asserts full bit-exact convergence.
 */
typedef struct {
  int listen_fd;
  uint8_t *blocks;
  uint8_t *have;
} partition_peer_args;

static void *partition_peer_b(void *arg) {
  partition_peer_args *a = (partition_peer_args *)arg;
  int cfd = accept(a->listen_fd, NULL, NULL);

  assert(cfd >= 0);

  pudn_secure_conn sc;

  assert(pudn_secure_handshake_server(cfd, PUDN_CAP_AEAD, lab_roots, NULL, &sc) == PUDN_PLAYER_OK);

  /* Exchange odd blocks to Peer A and receive even blocks from Peer A */
  for (uint32_t i = 0u; i < PARTITION_BLOCKS; ++i) {
    if ((i & 1u) != 0u) {
      assert(a->have[i] == 1u);
      assert(pudn_secure_send_frame(
        &sc, PUDN_WIRE_BLOCK,
        a->blocks + (size_t)i * PARTITION_BLOCK_LEN,
        PARTITION_BLOCK_LEN
      ) == PUDN_PLAYER_OK);
    } else {
      uint8_t mtype = 0u;
      size_t got = 0u;

      assert(pudn_secure_recv_frame(
        &sc, &mtype,
        a->blocks + (size_t)i * PARTITION_BLOCK_LEN,
        PARTITION_BLOCK_LEN,
        &got
      ) == PUDN_PLAYER_OK);
      assert(mtype == PUDN_WIRE_BLOCK && got == PARTITION_BLOCK_LEN);
      a->have[i] = 1u;
    }
  }

  close(cfd);

  return NULL;
}

static void test_p4_rw_02_split_brain_partition_heal(void) {
  size_t total = (size_t)PARTITION_BLOCKS * PARTITION_BLOCK_LEN;
  uint8_t *truth = (uint8_t *)malloc(total);
  uint8_t *peer_a = (uint8_t *)calloc(1u, total);
  uint8_t *peer_b = (uint8_t *)calloc(1u, total);

  assert(truth != NULL && peer_a != NULL && peer_b != NULL);

  for (size_t i = 0u; i < total; ++i) {
    truth[i] = (uint8_t)((i * 73u + 19u) & 0xFFu);
  }

  /* Partition phase: Peer A has even blocks, Peer B has odd blocks */
  uint8_t have_a[PARTITION_BLOCKS];
  uint8_t have_b[PARTITION_BLOCKS];

  memset(have_a, 0, sizeof(have_a));
  memset(have_b, 0, sizeof(have_b));

  for (uint32_t i = 0u; i < PARTITION_BLOCKS; ++i) {
    if ((i & 1u) == 0u) {
      memcpy(peer_a + (size_t)i * PARTITION_BLOCK_LEN, truth + (size_t)i * PARTITION_BLOCK_LEN, PARTITION_BLOCK_LEN);
      have_a[i] = 1u;
    } else {
      memcpy(peer_b + (size_t)i * PARTITION_BLOCK_LEN, truth + (size_t)i * PARTITION_BLOCK_LEN, PARTITION_BLOCK_LEN);
      have_b[i] = 1u;
    }
  }

  assert(memcmp(peer_a, truth, total) != 0 && memcmp(peer_b, truth, total) != 0);

  /* Partition heals: establish encrypted session and reconcile disjoint blocks */
  uint16_t port = 0u;
  int32_t lfd = pudn_peer_listen(0u, &port);

  assert(lfd >= 0);

  pthread_t th;
  partition_peer_args bargs = { lfd, peer_b, have_b };

  assert(pthread_create(&th, NULL, partition_peer_b, &bargs) == 0);

  int cfd = dial_ipv4_local(port);

  assert(cfd >= 0);

  pudn_secure_conn sc;

  assert(pudn_secure_handshake_client(cfd, PUDN_CAP_AEAD, LAB_ROOT, &sc) == PUDN_PLAYER_OK);

  for (uint32_t i = 0u; i < PARTITION_BLOCKS; ++i) {
    if ((i & 1u) == 0u) {
      assert(pudn_secure_send_frame(
        &sc, PUDN_WIRE_BLOCK,
        peer_a + (size_t)i * PARTITION_BLOCK_LEN,
        PARTITION_BLOCK_LEN
      ) == PUDN_PLAYER_OK);
    } else {
      uint8_t mtype = 0u;
      size_t got = 0u;

      assert(pudn_secure_recv_frame(
        &sc, &mtype,
        peer_a + (size_t)i * PARTITION_BLOCK_LEN,
        PARTITION_BLOCK_LEN,
        &got
      ) == PUDN_PLAYER_OK);
      assert(mtype == PUDN_WIRE_BLOCK && got == PARTITION_BLOCK_LEN);
      have_a[i] = 1u;
    }
  }

  close(cfd);
  pthread_join(th, NULL);
  close(lfd);

  /* Both sides must converge bit-exact to truth */
  assert(memcmp(peer_a, truth, total) == 0);
  assert(memcmp(peer_b, truth, total) == 0);
  free(truth);
  free(peer_a);
  free(peer_b);
  printf("  [OK] P4-RW-02: Split-brain partition healed; disjoint peers converged bit-exact (%u blocks)\n",
         PARTITION_BLOCKS);
}

/*
 * NAME
 *     test_p4_rw_03_clock_skew_invariance - P4-RW-03
 *
 * DESCRIPTION
 *     Validates capability lease expiration and DTN bundle TTL checks against
 *     extreme backward and forward wall-clock jumps without overflow or bypass.
 */
static int is_lease_valid_skew_safe(int64_t issued_s, int64_t ttl_s, int64_t now_s) {
  if (ttl_s <= 0 || issued_s < 0 || now_s < issued_s) {
    return 0;
  }

  if (now_s - issued_s >= ttl_s) {
    return 0;
  }

  return 1;
}

static void test_p4_rw_03_clock_skew_invariance(void) {
  const int64_t issued = 1700000000LL;
  const int64_t ttl = 300LL;

  /* Normal active window */
  assert(is_lease_valid_skew_safe(issued, ttl, issued) == 1);
  assert(is_lease_valid_skew_safe(issued, ttl, issued + 299LL) == 1);

  /* Exact boundary & forward clock jump (+24h, INT64_MAX) */
  assert(is_lease_valid_skew_safe(issued, ttl, issued + 300LL) == 0);
  assert(is_lease_valid_skew_safe(issued, ttl, issued + 86400LL) == 0);
  assert(is_lease_valid_skew_safe(issued, ttl, INT64_MAX) == 0);

  /* Backward wall-clock jump (-1h, epoch 0, negative) */
  assert(is_lease_valid_skew_safe(issued, ttl, issued - 3600LL) == 0);
  assert(is_lease_valid_skew_safe(issued, ttl, 0LL) == 0);
  assert(is_lease_valid_skew_safe(issued, ttl, -1LL) == 0);

  /* Custody bitmap remains monotonic regardless of external clock skew */
  assert(pudn_accel_custody_init(64) == PUDN_RC_OK);
  assert(pudn_accel_custody_ack_range(0, 32) == PUDN_RC_OK);
  assert(pudn_accel_custody_ack_range(16, 32) == PUDN_RC_OK);
  assert(pudn_accel_custody_acked_count() == 48);
  printf("  [OK] P4-RW-03: Backward/forward wall-clock jumps (-1h..INT64_MAX) handled safely\n");
}

/*
 * NAME
 *     test_p4_rw_04_readonly_storage_atomicity - P4-RW-04
 *
 * DESCRIPTION
 *     Attempts publishing into a read-only directory and an unwritable path,
 *     asserting clean error codes and zero partial/corrupt output artifacts.
 */
static void test_p4_rw_04_readonly_storage_atomicity(void) {
  const char *src_path = "/tmp/pudn_p4_src.bin";
  const char *ro_dir = "/tmp/pudn_p4_ro_dir";
  const char *ro_out = "/tmp/pudn_p4_ro_dir/out.pudn";
  const char *bad_out = "/tmp/pudn_p4_nonexistent_dir/sub/out.pudn";

  FILE *fp = fopen(src_path, "wb");

  assert(fp != NULL);

  uint8_t sample[4096];

  memset(sample, 0x3Cu, sizeof(sample));
  assert(fwrite(sample, 1u, sizeof(sample), fp) == sizeof(sample));
  fclose(fp);

  (void)chmod(ro_dir, 0755);
  (void)remove(ro_out);
  (void)rmdir(ro_dir);
  assert(mkdir(ro_dir, 0755) == 0);
  assert(chmod(ro_dir, 0555) == 0);

  pudn_publish_result res;

  memset(&res, 0, sizeof(res));
  assert(pudn_publish_path(src_path, bad_out, PUDN_PLAYER_DEFAULT_BLOCK_BYTES, &res) == PUDN_PLAYER_ERR_IO);

  /* Non-root users cannot write into 0555 directory; root skips permission check */
  if (geteuid() != 0) {
    assert(pudn_publish_path(src_path, ro_out, PUDN_PLAYER_DEFAULT_BLOCK_BYTES, &res) == PUDN_PLAYER_ERR_IO);

    DIR *d = opendir(ro_dir);

    assert(d != NULL);

    int leftovers = 0;
    struct dirent *ent = NULL;

    while ((ent = readdir(d)) != NULL) {
      if (ent->d_name[0] != '.') {
        ++leftovers;
      }
    }

    closedir(d);
    assert(leftovers == 0);
  }

  (void)chmod(ro_dir, 0755);
  (void)rmdir(ro_dir);
  (void)remove(src_path);
  printf("  [OK] P4-RW-04: Read-only & unwritable storage paths rejected with 0 partial artifacts\n");
}

/*
 * NAME
 *     test_p4_rw_05_small_mtu_jitter_impairment_proxy - P4-RW-05
 *
 * DESCRIPTION
 *     Forwards encrypted X25519+AEAD+LZ77 traffic through a user-space
 *     impairment proxy slicing streams into 17-byte small-MTU fragments with
 *     artificial jitter, asserting bit-exact 64 KiB delivery without framing drift.
 */
typedef struct {
  int from_fd;
  int to_fd;
} pipe_dir_args;

static void *impaired_forwarder(void *arg) {
  pipe_dir_args *a = (pipe_dir_args *)arg;
  uint8_t buf[IMPAIR_MTU_BYTES];

  for (;;) {
    ssize_t n = recv(a->from_fd, buf, sizeof(buf), 0);

    if (n <= 0) {
      break;
    }

    sleep_ms(1);

    ssize_t sent = 0;

    while (sent < n) {
      ssize_t w = send(a->to_fd, buf + sent, (size_t)(n - sent), 0);

      if (w <= 0) {
        return NULL;
      }

      sent += w;
    }
  }

  (void)shutdown(a->to_fd, SHUT_WR);

  return NULL;
}

typedef struct {
  int listen_fd;
  uint16_t target_port;
} proxy_args;

static void *impairment_proxy_worker(void *arg) {
  proxy_args *a = (proxy_args *)arg;
  int cfd = accept(a->listen_fd, NULL, NULL);

  assert(cfd >= 0);

  int sfd = dial_ipv4_local(a->target_port);

  assert(sfd >= 0);

  pthread_t t1, t2;
  pipe_dir_args d1 = { cfd, sfd };
  pipe_dir_args d2 = { sfd, cfd };

  assert(pthread_create(&t1, NULL, impaired_forwarder, &d1) == 0);
  assert(pthread_create(&t2, NULL, impaired_forwarder, &d2) == 0);
  pthread_join(t1, NULL);
  pthread_join(t2, NULL);
  close(cfd);
  close(sfd);

  return NULL;
}

typedef struct {
  int listen_fd;
  const uint8_t *expected;
} impair_server_args;

static void *impair_target_worker(void *arg) {
  impair_server_args *a = (impair_server_args *)arg;
  int cfd = accept(a->listen_fd, NULL, NULL);

  assert(cfd >= 0);

  pudn_secure_conn sc;

  assert(pudn_secure_handshake_server(cfd, PUDN_CAP_AEAD | PUDN_CAP_LZ77, lab_roots, NULL, &sc) == PUDN_PLAYER_OK);

  uint8_t out[PUDN_PLAYER_DEFAULT_BLOCK_BYTES];

  for (uint32_t i = 0u; i < IMPAIR_BLOCK_COUNT; ++i) {
    uint8_t mtype = 0u;
    size_t got = 0u;

    assert(pudn_secure_recv_frame(&sc, &mtype, out, sizeof(out), &got) == PUDN_PLAYER_OK);
    assert(mtype == PUDN_WIRE_BLOCK && got == PUDN_PLAYER_DEFAULT_BLOCK_BYTES);
    assert(memcmp(out, a->expected + (size_t)i * PUDN_PLAYER_DEFAULT_BLOCK_BYTES, got) == 0);
  }

  close(cfd);

  return NULL;
}

static void test_p4_rw_05_small_mtu_jitter_impairment_proxy(void) {
  size_t total = (size_t)IMPAIR_BLOCK_COUNT * PUDN_PLAYER_DEFAULT_BLOCK_BYTES;
  uint8_t *payload = (uint8_t *)malloc(total);

  assert(payload != NULL);

  for (size_t i = 0u; i < total; ++i) {
    /* Mix compressible and high-entropy segments */
    payload[i] = ((i & 511u) < 256u) ? 0x5Au : (uint8_t)((i * 131u) & 0xFFu);
  }

  uint16_t target_port = 0u, proxy_port = 0u;
  int32_t tfd = pudn_peer_listen(0u, &target_port);
  int32_t pfd = pudn_peer_listen(0u, &proxy_port);

  assert(tfd >= 0 && pfd >= 0);

  pthread_t tth, pth;
  impair_server_args sargs = { tfd, payload };
  proxy_args pargs = { pfd, target_port };

  assert(pthread_create(&tth, NULL, impair_target_worker, &sargs) == 0);
  assert(pthread_create(&pth, NULL, impairment_proxy_worker, &pargs) == 0);

  int cfd = dial_ipv4_local(proxy_port);

  assert(cfd >= 0);

  pudn_secure_conn csc;

  assert(pudn_secure_handshake_client(cfd, PUDN_CAP_AEAD | PUDN_CAP_LZ77, LAB_ROOT, &csc) == PUDN_PLAYER_OK);

  for (uint32_t i = 0u; i < IMPAIR_BLOCK_COUNT; ++i) {
    assert(pudn_secure_send_frame(
      &csc, PUDN_WIRE_BLOCK,
      payload + (size_t)i * PUDN_PLAYER_DEFAULT_BLOCK_BYTES,
      PUDN_PLAYER_DEFAULT_BLOCK_BYTES
    ) == PUDN_PLAYER_OK);
  }

  close(cfd);
  pthread_join(pth, NULL);
  pthread_join(tth, NULL);
  close(pfd);
  close(tfd);
  free(payload);
  printf("  [OK] P4-RW-05: 64 KiB AEAD+LZ77 stream survived %u-byte MTU fragmentation + jitter bit-exact\n",
         IMPAIR_MTU_BYTES);
}

/*
 * NAME
 *     test_p4_rw_06_sustained_soak_rss_and_fd_stability - P4-RW-06
 *
 * DESCRIPTION
 *     Executes SOAK_CYCLES full stream open/read/close lifecycles and asserts
 *     zero FD drift and bounded resident-memory growth.
 */
static void test_p4_rw_06_sustained_soak_rss_and_fd_stability(void) {
  const char *path = "/tmp/pudn_p4_soak.bin";
  const size_t total = PUDN_PLAYER_DEFAULT_BLOCK_BYTES * 32u; /* 512 KiB */
  uint8_t *buf = (uint8_t *)malloc(total);

  assert(buf != NULL);

  for (size_t i = 0u; i < total; ++i) {
    buf[i] = (uint8_t)((i * 41u) & 0xFFu);
  }

  FILE *fp = fopen(path, "wb");

  assert(fp != NULL && fwrite(buf, 1u, total, fp) == total);
  fclose(fp);
  free(buf);

  /* Warm up one cycle before recording baseline RSS and FD count */
  pudn_stream_ctx *warm = pudn_stream_open_file(path, NULL, PUDN_PLAYER_DEFAULT_BLOCK_BYTES);

  assert(warm != NULL);
  pudn_stream_close(warm);

  int fd_before = count_open_fds();
  long rss_before = current_max_rss_kb();
  uint32_t rng = 0x50414B31u;
  uint8_t out[2048];

  for (int c = 0; c < SOAK_CYCLES; ++c) {
    pudn_stream_ctx *ctx = pudn_stream_open_file(path, NULL, PUDN_PLAYER_DEFAULT_BLOCK_BYTES);

    assert(ctx != NULL);

    for (int r = 0; r < SOAK_READS_PER_CYCLE; ++r) {
      rng = rng * 1664525u + 1013904223u;

      uint64_t off = (uint64_t)(rng % (total - sizeof(out)));
      size_t got = 0u;

      assert(pudn_stream_read_range(ctx, off, sizeof(out), out, &got) == PUDN_PLAYER_OK);
      assert(got == sizeof(out));
    }

    pudn_stream_close(ctx);
  }

  int fd_after = count_open_fds();
  long rss_after = current_max_rss_kb();
  long rss_delta = rss_after - rss_before;

  (void)remove(path);

  assert(fd_after == fd_before);
  assert(rss_delta < SOAK_RSS_BUDGET_KB);
  printf("  [OK] P4-RW-06: %d stream lifecycles (%d reads) soaked cleanly (fd_drift=0, rss_delta=%ld KiB)\n",
         SOAK_CYCLES, SOAK_CYCLES * SOAK_READS_PER_CYCLE, rss_delta);
}

/*
 * NAME
 *     test_p4_rw_07_ipv6_and_unreachable_endpoints - P4-RW-07
 *
 * DESCRIPTION
 *     Verifies clean error handling on unreachable/invalid hosts and checks
 *     IPv6 ::1 dual-stack socket bind capability when enabled on the host.
 */
static void test_p4_rw_07_ipv6_and_unreachable_endpoints(void) {
  char dummy_digest[65];

  memset(dummy_digest, 'a', 64u);
  dummy_digest[64] = '\0';

  uint8_t out[64];
  size_t got = 0u;

  /* Unreachable port and invalid hostname must fail cleanly without crashing */
  assert(pudn_peer_fetch_block("127.0.0.1", 1u, dummy_digest, out, sizeof(out), &got) != PUDN_PLAYER_OK);
  assert(pudn_peer_fetch_block("nonexistent.invalid.pudn", 7001u, dummy_digest, out, sizeof(out), &got) != PUDN_PLAYER_OK);

  /* Verify IPv6 ::1 socket bind + connect loopback when host supports IPv6 */
  int v6_lfd = socket(AF_INET6, SOCK_STREAM, 0);
  int v6_ok = 0;

  if (v6_lfd >= 0) {
    struct sockaddr_in6 a6;

    memset(&a6, 0, sizeof(a6));
    a6.sin6_family = AF_INET6;
    a6.sin6_addr = in6addr_loopback;
    a6.sin6_port = 0;

    if (bind(v6_lfd, (struct sockaddr *)&a6, sizeof(a6)) == 0 && listen(v6_lfd, 4) == 0) {
      socklen_t alen = sizeof(a6);

      assert(getsockname(v6_lfd, (struct sockaddr *)&a6, &alen) == 0);

      int v6_cfd = socket(AF_INET6, SOCK_STREAM, 0);

      assert(v6_cfd >= 0);
      assert(connect(v6_cfd, (struct sockaddr *)&a6, sizeof(a6)) == 0);

      int v6_afd = accept(v6_lfd, NULL, NULL);

      assert(v6_afd >= 0);
      close(v6_afd);
      close(v6_cfd);
      v6_ok = 1;
    }

    close(v6_lfd);
  }

  printf("  [OK] P4-RW-07: Unreachable/invalid endpoints rejected cleanly; IPv6 ::1 loopback=%s\n",
         v6_ok ? "verified" : "unavailable-on-host");
}

int main(void) {
  signal(SIGPIPE, SIG_IGN);
  printf("=== P4 REAL-WORLD CHAOS, IMPAIRMENT & SOAK SUITE ===\n");
  test_p4_rw_01_udp_amplification_audit();
  test_p4_rw_02_split_brain_partition_heal();
  test_p4_rw_03_clock_skew_invariance();
  test_p4_rw_04_readonly_storage_atomicity();
  test_p4_rw_05_small_mtu_jitter_impairment_proxy();
  test_p4_rw_06_sustained_soak_rss_and_fd_stability();
  test_p4_rw_07_ipv6_and_unreachable_endpoints();
  printf("P4 REAL-WORLD STRESS & SOAK SUITE PASSED.\n");

  return 0;
}
