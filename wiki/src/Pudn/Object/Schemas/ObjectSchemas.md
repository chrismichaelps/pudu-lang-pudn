---
type: module
path: "@root/src/Pudn/Object/Schemas/ObjectSchemas.pudu"
fidelity: Active
domain: "[[seams/Validation]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.80
depth_status: DEEP
tags: [module, deep]
---

# Object & `.pudn` Validation Schemas

> /** @Pudn.Object.Schemas.ObjectSchemas — fluent validation schemas for manifests and .pudn descriptors */

## Purpose

Defines `Rules.schema` validators for `Manifest` and `PudnDescriptor`.

## Interface

### Signatures

```pudu
export fn manifestSchema() -> Validator.Validator[Manifest]
export fn descriptorSchema() -> Validator.Validator[PudnDescriptor]
export fn enforceManifest(manifest: &Manifest) -> Fallible[Manifest]
export fn enforceDescriptor(descriptor: &PudnDescriptor) -> Fallible[PudnDescriptor]
```

## Algorithm

Composes `Rules.schema` checks over version, Merkle root hex length, non-negative logical size, and hint bounds.

## Negative Logic (Prohibited Paths)

- Do NOT bypass `enforceDescriptor` when writing or loading `.pudn` files.

## Depth

DEPTH 0.80 (DEEP).

## Grill Log

- **Q:** Validate `formatVersion == Limits.PUDN_FILE_FORMAT_VERSION` in `descriptorSchema`?
  **A:** Yes — rejects unknown future or downgraded descriptor formats immediately.

## Referenced by

[[src/_MOC]] · [[seams/Validation]]
