---
type: module
path: "@root/src/Pudn/Transport/Dtn/Bundle.pudu"
fidelity: Active
domain: "[[domain/Transport]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.85
depth_status: DEEP
tags: [module, deep]
aliases: [DtnBundle, StoreCarryForward]
---

# Delay-Tolerant Networking Store-Carry-Forward Bundles

> /** @Pudn.Transport.Dtn.Bundle — delay-tolerant store-carry-forward bundles, delivery windows, and custody transfer */

## Purpose

Implements delay-tolerant networking (DTN) store-carry-forward bundles for intermittent satellite passes, orbital stations, lunar/Martian relays, maritime/rural links, and disconnected communities where continuous end-to-end connectivity is unavailable.

## Interface

### Signatures

```pudu
export type BundleState = | Queued | InCustody | Delivered | Expired | Dropped derives Show, Ord, Encode, Decode
export type BundleStateSpec = { name: Str, terminal: Bool, forwardable: Bool } derives Show, Ord, Encode, Decode
export type DtnBundle = {
  bundleId: Str,
  objectId: Str,
  blockDigestHex: Str,
  payload: Bytes,
  delayProfile: DelayProfile,
  createdAtMs: Int,
  deliveryWindowStartMs: Int,
  deliveryWindowEndMs: Int,
  expiresAtMs: Int,
  custodyPeerId: Str,
  hopCount: Int,
  maxHops: Int,
  priority: Int,
  state: BundleState
}
export type BundleQueue = { maxBundles: Int, bundles: Array[DtnBundle] }
export fn stateSpec(state: BundleState) -> BundleStateSpec
export fn createQueue(maxBundles: Int) -> BundleQueue
export fn enqueue(queue: &BundleQueue, bundle: DtnBundle, nowMs: Int) -> Fallible[BundleQueue]
export fn transferCustody(queue: &BundleQueue, bundleId: Str, newCustodianPeerId: Str, nowMs: Int) -> Fallible[BundleQueue]
export fn selectForwardable(queue: &BundleQueue, nowMs: Int) -> Array[DtnBundle]
export fn purgeExpired(queue: &BundleQueue, nowMs: Int) -> BundleQueue
```

## Algorithm

1. Validates payload digest via `Verifier.verifyBlock`, checks inverted windows (`deliveryWindowEndMs >= deliveryWindowStartMs`, `expiresAtMs >= createdAtMs`), rejects duplicate `bundleId`, and enforces expiration (`nowMs <= expiresAtMs`), hop ceiling (`hopCount < maxHops`), and queue capacity before accepting a bundle.
2. `transferCustody` increments `hopCount`, records the new `custodyPeerId`, transitions state to `InCustody`, and refuses expired or max-hop-exhausted bundles.
3. `selectForwardable` returns all non-expired bundles whose `[deliveryWindowStartMs, deliveryWindowEndMs]` window is currently open, sorted descending by `priority`.
4. `purgeExpired` removes bundles whose `nowMs > expiresAtMs` so constrained spacecraft or edge storage never fills with stale telemetry.

## Negative Logic (Prohibited Paths)

- Do NOT accept unverified block payloads into the DTN bundle queue.
- Do NOT forward bundles outside their scheduled mission delivery window or past `expiresAtMs`.

## Depth

DEPTH 0.85 (DEEP).

## Grill Log

- **Q:** Should `enqueue` verify the block digest before accepting custody?
  **A:** Yes — poisoned bundles must never waste scarce satellite/deep-space downlink capacity.

## Referenced by

[[src/_MOC]] · [[domain/Transport]] · [[src/Pudn/Core/Types/Profile]]
