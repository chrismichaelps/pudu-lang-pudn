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
  const MAX_WORKS = 2000;
  const MAX_READ = 4000;
  const LASTING = new Set(['begin', 'source', 'ready', 'close']);
  const epoch = `${Date.now().toString(36)}-${Math.random().toString(36).slice(2)}`;

  const works = new Map();
  let lasting = [];
  let traffic = [];
  let last = 0;
  let begun = 0;
  let hasProgram = false; /* Whether the package itself runs here */
  let cover = null; /* How much of the page came as objects, where a site tells */
  let gone = 0; /* The number of the newest report that was let go */

  /* An object may have a million blocks, nearly all of one length, so equal neighbours are told once. */
  function runsOf(values) {
    const runs = [];
    for (const value of values) {
      const run = runs.at(-1);
      if (run?.[0] === value) run[1] += 1;
      else runs.push([value, 1]);
    }
    return runs;
  }

  function spansOf(indexes) {
    const spans = [];
    for (const index of indexes) {
      const span = spans.at(-1);
      if (span && span[0] + span[1] === index) span[1] += 1;
      else spans.push([index, 1]);
    }
    return spans;
  }

  const packed = (detail) => ({ ...detail, blocks: runsOf(detail.blocks), held: spansOf(detail.held) });

  /* What is left of the traffic that was let go, so the totals of a long download stay right. */
  const sums = (group, key, first) => (group[key] ??= { ...first });
  const sourceOf = (before, source) => sums(before.sources, source, { answers: 0, bytes: 0, spare: 0, forged: 0, failed: 0, checking: 0 });
  const callerOf = (before, caller) => sums(before.callers, caller, { blocks: 0, bytes: 0 });
  const FOLDS = {
    answer(before, { source, index, bytes, checking, result }) {
      const sum = sourceOf(before, source);
      sum.answers += 1;
      sum.bytes += bytes;
      sum.checking += checking;
      if (result === 'kept') before.origins[index] = source;
      else sum[result] += 1;
    },
    unanswered(before, { source }) { sourceOf(before, source).failed += 1; },
    connect(before, detail) { before.states[detail.source] = ['connect', detail]; },
    dial(before, detail) { before.states[detail.source] = ['dial', detail]; },
    lost(before, detail) { before.states[detail.source] = ['lost', detail]; },
    caller(before, { caller }) { callerOf(before, caller); },
    sent(before, { caller, bytes }) {
      const sum = callerOf(before, caller);
      sum.blocks += 1;
      sum.bytes += bytes;
    },
    left(before, { caller }) {
      const { blocks, bytes } = callerOf(before, caller);
      before.gone.count += 1;
      before.gone.blocks += blocks;
      before.gone.bytes += bytes;
      delete before.callers[caller];
    },
    state(before, { info }) { before.info = info; }
  };

  const told = ({ origins, ...before }) => ({ ...before, origins: runsOf(origins) });

  function letGo() {
    const old = traffic.splice(0, MAX_TRAFFIC / 4);
    gone = old.at(-1).number;
    for (const { work, event, detail } of old) {
      const held = works.get(work);
      if (held) FOLDS[event]?.(held.before, detail);
    }
  }

  /* The oldest finished work goes first; one that still runs is never dropped. */
  function makeRoom() {
    if (works.size < MAX_WORKS) return;
    const finished = new Set([...works].filter(([, work]) => work.closed).slice(0, MAX_WORKS / 10).map(([id]) => id));
    for (const id of finished) works.delete(id);
    if (finished.size > 0) lasting = lasting.filter(({ work }) => !finished.has(work));
  }

  /* What a worker did is told later than it happened, with its time. */
  function note(work, event, detail, at = Infinity) {
    const entry = { number: ++last, at: Math.max(0.1, Math.min(performance.now(), at)), work, event, detail };
    if (LASTING.has(event)) lasting.push(entry);
    else if (traffic.push(entry) > MAX_TRAFFIC) letGo();
  }

  /* Both lists are in the order of their numbers. */
  function after(entries, number) {
    let low = 0;
    let high = entries.length;
    while (low < high) {
      const middle = (low + high) >> 1;
      if (entries[middle].number <= number) low = middle + 1;
      else high = middle;
    }
    return entries.slice(low);
  }

  const inspector = {
    version: VERSION,

    /** The package calls this for each piece of work, and reports through what it returns. A time is given only for the past. */
    begin(kind, facts, began) {
      makeRoom();
      const id = ++begun;
      const work = { closed: false, before: { origins: new Uint32Array(0), sources: {}, callers: {}, states: {}, gone: { count: 0, blocks: 0, bytes: 0 }, info: null } };
      works.set(id, work);
      note(id, 'begin', { kind, ...facts }, began);
      if (kind !== 'site' && !hasProgram) {
        hasProgram = true;
        document.dispatchEvent(new CustomEvent('pudn-activity'));
      }
      return (event, detail, at) => {
        if (work.closed || !works.has(id)) return;
        if (event === 'close') work.closed = true;
        if (event === 'ready') work.before.origins = new Uint32Array(detail.blocks.length);
        note(id, event, event === 'ready' ? packed(detail) : detail, at);
      };
    },

    /** How many files the page is made of, and which of them came as no object. */
    covers(files, plain) { cover = { files, plain }; },

    /**
     * What happened after entry `since` of this page. A reader from another page, or one so slow
     * that reports it has not seen are gone, starts over with the sums: then `fresh` is true.
     */
    read(since, readerEpoch) {
      const fresh = readerEpoch !== epoch || since < gone || since === 0;
      const from = fresh ? 0 : since;
      const later = [...after(lasting, from), ...after(traffic, from)].sort((a, b) => a.number - b.number);
      const old = fresh ? later.findIndex(({ number }) => number > gone) : 0;
      const events = later.slice(0, (old < 0 ? later.length : old) + MAX_READ);
      const before = fresh ? Object.fromEntries([...works].map(([id, work]) => [id, told(work.before)])) : {};
      return {
        version: VERSION, epoch, fresh, now: performance.now(), started: performance.timeOrigin, events, before, cover,
        last: Math.max(events.at(-1)?.number ?? from, gone), more: later.length > events.length
      };
    }
  };
  Object.defineProperty(globalThis, NAME, { value: Object.freeze(inspector) });

  /* A panel in a window of its own cannot run a line here, so lookout.js asks for it with an event */
  document.addEventListener?.('pudn-read', ({ detail }) => {
    let question;
    try {
      question = JSON.parse(detail);
    } catch {
      return; /* Anyone in the page may send this event */
    }
    const batch = inspector.read(Number(question?.since) || 0, String(question?.epoch));
    document.dispatchEvent(new CustomEvent('pudn-batch', { detail: JSON.stringify(batch) }));
  });
})();
