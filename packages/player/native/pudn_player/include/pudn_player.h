/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Copyright (C) 2026 Chris M. Perez Santiago
 *
 * Public C11 ABI for the PUDN universal verified media and file player,
 * multi-file publisher, HTTP/1.1 206 Partial Content streaming server,
 * LAN UDP multicast discovery, WebRTC signaling broker, subtitle converter,
 * and POSIX TCP peer block exchange engine.
 */
#ifndef PUDN_PLAYER_H
#define PUDN_PLAYER_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PUDN_PLAYER_ABI_VERSION 6
#define PUDN_PLAYER_MAX_BLOCKS 65536u
#define PUDN_PLAYER_MAX_BUNDLE_FILES 512u
#define PUDN_PLAYER_DEFAULT_BLOCK_BYTES 16384u
#define PUDN_PLAYER_MAX_BLOCK_BYTES (4u * 1024u * 1024u) /* 4 MiB block cap */
#define PUDN_PLAYER_DEFAULT_HTTP_PORT 8765u
#define PUDN_HTTP_STREAM_SLICE_BYTES (256u * 1024u)
#define PUDN_SHARE_LINK_BYTES 1536u /* Longest name, fully percent-encoded, plus digests */
#define PUDN_PLAYER_LOOPBACK_IPV4 0x7F000001u
#define PUDN_PLAYER_LOOPBACK_HOST "127.0.0.1"
#define PUDN_PLAYER_LAN_HOST "0.0.0.0"
#define PUDN_LAN_MCAST_GROUP "239.255.77.77"
#define PUDN_LAN_MCAST_PORT 47777u

#define PUDN_PLAYER_ROUTE_ROOT "/"
#define PUDN_PLAYER_ROUTE_INDEX "/index.html"
#define PUDN_PLAYER_ROUTE_STREAM "/stream/"
#define PUDN_PLAYER_ROUTE_DOWNLOAD "/download"
#define PUDN_PLAYER_ROUTE_STATUS "/api/status"
#define PUDN_PLAYER_ROUTE_FILES "/api/files"
#define PUDN_PLAYER_ROUTE_PEERS "/api/peers"
#define PUDN_PLAYER_ROUTE_SIGNAL_POST "/api/signal/post"
#define PUDN_PLAYER_ROUTE_SIGNAL_POLL "/api/signal/poll"
#define PUDN_PLAYER_ROUTE_DESCRIPTOR "/api/descriptor.pudn"
#define PUDN_PLAYER_ROUTE_SUBTITLES "/subtitles.vtt"

#define PUDN_PLAYER_OK 0
#define PUDN_PLAYER_ERR_ARG (-1)
#define PUDN_PLAYER_ERR_IO (-2)
#define PUDN_PLAYER_ERR_INTEGRITY (-3)
#define PUDN_PLAYER_ERR_NET (-4)
#define PUDN_PLAYER_ERR_OOM (-5)
#define PUDN_PLAYER_ERR_CANCELLED (-6)

typedef enum {
  PUDN_MEDIA_UNKNOWN = 0,
  PUDN_MEDIA_VIDEO = 1,
  PUDN_MEDIA_AUDIO = 2,
  PUDN_MEDIA_IMAGE = 3,
  PUDN_MEDIA_DOCUMENT = 4,
  PUDN_MEDIA_SUBTITLE = 5,
  PUDN_MEDIA_BINARY = 6
} pudn_media_kind;

typedef struct {
  uint64_t file_size;
  uint64_t moov_offset;
  uint64_t moov_size;
  uint64_t mdat_offset;
  uint64_t duration_ms;
  int32_t is_faststart; /* 1 when moov precedes mdat for instant streaming */
  char brand[5];        /* 4-byte ISO-BMFF major brand + NUL */
} pudn_mp4_info;

typedef struct {
  int32_t kind;             /* pudn_media_kind classification */
  int32_t browser_playable; /* 1 when standard HTML5 elements decode natively */
  int32_t is_faststart;     /* 1 when container index precedes media payload */
  uint64_t file_size;
  uint64_t duration_ms;
  char mime_type[64];
  char container[16];
  char filename[256];
} pudn_media_info;

typedef struct {
  uint32_t index;
  uint64_t offset;
  uint64_t length;
  int32_t kind;
  int32_t browser_playable;
  char rel_path[256];
  char mime_type[64];
  char container[16];
} pudn_bundle_file;

typedef struct {
  char object_id[160];
  char merkle_root[65];
  char meta_hex[65];    /* SHA-256 of the exact descriptor bytes */
  char share_link[PUDN_SHARE_LINK_BYTES];
  uint64_t total_bytes;
  uint32_t block_count;
  uint32_t file_count;
} pudn_publish_result;

typedef struct {
  char host[64];
  uint16_t peer_port;
  uint16_t http_port;
  char tag[65]; /* pudn_lan_tag of the object, not its ID */
} pudn_lan_peer;

typedef struct {
  uint64_t total_bytes;
  uint32_t block_count;
  uint32_t block_size;
  uint32_t verified_blocks;
  uint64_t bytes_streamed;
  uint32_t seek_count;
  uint32_t corrupt_rejected;
  uint32_t cache_hits;
} pudn_stream_stats;

typedef struct pudn_stream_ctx pudn_stream_ctx;

/*
 * On-demand remote block provider callback invoked by stream_engine when a
 * requested block is absent from the bounded LRU cache and no local backing
 * file descriptor is attached. Implementations must fill up to max_len bytes
 * into out_buf, store the byte count in *out_len, and return PUDN_PLAYER_OK.
 * stream_engine unconditionally verifies SHA-256 against the descriptor
 * digest before exposing any byte to callers.
 */
typedef int32_t (*pudn_block_provider_fn)(
  void *user_ctx,
  uint32_t block_index,
  const char digest_hex[65],
  uint8_t *out_buf,
  size_t max_len,
  size_t *out_len
);

int32_t pudn_player_abi_version(void);
void pudn_player_set_dev_mode(int32_t enabled);
int32_t pudn_player_dev_mode(void);
const char *pudn_media_kind_name(int32_t kind);

/* ISO-BMFF container box inspector */
int32_t pudn_mp4_probe_buf(const uint8_t *data, size_t len, pudn_mp4_info *out);
int32_t pudn_mp4_probe_file(const char *path, pudn_mp4_info *out);

/* Universal format-agnostic media and file factory prober */
int32_t pudn_media_probe_buf(
  const uint8_t *data,
  size_t len,
  const char *filename,
  pudn_media_info *out
);
int32_t pudn_media_probe_file(const char *path, pudn_media_info *out);

/* On-the-fly SRT to WebVTT subtitle converter */
int32_t pudn_subtitle_srt_to_vtt(
  const uint8_t *srt,
  size_t srt_len,
  char *out_vtt,
  size_t max_out,
  size_t *out_len
);

/* Single-file and multi-file folder publisher */
int32_t pudn_publish_path(
  const char *input_path,
  const char *out_pudn_path,
  uint32_t block_size,
  pudn_publish_result *out
);

/* Verified on-demand block streamer (single file, folder bundle, or remote P2P descriptor) */
pudn_stream_ctx *pudn_stream_open_file(
  const char *media_path,
  const char *pudn_path,
  uint32_t block_size
);
pudn_stream_ctx *pudn_stream_open_descriptor(
  const char *pudn_path,
  pudn_block_provider_fn provider,
  void *provider_ctx
);
void pudn_stream_set_block_provider(
  pudn_stream_ctx *ctx,
  pudn_block_provider_fn provider,
  void *provider_ctx
);
int32_t pudn_stream_mark_block_verified(pudn_stream_ctx *ctx, uint32_t index);
void pudn_stream_close(pudn_stream_ctx *ctx);
int32_t pudn_stream_attach_subtitle_file(pudn_stream_ctx *ctx, const char *sub_path);
const char *pudn_stream_subtitle_vtt(const pudn_stream_ctx *ctx);
uint32_t pudn_stream_file_count(const pudn_stream_ctx *ctx);
int32_t pudn_stream_get_file(const pudn_stream_ctx *ctx, uint32_t index, pudn_bundle_file *out);
int32_t pudn_stream_read_range(
  pudn_stream_ctx *ctx,
  uint64_t offset,
  size_t length,
  uint8_t *out_buf,
  size_t *out_read
);
int32_t pudn_stream_get_stats(const pudn_stream_ctx *ctx, pudn_stream_stats *out);
int32_t pudn_stream_get_mp4_info(const pudn_stream_ctx *ctx, pudn_mp4_info *out);
int32_t pudn_stream_get_media_info(const pudn_stream_ctx *ctx, pudn_media_info *out);
int32_t pudn_stream_block_span(const pudn_stream_ctx *ctx, uint32_t index, uint64_t *offset, uint32_t *length);
int32_t pudn_stream_block_digest_hex(const pudn_stream_ctx *ctx, uint32_t index, char out_hex[65]);
int32_t pudn_stream_is_block_verified(const pudn_stream_ctx *ctx, uint32_t index);
const char *pudn_stream_share_link(const pudn_stream_ctx *ctx);
const char *pudn_stream_object_id(const pudn_stream_ctx *ctx);
const char *pudn_stream_descriptor_json(const pudn_stream_ctx *ctx);

/* Fault injection helper for adversarial verification */
int32_t pudn_stream_corrupt_source_block_for_test(pudn_stream_ctx *ctx, uint32_t index);

/* POSIX TCP HTTP/1.1 206 Partial Content Range streaming server + signaling */
int32_t pudn_http_listen(uint16_t port, uint16_t *bound_port);
int32_t pudn_http_listen_addr(uint16_t port, int32_t allow_lan, uint16_t *bound_port);
int32_t pudn_http_serve_fd(int32_t client_fd, pudn_stream_ctx *ctx);
int32_t pudn_http_serve_once(int32_t listen_fd, pudn_stream_ctx *ctx);
int32_t pudn_http_run_loop(int32_t listen_fd, pudn_stream_ctx *ctx);

/* POSIX TCP binary peer-to-peer block exchange */
int32_t pudn_peer_listen(uint16_t port, uint16_t *bound_port);
int32_t pudn_peer_listen_addr(uint16_t port, int32_t allow_lan, uint16_t *bound_port);
int32_t pudn_peer_serve_once(int32_t listen_fd, pudn_stream_ctx *ctx);
int32_t pudn_peer_fetch_block(
  const char *host,
  uint16_t port,
  const char digest_hex[65],
  uint8_t *out_buf,
  size_t max_len,
  size_t *out_len
);

/* LAN UDP multicast peer announcement and discovery */
int32_t pudn_lan_open_listener(uint16_t port);
int32_t pudn_lan_tag(const char *object_id, char out[65]);
int32_t pudn_lan_announce(
  uint16_t mcast_port,
  const char *object_id,
  uint16_t peer_port,
  uint16_t http_port
);
int32_t pudn_lan_discover_once(int32_t mcast_fd, int32_t timeout_ms, pudn_lan_peer *out);

/* WebRTC signaling queue helpers */
int32_t pudn_signal_enqueue(const char *to_peer, const char *payload_json);
int32_t pudn_signal_dequeue_json(const char *for_peer, char *out_json, size_t max_out);

/* Negotiated wire capability flags; bits 2 and 4 stay reserved */
#define PUDN_CAP_AEAD   (1u << 0)
#define PUDN_CAP_LZ77   (1u << 1)
#define PUDN_CAP_PEX    (1u << 3)
#define PUDN_CAP_MAP    (1u << 5) /* Peer answers PUDN_WIRE_MAP */

/* Encrypted persistent wire frame types */
#define PUDN_WIRE_HAVE  1u
#define PUDN_WIRE_GETB  2u
#define PUDN_WIRE_BLOCK 3u
#define PUDN_WIRE_PEX   4u
#define PUDN_WIRE_REG   5u
#define PUDN_WIRE_BYE   6u
#define PUDN_WIRE_DESC  7u
#define PUDN_WIRE_MAP   8u /* Root digest in, one bit per held block out */
#define PUDN_WIRE_DROP  9u /* A piece of a conversation between two people's devices */
#define PUDN_WIRE_NOTE 10u /* The newest signed notice of a channel, shown both ways */

#define PUDN_MAX_DESC_BYTES (16u * 1024u * 1024u) /* 16 MiB descriptor cap */
#define PUDN_DESC_CHUNK_BYTES 12288u
#define PUDN_DESC_WAIT_SEC 120 /* Longest one peer may take to send a descriptor */
#define PUDN_URI_MAX_PEERS 8u
#define PUDN_URI_MAX_RELAYS 4u
#define PUDN_URI_MAX_SOURCES 4u
#define PUDN_URI_SOURCE_BYTES 256u

typedef struct {
  int fd;
  uint32_t caps_mask;
  uint8_t tx_key[32];
  uint8_t rx_key[32];
  uint64_t tx_nonce;
  uint64_t rx_nonce;
  uint64_t lz_compressed_frames;
  char root_hex[65]; /* The one object both ends proved a link to */
} pudn_secure_conn;

typedef struct {
  char object_id[160];
  char root_hex[65];
  char meta_hex[65];    /* Empty when the link does not bind metadata */
  char name[256];       /* Unauthenticated display hint */
  char peers[PUDN_URI_MAX_PEERS][96];
  uint32_t peer_count;
  char relays[PUDN_URI_MAX_RELAYS][96]; /* Meeting points for peers behind NAT */
  uint32_t relay_count;
  char sources[PUDN_URI_MAX_SOURCES][PUDN_URI_SOURCE_BYTES]; /* Web addresses that keep the files */
  uint32_t source_count;
} pudn_parsed_uri;

/* Thread-safe SHA-256 and Merkle helpers synchronized with the AEAD staging lock */
int32_t pudn_secure_sha256_hex(const uint8_t *data, size_t len, char out_hex[65]);
int32_t pudn_secure_merkle_root_hex(const char *leaf_hex_concat, uint32_t leaf_count, char out_hex[65]);

/* Zero-trust pudn:// URI parser and canonical descriptor Merkle root verifier */
int32_t pudn_uri_parse(const char *uri, pudn_parsed_uri *out);
int32_t pudn_verify_descriptor_root(const char *json, size_t json_len, const char expected_root[65]);

/* Persistent X25519 + HKDF + ChaCha20-Poly1305 AEAD wire sessions */
typedef int32_t (*pudn_root_source)(void *user, uint32_t index, char root_hex[65]); /* 0 when there are no more */

int32_t pudn_secure_handshake_client(int fd, uint32_t local_caps, const char *root_hex, pudn_secure_conn *out);
int32_t pudn_secure_handshake_server(int fd, uint32_t local_caps, pudn_root_source roots, void *user, pudn_secure_conn *out);
int32_t pudn_secure_send_frame(
  pudn_secure_conn *conn,
  uint8_t msg_type,
  const uint8_t *payload,
  size_t len
);
int32_t pudn_secure_recv_frame(
  pudn_secure_conn *conn,
  uint8_t *out_type,
  uint8_t *out_buf,
  size_t max_len,
  size_t *out_len
);

/* WAN NAT reflexive UDP binding probe and stateless E2E circuit relay */
int32_t pudn_stun_listen(uint16_t port, uint16_t *bound_port);
int32_t pudn_stun_serve_once(int32_t udp_fd);
int32_t pudn_stun_probe(
  const char *server_host,
  uint16_t server_port,
  char out_reflexive_ip[64],
  uint16_t *out_reflexive_port
);
int32_t pudn_relay_listen(uint16_t port, uint16_t *bound_port);
int32_t pudn_relay_serve_pair(int32_t listen_fd);
int32_t pudn_relay_connect(const char *relay_host, uint16_t relay_port, const char session_id[32]);

#ifdef __cplusplus
}
#endif

#endif /* PUDN_PLAYER_H */
