---
type: module
path: "@root/src/Pudn/Object/Id/Identifier.pudu"
fidelity: Active
domain: "[[domain/Object]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.85
depth_status: DEEP
tags: [module, deep]
---

# Domain-Separated Versioned Identifiers

> /** @Pudn.Object.Id.Identifier — domain-separated object, manifest, block, and revision identifiers */

## Purpose

Distinguishes `ObjectId`, `ManifestId`, `BlockId`, and `RevisionId` via a `const` Factory table so hashes from different contexts can never be conflated, supporting algorithm agility through explicit version and algorithm tags.

## Interface

### Signatures

```pudu
export type IdKind = | ObjectId | ManifestId | BlockId | RevisionId derives Show, Ord, Encode, Decode
export type IdKindSpec = { prefix: Str, domainTag: Str } derives Show, Ord, Encode, Decode
export type TypedId = { kind: IdKind, version: Int, algorithm: HashAlgorithm, digestHex: Str } derives Show, Ord, Encode, Decode
export fn kindSpec(kind: IdKind) -> IdKindSpec
export fn derive(kind: IdKind, algorithm: HashAlgorithm, canonicalPayload: &Bytes) -> Fallible[TypedId]
export fn fromMerkleRoot(rootHex: Str) -> Fallible[TypedId]
export fn format(id: &TypedId) -> Str
```

## Algorithm

Object IDs are not hashed from the manifest. `fromMerkleRoot` wraps the 64-hex Merkle root as the `ObjectId` digest, so the same content has one object ID under any name. Object IDs made before this version are different.

Verifies `Profile.hashSpec(algorithm).available`, hashes `domainTag + "|" + version + "|" + canonicalPayload`, and formats `pudn:<kind>:v<version>:<algo>:<hex>`.

## Negative Logic (Prohibited Paths)

- Do NOT silently reinterpret an identifier under an unsupported or different hash algorithm.

## Depth

DEPTH 0.85 (DEEP).

## Grill Log

- **Q:** Format `TypedId` as a URI-like string?
  **A:** Yes — `pudn:obj:v1:sha256-v1:<64hex>` is human-readable, self-describing, and algorithm-versioned.

## Referenced by

[[src/_MOC]] · [[domain/Object]] · [[src/Pudn/Object/Link/ShareLink]]
