// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { ContentFile, Emitter, PudnError } from '../content/index.js';
import type { Created } from '../format/index.js';

export { PudnError };
export type { ByteRange } from '../content/index.js';

/** Where verified blocks are kept. */
export interface BlockStore {
  readonly size: number;
  has(index: number): boolean;
  read(index: number): Promise<Uint8Array>;
  write(index: number, bytes: Uint8Array): Promise<void>;
}

export class MemoryStore implements BlockStore {
  readonly size: number;
  has(index: number): boolean;
  read(index: number): Promise<Uint8Array>;
  write(index: number, bytes: Uint8Array): Promise<void>;
}

export class RemoteFile extends ContentFile {
  readonly object: RemoteObject;
}

interface RemoteEvents {
  progress: [RemoteObject];
  done: [RemoteObject];
  disconnect: [Error];
}

export class RemoteObject extends Emitter<RemoteEvents> {
  readonly link: string;
  readonly name: string;
  readonly totalBytes: number;
  readonly doneBytes: number;
  readonly publisherKey: string | null;
  readonly files: RemoteFile[];
  readonly isDone: boolean;
  /** From 0 to 1. */
  readonly progress: number;
  readonly sources: number;
  streamBytes(start: number, end: number, signal?: AbortSignal): ReadableStream<Uint8Array>;
  download(options?: { signal?: AbortSignal }): Promise<this>;
  /** Give others at these relays the blocks that are here. */
  share(relays?: string[]): Promise<Host>;
  close(): void;
}

export class Host extends Emitter<{ disconnect: [Error] }> {
  readonly link?: string;
  readonly callers: number;
  close(): void;
}

export interface OpenOptions {
  /** Relays to ask besides those in the link: `host:port`, or a `wss://` address. */
  relays?: string[];
  store?: BlockStore;
  /** Allow web addresses on this computer and its own network. Pages ignore it. */
  nearby?: boolean;
  signal?: AbortSignal;
}

export function openLink(link: string, options?: OpenOptions): Promise<RemoteObject>;
export function shareObject(created: Created, options: { relays: string[] }): Promise<Host>;
