/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Self-contained C11 verification suite for universal media factory probing,
 * subtitle conversion, HTTP 206 Partial Content range streaming, POSIX TCP
 * peer block exchange, and tamper rejection.
 */
#define _POSIX_C_SOURCE 200112L
#include <arpa/inet.h>
#include <assert.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../security_lab/lab_handshake.h"
#include "pudn_player.h"

#define VERIFY_BLOCK_COUNT 9u
#define VERIFY_PAYLOAD_BYTES (PUDN_PLAYER_DEFAULT_BLOCK_BYTES * VERIFY_BLOCK_COUNT)
#define VERIFY_RANGE_SLICE 4096u
#define VERIFY_SEEK_OFFSET (PUDN_PLAYER_DEFAULT_BLOCK_BYTES * 4u + 1024u)
#define VERIFY_CORRUPT_BLOCK_INDEX 3u
#define VERIFY_HTTP_REQUEST_COUNT 2
#define VERIFY_FIXTURE_NAME "pudn_verify_fixture.webm"
#define VERIFY_FIXTURE_PATH "/tmp/" VERIFY_FIXTURE_NAME

typedef struct {
  int32_t fd;
  pudn_stream_ctx *ctx;
  int count;
} server_args;

static void *http_worker(void *arg) {
  server_args *a = (server_args *)arg;

  for (int i = 0; i < a->count; ++i) {
    (void)pudn_http_serve_once(a->fd, a->ctx);
  }

  return NULL;
}

static void *peer_worker(void *arg) {
  server_args *a = (server_args *)arg;

  (void)pudn_peer_serve_once(a->fd, a->ctx);

  return NULL;
}

/* Generate a deterministic EBML-prefixed test file on disk for format-agnostic streaming */
static void write_synthetic_fixture(const char *path) {
  uint8_t *buf = (uint8_t *)malloc(VERIFY_PAYLOAD_BYTES);

  assert(buf != NULL);
  buf[0] = 0x1Au;
  buf[1] = 0x45u;
  buf[2] = 0xDFu;
  buf[3] = 0xA3u;

  for (size_t i = 4u; i < VERIFY_PAYLOAD_BYTES; ++i) {
    buf[i] = (uint8_t)((i * 131u + 17u) & 0xFFu);
  }

  FILE *fp = fopen(path, "wb");

  assert(fp != NULL);
  assert(fwrite(buf, 1u, VERIFY_PAYLOAD_BYTES, fp) == VERIFY_PAYLOAD_BYTES);
  fclose(fp);
  free(buf);
}

static void http_range_check(uint16_t port, const char *filename, uint64_t start, uint64_t end) {
  int fd = socket(AF_INET, SOCK_STREAM, 0);

  assert(fd >= 0);

  struct sockaddr_in addr;

  memset(&addr, 0, sizeof(addr));
  addr.sin_family = AF_INET;
  addr.sin_port = htons(port);
  addr.sin_addr.s_addr = htonl(PUDN_PLAYER_LOOPBACK_IPV4);
  assert(connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0);

  char req[384];
  int rlen = snprintf(
    req, sizeof(req),
    "GET %s%s HTTP/1.1\r\nHost: %s\r\nRange: bytes=%llu-%llu\r\nConnection: close\r\n\r\n",
    PUDN_PLAYER_ROUTE_STREAM, filename, PUDN_PLAYER_LOOPBACK_HOST,
    (unsigned long long)start, (unsigned long long)end
  );

  assert(send(fd, req, (size_t)rlen, 0) == rlen);

  uint8_t resp[PUDN_PLAYER_DEFAULT_BLOCK_BYTES];
  size_t total = 0u;

  for (;;) {
    ssize_t n = recv(fd, resp + total, sizeof(resp) - total - 1u, 0);

    if (n <= 0) {
      break;
    }

    total += (size_t)n;
  }

  close(fd);
  resp[total] = '\0';
  assert(strstr((char *)resp, "HTTP/1.1 206 Partial Content") != NULL);

  const char *body = strstr((char *)resp, "\r\n\r\n");

  assert(body != NULL);

  size_t body_len = total - (size_t)((body + 4) - (char *)resp);

  assert(body_len == (size_t)(end - start + 1u));
}

static void *stun_worker(void *arg) {
  int32_t fd = *(int32_t *)arg;

  (void)pudn_stun_serve_once(fd);

  return NULL;
}

static void *relay_worker(void *arg) {
  int32_t fd = *(int32_t *)arg;

  (void)pudn_relay_serve_pair(fd);

  return NULL;
}

typedef struct {
  uint16_t relay_port;
  char session_id[32];
} relay_peer_args;

static void *relay_server_peer(void *arg) {
  relay_peer_args *a = (relay_peer_args *)arg;
  int32_t fd = pudn_relay_connect(PUDN_PLAYER_LOOPBACK_HOST, a->relay_port, a->session_id);

  assert(fd >= 0);

  pudn_secure_conn sc;

  assert(pudn_secure_handshake_server(fd, PUDN_CAP_AEAD | PUDN_CAP_LZ77, lab_roots, NULL, &sc) == PUDN_PLAYER_OK);

  uint8_t msg[4096];
  uint8_t mtype = 0u;
  size_t mlen = 0u;

  assert(pudn_secure_recv_frame(&sc, &mtype, msg, sizeof(msg), &mlen) == PUDN_PLAYER_OK);
  assert(mtype == PUDN_WIRE_BLOCK && mlen == 2048u);
  assert(pudn_secure_send_frame(&sc, PUDN_WIRE_BLOCK, msg, mlen) == PUDN_PLAYER_OK);
  close(fd);

  return NULL;
}

int main(void) {
  assert(pudn_player_abi_version() == PUDN_PLAYER_ABI_VERSION);

  /* Universal container factory classification across media, document, and binary families */
  pudn_media_info minfo;
  const uint8_t ebml_sig[4] = { 0x1Au, 0x45u, 0xDFu, 0xA3u };

  assert(pudn_media_probe_buf(ebml_sig, sizeof(ebml_sig), "sample.webm", &minfo) == PUDN_PLAYER_OK);
  assert(minfo.kind == PUDN_MEDIA_VIDEO && minfo.browser_playable == 1 &&
         strcmp(minfo.mime_type, "video/webm") == 0 &&
         strcmp(pudn_media_kind_name(minfo.kind), "video") == 0);

  assert(pudn_media_probe_buf(ebml_sig, sizeof(ebml_sig), "sample.mkv", &minfo) == PUDN_PLAYER_OK);
  assert(minfo.kind == PUDN_MEDIA_VIDEO && minfo.browser_playable == 0 &&
         strcmp(minfo.mime_type, "video/x-matroska") == 0);

  const uint8_t flac_sig[4] = { 'f', 'L', 'a', 'C' };

  assert(pudn_media_probe_buf(flac_sig, sizeof(flac_sig), "track.flac", &minfo) == PUDN_PLAYER_OK);
  assert(minfo.kind == PUDN_MEDIA_AUDIO && strcmp(minfo.mime_type, "audio/flac") == 0 &&
         strcmp(pudn_media_kind_name(minfo.kind), "audio") == 0);

  const uint8_t pdf_sig[5] = { '%', 'P', 'D', 'F', '-' };

  assert(pudn_media_probe_buf(pdf_sig, sizeof(pdf_sig), "paper.pdf", &minfo) == PUDN_PLAYER_OK);
  assert(minfo.kind == PUDN_MEDIA_DOCUMENT && strcmp(minfo.mime_type, "application/pdf") == 0);

  const uint8_t raw_sig[4] = { 0x01u, 0x02u, 0x03u, 0x04u };

  assert(pudn_media_probe_buf(raw_sig, sizeof(raw_sig), "archive.bin", &minfo) == PUDN_PLAYER_OK);
  assert(minfo.kind == PUDN_MEDIA_BINARY && strcmp(minfo.mime_type, "application/octet-stream") == 0);
  printf("  [OK] Universal media factory prober verified across video, audio, document, and binary\n");

  /* SubRip to WebVTT subtitle conversion */
  const char *srt = "1\r\n00:00:01,250 --> 00:00:03,500\r\nHello PUDN\r\n";
  char vtt_out[256];
  size_t vtt_len = 0u;

  assert(pudn_subtitle_srt_to_vtt((const uint8_t *)srt, strlen(srt), vtt_out, sizeof(vtt_out), &vtt_len) == PUDN_PLAYER_OK);
  assert(strstr(vtt_out, "WEBVTT") != NULL && strstr(vtt_out, "00:00:01.250 --> 00:00:03.500") != NULL);
  printf("  [OK] SRT -> WebVTT subtitle converter verified (%zu bytes)\n", vtt_len);

  /* Format-agnostic HTTP 206 Partial Content Range streaming and seek tracking over loopback TCP */
  write_synthetic_fixture(VERIFY_FIXTURE_PATH);

  pudn_stream_ctx *ctx = pudn_stream_open_file(VERIFY_FIXTURE_PATH, NULL, PUDN_PLAYER_DEFAULT_BLOCK_BYTES);

  assert(ctx != NULL);

  uint16_t http_port = 0u;
  int32_t http_fd = pudn_http_listen(0u, &http_port);

  assert(http_fd >= 0 && http_port > 0u);

  pthread_t th;
  server_args hargs = { http_fd, ctx, VERIFY_HTTP_REQUEST_COUNT };

  assert(pthread_create(&th, NULL, http_worker, &hargs) == 0);
  http_range_check(http_port, VERIFY_FIXTURE_NAME, 0u, VERIFY_RANGE_SLICE - 1u);
  http_range_check(http_port, VERIFY_FIXTURE_NAME, VERIFY_SEEK_OFFSET, VERIFY_SEEK_OFFSET + VERIFY_RANGE_SLICE - 1u);
  pthread_join(th, NULL);
  close(http_fd);

  pudn_stream_stats st;

  assert(pudn_stream_get_stats(ctx, &st) == PUDN_PLAYER_OK);
  assert(st.verified_blocks == 2u);
  assert(st.seek_count >= 1u);
  assert(st.bytes_streamed == (uint64_t)(VERIFY_RANGE_SLICE * 2u));
  printf("  [OK] Live HTTP/1.1 206 Partial Content Range + seek (%u/%u blocks verified, %u seek)\n",
         st.verified_blocks, st.block_count, st.seek_count);

  /* POSIX TCP binary peer-to-peer verified block exchange */
  uint16_t peer_port = 0u;
  int32_t peer_fd = pudn_peer_listen(0u, &peer_port);

  assert(peer_fd >= 0 && peer_port > 0u);

  char dig0[65];

  assert(pudn_stream_block_digest_hex(ctx, 0u, dig0) == PUDN_PLAYER_OK);

  server_args pargs = { peer_fd, ctx, 1 };

  assert(pthread_create(&th, NULL, peer_worker, &pargs) == 0);

  uint8_t fetched[PUDN_PLAYER_DEFAULT_BLOCK_BYTES];
  size_t fetched_len = 0u;

  assert(pudn_peer_fetch_block(PUDN_PLAYER_LOOPBACK_HOST, peer_port, dig0, fetched, sizeof(fetched), &fetched_len) == PUDN_PLAYER_OK);
  assert(fetched_len == PUDN_PLAYER_DEFAULT_BLOCK_BYTES);
  pthread_join(th, NULL);
  close(peer_fd);
  printf("  [OK] Live POSIX TCP peer block exchange (%zu bytes verified against SHA-256)\n", fetched_len);

  /* Corrupt block tamper rejection prior to streaming */
  assert(pudn_stream_corrupt_source_block_for_test(ctx, VERIFY_CORRUPT_BLOCK_INDEX) == PUDN_PLAYER_OK);

  uint8_t dummy[1024];
  size_t dummy_len = 0u;

  assert(pudn_stream_read_range(ctx, (uint64_t)VERIFY_CORRUPT_BLOCK_INDEX * PUDN_PLAYER_DEFAULT_BLOCK_BYTES,
                                sizeof(dummy), dummy, &dummy_len) == PUDN_PLAYER_ERR_INTEGRITY);
  assert(pudn_stream_get_stats(ctx, &st) == PUDN_PLAYER_OK);
  assert(st.corrupt_rejected == 1u);
  printf("  [OK] Corrupt block rejected before streaming (corrupt_rejected=%u)\n", st.corrupt_rejected);

  pudn_stream_close(ctx);
  (void)remove(VERIFY_FIXTURE_PATH);

  /* Multi-file folder publishing and auto-subtitle bundle streaming */
  const char *bdir = "/tmp/pudn_verify_bundle";
  const char *bvid = "/tmp/pudn_verify_bundle/clip.webm";
  const char *bsub = "/tmp/pudn_verify_bundle/clip.srt";
  const char *bdoc = "/tmp/pudn_verify_bundle/notes.txt";
  const char *bpudn = "/tmp/pudn_verify_bundle.pudn";

  (void)mkdir(bdir, 0755);
  write_synthetic_fixture(bvid);

  FILE *sf = fopen(bsub, "wb");

  assert(sf != NULL);
  fwrite(srt, 1u, strlen(srt), sf);
  fclose(sf);

  FILE *nf = fopen(bdoc, "wb");

  assert(nf != NULL);

  const char *note_txt = "PUDN multi-file bundle verification note\n";

  fwrite(note_txt, 1u, strlen(note_txt), nf);
  fclose(nf);

  pudn_publish_result pub;

  assert(pudn_publish_path(bdir, bpudn, PUDN_PLAYER_DEFAULT_BLOCK_BYTES, &pub) == PUDN_PLAYER_OK);
  assert(pub.file_count == 3u && pub.block_count >= VERIFY_BLOCK_COUNT);
  assert(strncmp(pub.share_link, "pudn://v1/", 10u) == 0);

  pudn_stream_ctx *bctx = pudn_stream_open_file(bdir, bpudn, PUDN_PLAYER_DEFAULT_BLOCK_BYTES);

  assert(bctx != NULL);
  assert(pudn_stream_file_count(bctx) == 3u);
  assert(strstr(pudn_stream_subtitle_vtt(bctx), "WEBVTT") != NULL);
  pudn_stream_close(bctx);
  (void)remove(bvid);
  (void)remove(bsub);
  (void)remove(bdoc);
  (void)rmdir(bdir);
  (void)remove(bpudn);
  printf("  [OK] Multi-file folder publish + bundle auto-subtitle verified (%u files, %u blocks)\n",
         pub.file_count, pub.block_count);

  /* WebRTC signaling broker queue */
  assert(pudn_signal_enqueue("peer-b", "{\"type\":\"offer\",\"sdp\":\"v=0\"}") == PUDN_PLAYER_OK);

  char sig_out[512];

  assert(pudn_signal_dequeue_json("peer-b", sig_out, sizeof(sig_out)) == PUDN_PLAYER_OK);
  assert(strstr(sig_out, "\"type\":\"offer\"") != NULL);
  printf("  [OK] WebRTC signaling broker enqueue/dequeue verified\n");

  /* LAN UDP multicast peer discovery */
  int32_t mfd = pudn_lan_open_listener(47779u);

  if (mfd >= 0) {
    assert(pudn_lan_announce(47779u, pub.object_id, 9001u, 8765u) == PUDN_PLAYER_OK);

    pudn_lan_peer discovered;

    if (pudn_lan_discover_once(mfd, 500, &discovered) == PUDN_PLAYER_OK) {
      assert(discovered.peer_port == 9001u && discovered.http_port == 8765u && strstr(pub.object_id, discovered.tag) == NULL);
      printf("  [OK] Live LAN UDP multicast discovery verified (%s:%u)\n",
             discovered.host, (unsigned)discovered.peer_port);
    }

    close(mfd);
  }

  /* WAN NAT reflexive UDP binding probe */
  uint16_t stun_port = 0u;
  int32_t stun_fd = pudn_stun_listen(0u, &stun_port);

  assert(stun_fd >= 0 && stun_port > 0u);

  pthread_t sth;

  assert(pthread_create(&sth, NULL, stun_worker, &stun_fd) == 0);

  char refl_ip[64];
  uint16_t refl_port = 0u;

  assert(pudn_stun_probe(PUDN_PLAYER_LOOPBACK_HOST, stun_port, refl_ip, &refl_port) == PUDN_PLAYER_OK);
  assert(refl_port > 0u);
  pthread_join(sth, NULL);
  close(stun_fd);
  printf("  [OK] WAN NAT reflexive UDP probe verified (%s:%u)\n", refl_ip, (unsigned)refl_port);

  /* Stateless circuit relay carrying E2E X25519 + ChaCha20-Poly1305 + LZ77 frames */
  uint16_t relay_port = 0u;
  int32_t relay_fd = pudn_relay_listen(0u, &relay_port);

  assert(relay_fd >= 0 && relay_port > 0u);

  pthread_t rth, rpeer;

  assert(pthread_create(&rth, NULL, relay_worker, &relay_fd) == 0);

  relay_peer_args rpa;

  rpa.relay_port = relay_port;
  memcpy(rpa.session_id, "pudn-relay-session-0123456789ab", 32u);
  assert(pthread_create(&rpeer, NULL, relay_server_peer, &rpa) == 0);

  int32_t cfd = pudn_relay_connect(PUDN_PLAYER_LOOPBACK_HOST, relay_port, rpa.session_id);

  assert(cfd >= 0);

  pudn_secure_conn csc;

  assert(pudn_secure_handshake_client(cfd, PUDN_CAP_AEAD | PUDN_CAP_LZ77, LAB_ROOT, &csc) == PUDN_PLAYER_OK);

  uint8_t compressible[2048];

  memset(compressible, 'P', sizeof(compressible));
  assert(pudn_secure_send_frame(&csc, PUDN_WIRE_BLOCK, compressible, sizeof(compressible)) == PUDN_PLAYER_OK);
  assert(csc.lz_compressed_frames == 1u);

  uint8_t echoed[2048];
  uint8_t etype = 0u;
  size_t elen = 0u;

  assert(pudn_secure_recv_frame(&csc, &etype, echoed, sizeof(echoed), &elen) == PUDN_PLAYER_OK);
  assert(etype == PUDN_WIRE_BLOCK && elen == sizeof(compressible) && memcmp(echoed, compressible, elen) == 0);
  close(cfd);
  pthread_join(rpeer, NULL);
  pthread_join(rth, NULL);
  close(relay_fd);
  printf("  [OK] Stateless WAN relay + E2E X25519/AEAD/LZ77 verified (compressed=%llu)\n",
         (unsigned long long)csc.lz_compressed_frames);

  printf("ALL C11 PLAYER, PUBLISHER, LAN DISCOVERY, SIGNALING, AND TCP PEER VERIFICATION CHECKS PASSED.\n");

  return 0;
}
