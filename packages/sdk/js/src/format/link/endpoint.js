// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

/** `host:port` or `[ipv6]:port` in its plain form, or null. */
export function endpoint(text) {
  const match = /^(\[[0-9a-fA-F:.]+\]|[^\s:/?#&\[\]%]+):(\d{1,5})$/.exec(text);
  const port = match ? Number(match[2]) : 0;
  return match && port > 0 && port < 65536 ? `${match[1]}:${port}` : null;
}
