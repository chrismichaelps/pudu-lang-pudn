// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

/* The first that holds is the state. */
const STATES = [
  { name: 'Closed', tone: 'quiet', holds: (work) => work.isClosed },
  { name: 'Failed', tone: 'bad', holds: (work) => Boolean(work.info?.error) },
  { name: 'Paused', tone: 'quiet', holds: (work) => work.info?.state === 'paused' },
  { name: 'Kept', tone: 'good', holds: (work) => work.kind === 'site' && work.isWhole },
  { name: 'Partly kept', tone: 'quiet', holds: (work) => work.kind === 'site' },
  { name: 'Sharing', tone: 'good', holds: (work) => work.kind === 'share' && work.connected > 0 },
  { name: 'No relay', tone: 'bad', holds: (work) => work.kind === 'share' },
  { name: 'Complete', tone: 'good', holds: (work) => work.isWhole },
  { name: 'Finding sources', tone: 'busy', holds: (work) => work.connected === 0 },
  { name: 'Downloading', tone: 'busy', holds: (work) => work.openCount > 0 || work.info !== null },
  { name: 'Ready', tone: 'good', holds: () => true }
];

/** The state of a work in words, and the tone it is shown in. */
export const createStatus = (work) => STATES.find(({ holds }) => holds(work));
