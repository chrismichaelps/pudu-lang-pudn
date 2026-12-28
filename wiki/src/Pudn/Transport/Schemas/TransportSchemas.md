---
type: module
path: "@root/src/Pudn/Transport/Schemas/TransportSchemas.pudu"
fidelity: Active
domain: "[[seams/Validation]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.78
depth_status: DEEP
tags: [module, deep]
---

# Transport Validation Schemas

> /** @Pudn.Transport.Schemas.TransportSchemas — fluent validation schemas for wire frames and endpoints */

## Purpose

Validates `WireFrame` and `Endpoint` contracts through `Pudn.Core.Validation.Rules`.

## Interface

### Signatures

```pudu
export fn wireFrameSchema() -> Validator.Validator[WireFrame]
export fn endpointSchema() -> Validator.Validator[Endpoint]
export fn enforceWireFrame(frame: &WireFrame) -> Fallible[WireFrame]
export fn enforceEndpoint(endpoint: &Endpoint) -> Fallible[Endpoint]
```

## Algorithm

Composes `Rules.schema` checks over magic, version, streamId, and non-empty endpoint address.

## Negative Logic (Prohibited Paths)

- Do NOT bypass schema enforcement on incoming frames.

## Depth

DEPTH 0.78 (DEEP).

## Grill Log

- **Q:** Enforce `streamId >= 0` in `wireFrameSchema`?
  **A:** Yes — negative stream IDs are protocol violations.

## Referenced by

[[src/_MOC]] · [[seams/Validation]]
