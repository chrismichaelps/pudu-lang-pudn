/* What the pages do in a browser. Every page can be read and followed without it. */
const one = (selector, within = document) => within.querySelector(selector);
const all = (selector, within = document) => [...within.querySelectorAll(selector)];
const isOpen = (button) => button.getAttribute("aria-expanded") === "true";
const open = (button, state) => button.setAttribute("aria-expanded", String(state));

/* The build writes its own year; the calendar decides. */
for (const year of all("time[data-year]")) {
  const now = String(new Date().getFullYear());
  year.dateTime = now;
  year.textContent = now;
}

/* From the next page on, the parts every page shares are kept and only the rest is fetched. */
if ("serviceWorker" in navigator) addEventListener("load", () => navigator.serviceWorker.register("/pages.js").catch(() => {}));

/* The footer shows the pieces of the page, and which of them were here before it was opened. The
 * first page of a visit came before the worker, and is taken in as an object once that runs. */
const object = one(".object");
if (object && "serviceWorker" in navigator) {
  const { port1, port2 } = new MessageChannel();
  port1.onmessage = ({ data }) => {
    if (!data) return;
    const had = data.kept.filter(Boolean).length;
    const count = data.kept.length;
    one("span", object).textContent = data.after ? `Its ${count} pieces are on this device now, and each one was checked.` : `${had} of its ${count} pieces were already on this device. Each one is checked before it is shown.`;
    object.classList.add("is-told");
    one(".pieces", object).replaceChildren(...data.kept.map((kept) => Object.assign(document.createElement("i"), { className: kept ? "is-kept" : "" })));
  };
  /* Files that came before the worker did are taken in too, once the page has them all. */
  const early = (entries) => entries.filter(({ workerStart }) => workerStart === 0).map(({ name }) => name);
  const settled = new Promise((resolve) => (document.readyState === "complete" ? resolve() : addEventListener("load", resolve, { once: true })));
  Promise.all([navigator.serviceWorker.ready, settled]).then(([{ active }]) => {
    active.postMessage({ files: early(performance.getEntriesByType("resource")) }, [port2]);
    /* The browser asks for some files, such as the manifest, when it has time, and that may be later. */
    new PerformanceObserver((list) => {
      const files = early(list.getEntries());
      if (files.length > 0) active.postMessage({ files });
    }).observe({ type: "resource" });
  });
}

/* The pages behind the links in view or one screen below are kept ahead of a click, those of the text and its contents
 * first, and so is one a pointer rests on. A reader who saves data is left alone. */
if ("serviceWorker" in navigator && !navigator.connection?.saveData) {
  const idle = window.requestIdleCallback ?? ((work) => setTimeout(work, 300));
  const asked = new Set([location.pathname, "/explore"]);
  const foresee = async (links) => {
    const soon = [...new Set(links.filter(({ origin }) => origin === location.origin).map(({ pathname }) => pathname))].filter((path) => !asked.has(path) && !/\.\w+$/.test(path)).slice(0, 16);
    if (soon.length === 0) return;
    for (const path of soon) asked.add(path);
    (await navigator.serviceWorker.ready).active.postMessage({ soon });
  };
  addEventListener("load", () => idle(() => {
    const seen = all("a[href]").filter((link) => {
      const { top, bottom, width } = link.getBoundingClientRect();
      return width > 0 && bottom > 0 && top < innerHeight * 2;
    });
    const aside = seen.filter((link) => link.closest("body > header, body > footer"));
    foresee([...seen.filter((link) => !aside.includes(link)), ...aside]);
  }));
  document.addEventListener("pointerover", ({ target }) => {
    const link = target.closest?.("a[href]");
    if (link) foresee([link]);
  });
}

/* A kept page may be from the edition before. When the new one says otherwise, the reader decides. */
if (object && "serviceWorker" in navigator) {
  navigator.serviceWorker.addEventListener("message", ({ data }) => {
    if (!data?.newer) return;
    const again = Object.assign(document.createElement("a"), { href: location.pathname, textContent: "Open the new one" });
    one("span", object).replaceChildren("This page has changed since it was kept on this device. ", again, ".");
  });
}

/* The row under a film fills as the blocks its player asked for arrive. */
const film = one(".film video");
if (film && "serviceWorker" in navigator) {
  const row = one(".film .pieces");
  const { pathname } = new URL(film.src);
  const arrived = new Map();
  navigator.serviceWorker.addEventListener("message", ({ data }) => {
    if (data?.film !== pathname) return;
    if (row.children.length !== data.count) row.replaceChildren(...Array.from({ length: data.count }, () => document.createElement("i")));
    if (arrived.has(data.index)) return;
    arrived.set(data.index, data.kept);
    row.children[data.index].className = data.kept ? "is-kept" : "is-here";
    const had = [...arrived.values()].filter(Boolean).length;
    one(".film-told").textContent = `${arrived.size} of its ${data.count} pieces are here${had ? `, and ${had} of them were on this device before` : ""}. Each one was checked before it was shown.`;
  });
  navigator.serviceWorker.startMessages();
  navigator.serviceWorker.ready.then(() => {
    row.hidden = false;
    if (arrived.size === 0) one(".film-told").textContent = "This film is a PUDN. Press play, or skip ahead, and watch its pieces arrive. It has no sound.";
  });
  /* A browser that plays films only by their parts fails until the pieces are answered here. */
  film.addEventListener("error", () => navigator.serviceWorker.ready.then(() => film.load()), { once: true });
}

/* Menus: one open at a time, closed by Escape or by leaving. */
const menus = all(".menu > button");
const closeMenus = (except) => menus.forEach((button) => button !== except && open(button, false));
for (const button of menus) {
  button.addEventListener("click", () => {
    closeMenus(button);
    open(button, !isOpen(button));
  });
}
const leave = ({ target }) => closeMenus(target.closest?.(".menu")?.querySelector("button"));
document.addEventListener("click", leave);
document.addEventListener("focusin", leave);

/* Panels a narrow window hides behind a button. */
const panels = all("button[data-panel]").map((button) => [button, document.getElementById(button.dataset.panel)]);
for (const [button, panel] of panels) {
  button.addEventListener("click", () => {
    open(button, panel.classList.toggle("open"));
    one("[aria-current]", panel)?.scrollIntoView({ block: "center" });
  });
}

/* A touch beside the open contents closes them. */
document.addEventListener("click", ({ target }) => {
  for (const [button, panel] of panels) {
    if (!panel.classList.contains("open") || panel.contains(target) || button.contains(target)) continue;
    panel.classList.remove("open");
    open(button, false);
  }
});

/* A window that grows wide shows the menus in the masthead, so the panel ends there. */
matchMedia("(min-width: 961px)").addEventListener("change", ({ matches }) => {
  if (!matches) return;
  for (const [button, panel] of panels) {
    panel.classList.remove("open");
    open(button, false);
  }
});

document.addEventListener("keydown", ({ key }) => {
  if (key !== "Escape") return;
  menus.find(isOpen)?.focus();
  closeMenus();
  for (const [button, panel] of panels) {
    if (!panel.classList.contains("open")) continue;
    panel.classList.remove("open");
    open(button, false);
    button.focus();
  }
});

one(".theme")?.addEventListener("click", () => {
  const theme = document.documentElement.dataset.theme === "dark" ? "light" : "dark";
  document.documentElement.dataset.theme = theme;
  try {
    localStorage.setItem("theme", theme);
  } catch {
    /* Without storage the choice lasts for this page. */
  }
});

/* Contents: the current entry in view, and a filter over the names. */
const contents = one(".contents");
if (contents) {
  const current = one("a[aria-current]", contents);
  const list = one(":scope > ul", contents);
  if (current) list.scrollTop = current.offsetTop - list.offsetTop - list.clientHeight / 2;
  const box = one(".contents-filter", contents);
  const field = one("input", box);
  const clear = one("button", box);
  const names = all("li a", contents);
  const groups = all("details", contents).map((group) => [group, group.open]);
  const filter = () => {
    const words = field.value.toLowerCase().split(/\s+/).filter(Boolean);
    const typed = words.length > 0;
    for (const item of all("li", contents)) {
      const text = item.textContent.toLowerCase();
      item.hidden = !words.every((word) => text.includes(word));
    }
    for (const [group, wasOpen] of groups) group.open = typed || wasOpen;
    const left = names.filter((name) => !name.closest("li[hidden]")).length;
    clear.hidden = !typed;
    one("[role=status]", box).textContent = !typed ? "" : left === 0 ? "No name matches" : `${left} of ${names.length}`;
    if (!window.Highlight) return;
    CSS.highlights.set("filter", new Highlight(...names.flatMap((name) => words.flatMap((word) => {
      const text = name.firstChild;
      const at = text?.nodeType === Node.TEXT_NODE ? text.data.toLowerCase().indexOf(word) : -1;
      return at < 0 ? [] : [new StaticRange({ startContainer: text, startOffset: at, endContainer: text, endOffset: at + word.length })];
    }))));
  };
  box.hidden = false;
  field.addEventListener("input", filter);
  field.addEventListener("keydown", (event) => {
    if (event.key !== "Escape" || field.value === "") return;
    event.stopPropagation();
    field.value = "";
    filter();
  });
  clear.addEventListener("click", () => {
    field.value = "";
    filter();
    field.focus();
  });
}

/* The section being read, marked in the list of sections. */
const links = new Map(all(".sections a").map((link) => [decodeURIComponent(link.hash.slice(1)), link]));
if (links.size > 0) {
  const watcher = new IntersectionObserver((seen) => {
    const entry = seen.find(({ isIntersecting }) => isIntersecting);
    if (!entry) return;
    for (const link of links.values()) link.removeAttribute("aria-current");
    links.get(entry.target.id).setAttribute("aria-current", "true");
  }, { rootMargin: "-80px 0px -70% 0px" });
  for (const id of links.keys()) {
    const heading = document.getElementById(id);
    if (heading) watcher.observe(heading);
  }
}

for (const button of all(".code-block .copy")) {
  button.addEventListener("click", async () => {
    await navigator.clipboard.writeText(one("pre", button.closest(".code-block")).innerText);
    button.textContent = "Copied";
    setTimeout(() => { button.textContent = "Copy"; }, 1500);
  });
}

/* A page that takes its time shows that it is on its way: a line grows along the top edge. */
const leaving = (state) => document.documentElement.toggleAttribute("data-leaving", state);
document.addEventListener("click", (event) => {
  const link = event.target.closest?.("a[href]");
  if (!link || event.defaultPrevented || event.button !== 0 || event.metaKey || event.ctrlKey || event.shiftKey || event.altKey || link.target || link.download) return;
  if (link.origin === location.origin && (link.pathname !== location.pathname || link.search !== location.search)) leaving(true);
});
document.addEventListener("submit", (event) => event.defaultPrevented || leaving(true));
addEventListener("pageshow", () => leaving(false));

/* The way back up appears once the opening is out of sight. */
const upward = one(".to-top");
if (upward) {
  let waiting = false;
  const place = () => {
    waiting = false;
    upward.classList.toggle("is-shown", scrollY > innerHeight);
  };
  addEventListener("scroll", () => {
    if (waiting) return;
    waiting = true;
    requestAnimationFrame(place);
  }, { passive: true });
}
