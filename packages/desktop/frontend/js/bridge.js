/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright (C) 2026 Chris M. Perez Santiago */

/* Every call to the program goes through here. */

const pudu = window.__pudu;

export const call = (name, args = null) => pudu.invoke(name, args);
/* The program wraps what it sends in an event; handlers here take what is inside */
export const listen = (name, handler) => pudu.listen(name, ({ payload }) => handler(payload));
export const copy = (text) => pudu.os.writeClipboard(text);
export const notify = (id, title, body) => pudu.os.notify(id, title, body, '', false);
export const frame = pudu.window;
export const reasonOf = (problem) => (problem && problem.message) || 'Something went wrong.';
