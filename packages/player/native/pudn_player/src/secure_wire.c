/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 */
#define _POSIX_C_SOURCE 200809L
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include "pudn_accel.h"
#include "pudn_net.h"
#include "pudn_player.h"

#define SECURE_MAGIC "PSW2"
#define SECURE_OPEN_BYTES 40u  /* 4B magic + 4B caps_be + 32B X25519 pubkey */
#define SECURE_PROOF_BYTES 32u /* HMAC-SHA256 over all bytes sent so far */
#define SECURE_HELLO_BYTES (SECURE_OPEN_BYTES + SECURE_PROOF_BYTES)
#define SECURE_LINK_LABEL "PUDN-LINK-V1|"
#define SECURE_HMAC_BLOCK 64u
#define SECURE_HMAC_MAX_BYTES 192u
#define SECURE_HDR_BYTES 10u   /* 4B ct_len + 1B type + 1B flags + 4B plain_len */
#define SECURE_FLAG_LZ77 0x01u
#define SECURE_LZ_MIN_BYTES 128u
#define SECURE_LZ_ENTROPY_THRESHOLD 650
#define SECURE_IO_TIMEOUT_SEC 3 /* Slowloris & orbital blackout guard */
#define SECURE_HANDSHAKE_WAIT_MS 10000u

/* Serialize staging-arena calls inside libpudn_accel across concurrent peer threads */
static pthread_mutex_t g_accel_lock = PTHREAD_MUTEX_INITIALIZER;

static void secure_wipe(void *ptr, size_t len) {
  volatile uint8_t *p = (volatile uint8_t *)ptr;

  while (len-- > 0u) {
    *p++ = 0u;
  }
}

/*
 * NAME
 *      pudn_secure_sha256_hex - thread-safe SHA-256 hex digest using libpudn_accel
 *
 * SYNOPSIS
 *      int32_t pudn_secure_sha256_hex(const uint8_t *data, size_t len,
 *                                     char out_hex[65]);
 *
 * DESCRIPTION
 *      Hashes caller memory through the reentrant libpudn_accel kernel, so
 *      peer workers, HTTP readers, and the publisher never wait on each other.
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK on success, or an error code on failure.
 */
int32_t pudn_secure_sha256_hex(const uint8_t *data, size_t len, char out_hex[65]) {
  static const char HEX[17] = "0123456789abcdef";

  if (out_hex == NULL || (data == NULL && len > 0u)) {
    return PUDN_PLAYER_ERR_ARG;
  }

  uint8_t digest[32];

  if (pudn_accel_sha256_raw(digest, data, len) != PUDN_RC_OK) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }

  for (int i = 0; i < 32; ++i) {
    out_hex[i * 2] = HEX[digest[i] >> 4];
    out_hex[i * 2 + 1] = HEX[digest[i] & 0x0Fu];
  }

  out_hex[64] = '\0';

  return PUDN_PLAYER_OK;
}

/*
 * NAME
 *      pudn_secure_merkle_root_hex - thread-safe batch Merkle root computation
 *
 * SYNOPSIS
 *      int32_t pudn_secure_merkle_root_hex(const char *leaf_hex_concat,
 *                                          uint32_t leaf_count,
 *                                          char out_hex[65]);
 *
 * DESCRIPTION
 *      Serializes libpudn_accel staging access under g_accel_lock to reduce
 *      leaf_count concatenated 64-byte lowercase hex block digests into the
 *      domain-separated canonical SHA-256 Merkle root hex string.
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK on success, or an error code on failure.
 */
int32_t pudn_secure_merkle_root_hex(const char *leaf_hex_concat, uint32_t leaf_count, char out_hex[65]) {
  static const char HEX[17] = "0123456789abcdef";

  if (leaf_hex_concat == NULL || out_hex == NULL || leaf_count == 0u ||
      leaf_count > (PUDN_ACCEL_MAX_STAGE_BYTES / 64u)) {
    return PUDN_PLAYER_ERR_ARG;
  }

  size_t byte_len = (size_t)leaf_count * 64u;

  pthread_mutex_lock(&g_accel_lock);

  uint8_t *sa = (uint8_t *)(uintptr_t)pudn_accel_stage_a((int32_t)byte_len);

  if (sa == NULL) {
    pthread_mutex_unlock(&g_accel_lock);

    return PUDN_PLAYER_ERR_OOM;
  }

  memcpy(sa, leaf_hex_concat, byte_len);

  int32_t rc = pudn_accel_merkle_root_batch((int32_t)leaf_count);

  if (rc != PUDN_RC_OK) {
    pthread_mutex_unlock(&g_accel_lock);

    return PUDN_PLAYER_ERR_INTEGRITY;
  }

  for (int i = 0; i < 32; ++i) {
    int32_t b = pudn_accel_output_byte(i);

    if (b < 0) {
      pthread_mutex_unlock(&g_accel_lock);

      return PUDN_PLAYER_ERR_INTEGRITY;
    }

    out_hex[i * 2] = HEX[(b >> 4) & 0x0F];
    out_hex[i * 2 + 1] = HEX[b & 0x0F];
  }

  pthread_mutex_unlock(&g_accel_lock);
  out_hex[64] = '\0';

  return PUDN_PLAYER_OK;
}

static int read_os_random(uint8_t *out, size_t len) {
  int fd = open("/dev/urandom", O_RDONLY);

  if (fd < 0) {
    return PUDN_PLAYER_ERR_IO;
  }

  size_t got = 0u;

  while (got < len) {
    ssize_t n = read(fd, out + got, len - got);

    if (n <= 0) {
      close(fd);

      return PUDN_PLAYER_ERR_IO;
    }

    got += (size_t)n;
  }

  close(fd);

  return PUDN_PLAYER_OK;
}

/* Works on the stack alone, so handshakes never queue behind each other */
static int32_t hmac_sha256(uint8_t out[32], const uint8_t key[32], const uint8_t *msg, size_t len) {
  uint8_t inner[SECURE_HMAC_BLOCK + SECURE_HMAC_MAX_BYTES];
  uint8_t outer[SECURE_HMAC_BLOCK + 32u];

  if (len > SECURE_HMAC_MAX_BYTES) {
    return PUDN_PLAYER_ERR_ARG;
  }

  memset(inner, 0x36, SECURE_HMAC_BLOCK);
  memset(outer, 0x5c, SECURE_HMAC_BLOCK);

  for (size_t i = 0u; i < 32u; ++i) {
    inner[i] ^= key[i];
    outer[i] ^= key[i];
  }

  memcpy(inner + SECURE_HMAC_BLOCK, msg, len);

  int32_t rc = pudn_accel_sha256_raw(outer + SECURE_HMAC_BLOCK, inner, SECURE_HMAC_BLOCK + len);

  if (rc == PUDN_RC_OK) {
    rc = pudn_accel_sha256_raw(out, outer, sizeof(outer));
  }

  secure_wipe(inner, sizeof(inner));
  secure_wipe(outer, sizeof(outer));

  return rc == PUDN_RC_OK ? PUDN_PLAYER_OK : PUDN_PLAYER_ERR_INTEGRITY;
}

static int is_same_proof(const uint8_t a[32], const uint8_t b[32]) {
  uint8_t diff = 0u;

  for (size_t i = 0u; i < 32u; ++i) {
    diff |= (uint8_t)(a[i] ^ b[i]);
  }

  return diff == 0u;
}

/* The secret only holders of the link can compute */
static int32_t link_key(const char *root_hex, uint8_t out[32]) {
  uint8_t text[sizeof(SECURE_LINK_LABEL) - 1u + 64u];

  if (root_hex == NULL || strlen(root_hex) != 64u) {
    return PUDN_PLAYER_ERR_ARG;
  }

  memcpy(text, SECURE_LINK_LABEL, sizeof(SECURE_LINK_LABEL) - 1u);
  memcpy(text + sizeof(SECURE_LINK_LABEL) - 1u, root_hex, 64u);

  return pudn_accel_sha256_raw(out, text, sizeof(text)) == PUDN_RC_OK ? PUDN_PLAYER_OK : PUDN_PLAYER_ERR_INTEGRITY;
}

/* Everything both ends saw, in wire order: client hello, then server hello */
typedef struct {
  uint8_t bytes[2u * SECURE_HELLO_BYTES];
} transcript;

/* One keyed digest per purpose; the role keeps them from standing in for each other */
static int32_t prove(const uint8_t key[32], const char role[8], const transcript *t, size_t len, uint8_t out[32]) {
  uint8_t msg[SECURE_HMAC_MAX_BYTES];

  memcpy(msg, role, 8u);
  memcpy(msg + 8, t->bytes, len);

  return hmac_sha256(out, key, msg, 8u + len);
}

static int32_t check_proof(const uint8_t key[32], const char role[8], const transcript *t, size_t at) {
  uint8_t want[32];
  int32_t rc = prove(key, role, t, at, want);

  return rc != PUDN_PLAYER_OK ? rc : is_same_proof(want, t->bytes + at) ? PUDN_PLAYER_OK : PUDN_PLAYER_ERR_INTEGRITY;
}

/* Which of our objects the caller holds a link to, and its key */
static int32_t find_link(const transcript *t, pudn_root_source roots, void *user, char root[65], uint8_t key[32]) {
  for (uint32_t i = 0u; roots(user, i, root); ++i) {
    if (link_key(root, key) == PUDN_PLAYER_OK && check_proof(key, "client..", t, SECURE_OPEN_BYTES) == PUDN_PLAYER_OK) {
      return PUDN_PLAYER_OK;
    }
  }

  return PUDN_PLAYER_ERR_INTEGRITY;
}

static int32_t write_hello(transcript *t, size_t at, uint32_t caps, const uint8_t pk[32], const uint8_t key[32], const char role[8]) {
  uint32_t caps_be = htonl(caps);

  memcpy(t->bytes + at, SECURE_MAGIC, 4u);
  memcpy(t->bytes + at + 4u, &caps_be, 4u);
  memcpy(t->bytes + at + 8u, pk, 32u);

  return prove(key, role, t, at + SECURE_OPEN_BYTES, t->bytes + at + SECURE_OPEN_BYTES);
}

/* Trade hellos; the server answers only a caller that proved it has a link */
static int32_t trade_hellos(int fd, uint32_t caps, const uint8_t pk[32], const char *root_hex, pudn_root_source roots, void *user,
                            transcript *t, char proven[65], uint8_t key[32]) {
  uint8_t *client = t->bytes, *server = t->bytes + SECURE_HELLO_BYTES;
  int32_t rc;

  if (root_hex != NULL) {
    rc = link_key(root_hex, key);

    if (rc == PUDN_PLAYER_OK) {
      memcpy(proven, root_hex, 64u);
      rc = write_hello(t, 0u, caps, pk, key, "client..");
    }

    if (rc == PUDN_PLAYER_OK && (pudn_net_send_all(fd, client, SECURE_HELLO_BYTES) != PUDN_PLAYER_OK ||
                                 pudn_net_recv_all(fd, server, SECURE_HELLO_BYTES) != PUDN_PLAYER_OK)) {
      rc = PUDN_PLAYER_ERR_NET;
    }

    if (rc == PUDN_PLAYER_OK) {
      rc = memcmp(server, SECURE_MAGIC, 4u) != 0 ? PUDN_PLAYER_ERR_INTEGRITY
                                                 : check_proof(key, "server..", t, SECURE_HELLO_BYTES + SECURE_OPEN_BYTES);
    }

    return rc;
  }

  if (pudn_net_recv_all(fd, client, SECURE_HELLO_BYTES) != PUDN_PLAYER_OK) {
    return PUDN_PLAYER_ERR_NET;
  }

  rc = memcmp(client, SECURE_MAGIC, 4u) != 0 ? PUDN_PLAYER_ERR_INTEGRITY : find_link(t, roots, user, proven, key);

  if (rc == PUDN_PLAYER_OK) {
    rc = write_hello(t, SECURE_HELLO_BYTES, caps, pk, key, "server..");
  }

  if (rc == PUDN_PLAYER_OK && pudn_net_send_all(fd, server, SECURE_HELLO_BYTES) != PUDN_PLAYER_OK) {
    rc = PUDN_PLAYER_ERR_NET;
  }

  return rc;
}

static int32_t shared_secret(uint8_t out[32], const uint8_t sk[32], const uint8_t peer_pk[32]) {
  uint8_t acc = 0u;

  if (pudn_accel_x25519_raw(out, sk, peer_pk) != PUDN_RC_OK) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }

  /* RFC 7748 Section 6.1: reject all-zero shared secrets from low-order points */
  for (int i = 0; i < 32; ++i) {
    acc |= out[i];
  }

  return acc != 0u ? PUDN_PLAYER_OK : PUDN_PLAYER_ERR_INTEGRITY;
}

/* HKDF-SHA256 with one block of output; salt holds the link and both hellos */
static int32_t derive_key(const uint8_t salt[32], const uint8_t shared[32], const char *label, uint8_t out[32]) {
  uint8_t prk[32], info[32];
  size_t len = strlen(label);

  memcpy(info, label, len);
  info[len] = 1u;

  int32_t rc = hmac_sha256(prk, salt, shared, 32u);

  if (rc == PUDN_PLAYER_OK) {
    rc = hmac_sha256(out, prk, info, len + 1u);
  }

  secure_wipe(prk, sizeof(prk));

  return rc;
}

/* root_hex is set on the calling side, roots on the answering side */
static int32_t exchange_keys(int fd, uint32_t local_caps, const char *root_hex, pudn_root_source roots, void *user, pudn_secure_conn *out) {
  int is_client = root_hex != NULL;
  uint8_t sk[32], pk[32], key[32], shared[32], salt[32], c2s[32], s2c[32];
  char proven[65] = { 0 };
  transcript t;
  uint32_t peer_caps_be = 0u;

  if (fd < 0 || out == NULL || (!is_client && roots == NULL)) {
    return PUDN_PLAYER_ERR_ARG;
  }

  memset(out, 0, sizeof(*out));
  memset(&t, 0, sizeof(t));

  int one = 1;

  (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));

  struct timeval io_tv = { SECURE_IO_TIMEOUT_SEC, 0 };

  (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &io_tv, sizeof(io_tv));
  (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &io_tv, sizeof(io_tv));
  local_caps |= PUDN_CAP_AEAD;

  if (read_os_random(sk, sizeof(sk)) != PUDN_PLAYER_OK) {
    return PUDN_PLAYER_ERR_IO;
  }

  int32_t rc = pudn_accel_x25519_base_raw(pk, sk) == PUDN_RC_OK ? PUDN_PLAYER_OK : PUDN_PLAYER_ERR_INTEGRITY;

  if (rc == PUDN_PLAYER_OK) {
    rc = trade_hellos(fd, local_caps, pk, root_hex, roots, user, &t, proven, key);
  }

  const uint8_t *peer = t.bytes + (is_client ? SECURE_HELLO_BYTES : 0u);

  if (rc == PUDN_PLAYER_OK) {
    rc = shared_secret(shared, sk, peer + 8);
  }

  if (rc == PUDN_PLAYER_OK) {
    rc = prove(key, "session.", &t, sizeof(t.bytes), salt);
  }

  if (rc == PUDN_PLAYER_OK) {
    rc = derive_key(salt, shared, "pudn-c2s-key", c2s);
  }

  if (rc == PUDN_PLAYER_OK) {
    rc = derive_key(salt, shared, "pudn-s2c-key", s2c);
  }

  if (rc == PUDN_PLAYER_OK) {
    memcpy(&peer_caps_be, peer + 4, 4u);
    out->fd = fd;
    out->caps_mask = local_caps & ntohl(peer_caps_be);
    memcpy(out->tx_key, is_client ? c2s : s2c, 32u);
    memcpy(out->rx_key, is_client ? s2c : c2s, 32u);
    memcpy(out->root_hex, proven, sizeof(proven));
  }

  secure_wipe(sk, sizeof(sk));
  secure_wipe(key, sizeof(key));
  secure_wipe(shared, sizeof(shared));
  secure_wipe(salt, sizeof(salt));
  secure_wipe(c2s, sizeof(c2s));
  secure_wipe(s2c, sizeof(s2c));

  return rc;
}

/* The whole handshake has a limit, so sending it byte by byte gains nothing */
static int32_t perform_handshake(int fd, uint32_t local_caps, const char *root_hex, pudn_root_source roots, void *user, pudn_secure_conn *out) {
  uint64_t before = pudn_net_shorten_deadline(SECURE_HANDSHAKE_WAIT_MS);
  int32_t rc = exchange_keys(fd, local_caps, root_hex, roots, user, out);

  pudn_net_restore_deadline(before);

  return rc;
}

/*
 * NAME
 *      pudn_secure_handshake_client - open an encrypted session about one object
 *
 * SYNOPSIS
 *      int32_t pudn_secure_handshake_client(int fd, uint32_t local_caps,
 *                                           const char *root_hex,
 *                                           pudn_secure_conn *out);
 *
 * DESCRIPTION
 *      Exchanges temporary X25519 keys. Each side also proves that it knows the
 *      object's root, over every byte sent so far, so whoever carries the bytes
 *      without holding the link can neither pose as a peer nor change the
 *      capabilities. The root is never sent. Session keys depend on the secret,
 *      the root, and both hellos.
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK on success, PUDN_PLAYER_ERR_INTEGRITY when the
 *      other side does not hold the link, or another error code on failure.
 */
int32_t pudn_secure_handshake_client(int fd, uint32_t local_caps, const char *root_hex, pudn_secure_conn *out) {
  return root_hex == NULL ? PUDN_PLAYER_ERR_ARG : perform_handshake(fd, local_caps, root_hex, NULL, NULL, out);
}

/*
 * NAME
 *      pudn_secure_handshake_server - accept an encrypted session
 *
 * SYNOPSIS
 *      int32_t pudn_secure_handshake_server(int fd, uint32_t local_caps,
 *                                           pudn_root_source roots, void *user,
 *                                           pudn_secure_conn *out);
 *
 * DESCRIPTION
 *      Asks roots for index 0, 1, 2 and so on until it returns 0 or the caller's
 *      proof matches. A caller without a link to any of them gets no answer.
 *      out->root_hex then names the object, and the session is about that one.
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK on success, or an error code on failure.
 */
int32_t pudn_secure_handshake_server(int fd, uint32_t local_caps, pudn_root_source roots, void *user, pudn_secure_conn *out) {
  return perform_handshake(fd, local_caps, NULL, roots, user, out);
}

static void encode_nonce12(uint64_t seq, uint8_t nonce[12]) {
  memset(nonce, 0, 4u);

  for (int i = 0; i < 8; ++i) {
    nonce[4 + i] = (uint8_t)((seq >> (i * 8)) & 0xFFu);
  }
}

/*
 * NAME
 *      pudn_secure_send_frame - compress (if negotiated) and AEAD-seal a frame
 *
 * SYNOPSIS
 *      int32_t pudn_secure_send_frame(pudn_secure_conn *conn, uint8_t msg_type,
 *                                     const uint8_t *payload, size_t len);
 *
 * DESCRIPTION
 *      Optionally applies entropy-guided LZ77 compression when PUDN_CAP_LZ77
 *      is active and data is compressible, then seals the frame with RFC 8439
 *      ChaCha20-Poly1305 using a monotonic 64-bit nonce and header AAD.
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK on success, or an error code on failure.
 */
int32_t pudn_secure_send_frame(
  pudn_secure_conn *conn,
  uint8_t msg_type,
  const uint8_t *payload,
  size_t len
) {
  if (conn == NULL || conn->fd < 0 || (payload == NULL && len > 0u)) {
    return PUDN_PLAYER_ERR_ARG;
  }

  uint8_t flags = 0u;
  const uint8_t *body = payload;
  size_t body_len = len;
  uint8_t *comp_buf = NULL;

  pthread_mutex_lock(&g_accel_lock);

  /* Adaptive LZ77 compression when negotiated and payload is compressible */
  if ((conn->caps_mask & PUDN_CAP_LZ77) != 0u && len >= SECURE_LZ_MIN_BYTES) {
    uint8_t *sa = (uint8_t *)(uintptr_t)pudn_accel_stage_a((int32_t)len);

    if (sa != NULL) {
      memcpy(sa, payload, len);

      int32_t score = pudn_accel_compressibility_score((int32_t)len);

      if (score >= 0 && score < SECURE_LZ_ENTROPY_THRESHOLD) {
        int32_t clen = pudn_accel_lz_compress((int32_t)len);

        if (clen > 0 && (size_t)clen < len) {
          comp_buf = (uint8_t *)malloc((size_t)clen);

          if (comp_buf != NULL) {
            (void)pudn_accel_output_copy(comp_buf, (size_t)clen);
            body = comp_buf;
            body_len = (size_t)clen;
            flags |= SECURE_FLAG_LZ77;
            conn->lz_compressed_frames++;
          }
        }
      }
    }
  }

  uint8_t aad[6];

  aad[0] = msg_type;
  aad[1] = flags;

  uint32_t plen_be = htonl((uint32_t)len);

  memcpy(aad + 2, &plen_be, 4u);

  uint8_t nonce[12];

  encode_nonce12(conn->tx_nonce++, nonce);

  uint8_t *sa = (uint8_t *)(uintptr_t)pudn_accel_stage_a((int32_t)(32u + 12u + sizeof(aad)));
  uint8_t *sb = (uint8_t *)(uintptr_t)pudn_accel_stage_b((int32_t)(body_len > 0u ? body_len : 1u));

  if (sa == NULL || sb == NULL) {
    pthread_mutex_unlock(&g_accel_lock);
    free(comp_buf);

    return PUDN_PLAYER_ERR_OOM;
  }

  memcpy(sa, conn->tx_key, 32u);
  memcpy(sa + 32, nonce, 12u);
  memcpy(sa + 44, aad, sizeof(aad));

  if (body_len > 0u) {
    memcpy(sb, body, body_len);
  }

  int32_t rc = pudn_accel_aead_seal((int32_t)body_len, (int32_t)sizeof(aad));

  if (rc != PUDN_RC_OK) {
    pthread_mutex_unlock(&g_accel_lock);
    free(comp_buf);

    return PUDN_PLAYER_ERR_INTEGRITY;
  }

  size_t ct_len = (size_t)pudn_accel_output_len();
  uint8_t *wire = (uint8_t *)malloc(SECURE_HDR_BYTES + ct_len);

  if (wire == NULL) {
    pthread_mutex_unlock(&g_accel_lock);
    free(comp_buf);

    return PUDN_PLAYER_ERR_OOM;
  }

  uint32_t ct_be = htonl((uint32_t)ct_len);

  memcpy(wire, &ct_be, 4u);
  memcpy(wire + 4, aad, sizeof(aad));
  (void)pudn_accel_output_copy(wire + SECURE_HDR_BYTES, ct_len);
  pthread_mutex_unlock(&g_accel_lock);
  free(comp_buf);

  int send_rc = pudn_net_send_all(conn->fd, wire, SECURE_HDR_BYTES + ct_len);

  free(wire);

  return send_rc;
}

/*
 * NAME
 *      pudn_secure_recv_frame - authenticate, decrypt, and decompress a frame
 *
 * SYNOPSIS
 *      int32_t pudn_secure_recv_frame(pudn_secure_conn *conn, uint8_t *out_type,
 *                                     uint8_t *out_buf, size_t max_len,
 *                                     size_t *out_len);
 *
 * DESCRIPTION
 *      Reads one AEAD-sealed frame from conn->fd, verifies its Poly1305 tag
 *      against the monotonic receive nonce and header AAD, and transparently
 *      decompresses LZ77 payloads with strict max_len bomb protection.
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK on success, PUDN_PLAYER_ERR_INTEGRITY on tamper,
 *      or PUDN_PLAYER_ERR_NET on socket EOF/error.
 */
int32_t pudn_secure_recv_frame(
  pudn_secure_conn *conn,
  uint8_t *out_type,
  uint8_t *out_buf,
  size_t max_len,
  size_t *out_len
) {
  if (conn == NULL || conn->fd < 0 || out_type == NULL || out_buf == NULL || out_len == NULL) {
    return PUDN_PLAYER_ERR_ARG;
  }

  uint8_t hdr[SECURE_HDR_BYTES];

  if (pudn_net_recv_all(conn->fd, hdr, sizeof(hdr)) != PUDN_PLAYER_OK) {
    return PUDN_PLAYER_ERR_NET;
  }

  uint32_t ct_be = 0u, plen_be = 0u;

  memcpy(&ct_be, hdr, 4u);
  memcpy(&plen_be, hdr + 6, 4u);

  uint32_t ct_len = ntohl(ct_be);
  uint32_t plain_len = ntohl(plen_be);
  uint8_t msg_type = hdr[4];
  uint8_t flags = hdr[5];

  /* Only a flag both sides know, and only when both sides offered what it stands for */
  uint8_t known = (conn->caps_mask & PUDN_CAP_LZ77) != 0u ? SECURE_FLAG_LZ77 : 0u;

  if (ct_len < 16u || plain_len > max_len || ct_len > max_len + 64u || (flags & (uint8_t)~known) != 0u) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }

  uint8_t *ct = (uint8_t *)malloc(ct_len);

  if (ct == NULL) {
    return PUDN_PLAYER_ERR_OOM;
  }

  if (pudn_net_recv_all(conn->fd, ct, ct_len) != PUDN_PLAYER_OK) {
    free(ct);

    return PUDN_PLAYER_ERR_NET;
  }

  uint8_t nonce[12];

  encode_nonce12(conn->rx_nonce++, nonce);

  pthread_mutex_lock(&g_accel_lock);

  uint8_t *sa = (uint8_t *)(uintptr_t)pudn_accel_stage_a((int32_t)(32u + 12u + 6u));
  uint8_t *sb = (uint8_t *)(uintptr_t)pudn_accel_stage_b((int32_t)ct_len);

  if (sa == NULL || sb == NULL) {
    pthread_mutex_unlock(&g_accel_lock);
    free(ct);

    return PUDN_PLAYER_ERR_OOM;
  }

  memcpy(sa, conn->rx_key, 32u);
  memcpy(sa + 32, nonce, 12u);
  memcpy(sa + 44, hdr + 4, 6u);
  memcpy(sb, ct, ct_len);
  free(ct);

  int32_t rc = pudn_accel_aead_open((int32_t)(ct_len - 16u), 6);

  if (rc != PUDN_RC_OK) {
    pthread_mutex_unlock(&g_accel_lock);

    return PUDN_PLAYER_ERR_INTEGRITY;
  }

  int32_t dec_len = pudn_accel_output_len();

  if ((flags & SECURE_FLAG_LZ77) != 0u) {
    uint8_t *comp = (uint8_t *)malloc((size_t)dec_len);

    if (comp == NULL) {
      pthread_mutex_unlock(&g_accel_lock);

      return PUDN_PLAYER_ERR_OOM;
    }

    (void)pudn_accel_output_copy(comp, (size_t)dec_len);
    sa = (uint8_t *)(uintptr_t)pudn_accel_stage_a(dec_len);

    if (sa == NULL) {
      free(comp);
      pthread_mutex_unlock(&g_accel_lock);

      return PUDN_PLAYER_ERR_OOM;
    }

    memcpy(sa, comp, (size_t)dec_len);
    free(comp);

    int32_t ulen = pudn_accel_lz_decompress(dec_len, (int32_t)max_len);

    if (ulen < 0 || (uint32_t)ulen != plain_len) {
      pthread_mutex_unlock(&g_accel_lock);

      return PUDN_PLAYER_ERR_INTEGRITY;
    }

    (void)pudn_accel_output_copy(out_buf, (size_t)ulen);
    *out_len = (size_t)ulen;
  } else {
    if (dec_len < 0 || (uint32_t)dec_len != plain_len) {
      pthread_mutex_unlock(&g_accel_lock);

      return PUDN_PLAYER_ERR_INTEGRITY;
    }

    (void)pudn_accel_output_copy(out_buf, (size_t)dec_len);
    *out_len = (size_t)dec_len;
  }

  pthread_mutex_unlock(&g_accel_lock);
  *out_type = msg_type;

  return PUDN_PLAYER_OK;
}
