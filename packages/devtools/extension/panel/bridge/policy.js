// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

/* What each value of the policy lets a person save: a whole recording, or one without names. */
const RECORDINGS = {
  full: { full: true, redacted: true },
  redacted: { full: false, redacted: true },
  off: { full: false, redacted: false }
};

/**
 * What the organisation that manages this browser lets a person save. Everything when it says
 * nothing, and nothing when its word cannot be read or understood.
 */
export async function readPolicy() {
  const managed = globalThis.chrome?.storage?.managed;
  if (!managed) return RECORDINGS.full;
  try {
    const { recordings = 'full' } = await managed.get('recordings');
    return Object.hasOwn(RECORDINGS, recordings) ? RECORDINGS[recordings] : RECORDINGS.off;
  } catch {
    return RECORDINGS.off;
  }
}
