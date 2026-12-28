---
type: module
path: "@root/src/Pudn/Security/Identity/KeyIdentity.pudu"
fidelity: Active
domain: "[[domain/Peer]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.85
depth_status: DEEP
tags: [module, deep]
aliases: [KeyIdentity, TrustRoot]
---

# Key Identity & Supply-Chain Trust Root

> /** @Pudn.Security.Identity.KeyIdentity — peer/publisher identities, trust roles, key rotation, revocation, and rollback protection */

## Purpose

Models cryptographic peer and publisher identities, supply-chain `TrustRole` kinds (`Root`, `Targets`, `Snapshot`, `Timestamp`) via a `const` Factory table, and a `TrustRoot` supporting key rotation, explicit revocation, and monotonic version rollback protection.

## Interface

### Signatures

```pudu
export type TrustRole = | Root | Targets | Snapshot | Timestamp derives Show, Ord, Encode, Decode
export type TrustRoleSpec = { name: Str, thresholdRequired: Int, canRotateKeys: Bool, signsTargets: Bool } derives Show, Ord, Encode, Decode
export type SignatureAlgorithm = | Ed25519 | MlDsa65 | SlhDsa128 derives Show, Ord, Encode, Decode
export type SignatureAlgoSpec = { id: Str, postQuantum: Bool, available: Bool, publicKeyBytes: Int, signatureBytes: Int } derives Show, Ord, Encode, Decode
export type PrincipalKind = | Human | Device | Organization | AutonomousAgent | PublicInstitution derives Show, Ord, Encode, Decode
export type PrincipalSpec = { name: Str, requiresHumanSponsor: Bool, rateLimitedByDefault: Bool } derives Show, Ord, Encode, Decode
export fn signatureAlgoSpec(algo: SignatureAlgorithm) -> SignatureAlgoSpec
export fn principalSpec(kind: PrincipalKind) -> PrincipalSpec
export type PeerIdentity = { peerId: Str, publicKeyHex: Str, tenantId: Str, roles: Array[NodeRole] } derives Show, Ord, Encode, Decode
export type PublisherIdentity = { publisherId: Str, publicKeyHex: Str, role: TrustRole, keyVersion: Int } derives Show, Ord, Encode, Decode
export type TrustRoot = { trustedKeys: Array[Str], revokedKeys: Array[Str], minVersions: Map[Str, Int] }
export fn roleSpec(role: TrustRole) -> TrustRoleSpec
export fn createTrustRoot(initialKeys: Array[Str]) -> TrustRoot
export fn isKeyTrusted(root: &TrustRoot, publicKeyHex: Str) -> Fallible[Bool]
export fn revokeKey(root: &TrustRoot, publicKeyHex: Str) -> TrustRoot
export fn rotateKey(root: &TrustRoot, oldKeyHex: Str, newKeyHex: Str) -> TrustRoot
export fn checkAndAdvanceVersion(root: &TrustRoot, subjectId: Str, version: Int) -> Fallible[TrustRoot]
```

## Algorithm

Checks `revokedKeys` first (returning `Error.Revoked`), then `trustedKeys` (returning `Error.Unauthorized` if absent). `checkAndAdvanceVersion` rejects any `version < minVersions[subjectId]` with `Error.RollbackDetected`.

## Negative Logic (Prohibited Paths)

- Do NOT accept a revoked key even if it also appears in `trustedKeys`.
- Do NOT allow version regression on any subject.

## Depth

DEPTH 0.85 (DEEP).

## Grill Log

- **Q:** Does `rotateKey` immediately revoke `oldKeyHex`?
  **A:** Yes — adds `newKeyHex` to `trustedKeys` and appends `oldKeyHex` to `revokedKeys` atomically.

## Referenced by

[[src/_MOC]] · [[domain/Peer]]
