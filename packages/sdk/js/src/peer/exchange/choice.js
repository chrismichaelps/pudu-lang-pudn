// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

/**
 * The blocks that are missing and not asked for, grouped by how many connected sources hold them.
 *
 * Moving a block between groups takes the same time however many there are.
 */
export class Choice {
  #groups = [[]];
  #place;                           /* Where each block stands within its group, -1 when in none */
  #holders;
  #maps = new Map();

  constructor(count) {
    this.#place = new Int32Array(count).fill(-1);
    this.#holders = new Uint16Array(count);
    for (let index = 0; index < count; index++) this.put(index);
  }

  holders(index) { return this.#holders[index]; }

  /** Takes a block in, when it may be asked for. */
  put(index) {
    if (this.#place[index] >= 0) return;
    const group = this.#groups[this.#holders[index]] ??= [];
    this.#place[index] = group.length;
    group.push(index);
  }

  /** Leaves a block out, when it is here or asked for. */
  take(index) {
    const at = this.#place[index];
    if (at < 0) return;
    const group = this.#groups[this.#holders[index]];
    const last = group.pop();
    if (last !== index) {
      group[at] = last;
      this.#place[last] = at;
    }
    this.#place[index] = -1;
  }

  #count(index, by) {
    const isIn = this.#place[index] >= 0;
    if (isIn) this.take(index);
    this.#holders[index] += by;
    if (isIn) this.put(index);
  }

  /** Says what a source holds now. It replaces what the source was counted for before. */
  counts(source, has) {
    const before = this.#maps.get(source);
    const map = new Uint8Array(this.#holders.length);
    for (let index = 0; index < map.length; index++) {
      map[index] = has(index) ? 1 : 0;
      const by = map[index] - (before?.[index] ?? 0);
      if (by !== 0) this.#count(index, by);
    }
    this.#maps.set(source, map);
  }

  /** The source is gone. */
  forgets(source) {
    this.counts(source, () => false);
    this.#maps.delete(source);
  }

  /**
   * The block of `has` that the fewest hold, or -1. Among equals the search begins at `chance`, from 0
   * up to 1, so sources asked at the same time are not asked for the same things.
   */
  rarest(has, chance) {
    for (const group of this.#groups) {
      if (!group || group.length === 0) continue;
      const from = Math.floor(chance * group.length);
      for (let step = 0; step < group.length; step++) {
        const index = group[(from + step) % group.length];
        if (has(index)) return index;
      }
    }
    return -1;
  }
}
