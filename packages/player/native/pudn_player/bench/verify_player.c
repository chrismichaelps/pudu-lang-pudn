/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * End-to-end C11 verification for MP4 probing, verified range streaming,
 * HTTP 206 Partial Content server, and POSIX TCP peer block exchange.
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
#include <unistd.h>
#include "pudn_player.h"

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

static void http_range_check(uint16_t port, uint64_t start, uint64_t end) {
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  assert(fd >= 0);
  struct sockaddr_in addr;
  memset(&addr, 0, sizeof(addr));
  addr.sin_family = AF_INET;
  addr.sin_port = htons(port);
  addr.sin_addr.s_addr = htonl(0x7F000001u);
  assert(connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0);

  char req[256];
  int rlen = snprintf(
    req, sizeof(req),
    "GET /stream/media.mp4 HTTP/1.1\r\nHost: 127.0.0.1\r\nRange: bytes=%llu-%llu\r\nConnection: close\r\n\r\n",
    (unsigned long long)start, (unsigned long long)end
  );
  assert(send(fd, req, (size_t)rlen, 0) == rlen);

  uint8_t resp[16384];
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

int main(void) {
  const char *mp4_path = "/tmp/pudn_video_demo/clip.mp4";
  const char *pudn_path = "/tmp/pudn_video_demo/clip.pudn";

  assert(pudn_player_abi_version() == PUDN_PLAYER_ABI_VERSION);

  /* 1. Universal multi-format probe + ISO-BMFF MP4 faststart & duration probe */
  pudn_mp4_info info;
  assert(pudn_mp4_probe_file(mp4_path, &info) == PUDN_PLAYER_OK);
  assert(info.is_faststart == 1);
  assert(info.duration_ms == 4000u);
  assert(info.moov_offset < info.mdat_offset);

  pudn_media_info minfo;
  const uint8_t webm_sig[4] = { 0x1Au, 0x45u, 0xDFu, 0xA3u };
  assert(pudn_media_probe_buf(webm_sig, sizeof(webm_sig), "movie.webm", &minfo) == PUDN_PLAYER_OK);
  assert(minfo.kind == PUDN_MEDIA_VIDEO && minfo.browser_playable == 1 && strcmp(minfo.mime_type, "video/webm") == 0);
  assert(pudn_media_probe_buf(webm_sig, sizeof(webm_sig), "movie.mkv", &minfo) == PUDN_PLAYER_OK);
  assert(minfo.kind == PUDN_MEDIA_VIDEO && minfo.browser_playable == 0 && strcmp(minfo.mime_type, "video/x-matroska") == 0);
  const uint8_t flac_sig[4] = { 'f', 'L', 'a', 'C' };
  assert(pudn_media_probe_buf(flac_sig, sizeof(flac_sig), "track.flac", &minfo) == PUDN_PLAYER_OK);
  assert(minfo.kind == PUDN_MEDIA_AUDIO && strcmp(minfo.mime_type, "audio/flac") == 0);
  const uint8_t pdf_sig[5] = { '%', 'P', 'D', 'F', '-' };
  assert(pudn_media_probe_buf(pdf_sig, sizeof(pdf_sig), "paper.pdf", &minfo) == PUDN_PLAYER_OK);
  assert(minfo.kind == PUDN_MEDIA_DOCUMENT && strcmp(minfo.mime_type, "application/pdf") == 0);
  printf("  [OK] Universal media prober: mp4/webm/mkv/flac/pdf verified (mp4 brand=%s faststart=%d duration=%llu ms)\n",
         info.brand, info.is_faststart, (unsigned long long)info.duration_ms);

  /* 1b. SRT to WebVTT conversion */
  const char *srt = "1\r\n00:00:01,250 --> 00:00:03,500\r\nHello PUDN\r\n";
  char vtt_out[256];
  size_t vtt_len = 0u;
  assert(pudn_subtitle_srt_to_vtt((const uint8_t *)srt, strlen(srt), vtt_out, sizeof(vtt_out), &vtt_len) == PUDN_PLAYER_OK);
  assert(strstr(vtt_out, "WEBVTT") != NULL && strstr(vtt_out, "00:00:01.250 --> 00:00:03.500") != NULL);
  printf("  [OK] SRT -> WebVTT subtitle converter verified (%zu bytes)\n", vtt_len);

  /* 2. Open verified stream and test HTTP 206 Range + seek over loopback TCP */
  pudn_stream_ctx *ctx = pudn_stream_open_file(mp4_path, pudn_path, 16384u);
  assert(ctx != NULL);

  uint16_t http_port = 0u;
  int32_t http_fd = pudn_http_listen(0u, &http_port);
  assert(http_fd >= 0 && http_port > 0u);

  pthread_t th;
  server_args hargs = { http_fd, ctx, 2 };
  assert(pthread_create(&th, NULL, http_worker, &hargs) == 0);
  http_range_check(http_port, 0u, 4095u);
  http_range_check(http_port, 72340u, 76435u);
  pthread_join(th, NULL);
  close(http_fd);

  pudn_stream_stats st;
  assert(pudn_stream_get_stats(ctx, &st) == PUDN_PLAYER_OK);
  assert(st.verified_blocks == 2u);
  assert(st.seek_count >= 1u);
  assert(st.bytes_streamed == 8192u);
  printf("  [OK] Live HTTP/1.1 206 Partial Content Range + seek (%u/%u blocks verified, %u seek)\n",
         st.verified_blocks, st.block_count, st.seek_count);

  /* 3. Real POSIX TCP peer-to-peer verified block exchange */
  uint16_t peer_port = 0u;
  int32_t peer_fd = pudn_peer_listen(0u, &peer_port);
  assert(peer_fd >= 0 && peer_port > 0u);

  char dig0[65];
  assert(pudn_stream_block_digest_hex(ctx, 0u, dig0) == PUDN_PLAYER_OK);
  server_args pargs = { peer_fd, ctx, 1 };
  assert(pthread_create(&th, NULL, peer_worker, &pargs) == 0);

  uint8_t fetched[16384];
  size_t fetched_len = 0u;
  assert(pudn_peer_fetch_block("127.0.0.1", peer_port, dig0, fetched, sizeof(fetched), &fetched_len) == PUDN_PLAYER_OK);
  assert(fetched_len == 16384u);
  pthread_join(th, NULL);
  close(peer_fd);
  printf("  [OK] Live POSIX TCP peer block exchange (%zu bytes verified against SHA-256)\n", fetched_len);

  /* 4. Corrupt block tamper rejection */
  assert(pudn_stream_corrupt_source_block_for_test(ctx, 3u) == PUDN_PLAYER_OK);
  uint8_t dummy[1024];
  size_t dummy_len = 0u;
  assert(pudn_stream_read_range(ctx, 3u * 16384u, sizeof(dummy), dummy, &dummy_len) == PUDN_PLAYER_ERR_INTEGRITY);
  assert(pudn_stream_get_stats(ctx, &st) == PUDN_PLAYER_OK);
  assert(st.corrupt_rejected == 1u);
  printf("  [OK] Corrupt block rejected before streaming (corrupt_rejected=%u)\n", st.corrupt_rejected);

  pudn_stream_close(ctx);
  printf("ALL C11 PLAYER, HTTP 206, AND TCP PEER VERIFICATION CHECKS PASSED.\n");
  return 0;
}
