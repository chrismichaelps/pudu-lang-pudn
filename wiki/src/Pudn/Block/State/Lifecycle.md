---
type: module
path: "@root/src/Pudn/Block/State/Lifecycle.pudu"
fidelity: Active
domain: "[[domain/Block]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.85
depth_status: DEEP
tags: [module, deep]
---

# Block Lifecycle State Machine

> /** @Pudn.Block.State.Lifecycle — explicit 6-state block lifecycle and legal transition enforcement */

## Purpose

Implements the explicit block state machine (`Unknown`, `Requested`, `Received`, `Verified`, `Persisted`, `Evicted`) via a `const` Factory table so unverified bytes can never be exposed as readable or complete.

## Interface

### Signatures

```pudu
export type BlockState = | Unknown | Requested | Received | Verified | Persisted | Evicted derives Show, Ord, Encode, Decode
export type BlockStateSpec = { name: Str, isReadable: Bool, isDurable: Bool, isVerified: Bool, allowedNext: Array[BlockState] } derives Show, Ord, Encode, Decode
export fn stateSpec(state: BlockState) -> BlockStateSpec
export fn transition(current: BlockState, next: BlockState) -> Fallible[BlockState]
export fn isReadable(state: BlockState) -> Bool
```

## Algorithm

Looks up `current` in `const STATES` Factory table and verifies `next` is in `allowedNext`; refuses illegal jumps (e.g., `Received -> Persisted` bypassing `Verified`) with `Error.ProtocolViolation`.

## Negative Logic (Prohibited Paths)

- Do NOT allow `Received -> Persisted` or `Unknown -> Verified` transitions.

## Depth

DEPTH 0.85 (DEEP).

## Grill Log

- **Q:** Can an `Evicted` block be re-requested?
  **A:** Yes — `Evicted -> Requested` is legal for cache misses after eviction.

## Referenced by

[[src/_MOC]] · [[domain/Block]]
