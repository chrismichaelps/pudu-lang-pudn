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
  /** Files that named the place they were taken at, which is left out. */
  cleanedFiles: number;
  /** Files that may name one, because they could not be checked. */
  uncheckedFiles: number;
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

/**
 * Whether others learn where photos and films were taken; the files themselves never change. `leave-out`
 * stops at a file that cannot be checked, `leave-out-if-known` lets it go. Without a choice they are kept.
 */
export type LocationChoice = 'keep' | 'leave-out' | 'leave-out-if-known';
export interface ShareOptions { name?: string; sign?: boolean; blockSize?: number; location?: LocationChoice; paused?: boolean }
export interface AddOptions { to?: string; paused?: boolean }

export interface DropItem { name: string; bytes: number; files: number; object?: string }

/** One person on the other end. `check` is the same on both screens when nobody sits in between. */
export interface DropGuest {
  id: string;
  state: 'greeting' | 'asking' | 'waiting' | 'moving' | 'passed' | 'delivered' | 'declined' | 'failed';
  check?: string;
  name?: string;
  contact?: string;
  note?: string;
  movedBytes: number;
  error?: string;
  items: DropItem[];
}

/** A place to meet at, or a call to one. `code` and `link` are for the other person only. */
export interface Drop {
  id: string;
  hosts: boolean;
  /** `meet` is a circle of devices. */
  way: 'give' | 'take' | 'meet';
  state: 'waiting' | 'calling' | 'done' | 'declined' | 'failed' | 'expired' | 'closed';
  code?: string;
  link?: string;
  contact?: string;
  note?: string;
  uses: number;
  /** Milliseconds since 1970, or 0 for never. */
  expires: number;
  objects: string[];
  error?: string;
  guests: DropGuest[];
  /** Of a circle: the others in it, and what they know this session by. */
  devices?: CircleDevice[];
  self?: string;
  /** What to show beside its name when another one has the same. */
  selfMark?: string;
  /** Of a circle: how many share no relay with this session, so that it cannot send to them. */
  unreachable?: number;
  /** Of a circle: whether the line to it stands. */
  here?: boolean;
  /** The circle whose devices send to this drop. */
  circle?: string;
  /** The device of a circle that this drop goes to. */
  device?: string;
}

export type DeviceKind = 'phone' | 'tablet' | 'laptop' | 'computer' | 'server' | 'device';
/** `mark` is there when several have the same name. */
export interface CircleDevice { id: string; name: string; device: DeviceKind; mark?: string }

export interface Contact { id: string; name?: string; trusted: boolean }
export interface Board { name: string; device: DeviceKind; drops: Drop[]; contacts: Contact[] }

export interface GiftOptions {
  /** Absolute paths of files and folders. */
  give?: string[];
  /** For the files in `give`. */
  location?: LocationChoice;
  /** Objects that the session has already. */
  objects?: Array<PudnObject | string>;
  note?: string;
  /** Stop trying after this many seconds; 0 never does. */
  seconds?: number;
}

export interface DropOptions extends GiftOptions {
  /** For how many people, 1 by default; 0 is any number. */
  uses?: number;
  /** Take what holds at most this many bytes without asking. Infinity is any size; without it, or with 0, the person is asked. */
  takeUpTo?: number;
  /** Ask the giver too, before anything is shown. */
  confirm?: boolean;
  /** Keep the other person as a contact when both want it. */
  remember?: boolean;
  /** Absolute folder for what is taken. */
  to?: string;
}

export class Sending extends Emitter<{ change: [Board] }> {
  readonly board: Board;
  refresh(): Promise<Board>;
  open(options?: DropOptions): Promise<Drop>;
  visit(invitation: string, options?: DropOptions): Promise<Drop>;
  /** Open a circle of devices that see each other, or join the one of a code or link. */
  circle(invitation?: string, options?: Pick<DropOptions, 'takeUpTo' | 'to' | 'seconds'>): Promise<Drop>;
  /** Send to a device that is in a circle with this session. */
  sendTo(device: CircleDevice | string, options: GiftOptions): Promise<Drop>;
  send(contacts: Array<Contact | string>, options: GiftOptions): Promise<Drop[]>;
  accept(guest: DropGuest, options?: { to?: string; remember?: boolean }): Promise<{ ok: true }>;
  decline(guest: DropGuest): Promise<{ ok: true }>;
  close(drop: Drop): Promise<{ ok: true }>;
  change(contact: Contact, changes: { name?: string; trusted?: boolean }): Promise<{ ok: true }>;
  forget(contact: Contact): Promise<{ ok: true }>;
  introduce(name: string, options?: { device?: DeviceKind }): Promise<{ ok: true }>;
}

export class PudnClient extends Emitter<ClientEvents> {
  constructor(options: { url: string; token: string });
  /** Sending to people, and receiving from them. */
  readonly sending: Sending;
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
