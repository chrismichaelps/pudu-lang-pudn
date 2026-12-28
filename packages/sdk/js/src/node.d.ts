// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import type { PudnClient } from './index.js';

export * from './index.js';

export interface ConnectOptions {
  /** State folder; PUDN_HOME or ~/.pudn by default. */
  home?: string;
  /** Start a session when none is running. Default true. */
  start?: boolean;
  /** The pudn command to start it with. */
  command?: string;
}

export function connect(options?: ConnectOptions): Promise<PudnClient>;
