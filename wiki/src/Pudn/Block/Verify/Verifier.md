---
type: module
path: "@root/src/Pudn/Block/Verify/Verifier.pudu"
fidelity: Active
domain: "[[domain/Block]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.84
depth_status: DEEP
tags: [module, deep]
---

# Block Verifier

> /** @Pudn.Block.Verify.Verifier — cryptographic block digest and Merkle inclusion verification */

## Purpose

Enforces "verify before trust": verifies raw block bytes against their expected digest and optional Merkle inclusion proof before bytes can transition to `Verified`.

## Interface

### Signatures

```pudu
export fn verifyBlock(expectedDigestHex: Str, payload: &Bytes) -> Fallible[Bool]
export fn verifyBlockWithProof(rootHex: Str, expectedDigestHex: Str, payload: &Bytes, proof: &MerkleProof) -> Fallible[Bool]
```

## Algorithm

Computes `Chunker.digestBlock(payload)`, compares to `expectedDigestHex` (returning `Error.IntegrityFailure` on mismatch), and optionally verifies `Tree.verifyProof(rootHex, expectedDigestHex, proof)`.

## Negative Logic (Prohibited Paths)

- Do NOT accept a block whose digest or Merkle proof mismatches.

## Depth

DEPTH 0.84 (DEEP).

## Grill Log

- **Q:** Should `verifyBlockWithProof` check block digest before Merkle proof?
  **A:** Yes — fast-fail on corrupt payload before walking sibling hashes.

## Referenced by

[[src/_MOC]] · [[src/Pudn/Block/Merkle/Tree]]
