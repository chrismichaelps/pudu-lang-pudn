// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// How the devices of a circle are told to each other.

import { cleanText } from '../../format/encoding/clean.js';
import { sha256Hex } from '../../format/encoding/digest.js';
import { formatInvite, parseInvite } from '../../format/invite/link.js';

export const MAX_DEVICES = 32;
const NAME_BYTES = 63;
const LONG_CODE = 26;
const KINDS = new Set(['phone', 'tablet', 'laptop', 'computer', 'server']);

/* A tablet may call itself a computer, but no computer has a finger as its first pointer */
const GUESSES = [
  { kind: 'tablet', fits: ({ agent, touches }) => /iPad/.test(agent) || (/Macintosh/.test(agent) && touches > 1) || (/Android/.test(agent) && !/Mobile/.test(agent)) },
  { kind: 'phone', fits: ({ agent }) => /iPhone|Mobile/.test(agent) }
];

/** What this device most likely is. */
export function guessKind({ userAgent = '', maxTouchPoints = 0 } = globalThis.navigator ?? {}) {
  return GUESSES.find(({ fits }) => fits({ agent: userAgent, touches: maxTouchPoints }))?.kind ?? 'computer';
}

export const kindOf = (text) => (KINDS.has(text) ? text : 'device');

/** Made from the address. The one who keeps the circle lets nobody else have it while the device is there. */
export const deviceId = async (code) => (await sha256Hex(`PUDN-DEVICE-V1|${code}`)).slice(0, 16);

/** What `readDevice` makes of a sound address at relays that are not in use here. */
export const ELSEWHERE = Object.freeze({ id: null });

/** A device as another one told it, `ELSEWHERE`, or null when it is malformed. Only relays in use here are kept, so nobody can send this device elsewhere. */
export async function readDevice(told, relays) {
  try {
    const { code, relays: named } = parseInvite(told.address);
    const shared = named.filter((relay) => relays.includes(relay));
    if (code.length !== LONG_CODE) return null;
    if (shared.length === 0) return ELSEWHERE;
    return {
      id: await deviceId(code), name: cleanText(told.name, NAME_BYTES), device: kindOf(told.device),
      address: formatInvite({ code, relays: shared })
    };
  } catch {
    return null;
  }
}

const MARK_LETTERS = 4;

/**
 * What to show beside the name of `device` when one of `others` has the same: the start of its id,
 * which every screen shows alike. It helps to pick, and proves nothing; only the check digits do.
 */
export function markOf(device, others) {
  const isShared = others.some(({ id, name }) => id !== device.id && name === device.name);
  return isShared ? device.id.slice(0, MARK_LETTERS).toUpperCase() : '';
}

/** What other devices are told. */
export const tellDevice = ({ name, device, address }) => ({ name, device, address });
