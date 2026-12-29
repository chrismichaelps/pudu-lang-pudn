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
  const inked = "(() => { const c = document.querySelector('canvas'); return c.getContext('2d').getImageData(0, 0, c.width, c.height).data.reduce((sum, v) => (sum * 31 + v) % 1000003, 0); })()";
  const first = await panel.run(inked);
  await until(async () => await panel.run(inked) !== first, 3000);
  await until(() => page.run("document.title === 'Done'"));
  await until(async () => /Complete/.test(await textOf(panel)));
  assert.match(await choose(panel, 'overview'), /False blocks refused\s+1\b/);
  const peers = await choose(panel, 'peers');
  assert.match(peers, /Refused[^\n]*a peer sent a false block/);
  assert.equal(peers.match(/Connected/g).length, 2);
  await picture(tools, 'peers');
  await choose(panel, 'blocks');
  await until(async () => /92 of 92 blocks are here/.test(await textOf(panel)));
  await picture(tools, 'blocks');
  assert.match(await choose(panel, 'files'), /film\.bin\s+6\.0 MB\s+100%/);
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
    HTMLAnchorElement.prototype.click = () => {}; document.getElementById('save').click();
    while (!blob) await new Promise((resolve) => setTimeout(resolve, 20));
    return blob.text();
  })()`);
  await panel.run(`(() => {
    const files = new DataTransfer(); files.items.add(new File([${JSON.stringify(saved)}], 'r.json'));
    const input = document.getElementById('file'); input.click = () => {}; document.getElementById('open').click(); input.files = files.files; input.dispatchEvent(new Event('change'));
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
  await page.say('Page.bringToFront');
  await choose(panel, 'peers');
  await until(async () => /Peer 1\s+Connected[^\n]*3\.1 MB/.test(await textOf(panel)));
  await picture(tools, 'share');
});

test('a thousand objects, a million blocks and a thousand answers a second stay smooth', { skip }, async () => {
  const page = await browser.open(`${world.site}/many.html`);
  const { tools, panel } = await browser.openPanel(page);
  await until(async () => /1,001 objects/.test(await textOf(panel)));
  assert.ok(await panel.run("document.querySelectorAll('#works tbody tr').length") < 100, 'only rows in view exist');
  await panel.run("(() => { const find = document.getElementById('find'); find.value = 'the large'; find.dispatchEvent(new Event('input')); })()");
  await until(() => panel.run("document.querySelectorAll('#works tbody tr:not(.space)').length === 1"));
  await panel.run("document.querySelector('#works tbody tr:not(.space)').click()");
  for (const kind of ['flow', 'peers', 'blocks', 'files', 'profiler']) {
    await choose(panel, kind);
    const { frames, late } = await panel.run(`(async () => {
      const times = []; let last;
      await new Promise((resolve) => { const turn = (now) => { if (last) times.push(now - last); last = now; if (times.length < 90) requestAnimationFrame(turn); else resolve(); }; requestAnimationFrame(turn); });
      times.sort((a, b) => a - b); return { frames: times[45], late: times[85] };
    })()`);
    console.log(`${kind}: half of the pictures within ${frames.toFixed(1)} ms, 95% within ${late.toFixed(1)} ms`);
    await picture(tools, `many-${kind}`);
    assert.ok(frames < 34, `${kind} draws at least 30 pictures a second, one took ${frames} ms`);
  }
});

test('nothing is saved against the policy, and nothing moves for a reader who wants no motion', { skip }, async () => {
  const page = await browser.open(`${world.site}/many.html`);
  const { panel } = await browser.openPanel(page);
  await panel.say('Emulation.setEmulatedMedia', { features: [{ name: 'prefers-reduced-motion', value: 'reduce' }] });
  await until(async () => /1,001 objects/.test(await textOf(panel)));
  const buttons = "['save', 'save-redacted'].map((id) => document.getElementById(id).hidden).join()";
  assert.equal(await panel.run(buttons), 'false,false');
  assert.equal(await panel.run(`(async () => {
    const make = URL.createObjectURL; let saved = 0;
    URL.createObjectURL = (blob) => { saved += 1; return make(blob); };
    chrome.storage.managed.get = async () => { throw new Error('unreadable'); };
    document.getElementById('save').click();
    await new Promise((resolve) => setTimeout(resolve, 500));
    return saved;
  })()`), 0, 'a policy that cannot be read lets nothing be saved');
  assert.equal(await panel.run(buttons), 'true,true');
  const drawn = await panel.run(`(async () => {
    const context = document.querySelector('canvas').getContext('2d');
    const clear = context.clearRect; let count = 0;
    context.clearRect = (...box) => { count += 1; clear.apply(context, box); };
    await new Promise((resolve) => setTimeout(resolve, 2000));
    return count;
  })()`);
  assert.ok(drawn > 2 && drawn < 12, `${drawn} pictures in two seconds`);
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
  await until(async () => /\/plain\.html\s+r\s+30 B\s+67%\s+Partly kept/.test(await textOf(panel)));
  await until(async () => /All of this page is PUDN: its one file is an object, checked block by block\./.test(await textOf(panel)));
  assert.match(await choose(panel, 'overview'), /pudn:obj:v1:sha256-v1:r/);
  assert.match(await choose(panel, 'peers'), /this browser\s+Kept copy/);
});

test('a site whose worker tells of each block, played again for who came late', { skip }, async () => {
  const page = await browser.open(`${world.site}/told.html`);
  await until(() => page.run('Boolean(navigator.serviceWorker.controller)'));
  const { tools, panel } = await browser.openPanel(page);
  await until(async () => /\/told\.html\s+r\s+4\.0 kB\s+75%/.test(await textOf(panel)));
  await until(async () => /\/told\.html\s+r\s+4\.0 kB\s+100%/.test(await textOf(panel)), 6000);
  await until(async () => /Replay of what happened in [^]*slower/.test(await textOf(panel)), 6000);
  await until(async () => /1 of the 2 files of this page are PUDN objects\. Not from an object: \/link\.html\./.test(await textOf(panel)));
  await picture(tools, 'replay');
  await until(async () => /All of this happened in/.test(await textOf(panel)), 9000);
  await panel.run("[...document.querySelectorAll('.replay button')][0].click()");
  await until(async () => /Replay of what happened/.test(await textOf(panel)));
  const peers = await choose(panel, 'peers');
  assert.match(peers, /this browser[^\n]*1\.0 kB/);
  assert.match(peers, /127\.0\.0\.1[^\n]*3\.0 kB/);
});

test('the object that moves is shown until the reader picks one', { skip }, async () => {
  const page = await browser.open(`${world.site}/plain.html`);
  await page.run(`(() => {
    const inspector = globalThis[Symbol.for('pudn.inspector')];
    window.reports = Array.from({ length: 30 }, (_, at) => {
      const report = inspector.begin('site', { root: 'root' + at, name: 'file ' + at });
      report('source', { source: 1, kind: 'web', address: 'x' });
      report('ready', { name: 'file ' + at, size: 4000 + at, signed: null, held: [], files: [], blocks: [2000, 2000 + at] });
      return report;
    });
    window.bring = (at, index) => reports[at]('answer', { source: 1, index, bytes: 2000, checking: 0, result: 'kept' });
  })()`);
  const { panel } = await browser.openPanel(page);
  const shown = (name) => until(() => panel.run(`(() => {
    const row = document.querySelector('#works tr[aria-selected="true"]'); const list = document.querySelector('#works').getBoundingClientRect(); const { top, bottom } = row?.getBoundingClientRect() ?? {};
    return row?.cells[0].textContent === '${name}' && top >= list.top && bottom <= list.bottom + 1;
  })()`));
  await until(() => panel.run("[...document.querySelectorAll('#works tbody tr:not(.space)')].length === 30"));
  assert.ok(await panel.run("[...document.querySelectorAll('#works tbody tr:not(.space)')].every((row) => Math.abs(row.getBoundingClientRect().height - 27) <= 1)"), 'rows are of one height, whatever their state');
  await shown('file 29'); /* Nothing moves, so the largest */
  assert.ok(await panel.run("Math.abs(document.querySelector('#works th').getBoundingClientRect().top - document.querySelector('#works').getBoundingClientRect().top) <= 1"), 'the head of the list stays in view');
  await page.run('bring(17, 0)');
  await shown('file 17');
  await panel.run("[...document.querySelectorAll('#works tbody tr')].find((row) => row.cells[0].textContent === 'file 3').click()");
  await page.run('bring(20, 0)');
  await new Promise((resolve) => setTimeout(resolve, 800));
  await panel.run("document.querySelector('#works').scrollTop = 0");
  await shown('file 3');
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
  const found = await worker.run("chrome.tabs.query({ active: true, lastFocusedWindow: true }).then(([tab]) => chrome.tabs.sendMessage(tab.id, { ask: 'look' }, { frameId: 0 }))");
  assert.equal(found.links, 1);
  assert.equal(found.programs, false);
  const popup = await browser.open(`chrome-extension://${browser.extensionId}/popup/index.html`);
  await until(() => popup.run("!['Looking at this page', undefined].includes(document.querySelector('h1')?.textContent)"));
});

test('the toolbar opens the live view of a page in a window of its own', { skip }, async () => {
  const page = await browser.open(`${world.site}/download.html`);
  await until(() => page.run("document.title === 'Done'")); /* The newest tab that uses PUDN is now this one */
  const worker = await browser.attach((await browser.targets()).find(({ type, url }) => type === 'service_worker' && url.includes(browser.extensionId)).targetId);
  const id = await worker.run(`chrome.tabs.query({}).then((tabs) => Promise.all(tabs.map(async ({ id }) => {
    const found = await chrome.tabs.sendMessage(id, { ask: 'look' }, { frameId: 0 }).catch(() => null);
    return found?.programs ? id : 0;
  }))).then((ids) => Math.max(...ids))`);
  /* The popup works on the tab in front, so it is told which one that is */
  const popup = await browser.open('about:blank');
  await popup.say('Page.enable');
  await popup.say('Page.addScriptToEvaluateOnNewDocument', { source: `if (globalThis.chrome?.tabs) chrome.tabs.query = async () => [{ id: ${id} }]; globalThis.close = () => {};` });
  await popup.say('Page.navigate', { url: `chrome-extension://${browser.extensionId}/popup/index.html` });
  await until(() => popup.run("document.querySelector('#watch')?.hidden === false"));
  if (pictures) writeFileSync(join(pictures, 'popup.png'), await popup.shoot());
  const panels = async () => (await browser.targets()).filter(({ type, url }) => type === 'page' && url.endsWith(`/panel/index.html?tab=${id}`));
  const [target] = await until(async () => { const open = await panels(); return open.length > 0 && open; });
  const panel = await browser.attach(target.targetId);
  await until(async () => /film\.bin[^]*Complete/.test(await textOf(panel)));
  await picture(panel, 'window');
  assert.match(await choose(panel, 'overview'), /False blocks refused\s+1\b/);
  await popup.run("document.querySelector('#watch').click()");
  await new Promise((resolve) => setTimeout(resolve, 500));
  assert.equal((await panels()).length, 1, 'one click opens it, and another brings the same window forward');
  await page.say('Page.navigate', { url: `${world.site}/plain.html` });
  await until(async () => /No PUDN activity on this page/.test(await textOf(panel)));
  await browser.ask('Target.closeTarget', { targetId: page.targetId });
  await until(async () => /The page is not followed yet/.test(await textOf(panel)));
});

/* The browser's own tools say this when a page leaves while they ask it something. */
const LEFT = /uniqueContextId not found/;
test('an app shows the same panel in its own window, and saves and opens for it', { skip }, async () => {
  const page = await browser.open(`${world.site}/app.html`);
  const inside = (code) => page.run(`(() => { const { document } = frames[0]; ${code} })()`);
  const text = () => inside('return document.body?.innerText ?? ""');
  await until(async () => /Downloading/.test(await text()));
  assert.match(await inside("return document.querySelector('#works tr[aria-selected=true]').innerText"), /object 2/);
  assert.equal(await inside('return document.documentElement.dataset.place'), 'app');
  await inside("document.getElementById('tab-overview').click()");
  assert.match(await text(), /Downloaded by an app[\s\S]*1 of 2/);
  await inside("document.getElementById('tab-profiler').click()");
  await until(async () => /10\.0\.0\.7/.test(await text()));
  await inside("document.getElementById('save-redacted').click()");
  await until(() => page.run('Boolean(window.saved)'));
  assert.doesNotMatch(await page.run('saved'), /10\.0\.0\.7|film|root/);
  await inside("document.getElementById('open').click()");
  await until(async () => /Object 1/.test(await text()));
  await inside("document.getElementById('live').click()");
  await until(async () => /object 2/.test(await text()));
  await page.run("frames[0].dispatchEvent(new KeyboardEvent('keydown', { key: 'Escape' }))");
  assert.ok(await page.run('window.left'));
});

test('the desktop app opens the panel on the object of a row, from its menu, and closes it again', { skip }, async () => {
  const page = await browser.open(`${world.site}/desktop/index.html`);
  await until(() => page.run("document.querySelectorAll('.row').length === 2"));
  const isOpen = () => page.run("!document.getElementById('tools').hidden");
  const chosen = () => page.run("frames[0]?.document.querySelector('#works tr[aria-selected=true]')?.innerText ?? ''");
  await page.run("[...document.querySelectorAll('.row')].find((row) => row.innerText.includes('object 2')).querySelector('[aria-label=More]').click()");
  await page.run("[...document.querySelectorAll('.menu button, .menu [role=menuitem]')].find((entry) => entry.innerText.includes('Watch blocks')).click()");
  assert.ok(await isOpen());
  await until(async () => /object 2/.test(await chosen()));
  assert.ok(await page.run("document.getElementById('library').inert && !document.getElementById('go-back').disabled"));
  await page.run("frames[0].dispatchEvent(new KeyboardEvent('keydown', { key: 'Escape' }))");
  assert.ok(!await isOpen() && await page.run("frames.length === 0 && !document.getElementById('library').inert"));
  await page.run("heard.menu({ payload: 'tools' })");
  await until(async () => /object 1|object 2/.test(await chosen()));
  await page.run("document.getElementById('go-back').click()");
  assert.ok(!await isOpen());
});

test('nothing failed quietly', { skip }, () => assert.deepEqual(browser.problems.filter((text) => !LEFT.test(text)), []));
