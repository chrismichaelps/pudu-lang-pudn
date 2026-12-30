// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// The same peer for a program on a computer, which can also open direct connections.

import { readChannel as read } from './channel/read.js';
import { hostCreated, openRemote } from './object.js';
import { computerRuntime } from './runtime/computer.js';
import { joinCircle as join, openCircle as keep } from './sending/circle.js';
import { openPlace as open, visitPlace as visit } from './sending/meeting.js';

export { RemoteFile, RemoteObject } from './object.js';
export { MemoryStore } from './exchange/store.js';
export { Circle } from './sending/circle.js';
export { Guest } from './sending/guest.js';
export { Meeting } from './sending/meeting.js';
export { PudnError } from '../content/problem.js';

export const openLink = (link, options) => openRemote(computerRuntime, link, options);
export const shareObject = (created, { relays }) => hostCreated(computerRuntime, created, relays);
export const openPlace = (options) => open(computerRuntime, options);
export const visitPlace = (invitation, options) => visit(computerRuntime, invitation, options);
export const openCircle = (options) => keep(computerRuntime, options);
export const joinCircle = (invitation, options) => join(computerRuntime, invitation, options);
export const readChannel = (link, options) => read(computerRuntime, link, options);
