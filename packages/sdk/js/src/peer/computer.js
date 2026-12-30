// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// The same peer for a program on a computer, which can also open direct connections.

import { hostCreated, openRemote } from './object.js';
import { computerRuntime } from './runtime/computer.js';
import { openPlace as open, visitPlace as visit } from './sending/meeting.js';

export { RemoteFile, RemoteObject } from './object.js';
export { MemoryStore } from './exchange/store.js';
export { Guest } from './sending/guest.js';
export { Meeting } from './sending/meeting.js';
export { PudnError } from '../content/problem.js';

export const openLink = (link, options) => openRemote(computerRuntime, link, options);
export const shareObject = (created, { relays }) => hostCreated(computerRuntime, created, relays);
export const openPlace = (options) => open(computerRuntime, options);
export const visitPlace = (invitation, options) => visit(computerRuntime, invitation, options);
