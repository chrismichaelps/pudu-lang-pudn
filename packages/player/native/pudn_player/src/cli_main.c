/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Standalone native C11 CLI server launching the PUDN universal HTTP 206
 * media and file player, multi-file publisher, subtitle converter, and
 * LAN multicast announcer.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pudn_player.h"

int main(int argc, char **argv) {
  if (argc < 2) {
    fprintf(
      stderr,
      "Usage: %s <file-or-dir> [--publish <out.pudn>] [--pudn <descriptor.pudn>] [--sub <subs.srt|vtt>] [--block-size <bytes>] [--port <8765>] [--lan] [--announce] [--dev]\n",
      argv[0]
    );
    return 1;
  }

  const char *input_path = argv[1];
  const char *publish_out = NULL;
  const char *pudn_path = NULL;
  const char *sub_path = NULL;
  uint16_t port = PUDN_PLAYER_DEFAULT_HTTP_PORT;
  uint32_t block_size = 0u;
  int32_t allow_lan = 0;
  int32_t announce_lan = 0;

  for (int i = 2; i < argc; ++i) {
    if (strcmp(argv[i], "--publish") == 0 && i + 1 < argc) {
      publish_out = argv[++i];
    } else if (strcmp(argv[i], "--pudn") == 0 && i + 1 < argc) {
      pudn_path = argv[++i];
    } else if (strcmp(argv[i], "--sub") == 0 && i + 1 < argc) {
      sub_path = argv[++i];
    } else if (strcmp(argv[i], "--block-size") == 0 && i + 1 < argc) {
      block_size = (uint32_t)strtoul(argv[++i], NULL, 10);
    } else if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
      port = (uint16_t)atoi(argv[++i]);
    } else if (strcmp(argv[i], "--lan") == 0) {
      allow_lan = 1;
    } else if (strcmp(argv[i], "--announce") == 0) {
      announce_lan = 1;
    } else if (strcmp(argv[i], "--dev") == 0) {
      pudn_player_set_dev_mode(1);
      fprintf(stderr, "[DEV] Backend dev logging enabled\n");
      fflush(stderr);
    }
  }

  if (publish_out != NULL) {
    pudn_publish_result pub;
    if (pudn_publish_path(input_path, publish_out, block_size, &pub) != PUDN_PLAYER_OK) {
      fprintf(stderr, "Failed publishing path: %s\n", input_path);
      return 1;
    }
    printf("Published PUDN descriptor: %s\n", publish_out);
    printf("  Files      : %u (%llu bytes, %u blocks)\n",
           pub.file_count, (unsigned long long)pub.total_bytes, pub.block_count);
    printf("  Object ID  : %s\n", pub.object_id);
    printf("  Share link : %s\n", pub.share_link);
    if (pudn_path == NULL) {
      pudn_path = publish_out;
    }
  }

  pudn_stream_ctx *ctx = pudn_stream_open_file(input_path, pudn_path, block_size);
  if (ctx == NULL) {
    fprintf(stderr, "Failed opening path: %s\n", input_path);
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

  if (announce_lan) {
    (void)pudn_lan_announce(0u, pudn_stream_object_id(ctx), bound, bound);
  }

  pudn_media_info media;
  (void)pudn_stream_get_media_info(ctx, &media);
  const char *host = allow_lan ? PUDN_PLAYER_LAN_HOST : PUDN_PLAYER_LOOPBACK_HOST;
  printf("PUDN Universal C11 Player listening on http://%s:%u/\n", host, (unsigned)bound);
  printf("  Primary    : %s (%s, %s, kind=%s, files=%u)\n",
         media.filename, media.mime_type, media.container,
         pudn_media_kind_name(media.kind), pudn_stream_file_count(ctx));
  printf("  Stream URL : http://%s:%u%s%s\n",
         host, (unsigned)bound, PUDN_PLAYER_ROUTE_STREAM, media.filename);
  printf("  Share link : %s\n", pudn_stream_share_link(ctx));
  fflush(stdout);

  (void)pudn_http_run_loop(fd, ctx);
  pudn_stream_close(ctx);
  return 0;
}
