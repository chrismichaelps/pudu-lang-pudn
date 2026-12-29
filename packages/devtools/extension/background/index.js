// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
const icon = { 16: '/icons/on-16.png', 32: '/icons/on-32.png' };

/* The browser puts the ordinary icon back by itself when the tab goes to another page. */
chrome.runtime.onMessage.addListener((message, { tab }) => {
  if (!message?.uses || !tab) return;
  const tabId = tab.id;
  Promise.all([
    chrome.action.setIcon({ tabId, path: icon }),
    chrome.action.setTitle({ tabId, title: 'This page uses PUDN' })
  ]).catch(() => {}); /* The tab may be gone already */
});
