/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pudn_player.h"

typedef int (*pudn_media_match_fn)(const uint8_t *data, size_t len, const char *filename);
typedef void (*pudn_media_enrich_fn)(const uint8_t *data, size_t len, pudn_media_info *out);

typedef struct {
  int32_t kind;
  int32_t browser_playable;
  int32_t is_faststart;
  const char *mime_type;
  const char *container;
  pudn_media_match_fn match;
  pudn_media_enrich_fn enrich;
} pudn_media_factory_spec;

typedef struct {
  int32_t kind;
  const char *name;
} pudn_kind_label;

static const pudn_kind_label KIND_LABEL_TABLE[] = {
  { PUDN_MEDIA_UNKNOWN,  "unknown"  },
  { PUDN_MEDIA_VIDEO,    "video"    },
  { PUDN_MEDIA_AUDIO,    "audio"    },
  { PUDN_MEDIA_IMAGE,    "image"    },
  { PUDN_MEDIA_DOCUMENT, "document" },
  { PUDN_MEDIA_SUBTITLE, "subtitle" },
  { PUDN_MEDIA_BINARY,   "binary"   }
};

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

static int is_isobmff(const uint8_t *data, size_t len) {
  return len >= 12u && memcmp(data + 4, "ftyp", 4) == 0;
}

static int is_ebml(const uint8_t *data, size_t len) {
  return len >= 4u && data[0] == 0x1Au && data[1] == 0x45u &&
         data[2] == 0xDFu && data[3] == 0xA3u;
}

static int is_riff_fourcc(const uint8_t *data, size_t len, const char fourcc[4]) {
  return len >= 12u && memcmp(data, "RIFF", 4) == 0 && memcmp(data + 8, fourcc, 4) == 0;
}

static int match_isobmff_m4a(const uint8_t *d, size_t l, const char *f) { return is_isobmff(d, l) && has_ext_ci(f, ".m4a"); }

static int match_isobmff_mov(const uint8_t *d, size_t l, const char *f) { return is_isobmff(d, l) && has_ext_ci(f, ".mov"); }

static int match_isobmff_any(const uint8_t *d, size_t l, const char *f) { (void)f; return is_isobmff(d, l); }

static int match_webm(const uint8_t *d, size_t l, const char *f)        { return is_ebml(d, l) && has_ext_ci(f, ".webm"); }

static int match_mkv(const uint8_t *d, size_t l, const char *f)         { (void)f; return is_ebml(d, l); }

static int match_flac(const uint8_t *d, size_t l, const char *f)        { (void)f; return l >= 4u && memcmp(d, "fLaC", 4) == 0; }

static int match_ogv(const uint8_t *d, size_t l, const char *f)         { return l >= 4u && memcmp(d, "OggS", 4) == 0 && has_ext_ci(f, ".ogv"); }

static int match_ogg(const uint8_t *d, size_t l, const char *f)         { (void)f; return l >= 4u && memcmp(d, "OggS", 4) == 0; }

static int match_wav(const uint8_t *d, size_t l, const char *f)         { (void)f; return is_riff_fourcc(d, l, "WAVE"); }

static int match_webp(const uint8_t *d, size_t l, const char *f)        { (void)f; return is_riff_fourcc(d, l, "WEBP"); }

static int match_avi(const uint8_t *d, size_t l, const char *f)         { (void)f; return is_riff_fourcc(d, l, "AVI "); }

static int match_mp3(const uint8_t *d, size_t l, const char *f)         { return (l >= 3u && memcmp(d, "ID3", 3) == 0) || (l >= 2u && d[0] == 0xFFu && (d[1] & 0xE0u) == 0xE0u) || has_ext_ci(f, ".mp3"); }

static int match_png(const uint8_t *d, size_t l, const char *f)         { (void)f; return l >= 8u && d[0] == 0x89u && memcmp(d + 1, "PNG", 3) == 0; }

static int match_jpeg(const uint8_t *d, size_t l, const char *f)        { (void)f; return l >= 3u && d[0] == 0xFFu && d[1] == 0xD8u && d[2] == 0xFFu; }

static int match_gif(const uint8_t *d, size_t l, const char *f)         { (void)f; return l >= 6u && (memcmp(d, "GIF89a", 6) == 0 || memcmp(d, "GIF87a", 6) == 0); }

static int match_pdf(const uint8_t *d, size_t l, const char *f)         { (void)f; return l >= 5u && memcmp(d, "%PDF-", 5) == 0; }

static int match_vtt(const uint8_t *d, size_t l, const char *f)         { return (l >= 6u && memcmp(d, "WEBVTT", 6) == 0) || has_ext_ci(f, ".vtt"); }

static int match_srt(const uint8_t *d, size_t l, const char *f)         { (void)d; (void)l; return has_ext_ci(f, ".srt"); }

static int match_text(const uint8_t *d, size_t l, const char *f)        { (void)d; (void)l; return has_ext_ci(f, ".txt") || has_ext_ci(f, ".md"); }

static int match_json(const uint8_t *d, size_t l, const char *f)        { (void)d; (void)l; return has_ext_ci(f, ".json"); }

static void enrich_isobmff(const uint8_t *data, size_t len, pudn_media_info *out) {
  pudn_mp4_info box_info;

  if (pudn_mp4_probe_buf(data, len, &box_info) == PUDN_PLAYER_OK) {
    out->is_faststart = box_info.is_faststart;
    out->duration_ms = box_info.duration_ms;
  }
}

static const pudn_media_factory_spec MEDIA_FACTORY_TABLE[] = {
  { PUDN_MEDIA_AUDIO,    1, 0, "audio/mp4",               "m4a",  match_isobmff_m4a, enrich_isobmff },
  { PUDN_MEDIA_VIDEO,    1, 0, "video/quicktime",         "mov",  match_isobmff_mov, enrich_isobmff },
  { PUDN_MEDIA_VIDEO,    1, 0, "video/mp4",               "mp4",  match_isobmff_any, enrich_isobmff },
  { PUDN_MEDIA_VIDEO,    1, 1, "video/webm",              "webm", match_webm,        NULL           },
  { PUDN_MEDIA_VIDEO,    0, 1, "video/x-matroska",        "mkv",  match_mkv,         NULL           },
  { PUDN_MEDIA_AUDIO,    1, 1, "audio/flac",              "flac", match_flac,        NULL           },
  { PUDN_MEDIA_VIDEO,    1, 1, "video/ogg",               "ogv",  match_ogv,         NULL           },
  { PUDN_MEDIA_AUDIO,    1, 1, "audio/ogg",               "ogg",  match_ogg,         NULL           },
  { PUDN_MEDIA_AUDIO,    1, 1, "audio/wav",               "wav",  match_wav,         NULL           },
  { PUDN_MEDIA_IMAGE,    1, 0, "image/webp",              "webp", match_webp,        NULL           },
  { PUDN_MEDIA_VIDEO,    0, 0, "video/x-msvideo",         "avi",  match_avi,         NULL           },
  { PUDN_MEDIA_AUDIO,    1, 1, "audio/mpeg",              "mp3",  match_mp3,         NULL           },
  { PUDN_MEDIA_IMAGE,    1, 0, "image/png",               "png",  match_png,         NULL           },
  { PUDN_MEDIA_IMAGE,    1, 0, "image/jpeg",              "jpeg", match_jpeg,        NULL           },
  { PUDN_MEDIA_IMAGE,    1, 0, "image/gif",               "gif",  match_gif,         NULL           },
  { PUDN_MEDIA_DOCUMENT, 1, 0, "application/pdf",         "pdf",  match_pdf,         NULL           },
  { PUDN_MEDIA_SUBTITLE, 1, 0, "text/vtt; charset=utf-8", "vtt",  match_vtt,         NULL           },
  { PUDN_MEDIA_SUBTITLE, 1, 0, "text/plain; charset=utf-8","srt", match_srt,         NULL           },
  { PUDN_MEDIA_DOCUMENT, 1, 0, "text/plain; charset=utf-8","text",match_text,        NULL           },
  { PUDN_MEDIA_DOCUMENT, 1, 0, "application/json",        "json", match_json,        NULL           }
};

static const pudn_media_factory_spec DEFAULT_BINARY_SPEC = {
  PUDN_MEDIA_BINARY, 0, 0, "application/octet-stream", "binary", NULL, NULL
};

/* Extensions whose name differs from the container label in the factory table */
static const struct { const char *ext; const char *container; } EXTENSION_ALIASES[] = {
  { ".m4v", "mp4" }, { ".jpg", "jpeg" }, { ".oga", "ogg" }, { ".txt", "text" }, { ".md", "text" }
};

static const pudn_media_factory_spec *spec_from_extension(const char *filename) {
  const char *dot = strrchr(filename, '.');

  if (dot == NULL) {
    return NULL;
  }

  const char *container = dot + 1;

  for (size_t i = 0u; i < sizeof(EXTENSION_ALIASES) / sizeof(EXTENSION_ALIASES[0]); ++i) {
    if (has_ext_ci(filename, EXTENSION_ALIASES[i].ext)) {
      container = EXTENSION_ALIASES[i].container;
    }
  }

  for (size_t i = 0u; i < sizeof(MEDIA_FACTORY_TABLE) / sizeof(MEDIA_FACTORY_TABLE[0]); ++i) {
    char ext[20];
    char wanted[20];

    snprintf(ext, sizeof(ext), ".%s", MEDIA_FACTORY_TABLE[i].container);
    snprintf(wanted, sizeof(wanted), ".%s", container);

    if (has_ext_ci(wanted, ext)) {
      return &MEDIA_FACTORY_TABLE[i];
    }
  }

  return NULL;
}

static void apply_factory_spec(
  const pudn_media_factory_spec *spec,
  const uint8_t *data,
  size_t len,
  pudn_media_info *out
) {
  out->kind = spec->kind;
  out->browser_playable = spec->browser_playable;
  out->is_faststart = spec->is_faststart;
  copy_str(out->mime_type, sizeof(out->mime_type), spec->mime_type);
  copy_str(out->container, sizeof(out->container), spec->container);

  if (spec->enrich != NULL) {
    spec->enrich(data, len, out);
  }
}

/*
 * NAME
 *      pudn_media_kind_name - resolve a pudn_media_kind code to its string label
 *
 * SYNOPSIS
 *      const char *pudn_media_kind_name(int32_t kind);
 *
 * DESCRIPTION
 *      Looks up kind in KIND_LABEL_TABLE and returns a canonical lowercase
 *      label suitable for JSON telemetry and UI renderer dispatch.
 *
 * RETURN VALUE
 *      Returns a static NUL-terminated label string ("unknown" if unrecognized).
 */
const char *pudn_media_kind_name(int32_t kind) {
  size_t count = sizeof(KIND_LABEL_TABLE) / sizeof(KIND_LABEL_TABLE[0]);

  for (size_t i = 0u; i < count; ++i) {
    if (KIND_LABEL_TABLE[i].kind == kind) {
      return KIND_LABEL_TABLE[i].name;
    }
  }

  return "unknown";
}

/*
 * NAME
 *      pudn_media_probe_buf - classify media container and MIME type via factory table
 *
 * SYNOPSIS
 *      int32_t pudn_media_probe_buf(const uint8_t *data, size_t len,
 *                                   const char *filename,
 *                                   pudn_media_info *out);
 *
 * DESCRIPTION
 *      Evaluates MEDIA_FACTORY_TABLE in priority order against the byte prefix
 *      and filename, applying the first matching descriptor and any container
 *      enrichment hook. With no bytes to inspect the file extension decides.
 *      Falls back to DEFAULT_BINARY_SPEC when no entry matches.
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
  out->file_size = (uint64_t)len;
  copy_str(out->filename, sizeof(out->filename), base_name(filename));

  size_t count = sizeof(MEDIA_FACTORY_TABLE) / sizeof(MEDIA_FACTORY_TABLE[0]);

  for (size_t i = 0u; i < count; ++i) {
    if (MEDIA_FACTORY_TABLE[i].match(data, len, out->filename)) {
      apply_factory_spec(&MEDIA_FACTORY_TABLE[i], data, len, out);

      return PUDN_PLAYER_OK;
    }
  }

  const pudn_media_factory_spec *named = len == 0u ? spec_from_extension(out->filename) : NULL;

  apply_factory_spec(named != NULL ? named : &DEFAULT_BINARY_SPEC, data, len, out);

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
