/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright (C) 2026 Chris M. Perez Santiago */

/* Which rows of a long list are near what can be seen. No page, no calls: every function here is pure. */

/*
 * Rows stand in lines of `columns`. A line is `height` tall, or more by what `extras` says for its
 * number. Gives the rows from `from` up to `to`, and the room that the others take before and after.
 */
export function span({ count, columns, height, gap, extras, top, view, over }) {
  const lines = Math.ceil(count / columns);
  const from = top - over;
  const to = top + view + over;
  let first = 0;
  let last = 0;
  let before = 0;
  let after = 0;
  let at = 0;
  for (let line = 0; line < lines; line += 1) {
    const end = at + height + gap + (extras.get(line) ?? 0);
    if (end <= from && line < lines - 1) {
      first = line + 1;
      last = line + 1;
      before = end;
    } else if (at < to || line === first) {
      last = line + 1;
    } else {
      after += end - at;
    }
    at = end;
  }
  return { from: first * columns, to: Math.min(count, last * columns), before, after };
}
