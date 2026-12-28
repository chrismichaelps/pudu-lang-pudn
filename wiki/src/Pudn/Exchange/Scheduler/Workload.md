---
type: module
path: "@root/src/Pudn/Exchange/Scheduler/Workload.pudu"
fidelity: Active
domain: "[[domain/Exchange]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.84
depth_status: DEEP
tags: [module, deep]
---

# Workload Scheduling Policies & Transfer State

> /** @Pudn.Exchange.Scheduler.Workload — workload scheduling strategies and transfer lifecycle via Factory tables */

## Purpose

Defines the 6 `WorkloadKind` strategies (`ColdStatic`, `PopularStatic`, `SequentialStream`, `RandomAccess`, `MutableFeed`, `ModelDataset`) and `TransferState` via `const` Factory tables.

## Interface

### Signatures

```pudu
export type WorkloadKind = | ColdStatic | PopularStatic | SequentialStream | RandomAccess | MutableFeed | ModelDataset derives Show, Ord, Encode, Decode
export type WorkloadSpec = { name: Str, allowsParallelMultiSource: Bool, allowsOriginFallback: Bool, prefersSequential: Bool, hedgingEnabled: Bool, defaultWindow: Int } derives Show, Ord, Encode, Decode
export type TransferState = | Pending | Active | Paused | Completed | Cancelled | Failed derives Show, Ord, Encode, Decode
export type ExchangeOptions = { workload: WorkloadKind, maxConcurrentRequests: Int, maxPerPeerInFlight: Int, allowOriginFallback: Bool, verifyMerkleProofs: Bool } derives Show, Ord, Encode, Decode
export fn workloadSpec(kind: WorkloadKind) -> WorkloadSpec
export fn defaultOptions(workload: WorkloadKind) -> ExchangeOptions
```

## Algorithm

Dispatches workload policy attributes through `const WORKLOADS: Map[WorkloadKind, WorkloadSpec]`.

## Negative Logic (Prohibited Paths)

- Do NOT branch on `WorkloadKind` with if-ladders.

## Depth

DEPTH 0.84 (DEEP).

## Grill Log

- **Q:** Enable `verifyMerkleProofs` by default?
  **A:** Yes — "verify before trust" is non-negotiable by default.

## Referenced by

[[src/_MOC]] · [[src/Pudn/Exchange/Engine/Session]]
