---
type: module
package: packages/player
tags: [module, player, native, security]
---

# PudnPlayer

Mirror of `packages/player/src/PudnPlayer.pudu` and its C11 native engine (`packages/player/native/pudn_player/`, `libpudn_player` ABI 6).

## Responsibilities

- Universal format-agnostic verified media/file streaming via constant-RAM `pread()` + bounded 256-slot LRU cache (`stream_engine.c`), plus lock-free demand-driven remote P2P streaming (`pudn_stream_open_descriptor`, `pudn_node stream`, `in_flight` deduplication, seek-redirected sliding-window prefetching, and zero-trust `pudn://` URI resolution via `PUDN_WIRE_DESC`).
- Single-file and recursive directory publishing in constant RAM with `lstat()` symlink/FIFO protection (`publisher.c`).
- Hardened HTTP/1.1 `206 Partial Content` streaming server (`http_server.c`) with 1 MiB open-range cap, 256 KiB constant-RAM slicing, concurrent `pudn_http_serve_fd`, CVE-2011-3192 `416` multi-range rejection, CL.TE smuggling & traversal `400` defense, `3 s` timeouts, and JSON/header escaping.
- Link-bound handshake (72-byte hellos `PSW2`, X25519, HMAC-SHA256 proofs keyed by the link; a `PSW1` peer is refused), persistent X25519 + HKDF + ChaCha20-Poly1305 AEAD + entropy-gated LZ77 wire framing (`secure_wire.c`), WAN NAT reflexive UDP probe (`wan_relay.c`, gives up after 3 seconds) and stateless E2E relay, LAN UDP multicast discovery (`lan_discovery.c`), and standalone `pudn_node` daemon. `pudn_node` holds one object per process.
- After the handshake the node serves only the object whose link was proven, answers for other objects as not held, and names peers only to those who ask about the same object (`P9-ONE-01`).
- Peer listeners of the player and its HTTP server bind IPv4 only, through `pudn_peer_listen_addr` in `peer_wire.c`: the loopback address unless `allow_lan` is set, which binds every IPv4 address. The SDK's sessions and relays use `pudn_net_listen_any` instead, which covers IPv6 where available; `pudn_peer_listen` (IPv4 loopback) serves the local-only case and the player's own WAN relay. `--lan` binds peer sockets to `0.0.0.0`; `--advertise <host>` sets the host used in share links.
- Automated P0–P6 Security, Reliability & Live-Streaming Lab (`security_lab/`).
- Native libraries are bound without a file extension, so one binding works on macOS and Linux.
- Every handshake and awaited answer has a total time limit (`pudn_net_set_deadline`, 20 s plus the block size at 4 KiB/s; waiting for our own speed limit moves the limit only by the share of the chunk the peer really sent). `pudn_node` asks the peers that failed least first and reconnects when a peer closed an idle connection, instead of counting it as failed. Covered by `P8-NODE-04`.

The SDK that builds on this engine is described in [[src/PudnSdk]].

## Referenced by

- [[src/_MOC]]
- [[src/PudnDesktop]]
- [[src/PudnSdk]]
