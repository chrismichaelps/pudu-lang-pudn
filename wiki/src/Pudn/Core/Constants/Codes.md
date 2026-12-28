---
type: module
path: "@root/src/Pudn/Core/Constants/Codes.pudu"
fidelity: Active
domain: "[[domain/Object]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.80
depth_status: DEEP
tags: [module, deep]
aliases: [Codes]
---

# Codes

> /** @Pudn.Core.Constants.Codes — stable diagnostic and validation error codes */

## Purpose

Defines every `PUDNxxxx` diagnostic and validation code as a named constant so validators, error factories, and tests never compare against raw string literals.

## Interface

### Signatures

```pudu
export const ERR_UNKNOWN: Str
export const ERR_INVALID_ARGUMENT: Str
export const ERR_OUT_OF_BOUNDS: Str
export const ERR_NOT_FOUND: Str
export const ERR_ALREADY_EXISTS: Str
export const ERR_INTEGRITY_FAILURE: Str
export const ERR_SIGNATURE_INVALID: Str
export const ERR_UNAUTHORIZED: Str
export const ERR_POLICY_DENIED: Str
export const ERR_EXPIRED: Str
export const ERR_REVOKED: Str
export const ERR_ROLLBACK_DETECTED: Str
export const ERR_PROTOCOL_VIOLATION: Str
export const ERR_TRANSPORT_FAILURE: Str
export const ERR_PEER_QUARANTINED: Str
export const ERR_RESOURCE_EXHAUSTED: Str
export const ERR_STORAGE_FAILURE: Str
export const ERR_UNSUPPORTED: Str
export const ERR_CANCELLED: Str
export const ERR_TENANT_ISOLATION: Str
```

## Algorithm

Pure `export const` declarations.

## Negative Logic (Prohibited Paths)

- Do NOT embed literal `"PUDN..."` strings in error or validation logic.

## Depth

DEPTH 0.80 (DEEP).

## Grill Log

- **Q:** Should validation rules share the same code namespace?
  **A:** Yes — `PUDN0xxx` for error kinds and `PUDN1xxx`–`PUDN9xxx` for unit validation rules, all exported here.

## Referenced by

[[src/_MOC]] · [[src/Pudn/Core/Errors/Error]]
