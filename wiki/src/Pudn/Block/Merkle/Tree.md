---
type: module
path: "@root/src/Pudn/Block/Merkle/Tree.pudu"
fidelity: Active
domain: "[[domain/Block]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.90
depth_status: DEEP
tags: [module, deep]
---

# Domain-Separated Merkle Tree (Odd-Node Promotion)

> /** @Pudn.Block.Merkle.Tree — domain-separated Merkle roots and inclusion proofs with odd-node promotion */

## Purpose

Constructs collision-resistant, second-preimage-resistant Merkle roots and verifiable inclusion proofs for empty, single-block, odd-sized, and large block lists per [[decisions/ADR-0001-pudn-file-format]].

## Interface

### Signatures

```pudu
export type ProofSide = | Left | Right derives Show, Ord, Encode, Decode
export type ProofStep = { side: ProofSide, siblingHex: Str } derives Show, Ord, Encode, Decode
export type MerkleProof = { leafIndex: Int, leafCount: Int, steps: Array[ProofStep] } derives Show, Ord, Encode, Decode
export fn emptyRoot() -> Str
export fn hashLeaf(blockDigestHex: Str) -> Str
export fn hashNode(leftHex: Str, rightHex: Str) -> Str
export fn buildRoot(blockDigests: &Array[Str]) -> Str
export fn generateProof(blockDigests: &Array[Str], leafIndex: Int) -> Fallible[MerkleProof]
export fn verifyProof(rootHex: Str, blockDigestHex: Str, proof: &MerkleProof) -> Bool
```

## Algorithm

Leaves hash `0x00 || DOMAIN_MERKLE_LEAF || blockDigestHex`. Internal nodes hash `0x01 || DOMAIN_MERKLE_NODE || left || right`. An unpaired trailing odd node is promoted unchanged to the parent level.

## Negative Logic (Prohibited Paths)

- Do NOT duplicate an unpaired odd node (prevents Merkle second-preimage malleability).

## Depth

DEPTH 0.90 (DEEP).

## Grill Log

- **Q:** Does single-block tree root equal `hashLeaf(d0)`?
  **A:** Yes — leaf domain separation ensures a single-block root can never collide with an internal node or raw block digest.

## Referenced by

[[src/_MOC]] · [[decisions/ADR-0001-pudn-file-format]] · [[src/Pudn/Block/Verify/Verifier]]
