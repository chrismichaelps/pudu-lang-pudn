// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

const MAX_WEB_BYTES = 255;

/** An http or https address where a server keeps the object's files, or null. */
export function webAddress(text) {
  if (text.length > MAX_WEB_BYTES || !/^https?:\/\//.test(text) || !URL.canParse(text)) return null;
  const url = new URL(text);
  return url.username || url.password || url.hash || url.href.length > MAX_WEB_BYTES ? null : url.href;
}
