---
type: module
path: "@root/src/Pudn/Transport/Gateway/Origin.pudu"
fidelity: Active
domain: "[[seams/Transport]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.82
depth_status: DEEP
tags: [module, deep]
---

# Origin HTTP & Gateway Fallback Adapter

> /** @Pudn.Transport.Gateway.Origin — range-capable origin fallback provider with mandatory block verification */

## Purpose

Provides first-class origin/gateway fallback for cold objects and low peer density, generating canonical byte-range requests and verifying every fetched block before returning it.

## Interface

### Signatures

```pudu
export type OriginConfig = { originId: Str, baseUrl: Str, tenantId: Str, region: Str, costTier: Float64, maxRangeBytes: Int } derives Show, Ord, Encode, Decode
export fn buildRangeHeader(offset: Int, length: Int) -> Fallible[Str]
export fn fetchVerifiedRange(originData: &Bytes, offset: Int, length: Int, expectedDigestHex: Str) -> Fallible[Bytes]
```

## Algorithm

Validates `offset` and `length` bounds, slices the origin byte range, and runs `Verifier.verifyBlock(expectedDigestHex, &slice)` before exposing bytes.

## Negative Logic (Prohibited Paths)

- Do NOT trust origin bytes without cryptographic digest verification.

## Depth

DEPTH 0.82 (DEEP).

## Grill Log

- **Q:** Format HTTP range header as inclusive `bytes=start-end`?
  **A:** Yes — standard inclusive byte range (`offset` to `offset + length - 1`).

## Referenced by

[[src/_MOC]] · [[seams/Transport]]
