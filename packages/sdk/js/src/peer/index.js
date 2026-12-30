// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// A PUDN peer inside this program or page, with no session on the computer.

import { hostCreated, openRemote } from './object.js';
import { pageRuntime } from './runtime/page.js';
import { openPlace as open, visitPlace as visit } from './sending/meeting.js';

export { RemoteFile, RemoteObject } from './object.js';
export { MemoryStore } from './exchange/store.js';
export { Guest } from './sending/guest.js';
export { Meeting } from './sending/meeting.js';
export { PudnError } from '../content/problem.js';

/** Open a link and read it as it arrives. A page needs a relay or a web address in the link. */
export const openLink = (link, options) => openRemote(pageRuntime, link, options);

/** Share an object made by createDescriptor while the page stays open. */
export const shareObject = (created, { relays }) => hostCreated(pageRuntime, created, relays);

/** Wait for somebody, to give them something or to be given something. */
export const openPlace = (options) => open(pageRuntime, options);

/** Go to somebody who waits, by their code or link. */
export const visitPlace = (invitation, options) => visit(pageRuntime, invitation, options);
