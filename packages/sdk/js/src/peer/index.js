// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// A PUDN peer inside this program or page, with no session on the computer.

import { readChannel as read } from './channel/read.js';
import { hostCreated, openRemote } from './object.js';
import { pageRuntime } from './runtime/page.js';
import { joinCircle as join, openCircle as keep } from './sending/circle.js';
import { openPlace as open, visitPlace as visit } from './sending/meeting.js';

export { RemoteFile, RemoteObject } from './object.js';
export { MemoryStore } from './exchange/store.js';
export { Circle } from './sending/circle.js';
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

/** Keep a circle of devices that see each other wherever they are. */
export const openCircle = (options) => keep(pageRuntime, options);

/** Join a circle by its code or link. */
export const joinCircle = (invitation, options) => join(pageRuntime, invitation, options);

/** What is current on a channel now. Open the `link` of the answer to get it. */
export const readChannel = (link, options) => read(pageRuntime, link, options);
