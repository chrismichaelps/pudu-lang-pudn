---
type: module
path: "@root/src/Pudn/Observability/Trace/Span.pudu"
fidelity: Active
domain: "[[domain/Exchange]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.80
depth_status: DEEP
tags: [module, deep]
aliases: [Span]
---

# Structured Trace Spans

> /** @Pudn.Observability.Trace.Span — correlated retrieval, verification, and exchange trace spans */

## Purpose

Records structured end-to-end diagnostic spans (`ManifestResolve`, `ProviderSelect`, `TransportConnect`, `BlockExchange`, `BlockVerify`, `StoragePersist`, `StreamConsume`) with duration and outcome without polluting low-cardinality metric series.

## Interface

### Signatures

```pudu
export type SpanKind = | ManifestResolve | ProviderSelect | TransportConnect | BlockExchange | BlockVerify | StoragePersist | StreamConsume derives Show, Ord, Encode, Decode
export type SpanKindInfo = { name: Str, layer: Str } derives Show, Ord, Encode, Decode
export type TraceSpan = { traceId: Str, spanId: Str, parentSpanId: Option[Str], kind: SpanKind, startedAtMs: Int, durationMs: Int, succeeded: Bool, note: Str } derives Show, Ord, Encode, Decode
export fn kindInfo(kind: SpanKind) -> SpanKindInfo
export fn start(traceId: Str, spanId: Str, parentSpanId: Option[Str], kind: SpanKind, startedAtMs: Int) -> TraceSpan
export fn finish(span: &TraceSpan, endedAtMs: Int, succeeded: Bool, note: Str) -> TraceSpan
```

## Algorithm

Dispatches `SpanKind` via `const SPAN_KINDS` Factory table; computes non-negative `durationMs`.

## Negative Logic (Prohibited Paths)

- Do NOT emit negative durations when clocks skew; clamp at `0`.

## Depth

DEPTH 0.80 (DEEP).

## Grill Log

- **Q:** How should `SpanKind` map to layer metadata?
  **A:** Via a `const` Factory `Map[SpanKind, SpanKindInfo]`.

## Referenced by

[[src/_MOC]] · [[src/Pudn/Observability/Metrics/Registry]]
