---
type: module
path: "@root/src/Pudn/Discovery/Topology/Hierarchy.pudu"
fidelity: Active
domain: "[[domain/Peer]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.84
depth_status: DEEP
tags: [module, deep]
---

# Enterprise Topology Locality Hierarchy

> /** @Pudn.Discovery.Topology.Hierarchy — 6-tier locality hierarchy and cost penalties via Factory table */

## Purpose

Encodes the enterprise locality preference chain (`SameSegmentPeer -> SiteCache -> SiteGateway -> RegionalCache -> EnterprisePeer -> ApprovedOrigin`) in a `const` Factory table with deterministic locality rank and latency/cost penalties.

## Interface

### Signatures

```pudu
export type TopologyTier = | SameSegmentPeer | SiteCache | SiteGateway | RegionalCache | EnterprisePeer | ApprovedOrigin derives Show, Ord, Encode, Decode
export type TopologySpec = { name: Str, localityRank: Int, localityPenaltyMs: Float64, isOrigin: Bool } derives Show, Ord, Encode, Decode
export type GeoPoint = { latE6: Int, lonE6: Int } derives Show, Ord, Encode, Decode
export type ResidencyPolicy = { allowedRegions: Array[Str], denyCrossBorder: Bool, privacyGridE6: Int } derives Show, Ord, Encode, Decode
export fn tierSpec(tier: TopologyTier) -> TopologySpec
export fn quantizeLocation(point: &GeoPoint, gridE6: Int) -> Fallible[GeoPoint]
export fn distanceKm(a: &GeoPoint, b: &GeoPoint) -> Fallible[Float64]
export fn isResidencyAllowed(policy: &ResidencyPolicy, publisherRegion: Str, candidateRegion: Str) -> Bool
```

## Algorithm

Looks up `TopologyTier` in `const TIERS` Factory table. `quantizeLocation` validates latitude in `[-90000000, 90000000]` and longitude in `[-180000000, 180000000]` before calling native C11 `geoQuantizeE6`.

## Negative Logic (Prohibited Paths)

- Do NOT hardcode locality penalties inside the exchange scheduler.

## Depth

DEPTH 0.84 (DEEP).

## Grill Log

- **Q:** Give `ApprovedOrigin` a higher `localityPenaltyMs` than local peers so peer/cache reuse wins when competitive?
  **A:** Yes — `SameSegmentPeer = 0.0`, `SiteCache = 5.0`, `SiteGateway = 15.0`, `RegionalCache = 30.0`, `EnterprisePeer = 45.0`, `ApprovedOrigin = 80.0`.

## Referenced by

[[src/_MOC]] · [[seams/Discovery]] · [[domain/Exchange]]
