// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { PudnError } from './problem.js';

/** How many bytes may be taken without asking: 0 when the person has to be asked. Anything unclear is refused, never taken as no limit. */
export function allowanceOf(takeUpTo) {
  if (takeUpTo === undefined || takeUpTo === null) return 0;
  if (takeUpTo !== Infinity && !(Number.isSafeInteger(takeUpTo) && takeUpTo >= 0)) throw new PudnError('takeUpTo is a number of bytes, or Infinity');
  return takeUpTo;
}
