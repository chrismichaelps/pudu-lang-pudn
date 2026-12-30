// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

export type MediaKind = 'unknown' | 'video' | 'audio' | 'image' | 'document' | 'subtitle' | 'binary';

export interface MediaType { kind: MediaKind; mimeType: string; container: string }
export interface FileEntry extends MediaType { index: number; path: string; offset: number; length: number }
export interface BlockEntry { index: number; offset: number; length: number; digestHex: string }

export interface Descriptor {
  objectId: string;
  merkleRoot: string;
  name: string;
  totalSize: number;
  files: FileEntry[];
  blocks: BlockEntry[];
  /** Set only when the publisher signature was present and verified. */
  publisherKey: string | null;
}

export interface ShareLink {
  objectId: string;
  merkleRoot: string;
  meta: string | null;
  name: string | null;
  peers: string[];
  relays: string[];
  /** Web addresses that keep the files. */
  sources: string[];
}

export interface CreateOptions {
  /** Required when there is more than one file. */
  name?: string;
  blockSize?: number;
  signal?: AbortSignal;
  onProgress?(done: number, total: number): void;
}

export interface Source { offset: number; blob: Blob }

export interface Created {
  descriptor: object;
  /** Exact bytes to save as a .pudn file. */
  text: string;
  link: string;
  sources: Source[];
}

export class PudnFormatError extends Error {}

export const LINK_PREFIX: string;
export const OBJECT_ID_PREFIX: string;
export const FORMAT_VERSION: number;
export const DEFAULT_BLOCK_BYTES: number;
export const MAX_BLOCK_BYTES: number;
export const MAX_BLOCKS: number;
export const MAX_FILES: number;
export const MAX_DESCRIPTOR_BYTES: number;
export const MAX_LINK_PEERS: number;
export const MAX_LINK_RELAYS: number;
export const MAX_LINK_SOURCES: number;

export function sha256Hex(data: string | BufferSource): Promise<string>;
export function merkleRoot(digests: string[]): Promise<string>;
export function isPortablePath(path: unknown): boolean;
export function detectMedia(head: Uint8Array, path: string): MediaType;
/**
 * The same photo or film without the place it was taken at, or null when it names none. For JPEG, HEIC, AVIF,
 * TIFF, PNG, WebP, MP4 and QuickTime. Throws `PudnFormatError` when a picture or film could not be checked.
 */
export function removeLocation(blob: Blob, name?: string): Promise<Blob | null>;
export function autoBlockSize(totalBytes: number): number;
export function readSpan(sources: Source[], start: number, end: number): Promise<Uint8Array>;
export function createDescriptor(files: Iterable<File | { path: string; blob: Blob }>, options?: CreateOptions): Promise<Created>;
export function parseDescriptor(source: string | ArrayBuffer | Uint8Array, expected?: Pick<ShareLink, 'merkleRoot' | 'meta'>): Promise<Descriptor>;
export function parseLink(uri: string): ShareLink;
export function formatLink(link: Pick<ShareLink, 'merkleRoot'> & Partial<ShareLink>): string;

/** `circle` is true when it leads to a circle of devices. */
export interface Invite { code: string; name: string | null; relays: string[]; peers: string[]; circle: boolean }

/** Text of others, fit to be shown: at most `max` bytes. */
export function cleanText(text: unknown, max: number, options?: { lines?: boolean }): string;
export function createCode(options?: { staysOpen?: boolean }): string;
export function readCode(text: string): string;
export function showCode(code: string): string;
export function parseInvite(text: string): Invite;
export function formatInvite(invite: { code: string; name?: string | null; relays?: string[]; peers?: string[]; circle?: boolean }, options?: { page?: string }): string;
/** The place a code leads to, as 64 hexadecimal digits. */
export function placeOf(code: string): Promise<string>;

export interface ChannelLink { key: string; at: number; name: string | null; relays: string[]; peers: string[] }
export interface Notice {
  kind: 'current' | 'withdrawn' | 'ended';
  key: string;
  number: number;
  issued: number;
  expires: number;
  root: string | null;
  meta: string | null;
  bytes: number;
  files: number;
  title: string;
  name: string;
}
export function parseChannelLink(text: string): ChannelLink;
/** Where those who know the key of a channel meet, as 64 hexadecimal digits. */
export function placeOfChannel(key: string): Promise<string>;
/** Read the words of a notice without judging who wrote them. */
export function readNotice(bytes: Uint8Array): Notice;
/** Read a notice that `key` signed; any other is refused. */
export function verifyNotice(bytes: Uint8Array, key: string): Promise<Notice>;
/** Whether the first takes the place of the second. */
export function noticeBeats(a: Uint8Array, b: Uint8Array): boolean;

/** The squares of a QR code, as rows, true for dark. It needs four light squares around it. */
export function qrSquares(text: string): boolean[][];
/** The same as the path of an SVG picture whose view box is `size` wide and high, with the light edge. */
export function qrPath(text: string): { size: number; path: string };
