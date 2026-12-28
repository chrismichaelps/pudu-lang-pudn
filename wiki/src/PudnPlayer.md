---
type: module
package: packages/player
tags: [module, player, native, security]
---

# PudnPlayer

Mirror of `packages/player/src/PudnPlayer.pudu` and its C11 native engine (`packages/player/native/pudn_player/`).

## Responsibilities

- Universal format-agnostic verified media/file streaming via constant-RAM `pread()` + bounded 256-slot LRU cache (`stream_engine.c`).
- Single-file and recursive directory publishing in constant RAM with `lstat()` symlink/FIFO protection (`publisher.c`).
- Hardened HTTP/1.1 `206 Partial Content` streaming server (`http_server.c`) with CVE-2011-3192 `416` multi-range rejection, CL.TE smuggling & traversal `400` defense, `3 s` timeouts, and JSON/header escaping.
- Persistent X25519 + HKDF + ChaCha20-Poly1305 AEAD + entropy-gated LZ77 wire framing (`secure_wire.c`), WAN STUN probe & stateless E2E relay (`wan_relay.c`), LAN UDP multicast discovery (`lan_discovery.c`), and standalone `pudn_node` daemon.
- Automated P0–P5 Security, Reliability & Adversarial Testing Lab (`security_lab/`).

## Referenced by

- [[src/_MOC]]
- [[src/PudnWeb]]
- [[src/PudnDesktop]]
