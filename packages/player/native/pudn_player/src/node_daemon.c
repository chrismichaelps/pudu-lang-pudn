/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Production-grade C11 PUDN peer daemon with persistent X25519 + HKDF +
 * ChaCha20-Poly1305 AEAD sessions, adaptive LZ77 wire compression, live Peer
 * Exchange (PEX), disk-backed resume, and automatic failover on origin death.
 */
#define _POSIX_C_SOURCE 200809L
#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include "pudn_accel.h"
#include "pudn_player.h"

#define NODE_MAX_PEERS 16u
#define NODE_MAX_ACTIVE_CONNS 64u /* Bound concurrent threads against DoS (CWE-400) */
#define NODE_MAX_PATH 512u
#define NODE_DEFAULT_CAPS (PUDN_CAP_AEAD | PUDN_CAP_LZ77 | PUDN_CAP_RS_FEC | PUDN_CAP_PEX)

typedef struct {
  char host[64];
  uint16_t port;
  int connected;
  pudn_secure_conn conn;
  uint32_t blocks_served;
  uint32_t failures;
} peer_endpoint;

typedef struct {
  char data_dir[NODE_MAX_PATH];
  char blocks_dir[NODE_MAX_PATH];
  uint16_t self_port;
  int listen_fd;
  volatile sig_atomic_t running;
  pthread_mutex_t pex_lock;
  char known_peers[NODE_MAX_PEERS][96];
  uint32_t known_peer_count;
  uint32_t active_conns;
  uint32_t served_count;
} node_server_state;

typedef struct {
  node_server_state *srv;
  int cfd;
} conn_worker_args;

typedef struct {
  uint32_t index;
  char digest_hex[65];
} descriptor_block;

static volatile sig_atomic_t g_stop = 0;

static void handle_sigterm(int sig) {
  (void)sig;
  g_stop = 1;
}

static int ensure_dir(const char *path) {
  struct stat st;
  if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
    return PUDN_PLAYER_OK;
  }
  return mkdir(path, 0755) == 0 ? PUDN_PLAYER_OK : PUDN_PLAYER_ERR_IO;
}

static int sha256_hex_buf(const uint8_t *data, size_t len, char out_hex[65]) {
  return pudn_secure_sha256_hex(data, len, out_hex);
}

/* Reject any non-hex digest to prevent CWE-22 path traversal */
static int is_valid_digest_hex(const char *s, size_t len) {
  if (s == NULL || len != 64u) {
    return 0;
  }
  for (size_t i = 0u; i < 64u; ++i) {
    char c = s[i];
    int ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    if (!ok) {
      return 0;
    }
  }
  return 1;
}

static int block_path_for(const char *blocks_dir, const char digest_hex[65], char out_path[NODE_MAX_PATH]) {
  if (!is_valid_digest_hex(digest_hex, 64u)) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }
  snprintf(out_path, NODE_MAX_PATH, "%s/%.64s.blk", blocks_dir, digest_hex);
  return PUDN_PLAYER_OK;
}

static int has_verified_block_on_disk(const char *blocks_dir, const char digest_hex[65]) {
  char path[NODE_MAX_PATH];
  if (block_path_for(blocks_dir, digest_hex, path) != PUDN_PLAYER_OK) {
    return 0;
  }
  struct stat st;
  if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
    return 0;
  }
  FILE *fp = fopen(path, "rb");
  if (fp == NULL) {
    return 0;
  }
  size_t len = (size_t)st.st_size;
  uint8_t *buf = len > 0u ? (uint8_t *)malloc(len) : NULL;
  if (len > 0u && (buf == NULL || fread(buf, 1u, len, fp) != len)) {
    free(buf);
    fclose(fp);
    return 0;
  }
  fclose(fp);
  char actual[65];
  int ok = sha256_hex_buf(buf, len, actual) == PUDN_PLAYER_OK && memcmp(actual, digest_hex, 64u) == 0;
  free(buf);
  return ok;
}

static int store_verified_block(
  const char *blocks_dir,
  const char digest_hex[65],
  const uint8_t *data,
  size_t len
) {
  char actual[65];
  if (sha256_hex_buf(data, len, actual) != PUDN_PLAYER_OK || memcmp(actual, digest_hex, 64u) != 0) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }
  char path[NODE_MAX_PATH];
  char tmp_path[NODE_MAX_PATH + 32];
  if (block_path_for(blocks_dir, digest_hex, path) != PUDN_PLAYER_OK) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }
  snprintf(tmp_path, sizeof(tmp_path), "%s.tmp.%ld", path, (long)getpid());
  FILE *fp = fopen(tmp_path, "wb");
  if (fp == NULL) {
    return PUDN_PLAYER_ERR_IO;
  }
  if (len > 0u && fwrite(data, 1u, len, fp) != len) {
    fclose(fp);
    (void)remove(tmp_path);
    return PUDN_PLAYER_ERR_IO;
  }
  if (fflush(fp) != 0 || fclose(fp) != 0) {
    (void)remove(tmp_path);
    return PUDN_PLAYER_ERR_IO;
  }
  /* Atomic POSIX rename prevents torn partial blocks on sudden power loss */
  if (rename(tmp_path, path) != 0) {
    (void)remove(tmp_path);
    return PUDN_PLAYER_ERR_IO;
  }
  return PUDN_PLAYER_OK;
}

static void register_pex_peer(node_server_state *srv, const char *addr_str) {
  if (addr_str == NULL || addr_str[0] == '\0') {
    return;
  }
  pthread_mutex_lock(&srv->pex_lock);
  for (uint32_t i = 0; i < srv->known_peer_count; ++i) {
    if (strcmp(srv->known_peers[i], addr_str) == 0) {
      pthread_mutex_unlock(&srv->pex_lock);
      return;
    }
  }
  if (srv->known_peer_count < NODE_MAX_PEERS) {
    snprintf(srv->known_peers[srv->known_peer_count++], 96u, "%s", addr_str);
  }
  pthread_mutex_unlock(&srv->pex_lock);
}

/*
 * NAME
 *      serve_encrypted_peer - handle one persistent AEAD peer session
 *
 * SYNOPSIS
 *      static void *serve_encrypted_peer(void *arg);
 *
 * DESCRIPTION
 *      Performs an X25519 + HKDF-SHA256 + ChaCha20-Poly1305 handshake and
 *      serves multiple pipelined REG, PEX, HAVE, and GETB frames over the
 *      same persistent TCP socket until BYE or EOF.
 *
 * RETURN VALUE
 *      Always returns NULL after closing the peer socket.
 */
static void *serve_encrypted_peer(void *arg) {
  conn_worker_args *wa = (conn_worker_args *)arg;
  node_server_state *srv = wa->srv;
  int cfd = wa->cfd;
  free(wa);

  pudn_secure_conn sc;
  if (pudn_secure_handshake_server(cfd, NODE_DEFAULT_CAPS, &sc) != PUDN_PLAYER_OK) {
    close(cfd);
    return NULL;
  }

  uint8_t payload[PUDN_PLAYER_DEFAULT_BLOCK_BYTES + 128u];
  uint8_t blk_buf[PUDN_PLAYER_DEFAULT_BLOCK_BYTES];

  while (srv->running && !g_stop) {
    uint8_t mtype = 0u;
    size_t plen = 0u;
    if (pudn_secure_recv_frame(&sc, &mtype, payload, sizeof(payload) - 1u, &plen) != PUDN_PLAYER_OK) {
      break;
    }
    payload[plen] = '\0';

    if (mtype == PUDN_WIRE_BYE) {
      break;
    } else if (mtype == PUDN_WIRE_REG) {
      register_pex_peer(srv, (const char *)payload);
      uint8_t ack = 1u;
      (void)pudn_secure_send_frame(&sc, PUDN_WIRE_REG, &ack, 1u);
    } else if (mtype == PUDN_WIRE_PEX) {
      char csv[1024];
      size_t w = 0u;
      csv[0] = '\0';
      pthread_mutex_lock(&srv->pex_lock);
      for (uint32_t i = 0; i < srv->known_peer_count && w + 100u < sizeof(csv); ++i) {
        w += (size_t)snprintf(csv + w, sizeof(csv) - w, "%s%s", i == 0u ? "" : ",", srv->known_peers[i]);
      }
      pthread_mutex_unlock(&srv->pex_lock);
      (void)pudn_secure_send_frame(&sc, PUDN_WIRE_PEX, (const uint8_t *)csv, w);
    } else if (mtype == PUDN_WIRE_HAVE && is_valid_digest_hex((const char *)payload, plen)) {
      uint8_t flag = has_verified_block_on_disk(srv->blocks_dir, (const char *)payload) ? 1u : 0u;
      (void)pudn_secure_send_frame(&sc, PUDN_WIRE_HAVE, &flag, 1u);
    } else if (mtype == PUDN_WIRE_GETB && is_valid_digest_hex((const char *)payload, plen)) {
      char bpath[NODE_MAX_PATH];
      if (block_path_for(srv->blocks_dir, (const char *)payload, bpath) != PUDN_PLAYER_OK) {
        break;
      }
      FILE *fp = fopen(bpath, "rb");
      if (fp == NULL) {
        (void)pudn_secure_send_frame(&sc, PUDN_WIRE_BLOCK, NULL, 0u);
      } else {
        size_t rd = fread(blk_buf, 1u, sizeof(blk_buf), fp);
        fclose(fp);
        if (pudn_secure_send_frame(&sc, PUDN_WIRE_BLOCK, blk_buf, rd) == PUDN_PLAYER_OK) {
          pthread_mutex_lock(&srv->pex_lock);
          srv->served_count++;
          pthread_mutex_unlock(&srv->pex_lock);
        }
      }
    } else {
      /* Reject malformed or path-traversal commands immediately */
      break;
    }
  }
  close(cfd);
  pthread_mutex_lock(&srv->pex_lock);
  if (srv->active_conns > 0u) {
    srv->active_conns--;
  }
  pthread_mutex_unlock(&srv->pex_lock);
  return NULL;
}

static void *node_accept_loop(void *arg) {
  node_server_state *srv = (node_server_state *)arg;
  while (srv->running && !g_stop) {
    int cfd = accept(srv->listen_fd, NULL, NULL);
    if (cfd < 0) {
      break;
    }
    pthread_mutex_lock(&srv->pex_lock);
    if (srv->active_conns >= NODE_MAX_ACTIVE_CONNS) {
      pthread_mutex_unlock(&srv->pex_lock);
      close(cfd);
      continue;
    }
    srv->active_conns++;
    pthread_mutex_unlock(&srv->pex_lock);

    conn_worker_args *wa = (conn_worker_args *)malloc(sizeof(conn_worker_args));
    if (wa == NULL) {
      pthread_mutex_lock(&srv->pex_lock);
      srv->active_conns--;
      pthread_mutex_unlock(&srv->pex_lock);
      close(cfd);
      continue;
    }
    wa->srv = srv;
    wa->cfd = cfd;
    pthread_t th;
    if (pthread_create(&th, NULL, serve_encrypted_peer, wa) == 0) {
      pthread_detach(th);
    } else {
      free(wa);
      pthread_mutex_lock(&srv->pex_lock);
      srv->active_conns--;
      pthread_mutex_unlock(&srv->pex_lock);
      close(cfd);
    }
  }
  return NULL;
}

static int ensure_peer_connected(peer_endpoint *ep, uint16_t self_port) {
  if (ep->connected) {
    return PUDN_PLAYER_OK;
  }
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) {
    return PUDN_PLAYER_ERR_NET;
  }
  struct sockaddr_in addr;
  memset(&addr, 0, sizeof(addr));
  addr.sin_family = AF_INET;
  addr.sin_port = htons(ep->port);
  if (inet_pton(AF_INET, ep->host, &addr.sin_addr) != 1 ||
      connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
    close(fd);
    return PUDN_PLAYER_ERR_NET;
  }
  if (pudn_secure_handshake_client(fd, NODE_DEFAULT_CAPS, &ep->conn) != PUDN_PLAYER_OK) {
    close(fd);
    return PUDN_PLAYER_ERR_INTEGRITY;
  }
  ep->connected = 1;

  /* Register our own listening address for live Peer Exchange (PEX) */
  if (self_port > 0u) {
    char self_addr[96];
    int slen = snprintf(self_addr, sizeof(self_addr), "%s:%u", PUDN_PLAYER_LOOPBACK_HOST, (unsigned)self_port);
    uint8_t ack_type = 0u, ack_buf[8];
    size_t ack_len = 0u;
    if (pudn_secure_send_frame(&ep->conn, PUDN_WIRE_REG, (const uint8_t *)self_addr, (size_t)slen) == PUDN_PLAYER_OK) {
      (void)pudn_secure_recv_frame(&ep->conn, &ack_type, ack_buf, sizeof(ack_buf), &ack_len);
    }
  }
  return PUDN_PLAYER_OK;
}

static void disconnect_peer(peer_endpoint *ep) {
  if (ep->connected) {
    close(ep->conn.fd);
    ep->connected = 0;
  }
}

static void add_unique_peer(
  peer_endpoint peers[NODE_MAX_PEERS],
  uint32_t *peer_count,
  const char *host,
  uint16_t port,
  uint16_t self_port
) {
  if (port == 0u || port == self_port || *peer_count >= NODE_MAX_PEERS) {
    return;
  }
  for (uint32_t i = 0; i < *peer_count; ++i) {
    if (peers[i].port == port && strcmp(peers[i].host, host) == 0) {
      return;
    }
  }
  peer_endpoint *ep = &peers[(*peer_count)++];
  memset(ep, 0, sizeof(*ep));
  snprintf(ep->host, sizeof(ep->host), "%s", host);
  ep->port = port;
}

static void discover_via_pex(
  peer_endpoint peers[NODE_MAX_PEERS],
  uint32_t *peer_count,
  uint16_t self_port
) {
  uint32_t initial = *peer_count;
  for (uint32_t i = 0; i < initial; ++i) {
    if (ensure_peer_connected(&peers[i], self_port) != PUDN_PLAYER_OK) {
      continue;
    }
    if (pudn_secure_send_frame(&peers[i].conn, PUDN_WIRE_PEX, NULL, 0u) != PUDN_PLAYER_OK) {
      disconnect_peer(&peers[i]);
      continue;
    }
    uint8_t mtype = 0u;
    uint8_t csv_buf[1024];
    size_t clen = 0u;
    if (pudn_secure_recv_frame(&peers[i].conn, &mtype, csv_buf, sizeof(csv_buf) - 1u, &clen) != PUDN_PLAYER_OK) {
      disconnect_peer(&peers[i]);
      continue;
    }
    csv_buf[clen] = '\0';
    if (mtype == PUDN_WIRE_PEX && clen > 0u) {
      char *tok = strtok((char *)csv_buf, ",");
      while (tok != NULL) {
        char *colon = strchr(tok, ':');
        if (colon != NULL) {
          *colon = '\0';
          add_unique_peer(peers, peer_count, tok, (uint16_t)atoi(colon + 1), self_port);
        }
        tok = strtok(NULL, ",");
      }
    }
  }
}

static int load_descriptor_blocks(
  const char *pudn_path,
  descriptor_block **out_blocks,
  uint32_t *out_count
) {
  FILE *fp = fopen(pudn_path, "rb");
  if (fp == NULL) {
    return PUDN_PLAYER_ERR_IO;
  }
  (void)fseek(fp, 0, SEEK_END);
  long sz = ftell(fp);
  rewind(fp);
  if (sz <= 0) {
    fclose(fp);
    return PUDN_PLAYER_ERR_IO;
  }
  char *json = (char *)malloc((size_t)sz + 1u);
  if (json == NULL || fread(json, 1u, (size_t)sz, fp) != (size_t)sz) {
    free(json);
    fclose(fp);
    return PUDN_PLAYER_ERR_IO;
  }
  json[sz] = '\0';
  fclose(fp);

  const char *arr = strstr(json, "\"blocks\":[");
  if (arr == NULL) {
    free(json);
    return PUDN_PLAYER_ERR_ARG;
  }
  uint32_t cap = 64u, count = 0u;
  descriptor_block *list = (descriptor_block *)calloc(cap, sizeof(descriptor_block));
  if (list == NULL) {
    free(json);
    return PUDN_PLAYER_ERR_OOM;
  }
  const char *p = arr;
  while ((p = strstr(p, "\"digestHex\":\"")) != NULL) {
    if (count == cap) {
      cap *= 2u;
      descriptor_block *next = (descriptor_block *)realloc(list, (size_t)cap * sizeof(descriptor_block));
      if (next == NULL) {
        free(list);
        free(json);
        return PUDN_PLAYER_ERR_OOM;
      }
      list = next;
    }
    list[count].index = count;
    memcpy(list[count].digest_hex, p + 13, 64u);
    list[count].digest_hex[64] = '\0';
    ++count;
    p += 77;
  }
  free(json);
  *out_blocks = list;
  *out_count = count;
  return count > 0u ? PUDN_PLAYER_OK : PUDN_PLAYER_ERR_ARG;
}

int main(int argc, char **argv) {
  signal(SIGINT, handle_sigterm);
  signal(SIGTERM, handle_sigterm);
  signal(SIGPIPE, SIG_IGN);

  if (argc < 2) {
    fprintf(
      stderr,
      "Usage:\n"
      "  %s seed --data-dir <dir> --peer-port <port> --input <file> --out-pudn <file.pudn> [--announce]\n"
      "  %s sync --data-dir <dir> --peer-port <port> --pudn <file.pudn> --peers <h:p[,h:p]> --out <file> [--max-blocks N] [--hold-serve] [--step-ms MS]\n",
      argv[0], argv[0]
    );
    return 1;
  }

  const char *mode = argv[1];
  const char *data_dir = NULL, *input_path = NULL, *pudn_path = NULL, *peers_csv = NULL, *out_path = NULL;
  uint16_t peer_port = 7001u;
  uint32_t max_blocks = 0u;
  int announce = 0, hold_serve = 0, step_ms = 0;

  for (int i = 2; i < argc; ++i) {
    if (strcmp(argv[i], "--data-dir") == 0 && i + 1 < argc) data_dir = argv[++i];
    else if (strcmp(argv[i], "--peer-port") == 0 && i + 1 < argc) peer_port = (uint16_t)atoi(argv[++i]);
    else if (strcmp(argv[i], "--input") == 0 && i + 1 < argc) input_path = argv[++i];
    else if ((strcmp(argv[i], "--out-pudn") == 0 || strcmp(argv[i], "--pudn") == 0) && i + 1 < argc) pudn_path = argv[++i];
    else if (strcmp(argv[i], "--peers") == 0 && i + 1 < argc) peers_csv = argv[++i];
    else if (strcmp(argv[i], "--out") == 0 && i + 1 < argc) out_path = argv[++i];
    else if (strcmp(argv[i], "--max-blocks") == 0 && i + 1 < argc) max_blocks = (uint32_t)atoi(argv[++i]);
    else if (strcmp(argv[i], "--step-ms") == 0 && i + 1 < argc) step_ms = atoi(argv[++i]);
    else if (strcmp(argv[i], "--announce") == 0) announce = 1;
    else if (strcmp(argv[i], "--hold-serve") == 0) hold_serve = 1;
  }

  if (data_dir == NULL || pudn_path == NULL) {
    fprintf(stderr, "Missing required --data-dir or --pudn/--out-pudn.\n");
    return 1;
  }

  node_server_state srv;
  memset(&srv, 0, sizeof(srv));
  pthread_mutex_init(&srv.pex_lock, NULL);
  snprintf(srv.data_dir, sizeof(srv.data_dir), "%s", data_dir);
  snprintf(srv.blocks_dir, sizeof(srv.blocks_dir), "%s/blocks", data_dir);
  if (ensure_dir(srv.data_dir) != PUDN_PLAYER_OK || ensure_dir(srv.blocks_dir) != PUDN_PLAYER_OK) {
    return 1;
  }

  uint16_t bound = 0u;
  srv.listen_fd = pudn_peer_listen(peer_port, &bound);
  if (srv.listen_fd < 0) {
    return 1;
  }
  srv.self_port = bound;
  srv.running = 1;

  pthread_t accept_thread;
  if (pthread_create(&accept_thread, NULL, node_accept_loop, &srv) != 0) {
    close(srv.listen_fd);
    return 1;
  }

  if (strcmp(mode, "seed") == 0) {
    if (input_path == NULL) {
      return 1;
    }
    /* Persist all verified blocks into this node's block store before publishing descriptor */
    FILE *ifp = fopen(input_path, "rb");
    if (ifp == NULL) {
      return 1;
    }
    uint8_t buf[PUDN_PLAYER_DEFAULT_BLOCK_BYTES];
    uint32_t idx = 0u;
    size_t rd = 0u;
    while ((rd = fread(buf, 1u, sizeof(buf), ifp)) > 0u) {
      char dhex[65];
      if (sha256_hex_buf(buf, rd, dhex) != PUDN_PLAYER_OK ||
          store_verified_block(srv.blocks_dir, dhex, buf, rd) != PUDN_PLAYER_OK) {
        fclose(ifp);
        return 1;
      }
      ++idx;
    }
    fclose(ifp);

    pudn_publish_result pub;
    if (pudn_publish_path(input_path, pudn_path, PUDN_PLAYER_DEFAULT_BLOCK_BYTES, &pub) != PUDN_PLAYER_OK) {
      return 1;
    }

    if (announce) {
      (void)pudn_lan_announce(0u, pub.object_id, bound, 0u);
    }
    printf("[NODE:%u] SEEDING %u blocks (AEAD+X25519+PEX+LZ77) | object=%s\n",
           (unsigned)bound, idx, pub.object_id);
    fflush(stdout);

    while (!g_stop) {
      usleep(100000);
    }
    srv.running = 0;
    shutdown(srv.listen_fd, SHUT_RDWR);
    close(srv.listen_fd);
    pthread_join(accept_thread, NULL);
    printf("[NODE:%u] Stopped after serving %u encrypted block requests.\n", (unsigned)bound, srv.served_count);
    return 0;
  }

  if (strcmp(mode, "sync") == 0) {
    descriptor_block *blocks = NULL;
    uint32_t block_count = 0u;
    if (load_descriptor_blocks(pudn_path, &blocks, &block_count) != PUDN_PLAYER_OK) {
      return 1;
    }
    peer_endpoint peers[NODE_MAX_PEERS];
    uint32_t peer_count = 0u;
    if (peers_csv != NULL) {
      char copy[1024];
      snprintf(copy, sizeof(copy), "%s", peers_csv);
      char *tok = strtok(copy, ",");
      while (tok != NULL) {
        char *colon = strchr(tok, ':');
        if (colon != NULL) {
          *colon = '\0';
          add_unique_peer(peers, &peer_count, tok, (uint16_t)atoi(colon + 1), bound);
        }
        tok = strtok(NULL, ",");
      }
    }
    if (peer_count == 0u) {
      free(blocks);
      return 1;
    }

    uint32_t before_pex = peer_count;
    discover_via_pex(peers, &peer_count, bound);
    if (peer_count > before_pex) {
      printf("[NODE:%u] PEX DISCOVERED %u additional peer(s) automatically!\n",
             (unsigned)bound, peer_count - before_pex);
      fflush(stdout);
    }

    uint32_t target = (max_blocks > 0u && max_blocks < block_count) ? max_blocks : block_count;
    uint32_t resumed = 0u, downloaded = 0u, failovers = 0u;
    uint8_t buf[PUDN_PLAYER_DEFAULT_BLOCK_BYTES];

    for (uint32_t i = 0; i < target && !g_stop; ++i) {
      if (has_verified_block_on_disk(srv.blocks_dir, blocks[i].digest_hex)) {
        ++resumed;
        continue;
      }
      int fetched = 0;
      for (uint32_t attempt = 0; attempt < peer_count; ++attempt) {
        uint32_t pidx = (i + attempt) % peer_count;
        if (ensure_peer_connected(&peers[pidx], bound) != PUDN_PLAYER_OK) {
          peers[pidx].failures++;
          ++failovers;
          continue;
        }
        if (pudn_secure_send_frame(&peers[pidx].conn, PUDN_WIRE_GETB, (const uint8_t *)blocks[i].digest_hex, 64u) != PUDN_PLAYER_OK) {
          disconnect_peer(&peers[pidx]);
          peers[pidx].failures++;
          ++failovers;
          continue;
        }
        uint8_t mtype = 0u;
        size_t got = 0u;
        int32_t r_rc = pudn_secure_recv_frame(&peers[pidx].conn, &mtype, buf, sizeof(buf), &got);
        if (r_rc == PUDN_PLAYER_OK && mtype == PUDN_WIRE_BLOCK && got > 0u) {
          if (store_verified_block(srv.blocks_dir, blocks[i].digest_hex, buf, got) == PUDN_PLAYER_OK) {
            peers[pidx].blocks_served++;
            ++downloaded;
            fetched = 1;
            break;
          }
          disconnect_peer(&peers[pidx]);
          peers[pidx].failures++;
          ++failovers;
        } else if (r_rc == PUDN_PLAYER_OK && mtype == PUDN_WIRE_BLOCK && got == 0u) {
          /* Peer is healthy but does not hold this block yet; try next peer */
          continue;
        } else {
          disconnect_peer(&peers[pidx]);
          peers[pidx].failures++;
          ++failovers;
        }
      }
      if (!fetched) {
        fprintf(stderr, "[NODE:%u] Failed fetching block %u from any peer.\n", (unsigned)bound, i);
        free(blocks);
        return 1;
      }
      if (step_ms > 0) {
        usleep((useconds_t)step_ms * 1000u);
      }
    }

    printf("[NODE:%u] ENCRYPTED SYNC DONE: %u/%u (resumed=%u, fetched=%u, failovers=%u)",
           (unsigned)bound, target, block_count, resumed, downloaded, failovers);
    for (uint32_t p = 0; p < peer_count; ++p) {
      printf(" | %s:%u=%u", peers[p].host, (unsigned)peers[p].port, peers[p].blocks_served);
      disconnect_peer(&peers[p]);
    }
    printf("\n");
    fflush(stdout);

    if (target == block_count && out_path != NULL) {
      FILE *ofp = fopen(out_path, "wb");
      if (ofp == NULL) {
        free(blocks);
        return 1;
      }
      for (uint32_t i = 0; i < block_count; ++i) {
        char bpath[NODE_MAX_PATH];
        block_path_for(srv.blocks_dir, blocks[i].digest_hex, bpath);
        FILE *bfp = fopen(bpath, "rb");
        if (bfp == NULL) {
          fclose(ofp);
          free(blocks);
          return 1;
        }
        size_t rd = fread(buf, 1u, sizeof(buf), bfp);
        fclose(bfp);
        (void)fwrite(buf, 1u, rd, ofp);
      }
      fclose(ofp);
      printf("[NODE:%u] RECONSTRUCTED verified output: %s\n", (unsigned)bound, out_path);
      fflush(stdout);
    }

    if (hold_serve) {
      while (!g_stop) {
        usleep(100000);
      }
    }
    srv.running = 0;
    shutdown(srv.listen_fd, SHUT_RDWR);
    close(srv.listen_fd);
    pthread_join(accept_thread, NULL);
    free(blocks);
    return 0;
  }

  return 1;
}
