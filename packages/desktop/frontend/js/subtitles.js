/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright (C) 2026 Chris M. Perez Santiago */

/* Reads subtitle files. Text only: anything that looks like a tag is dropped, except simple styling. */

const TIMING = /^\s*(?:(\d+):)?(\d{1,2}):(\d{2})[.,](\d{1,3})\s+-->\s+(?:(\d+):)?(\d{1,2}):(\d{2})[.,](\d{1,3})/;
const STYLES = new Set(['b', 'i', 'u', '/b', '/i', '/u']);
const MAX_CUES = 20000;

const LANGUAGES = {
  en: 'English', eng: 'English', es: 'Spanish', spa: 'Spanish', fr: 'French', fre: 'French', fra: 'French', de: 'German',
  ger: 'German', deu: 'German', it: 'Italian', ita: 'Italian', pt: 'Portuguese', por: 'Portuguese', ja: 'Japanese',
  jpn: 'Japanese', ko: 'Korean', kor: 'Korean', zh: 'Chinese', chi: 'Chinese', zho: 'Chinese', ru: 'Russian',
  rus: 'Russian', ar: 'Arabic', ara: 'Arabic', hi: 'Hindi', hin: 'Hindi', nl: 'Dutch', nld: 'Dutch', pl: 'Polish', pol: 'Polish',
};

/* Every "<" is read once: it opens a style, opens a tag to drop, or becomes a plain sign that opens nothing */
function untagged(text) {
  const [first, ...rest] = text.split('<');
  return rest.reduce((kept, piece) => {
    const end = piece.indexOf('>');
    if (end < 0) return `${kept}&lt;${piece}`;
    const tag = piece.slice(0, end).toLowerCase();
    return `${kept}${STYLES.has(tag) ? `<${tag}>` : ''}${piece.slice(end + 1)}`;
  }, first);
}

const seconds = (hours, minutes, whole, part) =>
  Number(hours ?? 0) * 3600 + Number(minutes) * 60 + Number(whole) + Number(part.padEnd(3, '0')) / 1000;

export function parseCues(text) {
  const cues = [];
  const blocks = text.replace(/^\uFEFF/, '').replace(/\r\n?/g, '\n').split(/\n{2,}/);
  for (const block of blocks) {
    const lines = block.split('\n');
    const at = lines.findIndex((line) => TIMING.test(line));
    if (at < 0) continue;
    const found = lines[at].match(TIMING);
    const start = seconds(found[1], found[2], found[3], found[4]);
    const end = seconds(found[5], found[6], found[7], found[8]);
    const words = untagged(lines.slice(at + 1).join('\n')).replace(/\{\\[^}]*\}/g, '').trim();
    if (end > start && words) cues.push({ start, end, text: words });
    if (cues.length >= MAX_CUES) break;
  }
  return cues;
}

export function languageOf(path) {
  const parts = path.toLowerCase().split('/').pop().split('.');
  const mark = parts.length > 2 ? parts[parts.length - 2] : '';
  return LANGUAGES[mark] ?? '';
}

/* Files that belong to a video: same folder, or everything when there is one video */
export function subtitlesFor(video, files) {
  const folder = (path) => path.slice(0, path.lastIndexOf('/') + 1);
  const stem = (path) => path.replace(/\.[^./]+$/, '').toLowerCase();
  const all = files.filter((file) => file.kind === 'subtitle');
  const named = all.filter((file) => stem(file.path).startsWith(stem(video.path)));
  if (named.length > 0) return named;
  const videos = files.filter((file) => file.kind === 'video');
  return videos.length === 1 ? all : all.filter((file) => folder(file.path) === folder(video.path) && videos.filter((other) => folder(other.path) === folder(video.path)).length === 1);
}
