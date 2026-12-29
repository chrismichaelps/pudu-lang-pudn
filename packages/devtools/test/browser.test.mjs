// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// The extension in a real browser, opened as a person opens it.
import assert from 'node:assert/strict';
import { writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { after, before, test } from 'node:test';
import { browse, chrome, until } from './support/browser.mjs';
import { makeWorld } from './support/world.mjs';

const pictures = process.env.PICTURES;
const skip = chrome ? false : 'no browser of this kind here';
let world;
let browser;

before(async () => {
  if (skip) return;
  world = await makeWorld();
  browser = await browse(world.folder);
});
after(async () => {
  await browser?.close();
  await world?.close();
});

const choose = (panel, kind) => panel.run(`document.getElementById('tab-${kind}').click(); document.getElementById('view').innerText`);
const picture = async (tools, name) => pictures && writeFileSync(join(pictures, `${name}.png`), await tools.shoot());
const textOf = (panel) => panel.run('document.body.innerText');

test('a download from an honest, a slow and a lying server', { skip }, async () => {
  const page = await browser.open(`${world.site}/download.html`);
  const { tools, panel } = await browser.openPanel(page);
  await until(async () => /Downloading|Complete/.test(await textOf(panel)));
  await picture(tools, 'live');
  await until(() => page.run("document.title === 'Done'"));
  await until(async () => /Complete/.test(await textOf(panel)));
  assert.match(await choose(panel, 'overview'), /False blocks refused\s+1\b/);
  const peers = await choose(panel, 'peers');
  assert.match(peers, /Refused[^\n]*a peer sent a false block/);
  assert.equal(peers.match(/Connected/g).length, 2);
  await picture(tools, 'peers');
  assert.match(await choose(panel, 'blocks'), /92 of 92 blocks are here/);
  await picture(tools, 'blocks');
  assert.match(await choose(panel, 'files'), /film\.bin\s+6\.0 MB\s+100%/);
  await choose(panel, 'speed');
  await picture(tools, 'speed');
  assert.match(await choose(panel, 'profiler'), /Slowest answers[^]*Kept/);

  const box = await panel.run("(() => { const { x, y, width } = document.querySelector('.profiler canvas').getBoundingClientRect(); return { x, y, width }; })()");
  const wheel = `document.querySelector('.profiler canvas').dispatchEvent(new WheelEvent('wheel', { deltaY: -200, clientX: ${box.x + 260}, clientY: ${box.y + 60}, bubbles: true, cancelable: true }))`;
  const answers = () => panel.run("Number(document.querySelector('.figures dd').textContent)");
  const all = await answers();
  await panel.run(wheel);
  assert.ok(await answers() < all, 'a closer look holds fewer answers');
  await panel.run("[...document.querySelectorAll('.tools button')].find((b) => b.textContent === 'Show all').click()");
  assert.equal(await answers(), all);
  await picture(tools, 'profiler');

  const saved = await panel.run(`(async () => {
    let blob; const make = URL.createObjectURL; URL.createObjectURL = (b) => { blob = b; return make(new Blob([])); };
    HTMLAnchorElement.prototype.click = () => {}; document.getElementById('save').click(); return blob.text();
  })()`);
  await panel.run(`(() => {
    const files = new DataTransfer(); files.items.add(new File([${JSON.stringify(saved)}], 'r.json'));
    const input = document.getElementById('file'); input.files = files.files; input.dispatchEvent(new Event('change'));
  })()`);
  await until(() => panel.run("!document.getElementById('live').hidden && document.body.innerText.includes('Complete')"));
  assert.equal(await answers(), all, 'a recording shows what was seen');
  await panel.run("document.getElementById('live').click()");
  await until(async () => /Complete/.test(await textOf(panel)));

  await panel.run("document.documentElement.dataset.theme = 'dark'");
  await picture(tools, 'dark');
  await page.say('Page.navigate', { url: `${world.site}/plain.html` });
  await until(async () => /No PUDN activity on this page/.test(await textOf(panel)));
});

test('a page that shares, and who takes from it', { skip }, async () => {
  const page = await browser.open(`${world.site}/share.html`);
  await until(() => page.run("document.title === 'Shared'"));
  const { tools, panel } = await browser.openPanel(page);
  await until(async () => /Sharing/.test(await textOf(panel)));
  const link = await page.run('window.host.link');
  const taker = await browser.open(`${world.site}/plain.html`);
  await taker.run(`import('/sdk/src/peer/index.js').then(async ({ openLink }) => { await (await openLink(${JSON.stringify(link)})).download(); })`);
  await choose(panel, 'peers');
  await until(async () => /Peer 1\s+Connected[^\n]*3\.1 MB/.test(await textOf(panel)));
  await picture(tools, 'share');
});

test('a site that keeps its pages as objects', { skip }, async () => {
  const page = await browser.open(`${world.site}/plain.html`);
  await page.run(`(async () => {
    const store = await caches.open('pudn-pages-2'); const edition = await caches.open('pudn-edition-x');
    const blocks = ['a', 'b', 'c'].map((digestHex, index) => ({ index, digestHex, offset: index * 10, length: 10 }));
    await store.put('/blocks/a', new Response('x'));
    await edition.put('/pages/plain.html.pack', new Response(JSON.stringify({ blocks, totalSize: 30, merkleRoot: 'r' }) + '\\n[1]\\nrest'));
  })()`);
  const { panel } = await browser.openPanel(page);
  await until(async () => /\/plain\.html\s+30 B\s+67%\s+Partly kept/.test(await textOf(panel)));
  assert.match(await choose(panel, 'peers'), /this browser\s+Kept copy/);
});

test('the toolbar and its window say whether a page uses PUDN', { skip }, async () => {
  const worker = await browser.attach((await browser.targets()).find(({ type, url }) => type === 'service_worker' && url.includes(browser.extensionId)).targetId);
  const titleFor = async (path, wanted) => {
    const page = await browser.open(`${world.site}${path}`);
    await until(() => page.run("document.readyState === 'complete'"));
    await page.say('Page.bringToFront');
    return until(async () => {
      const title = await worker.run(`chrome.tabs.query({ active: true, lastFocusedWindow: true }).then(([tab]) => chrome.action.getTitle({ tabId: tab.id }))`);
      return title === wanted;
    });
  };
  await titleFor('/link.html', 'This page uses PUDN');
  const found = await worker.run("chrome.tabs.query({ active: true, lastFocusedWindow: true }).then(([tab]) => chrome.tabs.sendMessage(tab.id, 'look', { frameId: 0 }))");
  assert.equal(found.links, 1);
  assert.equal(found.programs, false);
  const popup = await browser.open(`chrome-extension://${browser.extensionId}/popup/index.html`);
  await until(() => popup.run("document.querySelector('h1').textContent !== 'Looking at this page'"));
});

test('nothing failed quietly', { skip }, () => assert.deepEqual(browser.problems, []));
