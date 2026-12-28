---
type: module
path: "@root/src/Pudn/Exchange/Engine/Session.pudu"
fidelity: Active
domain: "[[domain/Exchange]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.92
depth_status: DEEP
tags: [module, deep]
---

# Adaptive Multi-Provider Exchange Engine

> /** @Pudn.Exchange.Engine.Session — multi-provider retrieval, resume, corruption rejection, quarantine, and origin fallback */

## Purpose

Coordinates multi-source block retrieval for a verified `Manifest`: skips blocks already persisted in `BlockStore` (resumability), selects optimal providers per block via `ProviderScore`, enforces per-peer fairness, verifies every block against its digest and Merkle proof, quarantines malicious/corrupt providers, falls back to origin providers, and updates `MetricsSnapshot`.

## Interface

### Signatures

```pudu
export type ProviderSource = { metrics: ProviderMetrics, blocks: Map[Str, Bytes] }
export type ExchangeResult = { state: TransferState, store: BlockStore, metrics: MetricsSnapshot, verifiedBlocks: Int, resumedBlocks: Int, rejectedAttempts: Int, quarantinedPeers: Array[Str], assembledPayload: Bytes }
export fn retrieve(manifest: &Manifest, tenantId: Str, existingStore: &BlockStore, initialMetrics: &MetricsSnapshot, providers: &Array[ProviderSource], options: &ExchangeOptions) -> Fallible[ExchangeResult]
```

## Algorithm

1. Collects all `BlockEntry` digests from `manifest` for Merkle proof generation.
2. For each block in `manifest.blocks`:
   - If `Stores.hasBlock(store, tenantId, digestHex)` is true, reuses retained verified bytes (`resumedBlocks += 1`, zero re-download!).
   - Otherwise ranks eligible providers carrying `digestHex` by `ProviderScore.score`, enforcing per-peer fairness.
   - Fetches bytes, verifies BOTH block digest AND Merkle proof (`Verifier.verifyBlockWithProof`).
   - On corruption: increments `corruptStrikes`, records rejection, quarantines peer at `MAX_CORRUPT_STRIKES`, and immediately fails over to the next ranked provider (or origin fallback).
   - On success: persists into `BlockStore`, updates `MetricsSnapshot` (origin vs peer bytes), and appends verified bytes to output.
3. Never marks `Completed` until every block is verified and assembled byte length equals `manifest.totalSize`.

## Negative Logic (Prohibited Paths)

- Do NOT re-download blocks already verified and retained in `existingStore`.
- Do NOT expose corrupt bytes or complete a transfer with missing/unverified blocks.

## Depth

DEPTH 0.92 (DEEP). Core data-plane heart of PUDN.

## Grill Log

- **Q:** How does fairness prevent one peer from serving all blocks when multiple equal-cost peers exist?
  **A:** Tracks per-peer dispatch count as simulated queue depth (`queueDepth + assignedCount`), naturally spreading parallel requests across healthy peers while preserving locality preference.

## Referenced by

[[src/_MOC]] · [[domain/Exchange]] · [[decisions/ADR-0004-exchange-cost-scheduler]]
