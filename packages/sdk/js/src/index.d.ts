// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import type { MediaKind } from './format.js';

export { createDescriptor, formatLink, parseDescriptor, parseLink, PudnFormatError } from './format.js';
export type { BlockEntry, CreateOptions, Created, Descriptor, FileEntry, MediaKind, ShareLink } from './format.js';

export type ObjectState =
  | 'queued' | 'hashing' | 'resolving' | 'downloading' | 'verifying' | 'seeding' | 'paused' | 'error' | 'partial';

export interface ObjectInfo {
  id: string;
  state: ObjectState;
  name: string;
  objectId: string;
  link: string;
  path: string;
  streamUrl: string;
  error: string;
  publisherKey: string;
  signed: boolean;
  downloaded: boolean;
  totalBytes: number;
  doneBytes: number;
  blockCount: number;
  doneBlocks: number;
  fileCount: number;
  peersKnown: number;
  peersActive: number;
  downloadRate: number;
  uploadRate: number;
  uploadedBytes: number;
}

export interface SessionStatus { name: string; version: string; pid: number; peerPort: number; gatewayPort: number; objects: number; network: NetworkStatus }
/** `nodes` answered lately; `address` is where people outside reach the session, empty when unknown. */
export interface NetworkStatus { directory: boolean; nodes: number; routerOpen: boolean; address: string }

/** Byte positions, both inclusive. */
export interface ByteRange { start?: number; end?: number; signal?: AbortSignal }

export class PudnError extends Error {
  readonly status: number;
  readonly code: number;
}

export class PudnFile implements AsyncIterable<Uint8Array> {
  readonly object: PudnObject;
  readonly index: number;
  readonly path: string;
  readonly name: string;
  readonly mimeType: string;
  readonly kind: MediaKind;
  readonly offset: number;
  readonly length: number;
  readonly doneBytes: number;
  readonly selected: boolean;
  readonly playable: boolean;
  /** Works directly as the address of a media player. */
  readonly streamUrl: string;
  stream(range?: ByteRange): Promise<ReadableStream<Uint8Array>>;
  arrayBuffer(range?: ByteRange): Promise<ArrayBuffer>;
  text(range?: ByteRange): Promise<string>;
  blob(range?: ByteRange): Promise<Blob>;
  [Symbol.asyncIterator](): AsyncIterator<Uint8Array>;
}

interface ObjectEvents {
  update: [PudnObject];
  metadata: [PudnObject];
  progress: [PudnObject];
  done: [PudnObject];
  error: [PudnError];
  removed: [PudnObject];
}

interface ClientEvents {
  add: [PudnObject];
  remove: [PudnObject];
  disconnect: [Error];
}

declare class Emitter<Events> {
  on<E extends keyof Events>(event: E, listener: (...args: Events[E] & unknown[]) => void): this;
  once<E extends keyof Events>(event: E, listener: (...args: Events[E] & unknown[]) => void): this;
  off<E extends keyof Events>(event: E, listener: (...args: Events[E] & unknown[]) => void): this;
}

export class PudnObject extends Emitter<ObjectEvents> {
  readonly client: PudnClient;
  readonly info: ObjectInfo;
  readonly removed: boolean;
  readonly id: string;
  readonly name: string;
  readonly state: ObjectState;
  readonly link: string;
  readonly path: string;
  readonly streamUrl: string;
  /** From 0 to 1. */
  readonly progress: number;
  readonly isReady: boolean;
  readonly isDone: boolean;
  readonly timeRemaining: number;
  ready(options?: { signal?: AbortSignal }): Promise<this>;
  done(options?: { signal?: AbortSignal }): Promise<this>;
  files(): Promise<PudnFile[]>;
  descriptor(): Promise<string>;
  refresh(): Promise<this>;
  pause(): Promise<void>;
  resume(): Promise<void>;
  addPeer(address: string): Promise<void>;
  select(files?: Array<PudnFile | number>): Promise<void>;
  remove(options?: { deleteData?: boolean }): Promise<void>;
}

export interface ShareOptions { name?: string; sign?: boolean; blockSize?: number; paused?: boolean }
export interface AddOptions { to?: string; paused?: boolean }

export class PudnClient extends Emitter<ClientEvents> {
  constructor(options: { url: string; token: string });
  status(): Promise<SessionStatus>;
  share(path: string, options?: ShareOptions): Promise<PudnObject>;
  add(source: string, options?: AddOptions): Promise<PudnObject>;
  list(): Promise<PudnObject[]>;
  get(id: string): Promise<PudnObject>;
  setLimits(limits?: { download?: number; upload?: number }): Promise<{ ok: true }>;
  shutdown(): Promise<{ ok: true }>;
  watch(): this;
  close(): void;
}
