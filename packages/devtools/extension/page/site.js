// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
/*
 * Some sites publish their pages and files as objects, and a service worker opens them from checked
 * blocks. No package runs in such a page, so this finds the objects in what the worker has kept.
 */
(() => {
  const inspector = globalThis[Symbol.for('pudn.inspector')];
  const KEPT = 1;
  const SITE = 2;
  const MAX_FILES = 64;
  const seen = new Map();
  let looking = false;

  const packOf = (path) => `/pages${path.endsWith('/') ? `${path}index` : path}.pack`;

  function tell(path, { blocks, totalSize, merkleRoot, publisherKey }, held) {
    if (seen.has(path)) return;
    const report = inspector.begin('site', { root: merkleRoot, name: path });
    seen.set(path, { report, blocks });
    report('source', { source: KEPT, kind: 'kept', address: 'this browser' });
    report('source', { source: SITE, kind: 'web', address: location.origin });
    report('ready', {
      name: path, size: totalSize, signed: publisherKey ?? null, held, blocks: blocks.map(({ length }) => length),
      files: [{ path, offset: 0, length: totalSize }]
    });
    for (const source of [KEPT, SITE]) report('connect', { source, others: 0, has: source === KEPT ? held.length : blocks.length });
  }

  async function heldIn(store, blocks, carried = new Set()) {
    const found = await Promise.all(blocks.map(async ({ index, digestHex }) => carried.has(index) || Boolean(await store.match(`/blocks/${digestHex}`))));
    return blocks.filter((_, at) => found[at]).map(({ index }) => index);
  }

  async function lookAtPage(store, edition) {
    /* Sites published earlier keep their pages beside the blocks */
    const address = packOf(location.pathname);
    const pack = await edition?.match(address) ?? await store.match(address);
    if (!pack) return;
    const [first, second] = (await pack.text()).split('\n', 2);
    const object = JSON.parse(first);
    tell(location.pathname, object, await heldIn(store, object.blocks, new Set(JSON.parse(second))));
  }

  async function lookAtFiles(store) {
    const addresses = performance.getEntriesByType('resource').map(({ name }) => new URL(name)).filter(({ origin }) => origin === location.origin);
    for (const { pathname, search } of addresses.slice(0, MAX_FILES)) {
      if (seen.has(pathname)) continue;
      const described = await store.match(`/pages${pathname}.pudn${search}`);
      if (!described) continue;
      const object = await described.json();
      tell(pathname, object, await heldIn(store, object.blocks));
    }
  }

  async function look() {
    if (looking || !globalThis.caches) return;
    looking = true;
    try {
      const names = await caches.keys();
      const storeName = names.find((name) => name.startsWith('pudn-pages-'));
      if (!storeName) return;
      const editionName = names.find((name) => name.startsWith('pudn-edition-'));
      const store = await caches.open(storeName);
      await lookAtPage(store, editionName && await caches.open(editionName));
      await lookAtFiles(store);
    } catch {
      /* A site may keep something else under these names */
    } finally {
      looking = false;
    }
  }

  /* A film is told about block by block while it plays. */
  navigator.serviceWorker?.addEventListener('message', ({ data }) => {
    const object = seen.get(data?.film);
    const block = object?.blocks[data.index];
    if (block) object.report('answer', { source: data.kept ? KEPT : SITE, index: data.index, bytes: block.length, checking: 0, result: 'kept' });
  });

  /* The panel asks for a look by this event while it is open. */
  document.addEventListener('pudn-look', () => void look());
})();
