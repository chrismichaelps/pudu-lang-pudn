---
type: module
path: "@root/src/Pudn/Object/Manifest/Document.pudu"
fidelity: Active
domain: "[[domain/Manifest]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.88
depth_status: DEEP
tags: [module, deep]
---

# Canonical Manifest & Object Categories

> /** @Pudn.Object.Manifest.Document — 6 object categories, canonical serialization, and Ed25519 manifest signing */

## Purpose

Defines the 6 PUDN `ObjectCategory` kinds (`Immutable`, `Structured`, `Progressive`, `Revisioned`, `Feed`, `LiveMutable`) via a `const` Factory table, canonical deterministic serialization, Merkle commitment binding, seek maps, structured directory entries, and Ed25519 publisher signing/verification.

## Interface

### Signatures

```pudu
export type ObjectCategory = | Immutable | Structured | Progressive | Revisioned | Feed | LiveMutable derives Show, Ord, Encode, Decode
export type CategorySpec = { name: Str, isMutable: Bool, supportsPartialReads: Bool, supportsChildren: Bool } derives Show, Ord, Encode, Decode
export type BlockEntry = { index: Int, offset: Int, length: Int, digestHex: Str } derives Show, Ord, Encode, Decode
export type SeekPoint = { label: Str, byteOffset: Int, blockIndex: Int } derives Show, Ord, Encode, Decode
export type StructuredEntry = { path: Str, childObjectId: Str, byteSize: Int } derives Show, Ord, Encode, Decode
export type Manifest = { ... } derives Show, Ord, Encode, Decode
export fn categorySpec(category: ObjectCategory) -> CategorySpec
export fn buildFromSlices(category: ObjectCategory, name: Str, tenantId: Str, classification: DataClassification, chunking: ChunkingKind, slices: &Array[BlockSlice], seekMap: Array[SeekPoint], children: Array[StructuredEntry], version: Int, parentRevisionId: Option[Str], createdAtMs: Int, expiresAtMs: Option[Int]) -> Fallible[Manifest]
export fn canonicalBytes(manifest: &Manifest) -> Bytes
export fn computeObjectId(manifest: &Manifest) -> Fallible[TypedId]
export fn computeManifestId(manifest: &Manifest) -> Fallible[TypedId]
export fn sign(seedHex: Str, publisherKeyHex: Str, manifest: &Manifest) -> Fallible[Manifest]
export fn verify(manifest: &Manifest, root: &TrustRoot, nowMs: Int) -> Fallible[Bool]
```

## Algorithm

Computes deterministic Merkle root from `slices`, serializes security-critical fields in fixed canonical order for `canonicalBytes`, signs under `Limits.DOMAIN_SIGNATURE`, and verifies Merkle root + trust root + expiry + Ed25519 signature.

## Negative Logic (Prohibited Paths)

- Do NOT trust a manifest whose recomputed Merkle root disagrees with `manifest.merkleRoot`.

## Depth

DEPTH 0.88 (DEEP).

## Grill Log

- **Q:** Should `verify` check both Merkle root consistency and publisher signature?
  **A:** Yes — verifies block-sum == `totalSize`, recomputed Merkle root == `merkleRoot`, expiration, trust root, and Ed25519 signature in one call.

## Referenced by

[[src/_MOC]] · [[domain/Manifest]] · [[src/Pudn/Object/PudnFile/Descriptor]]
