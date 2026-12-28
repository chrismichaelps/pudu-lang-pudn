---
type: module
path: "@root/src/Pudn/Transport/Wire/Frame.pudu"
fidelity: Active
domain: "[[seams/Transport]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.86
depth_status: DEEP
tags: [module, deep]
---

# Deterministic Wire Framing

> /** @Pudn.Transport.Wire.Frame — bounded multiplexed wire frames with magic, version, and size checks */

## Purpose

Defines `FrameKind` and `StreamChannelKind` via `const` Factory tables and deterministic `encodeFrame`/`decodeFrame` enforcing `FRAME_MAGIC`, `PROTOCOL_VERSION`, and `MAX_FRAME_BYTES`.

## Interface

### Signatures

```pudu
export type FrameKind = | Hello | Welcome | BlockRequest | BlockResponse | Cancel | FeedPush | Ack | ErrorFrame derives Show, Ord, Encode, Decode
export type StreamChannelKind = | Control | BlockPayload | FeedUpdate | Datagram derives Show, Ord, Encode, Decode
export type WireFrame = { magic: Str, version: Int, channel: StreamChannelKind, streamId: Int, kind: FrameKind, requestId: Str, digestHex: Str, payloadHex: Str, errorCode: Str } derives Show, Ord, Encode, Decode
export fn frameKindSpec(kind: FrameKind) -> FrameKindSpec
export fn channelSpec(channel: StreamChannelKind) -> ChannelSpec
export fn makeFrame(channel: StreamChannelKind, streamId: Int, kind: FrameKind, requestId: Str, digestHex: Str, payload: &Bytes, errorCode: Str) -> WireFrame
export fn encodeFrame(frame: &WireFrame) -> Fallible[Bytes]
export fn decodeFrame(raw: &Bytes) -> Fallible[WireFrame]
```

## Algorithm

Checks `Bytes.length(raw) <= Limits.MAX_FRAME_BYTES` before parsing, validates `magic == WireLimits.FRAME_MAGIC` and `version == Limits.PROTOCOL_VERSION`, and rejects malformed frames with `Error.ProtocolViolation`.

## Negative Logic (Prohibited Paths)

- Do NOT allocate or decode frames exceeding `MAX_FRAME_BYTES`.

## Depth

DEPTH 0.86 (DEEP).

## Grill Log

- **Q:** Separate logical streams (`Control`, `BlockPayload`, `FeedUpdate`, `Datagram`) in every frame?
  **A:** Yes — prevents head-of-line blocking when underlying transports support independent streams.

## Referenced by

[[src/_MOC]] · [[seams/Transport]]
