---
type: module
path: "@root/src/Pudn/Stream/Reader/ProgressiveReader.pudu"
fidelity: Active
domain: "[[domain/Stream]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.90
depth_status: DEEP
tags: [module, deep]
---

# Verified Progressive Stream Reader

> /** @Pudn.Stream.Reader.ProgressiveReader — verified partial reads, bounded lookahead, backpressure, and seek cancellation */

## Purpose

Allows consumers to read verified byte ranges of an object while the remainder is still downloading, enforces bounded lookahead and buffer backpressure, and reprioritizes/cancels obsolete queued blocks on `seek`.

## Interface

### Signatures

```pudu
export type StreamOptions = { lookaheadBlocks: Int, maxBufferBytes: Int } derives Show, Ord, Encode, Decode
export type ProgressiveReader = { manifest: Manifest, tenantId: Str, cursorOffset: Int, options: StreamOptions, store: BlockStore, prefetchQueue: Array[Int], cancelledBlocks: Array[Int] }
export fn open(manifest: &Manifest, tenantId: Str, store: &BlockStore, options: StreamOptions) -> Fallible[ProgressiveReader]
export fn readRange(reader: &ProgressiveReader, range: &ByteRange, providers: &Array[ProviderSource]) -> Threaded[ProgressiveReader, Bytes]
export fn seek(reader: &ProgressiveReader, targetOffset: Int) -> Fallible[ProgressiveReader]
```

## Algorithm

`readRange` resolves only the blocks intersecting `range`, fetches and verifies missing blocks on demand from `providers` (persisting them into `reader.store`), schedules up to `options.lookaheadBlocks` next blocks into `prefetchQueue` (bounded by `maxBufferBytes`), and returns the exact verified slice without downloading the rest of the object. `seek` moves `cursorOffset`, moves obsolete `prefetchQueue` indices into `cancelledBlocks`, and schedules the new target window.

## Negative Logic (Prohibited Paths)

- Do NOT download the entire object when only a partial range is requested.
- Do NOT expose unverified bytes to the stream consumer.

## Depth

DEPTH 0.90 (DEEP).

## Grill Log

- **Q:** Does `seek` explicitly record cancelled block indices so callers and tests can observe obsolete-request cancellation?
  **A:** Yes — `cancelledBlocks` tracks every obsolete block dropped on seek.

## Referenced by

[[src/_MOC]] · [[domain/Stream]]
