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

export interface OfferedItem { name: string; bytes: number; files: number }

export type GuestState = 'greeting' | 'asking' | 'waiting' | 'moving' | 'passed' | 'delivered' | 'declined' | 'failed';

/** The person on the other end of a meeting. */
export class Guest extends Emitter<{ change: [Guest] }> {
  readonly state: GuestState;
  readonly name: string;
  /** Six digits, the same on both screens when nobody sits in between. */
  readonly check: string;
  readonly note: string;
  readonly items: OfferedItem[];
  /** What was taken, one for each item. */
  readonly objects: RemoteObject[];
  readonly movedBytes: number;
  readonly totalBytes: number;
  readonly error: string;
  /** Say yes while the state is `asking`. `store` makes the place where an item is kept; memory by default. */
  accept(options?: { store?: (item: OfferedItem, index: number) => BlockStore | Promise<BlockStore> }): void;
  decline(): void;
}

export type MeetingState = 'waiting' | 'calling' | 'done' | 'declined' | 'failed' | 'expired' | 'closed';

export class Meeting extends Emitter<{ guest: [Guest]; end: [MeetingState] }> {
  readonly state: MeetingState;
  /** Newest first. */
  readonly guests: Guest[];
  /** For people to read to each other. Only a place has one. */
  readonly code?: string;
  readonly link?: string;
  /** End everything, also what is still moving. */
  close(): void;
}

export interface MeetingOptions {
  /** What is given. Without this and a note, something is taken instead. */
  give?: Created[];
  note?: string;
  /** What the other person sees. */
  name?: string;
  /** Relays to meet at, besides those in the invitation. */
  relays?: string[];
  /** Give up after this many seconds, an hour by default; 0 never does. */
  seconds?: number;
  /** Ask the giver too, before anything is shown. */
  confirm?: boolean;
  /** Take what holds at most this many bytes without asking. Infinity is any size; without it, or with 0, the person is asked. */
  takeUpTo?: number | null;
}

export interface PlaceOptions extends MeetingOptions {
  relays: string[];
  /** For how many people, 1 by default; 0 is any number. */
  uses?: number;
  /** A web page to put the invitation behind the # of, instead of a pudn link. */
  page?: string;
}

export function openPlace(options: PlaceOptions): Promise<Meeting>;
export function visitPlace(invitation: string, options?: MeetingOptions): Promise<Meeting>;

/** What is current on a channel, as its owner signed it. */
export interface ChannelNews {
  key: string;
  state: 'current' | 'stale' | 'withdrawn' | 'ended';
  name: string | null;
  number: number;
  /** Seconds since 1970. */
  issued: number;
  expires: number;
  /** Whether somebody who was asked knew this just now. Without it this is only what `seen` held. */
  confirmed: boolean;
  /** Keep this and give it back next time, so that nobody can show less than that. */
  seen: Uint8Array;
  /** Of a current one: the object, and a link to open. */
  objectId?: string;
  title?: string;
  bytes?: number;
  files?: number;
  link?: string;
}
/** Ask everybody the link leads to, for at most `seconds`, 15 by default. */
export function readChannel(link: string, options?: { seen?: Uint8Array; seconds?: number; signal?: AbortSignal }): Promise<ChannelNews>;

export type DeviceKind = 'phone' | 'tablet' | 'laptop' | 'computer' | 'server' | 'device';

/**
 * Another device in a circle. The id is a new one for each visit. `mark` is empty unless several have
 * the same name; show it beside the name then, as every screen shows the same.
 */
export interface Device { id: string; name: string; mark: string; device: DeviceKind; address: string }

export type CircleState = 'calling' | 'here' | 'closed';

/** Devices that see each other wherever they are, and send to each other directly. */
export class Circle extends Emitter<{ change: [Circle]; guest: [Guest]; end: ['closed'] }> {
  readonly state: CircleState;
  /** The others, without this device. */
  readonly devices: Device[];
  /** Whoever sent something here, newest first. */
  readonly guests: Guest[];
  /** Others that are here and share no relay with this device, so that nothing can be sent to them. */
  readonly unreachable: number;
  /** What the others know this device by. */
  readonly id: string;
  /** What the others see beside its name when another one has the same. */
  readonly mark: string;
  readonly device: DeviceKind;
  readonly code: string;
  /** For adding another device. */
  readonly link: string;
  send(device: Device | string, what: { give?: Created[]; note?: string }): Promise<Meeting>;
  /** The keeper removes one device. The circle gets a new link. */
  remove(device: Device | string): Promise<void>;
  /** Leave, or end the circle for everybody when this device keeps it. */
  close(): void;
}

export interface CircleOptions {
  /** What the others see. */
  name?: string;
  /** Guessed when it is not given. */
  device?: DeviceKind;
  relays?: string[];
  /** Take what holds at most this many bytes without asking. */
  takeUpTo?: number | null;
}

export interface KeepOptions extends CircleOptions {
  relays: string[];
  /** The code of an earlier circle, to open the same one again. */
  code?: string;
  page?: string;
}

export function openCircle(options: KeepOptions): Promise<Circle>;
export function joinCircle(invitation: string, options?: CircleOptions): Promise<Circle>;
