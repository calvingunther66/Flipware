// Unit tests for website/public/js/flipper/progress-scheduler.js
import { test } from "node:test";
import assert from "node:assert/strict";
import { createProgressScheduler } from "../public/js/flipper/progress-scheduler.js";

test("coalesces rapid updates into one animation frame and deduplicates identical values", () => {
  const frames = new Map();
  let nextHandle = 1;
  const flushed = [];

  const scheduler = createProgressScheduler((id, prog) => flushed.push({ id, ...prog }), {
    requestFrame: (cb) => {
      const h = nextHandle++;
      frames.set(h, cb);
      return h;
    },
    cancelFrame: (h) => frames.delete(h),
  });

  // Multiple ticks in the same frame coalesce to the latest value
  scheduler.schedule("alpha", { stage: "Downloading… 10%", percent: 10 });
  scheduler.schedule("alpha", { stage: "Downloading… 20%", percent: 20 });
  scheduler.schedule("alpha", { stage: "Downloading… 30%", percent: 30 });
  assert.equal(frames.size, 1, "should schedule only one frame");
  assert.equal(flushed.length, 0, "should not flush before frame fires");

  for (const cb of [...frames.values()]) {
    frames.clear();
    cb();
  }
  assert.deepEqual(flushed, [{ id: "alpha", stage: "Downloading… 30%", percent: 30 }]);

  // Identical (stage, percent) after flush is skipped without scheduling a frame
  scheduler.schedule("alpha", { stage: "Downloading… 30%", percent: 30 });
  assert.equal(frames.size, 0, "identical progress should not schedule a frame");

  // New value schedules a new frame
  scheduler.schedule("alpha", { stage: "Uploading… 40%", percent: 40 });
  assert.equal(frames.size, 1);
  for (const cb of [...frames.values()]) {
    frames.clear();
    cb();
  }
  assert.deepEqual(flushed, [
    { id: "alpha", stage: "Downloading… 30%", percent: 30 },
    { id: "alpha", stage: "Uploading… 40%", percent: 40 },
  ]);
});

test("cancel and cancelAll cancel pending frames and reset deduplication state", () => {
  const frames = new Map();
  const cancelled = [];
  let nextHandle = 1;
  const flushed = [];

  const scheduler = createProgressScheduler((id, prog) => flushed.push({ id, ...prog }), {
    requestFrame: (cb) => {
      const h = nextHandle++;
      frames.set(h, cb);
      return h;
    },
    cancelFrame: (h) => {
      cancelled.push(h);
      frames.delete(h);
    },
  });

  scheduler.schedule("alpha", { stage: "Uploading… 50%", percent: 50 });
  assert.equal(frames.size, 1);
  scheduler.cancel("alpha");
  assert.equal(frames.size, 0);
  assert.deepEqual(cancelled, [1]);
  assert.equal(flushed.length, 0);

  // Flush once, then cancel and re-schedule the exact same (stage, percent)
  scheduler.schedule("alpha", { stage: "Downloading archive…", percent: 0 });
  for (const cb of [...frames.values()]) {
    frames.clear();
    cb();
  }
  assert.equal(flushed.length, 1);

  scheduler.cancel("alpha");
  scheduler.schedule("alpha", { stage: "Downloading archive…", percent: 0 });
  assert.equal(frames.size, 1, "cancel should reset deduplication so a retry flushes");

  scheduler.cancelAll();
  assert.equal(frames.size, 0);
  assert.deepEqual(cancelled, [1, 3]);
});

test("falls back to immediate deduplicated execution when requestAnimationFrame is unavailable", () => {
  const prevRaf = globalThis.requestAnimationFrame;
  const prevCaf = globalThis.cancelAnimationFrame;
  delete globalThis.requestAnimationFrame;
  delete globalThis.cancelAnimationFrame;

  try {
    const flushed = [];
    const scheduler = createProgressScheduler((id, prog) => flushed.push({ id, ...prog }));

    scheduler.schedule("app1", { stage: "Writing (25%)…", percent: 59 });
    scheduler.schedule("app1", { stage: "Writing (25%)…", percent: 59 });
    scheduler.schedule("app1", { stage: "Writing (50%)…", percent: 68 });
    assert.deepEqual(flushed, [
      { id: "app1", stage: "Writing (25%)…", percent: 59 },
      { id: "app1", stage: "Writing (50%)…", percent: 68 },
    ]);

    scheduler.cancel("app1");
    scheduler.schedule("app1", { stage: "Writing (50%)…", percent: 68 });
    assert.equal(flushed.length, 3, "cancel resets deduplication in immediate mode");
  } finally {
    if (prevRaf !== undefined) globalThis.requestAnimationFrame = prevRaf;
    if (prevCaf !== undefined) globalThis.cancelAnimationFrame = prevCaf;
  }
});
