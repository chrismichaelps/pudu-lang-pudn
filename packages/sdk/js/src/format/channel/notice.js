// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// What the owner of a channel signs. The same words are always the same bytes.

import { fromHex, toHex } from '../encoding/hex.js';
import { fromUtf8, utf8 } from '../encoding/text.js';
import { must, PudnFormatError } from '../problem.js';

const DOMAIN = utf8('PUDN-NOTICE-V1|');
const FIXED_BYTES = 133;
const SEAL_BYTES = 64;
const MOST_NAME = 255;
const MOST_LABEL = 64;
const MOST_BYTES = FIXED_BYTES + 1 + MOST_NAME + 1 + MOST_LABEL + SEAL_BYTES;
const LONGEST_S = 366 * 24 * 60 * 60;
const NUMBER_AT = 33;
const NONE = '0'.repeat(64);
const ENDED = 3;

/** What each kind has to say, and must not say. */
const KINDS = {
  1: { kind: 'current', namesObject: true, describesObject: true },
  2: { kind: 'withdrawn', namesObject: true, describesObject: false },
  [ENDED]: { kind: 'ended', namesObject: false, describesObject: false }
};

function wordsAt(bytes, at, most) {
  const size = at < bytes.length ? bytes[at] : Infinity;
  must(size <= most && at + 1 + size <= bytes.length, 'the notice is cut short');
  const part = bytes.subarray(at + 1, at + 1 + size);
  must(!part.includes(0), 'the notice holds text that nobody can read');
  try {
    return [fromUtf8(part), at + 1 + size];
  } catch {
    throw new PudnFormatError('the notice holds text that nobody can read');
  }
}

function numberAt(view, at) {
  const value = view.getBigUint64(at);
  must(value <= BigInt(Number.MAX_SAFE_INTEGER), 'the notice holds a number that is too large');
  return Number(value);
}

/** Read the words of a notice without judging who wrote them. */
export function readNotice(bytes) {
  must(bytes.length >= FIXED_BYTES + 2 + SEAL_BYTES && bytes.length <= MOST_BYTES, 'a notice has another size');
  const rule = Object.hasOwn(KINDS, bytes[0]) ? KINDS[bytes[0]] : null;
  must(rule, 'this kind of notice is not known');
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const body = bytes.subarray(0, bytes.length - SEAL_BYTES);
  const [title, next] = wordsAt(body, FIXED_BYTES, MOST_NAME);
  const [name, end] = wordsAt(body, next, MOST_LABEL);
  const digest = (at) => toHex(bytes.subarray(at, at + 32));
  const notice = {
    kind: rule.kind, key: digest(1), number: numberAt(view, NUMBER_AT), issued: numberAt(view, 41), expires: numberAt(view, 49),
    root: digest(57), meta: digest(89), bytes: numberAt(view, 121), files: view.getUint32(129), title, name
  };
  must(end === body.length && notice.key !== NONE && notice.number > 0 && (notice.root !== NONE) === rule.namesObject, 'the notice contradicts itself');
  const describes = notice.expires > notice.issued && notice.expires - notice.issued <= LONGEST_S && notice.files > 0 && title !== '';
  const silent = notice.expires === 0 && notice.meta === NONE && notice.bytes === 0 && notice.files === 0 && title === '';
  must(rule.describesObject ? describes : silent, 'the notice contradicts itself');
  return { ...notice, root: rule.namesObject ? notice.root : null, meta: notice.meta === NONE ? null : notice.meta };
}

/** Read a notice that `key` signed; any other is refused. */
export async function verifyNotice(bytes, key) {
  const notice = readNotice(bytes);
  must(notice.key === key, 'the notice is about another channel');
  const owner = await crypto.subtle.importKey('raw', fromHex(key), 'Ed25519', false, ['verify']).catch(() => {
    throw new PudnFormatError('this runtime cannot check who signed the notice');
  });
  const body = bytes.subarray(0, bytes.length - SEAL_BYTES);
  const signed = new Uint8Array(DOMAIN.length + body.length);
  signed.set(DOMAIN);
  signed.set(body, DOMAIN.length);
  must(await crypto.subtle.verify('Ed25519', owner, bytes.subarray(body.length), signed), 'the owner of the channel did not sign this');
  return notice;
}

function compare(a, b) {
  for (let i = 0; i < Math.min(a.length, b.length); i++) if (a[i] !== b[i]) return a[i] - b[i];
  return a.length - b.length;
}

/** Whether notice `a` takes the place of `b`: an end always does, then the higher number. Everybody settles on the same of two with one number. */
export function noticeBeats(a, b) {
  const ends = Number(a[0] === ENDED) - Number(b[0] === ENDED);
  if (ends !== 0) return ends > 0;
  const order = a[0] === ENDED ? 0 : compare(a.subarray(NUMBER_AT, NUMBER_AT + 8), b.subarray(NUMBER_AT, NUMBER_AT + 8));
  return (order || compare(a, b)) > 0;
}
