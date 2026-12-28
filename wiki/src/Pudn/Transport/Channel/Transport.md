---
type: module
path: "@root/src/Pudn/Transport/Channel/Transport.pudu"
fidelity: Active
domain: "[[seams/Transport]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
seam: "[[seams/Transport]]"
depth_score: 0.84
depth_status: DEEP
tags: [module, deep]
---

# Transport Profile Abstraction

> /** @Pudn.Transport.Channel.Transport — transport-agnostic profiles, endpoints, and connection lifecycle via Factory tables */

## Purpose

Abstracts delivery transport profiles (`DirectStream`, `BrowserDataChannel`, `RelayTunnel`, `OriginHttp`, `LanLocal`, `InMemoryLoopback`) and `ConnectionState` via `const` Factory tables so upper layers never couple to a concrete network runtime.

## Interface

### Signatures

```pudu
export type TransportKind = | DirectStream | BrowserDataChannel | RelayTunnel | OriginHttp | LanLocal | InMemoryLoopback derives Show, Ord, Encode, Decode
export type TransportSpec = { name: Str, supportsMultiplexing: Bool, requiresRelay: Bool, outboundOnlySafe: Bool, baseLatencyMs: Float64 } derives Show, Ord, Encode, Decode
export type ConnectionState = | Disconnected | Handshaking | Connected | Draining | Closed derives Show, Ord, Encode, Decode
export type Endpoint = { kind: TransportKind, address: Str, region: Str } derives Show, Ord, Encode, Decode
export fn transportSpec(kind: TransportKind) -> TransportSpec
export fn isOutboundSafe(kind: TransportKind) -> Bool
```

## Algorithm

Dispatches transport capabilities through `const TRANSPORTS: Map[TransportKind, TransportSpec]`.

## Negative Logic (Prohibited Paths)

- Do NOT leak concrete transport implementation details into object or exchange contracts.

## Depth

DEPTH 0.84 (DEEP).

## Grill Log

- **Q:** Include `InMemoryLoopback` as a first-class transport kind?
  **A:** Yes — enables deterministic multi-node vertical-slice and conformance testing without external sockets.

## Referenced by

[[src/_MOC]] · [[seams/Transport]]
