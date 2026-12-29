// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
/*
 * Tells the toolbar whether this page uses PUDN. It runs beside the page and not in it, looks at
 * names only, and sends nothing outside the browser.
 */
(() => {
  const LOOK_AGAIN_MS = 2500;
  const found = { programs: false, site: false, links: 0 };

  const SIGNS = {
    links: () => document.querySelectorAll('a[href^="pudn:"]').length,
    site: async () => Boolean(globalThis.caches) && (await caches.keys()).some((name) => name.startsWith('pudn-pages-')),
    programs: () => found.programs
  };

  async function look() {
    for (const [sign, read] of Object.entries(SIGNS)) {
      try {
        found[sign] = await read();
      } catch {
        found[sign] = false; /* Some pages may not look into their own store */
      }
    }
    return found;
  }

  const tell = async () => {
    const { programs, site, links } = await look();
    if (programs || site || links > 0) chrome.runtime.sendMessage({ uses: true }).catch(() => {});
  };

  document.addEventListener('pudn-activity', () => {
    found.programs = true;
    void tell();
  });
  addEventListener('load', () => {
    void tell();
    setTimeout(tell, LOOK_AGAIN_MS);
  });
  chrome.runtime.onMessage.addListener((message, _sender, answer) => {
    if (message !== 'look') return false;
    look().then(answer);
    return true;
  });
})();
