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
