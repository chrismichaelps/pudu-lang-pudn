---
type: module
path: "@root/src/Pudn/Core/Types/Profile.pudu"
fidelity: Active
domain: "[[domain/Peer]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.85
depth_status: DEEP
tags: [module, deep]
aliases: [Profile, OperatingProfile, NodeRole, HashAlgorithm]
---

# Profile & Core Kinds

> /** @Pudn.Core.Types.Profile — operating profiles, node roles, hash algorithms, and data classifications via Factory tables */

## Purpose

Defines the foundational PUDN closed `Kind` sum types (`OperatingProfile`, `NodeRole`, `HashAlgorithm`, `DataClassification`) and dispatches every kind's capabilities/facts through `const` Factory tables.

## Interface

### Signatures

```pudu
export type OperatingProfile = | Open | ManagedHybrid | PrivateEnterprise derives Show, Ord, Encode, Decode
export type ProfileSpec = { name: Str, requiresTenantAuth: Bool, allowsPublicDiscovery: Bool, allowsOriginFallback: Bool, failClosedOnOutage: Bool } derives Show, Ord, Encode, Decode

export type NodeRole = | Consumer | Producer | PeerCache | PersistentReplica | Relay | Gateway | DiscoveryService | ManagementNode derives Show, Ord, Encode, Decode
export type RoleSpec = { name: Str, servesBlocks: Bool, storesBlocks: Bool, forwardsTraffic: Bool, administersPolicy: Bool } derives Show, Ord, Encode, Decode

export type HashAlgorithm = | Sha256 | Blake3 derives Show, Ord, Encode, Decode
export type HashSpec = { id: Str, digestBytes: Int, hexLength: Int, available: Bool } derives Show, Ord, Encode, Decode

export type DataClassification = | Public | Internal | Confidential | Restricted derives Show, Ord, Encode, Decode
export type ClassificationSpec = { name: Str, level: Int, failClosed: Bool, requiresEncryption: Bool, allowsCrossTenantDedup: Bool } derives Show, Ord, Encode, Decode

export type DelayProfile = | Terrestrial | Orbital | DeepSpace derives Show, Ord, Encode, Decode
export type DelaySpec = { name: Str, maxHandshakeSkewMs: Int, defaultLeaseTtlMs: Int, storeCarryForward: Bool } derives Show, Ord, Encode, Decode

export type EnergyMode = | GridPowered | BatteryNormal | BatteryLow | SolarHarvest | Survival derives Show, Ord, Encode, Decode
export type EnergySpec = { name: Str, allowBackgroundServing: Bool, allowPrefetch: Bool, maxDutyCyclePercent: Int } derives Show, Ord, Encode, Decode

export type ConsentPolicy = { shareOptIn: Bool, allowBackgroundServing: Bool, allowMeteredTransfer: Bool, maxUplinkBps: Int, trustedCircleIds: Array[Str] } derives Show, Ord, Encode, Decode

export fn profileSpec(profile: OperatingProfile) -> ProfileSpec
export fn roleSpec(role: NodeRole) -> RoleSpec
export fn hashSpec(algo: HashAlgorithm) -> HashSpec
export fn classificationSpec(level: DataClassification) -> ClassificationSpec
export fn delaySpec(profile: DelayProfile) -> DelaySpec
export fn energySpec(mode: EnergyMode) -> EnergySpec
export fn defaultConsent() -> ConsentPolicy
```

## Algorithm

Every `Kind` maps to a prebuilt `Spec` record in a module-level `const` Factory `Map`.

## Negative Logic (Prohibited Paths)

- Do NOT branch on `OperatingProfile`, `NodeRole`, `HashAlgorithm`, or `DataClassification` with if-ladders.

## Depth

DEPTH 0.85 (DEEP).

## Grill Log

- **Q:** Should `HashAlgorithm` include `Blake3` for algorithm agility even when `Sha256` is the primary profile?
  **A:** Yes — `HashSpec.available` explicitly marks `Sha256` as active (`true`) and `Blake3` as reserved (`false`), proving versioned algorithm agility without silent reinterpretation.

## Referenced by

[[src/_MOC]] · [[domain/Peer]] · [[domain/Tenant]]
