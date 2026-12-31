/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright (C) 2026 Chris M. Perez Santiago */

/* The files of an item: how much each is wanted, and a list to choose them in. */

import { call, reasonOf } from './bridge.js';
import { baseName, bytes } from './format.js';
import { iconButton, make, menuFrom, say } from './pieces.js';

const AT_ONCE = 200;
export const PRIORITIES = [
  { name: 'high', label: 'Download first', icon: 'high' },
  { name: 'normal', label: 'Normal', icon: 'normal' },
  { name: 'low', label: 'Download last', icon: 'low' },
  { name: 'skip', label: 'Do not download', icon: 'close' },
];

async function rank(id, priority, indexes, files) {
  const left = files.filter((file) => file.selected && !indexes.includes(file.index));
  if (priority === 'skip' && left.length === 0) {
    say('Keep at least one file, or remove the item.');
    return false;
  }
  try {
    await call('rank', { id, priority, indexes });
    return true;
  } catch (problem) {
    say(reasonOf(problem), true);
    return false;
  }
}

/* A button that shows how much a file is wanted, and changes it */
export function priorityButton(id, file, files, changed = () => {}) {
  const now = PRIORITIES.find(({ name }) => name === file.priority) ?? PRIORITIES[1];
  const button = iconButton(now.icon, `${now.label}: ${baseName(file.path)}`);
  button.setAttribute('aria-haspopup', 'menu');
  button.addEventListener('click', () => menuFrom(button, PRIORITIES.map((each) => ({
    label: each.label,
    checked: each === now,
    run: async () => { if (await rank(id, each.name, [file.index], files)) changed(); },
  }))));
  return button;
}

/* Fills `root` with every file and a box to choose each. A line stays as it is until its file is different. */
export function fileChooser(root, changed) {
  const lines = new Map();
  let count = AT_ONCE;
  let state = { item: null, files: [] };

  const sum = make('p', 'hint');
  const all = make('button', 'pill small', 'Choose all');
  const list = make('ul', 'files plain');
  const more = make('button', 'rest', '');
  const head = make('div', 'pair spread');
  all.type = more.type = 'button';
  head.append(sum, all);
  root.replaceChildren(head, list, more);

  const turn = async (file, on) => {
    await rank(state.item.id, on ? 'normal' : 'skip', [file.index], state.files);
    changed();
  };
  all.addEventListener('click', async () => {
    const missing = state.files.filter((file) => !file.selected).map((file) => file.index);
    if (missing.length > 0 && await rank(state.item.id, 'normal', missing, state.files)) changed();
  });
  more.addEventListener('click', () => {
    count += AT_ONCE;
    paint();
  });

  function build(file) {
    const line = make('li', file.selected ? 'file' : 'file off');
    const label = make('label', 'label');
    const box = make('input', 'box');
    box.type = 'checkbox';
    box.hidden = !state.item.downloaded;
    box.checked = file.selected;
    box.addEventListener('change', () => turn(file, box.checked));
    const name = make('span', 'label', file.path);
    name.title = file.path;
    label.append(box, name);
    const done = file.length > 0 ? Math.floor((file.doneBytes / file.length) * 100) : 100;
    line.append(label, make('span', 'size', done > 0 && done < 100 ? `${done}% of ${bytes(file.length)}` : bytes(file.length)));
    /* What is here, or was always here, has nothing left to come first */
    if (state.item.downloaded && file.doneBytes < file.length) line.append(priorityButton(state.item.id, file, state.files, changed));
    return line;
  }

  function paint() {
    const { files, item } = state;
    const wanted = files.slice(0, count).map((file) => {
      const seen = JSON.stringify([item.id, item.downloaded, file, files.length]);
      if (lines.get(file.index)?.seen !== seen) lines.set(file.index, { seen, root: build(file) });
      return lines.get(file.index).root;
    });
    const present = [...list.children];
    if (present.length !== wanted.length || present.some((line, at) => line !== wanted[at])) list.replaceChildren(...wanted);
    const chosen = files.filter((file) => file.selected);
    sum.textContent = `${chosen.length} of ${files.length} files, ${bytes(chosen.reduce((total, file) => total + file.length, 0))}`;
    all.hidden = chosen.length === files.length;
    more.hidden = files.length <= count;
    more.textContent = `Show more of ${files.length} files`;
  }

  return (item, files) => {
    if (state.item?.id !== item.id) {
      lines.clear();
      count = AT_ONCE;
    }
    state = { item, files };
    paint();
  };
}
