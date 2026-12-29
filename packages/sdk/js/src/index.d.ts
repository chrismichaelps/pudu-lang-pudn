// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { ContentFile, Emitter, PudnError } from './content/index.js';

export { PudnError };
export type { ByteRange } from './content/index.js';
export { createDescriptor, formatLink, parseDescriptor, parseLink, PudnFormatError } from './format/index.js';
export type { BlockEntry, CreateOptions, Created, Descriptor, FileEntry, MediaKind, ShareLink } from './format/index.js';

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

export class PudnFile extends ContentFile {
  readonly object: PudnObject;
  readonly doneBytes: number;
  readonly selected: boolean;
  readonly playable: boolean;
  /** Works directly as the address of a media player. */
  readonly streamUrl: string;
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
  /** Name a web address that keeps the same files, here and in the link. */
  addSource(address: string): Promise<void>;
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
