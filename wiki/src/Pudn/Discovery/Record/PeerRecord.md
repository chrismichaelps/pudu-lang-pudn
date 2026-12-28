---
type: module
path: "@root/src/Pudn/Discovery/Record/PeerRecord.pudu"
fidelity: Active
domain: "[[seams/Discovery]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.85
depth_status: DEEP
tags: [module, deep]
---

# Signed Expiring Peer & Provider Records

> /** @Pudn.Discovery.Record.PeerRecord — signed, expiring, tenant-scoped provider advertisements */

## Purpose

Signs and verifies expiring `ProviderRecord` advertisements binding `(peerId, tenantId, objectId, endpoints, topologyTier, issuedAtMs, expiresAtMs, publicKeyHex)` with Ed25519 under `DOMAIN_RECORD`.

## Interface

### Signatures

```pudu
export type ProviderRecord = { peerId: Str, tenantId: Str, objectId: Str, publicKeyHex: Str, endpoints: Array[Endpoint], siteId: Str, region: Str, issuedAtMs: Int, expiresAtMs: Int, signatureHex: Str } derives Show, Ord, Encode, Decode
export fn signRecord(seedHex: Str, peerId: Str, tenantId: Str, objectId: Str, publicKeyHex: Str, endpoints: Array[Endpoint], siteId: Str, region: Str, issuedAtMs: Int, expiresAtMs: Int) -> Fallible[ProviderRecord]
export fn verifyRecord(record: &ProviderRecord, root: &TrustRoot, expectedTenantId: Str, nowMs: Int) -> Fallible[Bool]
```

## Algorithm

Verifies tenant isolation (`Error.TenantIsolation`), TTL expiration (`Error.Expired`), key trust (`Identities.isKeyTrusted`), and Ed25519 signature (`DOMAIN_RECORD`).

## Negative Logic (Prohibited Paths)

- Do NOT accept unsigned, expired, or cross-tenant provider records.

## Depth

DEPTH 0.85 (DEEP).

## Grill Log

- **Q:** Should `ProviderRecord` avoid carrying human-readable object filenames?
  **A:** Yes — carries opaque `objectId` only to prevent metadata leakage in discovery directories.

## Referenced by

[[src/_MOC]] · [[seams/Discovery]]
