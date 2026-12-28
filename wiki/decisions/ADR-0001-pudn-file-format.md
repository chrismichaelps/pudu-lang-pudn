---
type: adr
status: ACCEPTED
date: 2026-12-27
tags: [adr]
---

# ADR-0001: Canonical `.pudn` Descriptor Format and Odd-Node Merkle Promotion

## Context

PUDN requires a standard portable file format (`file.pudn`) for sharing, publishing, verifying, and resuming objects across open, hybrid, and enterprise deployments. Naive odd-node duplication in Merkle trees introduces second-preimage malleability.

## Decision

1. Standard descriptor files carry the `.pudn` extension and serialize a deterministic canonical envelope with explicit format version, domain tags (`PUDN-OBJ-V1`, `PUDN-MAN-V1`, `PUDN-BLK-V1`, `PUDN-LEAF-V1`, `PUDN-NODE-V1`), sorted canonical field ordering, Merkle root, block descriptors, seek map, publisher key, Ed25519 signature, and origin hints.
2. Merkle trees hash leaves as `SHA256(0x00 || "PUDN-LEAF-V1" || block_digest)` and internal nodes as `SHA256(0x01 || "PUDN-NODE-V1" || left || right)`. An unpaired trailing odd node is **promoted unchanged** to the parent level rather than duplicated. Empty objects map to `SHA256("PUDN-EMPTY-V1")`.

## Consequences

- Eliminates second-preimage and cross-context hash replay attacks.
- Guarantees identical canonical bytes and signatures across independent implementations.

## Referenced by

- [[decisions/_MOC]]
- [[domain/PudnFile]]
