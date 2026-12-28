---
type: module
path: "@root/src/Pudn/Core/Errors/Error.pudu"
fidelity: Active
domain: "[[domain/Object]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.84
depth_status: DEEP
tags: [module, deep]
aliases: [Error, PudnError]
---

# Error

> /** @Pudn.Core.Errors.Error — single categorized error value and fallible templates */

## Purpose

Provides the closed `ErrorKind` sum type dispatched via a `const` Factory table (`KINDS`), the `PudnError` record, `Fallible[T]`, `Threaded[S, T, E]`, and `Attempt` templates.

## Interface

### Signatures

```pudu
export type ErrorKind =
  | InvalidArgument
  | OutOfBounds
  | NotFound
  | AlreadyExists
  | IntegrityFailure
  | SignatureInvalid
  | Unauthorized
  | PolicyDenied
  | Expired
  | Revoked
  | RollbackDetected
  | ProtocolViolation
  | TransportFailure
  | PeerQuarantined
  | ResourceExhausted
  | StorageFailure
  | Unsupported
  | Cancelled
  | TenantIsolation
derives Show, Ord, Encode, Decode

export type KindInfo = { code: Str, title: Str, retryable: Bool } derives Show, Ord, Encode, Decode
export type PudnError = { kind: ErrorKind, message: Str } derives Show, Ord, Encode, Decode
export type Fallible[T] = Result[T, PudnError]
export template Threaded[S, T, E = PudnError] { Result[(S, T), E] }
export template Attempt[I, O = I] { TryMapper[I, O, PudnError] }
export template AttemptOn[S, R = S] { TryProjection[S, R, PudnError] }
export template AttemptWith[A, B, O = B] { TryBiMapper[A, B, O, PudnError] }

export fn info(kind: ErrorKind) -> KindInfo
export fn raise(kind: ErrorKind, message: Str) -> PudnError
export fn fail[T](kind: ErrorKind, message: Str) -> Fallible[T]
export fn code(error: &PudnError) -> Str
export fn isRetryable(error: &PudnError) -> Bool
export fn render(error: &PudnError) -> Str
```

## Algorithm

Looks up `ErrorKind` in `const KINDS: Map[ErrorKind, KindInfo]` with `UNKNOWN` fallback; formats `error[PUDNxxxx] title: message`.

## Negative Logic (Prohibited Paths)

- Do NOT dispatch `ErrorKind` with an if-ladder or match chain.
- Do NOT write `Result[T, PudnError]` in other modules — always import `Fallible`.

## Depth

DEPTH 0.84 (DEEP).

## Grill Log

- **Q:** Should `KindInfo` include `retryable: Bool`?
  **A:** Yes — lets the exchange engine and transport layer distinguish transient failures (`TransportFailure`, `ResourceExhausted`) from permanent security/integrity refusals (`IntegrityFailure`, `SignatureInvalid`, `TenantIsolation`) via the Factory table.

## Referenced by

[[src/_MOC]] · [[src/Pudn/Core/Validation/Provider]] · [[src/Pudn/Core/Validation/Rules]]
