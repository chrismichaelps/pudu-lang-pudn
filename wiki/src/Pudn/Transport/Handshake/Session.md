---
type: module
path: "@root/src/Pudn/Transport/Handshake/Session.pudu"
fidelity: Active
domain: "[[seams/Transport]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.88
depth_status: DEEP
tags: [module, deep]
---

# Authenticated Replay-Protected Handshake

> /** @Pudn.Transport.Handshake.Session — Ed25519 peer handshake with version/feature negotiation and replay guard */

## Purpose

Authenticates peer connections, negotiates protocol version and feature intersection, and defends against replay, downgrade, and unknown-critical-extension attacks.

## Interface

### Signatures

```pudu
export type HandshakeHello = { peerId: Str, tenantId: Str, publicKeyHex: Str, protocolVersion: Int, nonceHex: Str, timestampMs: Int, features: Array[Str], criticalFeatures: Array[Str], signatureHex: Str } derives Show, Ord, Encode, Decode
export type ReplayGuard = { seenNonces: Map[Str, Int] }
export type NegotiatedSession = { remotePeerId: Str, tenantId: Str, negotiatedVersion: Int, activeFeatures: Array[Str] } derives Show, Ord, Encode, Decode
export fn createReplayGuard() -> ReplayGuard
export fn createHello(seedHex: Str, peerId: Str, tenantId: Str, publicKeyHex: Str, nonceHex: Str, timestampMs: Int, features: Array[Str], criticalFeatures: Array[Str]) -> Fallible[HandshakeHello]
export fn verifyAndNegotiate(hello: &HandshakeHello, root: &TrustRoot, guard: &ReplayGuard, expectedTenantId: Str, localFeatures: &Array[Str], nowMs: Int) -> Threaded[ReplayGuard, NegotiatedSession]
export fn verifyAndNegotiateWithProfile(hello: &HandshakeHello, root: &TrustRoot, guard: &ReplayGuard, expectedTenantId: Str, localFeatures: &Array[Str], delayProfile: DelayProfile, nowMs: Int) -> Threaded[ReplayGuard, NegotiatedSession]
```

## Algorithm

Verifies protocol version (rejecting downgrade), tenant match, timestamp skew window, nonce uniqueness (recording in `ReplayGuard`), critical-feature support, trust root key status, and domain-separated Ed25519 signature (`DOMAIN_HANDSHAKE`), then computes feature intersection.

## Negative Logic (Prohibited Paths)

- Do NOT accept replayed nonces, downgraded versions, or unknown critical extensions.

## Depth

DEPTH 0.88 (DEEP).

## Grill Log

- **Q:** Reject unknown `criticalFeatures` even when `features` intersect?
  **A:** Yes — satisfies Appendix B security matrix requirement for unknown critical extensions.

## Referenced by

[[src/_MOC]] · [[seams/Transport]]
