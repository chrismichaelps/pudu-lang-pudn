// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

/** A descriptor or link that is malformed or fails verification. */
export class PudnFormatError extends Error {
  constructor(message) {
    super(message);
    this.name = 'PudnFormatError';
  }
}

/** Refuse input with a reason unless the condition holds. */
export function must(condition, message) {
  if (!condition) throw new PudnFormatError(message);
}
