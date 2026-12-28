---
type: module
path: "@root/src/Pudn/Security/Capability/Token.pudu"
fidelity: Active
domain: "[[domain/Tenant]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.84
depth_status: DEEP
tags: [module, deep]
aliases: [CapabilityToken]
---

# Scoped Object Capability Tokens

> /** @Pudn.Security.Capability.Token — tenant-scoped, expiring, signed object capability tokens */

## Purpose

Issues and verifies delegated Ed25519-signed capability tokens binding `(tokenId, tenantId, objectId, subjectId, actions, issuedAtMs, expiresAtMs, issuerKeyHex)`.

## Interface

### Signatures

```pudu
export type CapabilityAction = | Read | Write | Publish | Stream | Sync | Admin derives Show, Ord, Encode, Decode
export type ActionSpec = { name: Str, mutatesState: Bool, requiresAdmin: Bool } derives Show, Ord, Encode, Decode
export type CapabilityToken = { tokenId: Str, tenantId: Str, objectId: Str, subjectId: Str, actions: Array[CapabilityAction], issuedAtMs: Int, expiresAtMs: Int, issuerKeyHex: Str, signatureHex: Str } derives Show, Ord, Encode, Decode
export fn actionSpec(action: CapabilityAction) -> ActionSpec
export fn issue(seedHex: Str, issuerKeyHex: Str, tokenId: Str, tenantId: Str, objectId: Str, subjectId: Str, actions: Array[CapabilityAction], issuedAtMs: Int, expiresAtMs: Int) -> Fallible[CapabilityToken]
export fn verify(token: &CapabilityToken, root: &TrustRoot, expectedTenantId: Str, expectedObjectId: Str, requiredAction: CapabilityAction, nowMs: Int) -> Fallible[Bool]
```

## Algorithm

Checks issuer key against `TrustRoot`, enforces tenant match (`Error.TenantIsolation`), object scope (`"*"` or exact match), expiration (`nowMs >= expiresAtMs` → `Error.Expired`), action membership, and domain-separated Ed25519 signature (`Limits.DOMAIN_CAPABILITY`).

## Negative Logic (Prohibited Paths)

- Do NOT accept expired tokens or tokens from another tenant.

## Depth

DEPTH 0.84 (DEEP).

## Grill Log

- **Q:** Should capability tokens support wildcard object scope `"*"` for tenant-wide readers?
  **A:** Yes — `token.objectId == "*"` or `token.objectId == expectedObjectId`, while `tenantId` NEVER wildcards.

## Referenced by

[[src/_MOC]] · [[seams/PolicyEngine]]
