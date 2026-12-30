// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// Made photos and films with a place in them, which has to go while all the rest stays.
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { crc32 } from 'node:zlib';
import { removeLocation } from '../../src/format/index.js';

const WRITTEN = '<x:xmpmeta exif:GPSLatitude="18,27.5N" tiff:Make="Camera"><exif:GPSLongitude>66,6.3W</exif:GPSLongitude></x:xmpmeta>';
const refused = { name: 'PudnFormatError' };
const bytesOf = async (blob) => Buffer.from(await blob.arrayBuffer());

/** Tags as a camera writes them: orientation, a camera name, and a list of the position. */
function tags(isLittle, { hasPlace = true } = {}) {
  const out = Buffer.alloc(200);
  const short = (value, at) => (isLittle ? out.writeUInt16LE(value, at) : out.writeUInt16BE(value, at));
  const long = (value, at) => (isLittle ? out.writeUInt32LE(value, at) : out.writeUInt32BE(value, at));
  const entry = (at, tag, type, count, value) => { short(tag, at); short(type, at + 2); long(count, at + 4); if (type === 3) short(value, at + 8); else long(value, at + 8); };
  out.write(isLittle ? 'II' : 'MM', 0);
  short(42, 2);
  long(8, 4);
  short(3, 8);
  entry(10, 0x0110, 2, 8, 60);
  entry(22, hasPlace ? 0x8825 : 0x0131, 4, 1, 80);
  entry(34, 0x0112, 3, 1, 6);
  out.write('Camera1\0', 60);
  if (!hasPlace) return out;
  short(3, 80);
  entry(82, 0, 1, 4, 0x02030000);
  entry(94, 2, 5, 3, 130);
  entry(106, 4, 5, 3, 154);
  for (let at = 130; at < 178; at += 4) long(0x1234567, at);
  return out;
}

const photo = (inside, written = '') => Buffer.concat([
  Buffer.from([0xff, 0xd8, 0xff, 0xe1, 0, 208]), Buffer.from('Exif\0\0'), inside, Buffer.from(written), Buffer.from([0xff, 0xda]), Buffer.from('the picture itself'), Buffer.from([0xff, 0xd9])
]);
const box = (kind, ...parts) => {
  const body = Buffer.concat(parts.map((part) => Buffer.from(part)));
  const head = Buffer.alloc(8);
  head.writeUInt32BE(body.length + 8);
  head.write(kind, 4);
  return Buffer.concat([head, body]);
};

test('the place leaves a photo, and all the rest stays where it was', async () => {
  for (const isLittle of [true, false]) {
    const before = photo(tags(isLittle));
    const cleaned = await removeLocation(new Blob([before], { type: 'image/jpeg' }));
    const after = await bytesOf(cleaned);
    assert.deepEqual([after.length, cleaned.type], [before.length, 'image/jpeg']);
    const inside = after.subarray(12, 212);
    const short = (at) => (isLittle ? inside.readUInt16LE(at) : inside.readUInt16BE(at));
    assert.equal(short(8), 2);
    assert.deepEqual([short(10), short(22), short(30)], [0x0110, 0x0112, 6]); /* It still knows which way is up */
    assert.equal(inside.toString('latin1', 60, 67), 'Camera1');
    assert.ok(inside.subarray(80, 178).every((byte) => byte === 0));
    assert.deepEqual(after.subarray(212), before.subarray(212));
    assert.equal(await removeLocation(cleaned), null);
  }
});

test('a place written out as text leaves too', async () => {
  const after = await bytesOf(await removeLocation(new Blob([photo(tags(true, { hasPlace: false }), WRITTEN)])));
  const text = after.toString('latin1');
  assert.ok(!text.includes('18,27') && !text.includes('66,6'));
  assert.ok(text.includes('tiff:Make="Camera"') && text.includes('</exif:GPSLongitude>'));
});

test('other pictures and films', async () => {
  const heic = Buffer.concat([box('ftyp', 'heic\0\0\0\0mif1'), box('mdat', '\0\0\0\x06Exif\0\0', tags(false), 'picture')]);
  assert.ok(await removeLocation(new Blob([heic])));
  assert.ok(await removeLocation(new Blob([tags(true)])));

  const place = '+18.4655-066.1057+012.000/';
  const frames = Buffer.from(`frames that only look like ${place}`);
  const film = Buffer.concat([box('ftyp', 'qt  \0\0\0\0'), box('mdat', frames), box('moov', box('udta', box('\xa9xyz', place)), 'the end')]);
  const after = await bytesOf(await removeLocation(new Blob([film])));
  assert.equal(after.length, film.length);
  assert.equal(after.indexOf(place), film.indexOf(place)); /* In the frames */
  assert.equal(after.indexOf(place, after.indexOf('moov')), -1);
  assert.ok(after.includes('the end'));
});

/** A part of a picture that ends in its checksum. */
const chunk = (kind, body) => {
  const inside = Buffer.concat([Buffer.from(kind), Buffer.from(body)]);
  const out = Buffer.alloc(inside.length + 8);
  out.writeUInt32BE(inside.length - 4);
  inside.copy(out, 4);
  out.writeUInt32BE(crc32(inside), inside.length + 4);
  return out;
};
const PNG = Buffer.from([0x89, 0x50, 0x4e, 0x47, 13, 10, 26, 10]);
const END = chunk('IEND', '');
const text = (isPacked, body) => Buffer.concat([Buffer.from('XML:com.adobe.xmp\0'), Buffer.from([isPacked, 0, 0, 0]), Buffer.from(body)]);

test('pictures whose parts carry checksums keep them right', async () => {
  const before = Buffer.concat([
    PNG, chunk('eXIf', tags(true)), chunk('iTXt', text(0, WRITTEN)), chunk('tEXt', 'exif:GPSLatitude\x0018/1, 27/1'), chunk('tEXt', 'Title\0Beach'), chunk('IDAT', 'pixels'), END
  ]);
  const cleaned = await removeLocation(new Blob([before]));
  const after = await bytesOf(cleaned);
  assert.ok(!after.includes('18,27') && !after.includes('66,6') && !after.includes('27/1') && after.includes('Beach'));
  for (let at = 8; at < after.length;) {
    const end = at + 8 + after.readUInt32BE(at);
    assert.equal(after.readUInt32BE(end), crc32(after.subarray(at + 4, end)));
    at = end + 4;
  }
  assert.equal(await removeLocation(cleaned), null);
  for (const parts of [
    [chunk('iTXt', text(1, 'packed')), END], [chunk('tEXt', 'Raw profile type exif\0 4d4d'), END], [chunk('IDAT', 'pixels')], [END, 'more'],
    [Buffer.from([0, 0, 9, 0]), 'eXIf', tags(true), END], [chunk('IDAT', 'pixels'), END.subarray(0, 9)]
  ]) await assert.rejects(removeLocation(new Blob([PNG, ...parts])), refused);
  assert.ok(await removeLocation(new Blob(['RIFF\0\0\0\0WEBPEXIF\0\0\0\0', tags(false)])));
});

test('a place is found wherever a file keeps it', async () => {
  const film = box('moov', box('udta', box('loci', '\0\0\0\0\x15\xc7Home\0\0', 'position')));
  const living = Buffer.concat([photo(tags(true, { hasPlace: false })), box('ftyp', 'mp42\0\0\0\0'), film]);
  const after = await bytesOf(await removeLocation(new Blob([living])));
  assert.ok(!after.includes('loci') && !after.includes('Home') && !after.includes('position'));
  assert.equal(after.length, living.length);

  const quoted = await bytesOf(await removeLocation(new Blob([photo(tags(true, { hasPlace: false }), "<a exif:GPSLatitude='18,27.5N'/>")])));
  assert.ok(!quoted.includes('18,27'));
  const described = Buffer.concat([box('ftyp', 'isom'), box('uuid', WRITTEN), box('moov', 'nothing')]);
  assert.ok(!(await bytesOf(await removeLocation(new Blob([described])))).includes('18,27'));
  /* A photo whose first brand says nothing, and tags without the usual words before them */
  assert.ok(await removeLocation(new Blob([box('ftyp', 'abcd\0\0\0\0heic'), box('mdat', '\0\0\0\0', tags(true))])));
});

test('what cannot be checked is not called clean', async () => {
  for (const unknown of [box('ftyp', 'isom'), 'GIF89a...', Buffer.concat([box('ftyp', 'isom'), Buffer.from([0, 0, 9, 0]), Buffer.from('moov')])]) {
    await assert.rejects(removeLocation(new Blob([unknown])), refused);
  }
  await assert.rejects(removeLocation(new Blob(['raw'], { type: 'image/x-raw' })), refused);
});

test('a film that records where it went is not called clean', async () => {
  const film = (...entries) => new Blob([Buffer.concat([box('ftyp', 'isom'), box('moov', box('trak', ...entries))])]);
  for (const kind of ['gpmd', 'camm', 'cmov']) await assert.rejects(removeLocation(film(box(kind, 'settings'))), refused);
  await assert.rejects(removeLocation(film(box('mebx', box('keys', 'com.example.location.ISO6709')))), refused);
  assert.equal(await removeLocation(film(box('mebx', box('keys', 'com.example.video-orientation')))), null);
});

test('what has no place is left alone, however broken it is', async () => {
  const whole = photo(tags(true), WRITTEN);
  for (const plain of ['', 'x', 'just words exif:GPSLatitude="1"', photo(tags(true, { hasPlace: false }))]) {
    assert.equal(await removeLocation(new Blob([plain])), null);
  }
  for (let length = 0; length < whole.length; length += 3) {
    const cleaned = await removeLocation(new Blob([whole.subarray(0, length)]));
    assert.ok(cleaned === null || cleaned.size === length);
  }
  let state = 7;
  for (let round = 0; round < 3000; round++) {
    const broken = Buffer.from(round % 2 ? whole : box('ftyp', 'heic', whole));
    for (let i = 0; i < 4; i++) {
      state = (state * 1103515245 + 12345) % 2147483648;
      broken[4 + (state >> 8) % 210] = state >> 4;
    }
    const cleaned = await removeLocation(new Blob([broken])).catch((error) => { assert.equal(error.name, 'PudnFormatError'); return null; });
    assert.ok(cleaned === null || cleaned.size === broken.length);
  }
});
