// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

/** A request the session refused, or a session that could not be reached. */
export class PudnError extends Error {
  constructor(message, { status = 0, code = 0, cause } = {}) {
    super(message, { cause });
    this.name = 'PudnError';
    this.status = status;
    this.code = code;
  }
}
