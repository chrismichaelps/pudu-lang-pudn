// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// PUDN v1 descriptors and share links, for any runtime with Web Crypto.

export const LINK_PREFIX = 'pudn://v1/';
export const OBJECT_ID_PREFIX = 'pudn:obj:v1:sha256-v1:';
export const FORMAT_VERSION = 1;
export const DEFAULT_BLOCK_BYTES = 16384;
export const MAX_BLOCK_BYTES = 4 * 1024 * 1024;
export const MAX_BLOCKS = 65536;
export const MAX_FILES = 512;
export const MAX_DESCRIPTOR_BYTES = 16 * 1024 * 1024;
export const MAX_LINK_PEERS = 8;
export const MAX_LINK_RELAYS = 4;

const AUTO_BLOCK_TARGET = 8192;
const READ_BYTES = 4 * 1024 * 1024;
const PROBE_BYTES = 65536;
const MAX_PATH_BYTES = 255;
const LEAF_TAG = 'PUDN-LEAF-V1|';
const NODE_TAG = 'PUDN-NODE-V1|';
const SIGNATURE_DOMAIN = 'PUDN-SIG-V1';
const DIGEST = /^[0-9a-f]{64}$/;
const KINDS = ['unknown', 'video', 'audio', 'image', 'document', 'subtitle', 'binary'];

const encoder = new TextEncoder();
const decoder = new TextDecoder('utf-8', { fatal: true, ignoreBOM: true });

/** A descriptor or link that is malformed or fails verification. */
export class PudnFormatError extends Error {
  constructor(message) {
    super(message);
    this.name = 'PudnFormatError';
  }
}

function must(condition, message) {
  if (!condition) throw new PudnFormatError(message);
}

function toHex(buffer) {
  return Array.from(new Uint8Array(buffer), (b) => b.toString(16).padStart(2, '0')).join('');
}

function fromHex(hex) {
  return Uint8Array.from(hex.match(/../g) ?? [], (pair) => parseInt(pair, 16));
}

/** Lowercase hex SHA-256 of bytes or UTF-8 text. */
export async function sha256Hex(data) {
  return toHex(await crypto.subtle.digest('SHA-256', typeof data === 'string' ? encoder.encode(data) : data));
}

/** Merkle root over ordered block digests. */
export async function merkleRoot(digests) {
  let level = await Promise.all(digests.map((d) => sha256Hex('\x00' + LEAF_TAG + d)));
  if (level.length === 0) return sha256Hex('PUDN-EMPTY-V1');
  while (level.length > 1) {
    const above = [];
    for (let i = 0; i < level.length; i += 2) {
      above.push(i + 1 < level.length ? sha256Hex('\x01' + NODE_TAG + level[i] + '|' + level[i + 1]) : level[i]);
    }
    level = await Promise.all(above);
  }
  return level[0];
}

/** Whether a path is relative, well formed, and unable to leave its folder. */
export function isPortablePath(path) {
  if (typeof path !== 'string' || path === '' || !path.isWellFormed() || path[1] === ':') return false;
  if (encoder.encode(path).length > MAX_PATH_BYTES || /[\u0000-\u001f\u007f\\]/.test(path)) return false;
  return path.split('/').every((part) => part !== '' && part !== '.' && part !== '..');
}

function isPortableName(name) {
  return isPortablePath(name) && !name.includes('/');
}

const at = (offset, ...bytes) => (d) => bytes.every((b, i) => d[offset + i] === b);
const ascii = (offset, text) => at(offset, ...encoder.encode(text));
const both = (a, b) => (d, ext) => a(d, ext) && b(d, ext);
const either = (a, b) => (d, ext) => a(d, ext) || b(d, ext);
const named = (...names) => (_, ext) => names.includes(ext);
const utf8Text = 'text/plain; charset=utf-8';

// First match wins, so the order is part of the format
const MEDIA_TYPES = [
  ['audio', 'audio/mp4', 'm4a', both(ascii(4, 'ftyp'), named('m4a'))],
  ['video', 'video/quicktime', 'mov', both(ascii(4, 'ftyp'), named('mov'))],
  ['video', 'video/mp4', 'mp4', ascii(4, 'ftyp')],
  ['video', 'video/webm', 'webm', both(at(0, 0x1a, 0x45, 0xdf, 0xa3), named('webm'))],
  ['video', 'video/x-matroska', 'mkv', at(0, 0x1a, 0x45, 0xdf, 0xa3)],
  ['audio', 'audio/flac', 'flac', ascii(0, 'fLaC')],
  ['video', 'video/ogg', 'ogv', both(ascii(0, 'OggS'), named('ogv'))],
  ['audio', 'audio/ogg', 'ogg', ascii(0, 'OggS')],
  ['audio', 'audio/wav', 'wav', both(ascii(0, 'RIFF'), ascii(8, 'WAVE'))],
  ['image', 'image/webp', 'webp', both(ascii(0, 'RIFF'), ascii(8, 'WEBP'))],
  ['video', 'video/x-msvideo', 'avi', both(ascii(0, 'RIFF'), ascii(8, 'AVI '))],
  ['audio', 'audio/mpeg', 'mp3', either(either(ascii(0, 'ID3'), (d) => d[0] === 0xff && (d[1] & 0xe0) === 0xe0), named('mp3'))],
  ['image', 'image/png', 'png', both(at(0, 0x89, 0x50, 0x4e, 0x47), (d) => d.length >= 8)],
  ['image', 'image/jpeg', 'jpeg', at(0, 0xff, 0xd8, 0xff)],
  ['image', 'image/gif', 'gif', either(ascii(0, 'GIF89a'), ascii(0, 'GIF87a'))],
  ['document', 'application/pdf', 'pdf', ascii(0, '%PDF-')],
  ['subtitle', 'text/vtt; charset=utf-8', 'vtt', either(ascii(0, 'WEBVTT'), named('vtt'))],
  ['subtitle', utf8Text, 'srt', named('srt')],
  ['document', utf8Text, 'text', named('txt', 'md')],
  ['document', 'application/json', 'json', named('json')]
];

/** Classify content from its first bytes and its file name. */
export function detectMedia(head, path) {
  const base = path.slice(path.lastIndexOf('/') + 1);
  const ext = base.includes('.') ? base.slice(base.lastIndexOf('.') + 1).toLowerCase() : '';
  const found = MEDIA_TYPES.find(([, , , matches]) => matches(head, ext));
  const [kind, mimeType, container] = found ?? ['binary', 'application/octet-stream', 'binary'];
  return { kind, mimeType, container };
}

/** Block size used for an object of this many bytes. */
export function autoBlockSize(totalBytes) {
  let size = DEFAULT_BLOCK_BYTES;
  while (size < MAX_BLOCK_BYTES && Math.floor(totalBytes / size) >= AUTO_BLOCK_TARGET) size *= 2;
  return size;
}

async function readBytes(blob, start, end) {
  return new Uint8Array(await blob.slice(start, end).arrayBuffer());
}

function compareUtf8(a, b) {
  const x = encoder.encode(a);
  const y = encoder.encode(b);
  for (let i = 0; i < Math.min(x.length, y.length); i++) {
    if (x[i] !== y[i]) return x[i] - y[i];
  }
  return x.length - y.length;
}

/** Read any range that spans the files of one object, joined in descriptor order. */
export async function readSpan(sources, start, end) {
  const out = new Uint8Array(end - start);
  for (const { offset, blob } of sources) {
    const from = Math.max(start, offset);
    const to = Math.min(end, offset + blob.size);
    if (from < to) {
      const part = await readBytes(blob, from - offset, to - offset);
      must(part.length === to - from, 'a file changed while it was being read');
      out.set(part, from - start);
    }
  }
  return out;
}

/**
 * Hash files into a descriptor and its share link, holding only a few blocks in memory.
 * `files` is a list of Blob, File, or `{ path, blob }`.
 */
export async function createDescriptor(files, options = {}) {
  const entries = Array.from(files, (f) => (f.blob ? { path: f.path, blob: f.blob } : { path: f.name, blob: f }));
  must(entries.length > 0 && entries.length <= MAX_FILES, `an object holds 1 to ${MAX_FILES} files`);
  must(entries.every((e) => isPortablePath(e.path)), 'every file needs a portable relative path');
  entries.sort((a, b) => compareUtf8(a.path, b.path));
  const name = options.name ?? (entries.length === 1 ? entries[0].path.split('/').pop() : undefined);
  must(isPortableName(name), 'the object needs a portable name');

  let totalSize = 0;
  const table = [];
  const sources = [];
  for (const [index, { path, blob }] of entries.entries()) {
    const media = detectMedia(await readBytes(blob, 0, PROBE_BYTES), path);
    table.push({ index, path, offset: totalSize, length: blob.size, ...media });
    sources.push({ offset: totalSize, blob });
    totalSize += blob.size;
  }
  checkPathsDistinct(table);

  const blockSize = options.blockSize ?? autoBlockSize(totalSize);
  must(Number.isInteger(blockSize) && blockSize > 0 && blockSize <= MAX_BLOCK_BYTES, 'invalid block size');
  const blockCount = Math.max(1, Math.ceil(totalSize / blockSize));
  must(blockCount <= MAX_BLOCKS, 'the object needs a larger block size');

  const blocks = [];
  const perRead = Math.max(1, Math.floor(READ_BYTES / blockSize));
  for (let first = 0; first < blockCount; first += perRead) {
    options.signal?.throwIfAborted();
    const start = first * blockSize;
    const bytes = await readSpan(sources, start, Math.min(totalSize, start + perRead * blockSize));
    const jobs = [];
    for (let at = 0; at < bytes.length || (at === 0 && totalSize === 0); at += blockSize) {
      const block = bytes.subarray(at, at + blockSize);
      jobs.push(sha256Hex(block).then((digestHex) => ({
        index: first + at / blockSize, offset: start + at, length: block.length, digestHex
      })));
    }
    blocks.push(...await Promise.all(jobs));
    options.onProgress?.(Math.min(totalSize, start + bytes.length), totalSize);
  }

  const root = await merkleRoot(blocks.map((b) => b.digestHex));
  const objectId = OBJECT_ID_PREFIX + root;
  const descriptor = {
    formatVersion: FORMAT_VERSION, protocolVersion: FORMAT_VERSION, objectId, merkleRoot: root, name,
    totalSize, blockSize, blockCount, files: table, blocks
  };
  const text = JSON.stringify(descriptor) + '\n';
  must(encoder.encode(text).length <= MAX_DESCRIPTOR_BYTES, 'the descriptor is too large');
  const link = formatLink({ merkleRoot: root, meta: await sha256Hex(text), name });
  return { descriptor, text, link, sources };
}

function isCount(value) {
  return Number.isSafeInteger(value) && value >= 0;
}

function checkPathsDistinct(files) {
  const paths = new Set(files.map((f) => f.path));
  must(paths.size === files.length, 'two files share one path');
  for (const path of paths) {
    for (let cut = path.indexOf('/'); cut !== -1; cut = path.indexOf('/', cut + 1)) {
      must(!paths.has(path.slice(0, cut)), 'a path is both a file and a folder');
    }
  }
}

function readBlocks(body) {
  must(Array.isArray(body.blocks) && body.blocks.length > 0 && body.blocks.length <= MAX_BLOCKS, 'invalid block list');
  let cursor = 0;
  const count = body.blocks.length;
  for (const [i, b] of body.blocks.entries()) {
    must(b !== null && b.index === i && b.offset === cursor && isCount(b.length) && b.length <= MAX_BLOCK_BYTES &&
      (b.length > 0 || count === 1) && DIGEST.test(b.digestHex), `block ${i} is invalid`);
    cursor += b.length;
  }
  must(cursor === body.totalSize, 'block lengths do not add up');
  must(body.blockCount === undefined || body.blockCount === count, 'wrong block count');
  if (body.blockSize !== undefined) {
    const size = body.blockSize;
    must(isCount(size) && size > 0 && size <= MAX_BLOCK_BYTES, 'invalid block size');
    must(body.blocks.every((b, i) => (i + 1 < count ? b.length === size : b.length <= size)), 'blocks are not uniform');
  }
  return body.blocks;
}

function readFiles(body) {
  if (body.files === undefined) {
    must(isPortablePath(body.name), 'the object needs a portable name');
    return [{ index: 0, path: body.name, offset: 0, length: body.totalSize, kind: 'binary', mimeType: 'application/octet-stream', container: 'binary' }];
  }
  must(Array.isArray(body.files) && body.files.length > 0 && body.files.length <= MAX_FILES, 'invalid file list');
  let cursor = 0;
  const files = body.files.map((f, i) => {
    must(f !== null && isPortablePath(f.path) && (f.index === undefined || f.index === i) && f.offset === cursor &&
      isCount(f.length), `file ${i} is invalid`);
    cursor += f.length;
    const mimeType = f.mimeType ?? 'application/octet-stream';
    const container = f.container ?? 'binary';
    must(typeof mimeType === 'string' && /^[\x20-\x7e]{0,63}$/.test(mimeType), `file ${i} has an invalid type`);
    must(typeof container === 'string' && encoder.encode(container).length < 16, `file ${i} has an invalid container`);
    return { index: i, path: f.path, offset: f.offset, length: f.length, kind: KINDS.includes(f.kind) ? f.kind : 'unknown', mimeType, container };
  });
  must(cursor === body.totalSize, 'file lengths do not add up');
  checkPathsDistinct(files);
  return files;
}

const field = (text) => encoder.encode(text).length + ':' + text;

function signedMessage(d, blockSize) {
  const files = d.files.map((f) =>
    `;${f.offset},${f.length},${field(f.path)},${field(f.kind)},${field(f.mimeType)},${field(f.container)}`).join('');
  return `${SIGNATURE_DOMAIN}|portable-v1|name=${field(d.name)}|size=${d.totalSize}|block=${blockSize}` +
    `|root=${d.merkleRoot}|files=${d.files.length}${files}|pub=${d.publisherKey}`;
}

async function verifySignature(d, blockSize, signatureHex) {
  must(typeof d.publisherKey === 'string' && DIGEST.test(d.publisherKey) && /^[0-9a-f]{128}$/.test(signatureHex), 'malformed signature');
  const key = await crypto.subtle.importKey('raw', fromHex(d.publisherKey), 'Ed25519', false, ['verify']).catch(() => {
    throw new PudnFormatError('this runtime cannot check the publisher signature');
  });
  const message = encoder.encode(signedMessage(d, blockSize));
  must(await crypto.subtle.verify('Ed25519', key, fromHex(signatureHex), message), 'the publisher signature is wrong');
}

/**
 * Decode and fully verify a descriptor. `expected` may be a parsed link, whose
 * root and exact descriptor digest are then enforced too.
 */
export async function parseDescriptor(source, expected) {
  const bytes = typeof source === 'string' ? encoder.encode(source) : new Uint8Array(source);
  must(bytes.length <= MAX_DESCRIPTOR_BYTES, 'the descriptor is too large');
  if (expected?.meta) must(await sha256Hex(bytes) === expected.meta, 'the descriptor is not the one this link names');
  let top;
  try {
    top = JSON.parse(decoder.decode(bytes));
  } catch {
    throw new PudnFormatError('the descriptor is not JSON');
  }
  must(top !== null && typeof top === 'object', 'the descriptor is not an object');
  must(top.formatVersion === FORMAT_VERSION && top.protocolVersion === FORMAT_VERSION, 'unsupported version');
  const body = top.manifest ?? top;
  must(typeof body === 'object' && typeof body.merkleRoot === 'string' && DIGEST.test(body.merkleRoot) && isCount(body.totalSize), 'missing root or size');
  must(top.objectId === OBJECT_ID_PREFIX + body.merkleRoot, 'object ID and root disagree');
  if (expected) must(body.merkleRoot === expected.merkleRoot, 'the descriptor is for another object');
  const blocks = readBlocks(body);
  must(await merkleRoot(blocks.map((b) => b.digestHex)) === body.merkleRoot, 'the Merkle root is wrong');
  const files = readFiles(body);
  if (body.name !== undefined) must(top.manifest ? isPortablePath(body.name) : isPortableName(body.name), 'invalid name');
  const plainName = body.name !== undefined && !body.name.includes('/');
  const d = {
    objectId: top.objectId, merkleRoot: body.merkleRoot,
    name: plainName ? body.name : files.length === 1 ? files[0].path.split('/').pop() : `pudn-${body.merkleRoot.slice(0, 12)}`,
    totalSize: body.totalSize, files, blocks, publisherKey: null
  };
  if (!top.manifest && (top.publisherKeyHex !== undefined || top.signatureHex !== undefined)) {
    d.publisherKey = top.publisherKeyHex;
    const uniform = blocks.every((b, i) => b.length === blocks[0].length || (i + 1 === blocks.length && b.length < blocks[0].length));
    await verifySignature(d, body.blockSize ?? (uniform ? blocks[0].length : 0), top.signatureHex);
  }
  return d;
}

function endpoint(text) {
  const match = /^(\[[0-9a-fA-F:.]+\]|[^\s:/?#&\[\]%]+):(\d{1,5})$/.exec(text);
  const port = match ? Number(match[2]) : 0;
  return match && port > 0 && port < 65536 ? `${match[1]}:${port}` : null;
}

function decodeOr(text, fallback) {
  try {
    return decodeURIComponent(text);
  } catch {
    return fallback;
  }
}

/** Parse a `pudn://v1/` link. Bad hints and unknown parameters are ignored. */
export function parseLink(uri) {
  must(typeof uri === 'string' && uri.startsWith(LINK_PREFIX), `a link begins with ${LINK_PREFIX}`);
  const cut = uri.indexOf('?');
  must(cut > LINK_PREFIX.length, 'the link has no parameters');
  const link = { objectId: decodeOr(uri.slice(LINK_PREFIX.length, cut), ''), merkleRoot: '', meta: null, name: null, peers: [], relays: [] };
  const digest = (key) => (value) => {
    must(!link[key] && DIGEST.test(value), 'a link digest is malformed or repeated');
    link[key] = value;
  };
  const hint = (list, max) => (value) => {
    const address = endpoint(value);
    if (address && list.length < max) list.push(address);
  };
  const readers = {
    root: digest('merkleRoot'),
    meta: digest('meta'),
    name: (value) => { if (isPortableName(value)) link.name = value; },
    peer: hint(link.peers, MAX_LINK_PEERS),
    relay: hint(link.relays, MAX_LINK_RELAYS)
  };
  for (const pair of uri.slice(cut + 1).split('&')) {
    const eq = pair.indexOf('=');
    const key = pair.slice(0, Math.max(0, eq));
    if (Object.hasOwn(readers, key)) readers[key](decodeOr(pair.slice(eq + 1), ''));
  }
  must(link.merkleRoot !== '', 'the link has no root');
  must(link.objectId === OBJECT_ID_PREFIX + link.merkleRoot, 'object ID and root disagree');
  return link;
}

function escapeComponent(text) {
  return encodeURIComponent(text).replace(/[!'()*]/g, (c) => '%' + c.charCodeAt(0).toString(16).toUpperCase());
}

/** Write a share link; the exact inverse of parseLink. */
export function formatLink({ merkleRoot: root, meta, name, peers = [], relays = [] }) {
  must(DIGEST.test(root), 'a link needs a 64-character root');
  return `${LINK_PREFIX}${OBJECT_ID_PREFIX}${root}?root=${root}` + (meta ? `&meta=${meta}` : '') +
    (name ? `&name=${escapeComponent(name)}` : '') + peers.map((p) => `&peer=${p}`).join('') +
    relays.map((r) => `&relay=${r}`).join('');
}
