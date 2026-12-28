---
type: module
path: "@root/src/Pudn/Discovery/Pipeline/Resolver.pudu"
fidelity: Active
domain: "[[seams/Discovery]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
seam: "[[seams/Discovery]]"
depth_score: 0.88
depth_status: DEEP
tags: [module, deep]
---

# Local-First Discovery Pipeline (Chain of Responsibility)

> /** @Pudn.Discovery.Pipeline.Resolver — 5-stage local-first, tenant-isolated, rate-limited provider discovery */

## Purpose

Chains the 5 discovery stages (`LocalProcess -> LanDiscovery -> WorkspaceRendezvous -> DistributedDirectory -> OriginFallback`) honoring `OperatingProfile`, tenant isolation, record expiration, and publication rate limits.

## Interface

### Signatures

```pudu
export type DiscoveryStage = | LocalProcess | LanDiscovery | WorkspaceRendezvous | DistributedDirectory | OriginFallback derives Show, Ord, Encode, Decode
export type StageSpec = { name: Str, priority: Int, requiresPublicNetwork: Bool } derives Show, Ord, Encode, Decode
export type DirectoryEntry = { stage: DiscoveryStage, tier: TopologyTier, record: ProviderRecord } derives Show, Ord, Encode, Decode
export type DiscoveryDirectory = { entries: Array[DirectoryEntry], publishCounts: Map[Str, Int] }
export fn stageSpec(stage: DiscoveryStage) -> StageSpec
export fn createDirectory() -> DiscoveryDirectory
export fn publish(dir: &DiscoveryDirectory, stage: DiscoveryStage, tier: TopologyTier, record: &ProviderRecord, root: &TrustRoot, nowMs: Int) -> Fallible[DiscoveryDirectory]
export fn lookup(dir: &DiscoveryDirectory, tenantId: Str, objectId: Str, profile: OperatingProfile, nowMs: Int) -> Array[DirectoryEntry]
```

## Algorithm

`publish` enforces per-peer rate limit (`MAX_PUBLISH_PER_WINDOW`) and calls `PeerRecord.verifyRecord`. `lookup` filters strictly by `tenantId`, `objectId`, non-expired TTL, and `profileSpec.allowsPublicDiscovery` (skipping `DistributedDirectory` in private/hybrid profiles), ordering results by stage priority and locality rank.

## Negative Logic (Prohibited Paths)

- Do NOT return expired records or records belonging to another tenant.

## Depth

DEPTH 0.88 (DEEP).

## Grill Log

- **Q:** Skip `DistributedDirectory` automatically in `PrivateEnterprise` profile?
  **A:** Yes — `Profiles.profileSpec(profile).allowsPublicDiscovery` governs stage eligibility cleanly.

## Referenced by

[[src/_MOC]] · [[seams/Discovery]]
