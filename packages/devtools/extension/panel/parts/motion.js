// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

const calm = matchMedia('(prefers-reduced-motion: reduce)');

/* Reports come in batches. Pictures show the moment just before the last batch, so every block
 * moves at the time it really did and not when its batch arrived. */
export const BEHIND_MS = 400;

/** Whether the reader wants things to move. */
export const mayMove = () => !calm.matches;

/** Calls `draw` for each picture the screen shows. Hidden panels draw nothing. */
export function animate(draw) {
  const turn = () => {
    requestAnimationFrame(turn);
    if (mayMove()) draw();
  };
  requestAnimationFrame(turn);
}
