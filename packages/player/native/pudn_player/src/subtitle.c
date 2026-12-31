/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 */
#include <string.h>
#include "pudn_player.h"

/*
 * NAME
 *      pudn_subtitle_srt_to_vtt - convert SubRip (.srt) subtitles to WebVTT
 *
 * SYNOPSIS
 *      int32_t pudn_subtitle_srt_to_vtt(const uint8_t *srt, size_t srt_len,
 *                                       char *out_vtt, size_t max_out,
 *                                       size_t *out_len);
 *
 * DESCRIPTION
 *      Converts an SRT buffer into a valid WebVTT document suitable for
 *      HTML5 <track> elements and LAN media receivers. Passes through inputs
 *      that already start with a WEBVTT header, strips UTF-8 BOMs, normalizes
 *      CRLF line endings to LF, and converts SRT timestamp commas (HH:MM:SS,mmm)
 *      to WebVTT dots (HH:MM:SS.mmm).
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK on success, PUDN_PLAYER_ERR_ARG on invalid
 *      pointers or insufficient output capacity.
 */
int32_t pudn_subtitle_srt_to_vtt(
  const uint8_t *srt,
  size_t srt_len,
  char *out_vtt,
  size_t max_out,
  size_t *out_len
) {
  if (srt == NULL || out_vtt == NULL || max_out < 16u) {
    return PUDN_PLAYER_ERR_ARG;
  }

  size_t start = 0u;

  /* Strip optional UTF-8 BOM */
  if (srt_len >= 3u && srt[0] == 0xEFu && srt[1] == 0xBBu && srt[2] == 0xBFu) {
    start = 3u;
  }

  size_t w = 0u;
  int already_vtt = (srt_len - start >= 6u && memcmp(srt + start, "WEBVTT", 6) == 0);

  if (!already_vtt) {
    const char *hdr = "WEBVTT\n\n";
    size_t hlen = strlen(hdr);

    if (hlen + 1u > max_out) {
      return PUDN_PLAYER_ERR_ARG;
    }

    memcpy(out_vtt, hdr, hlen);
    w = hlen;
  }

  size_t i = start;

  while (i < srt_len) {
    size_t line_start = i;

    while (i < srt_len && srt[i] != '\n') {
      ++i;
    }

    size_t line_end = i;

    if (line_end > line_start && srt[line_end - 1u] == '\r') {
      --line_end;
    }

    if (i < srt_len && srt[i] == '\n') {
      ++i;
    }

    size_t line_len = line_end - line_start;
    int is_timing_line = 0;

    for (size_t k = 0u; k + 3u < line_len; ++k) {
      if (srt[line_start + k] == '-' && srt[line_start + k + 1u] == '-' &&
          srt[line_start + k + 2u] == '>') {
        is_timing_line = 1;
        break;
      }
    }

    if (w + line_len + 2u > max_out) {
      return PUDN_PLAYER_ERR_ARG;
    }

    for (size_t k = 0u; k < line_len; ++k) {
      char c = (char)srt[line_start + k];

      if (is_timing_line && c == ',') {
        c = '.'; /* Convert SRT millisecond separator to WebVTT format */
      }

      out_vtt[w++] = c;
    }

    out_vtt[w++] = '\n';
  }

  out_vtt[w] = '\0';

  if (out_len != NULL) {
    *out_len = w;
  }

  return PUDN_PLAYER_OK;
}
