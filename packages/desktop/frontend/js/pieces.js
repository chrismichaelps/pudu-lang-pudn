/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright (C) 2026 Chris M. Perez Santiago */

/* Small pieces every screen uses: elements, menus, messages, and questions. */

import { icon } from './icons.js';

export const byId = (id) => document.getElementById(id);

export function make(tag, className = '', text = '') {
  const element = document.createElement(tag);
  if (className) element.className = className;
  if (text) element.textContent = text;
  return element;
}

export function iconButton(name, label, className = '') {
  const button = make('button', `icon ${className}`.trim());
  button.type = 'button';
  setIcon(button, name, label);
  return button;
}

export function setIcon(button, name, label) {
  if (button.dataset.icon !== name) {
    button.dataset.icon = name;
    button.innerHTML = icon(name);
  }
  if (label && button.getAttribute('aria-label') !== label) {
    button.setAttribute('aria-label', label);
    button.title = label;
  }
}

export function say(text, bad = false) {
  const toast = make('p', bad ? 'toast bad' : 'toast', text);
  byId('toasts').append(toast);
  setTimeout(() => toast.remove(), bad ? 6000 : 2600);
}

let menuOwner = null;

export function closeMenu() {
  byId('menu').hidden = true;
  const owner = menuOwner;
  menuOwner = null;
  return owner;
}

export const isMenuOpen = () => !byId('menu').hidden;

/* Entries are { label, icon, run, danger, checked }, or null for a line */
export function openMenu(entries, x, y, owner = null) {
  const menu = byId('menu');
  menu.replaceChildren(...entries.map((entry) => {
    if (entry === null) return make('hr');
    const button = make('button', entry.danger ? 'danger' : '');
    const name = entry.checked ? 'check' : entry.icon;
    button.type = 'button';
    button.setAttribute('role', 'checked' in entry ? 'menuitemradio' : 'menuitem');
    if ('checked' in entry) button.setAttribute('aria-checked', String(entry.checked));
    button.innerHTML = name ? icon(name) : '<svg viewBox="0 0 24 24" aria-hidden="true"></svg>';
    button.append(make('span', '', entry.label));
    button.addEventListener('click', () => {
      closeMenu();
      entry.run();
    });
    return button;
  }));
  menu.hidden = false;
  menuOwner = owner;
  const box = menu.getBoundingClientRect();
  const top = y + box.height > innerHeight - 8 ? Math.max(8, y - box.height) : y;
  menu.style.left = `${Math.max(8, Math.min(x, innerWidth - box.width - 8))}px`;
  menu.style.top = `${top}px`;
  menu.querySelector('button')?.focus({ preventScroll: true });
}

export function menuFrom(button, entries) {
  if (menuOwner === button) {
    closeMenu();
    return;
  }
  const box = button.getBoundingClientRect();
  openMenu(entries, box.left, box.top > innerHeight / 2 ? box.top - 6 : box.bottom + 6, button);
  if (box.top > innerHeight / 2) {
    const menu = byId('menu');
    menu.style.top = `${Math.max(8, box.top - menu.offsetHeight - 10)}px`;
  }
}

addEventListener('pointerdown', (event) => {
  if (isMenuOpen() && !byId('menu').contains(event.target) && !(menuOwner && menuOwner.contains(event.target))) closeMenu();
}, true);

byId('menu').addEventListener('keydown', (event) => {
  const buttons = [...byId('menu').querySelectorAll('button')];
  const at = buttons.indexOf(document.activeElement);
  const step = { ArrowDown: 1, ArrowUp: -1 }[event.key];
  if (step) buttons[(at + step + buttons.length) % buttons.length].focus();
  else if (event.key === 'Escape') closeMenu()?.focus();
  else if (event.key !== 'Enter' && event.key !== ' ' && event.key !== 'Tab') return;
  if (event.key !== 'Enter' && event.key !== ' ' && event.key !== 'Tab') event.preventDefault();
  event.stopPropagation();
});

/* Resolves to the chosen answer's value, or null when dismissed */
export function ask(title, text, answers) {
  const panel = byId('ask-panel');
  byId('ask-title').textContent = title;
  byId('ask-text').textContent = text;
  return new Promise((resolve) => {
    const finish = (value) => {
      panel.onclose = null;
      panel.close();
      resolve(value);
    };
    byId('ask-actions').replaceChildren(...[{ label: 'Cancel', value: null }, ...answers].map((answer) => {
      const button = make('button', answer.danger ? 'pill danger' : 'pill', answer.label);
      button.type = 'button';
      button.addEventListener('click', () => finish(answer.value));
      return button;
    }));
    panel.onclose = () => resolve(null);
    panel.showModal();
  });
}

/* A click on the dimmed page closes a panel */
for (const panel of document.querySelectorAll('dialog')) {
  panel.addEventListener('pointerdown', (event) => {
    const box = panel.getBoundingClientRect();
    const inside = event.clientX >= box.left && event.clientX <= box.right && event.clientY >= box.top && event.clientY <= box.bottom;
    if (event.target === panel && !inside) panel.close();
  });
}
