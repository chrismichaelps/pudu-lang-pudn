---
type: module
path: "@root/src/Pudn/Security/Schemas/SecuritySchemas.pudu"
fidelity: Active
domain: "[[seams/Validation]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.80
depth_status: DEEP
tags: [module, deep]
aliases: [SecuritySchemas]
---

# Security Validation Schemas

> /** @Pudn.Security.Schemas.SecuritySchemas — fluent validation schemas for identities, capabilities, and tenant policies */

## Purpose

Provides reusable `Rules.schema` validators and `HasValidator` implementations for `PeerIdentity`, `CapabilityToken`, and `TenantPolicy`.

## Interface

### Signatures

```pudu
export fn peerIdentitySchema() -> Validator.Validator[PeerIdentity]
export fn capabilitySchema() -> Validator.Validator[CapabilityToken]
export fn tenantPolicySchema() -> Validator.Validator[TenantPolicy]
export fn validatePeerIdentity(id: &PeerIdentity) -> Validation.ValidationResult
export fn enforcePeerIdentity(id: &PeerIdentity) -> Fallible[PeerIdentity]
export fn enforceTenantPolicy(policy: &TenantPolicy) -> Fallible[TenantPolicy]
```

## Algorithm

Composes `Rules.schema` + `Rules.check` using `Predicates` and `SecurityLimits` codes.

## Negative Logic (Prohibited Paths)

- Do NOT call `Validator.validate` directly; delegate to `Rules` / `Provider`.

## Depth

DEPTH 0.80 (DEEP).

## Grill Log

- **Q:** Keep schemas in the `Schemas` tier separate from domain logic?
  **A:** Yes — preserves clean tiering and matches the Pudu Grammar Law.

## Referenced by

[[src/_MOC]] · [[seams/Validation]]
