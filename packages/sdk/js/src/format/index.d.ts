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
export function autoBlockSize(totalBytes: number): number;
export function readSpan(sources: Source[], start: number, end: number): Promise<Uint8Array>;
export function createDescriptor(files: Iterable<File | { path: string; blob: Blob }>, options?: CreateOptions): Promise<Created>;
export function parseDescriptor(source: string | ArrayBuffer | Uint8Array, expected?: Pick<ShareLink, 'merkleRoot' | 'meta'>): Promise<Descriptor>;
export function parseLink(uri: string): ShareLink;
export function formatLink(link: Pick<ShareLink, 'merkleRoot'> & Partial<ShareLink>): string;
