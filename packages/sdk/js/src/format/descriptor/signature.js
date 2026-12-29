// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { DIGEST } from '../encoding/digest.js';
import { fromHex } from '../encoding/hex.js';
import { utf8 } from '../encoding/text.js';
import { must, PudnFormatError } from '../problem.js';

const SIGNATURE_DOMAIN = 'PUDN-SIG-V1';

const field = (text) => utf8(text).length + ':' + text;

/** The exact text a publisher signs. Every string carries its length in front. */
export function signedMessage(d, blockSize) {
  const files = d.files.map((f) =>
    `;${f.offset},${f.length},${field(f.path)},${field(f.kind)},${field(f.mimeType)},${field(f.container)}`).join('');
  return `${SIGNATURE_DOMAIN}|portable-v1|name=${field(d.name)}|size=${d.totalSize}|block=${blockSize}` +
    `|root=${d.merkleRoot}|files=${d.files.length}${files}|pub=${d.publisherKey}`;
}

export async function verifySignature(d, blockSize, signatureHex) {
  must(typeof d.publisherKey === 'string' && DIGEST.test(d.publisherKey) && /^[0-9a-f]{128}$/.test(signatureHex), 'malformed signature');
  const key = await crypto.subtle.importKey('raw', fromHex(d.publisherKey), 'Ed25519', false, ['verify']).catch(() => {
    throw new PudnFormatError('this runtime cannot check the publisher signature');
  });
  const message = utf8(signedMessage(d, blockSize));
  must(await crypto.subtle.verify('Ed25519', key, fromHex(signatureHex), message), 'the publisher signature is wrong');
}
