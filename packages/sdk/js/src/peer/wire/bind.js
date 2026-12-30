// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago

/** Close a connection when the signal says stop, also when it said so before. Call what is returned once it may live on. */
export function bindTo(signal, carrier) {
  const stop = () => carrier.close();
  if (signal?.aborted) {
    stop();
    signal.throwIfAborted();
  }
  signal?.addEventListener('abort', stop, { once: true });
  return () => signal?.removeEventListener('abort', stop);
}
