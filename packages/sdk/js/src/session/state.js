// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// Factory for the kinds of state an object can be in.

const STATES = {
  queued: {}, hashing: {}, resolving: {}, downloading: {}, verifying: {}, paused: {},
  seeding: { isDone: true },
  partial: { isDone: true },
  error: { isFailed: true }
};

/** Make the state a session names. A name this version does not know is simply unfinished. */
export function createState(name) {
  const traits = Object.hasOwn(STATES, name) ? STATES[name] : {};
  return Object.freeze({ name, isDone: false, isFailed: false, ...traits });
}
