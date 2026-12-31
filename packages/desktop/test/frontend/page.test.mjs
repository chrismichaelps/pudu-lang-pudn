/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright (C) 2026 Chris M. Perez Santiago */

import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';

const load = (name) => import(`data:text/javascript,${encodeURIComponent(readFileSync(new URL(`../../frontend/js/${name}.js`, import.meta.url), 'utf8'))}`);
const format = await load('format');
const subtitles = await load('subtitles');

const item = (state, more = {}) => ({
  state, totalBytes: 1000, doneBytes: 250, blockCount: 4, doneBlocks: 1, fileCount: 1, peers: 1, downloadRate: 0, uploadRate: 0, downloaded: true, ...more,
});
const file = (path, kind) => ({ path, kind, length: 1, doneBytes: 1 });

test('a download shows its share, size and peers', () => {
  const line = format.facts(item('downloading', { downloadRate: 500 }));
  assert.equal(line.word, 'Downloading');
  assert.equal(line.percent, '25%');
  assert.ok(line.details.includes('1 peer') && line.details.includes('↓ 500 B/s'));
  assert.ok(!format.facts(item('downloading', { downloadRate: 1 })).details.some((text) => text.includes('↓')), 'a rate that fades out is not shown');
});

test('a download with nobody to ask says so', () => {
  assert.equal(format.facts(item('downloading', { peers: 0 })).word, 'Waiting for peers');
});

test('a paused download is told apart from a file that is not shared', () => {
  assert.equal(format.facts(item('paused')).word, 'Paused');
  assert.equal(format.facts(item('paused', { downloaded: false, doneBytes: 1000 })).word, 'Not sharing');
});

test('a shared photo says what others learn about its place', () => {
  const mine = (more) => format.facts(item('seeding', { downloaded: false, ...more })).details;
  assert.ok(mine({ cleanedFiles: 1, uncheckedFiles: 0 }).includes('Place left out'));
  assert.ok(mine({ cleanedFiles: 1, uncheckedFiles: 1 }).includes('Place not checked'));
  assert.equal(mine({ cleanedFiles: 0, uncheckedFiles: 0 }).length, 2);
  assert.match(format.linkNote({ downloaded: false, uncheckedFiles: 1 }), /could not check/);
  assert.doesNotMatch(format.linkNote({ downloaded: true, uncheckedFiles: 1 }), /could not check/);
});

test('every state has words, and an unknown one does not break the row', () => {
  for (const state of ['queued', 'hashing', 'resolving', 'downloading', 'verifying', 'seeding', 'partial', 'moving', 'paused']) assert.ok(format.facts(item(state)).word, state);
  assert.equal(format.facts(item('later')).word, '');
});

test('videos play before music and pictures, and are listed first', () => {
  const files = [file('a.txt', 'other'), file('cover.jpg', 'image'), file('one.mp4', 'video'), file('two.mp4', 'video')];
  assert.deepEqual(format.playlist(files).map((each) => each.path), ['one.mp4', 'two.mp4']);
  assert.equal(format.inViewingOrder(files).at(-1).path, 'a.txt');
  assert.equal(format.inViewingOrder(files).length, files.length);
});

test('subtitles are read from both formats, without foreign tags', () => {
  assert.deepEqual(subtitles.parseCues('1\r\n00:00:01,500 --> 00:00:02,000\r\n<i>Hi</i> <script>x</script>\r\n'), [{ start: 1.5, end: 2, text: '<i>Hi</i> x' }]);
  assert.deepEqual(subtitles.parseCues('WEBVTT\n\n01:00.000 --> 01:02.000\nHola'), [{ start: 60, end: 62, text: 'Hola' }]);
  assert.deepEqual(subtitles.parseCues('nothing here'), []);
  const words = (text) => subtitles.parseCues(`00:01.000 --> 00:02.000\n${text}`)[0].text;
  assert.equal(words('<scr<script>ipt>x'), '&lt;script>x');
  assert.equal(words('1 < 2 <B>yes</B>'), '1 &lt; 2 <b>yes</b>');
});

test('a video gets its own subtitles, not its neighbour\'s', () => {
  const files = [file('s/01.mp4', 'video'), file('s/02.mp4', 'video'), file('s/01.en.srt', 'subtitle')];
  assert.equal(subtitles.subtitlesFor(files[0], files).length, 1);
  assert.equal(subtitles.subtitlesFor(files[1], files).length, 0);
  assert.equal(subtitles.languageOf('s/01.en.srt'), 'English');
});

test('the network line never promises more than is true', () => {
  const line = (more) => format.networkText({ directory: true, nodes: 0, routerOpen: false, address: '', ...more });
  assert.match(line({ directory: false }), /^Only people you give a link/);
  assert.match(line({ routerOpen: true }), /^No entry point/);
  assert.ok(!line({ nodes: 3 }).includes('reach you'));
  assert.ok(line({ nodes: 3, routerOpen: true, address: '203.0.113.5:47700' }).includes('203.0.113.5:47700'));
});
