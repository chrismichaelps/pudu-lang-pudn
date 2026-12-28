---
type: adr
status: ACCEPTED
date: 2026-12-27
tags: [adr]
---

# ADR-0003: Generic `HasValidator` Fluent Validation Root

## Context

All protocol manifests, `.pudn` files, wire frames, peer records, configurations, and test fact records need uniform, composable validation without scattering ad-hoc checks.

## Decision

Establish `Pudn.Core.Validation.Provider` (`HasValidator` trait, `validate`, `validateOk`, `isValid`, `failures`, `enforce`, `validateAll`, `enforceAll`, `run`) and `Pudn.Core.Validation.Rules` (`schema`, `check`, `holds`, `failures`, `enforce`, `isTrue`, `isFalse`) as the sole seam wrapping `PuduLangValidator`.

## Consequences

- Uniform `PUDNxxxx` diagnostic codes at every unit boundary and fluent schema-driven test suites.

## Referenced by

- [[decisions/_MOC]]
- [[seams/Validation]]
