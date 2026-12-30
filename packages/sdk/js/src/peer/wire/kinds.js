// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// Numbers fixed by the protocol.

export const MESSAGE = Object.freeze({ HAVE: 1, GETB: 2, BLOCK: 3, PEX: 4, REG: 5, BYE: 6, DESC: 7, MAP: 8, DROP: 9, NOTE: 10 });
export const CAPABILITY = Object.freeze({ AEAD: 1 << 0, PEX: 1 << 3, MAP: 1 << 5 });
export const HELLO_BYTES = 72;
export const OPEN_BYTES = 40;
export const DESCRIPTOR_PART_BYTES = 12288;
