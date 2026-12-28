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
#include <unistd.h>
#include "pudn_player.h"

#define HTTP_REQ_BUF_BYTES 8192u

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
  ".bar{display:flex;gap:3px;margin-top:.6rem;height:14px}.blk{flex:1;background:#21262d;border-radius:2px}.blk.v{background:#3fb950}</style>"
  "</head><body><h1>PUDN Universal Verified Player</h1>"
  "<div class=\"stage\" id=\"stage\">Loading stream...</div>"
  "<div class=\"card\">"
  "<div><strong>File:</strong> <span id=\"fname\">...</span> · <span id=\"mime\">...</span></div>"
  "<div style=\"margin-top:.45rem\"><strong>Share link:</strong> <code id=\"link\">...</code></div>"
  "<div class=\"row\"><a class=\"btn\" id=\"dl\" href=\"/download\">Download Verified File</a>"
  "<button class=\"btn sec\" id=\"copyUrl\">Copy Stream URL (VLC / mpv / Cast)</button>"
  "<a class=\"btn sec\" href=\"/api/descriptor.pudn\">Download .pudn</a></div>"
  "<div style=\"margin-top:.75rem\"><strong>Telemetry:</strong> <span id=\"stats\">...</span></div>"
  "<div class=\"bar\" id=\"bar\"></div></div>"
  "<script>let mounted=false;async function poll(){const r=await fetch('/api/status');const s=await r.json();"
  "document.getElementById('fname').textContent=s.filename;"
  "document.getElementById('mime').textContent=s.mimeType+' ('+s.container+')';"
  "document.getElementById('link').textContent=s.shareLink;"
  "document.getElementById('dl').href='/download/'+encodeURIComponent(s.filename);"
  "const streamPath='/stream/'+encodeURIComponent(s.filename);"
  "document.getElementById('copyUrl').onclick=()=>navigator.clipboard.writeText(location.origin+streamPath);"
  "if(!mounted){mounted=true;const st=document.getElementById('stage');st.innerHTML='';"
  "if(s.kind===1&&s.browserPlayable){const v=document.createElement('video');v.controls=true;v.autoplay=true;v.muted=true;v.playsInline=true;v.src=streamPath;"
  "if(s.hasSubtitles){const t=document.createElement('track');t.kind='subtitles';t.label='Default';t.src='/subtitles.vtt';t.default=true;v.appendChild(t);}st.appendChild(v);}"
  "else if(s.kind===2&&s.browserPlayable){const a=document.createElement('audio');a.controls=true;a.src=streamPath;st.appendChild(a);}"
  "else if(s.kind===3){const im=document.createElement('img');im.src=streamPath;st.appendChild(im);}"
  "else if(s.kind===4){const fr=document.createElement('iframe');fr.src=streamPath;fr.style.height='480px';st.appendChild(fr);}"
  "else{st.innerHTML='<div style=\"padding:1.5rem;text-align:center\">Container <b>'+s.container+'</b> streams over HTTP 206. Open <code>'+location.origin+streamPath+'</code> in VLC or mpv, or download below.</div>';}}"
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

/* Parse RFC 9110 Range: bytes=start-end header */
static int parse_range_header(const char *req, uint64_t total, uint64_t *out_start, uint64_t *out_end) {
  const char *hit = strstr(req, "Range: bytes=");
  if (hit == NULL) {
    hit = strstr(req, "range: bytes=");
  }
  if (hit == NULL || total == 0u) {
    return 0;
  }
  const char *p = hit + 13;
  char *dash = NULL;
  unsigned long long start = strtoull(p, &dash, 10);
  if (dash == NULL || *dash != '-' || start >= total) {
    return 0;
  }
  unsigned long long end = total - 1u;
  if (dash[1] >= '0' && dash[1] <= '9') {
    end = strtoull(dash + 1, NULL, 10);
    if (end >= total) {
      end = total - 1u;
    }
  }
  if (end < start) {
    return 0;
  }
  *out_start = (uint64_t)start;
  *out_end = (uint64_t)end;
  return 1;
}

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
 *      pudn_http_serve_once - handle one HTTP/1.1 request against a verified stream
 *
 * SYNOPSIS
 *      int32_t pudn_http_serve_once(int32_t listen_fd, pudn_stream_ctx *ctx);
 *
 * DESCRIPTION
 *      Accepts one HTTP client and dispatches:
 *      GET /                   - adaptive universal PUDN HTML5 player UI
 *      GET/HEAD /stream/...    - RFC 9110 206 Partial Content Range stream
 *      GET /download/...       - verified full-file download attachment
 *      GET /subtitles.vtt      - attached WebVTT (or converted SRT) track
 *      GET /api/status         - live JSON verification and seek telemetry
 *      GET /api/descriptor.pudn - signed .pudn descriptor payload
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK after handling the connection, or ERR_NET.
 */
int32_t pudn_http_serve_once(int32_t listen_fd, pudn_stream_ctx *ctx) {
  if (listen_fd < 0 || ctx == NULL) {
    return PUDN_PLAYER_ERR_ARG;
  }
  int cfd = accept(listen_fd, NULL, NULL);
  if (cfd < 0) {
    return PUDN_PLAYER_ERR_NET;
  }

  char req[HTTP_REQ_BUF_BYTES];
  ssize_t rlen = recv(cfd, req, sizeof(req) - 1u, 0);
  if (rlen <= 0) {
    close(cfd);
    return PUDN_PLAYER_OK;
  }
  req[rlen] = '\0';

  char method[16] = {0};
  char path[256] = {0};
  if (sscanf(req, "%15s %255s", method, path) != 2) {
    close(cfd);
    return PUDN_PLAYER_OK;
  }

  pudn_media_info media;
  (void)pudn_stream_get_media_info(ctx, &media);

  if (strcmp(path, "/") == 0 || strcmp(path, "/index.html") == 0) {
    size_t body_len = strlen(PUDN_PLAYER_INDEX_HTML);
    char hdr[256];
    int hlen = snprintf(
      hdr, sizeof(hdr),
      "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n"
      "Content-Length: %zu\r\nConnection: close\r\n\r\n",
      body_len
    );
    write_all(cfd, hdr, (size_t)hlen);
    write_all(cfd, PUDN_PLAYER_INDEX_HTML, body_len);
    close(cfd);
    return PUDN_PLAYER_OK;
  }

  if (strcmp(path, "/subtitles.vtt") == 0) {
    const char *vtt = pudn_stream_subtitle_vtt(ctx);
    size_t vlen = strlen(vtt);
    if (vlen == 0u) {
      const char *nf = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
      write_all(cfd, nf, strlen(nf));
    } else {
      char hdr[256];
      int hlen = snprintf(
        hdr, sizeof(hdr),
        "HTTP/1.1 200 OK\r\nContent-Type: text/vtt; charset=utf-8\r\n"
        "Access-Control-Allow-Origin: *\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n",
        vlen
      );
      write_all(cfd, hdr, (size_t)hlen);
      write_all(cfd, vtt, vlen);
    }
    close(cfd);
    return PUDN_PLAYER_OK;
  }

  if (strcmp(path, "/api/status") == 0) {
    pudn_stream_stats st;
    (void)pudn_stream_get_stats(ctx, &st);
    const char *vtt = pudn_stream_subtitle_vtt(ctx);
    int has_sub = vtt[0] != '\0' ? 1 : 0;

    uint32_t map_len = st.block_count > 1024u ? 1024u : st.block_count;
    char map_buf[1025];
    for (uint32_t i = 0; i < map_len; ++i) {
      map_buf[i] = pudn_stream_is_block_verified(ctx, i) == 1 ? '1' : '0';
    }
    map_buf[map_len] = '\0';

    char json[2560];
    int jlen = snprintf(
      json, sizeof(json),
      "{\"filename\":\"%s\",\"mimeType\":\"%s\",\"container\":\"%s\","
      "\"kind\":%d,\"browserPlayable\":%s,\"hasSubtitles\":%s,"
      "\"objectId\":\"%s\",\"shareLink\":\"%s\",\"totalBytes\":%llu,"
      "\"blockCount\":%u,\"verifiedBlocks\":%u,\"bytesStreamed\":%llu,"
      "\"seekCount\":%u,\"corruptRejected\":%u,\"faststart\":%s,\"blockMap\":\"%s\"}",
      media.filename, media.mime_type, media.container,
      (int)media.kind, media.browser_playable ? "true" : "false",
      has_sub ? "true" : "false",
      pudn_stream_object_id(ctx), pudn_stream_share_link(ctx),
      (unsigned long long)st.total_bytes, st.block_count, st.verified_blocks,
      (unsigned long long)st.bytes_streamed, st.seek_count, st.corrupt_rejected,
      media.is_faststart ? "true" : "false", map_buf
    );
    char hdr[256];
    int hlen = snprintf(
      hdr, sizeof(hdr),
      "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
      "Access-Control-Allow-Origin: *\r\nContent-Length: %d\r\nConnection: close\r\n\r\n",
      jlen
    );
    write_all(cfd, hdr, (size_t)hlen);
    write_all(cfd, json, (size_t)jlen);
    close(cfd);
    return PUDN_PLAYER_OK;
  }

  if (strcmp(path, "/api/descriptor.pudn") == 0) {
    const char *desc = pudn_stream_descriptor_json(ctx);
    size_t dlen = strlen(desc);
    char hdr[256];
    int hlen = snprintf(
      hdr, sizeof(hdr),
      "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
      "Access-Control-Allow-Origin: *\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n",
      dlen
    );
    write_all(cfd, hdr, (size_t)hlen);
    write_all(cfd, desc, dlen);
    close(cfd);
    return PUDN_PLAYER_OK;
  }

  int is_stream = strncmp(path, "/stream/", 8) == 0;
  int is_download = strncmp(path, "/download", 9) == 0;
  if (is_stream || is_download) {
    pudn_stream_stats st;
    (void)pudn_stream_get_stats(ctx, &st);
    uint64_t start = 0u;
    uint64_t end = st.total_bytes > 0u ? st.total_bytes - 1u : 0u;
    int is_range = is_stream && parse_range_header(req, st.total_bytes, &start, &end);
    size_t want = (size_t)(end - start + 1u);
    int is_head = strcmp(method, "HEAD") == 0;

    char hdr[512];
    int hlen = 0;
    if (is_range) {
      hlen = snprintf(
        hdr, sizeof(hdr),
        "HTTP/1.1 206 Partial Content\r\nContent-Type: %s\r\n"
        "Accept-Ranges: bytes\r\nAccess-Control-Allow-Origin: *\r\n"
        "Content-Range: bytes %llu-%llu/%llu\r\n"
        "Content-Length: %zu\r\nConnection: close\r\n\r\n",
        media.mime_type, (unsigned long long)start, (unsigned long long)end,
        (unsigned long long)st.total_bytes, want
      );
    } else if (is_download) {
      hlen = snprintf(
        hdr, sizeof(hdr),
        "HTTP/1.1 200 OK\r\nContent-Type: %s\r\n"
        "Content-Disposition: attachment; filename=\"%s\"\r\n"
        "Accept-Ranges: bytes\r\nAccess-Control-Allow-Origin: *\r\n"
        "Content-Length: %zu\r\nConnection: close\r\n\r\n",
        media.mime_type, media.filename, want
      );
    } else {
      hlen = snprintf(
        hdr, sizeof(hdr),
        "HTTP/1.1 200 OK\r\nContent-Type: %s\r\n"
        "Accept-Ranges: bytes\r\nAccess-Control-Allow-Origin: *\r\n"
        "Content-Length: %zu\r\nConnection: close\r\n\r\n",
        media.mime_type, want
      );
    }

    if (is_head) {
      write_all(cfd, hdr, (size_t)hlen);
      close(cfd);
      return PUDN_PLAYER_OK;
    }

    uint8_t *buf = (uint8_t *)malloc(want);
    if (buf == NULL) {
      close(cfd);
      return PUDN_PLAYER_ERR_OOM;
    }
    size_t got = 0u;
    int32_t rc = pudn_stream_read_range(ctx, start, want, buf, &got);
    if (rc != PUDN_PLAYER_OK) {
      const char *err = "HTTP/1.1 502 Bad Gateway\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
      write_all(cfd, err, strlen(err));
      free(buf);
      close(cfd);
      return rc;
    }
    write_all(cfd, hdr, (size_t)hlen);
    write_all(cfd, buf, got);
    free(buf);
    close(cfd);
    return PUDN_PLAYER_OK;
  }

  const char *nf = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
  write_all(cfd, nf, strlen(nf));
  close(cfd);
  return PUDN_PLAYER_OK;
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
