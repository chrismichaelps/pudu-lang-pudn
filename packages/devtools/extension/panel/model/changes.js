// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

/** What each kind of report changes in the work it belongs to. */
const CHANGES = {
  source: (work, { source, kind, address }) => work.addSource(source, kind, address),

  dial: (work, { source }) => { work.source(source).state = 'connecting'; },

  connect(work, { source, others, has }) {
    const place = work.source(source);
    Object.assign(place, { state: 'connected', reason: '', others: Number(others) || 0, has: has ?? null });
  },

  lost(work, { source, reason, last }) {
    const place = work.source(source);
    Object.assign(place, { state: last ? 'refused' : 'lost', reason: String(reason), open: 0 });
  },

  ready: (work, detail) => work.describe(detail),

  ask(work, { source, index, window }, at) {
    work.source(source).window = Number(window) || 0;
    work.ask(source, index, at);
  },

  answer(work, { source, index, bytes, checking, result }, at) {
    const place = work.source(source);
    const request = work.settle(source, index, at, result, { bytes, checking });
    if (request) place.answered(at - request.from - checking);
    place.answers += 1;
    place.checking += checking;
    place.meter.add(at, bytes);
    work.down.add(at, bytes);
    if (result === 'kept') work.keep(index, source);
    else place[result === 'forged' ? 'forged' : 'spare'] += 1;
  },

  unanswered(work, { source, index }, at) {
    work.source(source).failed += 1;
    work.settle(source, index, at, 'failed');
  },

  wait: (work, { index, waited }, at) => work.waits.push({ index, from: at - waited, to: at }),

  caller: (work, { caller }) => work.caller(caller),

  sent(work, { caller, bytes }, at) {
    const peer = work.caller(caller);
    peer.blocks += 1;
    peer.meter.add(at, bytes);
    work.up.add(at, bytes);
  },

  left: (work, { caller }) => { work.caller(caller).left = true; },

  state: (work, { info }, at) => work.update?.(info, at),

  close(work) {
    work.isClosed = true;
    for (const source of work.sources.values()) Object.assign(source, { state: source.state === 'refused' ? 'refused' : 'closed', open: 0 });
  }
};

/** Make the change one report asks for, or null when this panel does not know its kind. */
export function createChange({ event, detail, at }) {
  const change = Object.hasOwn(CHANGES, event) ? CHANGES[event] : null;
  return change && ((work) => change(work, detail ?? {}, Number(at) || 0));
}

/** Take in the sums of what happened before the first report that is still kept. */
export function recall(work, { held = [], sources = {}, callers = {}, states = {}, info = null }, at) {
  for (const [index, source] of held) work.keep(index, source);
  for (const [number, sum] of Object.entries(sources)) {
    const place = work.source(Number(number));
    for (const field of ['answers', 'spare', 'forged', 'failed']) place[field] += Number(sum[field]) || 0;
    place.meter.total += Number(sum.bytes) || 0;
    work.down.total += Number(sum.bytes) || 0;
  }
  for (const [number, sum] of Object.entries(callers)) {
    const peer = work.caller(Number(number));
    Object.assign(peer, { blocks: Number(sum.blocks) || 0, left: Boolean(sum.left) });
    peer.meter.total += Number(sum.bytes) || 0;
    work.up.total += Number(sum.bytes) || 0;
  }
  for (const [event, detail] of Object.values(states)) createChange({ event, detail, at })?.(work);
  if (info) work.update?.(info, at);
}
