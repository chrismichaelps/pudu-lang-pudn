/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright (C) 2026 Chris M. Perez Santiago */

/* Icons drawn on one 24-unit grid. */

const SHAPES = {
  back: '<path d="M14.5 5 8 12l6.5 7" class="l"/>',
  forward: '<path d="M9.5 5 16 12l-6.5 7" class="l"/>',
  plus: '<path d="M12 5v14M5 12h14" class="l"/>',
  settings: '<path d="M4 7.5h9M19 7.5h1M4 16.5h1M11 16.5h9" class="l"/><circle cx="16" cy="7.5" r="2.6" class="l"/><circle cx="8" cy="16.5" r="2.6" class="l"/>',
  play: '<path d="M8 5.4v13.2c0 .9 1 1.4 1.7.9l9.2-6.6c.6-.4.6-1.3 0-1.7L9.700 4.500C9 4 8 4.500 8 5.400z"/>',
  pause: '<rect x="6.500" y="4.800" width="4" height="14.400" rx="1.300"/><rect x="13.500" y="4.800" width="4" height="14.400" rx="1.300"/>',
  next: '<path d="M5.500 6.200v11.600c0 .8.900 1.200 1.500.8l8-5.800c.5-.4.5-1.200 0-1.600l-8-5.800c-.6-.4-1.500 0-1.500.8z"/><rect x="16.500" y="5.200" width="2.600" height="13.600" rx="1.200"/>',
  previous: '<g transform="matrix(-1 0 0 1 24 0)"><path d="M5.500 6.200v11.600c0 .8.900 1.200 1.500.8l8-5.800c.5-.4.5-1.200 0-1.600l-8-5.800c-.6-.4-1.500 0-1.500.8z"/><rect x="16.500" y="5.200" width="2.600" height="13.600" rx="1.200"/></g>',
  sound: '<path d="M4 9.500v5c0 .5.4.9.9.9h2.900l4 3.400c.6.500 1.500.1 1.500-.7V5.900c0-.8-.9-1.200-1.500-.7l-4 3.400H4.900c-.5 0-.9.4-.9.900z"/><path d="M16.200 9.200a4 4 0 0 1 0 5.600M18.800 6.800a7.400 7.400 0 0 1 0 10.400" class="l"/>',
  muted: '<path d="M4 9.500v5c0 .5.4.9.9.9h2.900l4 3.400c.6.500 1.500.1 1.500-.7V5.900c0-.8-.9-1.200-1.500-.7l-4 3.400H4.900c-.5 0-.9.4-.9.900z"/><path d="m16.500 9.500 5 5M21.500 9.500l-5 5" class="l"/>',
  captions: '<rect x="3" y="5" width="18" height="14" rx="3.500" class="l"/><path d="M7 12.200h4M13.500 12.200H17M7 15.400h7M16 15.400h1" class="l"/>',
  pip: '<path d="M20.500 11V8A2.500 2.500 0 0 0 18 5.500H6A2.500 2.500 0 0 0 3.500 8v8A2.500 2.500 0 0 0 6 18.500h4" class="l"/><rect x="12.500" y="13.500" width="9" height="6.500" rx="1.800"/>',
  expand: '<path d="M4.500 9V6.500a2 2 0 0 1 2-2H9M15 4.500h2.500a2 2 0 0 1 2 2V9M19.500 15v2.500a2 2 0 0 1-2 2H15M9 19.500H6.500a2 2 0 0 1-2-2V15" class="l"/>',
  shrink: '<path d="M9 4.500V7a2 2 0 0 1-2 2H4.500M19.500 9H17a2 2 0 0 1-2-2V4.500M15 19.500V17a2 2 0 0 1 2-2h2.500M4.500 15H7a2 2 0 0 1 2 2v2.500" class="l"/>',
  more: '<circle cx="5.500" cy="12" r="1.700"/><circle cx="12" cy="12" r="1.700"/><circle cx="18.500" cy="12" r="1.700"/>',
  link: '<path d="M10 14a4 4 0 0 0 5.700 0l3.100-3.100a4 4 0 0 0-5.700-5.700l-1.200 1.200M14 10a4 4 0 0 0-5.700 0l-3.100 3.100a4 4 0 0 0 5.700 5.700l1.200-1.200" class="l"/>',
  file: '<path d="M7 3.500h6.500L19 9v9.500a2 2 0 0 1-2 2H7a2 2 0 0 1-2-2v-13a2 2 0 0 1 2-2zM13 3.800V9.500h5.600" class="l"/>',
  folder: '<path d="M3.500 7.500a2 2 0 0 1 2-2h3.600l2 2.200h7.400a2 2 0 0 1 2 2v7.300a2 2 0 0 1-2 2h-13a2 2 0 0 1-2-2z" class="l"/>',
  trash: '<path d="M4.500 7h15M9.500 7V4.500h5V7M6.500 7l.8 11.500a2 2 0 0 0 2 1.900h5.400a2 2 0 0 0 2-1.900L17.500 7" class="l"/>',
  retry: '<path d="M19 12a7 7 0 1 1-2.200-5.100M19 4v4h-4" class="l"/>',
  video: '<rect x="3" y="5.500" width="18" height="13" rx="3" class="l"/><path d="M10 9.500v5l4.300-2.500z"/>',
  audio: '<path d="M9 17V6.500l10-2V15" class="l"/><circle cx="6.700" cy="17" r="2.400"/><circle cx="16.700" cy="15" r="2.400"/>',
  image: '<rect x="3.500" y="4.500" width="17" height="15" rx="3" class="l"/><circle cx="8.700" cy="9.500" r="1.600"/><path d="m4.500 17 4.800-4.300 3.200 2.800 3-2.600 4.500 4" class="l"/>',
  open: '<path d="M13 5h6v6M19 5l-8.500 8.500M10 6H7a2 2 0 0 0-2 2v9a2 2 0 0 0 2 2h9a2 2 0 0 0 2-2v-3" class="l"/>',
  pulse: '<path d="M3 12.500h4l2.700-7 4.300 13 2.700-6H21" class="l"/>',
  tag: '<path d="M4 5.500v5.300c0 .5.200 1 .600 1.400l7.400 7.400a2 2 0 0 0 2.800 0l4.800-4.800a2 2 0 0 0 0-2.800L12.200 4.600c-.4-.4-.9-.6-1.400-.6H5.500C4.700 4 4 4.700 4 5.500z" class="l"/><circle cx="8.500" cy="8.500" r="1.500"/>',
  sort: '<path d="M8 5v14M8 19l-3.500-3.500M8 19l3.500-3.500M16 19V5M16 5l-3.500 3.500M16 5l3.500 3.500" class="l"/>',
  slow: '<path d="M4.500 17.500a8.500 8.500 0 1 1 15 0M12 13.500 8.500 9.500" class="l"/><circle cx="12" cy="13.500" r="1.700"/>',
  high: '<path d="m6 13 6-6 6 6M6 18.500l6-6 6 6" class="l"/>',
  normal: '<path d="M6 9.500h12M6 14.500h12" class="l"/>',
  low: '<path d="m6 5.500 6 6 6-6M6 11l6 6 6-6" class="l"/>',
  send: '<path d="M20.500 3.500 3.500 10.300l6.700 3.500 3.500 6.700zM20.500 3.500 10.200 13.800" class="l"/>',
  channel: '<circle cx="12" cy="12" r="2"/><path d="M8 16a5.600 5.600 0 0 1 0-8M16 8a5.600 5.600 0 0 1 0 8M5.200 18.800a9.600 9.600 0 0 1 0-13.600M18.800 5.200a9.600 9.600 0 0 1 0 13.600" class="l"/>',
  info: '<circle cx="12" cy="12" r="8.500" class="l"/><path d="M12 11v5.500" class="l"/><circle cx="12" cy="7.800" r="1.200"/>',
  verify: '<path d="M12 3.500 5 6v5.500c0 4.300 2.900 7.300 7 9 4.100-1.700 7-4.700 7-9V6zM8.800 12l2.300 2.300 4.200-4.600" class="l"/>',
  bolt: '<path d="M13 3.500 6 13.500h5l-1 7 7-10h-5z" class="l"/>',
  close: '<path d="m6 6 12 12M18 6 6 18" class="l"/>',
  check: '<path d="m5.500 12.500 4.500 4.500 9-10" class="l"/>',
};

export function icon(name) {
  const lines = (SHAPES[name] ?? SHAPES.file).replaceAll('class="l"', 'fill="none" stroke="currentColor" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round"');
  return `<svg viewBox="0 0 24 24" fill="currentColor" aria-hidden="true">${lines}</svg>`;
}
