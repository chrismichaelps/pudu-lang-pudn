// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// Where a photo or film was taken, as cameras write it into the file. Everything else stays as it
// is and where it is, because a file is full of offsets that a shorter one would break.

import { PudnFormatError } from '../problem.js';
import { detectMedia } from './index.js';

const MAX_PART = 256 << 20;
const MAX_VALUE = 256;
const BLANK = 0x20;
const CLOSERS = new Map([[0x22, 0x22], [0x27, 0x27], [0x3e, 0x3c]]);
const GPS_POINTER = 0x8825;
const POSITION = new Set([2, 4]); /* Latitude and longitude */
const TYPE_BYTES = [0, 1, 1, 2, 4, 8, 1, 1, 2, 4, 8, 4, 8];
const FILM_PLACE = /[+-]\d{2,6}(?:\.\d+)?[+-]\d{3,7}(?:\.\d+)?(?:[+-]\d+(?:\.\d+)?)?\//g;

const ascii = (text) => Uint8Array.from(text, (letter) => letter.charCodeAt(0));
const TAG_HEADS = [[0x49, 0x49, 42, 0], [0x4d, 0x4d, 0, 42]];
const DESCRIBING = new Set(['moov', 'meta', 'uuid', 'udta']);
const WRITTEN_OUT = ascii('exif:GPS');
/* Tracks that record where a camera went, and descriptions that are packed */
const MOVING = ['gpmd', 'camm', 'rtmd', 'djmd', 'dbgi', 'gps ', 'cmov'];
const NAMED_TRACK = 'mebx';
const PLACE_KEYS = ['location', 'ISO6709'];
const PACKED_PROFILE = 'Raw profile type ';
const PHOTO_BRANDS = new Set(['heic', 'heix', 'heim', 'heis', 'mif1', 'msf1', 'avif']);

const startsWith = (bytes, what, at = 0) => what.every((byte, i) => bytes[at + i] === byte);
const textAt = (bytes, at, length) => String.fromCharCode(...bytes.subarray(at, at + length));

function* positions(bytes, what) {
  for (let at = bytes.indexOf(what[0]); at >= 0; at = bytes.indexOf(what[0], at + 1)) if (startsWith(bytes, what, at)) yield at;
}

/** One list of tags and the reader for its byte order. */
class Tags {
  constructor(bytes, base) {
    this.view = new DataView(bytes.buffer, bytes.byteOffset + base, bytes.byteLength - base);
    this.bytes = bytes.subarray(base);
    this.isLittle = bytes[base] === 0x49;
  }

  short(at) { return this.view.getUint16(at, this.isLittle); }
  long(at) { return this.view.getUint32(at, this.isLittle); }

  /** The number of entries of the list at this offset, or -1 when it does not lie within the file. */
  count(at) {
    if (at < 8 || at + 2 > this.bytes.length) return -1;
    const count = this.short(at);
    return at + 2 + count * 12 + 4 <= this.bytes.length ? count : -1;
  }

  /** Blank the list at this offset with all it points to; false when it names no position. */
  #blank(at) {
    const count = this.count(at);
    const entries = Array.from({ length: Math.max(0, count) }, (_, i) => at + 2 + i * 12);
    if (!entries.some((entry) => POSITION.has(this.short(entry)))) return false;
    for (const entry of entries) {
      const size = (TYPE_BYTES[this.short(entry + 2)] ?? 0) * this.long(entry + 4);
      const value = this.long(entry + 8);
      if (size > 4 && value + size <= this.bytes.length) this.bytes.fill(0, value, value + size);
    }
    this.bytes.fill(0, at, at + 2 + count * 12 + 4);
    return true;
  }

  /** Take the list of the position out of the first one, whose later entries move up. */
  removePosition() {
    const first = this.bytes.length >= 8 ? this.long(4) : 0;
    const count = this.count(first);
    for (let i = 0; i < count; i++) {
      const entry = first + 2 + i * 12;
      if (this.short(entry) !== GPS_POINTER) continue;
      if (!this.#blank(this.long(entry + 8))) return false;
      const end = first + 2 + count * 12 + 4;
      this.bytes.copyWithin(entry, entry + 12, end);
      this.bytes.fill(0, end - 12, end);
      this.view.setUint16(first, count - 1, this.isLittle);
      return true;
    }
    return false;
  }
}

/* The same facts once more, as text: name="value", name='value' or <name>value</name> */
function blankWritten(bytes, at) {
  let from = at;
  while (from < bytes.length && from < at + MAX_VALUE && !CLOSERS.has(bytes[from])) from++;
  const end = bytes.indexOf(CLOSERS.get(bytes[from]), from + 1);
  if (end < 0 || end - from > MAX_VALUE || bytes.subarray(from + 1, end).every((byte) => byte === BLANK)) return false;
  bytes.fill(BLANK, from + 1, end);
  return true;
}

/* Tags carry their own header, whatever file they lie in */
function cleanTags(bytes) {
  let found = false;
  for (const head of TAG_HEADS) {
    for (const base of positions(bytes, head)) found = new Tags(bytes, base).removePosition() || found;
  }
  return found;
}

function cleanWritten(bytes) {
  let found = false;
  for (const at of positions(bytes, WRITTEN_OUT)) found = blankWritten(bytes, at) || found;
  return found;
}

/** Each box of this kind that fits, as where it begins and ends. */
function* boxes(bytes, kind) {
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  for (const at of positions(bytes, ascii(kind))) {
    const end = at < 4 ? 0 : at - 4 + view.getUint32(at - 4);
    if (end >= at + 4 && end <= bytes.length) yield [at - 4, end];
  }
}

/** Turn each box of this kind into one that readers skip. */
function dropBoxes(bytes, kind) {
  let found = false;
  for (const [at, end] of boxes(bytes, kind)) {
    bytes.set(ascii('free'), at + 4);
    bytes.fill(0, at + 8, end);
    found = true;
  }
  return found;
}

/** Whether a film keeps places among its pictures, where they are not looked for. */
function isMoving(bytes) {
  if (MOVING.some((kind) => !boxes(bytes, kind).next().done)) return true;
  for (const [at, end] of boxes(bytes, NAMED_TRACK)) {
    if (PLACE_KEYS.some((key) => !positions(bytes.subarray(at, end), ascii(key)).next().done)) return true;
  }
  return false;
}

function cleanFilm(bytes) {
  if (isMoving(bytes)) throw unchecked();
  const places = [...new TextDecoder('latin1').decode(bytes).matchAll(FILM_PLACE)];
  for (const { 0: place, index } of places) bytes.fill(BLANK, index, index + place.length);
  return [places.length > 0, dropBoxes(bytes, 'loci'), cleanWritten(bytes), cleanTags(bytes)].some(Boolean);
}

/** A photo may hold a film as well, the moment around it. */
function cleanPhoto(bytes) {
  let found = [cleanTags(bytes), cleanWritten(bytes)].some(Boolean);
  let from = 0;
  let to = 0;
  /* Boxes that overlap are looked through as one, so that nothing is read over and over */
  for (const [at, end] of [...boxes(bytes, 'moov'), [Infinity, 0]]) {
    if (at >= to) {
      found = (to > 0 && cleanFilm(bytes.subarray(from, to))) || found;
      from = at;
    }
    to = Math.max(to, end);
  }
  return found;
}

function checksum(bytes) {
  let sum = 0xffffffff;
  for (const byte of bytes) {
    sum ^= byte;
    for (let bit = 0; bit < 8; bit++) sum = (sum >>> 1) ^ (sum & 1 ? 0xedb88320 : 0);
  }
  return (sum ^ 0xffffffff) >>> 0;
}

/** Words of a picture: a name, a nought and what it says. */
function cleanWords(kind, body) {
  const middle = body.indexOf(0);
  const name = textAt(body, 0, Math.max(0, middle));
  if (kind === 'zTXt' || (kind === 'iTXt' && body[middle + 1] === 1) || name.startsWith(PACKED_PROFILE)) throw unchecked();
  if (kind === 'iTXt' || !name.startsWith('exif:GPS')) return cleanWritten(body);
  const words = body.subarray(middle + 1);
  if (words.every((byte) => byte === BLANK)) return false;
  words.fill(BLANK);
  return true;
}

/** Factory from the parts that may name a place to what cleans them. */
const CHUNKS = new Map([['eXIf', (kind, body) => cleanTags(body)], ['tEXt', cleanWords], ['iTXt', cleanWords], ['zTXt', cleanWords]]);

/** The parts of this kind of picture end in a checksum, so only those that name places are touched. */
function cleanChunks(bytes) {
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  let found = false;
  let kind = '';
  for (let at = 8; at < bytes.length;) {
    const end = at + 12 <= bytes.length ? at + 8 + view.getUint32(at) : Infinity;
    if (end + 4 > bytes.length) throw unchecked();
    kind = textAt(bytes, at + 4, 4);
    if (CHUNKS.get(kind)?.(kind, bytes.subarray(at + 8, end))) {
      view.setUint32(end, checksum(bytes.subarray(at + 4, end)));
      found = true;
    }
    at = end + 4;
    if (kind === 'IEND' && at < bytes.length) throw unchecked();
  }
  if (kind !== 'IEND') throw unchecked();
  return found;
}

const unchecked = () => new PudnFormatError('whether this file names a place could not be checked');

/** The parts of a film that describe it. They may lie behind gigabytes of pictures. */
async function filmParts(blob) {
  const parts = [];
  for (let at = 0; at + 8 <= blob.size;) {
    const head = new Uint8Array(await blob.slice(at, at + 16).arrayBuffer());
    const view = new DataView(head.buffer);
    const short = view.getUint32(0);
    const size = short === 1 && head.length === 16 ? Number(view.getBigUint64(8)) : short === 0 ? blob.size - at : short;
    if (size < 8 || at + size > blob.size) throw unchecked();
    if (DESCRIBING.has(textAt(head, 4, 4))) parts.push({ at, size, clean: cleanFilm });
    at += size;
  }
  if (parts.length === 0) throw unchecked();
  return parts;
}

/** Factory for how each kind of file is looked through; the first that fits is taken. */
const READERS = [
  { fits: (head) => textAt(head, 4, 4) === 'ftyp' && !isPhotoBox(head), parts: filmParts },
  { fits: (head) => startsWith(head, [0x89, 0x50, 0x4e, 0x47]), parts: (blob) => [{ at: 0, size: blob.size, clean: cleanChunks }] },
  {
    fits: (head) => isPhotoBox(head) || startsWith(head, [0xff, 0xd8, 0xff]) || TAG_HEADS.some((one) => startsWith(head, one)) || (textAt(head, 0, 4) === 'RIFF' && textAt(head, 8, 4) === 'WEBP'),
    parts: (blob) => [{ at: 0, size: blob.size, clean: cleanPhoto }]
  }
];

function isPhotoBox(head) {
  if (textAt(head, 4, 4) !== 'ftyp') return false;
  const end = Math.min(head.length, new DataView(head.buffer).getUint32(0));
  for (let at = 8; at + 4 <= end; at += 4) if (at !== 12 && PHOTO_BRANDS.has(textAt(head, at, 4))) return true;
  return false;
}

/**
 * The same photo or film without the place it was taken at, or null when it names none. Reads JPEG,
 * HEIC, AVIF, TIFF, PNG, WebP, MP4 and QuickTime files; what a picture shows stays as it is. Fails for
 * other pictures and films, for those too large or too broken to look through, and for films with a
 * track that records places.
 */
export async function removeLocation(blob, name = blob.name ?? '') {
  const head = new Uint8Array(await blob.slice(0, 256).arrayBuffer());
  const reader = READERS.find(({ fits }) => fits(head));
  if (!reader) {
    if (['image', 'video'].includes(detectMedia(head, name).kind) || /^(image|video)\//.test(blob.type)) throw unchecked();
    return null;
  }
  const pieces = [];
  let from = 0;
  let found = false;
  for (const { at, size, clean } of await reader.parts(blob)) {
    if (size > MAX_PART) throw unchecked();
    const bytes = new Uint8Array(await blob.slice(at, at + size).arrayBuffer());
    found = clean(bytes) || found;
    pieces.push(blob.slice(from, at), bytes);
    from = at + size;
  }
  return found ? new Blob([...pieces, blob.slice(from)], { type: blob.type }) : null;
}
