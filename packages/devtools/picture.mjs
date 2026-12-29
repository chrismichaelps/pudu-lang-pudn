// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// Takes the picture the website shows of these tools: a real download from five sources that two
// other pages take from in turn. Only the names of the computers are made up; all of them are this one.
//
//   node picture.mjs out.png [flow|blocks|peers|profiler] [dark]
import { randomBytes } from 'node:crypto';
import { writeFileSync } from 'node:fs';
import { createDescriptor, formatLink } from '../sdk/js/src/format/index.js';
import { browse, sleep, until } from './test/support/browser.mjs';
import { makeWorld } from './test/support/world.mjs';

const [out = 'devtools.png', kind = 'flow', theme = 'light'] = process.argv.slice(2);
const film = randomBytes(150_000_000);
const FILM = 'Night Harbour.mp4';
const PORT = 80;
const world = await makeWorld(1_000_000);
const created = await createDescriptor([{ path: FILM, blob: new Blob([film]) }], { blockSize: 262144 });
const stored = (path) => ({ [`/${encodeURIComponent(FILM)}`]: film, [`/${encodeURIComponent(FILM)}.pudn`]: Buffer.from(created.text) })[path];

const HOSTS = { 'films.example': 60, 'mirror.lisbon.example': 95, 'mirror.osaka.example': 140, 'archive.example': 210, 'cdn.quito.example': 170 };
const rules = [];
for (const [host, wait] of Object.entries(HOSTS)) rules.push(`MAP ${host}:${PORT} 127.0.0.1:${await world.listen(world.serveFiles(stored, { wait }))}`);
rules.push(`MAP relay.example:${PORT} ${world.relay}`);
const sources = Object.keys(HOSTS).map((host) => `http://${host}/${encodeURIComponent(FILM)}`);
const link = (hints) => formatLink({ merkleRoot: created.descriptor.merkleRoot, meta: null, name: FILM, peers: [], relays: [], sources: [], ...hints });
const pageOf = (script) => `<!DOCTYPE html><title>Film</title><link rel="icon" href="data:,"><script type="module">import { openLink } from '/sdk/src/peer/index.js'; ${script}</script>`;
const relay = `ws://relay.example:${PORT}/`;
world.pages['/film.html'] = pageOf(`const object = await openLink(${JSON.stringify(link({ sources: sources.slice(0, 4) }))}); const all = object.download(); await object.share(['${relay}']); document.title = 'Shared'; await all;`);
world.pages['/taker.html'] = pageOf(`const object = await openLink(${JSON.stringify(link({}))}, { relays: ['${relay}'] }); await object.download();`);

const browser = await browse(world.folder, { more: [`--host-resolver-rules=${rules.join(',')}`, '--force-device-scale-factor=2'] });
try {
  const page = await browser.open(`${world.site}/film.html`);
  const { tools, panel } = await browser.openPanel(page);
  await tools.run("import('./ui/legacy/legacy.js').then(({ DockController }) => DockController.DockController.instance().setDockSide('undocked'))");
  await tools.say('Emulation.setDeviceMetricsOverride', { width: 1040, height: 780, deviceScaleFactor: 2, mobile: false });
  await until(() => page.run("document.title === 'Shared'"));
  for (let taker = 0; taker < 2; taker++) await browser.open(`${world.site}/taker.html`);
  await panel.run(`document.documentElement.dataset.theme = '${theme}'; document.getElementById('tab-${kind}').click()`);
  await sleep(Number(process.env.WAIT ?? 4000));
  writeFileSync(out, await tools.shoot());
  console.log((await panel.run('document.body.innerText')).split('\n').slice(0, 12).join(' | '), browser.problems);
} finally {
  await browser.close();
  await world.close();
}
