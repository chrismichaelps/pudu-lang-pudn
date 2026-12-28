/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 */
#define _POSIX_C_SOURCE 200112L
#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include "pudn_player.h"

#define HTTP_REQ_BUF_BYTES 8192u
#define HTTP_SOCKET_TIMEOUT_SEC 3
#define HTTP_RANGE_PREFIX "Range: bytes="
#define HTTP_RANGE_PREFIX_LOWER "range: bytes="
#define HTTP_BLOCK_MAP_LIMIT 1024u

typedef struct {
  int cfd;
  const char *method;
  const char *path;
  const char *req;
  pudn_stream_ctx *ctx;
  const pudn_media_info *media;
} http_request_ctx;

typedef int (*http_route_match_fn)(const char *path);
typedef int32_t (*http_route_handler_fn)(const http_request_ctx *h);

typedef struct {
  http_route_match_fn match;
  http_route_handler_fn handle;
} http_route_spec;

static volatile int32_t g_http_dev_mode = 0;

void pudn_player_set_dev_mode(int32_t enabled) {
  g_http_dev_mode = (enabled != 0) ? 1 : 0;
}

int32_t pudn_player_dev_mode(void) {
  return g_http_dev_mode;
}

static const char *PUDN_PLAYER_INDEX_HTML =
  "<!doctype html><html lang=\"en\"><head><meta charset=\"utf-8\">"
  "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
  "<title>PUDN Universal Verified Player</title>"
  "<style>body{font-family:system-ui,sans-serif;background:#0e1116;color:#e6edf3;max-width:860px;margin:2rem auto;padding:0 1rem}"
  ".stage{background:#000;border:1px solid #30363d;border-radius:10px;overflow:hidden;min-height:180px;display:flex;align-items:center;justify-content:center}"
  "video,audio,img,iframe{width:100%;max-height:540px;display:block}"
  ".card{background:#161b22;border:1px solid #30363d;border-radius:10px;padding:1rem;margin-top:1rem}"
  ".row{display:flex;gap:.5rem;flex-wrap:wrap;align-items:center;margin-top:.6rem}"
  "code{font-size:.82rem;word-break:break-all;color:#79c0ff}"
  ".btn{background:#238636;color:#fff;border:0;border-radius:6px;padding:.45rem .85rem;text-decoration:none;font-size:.85rem;cursor:pointer}"
  ".btn.sec{background:#30363d}"
  ".bar{display:flex;gap:1px;margin-top:.6rem;height:14px;overflow:hidden;border-radius:3px}.blk{flex:1;min-width:1px;background:#21262d}.blk.v{background:#3fb950}</style>"
  "</head><body><h1>PUDN Universal Verified Player</h1>"
  "<div class=\"stage\" id=\"stage\">Loading stream...</div>"
  "<div class=\"card\">"
  "<div><strong>File:</strong> <span id=\"fname\">...</span> · <span id=\"mime\">...</span></div>"
  "<div style=\"margin-top:.45rem\"><strong>Share link:</strong> <code id=\"link\">...</code></div>"
  "<div class=\"row\"><a class=\"btn\" id=\"dl\" href=\"/download\">Download Verified File</a>"
  "<button class=\"btn sec\" id=\"audioBtn\" type=\"button\">Toggle Mute</button>"
  "<button class=\"btn sec\" id=\"copyUrl\">Copy Stream URL (External Player / Cast)</button>"
  "<a class=\"btn sec\" href=\"/api/descriptor.pudn\">Download .pudn</a></div>"
  "<div style=\"margin-top:.75rem\"><strong>Telemetry:</strong> <span id=\"stats\">...</span></div>"
  "<div class=\"bar\" id=\"bar\"></div></div>"
  "<script>"
  "let mediaEl=null;"
  "const RENDERERS={"
  "video:(st,u,s)=>{const v=document.createElement('video');v.controls=true;v.autoplay=true;v.muted=false;v.volume=1.0;v.playsInline=true;v.src=u;"
  "if(s.hasSubtitles){const t=document.createElement('track');t.kind='subtitles';t.label='Default';t.src='/subtitles.vtt';t.default=true;v.appendChild(t);}"
  "mediaEl=v;st.appendChild(v);"
  "const p=v.play();if(p&&p.catch){p.catch(()=>{v.muted=true;v.play().catch(()=>{});});}},"
  "audio:(st,u)=>{const a=document.createElement('audio');a.controls=true;a.autoplay=true;a.src=u;mediaEl=a;st.appendChild(a);},"
  "image:(st,u)=>{const im=document.createElement('img');im.src=u;st.appendChild(im);},"
  "document:(st,u)=>{const fr=document.createElement('iframe');fr.src=u;fr.style.height='480px';st.appendChild(fr);}};"
  "let mounted=false;async function poll(){const r=await fetch('/api/status');const s=await r.json();"
  "document.getElementById('fname').textContent=s.filename;"
  "document.getElementById('mime').textContent=s.mimeType+' ('+s.container+')';"
  "document.getElementById('link').textContent=s.shareLink;"
  "document.getElementById('dl').href='/download/'+encodeURIComponent(s.filename);"
  "const streamPath='/stream/'+encodeURIComponent(s.filename);"
  "document.getElementById('copyUrl').onclick=()=>navigator.clipboard.writeText(location.origin+streamPath);"
  "document.getElementById('audioBtn').onclick=()=>{if(mediaEl){mediaEl.muted=!mediaEl.muted;if(!mediaEl.muted){mediaEl.volume=1.0;mediaEl.play().catch(()=>{});}}};"
  "if(!mounted){mounted=true;const st=document.getElementById('stage');st.innerHTML='';"
  "const fn=s.browserPlayable?RENDERERS[s.kindName]:null;"
  "if(fn){fn(st,streamPath,s);}else{const box=document.createElement('div');box.style.padding='1.5rem';box.style.textAlign='center';box.textContent='Container '+s.container+' streams over HTTP 206: '+location.origin+streamPath;st.appendChild(box);}}"
  "document.getElementById('stats').textContent=s.verifiedBlocks+'/'+s.blockCount+' blocks · '+s.bytesStreamed+' B streamed · '+s.seekCount+' seeks · '+s.corruptRejected+' corrupt rejected';"
  "const bar=document.getElementById('bar');bar.innerHTML='';for(const b of s.blockMap){const d=document.createElement('div');d.className='blk'+(b==='1'?' v':'');bar.appendChild(d);}}"
  "poll();setInterval(poll,750);</script></body></html>";

static void write_all(int fd, const void *buf, size_t len) {
  const uint8_t *p = (const uint8_t *)buf;
  size_t off = 0u;
  while (off < len) {
    ssize_t n = send(fd, p + off, len - off, 0);
    if (n <= 0) {
      break;
    }
    off += (size_t)n;
  }
}

/*
 * Parse RFC 9110 single byte-range header.
 * Returns 0 when no Range header is present, 1 on valid single range,
 * or -1 on malformed, multi-range (CVE-2011-3192), inverted, or out-of-bounds.
 */
static int parse_range_header(const char *req, uint64_t total, uint64_t *out_start, uint64_t *out_end) {
  const char *hit = strstr(req, HTTP_RANGE_PREFIX);
  if (hit == NULL) {
    hit = strstr(req, HTTP_RANGE_PREFIX_LOWER);
  }
  if (hit == NULL) {
    return 0;
  }
  if (total == 0u) {
    return -1;
  }
  const char *p = hit + (sizeof(HTTP_RANGE_PREFIX) - 1u);
  const char *eol = strstr(p, "\r\n");
  const char *comma = strchr(p, ',');
  /* Reject overlapping/multi-range lists (CVE-2011-3192 defense) */
  if (comma != NULL && (eol == NULL || comma < eol)) {
    return -1;
  }
  if (*p < '0' || *p > '9') {
    return -1;
  }
  char *dash = NULL;
  unsigned long long start = strtoull(p, &dash, 10);
  if (dash == NULL || *dash != '-' || start >= total) {
    return -1;
  }
  unsigned long long end = total - 1u;
  if (dash[1] >= '0' && dash[1] <= '9') {
    end = strtoull(dash + 1, NULL, 10);
    if (end >= total) {
      end = total - 1u;
    }
  }
  if (end < start) {
    return -1;
  }
  *out_start = (uint64_t)start;
  *out_end = (uint64_t)end;
  return 1;
}

static int http_path_is_safe(const char *path) {
  if (path == NULL || path[0] != '/') {
    return 0;
  }
  if (strstr(path, "..") != NULL || strchr(path, '\\') != NULL) {
    return 0;
  }
  if (strstr(path, "%2e") != NULL || strstr(path, "%2E") != NULL) {
    return 0;
  }
  return 1;
}

static int http_has_smuggling_headers(const char *req) {
  int has_te = (strstr(req, "Transfer-Encoding:") != NULL || strstr(req, "transfer-encoding:") != NULL);
  int has_cl = (strstr(req, "Content-Length:") != NULL || strstr(req, "content-length:") != NULL);
  return has_te && has_cl;
}

static void sanitize_header_token(const char *src, char *dst, size_t cap) {
  if (cap == 0u) {
    return;
  }
  size_t w = 0u;
  for (size_t i = 0u; src != NULL && src[i] != '\0' && w + 1u < cap; ++i) {
    unsigned char c = (unsigned char)src[i];
    if (c >= 0x20u && c < 0x7Fu && c != '"' && c != '\\' && c != ';') {
      dst[w++] = (char)c;
    }
  }
  dst[w] = '\0';
}

static int route_is_index(const char *p)       { return strcmp(p, PUDN_PLAYER_ROUTE_ROOT) == 0 || strcmp(p, PUDN_PLAYER_ROUTE_INDEX) == 0; }
static int route_is_subtitles(const char *p)   { return strcmp(p, PUDN_PLAYER_ROUTE_SUBTITLES) == 0; }
static int route_is_status(const char *p)      { return strcmp(p, PUDN_PLAYER_ROUTE_STATUS) == 0; }
static int route_is_files(const char *p)       { return strcmp(p, PUDN_PLAYER_ROUTE_FILES) == 0; }
static int route_is_peers(const char *p)       { return strcmp(p, PUDN_PLAYER_ROUTE_PEERS) == 0; }
static int route_is_signal_post(const char *p) { return strncmp(p, PUDN_PLAYER_ROUTE_SIGNAL_POST, sizeof(PUDN_PLAYER_ROUTE_SIGNAL_POST) - 1u) == 0; }
static int route_is_signal_poll(const char *p) { return strncmp(p, PUDN_PLAYER_ROUTE_SIGNAL_POLL, sizeof(PUDN_PLAYER_ROUTE_SIGNAL_POLL) - 1u) == 0; }
static int route_is_descriptor(const char *p)  { return strcmp(p, PUDN_PLAYER_ROUTE_DESCRIPTOR) == 0; }
static int route_is_payload(const char *p) {
  return strncmp(p, PUDN_PLAYER_ROUTE_STREAM, sizeof(PUDN_PLAYER_ROUTE_STREAM) - 1u) == 0 ||
         strncmp(p, PUDN_PLAYER_ROUTE_DOWNLOAD, sizeof(PUDN_PLAYER_ROUTE_DOWNLOAD) - 1u) == 0;
}

static int32_t handle_index(const http_request_ctx *h) {
  size_t body_len = strlen(PUDN_PLAYER_INDEX_HTML);
  char hdr[256];
  int hlen = snprintf(
    hdr, sizeof(hdr),
    "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n"
    "Content-Length: %zu\r\nConnection: close\r\n\r\n",
    body_len
  );
  write_all(h->cfd, hdr, (size_t)hlen);
  write_all(h->cfd, PUDN_PLAYER_INDEX_HTML, body_len);
  return PUDN_PLAYER_OK;
}

static int32_t handle_subtitles(const http_request_ctx *h) {
  const char *vtt = pudn_stream_subtitle_vtt(h->ctx);
  size_t vlen = strlen(vtt);
  if (vlen == 0u) {
    const char *nf = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
    write_all(h->cfd, nf, strlen(nf));
    return PUDN_PLAYER_OK;
  }
  char hdr[256];
  int hlen = snprintf(
    hdr, sizeof(hdr),
    "HTTP/1.1 200 OK\r\nContent-Type: text/vtt; charset=utf-8\r\n"
    "Access-Control-Allow-Origin: *\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n",
    vlen
  );
  write_all(h->cfd, hdr, (size_t)hlen);
  write_all(h->cfd, vtt, vlen);
  return PUDN_PLAYER_OK;
}

/* Escape JSON string characters to prevent JSON injection (CWE-116) */
static void json_escape(const char *src, char *dst, size_t dst_cap) {
  if (dst_cap == 0u) {
    return;
  }
  size_t w = 0u;
  for (size_t i = 0u; src != NULL && src[i] != '\0' && w + 2u < dst_cap; ++i) {
    unsigned char c = (unsigned char)src[i];
    if (c == '"' || c == '\\') {
      dst[w++] = '\\';
      dst[w++] = (char)c;
    } else if (c < 0x20u) {
      dst[w++] = ' ';
    } else {
      dst[w++] = (char)c;
    }
  }
  dst[w] = '\0';
}

static int32_t handle_status(const http_request_ctx *h) {
  pudn_stream_stats st;
  (void)pudn_stream_get_stats(h->ctx, &st);
  const char *vtt = pudn_stream_subtitle_vtt(h->ctx);
  int has_sub = vtt[0] != '\0' ? 1 : 0;

  uint32_t map_len = st.block_count > HTTP_BLOCK_MAP_LIMIT ? HTTP_BLOCK_MAP_LIMIT : st.block_count;
  char map_buf[HTTP_BLOCK_MAP_LIMIT + 1u];
  for (uint32_t i = 0; i < map_len; ++i) {
    map_buf[i] = pudn_stream_is_block_verified(h->ctx, i) == 1 ? '1' : '0';
  }
  map_buf[map_len] = '\0';

  char esc_fname[512], esc_mime[128], esc_cont[32];
  json_escape(h->media->filename, esc_fname, sizeof(esc_fname));
  json_escape(h->media->mime_type, esc_mime, sizeof(esc_mime));
  json_escape(h->media->container, esc_cont, sizeof(esc_cont));

  char json[2816];
  int jlen = snprintf(
    json, sizeof(json),
    "{\"filename\":\"%s\",\"mimeType\":\"%s\",\"container\":\"%s\","
    "\"kind\":%d,\"kindName\":\"%s\",\"browserPlayable\":%s,\"hasSubtitles\":%s,"
    "\"objectId\":\"%s\",\"shareLink\":\"%s\",\"totalBytes\":%llu,"
    "\"blockCount\":%u,\"verifiedBlocks\":%u,\"bytesStreamed\":%llu,"
    "\"seekCount\":%u,\"corruptRejected\":%u,\"faststart\":%s,\"blockMap\":\"%s\"}",
    esc_fname, esc_mime, esc_cont,
    (int)h->media->kind, pudn_media_kind_name(h->media->kind),
    h->media->browser_playable ? "true" : "false",
    has_sub ? "true" : "false",
    pudn_stream_object_id(h->ctx), pudn_stream_share_link(h->ctx),
    (unsigned long long)st.total_bytes, st.block_count, st.verified_blocks,
    (unsigned long long)st.bytes_streamed, st.seek_count, st.corrupt_rejected,
    h->media->is_faststart ? "true" : "false", map_buf
  );
  char hdr[256];
  int hlen = snprintf(
    hdr, sizeof(hdr),
    "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
    "Access-Control-Allow-Origin: *\r\nContent-Length: %d\r\nConnection: close\r\n\r\n",
    jlen
  );
  write_all(h->cfd, hdr, (size_t)hlen);
  write_all(h->cfd, json, (size_t)jlen);
  return PUDN_PLAYER_OK;
}

static int32_t handle_descriptor(const http_request_ctx *h) {
  const char *desc = pudn_stream_descriptor_json(h->ctx);
  size_t dlen = strlen(desc);
  char hdr[256];
  int hlen = snprintf(
    hdr, sizeof(hdr),
    "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
    "Access-Control-Allow-Origin: *\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n",
    dlen
  );
  write_all(h->cfd, hdr, (size_t)hlen);
  write_all(h->cfd, desc, dlen);
  return PUDN_PLAYER_OK;
}

static int32_t handle_payload(const http_request_ctx *h) {
  int is_stream = strncmp(h->path, PUDN_PLAYER_ROUTE_STREAM, sizeof(PUDN_PLAYER_ROUTE_STREAM) - 1u) == 0;
  int is_download = !is_stream;
  pudn_stream_stats st;
  (void)pudn_stream_get_stats(h->ctx, &st);
  uint64_t start = 0u;
  uint64_t end = st.total_bytes > 0u ? st.total_bytes - 1u : 0u;
  int range_rc = is_stream ? parse_range_header(h->req, st.total_bytes, &start, &end) : 0;
  if (range_rc < 0) {
    if (g_http_dev_mode) {
      fprintf(stderr, "[DEV][HTTP] 416 Range Not Satisfiable %s %s\n", h->method, h->path);
      fflush(stderr);
    }
    char r416[256];
    int rlen = snprintf(
      r416, sizeof(r416),
      "HTTP/1.1 416 Range Not Satisfiable\r\nContent-Range: bytes */%llu\r\n"
      "Content-Length: 0\r\nConnection: close\r\n\r\n",
      (unsigned long long)st.total_bytes
    );
    write_all(h->cfd, r416, (size_t)rlen);
    return PUDN_PLAYER_OK;
  }
  int is_range = (range_rc == 1);
  uint64_t total_want = (st.total_bytes > 0u) ? (end - start + 1u) : 0u;
  /* Cap single 206 Range responses to 1 MiB for instant seeks and bounded RAM */
  if (is_range && total_want > (uint64_t)PUDN_HTTP_OPEN_RANGE_CAP_BYTES) {
    total_want = (uint64_t)PUDN_HTTP_OPEN_RANGE_CAP_BYTES;
    end = start + total_want - 1u;
  }
  int is_head = strcmp(h->method, "HEAD") == 0;

  char safe_fname[256];
  sanitize_header_token(h->media->filename, safe_fname, sizeof(safe_fname));
  char hdr[512];
  int hlen = 0;
  if (is_range) {
    hlen = snprintf(
      hdr, sizeof(hdr),
      "HTTP/1.1 206 Partial Content\r\nContent-Type: %s\r\n"
      "Accept-Ranges: bytes\r\nAccess-Control-Allow-Origin: *\r\n"
      "Content-Range: bytes %llu-%llu/%llu\r\n"
      "Content-Length: %llu\r\nConnection: close\r\n\r\n",
      h->media->mime_type, (unsigned long long)start, (unsigned long long)end,
      (unsigned long long)st.total_bytes, (unsigned long long)total_want
    );
  } else if (is_download) {
    hlen = snprintf(
      hdr, sizeof(hdr),
      "HTTP/1.1 200 OK\r\nContent-Type: %s\r\n"
      "Content-Disposition: attachment; filename=\"%s\"\r\n"
      "Accept-Ranges: bytes\r\nAccess-Control-Allow-Origin: *\r\n"
      "Content-Length: %llu\r\nConnection: close\r\n\r\n",
      h->media->mime_type, safe_fname, (unsigned long long)total_want
    );
  } else {
    hlen = snprintf(
      hdr, sizeof(hdr),
      "HTTP/1.1 200 OK\r\nContent-Type: %s\r\n"
      "Accept-Ranges: bytes\r\nAccess-Control-Allow-Origin: *\r\n"
      "Content-Length: %llu\r\nConnection: close\r\n\r\n",
      h->media->mime_type, (unsigned long long)total_want
    );
  }

  if (g_http_dev_mode) {
    fprintf(stderr, "[DEV][HTTP] %s %s %s -> %s (bytes=%llu-%llu/%llu len=%llu)\n",
            h->method, h->path, is_range ? "RANGE" : "FULL",
            is_range ? "206" : "200",
            (unsigned long long)start, (unsigned long long)end,
            (unsigned long long)st.total_bytes, (unsigned long long)total_want);
    fflush(stderr);
  }
  if (is_head || total_want == 0u) {
    write_all(h->cfd, hdr, (size_t)hlen);
    return PUDN_PLAYER_OK;
  }

  /* Stream payload in fixed 256 KiB slices so RAM stays O(1) for huge files */
  size_t slice_cap = (total_want < (uint64_t)PUDN_HTTP_STREAM_SLICE_BYTES)
    ? (size_t)total_want
    : (size_t)PUDN_HTTP_STREAM_SLICE_BYTES;
  uint8_t *buf = (uint8_t *)malloc(slice_cap);
  if (buf == NULL) {
    return PUDN_PLAYER_ERR_OOM;
  }

  uint64_t cursor = start;
  uint64_t remaining = total_want;
  int header_sent = 0;
  while (remaining > 0u) {
    size_t chunk = (remaining < (uint64_t)slice_cap) ? (size_t)remaining : slice_cap;
    size_t got = 0u;
    int32_t rc = pudn_stream_read_range(h->ctx, cursor, chunk, buf, &got);
    if (rc != PUDN_PLAYER_OK || got == 0u) {
      if (!header_sent) {
        const char *err = "HTTP/1.1 502 Bad Gateway\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        write_all(h->cfd, err, strlen(err));
      }
      free(buf);
      return (rc != PUDN_PLAYER_OK) ? rc : PUDN_PLAYER_ERR_IO;
    }
    if (!header_sent) {
      write_all(h->cfd, hdr, (size_t)hlen);
      header_sent = 1;
    }
    write_all(h->cfd, buf, got);
    cursor += got;
    remaining -= got;
  }
  free(buf);
  return PUDN_PLAYER_OK;
}

static int32_t handle_files(const http_request_ctx *h) {
  uint32_t count = pudn_stream_file_count(h->ctx);
  char json[4096];
  size_t w = 0u;
  w += (size_t)snprintf(json + w, sizeof(json) - w, "[");
  for (uint32_t i = 0; i < count && w + 256u < sizeof(json); ++i) {
    pudn_bundle_file bf;
    if (pudn_stream_get_file(h->ctx, i, &bf) != PUDN_PLAYER_OK) {
      continue;
    }
    w += (size_t)snprintf(
      json + w, sizeof(json) - w,
      "%s{\"index\":%u,\"path\":\"%s\",\"offset\":%llu,\"length\":%llu,\"kindName\":\"%s\",\"mimeType\":\"%s\",\"browserPlayable\":%s}",
      i == 0u ? "" : ",", bf.index, bf.rel_path,
      (unsigned long long)bf.offset, (unsigned long long)bf.length,
      pudn_media_kind_name(bf.kind), bf.mime_type,
      bf.browser_playable ? "true" : "false"
    );
  }
  w += (size_t)snprintf(json + w, sizeof(json) - w, "]");
  char hdr[256];
  int hlen = snprintf(
    hdr, sizeof(hdr),
    "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
    "Access-Control-Allow-Origin: *\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n",
    w
  );
  write_all(h->cfd, hdr, (size_t)hlen);
  write_all(h->cfd, json, w);
  return PUDN_PLAYER_OK;
}

static int32_t handle_peers(const http_request_ctx *h) {
  char json[512];
  int jlen = snprintf(
    json, sizeof(json),
    "{\"objectId\":\"%s\",\"multicastGroup\":\"%s\",\"multicastPort\":%u,\"signaling\":\"active\"}",
    pudn_stream_object_id(h->ctx), PUDN_LAN_MCAST_GROUP, (unsigned)PUDN_LAN_MCAST_PORT
  );
  char hdr[256];
  int hlen = snprintf(
    hdr, sizeof(hdr),
    "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
    "Access-Control-Allow-Origin: *\r\nContent-Length: %d\r\nConnection: close\r\n\r\n",
    jlen
  );
  write_all(h->cfd, hdr, (size_t)hlen);
  write_all(h->cfd, json, (size_t)jlen);
  return PUDN_PLAYER_OK;
}

static int32_t handle_signal_post(const http_request_ctx *h) {
  const char *body = strstr(h->req, "\r\n\r\n");
  const char *to_param = strstr(h->path, "to=");
  char target[64] = "*";
  if (to_param != NULL) {
    size_t i = 0u;
    const char *p = to_param + 3;
    while (*p != '\0' && *p != '&' && i + 1u < sizeof(target)) {
      target[i++] = *p++;
    }
    target[i] = '\0';
  }
  if (body != NULL && body[4] != '\0') {
    (void)pudn_signal_enqueue(target, body + 4);
  }
  const char *ok =
    "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
    "Access-Control-Allow-Origin: *\r\nContent-Length: 11\r\nConnection: close\r\n\r\n{\"ok\":true}";
  write_all(h->cfd, ok, strlen(ok));
  return PUDN_PLAYER_OK;
}

static int32_t handle_signal_poll(const http_request_ctx *h) {
  const char *peer_param = strstr(h->path, "peer=");
  char peer[64] = "*";
  if (peer_param != NULL) {
    size_t i = 0u;
    const char *p = peer_param + 5;
    while (*p != '\0' && *p != '&' && i + 1u < sizeof(peer)) {
      peer[i++] = *p++;
    }
    peer[i] = '\0';
  }
  char out[4096];
  (void)pudn_signal_dequeue_json(peer, out, sizeof(out));
  size_t olen = strlen(out);
  char hdr[256];
  int hlen = snprintf(
    hdr, sizeof(hdr),
    "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
    "Access-Control-Allow-Origin: *\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n",
    olen
  );
  write_all(h->cfd, hdr, (size_t)hlen);
  write_all(h->cfd, out, olen);
  return PUDN_PLAYER_OK;
}

static const http_route_spec HTTP_ROUTE_TABLE[] = {
  { route_is_index,       handle_index       },
  { route_is_subtitles,   handle_subtitles   },
  { route_is_status,      handle_status      },
  { route_is_files,       handle_files       },
  { route_is_peers,       handle_peers       },
  { route_is_signal_post, handle_signal_post },
  { route_is_signal_poll, handle_signal_poll },
  { route_is_descriptor,  handle_descriptor  },
  { route_is_payload,     handle_payload     }
};

/*
 * NAME
 *      pudn_http_listen_addr - bind HTTP 206 listener on loopback or LAN
 *
 * SYNOPSIS
 *      int32_t pudn_http_listen_addr(uint16_t port, int32_t allow_lan,
 *                                    uint16_t *bound_port);
 *
 * DESCRIPTION
 *      Creates an IPv4 TCP socket on 127.0.0.1 (allow_lan == 0) or 0.0.0.0
 *      (allow_lan != 0) for local browsers, external media players, and LAN
 *      casting receivers.
 *
 * RETURN VALUE
 *      Returns listening socket fd (>= 0), or PUDN_PLAYER_ERR_NET.
 */
int32_t pudn_http_listen_addr(uint16_t port, int32_t allow_lan, uint16_t *bound_port) {
  return pudn_peer_listen_addr(port, allow_lan, bound_port);
}

/*
 * NAME
 *      pudn_http_listen - bind a loopback TCP listener for HTTP 206 streaming
 *
 * SYNOPSIS
 *      int32_t pudn_http_listen(uint16_t port, uint16_t *bound_port);
 *
 * DESCRIPTION
 *      Convenience wrapper around pudn_http_listen_addr(port, 0, bound_port).
 *
 * RETURN VALUE
 *      Returns listening socket fd (>= 0), or PUDN_PLAYER_ERR_NET.
 */
int32_t pudn_http_listen(uint16_t port, uint16_t *bound_port) {
  return pudn_http_listen_addr(port, 0, bound_port);
}

/*
 * NAME
 *      pudn_http_serve_once - handle one HTTP/1.1 request via the route table
 *
 * SYNOPSIS
 *      int32_t pudn_http_serve_once(int32_t listen_fd, pudn_stream_ctx *ctx);
 *
 * DESCRIPTION
 *      Accepts one HTTP client and dispatches the request through
 *      HTTP_ROUTE_TABLE for the embedded player UI, RFC 9110 206 Partial
 *      Content byte-range streaming, verified downloads, WebVTT subtitles,
 *      JSON telemetry, and signed .pudn descriptors.
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK after handling the connection, or an error code.
 */
/*
 * NAME
 *      pudn_http_serve_fd - handle one HTTP/1.1 request on an accepted socket
 *
 * SYNOPSIS
 *      int32_t pudn_http_serve_fd(int32_t client_fd, pudn_stream_ctx *ctx);
 *
 * DESCRIPTION
 *      Applies socket deadlines, validates framing and path safety, dispatches
 *      the request through HTTP_ROUTE_TABLE, and closes client_fd on return.
 *      Suitable for multi-threaded concurrent HTTP 206 streaming servers.
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK after handling the connection, or an error code.
 */
int32_t pudn_http_serve_fd(int32_t client_fd, pudn_stream_ctx *ctx) {
  if (client_fd < 0 || ctx == NULL) {
    return PUDN_PLAYER_ERR_ARG;
  }
  int cfd = (int)client_fd;
  struct timeval tv = { HTTP_SOCKET_TIMEOUT_SEC, 0 };
  (void)setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  (void)setsockopt(cfd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

  char req[HTTP_REQ_BUF_BYTES];
  ssize_t rlen = recv(cfd, req, sizeof(req) - 1u, 0);
  if (rlen <= 0) {
    close(cfd);
    return PUDN_PLAYER_OK;
  }
  req[rlen] = '\0';

  char method[16] = {0};
  char path[256] = {0};
  if (sscanf(req, "%15s %255s", method, path) != 2 ||
      !http_path_is_safe(path) ||
      http_has_smuggling_headers(req)) {
    if (g_http_dev_mode) {
      fprintf(stderr, "[DEV][HTTP] 400 Bad Request rejected (method=%s path=%s)\n", method, path);
      fflush(stderr);
    }
    const char *bad = "HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
    write_all(cfd, bad, strlen(bad));
    close(cfd);
    return PUDN_PLAYER_OK;
  }

  if (strcmp(method, "OPTIONS") == 0) {
    const char *cors =
      "HTTP/1.1 204 No Content\r\nAccess-Control-Allow-Origin: *\r\n"
      "Access-Control-Allow-Methods: GET, POST, HEAD, OPTIONS\r\n"
      "Access-Control-Allow-Headers: Content-Type, Range\r\nConnection: close\r\n\r\n";
    write_all(cfd, cors, strlen(cors));
    close(cfd);
    return PUDN_PLAYER_OK;
  }

  pudn_media_info media;
  (void)pudn_stream_get_media_info(ctx, &media);

  http_request_ctx h = { cfd, method, path, req, ctx, &media };
  size_t count = sizeof(HTTP_ROUTE_TABLE) / sizeof(HTTP_ROUTE_TABLE[0]);
  int32_t rc = PUDN_PLAYER_OK;
  int matched = 0;

  for (size_t i = 0u; i < count; ++i) {
    if (HTTP_ROUTE_TABLE[i].match(path)) {
      rc = HTTP_ROUTE_TABLE[i].handle(&h);
      matched = 1;
      break;
    }
  }
  if (!matched) {
    const char *nf = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
    write_all(cfd, nf, strlen(nf));
  }
  close(cfd);
  return rc;
}

int32_t pudn_http_serve_once(int32_t listen_fd, pudn_stream_ctx *ctx) {
  if (listen_fd < 0 || ctx == NULL) {
    return PUDN_PLAYER_ERR_ARG;
  }
  int cfd = accept(listen_fd, NULL, NULL);
  if (cfd < 0) {
    return PUDN_PLAYER_ERR_NET;
  }
  return pudn_http_serve_fd(cfd, ctx);
}

/*
 * NAME
 *      pudn_http_run_loop - serve verified HTTP 206 streaming requests until closed
 *
 * SYNOPSIS
 *      int32_t pudn_http_run_loop(int32_t listen_fd, pudn_stream_ctx *ctx);
 *
 * DESCRIPTION
 *      Repeatedly invokes pudn_http_serve_once() until listen_fd is closed
 *      or returns an unrecoverable socket error.
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK on clean stop, or PUDN_PLAYER_ERR_ARG.
 */
int32_t pudn_http_run_loop(int32_t listen_fd, pudn_stream_ctx *ctx) {
  if (listen_fd < 0 || ctx == NULL) {
    return PUDN_PLAYER_ERR_ARG;
  }
  for (;;) {
    int32_t rc = pudn_http_serve_once(listen_fd, ctx);
    if (rc == PUDN_PLAYER_ERR_NET) {
      break;
    }
  }
  return PUDN_PLAYER_OK;
}
