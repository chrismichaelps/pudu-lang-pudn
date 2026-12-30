// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

import { formatLink } from '../../format/link/format.js';
import { parseLink } from '../../format/link/parse.js';

/** Objects to give, offered at the relays only once somebody said yes, and until closed. */
export class Gifts {
  #share;
  #relays;
  #hosts = null;

  constructor(created, relays, share) {
    this.created = created;
    this.#relays = relays;
    this.#share = share;
  }

  async links() {
    this.#hosts ??= Promise.all(this.created.map((one) => this.#share(one, this.#relays)));
    const hosts = await this.#hosts.catch((error) => {
      this.#hosts = null;
      throw error;
    });
    return hosts.map(({ link }) => formatLink({ ...parseLink(link), relays: this.#relays.filter((relay) => !relay.includes('/')) }));
  }

  close() { this.#hosts?.then((hosts) => hosts.forEach((host) => host.close()), () => {}); }
}
