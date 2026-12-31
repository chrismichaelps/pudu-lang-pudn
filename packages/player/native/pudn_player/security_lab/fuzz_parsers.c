/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Coverage-guided libFuzzer harness (LLVMFuzzerTestOneInput) for every
 * untrusted native parser in libpudn_accel and libpudn_player:
 *   - ISO-BMFF MP4 box inspector (pudn_mp4_probe_buf)
 *   - Universal format-agnostic media prober (pudn_media_probe_buf)
 *   - On-the-fly SRT-to-WebVTT converter (pudn_subtitle_srt_to_vtt)
 *   - Bounded LZ77 decompressor (pudn_accel_lz_decompress)
 *   - Content-defined FastCDC scanner (pudn_accel_fastcdc_cut)
 *   - Strict JSON, descriptors, and share links (pudn_descriptor_parse, pudn_uri_parse)
 *   - HTTP request reader (pudn_http_read_request)
 *
 * Build with libFuzzer (Linux/LLVM):
 *   clang -std=c11 -O1 -g -fsanitize=fuzzer,address,undefined ... fuzz_parsers.c
 * Build standalone corpus driver (macOS/any C11 compiler):
 *   clang -std=c11 -O1 -g -DPUDN_FUZZ_STANDALONE -fsanitize=undefined ... fuzz_parsers.c
 */
#define _POSIX_C_SOURCE 200809L
#include <dirent.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include "pudn_accel.h"
#include "pudn_format.h"
#include "pudn_http.h"
#include "pudn_player.h"

#define FUZZ_MAX_INPUT_BYTES 65536u
#define FUZZ_VTT_OUT_CAP 8192u
#define FUZZ_LZ_OUT_CAP 4096
#define FUZZ_HTTP_BYTES 4096u /* Always fits a socket buffer, so writing never blocks */
#define FUZZ_BODY_BYTES 1024u

/* Whatever parses must encode, and must parse to the same bytes again */
static void fuzz_descriptor(const char *text, size_t size) {
  pudn_descriptor *desc = NULL;

  if (pudn_descriptor_parse(text, size, &desc) != PUDN_PLAYER_OK) {
    return;
  }

  pudn_buf first = { NULL, 0u, 0u, 0 };

  if (desc->block_size > 0u && pudn_descriptor_encode(desc, &first) == PUDN_PLAYER_OK) {
    pudn_descriptor *again = NULL;
    pudn_buf second = { NULL, 0u, 0u, 0 };

    if (pudn_descriptor_parse(first.data, first.len, &again) != PUDN_PLAYER_OK ||
        pudn_descriptor_encode(again, &second) != PUDN_PLAYER_OK || strcmp(first.data, second.data) != 0) {
      abort();
    }

    pudn_descriptor_free(again);
    pudn_buf_free(&second);
  }

  pudn_buf_free(&first);
  pudn_descriptor_free(desc);
}

static void fuzz_link(const char *text) {
  pudn_parsed_uri uri;
  pudn_buf link = { NULL, 0u, 0u, 0 };

  if (pudn_uri_parse(text, &uri) == PUDN_PLAYER_OK) {
    pudn_parsed_uri back;

    if (pudn_link_format(&uri, &link) != PUDN_PLAYER_OK || pudn_uri_parse(link.data, &back) != PUDN_PLAYER_OK ||
        strcmp(uri.name, back.name) != 0 || uri.peer_count != back.peer_count || uri.relay_count != back.relay_count) {
      abort();
    }
  }

  pudn_buf_free(&link);
}

static void fuzz_http(const uint8_t *data, size_t size) {
  int fds[2];
  pudn_http_request req;
  size_t len = size < FUZZ_HTTP_BYTES ? size : FUZZ_HTTP_BYTES;

  if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0) {
    return;
  }

  if (write(fds[0], data, len) == (ssize_t)len) {
    (void)shutdown(fds[0], SHUT_WR);
    (void)pudn_http_read_request(fds[1], FUZZ_BODY_BYTES, &req);
    pudn_http_request_free(&req);
  }

  close(fds[0]);
  close(fds[1]);
}

/*
 * NAME
 *     LLVMFuzzerTestOneInput - coverage-guided fuzz target for PUDN parsers
 *
 * SYNOPSIS
 *     int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);
 *
 * DESCRIPTION
 *     Exercises every untrusted C11 parser against an arbitrary byte buffer
 *     without crashing, leaking memory, or triggering undefined behavior.
 *
 * RETURN VALUE
 *     Always returns 0 as required by the libFuzzer harness contract.
 */
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  if (data == NULL || size == 0u) {
    return 0;
  }

  size_t clamped = (size > FUZZ_MAX_INPUT_BYTES) ? FUZZ_MAX_INPUT_BYTES : size;

  pudn_mp4_info mp4;

  (void)pudn_mp4_probe_buf(data, clamped, &mp4);

  pudn_media_info mi;

  (void)pudn_media_probe_buf(data, clamped, "fuzz_input.bin", &mi);

  char vtt_out[FUZZ_VTT_OUT_CAP];
  size_t vtt_len = 0u;

  (void)pudn_subtitle_srt_to_vtt(data, clamped, vtt_out, sizeof(vtt_out), &vtt_len);

  uint8_t *sa = (uint8_t *)(uintptr_t)pudn_accel_stage_a((int32_t)clamped);

  if (sa != NULL) {
    memcpy(sa, data, clamped);
    (void)pudn_accel_lz_decompress((int32_t)clamped, FUZZ_LZ_OUT_CAP);
    (void)pudn_accel_fastcdc_cut((int32_t)clamped, 0, 64, 256, 1024);
  }

  char *text = (char *)malloc(clamped + 1u);

  if (text != NULL) {
    memcpy(text, data, clamped);
    text[clamped] = '\0';
    fuzz_descriptor(text, clamped);
    fuzz_link(text);
    free(text);
  }

  fuzz_http(data, clamped);

  return 0;
}

#ifdef PUDN_FUZZ_STANDALONE
int main(int argc, char **argv) {
  const char *dir_path = (argc > 1) ? argv[1]
    : "packages/player/native/pudn_player/security_lab/corpus";
  DIR *dir = opendir(dir_path);

  if (dir == NULL) {
    fprintf(stderr, "Unable to open corpus directory: %s\n", dir_path);

    return 1;
  }

  int replayed = 0;
  struct dirent *ent = NULL;

  while ((ent = readdir(dir)) != NULL) {
    if (ent->d_name[0] == '.') {
      continue;
    }

    char path[512];
    int n = snprintf(path, sizeof(path), "%s/%s", dir_path, ent->d_name);

    if (n <= 0 || (size_t)n >= sizeof(path)) {
      continue;
    }

    FILE *fp = fopen(path, "rb");

    if (fp == NULL) {
      continue;
    }

    uint8_t buf[FUZZ_MAX_INPUT_BYTES];
    size_t got = fread(buf, 1u, sizeof(buf), fp);

    fclose(fp);
    LLVMFuzzerTestOneInput(buf, got);
    ++replayed;
  }

  closedir(dir);

  if (replayed < 3) {
    fprintf(stderr, "Expected at least 3 corpus files, replayed %d\n", replayed);

    return 1;
  }

  printf("  [OK] P0-FUZZ-01: LLVMFuzzerTestOneInput replayed %d corpus seeds across every parser cleanly\n",
         replayed);

  return 0;
}
#endif
