// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { Blocks } from './blocks.js';
import { Files } from './files.js';
import { Flow } from './flow.js';
import { Overview } from './overview.js';
import { Peers } from './peers.js';
import { Profiler } from './profiler.js';

/* In the order of the tabs. */
const VIEWS = {
  flow: { title: 'Live', make: () => new Flow() },
  overview: { title: 'Overview', make: () => new Overview() },
  peers: { title: 'Peers', make: () => new Peers() },
  blocks: { title: 'Blocks', make: () => new Blocks() },
  files: { title: 'Files', make: () => new Files() },
  profiler: { title: 'Profiler', make: () => new Profiler() }
};

export const viewKinds = Object.keys(VIEWS);
export const titleOf = (kind) => VIEWS[kind].title;

/**
 * Make a view. All kinds have an `element` and `show(work, now)`, called a few times a second. Those that
 * move also have `frame(work, now)`, called for every picture on the screen.
 */
export const createView = (kind) => VIEWS[kind].make();
