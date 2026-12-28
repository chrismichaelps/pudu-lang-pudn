---
type: module
path: "@root/src/Pudn/Storage/Replication/Planner.pudu"
fidelity: Active
domain: "[[seams/BlockStore]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.84
depth_status: DEEP
tags: [module, deep]
---

# Failure-Domain Replication Planner

> /** @Pudn.Storage.Replication.Planner — failure-domain-diverse replica placement and repair detection */

## Purpose

Plans replica placement across distinct failure domains (`Node`, `Rack`, `Site`, `Region`, `Provider`) subject to tenant and geographic policy, and computes repair deficits when verified replicas are lost.

## Interface

### Signatures

```pudu
export type ReplicaTarget = { peerId: Str, tenantId: Str, domain: FailureDomainKind, domainId: Str, region: Str, availableBytes: Int } derives Show, Ord, Encode, Decode
export type ReplicationPolicy = { desiredReplicas: Int, minDistinctDomains: Int, requiredDomainKind: FailureDomainKind, allowedRegions: Array[Str] } derives Show, Ord, Encode, Decode
export type ReplicationPlan = { selectedPeers: Array[Str], distinctDomains: Int, deficit: Int, repairNeeded: Bool } derives Show, Ord, Encode, Decode
export fn planPlacement(policy: &ReplicationPolicy, tenantId: Str, objectBytes: Int, candidates: &Array[ReplicaTarget]) -> ReplicationPlan
```

## Algorithm

Filters candidates by matching `tenantId`, allowed regions, and `availableBytes >= objectBytes`; greedily selects candidates from unseen `domainId` values first, then fills remaining replicas up to `desiredReplicas`, reporting any `deficit` and `repairNeeded`.

## Negative Logic (Prohibited Paths)

- Do NOT place a tenant's replicas on nodes belonging to another tenant or disallowed region.

## Depth

DEPTH 0.84 (DEEP).

## Grill Log

- **Q:** Should `planPlacement` succeed with `deficit > 0` rather than failing hard when fewer nodes are online?
  **A:** Yes — returning `ReplicationPlan{deficit, repairNeeded: true}` lets the control plane trigger repair and emit `pudn_replica_count` accurately.

## Referenced by

[[src/_MOC]] · [[seams/BlockStore]]
