---
type: module
path: "@root/src/Pudn/Security/Constants/SecurityLimits.pudu"
fidelity: Active
domain: "[[domain/Tenant]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.78
depth_status: DEEP
tags: [module, deep]
aliases: [SecurityLimits]
---

# Security Limits

> /** @Pudn.Security.Constants.SecurityLimits — cryptographic profile bounds and validation codes */

## Purpose

Defines capability max TTL, envelope cipher suite tag, nonce length, and `PUDN1xxx` security validation codes.

## Interface

### Signatures

```pudu
export const CIPHER_SUITE_V1: Str
export const CIPHER_SUITE_AEAD_V1: Str
export const NONCE_HEX_LENGTH: Int
export const AEAD_NONCE_HEX_LENGTH: Int
export const AEAD_TAG_BYTES: Int
export const MAX_CAPABILITY_TTL_MS: Int
export const CODE_EMPTY_IDENTITY: Str
export const CODE_BAD_PUBLIC_KEY: Str
export const CODE_EMPTY_TENANT: Str
export const CODE_BAD_TTL: Str
export const CODE_BAD_SIGNATURE: Str
```

## Algorithm

Pure `export const` declarations.

## Negative Logic (Prohibited Paths)

- Do NOT hardcode cipher suite names or validation codes in security modules.

## Depth

DEPTH 0.78 (DEEP).

## Grill Log

- **Q:** What is the maximum lifetime for a delegated capability token?
  **A:** 30 days (`2592000000` ms) to enforce short-lived scoped credentials.

## Referenced by

[[src/_MOC]] · [[seams/PolicyEngine]]
