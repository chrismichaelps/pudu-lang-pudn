/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pudn_player.h"

static void copy_str(char *dst, size_t dst_len, const char *src) {
  if (dst_len == 0u) {
    return;
  }
  size_t n = strlen(src);
  if (n >= dst_len) {
    n = dst_len - 1u;
  }
  memcpy(dst, src, n);
  dst[n] = '\0';
}

static const char *base_name(const char *path) {
  if (path == NULL) {
    return "object.bin";
  }
  const char *slash = strrchr(path, '/');
  return slash != NULL ? slash + 1 : path;
}

static int has_ext_ci(const char *name, const char *ext) {
  if (name == NULL || ext == NULL) {
    return 0;
  }
  const char *dot = strrchr(name, '.');
  if (dot == NULL) {
    return 0;
  }
  while (*dot != '\0' && *ext != '\0') {
    if (tolower((unsigned char)*dot) != tolower((unsigned char)*ext)) {
      return 0;
    }
    ++dot;
    ++ext;
  }
  return *dot == '\0' && *ext == '\0';
}

/*
 * NAME
 *      pudn_media_probe_buf - classify media container and MIME type from bytes
 *
 * SYNOPSIS
 *      int32_t pudn_media_probe_buf(const uint8_t *data, size_t len,
 *                                   const char *filename,
 *                                   pudn_media_info *out);
 *
 * DESCRIPTION
 *      Inspects magic byte signatures (ISO-BMFF MP4/MOV, EBML WebM/MKV,
 *      ID3/MPEG MP3, FLAC, Ogg, RIFF WAVE/WEBP, PNG, JPEG, GIF, PDF, WebVTT)
 *      with filename extension fallback. Sets MIME type, media kind,
 *      faststart readiness, and whether standard browser elements can decode
 *      the container directly or should offer external player handoff.
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK on success, or PUDN_PLAYER_ERR_ARG on invalid
 *      arguments.
 */
int32_t pudn_media_probe_buf(
  const uint8_t *data,
  size_t len,
  const char *filename,
  pudn_media_info *out
) {
  if (out == NULL || (data == NULL && len > 0u)) {
    return PUDN_PLAYER_ERR_ARG;
  }
  memset(out, 0, sizeof(*out));
  out->kind = PUDN_MEDIA_BINARY;
  out->file_size = (uint64_t)len;
  copy_str(out->mime_type, sizeof(out->mime_type), "application/octet-stream");
  copy_str(out->container, sizeof(out->container), "binary");
  copy_str(out->filename, sizeof(out->filename), base_name(filename));

  /* ISO-BMFF MP4 / M4V / MOV / M4A */
  if (len >= 12u && memcmp(data + 4, "ftyp", 4) == 0) {
    pudn_mp4_info mp4;
    if (pudn_mp4_probe_buf(data, len, &mp4) == PUDN_PLAYER_OK) {
      out->is_faststart = mp4.is_faststart;
      out->duration_ms = mp4.duration_ms;
    }
    if (has_ext_ci(out->filename, ".m4a")) {
      out->kind = PUDN_MEDIA_AUDIO;
      out->browser_playable = 1;
      copy_str(out->mime_type, sizeof(out->mime_type), "audio/mp4");
      copy_str(out->container, sizeof(out->container), "m4a");
    } else if (has_ext_ci(out->filename, ".mov")) {
      out->kind = PUDN_MEDIA_VIDEO;
      out->browser_playable = 1;
      copy_str(out->mime_type, sizeof(out->mime_type), "video/quicktime");
      copy_str(out->container, sizeof(out->container), "mov");
    } else {
      out->kind = PUDN_MEDIA_VIDEO;
      out->browser_playable = 1;
      copy_str(out->mime_type, sizeof(out->mime_type), "video/mp4");
      copy_str(out->container, sizeof(out->container), "mp4");
    }
    return PUDN_PLAYER_OK;
  }

  /* EBML header: WebM or Matroska MKV */
  if (len >= 4u && data[0] == 0x1Au && data[1] == 0x45u && data[2] == 0xDFu && data[3] == 0xA3u) {
    out->kind = PUDN_MEDIA_VIDEO;
    out->is_faststart = 1;
    if (has_ext_ci(out->filename, ".webm")) {
      out->browser_playable = 1;
      copy_str(out->mime_type, sizeof(out->mime_type), "video/webm");
      copy_str(out->container, sizeof(out->container), "webm");
    } else {
      out->browser_playable = 0; /* External player recommended for MKV codecs */
      copy_str(out->mime_type, sizeof(out->mime_type), "video/x-matroska");
      copy_str(out->container, sizeof(out->container), "mkv");
    }
    return PUDN_PLAYER_OK;
  }

  /* FLAC audio */
  if (len >= 4u && memcmp(data, "fLaC", 4) == 0) {
    out->kind = PUDN_MEDIA_AUDIO;
    out->browser_playable = 1;
    out->is_faststart = 1;
    copy_str(out->mime_type, sizeof(out->mime_type), "audio/flac");
    copy_str(out->container, sizeof(out->container), "flac");
    return PUDN_PLAYER_OK;
  }

  /* Ogg container (Vorbis, Opus, Theora) */
  if (len >= 4u && memcmp(data, "OggS", 4) == 0) {
    out->kind = has_ext_ci(out->filename, ".ogv") ? PUDN_MEDIA_VIDEO : PUDN_MEDIA_AUDIO;
    out->browser_playable = 1;
    out->is_faststart = 1;
    copy_str(out->mime_type, sizeof(out->mime_type),
             out->kind == PUDN_MEDIA_VIDEO ? "video/ogg" : "audio/ogg");
    copy_str(out->container, sizeof(out->container), "ogg");
    return PUDN_PLAYER_OK;
  }

  /* RIFF WAVE / WEBP / AVI */
  if (len >= 12u && memcmp(data, "RIFF", 4) == 0) {
    if (memcmp(data + 8, "WAVE", 4) == 0) {
      out->kind = PUDN_MEDIA_AUDIO;
      out->browser_playable = 1;
      out->is_faststart = 1;
      copy_str(out->mime_type, sizeof(out->mime_type), "audio/wav");
      copy_str(out->container, sizeof(out->container), "wav");
      return PUDN_PLAYER_OK;
    }
    if (memcmp(data + 8, "WEBP", 4) == 0) {
      out->kind = PUDN_MEDIA_IMAGE;
      out->browser_playable = 1;
      copy_str(out->mime_type, sizeof(out->mime_type), "image/webp");
      copy_str(out->container, sizeof(out->container), "webp");
      return PUDN_PLAYER_OK;
    }
    if (memcmp(data + 8, "AVI ", 4) == 0) {
      out->kind = PUDN_MEDIA_VIDEO;
      out->browser_playable = 0;
      copy_str(out->mime_type, sizeof(out->mime_type), "video/x-msvideo");
      copy_str(out->container, sizeof(out->container), "avi");
      return PUDN_PLAYER_OK;
    }
  }

  /* MP3 (ID3 tag or MPEG frame sync) */
  if ((len >= 3u && memcmp(data, "ID3", 3) == 0) ||
      (len >= 2u && data[0] == 0xFFu && (data[1] & 0xE0u) == 0xE0u) ||
      has_ext_ci(out->filename, ".mp3")) {
    out->kind = PUDN_MEDIA_AUDIO;
    out->browser_playable = 1;
    out->is_faststart = 1;
    copy_str(out->mime_type, sizeof(out->mime_type), "audio/mpeg");
    copy_str(out->container, sizeof(out->container), "mp3");
    return PUDN_PLAYER_OK;
  }

  /* PNG / JPEG / GIF images */
  if (len >= 8u && data[0] == 0x89u && memcmp(data + 1, "PNG", 3) == 0) {
    out->kind = PUDN_MEDIA_IMAGE;
    out->browser_playable = 1;
    copy_str(out->mime_type, sizeof(out->mime_type), "image/png");
    copy_str(out->container, sizeof(out->container), "png");
    return PUDN_PLAYER_OK;
  }
  if (len >= 3u && data[0] == 0xFFu && data[1] == 0xD8u && data[2] == 0xFFu) {
    out->kind = PUDN_MEDIA_IMAGE;
    out->browser_playable = 1;
    copy_str(out->mime_type, sizeof(out->mime_type), "image/jpeg");
    copy_str(out->container, sizeof(out->container), "jpeg");
    return PUDN_PLAYER_OK;
  }
  if (len >= 6u && (memcmp(data, "GIF89a", 6) == 0 || memcmp(data, "GIF87a", 6) == 0)) {
    out->kind = PUDN_MEDIA_IMAGE;
    out->browser_playable = 1;
    copy_str(out->mime_type, sizeof(out->mime_type), "image/gif");
    copy_str(out->container, sizeof(out->container), "gif");
    return PUDN_PLAYER_OK;
  }

  /* PDF document */
  if (len >= 5u && memcmp(data, "%PDF-", 5) == 0) {
    out->kind = PUDN_MEDIA_DOCUMENT;
    out->browser_playable = 1;
    copy_str(out->mime_type, sizeof(out->mime_type), "application/pdf");
    copy_str(out->container, sizeof(out->container), "pdf");
    return PUDN_PLAYER_OK;
  }

  /* Subtitles */
  if ((len >= 6u && memcmp(data, "WEBVTT", 6) == 0) || has_ext_ci(out->filename, ".vtt")) {
    out->kind = PUDN_MEDIA_SUBTITLE;
    out->browser_playable = 1;
    copy_str(out->mime_type, sizeof(out->mime_type), "text/vtt; charset=utf-8");
    copy_str(out->container, sizeof(out->container), "vtt");
    return PUDN_PLAYER_OK;
  }
  if (has_ext_ci(out->filename, ".srt")) {
    out->kind = PUDN_MEDIA_SUBTITLE;
    out->browser_playable = 1;
    copy_str(out->mime_type, sizeof(out->mime_type), "text/plain; charset=utf-8");
    copy_str(out->container, sizeof(out->container), "srt");
    return PUDN_PLAYER_OK;
  }

  /* Fallback extension check for plain text or JSON */
  if (has_ext_ci(out->filename, ".txt") || has_ext_ci(out->filename, ".md")) {
    out->kind = PUDN_MEDIA_DOCUMENT;
    out->browser_playable = 1;
    copy_str(out->mime_type, sizeof(out->mime_type), "text/plain; charset=utf-8");
    copy_str(out->container, sizeof(out->container), "text");
    return PUDN_PLAYER_OK;
  }
  if (has_ext_ci(out->filename, ".json")) {
    out->kind = PUDN_MEDIA_DOCUMENT;
    out->browser_playable = 1;
    copy_str(out->mime_type, sizeof(out->mime_type), "application/json");
    copy_str(out->container, sizeof(out->container), "json");
    return PUDN_PLAYER_OK;
  }

  return PUDN_PLAYER_OK;
}

/*
 * NAME
 *      pudn_media_probe_file - classify any local file for PUDN streaming
 *
 * SYNOPSIS
 *      int32_t pudn_media_probe_file(const char *path, pudn_media_info *out);
 *
 * DESCRIPTION
 *      Reads the file at path and delegates to pudn_media_probe_buf to detect
 *      MIME type, container kind, faststart status, and playback capabilities.
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK on success, or an error code on I/O failure.
 */
int32_t pudn_media_probe_file(const char *path, pudn_media_info *out) {
  if (path == NULL || out == NULL) {
    return PUDN_PLAYER_ERR_ARG;
  }
  FILE *fp = fopen(path, "rb");
  if (fp == NULL) {
    return PUDN_PLAYER_ERR_IO;
  }
  if (fseek(fp, 0, SEEK_END) != 0) {
    fclose(fp);
    return PUDN_PLAYER_ERR_IO;
  }
  long sz = ftell(fp);
  if (sz < 0) {
    fclose(fp);
    return PUDN_PLAYER_ERR_IO;
  }
  rewind(fp);

  size_t len = (size_t)sz;
  uint8_t *buf = len > 0u ? (uint8_t *)malloc(len) : NULL;
  if (len > 0u && buf == NULL) {
    fclose(fp);
    return PUDN_PLAYER_ERR_OOM;
  }
  if (len > 0u && fread(buf, 1u, len, fp) != len) {
    free(buf);
    fclose(fp);
    return PUDN_PLAYER_ERR_IO;
  }
  fclose(fp);

  int32_t rc = pudn_media_probe_buf(buf, len, path, out);
  free(buf);
  return rc;
}
