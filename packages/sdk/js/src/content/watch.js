// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

const INSPECTOR = Symbol.for('pudn.inspector');

/**
 * Lets a developer tool in this program follow one piece of work. `kind` is `download`, `share` or
 * `session`. Returns the function that reports what happens to it, or null when no tool is there,
 * so nothing is spent on reports nobody reads. A tool that fails does not disturb the work.
 */
export function watched(kind, facts) {
  const inspector = globalThis[INSPECTOR];
  if (typeof inspector?.begin !== 'function') return null;
  const quietly = (act) => {
    try {
      return act();
    } catch {
      return null;
    }
  };
  const report = quietly(() => inspector.begin(kind, facts));
  return typeof report === 'function' ? (event, detail = {}) => { quietly(() => report(event, detail)); } : null;
}
