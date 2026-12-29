// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

const BUCKET_MS = 250;
const WINDOW_MS = 3000;
const KEPT_BUCKETS = 1200;

/** Bytes over time: the speed now, and what it was. */
export class Meter {
  #buckets = new Map();
  #first = Infinity;
  total = 0;

  add(at, bytes) {
    const bucket = Math.floor(at / BUCKET_MS);
    this.#buckets.set(bucket, (this.#buckets.get(bucket) ?? 0) + bytes);
    this.#first = Math.min(this.#first, bucket);
    this.total += bytes;
    if (this.#buckets.size > KEPT_BUCKETS) this.#buckets.delete(this.#buckets.keys().next().value);
  }

  /** Bytes per second over the last moments before `now`. */
  rate(now) {
    const end = Math.floor(now / BUCKET_MS);
    const count = Math.max(1, Math.min(WINDOW_MS / BUCKET_MS, end - this.#first));
    let sum = 0;
    for (let bucket = end - count; bucket < end; bucket++) sum += this.#buckets.get(bucket) ?? 0;
    return sum * 1000 / (count * BUCKET_MS);
  }

  /** Speeds from `from` to `to`, one for each step of a second. */
  series(from, to, step = 1000) {
    const wide = Math.max(1, Math.round(step / BUCKET_MS));
    const points = [];
    for (let bucket = Math.floor(from / BUCKET_MS / wide) * wide; bucket < to / BUCKET_MS; bucket += wide) {
      let sum = 0;
      for (let i = 0; i < wide; i++) sum += this.#buckets.get(bucket + i) ?? 0;
      points.push({ at: bucket * BUCKET_MS, rate: sum * 1000 / (wide * BUCKET_MS) });
    }
    return points;
  }
}
