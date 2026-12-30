// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { PudnFormatError, qrPath, qrSquares, sha256Hex } from '../../src/format/index.js';

const textOf = (rows) => rows.map((row) => row.map(Number).join('')).join('\n');

test('a picture has the size and the corners of its version', () => {
  for (const [length, size] of [[1, 21], [14, 21], [15, 25], [100, 41], [213, 57], [214, 61], [666, 97]]) {
    const rows = qrSquares('a'.repeat(length));
    assert.equal(rows.length, size, `${length} bytes`);
    for (const [x, y] of [[0, 0], [size - 7, 0], [0, size - 7]]) {
      assert.deepEqual(rows.slice(y, y + 7).map((row) => row.slice(x, x + 7).map(Number).join('')),
        ['1111111', '1000001', '1011101', '1011101', '1011101', '1000001', '1111111']);
    }
  }
  assert.throws(() => qrSquares('a'.repeat(667)), PudnFormatError);
  assert.equal(qrPath('a').size, 29);
});

/* These pictures were read back by the camera reader of an operating system */
test('pictures stay the ones that a camera has read', async () => {
  const digests = [];
  for (const length of [14, 100, 330]) digests.push((await sha256Hex(textOf(qrSquares(`https://example.org/devices#drop/v1/é${'abcXYZ019?=&'.repeat(80)}`.slice(0, length))))).slice(0, 16));
  assert.deepEqual(digests, ['381f465cecde7ad3', '9fb088f67726395c', '9666a238d326ea08']);
});
