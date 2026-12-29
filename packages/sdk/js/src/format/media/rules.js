// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { ascii, at, both, either, named } from './match.js';

const utf8Text = 'text/plain; charset=utf-8';

// First match wins, so the order is part of the format
export const MEDIA_RULES = [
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
