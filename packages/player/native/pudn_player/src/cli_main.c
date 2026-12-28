/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Standalone native C11 CLI server launching the PUDN universal HTTP 206
 * media and file player with optional subtitle track and LAN casting bind.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pudn_player.h"

int main(int argc, char **argv) {
  if (argc < 2) {
    fprintf(
      stderr,
      "Usage: %s <any-file> [--pudn <descriptor.pudn>] [--sub <subs.srt|vtt>] [--port <8765>] [--lan]\n",
      argv[0]
    );
    return 1;
  }

  const char *media_path = argv[1];
  const char *pudn_path = NULL;
  const char *sub_path = NULL;
  uint16_t port = PUDN_PLAYER_DEFAULT_HTTP_PORT;
  int32_t allow_lan = 0;

  for (int i = 2; i < argc; ++i) {
    if (strcmp(argv[i], "--pudn") == 0 && i + 1 < argc) {
      pudn_path = argv[++i];
    } else if (strcmp(argv[i], "--sub") == 0 && i + 1 < argc) {
      sub_path = argv[++i];
    } else if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
      port = (uint16_t)atoi(argv[++i]);
    } else if (strcmp(argv[i], "--lan") == 0) {
      allow_lan = 1;
    }
  }

  pudn_stream_ctx *ctx = pudn_stream_open_file(media_path, pudn_path, PUDN_PLAYER_DEFAULT_BLOCK_BYTES);
  if (ctx == NULL) {
    fprintf(stderr, "Failed opening file: %s\n", media_path);
    return 1;
  }
  if (sub_path != NULL && pudn_stream_attach_subtitle_file(ctx, sub_path) != PUDN_PLAYER_OK) {
    fprintf(stderr, "Warning: could not attach subtitle file: %s\n", sub_path);
  }

  uint16_t bound = 0u;
  int32_t fd = pudn_http_listen_addr(port, allow_lan, &bound);
  if (fd < 0) {
    fprintf(stderr, "Failed binding HTTP listener on port %u\n", (unsigned)port);
    pudn_stream_close(ctx);
    return 1;
  }

  pudn_media_info media;
  (void)pudn_stream_get_media_info(ctx, &media);
  const char *host = allow_lan ? PUDN_PLAYER_LAN_HOST : PUDN_PLAYER_LOOPBACK_HOST;
  printf("PUDN Universal C11 Player listening on http://%s:%u/\n", host, (unsigned)bound);
  printf("  File       : %s (%s, %s, kind=%s, browserPlayable=%d)\n",
         media.filename, media.mime_type, media.container,
         pudn_media_kind_name(media.kind), (int)media.browser_playable);
  printf("  Stream URL : http://%s:%u%s%s\n",
         host, (unsigned)bound, PUDN_PLAYER_ROUTE_STREAM, media.filename);
  printf("  Share link : %s\n", pudn_stream_share_link(ctx));
  fflush(stdout);

  (void)pudn_http_run_loop(fd, ctx);
  pudn_stream_close(ctx);
  return 0;
}
