---
type: module
path: "@root/src/Pudn/Object/Link/ShareLink.pudu"
tags: [module, link]
---

# Share Link (`pudn://v1/`)

> /** @Pudn.Object.Link.ShareLink — pudn:// links that commit to content, descriptor bytes, and starting peers */

## Purpose

Builds, formats, and parses `pudn://v1/<objectId>?...` links. Only `root` (the Merkle root) and `meta` (the digest of the descriptor) are commitments. Everything else is a hint.

## Link form

`pudn://v1/<objectId>?root=<merkle root>&meta=<sha256 of the exact descriptor bytes>&name=<percent-encoded>&peer=<host:port>&relay=<host:port>`

- `objectId` is `pudn:obj:v1:sha256-v1:<merkle root>`, derived from `root`. Object IDs made before this version are different.
- `root` pins the content; `meta` pins names, sizes, and types.
- Up to 8 `peer` and 4 `relay` parameters. IPv6 is written `[::1]:7001`; DNS names are allowed. Malformed peers and relays are ignored.
- Unknown parameters are ignored. A repeated or malformed `root` or `meta` is refused.
- A link carries no location that must be trusted: every block is hash-checked.

## Interface

### Types

```pudu
export type ShareLink = {
  objectId: Str,
  merkleRoot: Str,
  metaHex: Option[Str],
  name: Option[Str],
  peers: Array[Str],
  relays: Array[Str],
  originHint: Option[Str],
  rendezvousHint: Option[Str]
} derives Show, Ord, Encode, Decode
```

### Signatures

```pudu
export fn create(merkleRoot: Str, name: Str, descriptorText: Str) -> Fallible[ShareLink]
export fn metaOf(descriptorText: Str) -> Str
export fn format(link: &ShareLink) -> Str
export fn parse(uri: Str) -> Fallible[ShareLink]
```

## Algorithm

- `create` derives the object ID from `merkleRoot` and sets `metaHex` to `metaOf(descriptorText)`.
- `metaOf` is the lowercase hex SHA-256 of the exact descriptor bytes.
- `format` writes the canonical form; `parse` is its inverse.
- `parse` keeps the first valid `name` (a portable path without `/`), at most `MAX_LINK_PEERS` (8) peers and `MAX_LINK_RELAYS` (4) relays, and ignores malformed ones.

## Negative Logic (Prohibited Paths)

- Do NOT accept a link whose `objectId` does not match its `root`.
- Do NOT trust a peer or relay address because a link carries it.

## Referenced by

- [[src/_MOC]]
- [[src/Pudn/Object/PudnFile/Portable]]
- [[src/PudnSdk]]
- [[src/Pudn/Object/Constants/ObjectLimits]]
- [[src/Pudn/Object/Id/Identifier]]
