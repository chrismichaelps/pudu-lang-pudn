// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { el } from './dom.js';

/** Names the colours of a picture. Entries are pairs of a class and its meaning. */
export const legend = (...entries) => el('ul', { className: 'legend' }, ...entries.map(([mark, text]) => el('li', {}, el('i', { className: mark }), text)));
