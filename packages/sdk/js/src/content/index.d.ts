// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import type { MediaKind } from '../format/index.js';

/** Byte positions, both inclusive. */
export interface ByteRange { start?: number; end?: number; signal?: AbortSignal }

export class PudnError extends Error {
  readonly status: number;
  readonly code: number;
}

/** One file of an object; every byte it gives has been checked. */
export class ContentFile implements AsyncIterable<Uint8Array> {
  readonly index: number;
  readonly path: string;
  readonly name: string;
  readonly mimeType: string;
  readonly kind: MediaKind;
  readonly offset: number;
  readonly length: number;
  stream(range?: ByteRange): Promise<ReadableStream<Uint8Array>>;
  arrayBuffer(range?: ByteRange): Promise<ArrayBuffer>;
  text(range?: ByteRange): Promise<string>;
  blob(range?: ByteRange): Promise<Blob>;
  [Symbol.asyncIterator](): AsyncIterator<Uint8Array>;
}

export class Emitter<Events> {
  on<E extends keyof Events>(event: E, listener: (...args: Events[E] & unknown[]) => void): this;
  once<E extends keyof Events>(event: E, listener: (...args: Events[E] & unknown[]) => void): this;
  off<E extends keyof Events>(event: E, listener: (...args: Events[E] & unknown[]) => void): this;
}
