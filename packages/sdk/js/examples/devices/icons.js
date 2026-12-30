// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// Factory for the picture of each kind of device.

const SVG = 'http://www.w3.org/2000/svg';
const SHAPES = {
  phone: 'M8 2.5h8a1.5 1.5 0 0 1 1.5 1.5v16a1.5 1.5 0 0 1-1.5 1.5H8A1.5 1.5 0 0 1 6.5 20V4A1.5 1.5 0 0 1 8 2.5zM11 18.5h2',
  tablet: 'M5.5 2.5h13A1.5 1.5 0 0 1 20 4v16a1.5 1.5 0 0 1-1.5 1.5h-13A1.5 1.5 0 0 1 4 20V4a1.5 1.5 0 0 1 1.5-1.5zM11 18.5h2',
  laptop: 'M5.5 5h13A1.5 1.5 0 0 1 20 6.500V16H4V6.500A1.5 1.5 0 0 1 5.500 5zM2 19h20',
  computer: 'M4.500 4h15A1.5 1.5 0 0 1 21 5.500v9a1.500 1.500 0 0 1-1.500 1.500h-15A1.500 1.500 0 0 1 3 14.500v-9A1.500 1.500 0 0 1 4.500 4zM12 16v4M8 20h8',
  server: 'M4 4h16v6.500H4zM4 13.500h16V20H4zM7.500 7.250h.01M7.500 16.750h.01',
  device: 'M12 3.500a8.500 8.500 0 1 0 0 17 8.500 8.500 0 0 0 0-17zM12 9.500a2.500 2.500 0 1 0 0 5 2.500 2.500 0 0 0 0-5z'
};
const ROUND = 2 * Math.PI * 48;

function draw(tag, facts, ...children) {
  const made = document.createElementNS(SVG, tag);
  for (const [key, value] of Object.entries(facts)) made.setAttribute(key, value);
  made.append(...children);
  return made;
}

export const createIcon = (kind) =>
  draw('svg', { viewBox: '0 0 24 24', 'aria-hidden': 'true' }, draw('path', { d: SHAPES[kind] ?? SHAPES.device }));

/** A ring that closes as `share` goes from 0 to 1. */
export function createRing() {
  const circle = draw('circle', { cx: 50, cy: 50, r: 48, 'stroke-dasharray': ROUND });
  const ring = draw('svg', { viewBox: '0 0 100 100', class: 'ring', 'aria-hidden': 'true' }, circle);
  return { ring, turn: (share) => circle.setAttribute('stroke-dashoffset', ROUND * (1 - share)) };
}

export const drawPath = (d) => draw('path', { d, fill: '#000' });
