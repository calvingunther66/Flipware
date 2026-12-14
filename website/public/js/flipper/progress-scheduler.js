// Coalesces high-frequency progress callbacks per animation frame and skips
// redundant DOM writes when (stage, percent) have not changed.
// Falls back to immediate deduplicated execution when requestAnimationFrame is
// unavailable (for example, in headless jsdom environments).
//
// SPDX-License-Identifier: GPL-3.0-or-later

export function createProgressScheduler(onFlush, { requestFrame, cancelFrame } = {}) {
  const pending = new Map(); // id -> { stage, percent }
  const lastFlushed = new Map(); // id -> { stage, percent }
  let frameId = null;

  const getRequestFrame = () =>
    typeof requestFrame === "function"
      ? requestFrame
      : typeof globalThis.requestAnimationFrame === "function"
        ? (cb) => globalThis.requestAnimationFrame(cb)
        : null;

  const getCancelFrame = () =>
    typeof cancelFrame === "function"
      ? cancelFrame
      : typeof globalThis.cancelAnimationFrame === "function"
        ? (handle) => globalThis.cancelAnimationFrame(handle)
        : null;

  const flush = () => {
    frameId = null;
    const batch = [...pending.entries()];
    pending.clear();
    for (const [id, prog] of batch) {
      const prev = lastFlushed.get(id);
      if (prev && prev.stage === prog.stage && prev.percent === prog.percent) continue;
      lastFlushed.set(id, { stage: prog.stage, percent: prog.percent });
      onFlush(id, prog);
    }
  };

  return {
    schedule(id, progress) {
      const stage = progress?.stage ?? "";
      const percent = progress?.percent;
      const prev = lastFlushed.get(id);
      if (prev && prev.stage === stage && prev.percent === percent) {
        pending.delete(id);
        return;
      }

      const raf = getRequestFrame();
      if (!raf) {
        lastFlushed.set(id, { stage, percent });
        onFlush(id, { stage, percent });
        return;
      }

      const queued = pending.get(id);
      if (queued && queued.stage === stage && queued.percent === percent) return;
      pending.set(id, { stage, percent });
      if (frameId === null) {
        frameId = raf(flush);
      }
    },

    cancel(id) {
      pending.delete(id);
      lastFlushed.delete(id);
      if (pending.size === 0 && frameId !== null) {
        const caf = getCancelFrame();
        if (caf) caf(frameId);
        frameId = null;
      }
    },

    cancelAll() {
      pending.clear();
      lastFlushed.clear();
      if (frameId !== null) {
        const caf = getCancelFrame();
        if (caf) caf(frameId);
        frameId = null;
      }
    },
  };
}
