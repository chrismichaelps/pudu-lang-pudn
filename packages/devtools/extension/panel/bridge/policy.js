// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

const DEFAULTS = Object.freeze({ recordings: 'full' });

/** What the organisation that manages this browser allows. Without one, everything. */
export async function readPolicy() {
  try {
    const { recordings } = await chrome.storage.managed.get(DEFAULTS);
    return { recordings };
  } catch {
    return DEFAULTS;
  }
}
