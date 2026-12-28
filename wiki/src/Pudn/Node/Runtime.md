---
type: module
path: "@root/src/Pudn/Node/Runtime.pudu"
fidelity: Active
domain: "[[domain/PudnFile]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.92
depth_status: DEEP
tags: [module, deep]
aliases: [PudnNode, Runtime]
---

# PUDN Node Runtime Facade

> /** @Pudn.Node.Runtime — high-level Pudu-native node lifecycle, publish, file.pudn, pudn:// links, retrieve, stream, and pin */

## Purpose

Provides the unified developer-facing PUDN runtime facade combining chunking, Merkle signing, `.pudn` descriptor files (`file.pudn`), `pudn://` verified share links, verifying storage, tenant-scoped caching, discovery directory, multi-provider exchange, progressive streaming, and telemetry economics.

## Interface

### Signatures

```pudu
export type NodeConfig = { peerId: Str, tenantId: Str, siteId: Str, region: Str, profile: OperatingProfile, roles: Array[NodeRole], seedHex: Str, cacheMaxBytes: Int, eviction: EvictionKind, budget: ResourceBudget } derives Show, Ord, Encode, Decode
export type ShareLink = { objectId: Str, merkleRoot: Str, originHint: Option[Str], rendezvousHint: Option[Str] } derives Show, Ord, Encode, Decode
export type PublishedObject = { objectId: Str, manifestId: Str, descriptor: PudnDescriptor, shareLink: Str, blockCount: Int } derives Show, Ord, Encode, Decode
export type PudnNode = { config: NodeConfig, keyPair: KeyPair, trustRoot: TrustRoot, cache: TenantCache, directory: DiscoveryDirectory, controlPlane: ControlPlaneState, metrics: MetricsSnapshot, descriptors: Map[Str, PudnDescriptor] }
export fn defaultConfig(peerId: Str, tenantId: Str, seedHex: Str) -> NodeConfig
export fn start(config: NodeConfig, trustedKeys: Array[Str], nowMs: Int) -> Fallible[PudnNode]
export fn publish(node: &PudnNode, category: ObjectCategory, name: Str, classification: DataClassification, payload: &Bytes, chunkOptions: &ChunkOptions, originHints: Array[Str], rendezvousHints: Array[Str], nowMs: Int) -> Threaded[PudnNode, PublishedObject]
export fn createShareLink(descriptor: &PudnDescriptor) -> Str
export fn parseShareLink(uri: Str) -> Fallible[ShareLink]
export fn exportPudnFile(node: &PudnNode, objectId: Str, path: Str) -> Fallible[()]
export fn importPudnFile(node: &PudnNode, path: Str, nowMs: Int) -> Fallible[PudnDescriptor]
export fn asProviderSource(node: &PudnNode, tier: TopologyTier, rttMs: Float64, throughputBps: Float64, sourceCostTier: Float64) -> ProviderSource
export fn retrieve(node: &PudnNode, descriptor: &PudnDescriptor, providers: &Array[ProviderSource], options: &ExchangeOptions, nowMs: Int) -> Threaded[PudnNode, ExchangeResult]
export fn openStream(node: &PudnNode, descriptor: &PudnDescriptor, options: StreamOptions, nowMs: Int) -> Fallible[ProgressiveReader]
export fn pinObject(node: &PudnNode, descriptor: &PudnDescriptor) -> Fallible[PudnNode]
export fn inspectObject(node: &PudnNode, descriptor: &PudnDescriptor) -> AvailabilityReport
```

## Algorithm

Orchestrates every lower layer strictly downward without duplicating protocol logic: signs manifests with the node's Ed25519 keypair, persists verified blocks into `node.cache`, verifies `.pudn` files on import, and updates `node.metrics` on every retrieval.

## Negative Logic (Prohibited Paths)

- Do NOT bypass manifest signature verification in `retrieve`, `openStream`, or `importPudnFile`.

## Depth

DEPTH 0.92 (DEEP). Single ergonomic surface hiding 14 internal units.

## Grill Log

- **Q:** Include `pudn://` share links alongside `file.pudn` descriptors?
  **A:** Yes — `pudn://v1/<objectId>?root=<merkleRoot>[&origin=...][&rendezvous=...]` provides one-line link sharing with cryptographic root binding.

## Referenced by

[[src/_MOC]] · [[src/Pudn]]
