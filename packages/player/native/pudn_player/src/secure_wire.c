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
#include "pudn_player.h"

#define SECURE_MAGIC "PSW1"
#define SECURE_HELLO_BYTES 40u /* 4B magic + 4B caps_be + 32B X25519 pubkey */
#define SECURE_HDR_BYTES 10u   /* 4B ct_len + 1B type + 1B flags + 4B plain_len */
#define SECURE_FLAG_LZ77 0x01u
#define SECURE_LZ_MIN_BYTES 128u
#define SECURE_LZ_ENTROPY_THRESHOLD 650
#define SECURE_IO_TIMEOUT_SEC 3 /* Slowloris & orbital blackout guard */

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
 *      Serializes access to libpudn_accel's staging arena with g_accel_lock
 *      so concurrent peer worker threads and the main sync loop can compute
 *      SHA-256 digests safely alongside AEAD seal/open operations.
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK on success, or an error code on failure.
 */
int32_t pudn_secure_sha256_hex(const uint8_t *data, size_t len, char out_hex[65]) {
  static const char HEX[17] = "0123456789abcdef";
  if (out_hex == NULL || (data == NULL && len > 0u)) {
    return PUDN_PLAYER_ERR_ARG;
  }
  pthread_mutex_lock(&g_accel_lock);
  uint8_t *sa = (uint8_t *)(uintptr_t)pudn_accel_stage_a((int32_t)(len > 0u ? len : 1u));
  if (sa == NULL) {
    pthread_mutex_unlock(&g_accel_lock);
    return PUDN_PLAYER_ERR_OOM;
  }
  if (len > 0u) {
    memcpy(sa, data, len);
  }
  int32_t rc = pudn_accel_sha256_stage_a((int32_t)len);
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

static int wire_send_all(int fd, const uint8_t *buf, size_t len) {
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

static int wire_recv_all(int fd, uint8_t *buf, size_t len) {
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

static int hkdf_derive_key(
  const uint8_t shared[32],
  const char *label,
  uint8_t out_key[32]
) {
  size_t llen = strlen(label);
  uint8_t *sa = (uint8_t *)(uintptr_t)pudn_accel_stage_a((int32_t)(32u + 16u + llen));
  if (sa == NULL) {
    return PUDN_PLAYER_ERR_OOM;
  }
  memcpy(sa, shared, 32u);
  memcpy(sa + 32, "PUDN-SESSION-V1!", 16u);
  memcpy(sa + 48, label, llen);
  if (pudn_accel_hkdf_sha256(32, 16, (int32_t)llen, 32) != PUDN_RC_OK) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }
  for (int i = 0; i < 32; ++i) {
    out_key[i] = (uint8_t)pudn_accel_output_byte(i);
  }
  return PUDN_PLAYER_OK;
}

static int perform_handshake(int fd, uint32_t local_caps, int is_client, pudn_secure_conn *out) {
  if (fd < 0 || out == NULL) {
    return PUDN_PLAYER_ERR_ARG;
  }
  memset(out, 0, sizeof(*out));
  int one = 1;
  (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
  struct timeval io_tv;
  io_tv.tv_sec = SECURE_IO_TIMEOUT_SEC;
  io_tv.tv_usec = 0;
  (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &io_tv, sizeof(io_tv));
  (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &io_tv, sizeof(io_tv));

  uint8_t sk[32], pk[32];
  if (read_os_random(sk, sizeof(sk)) != PUDN_PLAYER_OK) {
    return PUDN_PLAYER_ERR_IO;
  }
  if (pudn_accel_x25519_base_raw(pk, sk) != PUDN_RC_OK) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }

  uint8_t hello[SECURE_HELLO_BYTES];
  memcpy(hello, SECURE_MAGIC, 4u);
  uint32_t caps_be = htonl(local_caps | PUDN_CAP_AEAD);
  memcpy(hello + 4, &caps_be, 4u);
  memcpy(hello + 8, pk, 32u);

  uint8_t peer_hello[SECURE_HELLO_BYTES];
  if (is_client) {
    if (wire_send_all(fd, hello, sizeof(hello)) != PUDN_PLAYER_OK ||
        wire_recv_all(fd, peer_hello, sizeof(peer_hello)) != PUDN_PLAYER_OK) {
      return PUDN_PLAYER_ERR_NET;
    }
  } else {
    if (wire_recv_all(fd, peer_hello, sizeof(peer_hello)) != PUDN_PLAYER_OK ||
        wire_send_all(fd, hello, sizeof(hello)) != PUDN_PLAYER_OK) {
      return PUDN_PLAYER_ERR_NET;
    }
  }

  if (memcmp(peer_hello, SECURE_MAGIC, 4u) != 0) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }
  uint32_t peer_caps_be = 0u;
  memcpy(&peer_caps_be, peer_hello + 4, 4u);
  uint32_t peer_caps = ntohl(peer_caps_be);

  uint8_t shared[32];
  if (pudn_accel_x25519_raw(shared, sk, peer_hello + 8) != PUDN_RC_OK) {
    secure_wipe(sk, sizeof(sk));
    return PUDN_PLAYER_ERR_INTEGRITY;
  }
  secure_wipe(sk, sizeof(sk));

  /* RFC 7748 Section 6.1: reject all-zero shared secrets from low-order points */
  uint8_t acc = 0u;
  for (int i = 0; i < 32; ++i) {
    acc |= shared[i];
  }
  if (acc == 0u) {
    secure_wipe(shared, sizeof(shared));
    return PUDN_PLAYER_ERR_INTEGRITY;
  }

  uint8_t c2s[32], s2c[32];
  pthread_mutex_lock(&g_accel_lock);
  int r1 = hkdf_derive_key(shared, "pudn-c2s-key", c2s);
  int r2 = hkdf_derive_key(shared, "pudn-s2c-key", s2c);
  pthread_mutex_unlock(&g_accel_lock);
  secure_wipe(shared, sizeof(shared));
  if (r1 != PUDN_PLAYER_OK || r2 != PUDN_PLAYER_OK) {
    secure_wipe(c2s, sizeof(c2s));
    secure_wipe(s2c, sizeof(s2c));
    return PUDN_PLAYER_ERR_INTEGRITY;
  }

  out->fd = fd;
  out->caps_mask = (local_caps | PUDN_CAP_AEAD) & peer_caps;
  memcpy(out->tx_key, is_client ? c2s : s2c, 32u);
  memcpy(out->rx_key, is_client ? s2c : c2s, 32u);
  secure_wipe(c2s, sizeof(c2s));
  secure_wipe(s2c, sizeof(s2c));
  return PUDN_PLAYER_OK;
}

/*
 * NAME
 *      pudn_secure_handshake_client - initiate an X25519 + AEAD peer session
 *
 * SYNOPSIS
 *      int32_t pudn_secure_handshake_client(int fd, uint32_t local_caps,
 *                                           pudn_secure_conn *out);
 *
 * DESCRIPTION
 *      Performs an ephemeral RFC 7748 X25519 key exchange, derives directional
 *      HKDF-SHA256 session keys, negotiates wire capabilities (AEAD, LZ77,
 *      RS-FEC, PEX, DTN), and enables TCP_NODELAY on fd.
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK on success, or an error code on failure.
 */
int32_t pudn_secure_handshake_client(int fd, uint32_t local_caps, pudn_secure_conn *out) {
  return perform_handshake(fd, local_caps, 1, out);
}

/*
 * NAME
 *      pudn_secure_handshake_server - accept an X25519 + AEAD peer session
 *
 * SYNOPSIS
 *      int32_t pudn_secure_handshake_server(int fd, uint32_t local_caps,
 *                                           pudn_secure_conn *out);
 *
 * DESCRIPTION
 *      Completes the server side of the ephemeral X25519 + HKDF-SHA256
 *      handshake and initializes directional ChaCha20-Poly1305 session keys.
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK on success, or an error code on failure.
 */
int32_t pudn_secure_handshake_server(int fd, uint32_t local_caps, pudn_secure_conn *out) {
  return perform_handshake(fd, local_caps, 0, out);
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
            for (int32_t i = 0; i < clen; ++i) {
              comp_buf[i] = (uint8_t)pudn_accel_output_byte(i);
            }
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
  for (size_t i = 0u; i < ct_len; ++i) {
    wire[SECURE_HDR_BYTES + i] = (uint8_t)pudn_accel_output_byte((int32_t)i);
  }
  pthread_mutex_unlock(&g_accel_lock);
  free(comp_buf);

  int send_rc = wire_send_all(conn->fd, wire, SECURE_HDR_BYTES + ct_len);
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
  if (wire_recv_all(conn->fd, hdr, sizeof(hdr)) != PUDN_PLAYER_OK) {
    return PUDN_PLAYER_ERR_NET;
  }
  uint32_t ct_be = 0u, plen_be = 0u;
  memcpy(&ct_be, hdr, 4u);
  memcpy(&plen_be, hdr + 6, 4u);
  uint32_t ct_len = ntohl(ct_be);
  uint32_t plain_len = ntohl(plen_be);
  uint8_t msg_type = hdr[4];
  uint8_t flags = hdr[5];

  if (ct_len < 16u || plain_len > max_len || ct_len > max_len + 64u) {
    return PUDN_PLAYER_ERR_INTEGRITY;
  }

  uint8_t *ct = (uint8_t *)malloc(ct_len);
  if (ct == NULL) {
    return PUDN_PLAYER_ERR_OOM;
  }
  if (wire_recv_all(conn->fd, ct, ct_len) != PUDN_PLAYER_OK) {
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
    for (int32_t i = 0; i < dec_len; ++i) {
      comp[i] = (uint8_t)pudn_accel_output_byte(i);
    }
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
    for (int32_t i = 0; i < ulen; ++i) {
      out_buf[i] = (uint8_t)pudn_accel_output_byte(i);
    }
    *out_len = (size_t)ulen;
  } else {
    if (dec_len < 0 || (uint32_t)dec_len != plain_len) {
      pthread_mutex_unlock(&g_accel_lock);
      return PUDN_PLAYER_ERR_INTEGRITY;
    }
    for (int32_t i = 0; i < dec_len; ++i) {
      out_buf[i] = (uint8_t)pudn_accel_output_byte(i);
    }
    *out_len = (size_t)dec_len;
  }

  pthread_mutex_unlock(&g_accel_lock);
  *out_type = msg_type;
  return PUDN_PLAYER_OK;
}
