---
type: module
path: "@root/src/Pudn/Object/PudnFile/Descriptor.pudu"
fidelity: Active
domain: "[[domain/PudnFile]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.88
depth_status: DEEP
tags: [module, deep]
---

# Standard `.pudn` Descriptor File (`file.pudn`)

> /** @Pudn.Object.PudnFile.Descriptor — canonical file.pudn encoder, decoder, disk I/O, and cryptographic verification */

## Purpose

Implements the portable `.pudn` standard descriptor file (`file.pudn`) carrying format/protocol version, object/manifest IDs, canonical signed `Manifest`, origin hints, and rendezvous hints.

## Interface

### Signatures

```pudu
export type PudnDescriptor = {
  formatVersion: Int,
  protocolVersion: Int,
  objectId: Str,
  manifestId: Str,
  manifest: Manifest,
  originHints: Array[Str],
  rendezvousHints: Array[Str],
  createdAtMs: Int
} derives Show, Ord, Encode, Decode
export fn create(manifest: &Manifest, originHints: Array[Str], rendezvousHints: Array[Str], createdAtMs: Int) -> Fallible[PudnDescriptor]
export fn encodeText(descriptor: &PudnDescriptor) -> Fallible[Str]
export fn decodeText(text: Str) -> Fallible[PudnDescriptor]
export fn verifyDescriptor(descriptor: &PudnDescriptor, root: &TrustRoot, nowMs: Int) -> Fallible[Bool]
export fn writeFile(path: Str, descriptor: &PudnDescriptor) -> Fallible[()]
export fn readFile(path: Str, root: &TrustRoot, nowMs: Int) -> Fallible[PudnDescriptor]
```

## Algorithm

Enforces `.pudn` extension via `Predicates.hasPudnExtension`, enforces `MAX_MANIFEST_BYTES` before parsing, decodes JSON envelope, recomputes `objectId` and `manifestId` to detect tampering, and verifies the inner `Manifest` signature against `TrustRoot`.

## Negative Logic (Prohibited Paths)

- Do NOT write or read a descriptor path lacking the `.pudn` extension.
- Do NOT trust decoded `objectId` or `manifestId` without recomputing from `descriptor.manifest`.

## Depth

DEPTH 0.88 (DEEP).

## Grill Log

- **Q:** Should `decodeText` reject payloads exceeding `Limits.MAX_MANIFEST_BYTES`?
  **A:** Yes — prevents oversized `.pudn` DoS attacks before JSON decoding.

## Referenced by

[[src/_MOC]] · [[domain/PudnFile]] · [[decisions/ADR-0001-pudn-file-format]]
