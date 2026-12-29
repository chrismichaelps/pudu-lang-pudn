// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
/*
 * Runs in the page before its own programs, and keeps what the PUDN package reports until a panel
 * reads it. The page sees this object, so it holds nothing but the page's own activity.
 */
(() => {
  const NAME = Symbol.for('pudn.inspector');
  if (globalThis[NAME]) return;

  const VERSION = 1;
  const MAX_TRAFFIC = 20000;
  const MAX_WORKS = 200;
  const MAX_READ = 4000;
  const LASTING = new Set(['begin', 'source', 'ready', 'close']);
  const epoch = `${Date.now().toString(36)}-${Math.random().toString(36).slice(2)}`;

  const works = new Map();
  let lasting = [];
  let traffic = [];
  let last = 0;
  let begun = 0;

  /* What is left of the traffic that was let go, so the totals of a long download stay right. */
  const sums = (group, key, first) => (group[key] ??= { ...first });
  const FOLDS = {
    answer(before, { source, index, bytes, result }) {
      const sum = sums(before.sources, source, { answers: 0, bytes: 0, spare: 0, forged: 0, failed: 0 });
      sum.answers += 1;
      sum.bytes += bytes;
      if (result === 'kept') before.held.push([index, source]);
      else sum[result] += 1;
    },
    unanswered(before, { source }) {
      sums(before.sources, source, { answers: 0, bytes: 0, spare: 0, forged: 0, failed: 0 }).failed += 1;
    },
    connect(before, detail) { before.states[detail.source] = ['connect', detail]; },
    dial(before, detail) { before.states[detail.source] = ['dial', detail]; },
    lost(before, detail) { before.states[detail.source] = ['lost', detail]; },
    caller(before, { caller }) { sums(before.callers, caller, { blocks: 0, bytes: 0, left: false }); },
    sent(before, { caller, bytes }) {
      const sum = sums(before.callers, caller, { blocks: 0, bytes: 0, left: false });
      sum.blocks += 1;
      sum.bytes += bytes;
    },
    left(before, { caller }) { sums(before.callers, caller, { blocks: 0, bytes: 0, left: false }).left = true; },
    state(before, { info }) { before.info = info; }
  };

  function letGo() {
    for (const { work, event, detail } of traffic.splice(0, MAX_TRAFFIC / 4)) {
      const held = works.get(work);
      if (held) FOLDS[event]?.(held.before, detail);
    }
  }

  /* The oldest finished work goes first; one that still runs is never dropped. */
  function makeRoom() {
    if (works.size < MAX_WORKS) return;
    const finished = [...works].find(([, work]) => work.closed)?.[0];
    if (finished === undefined) return;
    works.delete(finished);
    lasting = lasting.filter(({ work }) => work !== finished);
    traffic = traffic.filter(({ work }) => work !== finished);
  }

  function note(work, event, detail) {
    const entry = { number: ++last, at: performance.now(), work, event, detail };
    if (LASTING.has(event)) lasting.push(entry);
    else if (traffic.push(entry) > MAX_TRAFFIC) letGo();
  }

  const inspector = {
    version: VERSION,

    /** The package calls this for each piece of work, and reports through what it returns. */
    begin(kind, facts) {
      makeRoom();
      const id = ++begun;
      const work = { closed: false, before: { held: [], sources: {}, callers: {}, states: {}, info: null } };
      works.set(id, work);
      note(id, 'begin', { kind, ...facts });
      if (id === 1) document.dispatchEvent(new CustomEvent('pudn-activity'));
      return (event, detail) => {
        if (work.closed || !works.has(id)) return;
        if (event === 'close') work.closed = true;
        note(id, event, detail);
      };
    },

    /** What happened after entry `since` of this page. A reader from another page starts over. */
    read(since, readerEpoch) {
      const from = readerEpoch === epoch ? since : 0;
      const later = [...lasting, ...traffic].filter(({ number }) => number > from).sort((a, b) => a.number - b.number);
      const events = later.slice(0, MAX_READ);
      const before = from > 0 ? {} : Object.fromEntries([...works].map(([id, work]) => [id, work.before]));
      return {
        version: VERSION, epoch, now: performance.now(), started: performance.timeOrigin, events, before,
        last: events.at(-1)?.number ?? Math.max(from, 0), more: later.length > events.length
      };
    }
  };
  Object.defineProperty(globalThis, NAME, { value: Object.freeze(inspector) });
})();
