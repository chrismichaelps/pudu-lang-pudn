---
type: seam
capacity: BACKBONE
capacity_score: 9
lifecycle: BACKBONE
drift_score: 0
drift_status: HEALTHY
production_adapters: 3
change_freq_per_quarter: 3
tags: [seam, backbone]
---

# Transport (seam)

## Classification

BACKBONE — decouples PUDN exchange/framing semantics from underlying delivery adapters (the `TransportKind` profiles `DirectStream`, `BrowserDataChannel`, `RelayTunnel`, `OriginHttp`, `LanLocal`, and `InMemoryLoopback` in `Transport/Channel/Transport.pudu`).

## Health

DRIFT 0 (HEALTHY). All wire framing enforces bounded sizes and replay-protected handshakes.

## Referenced by

- [[seams/_MOC]]
- [[domain/Peer]]
