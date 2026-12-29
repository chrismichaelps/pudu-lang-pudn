// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { Page } from './page.js';
import { Recording } from './recording.js';

const FEEDS = { page: (way) => new Page(way), recording: (text) => new Recording(text) };

/** Make a feed of reports. All kinds have `follow(onBatch, onMissing)`, `snapshot()` and `stop()`. */
export const createFeed = (kind, source) => FEEDS[kind](source);
