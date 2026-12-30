// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// What is offered, and whether what comes is what was offered.

import { cleanText } from '../../format/encoding/clean.js';
import { DIGEST, sha256Hex } from '../../format/encoding/digest.js';
import { MAX_FILES } from '../../format/limits.js';
import { parseLink } from '../../format/link/parse.js';
import { TalkEnd } from './line.js';

const MAX_ITEMS = 32;
const ITEM_NAME_BYTES = 255;
const NOTE_BYTES = 3999;

export const sealOf = ({ merkleRoot, meta }) => sha256Hex(`PUDN-DROP-SEAL-V1|${merkleRoot}|${meta}`);
const isCount = (value, max = Number.MAX_SAFE_INTEGER) => Number.isSafeInteger(value) && value >= 0 && value <= max;
const nameOf = (text) => cleanText(text, ITEM_NAME_BYTES);

/** One line of an offer for an object made by createDescriptor. */
export async function describe({ descriptor, link }) {
  if (nameOf(descriptor.name) !== descriptor.name) throw new TalkEnd('refused', 'The name of a file holds hidden marks. Rename it first.');
  return { name: descriptor.name, bytes: descriptor.totalSize, files: descriptor.files.length, seal: await sealOf(parseLink(link)) };
}

/** The offer in a message, or null when it makes no sense. */
export function readOffer({ items, note }) {
  const fits = Array.isArray(items) && items.length <= MAX_ITEMS && (note === undefined || typeof note === 'string') &&
    (items.length > 0 || note !== undefined) &&
    items.every((item) => isCount(item?.bytes) && isCount(item.files, MAX_FILES) && item.files > 0 && DIGEST.test(item.seal));
  return fits ? {
    items: items.map(({ name, bytes, files, seal }) => ({ name: nameOf(name), bytes, files, seal })),
    note: cleanText(note, NOTE_BYTES, { lines: true })
  } : null;
}

/** Whether a link is the one that was sealed into the offer. */
export async function isSealed(item, link) {
  return link.meta !== null && await sealOf(link) === item.seal;
}

/** Whether an object is what the person here agreed to, to the letter: a name with hidden marks is never the one that was shown. */
export const isAsOffered = (item, { name, totalBytes, files }) =>
  name === item.name && totalBytes === item.bytes && files.length === item.files;
