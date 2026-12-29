// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

const UNITS = ['B', 'kB', 'MB', 'GB', 'TB'];
const NOTHING = '\u2013';

export function bytes(count) {
  let value = Number(count) || 0;
  let unit = 0;
  while (value >= 999.5 && unit < UNITS.length - 1) {
    value /= 1000;
    unit += 1;
  }
  return `${unit === 0 || value >= 100 ? Math.round(value) : value.toFixed(1)} ${UNITS[unit]}`;
}

export const speed = (perSecond) => (perSecond >= 1 ? `${bytes(perSecond)}/s` : NOTHING);
export const percent = (part) => `${part >= 1 ? 100 : Math.min(99.9, part * 100).toFixed(part < 0.1 ? 1 : 0).replace(/^100$/, '99')}%`;
export const count = (number) => Number(number).toLocaleString('en');
export const orNothing = (value) => (value === null || value === undefined || value === '' ? NOTHING : String(value));

/** A time a machine took, from microseconds to seconds. */
export function delay(ms) {
  if (ms === null || !Number.isFinite(ms)) return NOTHING;
  if (ms < 1) return `${Math.round(ms * 1000)} \u00b5s`;
  if (ms < 1000) return `${ms < 10 ? ms.toFixed(1) : Math.round(ms)} ms`;
  return `${(ms / 1000).toFixed(2)} s`;
}

/** A time a person waits. */
export function span(seconds) {
  if (!Number.isFinite(seconds)) return NOTHING;
  const whole = Math.ceil(seconds);
  if (whole < 60) return `${whole} s`;
  if (whole < 3600) return `${Math.floor(whole / 60)} min ${whole % 60} s`;
  return `${Math.floor(whole / 3600)} h ${Math.floor(whole / 60) % 60} min`;
}
