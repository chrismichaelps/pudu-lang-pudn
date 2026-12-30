// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// Where a photo or film was taken, as cameras write it into the file. Everything else stays as it
// is and where it is, because a file is full of offsets that a shorter one would break.

const MAX_PHOTO = 256 << 20;
const MAX_INDEX = 64 << 20;
const MAX_VALUE = 256;
const BLANK = 0x20;
const GPS_POINTER = 0x8825;
const POSITION = new Set([2, 4]); /* Latitude and longitude */
const TYPE_BYTES = [0, 1, 1, 2, 4, 8, 1, 1, 2, 4, 8, 4, 8];
const FILM_PLACE = /[+-]\d{2,6}(?:\.\d+)?[+-]\d{3,7}(?:\.\d+)?(?:[+-]\d+(?:\.\d+)?)?\//g;

const ascii = (text) => Uint8Array.from(text, (letter) => letter.charCodeAt(0));
const TAGS_AHEAD = ascii('Exif\0\0');
const WRITTEN_OUT = ascii('exif:GPS');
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

  static fits(bytes, base) { return startsWith(bytes, [0x49, 0x49, 42, 0], base) || startsWith(bytes, [0x4d, 0x4d, 0, 42], base); }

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

/* The same facts once more, as text: name="value" or <name>value</name> */
function blankWritten(bytes, at) {
  let from = at;
  while (from < bytes.length && from < at + MAX_VALUE && bytes[from] !== 0x22 && bytes[from] !== 0x3e) from++;
  const end = bytes.indexOf(bytes[from] === 0x22 ? 0x22 : 0x3c, from + 1);
  if (end < 0 || end - from > MAX_VALUE || bytes.subarray(from + 1, end).every((byte) => byte === BLANK)) return false;
  bytes.fill(BLANK, from + 1, end);
  return true;
}

function cleanPhoto(bytes) {
  let found = Tags.fits(bytes, 0) && new Tags(bytes, 0).removePosition();
  for (const at of positions(bytes, TAGS_AHEAD)) {
    const base = at + TAGS_AHEAD.length;
    if (Tags.fits(bytes, base)) found = new Tags(bytes, base).removePosition() || found;
  }
  for (const at of positions(bytes, WRITTEN_OUT)) found = blankWritten(bytes, at) || found;
  return found;
}

function cleanFilm(bytes) {
  const places = [...new TextDecoder('latin1').decode(bytes).matchAll(FILM_PLACE)];
  for (const { 0: place, index } of places) bytes.fill(BLANK, index, index + place.length);
  return places.length > 0;
}

/** The index of a film, which may lie behind gigabytes of pictures. */
async function findIndex(blob) {
  for (let at = 0; at + 8 <= blob.size;) {
    const head = new Uint8Array(await blob.slice(at, at + 16).arrayBuffer());
    const view = new DataView(head.buffer);
    const short = view.getUint32(0);
    const size = short === 1 && head.length === 16 ? Number(view.getBigUint64(8)) : short === 0 ? blob.size - at : short;
    if (size < 8) return null;
    if (textAt(head, 4, 4) === 'moov') return size <= MAX_INDEX ? { at, size, clean: cleanFilm } : null;
    at += size;
  }
  return null;
}

async function findPart(blob) {
  const head = new Uint8Array(await blob.slice(0, 12).arrayBuffer());
  const isBoxed = textAt(head, 4, 4) === 'ftyp';
  if (isBoxed && !PHOTO_BRANDS.has(textAt(head, 8, 4))) return findIndex(blob);
  const isPhoto = isBoxed || startsWith(head, [0xff, 0xd8, 0xff]) || Tags.fits(head, 0);
  return isPhoto && blob.size <= MAX_PHOTO ? { at: 0, size: blob.size, clean: cleanPhoto } : null;
}

/**
 * The same photo or film without the place it was taken at, or null when it names none. Reads JPEG,
 * HEIC, AVIF, TIFF, MP4 and QuickTime files; what a picture shows stays as it is.
 */
export async function removeLocation(blob) {
  const part = await findPart(blob);
  if (!part) return null;
  const bytes = new Uint8Array(await blob.slice(part.at, part.at + part.size).arrayBuffer());
  if (!part.clean(bytes)) return null;
  return new Blob([blob.slice(0, part.at), bytes, blob.slice(part.at + part.size)], { type: blob.type });
}
