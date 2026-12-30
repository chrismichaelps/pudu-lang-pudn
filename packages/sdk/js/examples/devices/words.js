// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

export const element = (id) => document.getElementById(id);
export const make = (tag, facts = {}, ...children) => {
  const made = Object.assign(document.createElement(tag), facts);
  made.append(...children);
  return made;
};

export const size = (bytes) => (bytes < 1000 ? `${bytes} bytes` : bytes < 1e6 ? `${(bytes / 1e3).toFixed(1)} kB` : `${(bytes / 1e6).toFixed(1)} MB`);
export const files = (count) => (count === 1 ? '1 file' : `${count} files`);
export const digits = (check) => `${check.slice(0, 3)} ${check.slice(3)}`;
export const percent = ({ movedBytes, totalBytes }) => (totalBytes > 0 ? Math.floor((movedBytes / totalBytes) * 100) : 0);

/** What a sender reads under the device, for each state of what it sent. */
const SENT = {
  greeting: () => 'Connecting',
  asking: () => 'Connecting',
  waiting: ({ check }) => (check ? `Waiting, ${digits(check)}` : 'Waiting'),
  moving: (guest) => `Sending, ${percent(guest)}%`,
  passed: () => 'Passed on',
  delivered: () => 'Sent',
  declined: () => 'Declined',
  failed: () => 'Not sent'
};
export const sentWords = (guest) => SENT[guest?.state ?? 'greeting'](guest);
export const share = (guest) => (guest?.state === 'delivered' ? 1 : percent(guest ?? { movedBytes: 0, totalBytes: 0 }) / 100);
/** Whether nothing more will change. */
export const isOver = (guest) => ['passed', 'delivered', 'declined', 'failed'].includes(guest?.state);

export function say(text) { element('news').textContent = text; }
