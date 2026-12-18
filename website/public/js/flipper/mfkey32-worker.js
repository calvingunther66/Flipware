// Dedicated Web Worker for client-side MIFARE Classic mfkey32v2 key recovery.
// Keeps the main UI thread responsive during Crypto1 state recovery.
// SPDX-License-Identifier: GPL-3.0-or-later

import { mfkey32v2 } from "./mfkey32.js";

self.addEventListener("message", (event) => {
  const { id, params, timeoutMs } = event.data || {};
  const started = Date.now();
  try {
    const result = mfkey32v2({ ...params, timeoutMs });
    self.postMessage({
      id,
      ok: true,
      key: result.key,
      timedOut: result.timedOut,
      durationMs: Date.now() - started,
    });
  } catch (err) {
    self.postMessage({
      id,
      ok: false,
      key: null,
      timedOut: false,
      durationMs: Date.now() - started,
      error: err instanceof Error ? err.message : String(err),
    });
  }
});
