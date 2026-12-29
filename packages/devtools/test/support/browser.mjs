// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// A real browser with the extension, driven over its debugging pipe.
import { spawn } from 'node:child_process';
import { existsSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

export const chrome = [process.env.PUDN_BROWSER, '/Applications/Google Chrome.app/Contents/MacOS/Google Chrome', '/usr/bin/google-chrome', '/usr/bin/chromium']
  .find((path) => path && existsSync(path));
export const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));
const extension = join(dirname(fileURLToPath(import.meta.url)), '../../extension');

/** Ask until the answer is truthy. */
export async function until(ask, ms = 20000) {
  const end = Date.now() + ms;
  for (;;) {
    const answer = await ask();
    if (answer) return answer;
    if (Date.now() > end) throw new Error(`waited too long for ${ask}`);
    await sleep(100);
  }
}

export async function browse(folder, { more = [], isSeen = false } = {}) {
  const flags = [...(isSeen ? [] : ['--headless=new']), '--remote-debugging-pipe', '--enable-unsafe-extension-debugging', '--window-size=1280,860', '--no-first-run', '--mute-audio', ...more, `--user-data-dir=${join(folder, 'profile')}`, 'about:blank'];
  const [command, args] = process.platform === 'darwin' ? ['/usr/bin/arch', ['-arm64', '-x86_64', chrome, ...flags]] : [chrome, process.env.CI ? ['--no-sandbox', ...flags] : flags];
  const child = spawn(command, args, { stdio: ['ignore', 'ignore', 'ignore', 'pipe', 'pipe'] });
  const waiting = new Map();
  const problems = [];
  let last = 0;
  let held = '';
  child.stdio[4].setEncoding('utf8').on('data', (part) => {
    const messages = (held + part).split('\0');
    held = messages.pop();
    for (const text of messages) {
      const { id, result, error, method, params } = JSON.parse(text);
      if (method === 'Runtime.exceptionThrown') problems.push(params.exceptionDetails.exception?.description ?? params.exceptionDetails.text);
      if (method === 'Runtime.consoleAPICalled' && /^(error|warning)$/.test(params.type)) problems.push(params.args.map((a) => a.value ?? a.description).join(' '));
      if (!waiting.has(id)) continue;
      const { resolve, reject } = waiting.get(id);
      waiting.delete(id);
      if (error) reject(new Error(error.message));
      else resolve(result);
    }
  });
  const ask = (method, params = {}, sessionId = undefined) => new Promise((resolve, reject) => {
    waiting.set(++last, { resolve, reject });
    child.stdio[3].write(`${JSON.stringify({ id: last, method, params, sessionId })}\0`);
  });

  /** Watch one target: a page, the developer tools, or a frame in them. */
  async function attach(targetId) {
    const { sessionId } = await ask('Target.attachToTarget', { targetId, flatten: true });
    const say = (method, params) => ask(method, params, sessionId);
    await say('Runtime.enable');
    return {
      targetId, say,
      run: async (expression) => {
        const { result, exceptionDetails } = await say('Runtime.evaluate', { expression, returnByValue: true, awaitPromise: true, userGesture: true });
        if (exceptionDetails) throw new Error(exceptionDetails.exception?.description ?? exceptionDetails.text);
        return result.value;
      },
      shoot: async () => Buffer.from((await say('Page.captureScreenshot')).data, 'base64')
    };
  }

  /** Open the developer tools of a page as a person does, and give the panel in them. */
  async function openPanel(page) {
    const known = new Set((await ask('Target.getTargets', { filter: [{}] })).targetInfos.map(({ targetId }) => targetId));
    await ask('Target.openDevTools', { targetId: page.targetId });
    const fresh = async (type, part) => (await ask('Target.getTargets', { filter: [{}] })).targetInfos.find((t) => !known.has(t.targetId) && t.type === type && t.url.includes(part));
    const tools = await attach((await until(() => fresh('page', 'devtools://'))).targetId);
    await until(() => fresh('iframe', '/panel/devtools.html'));
    await until(() => tools.run(`import('./ui/legacy/legacy.js').then(async ({ InspectorView }) => {
      const view = InspectorView.InspectorView.instance();
      const id = view.tabbedPane.tabIds().find((each) => each.endsWith('PUDN'));
      if (id) await view.showPanel(id);
      return Boolean(id);
    })`));
    const panel = await attach((await until(() => fresh('iframe', '/panel/index.html'))).targetId);
    return { tools, panel };
  }

  const { id: extensionId } = await ask('Extensions.loadUnpacked', { path: extension });
  return {
    ask, attach, openPanel, problems, extensionId,
    targets: async () => (await ask('Target.getTargets', { filter: [{}] })).targetInfos,
    open: async (url) => attach((await ask('Target.createTarget', { url })).targetId),
    close: async () => {
      const gone = new Promise((resolve) => child.once('exit', resolve));
      await Promise.race([ask('Browser.close').catch(() => {}), sleep(3000)]);
      child.kill();
      await gone;
    }
  };
}
