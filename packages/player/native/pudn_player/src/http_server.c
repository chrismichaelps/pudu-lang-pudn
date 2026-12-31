/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include "pudn_format.h"
#include "pudn_http.h"

#define HTTP_BLOCK_MAP_LIMIT 1024u
#define HTTP_SIGNAL_MAX_BYTES 4096u
#define HTTP_MAX_WORKERS 32
#define JSON_TYPE "application/json"

typedef int32_t (*http_route_handler_fn)(const pudn_http_request *req, pudn_stream_ctx *ctx);

typedef struct {
  const char *path;
  int is_prefix;
  const char *method; /* HEAD is accepted wherever GET is */
  http_route_handler_fn handle;
} http_route_spec;

typedef struct {
  pudn_stream_ctx *ctx;
  atomic_int *active;
  int fd;
} http_worker_args;

static _Atomic int32_t g_http_dev_mode = 0;

void pudn_player_set_dev_mode(int32_t enabled) {
  atomic_store(&g_http_dev_mode, enabled != 0 ? 1 : 0);
}

int32_t pudn_player_dev_mode(void) {
  return atomic_load(&g_http_dev_mode);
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
  "const filePath=s.path.split('/').map(encodeURIComponent).join('/');"
  "document.getElementById('dl').href='/download/'+filePath;"
  "const streamPath='/stream/'+filePath;"
  "document.getElementById('copyUrl').onclick=()=>navigator.clipboard.writeText(location.origin+streamPath);"
  "document.getElementById('audioBtn').onclick=()=>{if(mediaEl){mediaEl.muted=!mediaEl.muted;if(!mediaEl.muted){mediaEl.volume=1.0;mediaEl.play().catch(()=>{});}}};"
  "if(!mounted){mounted=true;const st=document.getElementById('stage');st.innerHTML='';"
  "const fn=s.browserPlayable?RENDERERS[s.kindName]:null;"
  "if(fn){fn(st,streamPath,s);}else{const box=document.createElement('div');box.style.padding='1.5rem';box.style.textAlign='center';box.textContent='Container '+s.container+' streams over HTTP 206: '+location.origin+streamPath;st.appendChild(box);}}"
  "document.getElementById('stats').textContent=s.verifiedBlocks+'/'+s.blockCount+' blocks · '+s.bytesStreamed+' B streamed · '+s.seekCount+' seeks · '+s.corruptRejected+' corrupt rejected';"
  "const bar=document.getElementById('bar');bar.innerHTML='';for(const b of s.blockMap){const d=document.createElement('div');d.className='blk'+(b==='1'?' v':'');bar.appendChild(d);}}"
  "poll();setInterval(poll,750);</script></body></html>";

static int32_t send_json(const pudn_http_request *req, pudn_buf *json) {
  int32_t rc = json->failed ? pudn_http_respond_error(req, 503)
                            : pudn_http_respond(req, 200, JSON_TYPE, json->data, json->len);

  pudn_buf_free(json);

  return rc;
}

static int32_t handle_index(const pudn_http_request *req, pudn_stream_ctx *ctx) {
  (void)ctx;

  return pudn_http_respond(req, 200, "text/html; charset=utf-8", PUDN_PLAYER_INDEX_HTML, strlen(PUDN_PLAYER_INDEX_HTML));
}

static int32_t handle_subtitles(const pudn_http_request *req, pudn_stream_ctx *ctx) {
  const char *vtt = pudn_stream_subtitle_vtt(ctx);

  return vtt[0] == '\0' ? pudn_http_respond_error(req, 404)
                        : pudn_http_respond(req, 200, "text/vtt; charset=utf-8", vtt, strlen(vtt));
}

static int32_t handle_status(const pudn_http_request *req, pudn_stream_ctx *ctx) {
  pudn_stream_stats st;
  pudn_media_info media;
  pudn_bundle_file primary;
  pudn_buf json = { NULL, 0u, 0u, 0 };

  (void)pudn_stream_get_stats(ctx, &st);
  (void)pudn_stream_get_media_info(ctx, &media);

  if (pudn_http_find_file(ctx, "", &primary) != PUDN_PLAYER_OK) {
    return pudn_http_respond_error(req, 500);
  }

  pudn_buf_text(&json, "{\"filename\":");
  pudn_buf_json(&json, media.filename);
  pudn_buf_text(&json, ",\"path\":");
  pudn_buf_json(&json, primary.rel_path);
  pudn_buf_text(&json, ",\"mimeType\":");
  pudn_buf_json(&json, media.mime_type);
  pudn_buf_text(&json, ",\"container\":");
  pudn_buf_json(&json, media.container);
  pudn_buf_printf(&json, ",\"kind\":%d,\"kindName\":\"%s\",\"browserPlayable\":%s,\"hasSubtitles\":%s,\"objectId\":",
                  (int)media.kind, pudn_media_kind_name(media.kind), media.browser_playable ? "true" : "false",
                  pudn_stream_subtitle_vtt(ctx)[0] != '\0' ? "true" : "false");
  pudn_buf_json(&json, pudn_stream_object_id(ctx));
  pudn_buf_text(&json, ",\"shareLink\":");
  pudn_buf_json(&json, pudn_stream_share_link(ctx));
  pudn_buf_printf(&json, ",\"totalBytes\":%llu,\"fileCount\":%u,\"blockCount\":%u,\"verifiedBlocks\":%u,"
                         "\"bytesStreamed\":%llu,\"seekCount\":%u,\"corruptRejected\":%u,\"faststart\":%s,\"blockMap\":\"",
                  (unsigned long long)st.total_bytes, pudn_stream_file_count(ctx), st.block_count, st.verified_blocks,
                  (unsigned long long)st.bytes_streamed, st.seek_count, st.corrupt_rejected,
                  media.is_faststart ? "true" : "false");

  for (uint32_t i = 0u; i < st.block_count && i < HTTP_BLOCK_MAP_LIMIT; ++i) {
    pudn_buf_put(&json, pudn_stream_is_block_verified(ctx, i) == 1 ? "1" : "0", 1u);
  }

  pudn_buf_text(&json, "\"}");

  return send_json(req, &json);
}

static int32_t handle_descriptor(const pudn_http_request *req, pudn_stream_ctx *ctx) {
  const char *desc = pudn_stream_descriptor_json(ctx);

  return pudn_http_respond(req, 200, JSON_TYPE, desc, strlen(desc));
}

static int32_t serve_file(const pudn_http_request *req, pudn_stream_ctx *ctx, const char *path, int32_t attachment) {
  pudn_bundle_file file;

  if (pudn_http_find_file(ctx, path, &file) != PUDN_PLAYER_OK) {
    return pudn_http_respond_error(req, 404);
  }

  return pudn_http_send_file(req, ctx, &file, attachment);
}

static int32_t handle_stream(const pudn_http_request *req, pudn_stream_ctx *ctx) {
  return serve_file(req, ctx, req->path + strlen(PUDN_PLAYER_ROUTE_STREAM), 0);
}

static int32_t handle_download(const pudn_http_request *req, pudn_stream_ctx *ctx) {
  const char *rest = req->path + strlen(PUDN_PLAYER_ROUTE_DOWNLOAD);

  if (*rest != '\0' && *rest != '/') {
    return pudn_http_respond_error(req, 404);
  }

  return serve_file(req, ctx, *rest == '/' ? rest + 1 : rest, 1);
}

static int32_t handle_files(const pudn_http_request *req, pudn_stream_ctx *ctx) {
  pudn_buf json = { NULL, 0u, 0u, 0 };

  pudn_buf_text(&json, "[");

  for (uint32_t i = 0u; i < pudn_stream_file_count(ctx); ++i) {
    pudn_bundle_file f;

    (void)pudn_stream_get_file(ctx, i, &f);
    pudn_buf_printf(&json, "%s{\"index\":%u,\"path\":", i == 0u ? "" : ",", f.index);
    pudn_buf_json(&json, f.rel_path);
    pudn_buf_printf(&json, ",\"offset\":%llu,\"length\":%llu,\"kindName\":\"%s\",\"mimeType\":",
                    (unsigned long long)f.offset, (unsigned long long)f.length, pudn_media_kind_name(f.kind));
    pudn_buf_json(&json, f.mime_type);
    pudn_buf_printf(&json, ",\"browserPlayable\":%s}", f.browser_playable ? "true" : "false");
  }

  pudn_buf_text(&json, "]");

  return send_json(req, &json);
}

static int32_t handle_peers(const pudn_http_request *req, pudn_stream_ctx *ctx) {
  pudn_buf json = { NULL, 0u, 0u, 0 };

  pudn_buf_text(&json, "{\"objectId\":");
  pudn_buf_json(&json, pudn_stream_object_id(ctx));
  pudn_buf_printf(&json, ",\"multicastGroup\":\"%s\",\"multicastPort\":%u,\"signaling\":\"active\"}",
                  PUDN_LAN_MCAST_GROUP, (unsigned)PUDN_LAN_MCAST_PORT);

  return send_json(req, &json);
}

/* Queued messages are spliced into a JSON array later, so each must be JSON */
static int32_t handle_signal_post(const pudn_http_request *req, pudn_stream_ctx *ctx) {
  char to[64];

  (void)ctx;

  pudn_json_doc *doc = pudn_json_parse(req->body, req->body_len);

  if (doc == NULL || pudn_http_query(req, "to", to, sizeof(to)) != PUDN_PLAYER_OK) {
    pudn_json_free(doc);

    return pudn_http_respond_error(req, 400);
  }

  pudn_json_free(doc);

  if (pudn_signal_enqueue(to, req->body) != PUDN_PLAYER_OK) {
    return pudn_http_respond_error(req, 503);
  }

  return pudn_http_respond(req, 200, JSON_TYPE, "{\"ok\":true}", 11u);
}

static int32_t handle_signal_poll(const pudn_http_request *req, pudn_stream_ctx *ctx) {
  char peer[64];
  char out[8192];

  (void)ctx;

  if (pudn_http_query(req, "peer", peer, sizeof(peer)) != PUDN_PLAYER_OK) {
    return pudn_http_respond_error(req, 400);
  }

  (void)pudn_signal_dequeue_json(peer, out, sizeof(out));

  return pudn_http_respond(req, 200, JSON_TYPE, out, strlen(out));
}

static const http_route_spec HTTP_ROUTE_TABLE[] = {
  { PUDN_PLAYER_ROUTE_ROOT,        0, "GET",  handle_index       },
  { PUDN_PLAYER_ROUTE_INDEX,       0, "GET",  handle_index       },
  { PUDN_PLAYER_ROUTE_SUBTITLES,   0, "GET",  handle_subtitles   },
  { PUDN_PLAYER_ROUTE_STATUS,      0, "GET",  handle_status      },
  { PUDN_PLAYER_ROUTE_FILES,       0, "GET",  handle_files       },
  { PUDN_PLAYER_ROUTE_PEERS,       0, "GET",  handle_peers       },
  { PUDN_PLAYER_ROUTE_SIGNAL_POST, 0, "POST", handle_signal_post },
  { PUDN_PLAYER_ROUTE_SIGNAL_POLL, 0, "GET",  handle_signal_poll },
  { PUDN_PLAYER_ROUTE_DESCRIPTOR,  0, "GET",  handle_descriptor  },
  { PUDN_PLAYER_ROUTE_STREAM,      1, "GET",  handle_stream      },
  { PUDN_PLAYER_ROUTE_DOWNLOAD,    1, "GET",  handle_download    }
};

static int32_t dispatch(const pudn_http_request *req, pudn_stream_ctx *ctx) {
  if (strcmp(req->method, "OPTIONS") == 0) {
    return pudn_http_respond(req, 204, NULL, NULL, 0u);
  }

  const char *method = strcmp(req->method, "HEAD") == 0 ? "GET" : req->method;

  for (size_t i = 0u; i < sizeof(HTTP_ROUTE_TABLE) / sizeof(HTTP_ROUTE_TABLE[0]); ++i) {
    const http_route_spec *r = &HTTP_ROUTE_TABLE[i];
    int hit = r->is_prefix ? strncmp(req->path, r->path, strlen(r->path)) == 0 : strcmp(req->path, r->path) == 0;

    if (hit) {
      return strcmp(method, r->method) == 0 ? r->handle(req, ctx) : pudn_http_respond_error(req, 405);
    }
  }

  return pudn_http_respond_error(req, 404);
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

/* Loopback-only convenience form of pudn_http_listen_addr() */
int32_t pudn_http_listen(uint16_t port, uint16_t *bound_port) {
  return pudn_http_listen_addr(port, 0, bound_port);
}

/*
 * NAME
 *      pudn_http_serve_fd - handle one HTTP/1.1 request on an accepted socket
 *
 * SYNOPSIS
 *      int32_t pudn_http_serve_fd(int32_t client_fd, pudn_stream_ctx *ctx);
 *
 * DESCRIPTION
 *      Reads the request, dispatches it through HTTP_ROUTE_TABLE, and closes
 *      client_fd on return. Safe to call from many threads for one ctx.
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK after answering, or an error code.
 */
int32_t pudn_http_serve_fd(int32_t client_fd, pudn_stream_ctx *ctx) {
  if (client_fd < 0 || ctx == NULL) {
    return PUDN_PLAYER_ERR_ARG;
  }

  pudn_http_request *req = (pudn_http_request *)malloc(sizeof(*req));

  if (req == NULL) {
    close(client_fd);

    return PUDN_PLAYER_ERR_OOM;
  }

  int32_t status = pudn_http_read_request(client_fd, HTTP_SIGNAL_MAX_BYTES, req);
  int32_t rc = PUDN_PLAYER_OK;

  if (status > 0) {
    if (pudn_player_dev_mode()) {
      fprintf(stderr, "[DEV][HTTP] rejected with %d\n", status);
    }

    (void)pudn_http_respond_error(req, status);
  } else if (status == 0) {
    rc = dispatch(req, ctx);
  }

  pudn_http_request_free(req);
  free(req);
  close(client_fd);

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

static void *http_worker(void *arg) {
  http_worker_args *w = (http_worker_args *)arg;
  atomic_int *active = w->active;

  (void)pudn_http_serve_fd(w->fd, w->ctx);
  free(w);
  atomic_fetch_sub(active, 1);

  return NULL;
}

/* Whether accept() failed for this one connection only */
int32_t pudn_accept_should_retry(void) {
  return errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK || errno == ECONNABORTED ||
         errno == EMFILE || errno == ENFILE || errno == ENOBUFS || errno == ENOMEM;
}

/*
 * NAME
 *      pudn_http_run_loop - serve verified HTTP streaming requests until closed
 *
 * SYNOPSIS
 *      int32_t pudn_http_run_loop(int32_t listen_fd, pudn_stream_ctx *ctx);
 *
 * DESCRIPTION
 *      Gives each connection its own thread, up to HTTP_MAX_WORKERS, so a
 *      paused player never blocks a second one. Returns once listen_fd has been
 *      shut down and every worker has finished with ctx.
 *
 * RETURN VALUE
 *      Returns PUDN_PLAYER_OK on clean stop, or PUDN_PLAYER_ERR_ARG.
 */
int32_t pudn_http_run_loop(int32_t listen_fd, pudn_stream_ctx *ctx) {
  static const struct timespec PAUSE = { 0, 10000000L };
  atomic_int active = 0;

  if (listen_fd < 0 || ctx == NULL) {
    return PUDN_PLAYER_ERR_ARG;
  }

  for (;;) {
    int fd = accept(listen_fd, NULL, NULL);

    if (fd < 0) {
      if (!pudn_accept_should_retry()) {
        break;
      }

      (void)nanosleep(&PAUSE, NULL);
      continue;
    }

    http_worker_args *w = atomic_load(&active) < HTTP_MAX_WORKERS ? (http_worker_args *)malloc(sizeof(*w)) : NULL;
    pthread_t thread;

    if (w == NULL) {
      close(fd);
      continue;
    }

    *w = (http_worker_args){ ctx, &active, fd };
    atomic_fetch_add(&active, 1);

    if (pthread_create(&thread, NULL, http_worker, w) != 0) {
      atomic_fetch_sub(&active, 1);
      close(fd);
      free(w);
      continue;
    }

    pthread_detach(thread);
  }

  while (atomic_load(&active) > 0) {
    (void)nanosleep(&PAUSE, NULL);
  }

  return PUDN_PLAYER_OK;
}
