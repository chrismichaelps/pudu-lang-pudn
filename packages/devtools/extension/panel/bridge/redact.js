// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

/* What each kind of report keeps when addresses, names and links are left out. */
const REDACTIONS = {
  begin: (detail, work) => ({ kind: detail.kind, name: `Object ${work}` }),
  source: ({ source, kind }) => ({ source, kind, address: `Source ${source}` }),
  lost: ({ source, last }) => ({ source, last, reason: 'left out' }),
  ready: (detail, work) => ({
    name: `Object ${work}`, size: detail.size, signed: detail.signed ? 'a publisher' : null, blocks: detail.blocks, held: detail.held,
    files: detail.files.map(({ offset, length }, at) => ({ path: `File ${at + 1}`, offset, length }))
  }),
  state: ({ info }, work) => ({ info: redactInfo(info, work) }),
  rest: ({ source }) => ({ source }),
  dropped: ({ index }) => ({ index }),
  dial: ({ source }) => ({ source }),
  connect: ({ source, others, has }) => ({ source, others, has }),
  ask: ({ source, index, window }) => ({ source, index, window }),
  answer: ({ source, index, bytes, checking, result }) => ({ source, index, bytes, checking, result }),
  unanswered: ({ source, index }) => ({ source, index }),
  wait: ({ index, waited }) => ({ index, waited }),
  caller: ({ caller }) => ({ caller }),
  sent: ({ caller, index, bytes }) => ({ caller, index, bytes }),
  left: ({ caller }) => ({ caller }),
  close: () => ({})
};

function redactInfo(info, work) {
  const numbers = Object.entries(info ?? {}).filter(([, value]) => typeof value === 'number' || typeof value === 'boolean');
  return info && { ...Object.fromEntries(numbers), state: info.state, name: `Object ${work}` };
}

/** One report without what names a person, a place or a content; null for a kind nobody decided on. */
function redactReport({ number, at, work, event, detail }) {
  const redact = Object.hasOwn(REDACTIONS, event) ? REDACTIONS[event] : null;
  return redact && { number, at, work, event, detail: redact(detail ?? {}, work) };
}

function redactSums({ states = {}, info = null, ...sums }, work) {
  const told = Object.entries(states).map(([source, [event, detail]]) => [source, [event, REDACTIONS[event](detail)]]);
  return { ...sums, states: Object.fromEntries(told), info: redactInfo(info, work) };
}

/** Everything a recording holds, fit to be handed to somebody else. */
export const redact = ({ events, before, now, cover }) => ({
  now, cover: cover && { files: cover.files, plain: cover.plain.map((_, at) => `File ${at + 1}`) }, events: events.map(redactReport).filter(Boolean),
  before: Object.fromEntries(Object.entries(before).map(([work, sums]) => [work, redactSums(sums, work)]))
});
