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
#include "options.h"

typedef struct {
  const char *publish_out;
  const char *pudn_path;
  const char *sub_path;
  uint16_t port;
  uint32_t block_size;
  int allow_lan;
  int announce_lan;
  int dev_mode;
} player_options;

static const option_rule OPTIONS[] = {
  { "--publish", OPTION_TEXT, offsetof(player_options, publish_out) },
  { "--pudn", OPTION_TEXT, offsetof(player_options, pudn_path) },
  { "--sub", OPTION_TEXT, offsetof(player_options, sub_path) },
  { "--port", OPTION_U16, offsetof(player_options, port) },
  { "--block-size", OPTION_U32, offsetof(player_options, block_size) },
  { "--lan", OPTION_FLAG, offsetof(player_options, allow_lan) },
  { "--announce", OPTION_FLAG, offsetof(player_options, announce_lan) },
  { "--dev", OPTION_FLAG, offsetof(player_options, dev_mode) }
};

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
  player_options o = { .port = PUDN_PLAYER_DEFAULT_HTTP_PORT };
  const char *bad = options_read(argc, argv, 2, OPTIONS, sizeof(OPTIONS) / sizeof(OPTIONS[0]), &o);

  if (bad != NULL) {
    fprintf(stderr, "Unknown option, or no usable value: %s\n", bad);

    return 1;
  }

  if (o.dev_mode) {
    pudn_player_set_dev_mode(1);
    fprintf(stderr, "[DEV] Backend dev logging enabled\n");
    fflush(stderr);
  }

  if (o.publish_out != NULL) {
    pudn_publish_result pub;

    if (pudn_publish_path(input_path, o.publish_out, o.block_size, &pub) != PUDN_PLAYER_OK) {
      fprintf(stderr, "Failed publishing path: %s\n", input_path);

      return 1;
    }

    printf("Published PUDN descriptor: %s\n", o.publish_out);
    printf("  Files      : %u (%llu bytes, %u blocks)\n",
           pub.file_count, (unsigned long long)pub.total_bytes, pub.block_count);
    printf("  Object ID  : %s\n", pub.object_id);
    printf("  Share link : %s\n", pub.share_link);

    if (o.pudn_path == NULL) {
      o.pudn_path = o.publish_out;
    }
  }

  pudn_stream_ctx *ctx = pudn_stream_open_file(input_path, o.pudn_path, o.block_size);

  if (ctx == NULL) {
    fprintf(stderr, "Failed opening path: %s\n", input_path);

    return 1;
  }

  if (o.sub_path != NULL && pudn_stream_attach_subtitle_file(ctx, o.sub_path) != PUDN_PLAYER_OK) {
    fprintf(stderr, "Warning: could not attach subtitle file: %s\n", o.sub_path);
  }

  uint16_t bound = 0u;
  int32_t fd = pudn_http_listen_addr(o.port, o.allow_lan, &bound);

  if (fd < 0) {
    fprintf(stderr, "Failed binding HTTP listener on port %u\n", (unsigned)o.port);
    pudn_stream_close(ctx);

    return 1;
  }

  if (o.announce_lan) {
    (void)pudn_lan_announce(0u, pudn_stream_object_id(ctx), bound, bound);
  }

  pudn_media_info media;

  (void)pudn_stream_get_media_info(ctx, &media);

  const char *host = o.allow_lan ? PUDN_PLAYER_LAN_HOST : PUDN_PLAYER_LOOPBACK_HOST;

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
