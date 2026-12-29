// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

const INSPECTOR = "globalThis[Symbol.for('pudn.inspector')]";

/** Inside the developer tools, which may run a line in the page they are open for. */
class ToolsWay {
  #evaluate(code) {
    return new Promise((resolve) => {
      chrome.devtools.inspectedWindow.eval(code, (value, problem) => resolve(problem ? null : value));
    });
  }

  look() { void this.#evaluate("document.dispatchEvent(new CustomEvent('pudn-look'))"); }
  read(since, epoch) { return this.#evaluate(`${INSPECTOR}?.read(${Number(since)}, ${JSON.stringify(String(epoch))})`); }
  reload() { chrome.devtools.inspectedWindow.reload({}); }
}

/** In a window of its own, which asks the part of the extension that runs beside the page. */
class TabWay {
  #tab;

  constructor(tab) { this.#tab = tab; }

  async #ask(message) {
    try {
      return await chrome.tabs.sendMessage(this.#tab, message, { frameId: 0 });
    } catch {
      return null; /* The tab is closed, on its way to another page, or out of reach */
    }
  }

  look() { void this.#ask({ ask: 'refresh' }); }
  async read(since, epoch) {
    try {
      return JSON.parse(await this.#ask({ ask: 'read', since: Number(since), epoch: String(epoch) }));
    } catch {
      return null;
    }
  }
  reload() { void chrome.tabs.reload(this.#tab).catch(() => {}); }
}

/** In the app, whose page asks the engine. The engine is always ready to answer. */
class AppWay {
  #host;

  constructor(host) { this.#host = host; }

  look() {}
  async read(since, epoch) {
    try {
      return JSON.parse(await this.#host.read(Number(since), String(epoch)));
    } catch {
      return null;
    }
  }
  reload() {}
}

const WAYS = { tools: () => new ToolsWay(), tab: (tab) => new TabWay(tab), app: (host) => new AppWay(host) };

/** Make the way to what is followed, which `target` tells apart where there are several. All kinds have `look()`, `read(since, epoch)` and `reload()`. */
export const createWay = (kind, target) => WAYS[kind](target);
