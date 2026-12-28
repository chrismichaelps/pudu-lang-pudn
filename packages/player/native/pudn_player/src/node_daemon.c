/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Standalone C11 PUDN peer daemon supporting independent storage directories,
 * partial-block serving, multi-source block retrieval, resume-from-disk,
 * failover when the origin publisher disconnects, and LAN multicast announce.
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

#define NODE_CMD_HAVE "HAVE"
#define NODE_CMD_GETB "GETB"
#define NODE_REQ_BYTES 68u /* 4-byte command + 64-byte lowercase hex digest */
#define NODE_MAX_PEERS 16u
#define NODE_MAX_PATH 512u
#define NODE_BACKLOG 32

typedef struct {
  char host[64];
  uint16_t port;
  uint32_t blocks_served;
  uint32_t failures;
} peer_endpoint;

typedef struct {
  char data_dir[NODE_MAX_PATH];
  char blocks_dir[NODE_MAX_PATH];
  int listen_fd;
  volatile sig_atomic_t running;
  uint32_t served_count;
} node_server_state;

typedef struct {
  uint32_t index;
  uint64_t offset;
  uint64_t length;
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

static int send_exact(int fd, const uint8_t *buf, size_t len) {
  size_t off = 0u;
  while (off < len) {
    ssize_t n = send(fd, buf + off, len - off, 0);
    if (n <= 0) {
      return PUDN_PLAYER_ERR_NET;
    }
    off += (size_t)n;
  }
  return PUDN_PLAYER_OK;
}

static int recv_exact(int fd, uint8_t *buf, size_t len) {
  size_t off = 0u;
  while (off < len) {
    ssize_t n = recv(fd, buf + off, len - off, 0);
    if (n <= 0) {
      return PUDN_PLAYER_ERR_NET;
    }
    off += (size_t)n;
  }
  return PUDN_PLAYER_OK;
}

static int sha256_hex_buf(const uint8_t *data, size_t len, char out_hex[65]) {
  static const char HEX[17] = "0123456789abcdef";
  uint8_t *sa = (uint8_t *)(uintptr_t)pudn_accel_stage_a((int32_t)len);
  if (len > 0u && sa == NULL) {
    return PUDN_PLAYER_ERR_OOM;
  }
  if (len > 0u) {
    memcpy(sa, data, len);
  }
  if (pudn_accel_sha256_stage_a((int32_t)len) != PUDN_RC_OK) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }
  for (int i = 0; i < 32; ++i) {
    int32_t b = pudn_accel_output_byte(i);
    if (b < 0) {
      return PUDN_PLAYER_ERR_INTEGRITY;
    }
    out_hex[i * 2] = HEX[(b >> 4) & 0x0F];
    out_hex[i * 2 + 1] = HEX[b & 0x0F];
  }
  out_hex[64] = '\0';
  return PUDN_PLAYER_OK;
}

static void block_path_for(const char *blocks_dir, const char digest_hex[65], char out_path[NODE_MAX_PATH]) {
  snprintf(out_path, NODE_MAX_PATH, "%s/%.64s.blk", blocks_dir, digest_hex);
}

static int has_verified_block_on_disk(const char *blocks_dir, const char digest_hex[65], size_t expected_len) {
  char path[NODE_MAX_PATH];
  block_path_for(blocks_dir, digest_hex, path);
  struct stat st;
  if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
    return 0;
  }
  if (expected_len > 0u && (size_t)st.st_size != expected_len) {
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
  block_path_for(blocks_dir, digest_hex, path);
  FILE *fp = fopen(path, "wb");
  if (fp == NULL) {
    return PUDN_PLAYER_ERR_IO;
  }
  if (len > 0u && fwrite(data, 1u, len, fp) != len) {
    fclose(fp);
    return PUDN_PLAYER_ERR_IO;
  }
  fclose(fp);
  return PUDN_PLAYER_OK;
}

/*
 * NAME
 *      node_server_loop - accept TCP peer requests and serve verified blocks
 *
 * SYNOPSIS
 *      static void *node_server_loop(void *arg);
 *
 * DESCRIPTION
 *      Serves HAVE and GETB binary frames against blocks persisted in
 *      state->blocks_dir so a node can immediately act as a partial provider
 *      while still syncing remaining blocks from other peers.
 *
 * RETURN VALUE
 *      Always returns NULL upon shutdown.
 */
static void *node_server_loop(void *arg) {
  node_server_state *st = (node_server_state *)arg;
  while (st->running && !g_stop) {
    int cfd = accept(st->listen_fd, NULL, NULL);
    if (cfd < 0) {
      break;
    }
    uint8_t req[NODE_REQ_BYTES];
    if (recv_exact(cfd, req, sizeof(req)) != PUDN_PLAYER_OK) {
      close(cfd);
      continue;
    }
    char digest[65];
    memcpy(digest, req + 4, 64u);
    digest[64] = '\0';

    if (memcmp(req, NODE_CMD_HAVE, 4u) == 0) {
      uint8_t flag = has_verified_block_on_disk(st->blocks_dir, digest, 0u) ? 1u : 0u;
      (void)send_exact(cfd, &flag, 1u);
    } else if (memcmp(req, NODE_CMD_GETB, 4u) == 0) {
      char bpath[NODE_MAX_PATH];
      block_path_for(st->blocks_dir, digest, bpath);
      FILE *fp = fopen(bpath, "rb");
      if (fp == NULL) {
        uint8_t z[4] = {0u, 0u, 0u, 0u};
        (void)send_exact(cfd, z, 4u);
      } else {
        (void)fseek(fp, 0, SEEK_END);
        long sz = ftell(fp);
        rewind(fp);
        if (sz > 0 && sz <= (long)PUDN_PLAYER_DEFAULT_BLOCK_BYTES * 4) {
          uint8_t *buf = (uint8_t *)malloc((size_t)sz);
          if (buf != NULL && fread(buf, 1u, (size_t)sz, fp) == (size_t)sz) {
            uint32_t nlen = htonl((uint32_t)sz);
            (void)send_exact(cfd, (const uint8_t *)&nlen, 4u);
            (void)send_exact(cfd, buf, (size_t)sz);
            st->served_count++;
          }
          free(buf);
        }
        fclose(fp);
      }
    }
    close(cfd);
  }
  return NULL;
}

static int remote_fetch_verified_block(
  const peer_endpoint *ep,
  const char digest_hex[65],
  uint8_t *out_buf,
  size_t max_len,
  size_t *out_len
) {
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

  uint8_t req[NODE_REQ_BYTES];
  memcpy(req, NODE_CMD_GETB, 4u);
  memcpy(req + 4, digest_hex, 64u);
  if (send_exact(fd, req, sizeof(req)) != PUDN_PLAYER_OK) {
    close(fd);
    return PUDN_PLAYER_ERR_NET;
  }
  uint32_t nlen = 0u;
  if (recv_exact(fd, (uint8_t *)&nlen, 4u) != PUDN_PLAYER_OK) {
    close(fd);
    return PUDN_PLAYER_ERR_NET;
  }
  uint32_t blen = ntohl(nlen);
  if (blen == 0u || blen > max_len || recv_exact(fd, out_buf, blen) != PUDN_PLAYER_OK) {
    close(fd);
    return PUDN_PLAYER_ERR_NET;
  }
  close(fd);

  char actual[65];
  if (sha256_hex_buf(out_buf, blen, actual) != PUDN_PLAYER_OK || memcmp(actual, digest_hex, 64u) != 0) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }
  *out_len = blen;
  return PUDN_PLAYER_OK;
}

/* Parse the blocks[] entries from a .pudn JSON descriptor file */
static int load_descriptor_blocks(
  const char *pudn_path,
  descriptor_block **out_blocks,
  uint32_t *out_count,
  char out_obj_id[160]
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

  out_obj_id[0] = '\0';
  const char *oid = strstr(json, "\"objectId\":\"");
  if (oid != NULL) {
    oid += 12;
    const char *end = strchr(oid, '"');
    if (end != NULL && (size_t)(end - oid) < 160u) {
      memcpy(out_obj_id, oid, (size_t)(end - oid));
      out_obj_id[end - oid] = '\0';
    }
  }

  const char *arr = strstr(json, "\"blocks\":[");
  if (arr == NULL) {
    free(json);
    return PUDN_PLAYER_ERR_ARG;
  }
  uint32_t cap = 64u;
  uint32_t count = 0u;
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
    descriptor_block *b = &list[count];
    b->index = count;
    memcpy(b->digest_hex, p + 13, 64u);
    b->digest_hex[64] = '\0';
    b->offset = (uint64_t)count * PUDN_PLAYER_DEFAULT_BLOCK_BYTES;
    b->length = 0u;
    ++count;
    p += 77;
  }
  free(json);
  *out_blocks = list;
  *out_count = count;
  return count > 0u ? PUDN_PLAYER_OK : PUDN_PLAYER_ERR_ARG;
}

static uint32_t parse_peer_list(const char *csv, peer_endpoint out[NODE_MAX_PEERS]) {
  if (csv == NULL || csv[0] == '\0') {
    return 0u;
  }
  uint32_t count = 0u;
  char copy[1024];
  snprintf(copy, sizeof(copy), "%s", csv);
  char *tok = strtok(copy, ",");
  while (tok != NULL && count < NODE_MAX_PEERS) {
    char *colon = strchr(tok, ':');
    if (colon != NULL) {
      *colon = '\0';
      memset(&out[count], 0, sizeof(out[count]));
      snprintf(out[count].host, sizeof(out[count].host), "%s", tok);
      out[count].port = (uint16_t)atoi(colon + 1);
      if (out[count].port > 0u) {
        ++count;
      }
    }
    tok = strtok(NULL, ",");
  }
  return count;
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
      "  %s sync --data-dir <dir> --peer-port <port> --pudn <file.pudn> --peers <h:p,h:p> --out <file> [--max-blocks N] [--hold-serve] [--step-ms MS]\n",
      argv[0], argv[0]
    );
    return 1;
  }

  const char *mode = argv[1];
  const char *data_dir = NULL;
  const char *input_path = NULL;
  const char *pudn_path = NULL;
  const char *peers_csv = NULL;
  const char *out_path = NULL;
  uint16_t peer_port = 7001u;
  uint32_t max_blocks = 0u;
  int announce = 0;
  int hold_serve = 0;
  int step_ms = 0;

  for (int i = 2; i < argc; ++i) {
    if (strcmp(argv[i], "--data-dir") == 0 && i + 1 < argc) {
      data_dir = argv[++i];
    } else if (strcmp(argv[i], "--peer-port") == 0 && i + 1 < argc) {
      peer_port = (uint16_t)atoi(argv[++i]);
    } else if (strcmp(argv[i], "--input") == 0 && i + 1 < argc) {
      input_path = argv[++i];
    } else if ((strcmp(argv[i], "--out-pudn") == 0 || strcmp(argv[i], "--pudn") == 0) && i + 1 < argc) {
      pudn_path = argv[++i];
    } else if (strcmp(argv[i], "--peers") == 0 && i + 1 < argc) {
      peers_csv = argv[++i];
    } else if (strcmp(argv[i], "--out") == 0 && i + 1 < argc) {
      out_path = argv[++i];
    } else if (strcmp(argv[i], "--max-blocks") == 0 && i + 1 < argc) {
      max_blocks = (uint32_t)atoi(argv[++i]);
    } else if (strcmp(argv[i], "--step-ms") == 0 && i + 1 < argc) {
      step_ms = atoi(argv[++i]);
    } else if (strcmp(argv[i], "--announce") == 0) {
      announce = 1;
    } else if (strcmp(argv[i], "--hold-serve") == 0) {
      hold_serve = 1;
    }
  }

  if (data_dir == NULL || pudn_path == NULL) {
    fprintf(stderr, "Missing required --data-dir or --pudn/--out-pudn argument.\n");
    return 1;
  }

  node_server_state srv;
  memset(&srv, 0, sizeof(srv));
  snprintf(srv.data_dir, sizeof(srv.data_dir), "%s", data_dir);
  snprintf(srv.blocks_dir, sizeof(srv.blocks_dir), "%s/blocks", data_dir);
  if (ensure_dir(srv.data_dir) != PUDN_PLAYER_OK || ensure_dir(srv.blocks_dir) != PUDN_PLAYER_OK) {
    fprintf(stderr, "Failed creating node storage directory: %s\n", srv.blocks_dir);
    return 1;
  }

  uint16_t bound = 0u;
  srv.listen_fd = pudn_peer_listen(peer_port, &bound);
  if (srv.listen_fd < 0) {
    fprintf(stderr, "Failed binding peer TCP port %u\n", (unsigned)peer_port);
    return 1;
  }
  srv.running = 1;

  pthread_t srv_thread;
  if (pthread_create(&srv_thread, NULL, node_server_loop, &srv) != 0) {
    close(srv.listen_fd);
    return 1;
  }

  if (strcmp(mode, "seed") == 0) {
    if (input_path == NULL) {
      fprintf(stderr, "seed mode requires --input <file>\n");
      return 1;
    }
    pudn_publish_result pub;
    if (pudn_publish_path(input_path, pudn_path, PUDN_PLAYER_DEFAULT_BLOCK_BYTES, &pub) != PUDN_PLAYER_OK) {
      fprintf(stderr, "Failed publishing %s\n", input_path);
      return 1;
    }
    /* Persist all verified blocks into this node's block store */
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

    if (announce) {
      (void)pudn_lan_announce(0u, pub.object_id, bound, 0u);
    }
    printf("[NODE:%u] SEEDING %u blocks (%llu bytes) | object=%s\n",
           (unsigned)bound, idx, (unsigned long long)pub.total_bytes, pub.object_id);
    fflush(stdout);

    while (!g_stop) {
      usleep(100000);
    }
    srv.running = 0;
    shutdown(srv.listen_fd, SHUT_RDWR);
    close(srv.listen_fd);
    pthread_join(srv_thread, NULL);
    printf("[NODE:%u] Stopped after serving %u block requests.\n", (unsigned)bound, srv.served_count);
    return 0;
  }

  if (strcmp(mode, "sync") == 0) {
    descriptor_block *blocks = NULL;
    uint32_t block_count = 0u;
    char obj_id[160];
    if (load_descriptor_blocks(pudn_path, &blocks, &block_count, obj_id) != PUDN_PLAYER_OK) {
      fprintf(stderr, "Failed reading descriptor: %s\n", pudn_path);
      return 1;
    }
    peer_endpoint peers[NODE_MAX_PEERS];
    uint32_t peer_count = parse_peer_list(peers_csv, peers);
    if (peer_count == 0u) {
      fprintf(stderr, "sync mode requires at least one --peers host:port\n");
      free(blocks);
      return 1;
    }

    uint32_t target = (max_blocks > 0u && max_blocks < block_count) ? max_blocks : block_count;
    uint32_t resumed = 0u;
    uint32_t downloaded = 0u;
    uint32_t failovers = 0u;
    uint8_t buf[PUDN_PLAYER_DEFAULT_BLOCK_BYTES];

    for (uint32_t i = 0; i < target && !g_stop; ++i) {
      if (has_verified_block_on_disk(srv.blocks_dir, blocks[i].digest_hex, 0u)) {
        ++resumed;
        continue;
      }
      int fetched = 0;
      for (uint32_t attempt = 0; attempt < peer_count; ++attempt) {
        uint32_t pidx = (i + attempt) % peer_count;
        size_t got = 0u;
        if (remote_fetch_verified_block(&peers[pidx], blocks[i].digest_hex, buf, sizeof(buf), &got) == PUDN_PLAYER_OK &&
            store_verified_block(srv.blocks_dir, blocks[i].digest_hex, buf, got) == PUDN_PLAYER_OK) {
          peers[pidx].blocks_served++;
          ++downloaded;
          fetched = 1;
          break;
        }
        peers[pidx].failures++;
        ++failovers;
      }
      if (!fetched) {
        fprintf(stderr, "[NODE:%u] Unable to fetch block %u from any peer!\n", (unsigned)bound, i);
        free(blocks);
        return 1;
      }
      if (step_ms > 0) {
        usleep((useconds_t)step_ms * 1000u);
      }
    }

    printf("[NODE:%u] SYNC DONE: target=%u/%u (resumed=%u, fetched=%u, failovers=%u)",
           (unsigned)bound, target, block_count, resumed, downloaded, failovers);
    for (uint32_t p = 0; p < peer_count; ++p) {
      printf(" | from %s:%u=%u", peers[p].host, (unsigned)peers[p].port, peers[p].blocks_served);
    }
    printf("\n");
    fflush(stdout);

    if (target == block_count && out_path != NULL) {
      FILE *ofp = fopen(out_path, "wb");
      if (ofp == NULL) {
        fprintf(stderr, "Failed writing reconstructed output: %s\n", out_path);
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
    pthread_join(srv_thread, NULL);
    free(blocks);
    return 0;
  }

  fprintf(stderr, "Unknown mode: %s\n", mode);
  return 1;
}
