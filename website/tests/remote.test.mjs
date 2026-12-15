// Unit tests for the shared remote control module (website/public/js/flipper/remote.js):
// hold-input state machine (100ms short vs 650ms long+repeat), blur/pointercancel/
// visibilitychange cancellation, keyboard mapping + e.repeat ignoring, and 90-degree
// orientation rotation.
import { test } from "node:test";
import assert from "node:assert/strict";
import { JSDOM } from "jsdom";

import { INPUT_TYPE, SCREEN_ORIENTATION } from "../public/js/flipper/protobuf.js";
import {
  LONG_PRESS_MS,
  REPEAT_INTERVAL_MS,
  createInputController,
  bindRemoteButton,
  mapKeyboardEventToKey,
  rotateOrientation,
  createLiveScreenController,
} from "../public/js/flipper/remote.js";

function createFakeClock() {
  let now = 0;
  let nextId = 1;
  const timers = new Map();

  const setTimer = (fn, ms) => {
    const id = nextId++;
    timers.set(id, { fn, due: now + ms, interval: null });
    return id;
  };
  const clearTimer = (id) => {
    timers.delete(id);
  };
  const setIntervalFn = (fn, ms) => {
    const id = nextId++;
    timers.set(id, { fn, due: now + ms, interval: ms });
    return id;
  };
  const clearIntervalFn = (id) => {
    timers.delete(id);
  };

  function advance(ms) {
    const target = now + ms;
    for (;;) {
      let earliestId = null;
      let earliest = null;
      for (const [id, entry] of timers.entries()) {
        if (entry.due <= target && (!earliest || entry.due < earliest.due)) {
          earliest = entry;
          earliestId = id;
        }
      }
      if (!earliest) break;
      now = earliest.due;
      if (earliest.interval !== null) {
        earliest.due = now + earliest.interval;
      } else {
        timers.delete(earliestId);
      }
      earliest.fn();
    }
    now = target;
  }

  return {
    setTimer,
    clearTimer,
    setIntervalFn,
    clearIntervalFn,
    advance,
    activeCount: () => timers.size,
  };
}

test("100ms hold sends PRESS, SHORT, RELEASE", async () => {
  assert.equal(LONG_PRESS_MS, 300);
  assert.equal(REPEAT_INTERVAL_MS, 150);

  const clock = createFakeClock();
  const sent = [];
  const ctrl = createInputController({
    send: async (key, type) => sent.push({ key, type }),
    ...clock,
  });

  ctrl.press("OK", "pointer");
  clock.advance(100);
  ctrl.release("OK", "pointer");
  clock.advance(500); // Ensure no stray timers fire after release.
  await ctrl.flush();

  assert.deepEqual(sent, [
    { key: "OK", type: INPUT_TYPE.PRESS },
    { key: "OK", type: INPUT_TYPE.SHORT },
    { key: "OK", type: INPUT_TYPE.RELEASE },
  ]);
  assert.equal(clock.activeCount(), 0);
});

test("650ms hold sends PRESS, LONG, REPEAT, REPEAT, RELEASE", async () => {
  const clock = createFakeClock();
  const sent = [];
  const ctrl = createInputController({
    send: async (key, type) => sent.push({ key, type }),
    ...clock,
  });

  ctrl.press("BACK", "keyboard");
  clock.advance(650);
  ctrl.release("BACK", "keyboard");
  clock.advance(500);
  await ctrl.flush();

  assert.deepEqual(sent, [
    { key: "BACK", type: INPUT_TYPE.PRESS },
    { key: "BACK", type: INPUT_TYPE.LONG },
    { key: "BACK", type: INPUT_TYPE.REPEAT },
    { key: "BACK", type: INPUT_TYPE.REPEAT },
    { key: "BACK", type: INPUT_TYPE.RELEASE },
  ]);
  assert.equal(clock.activeCount(), 0);
});

test("pointercancel during a hold cancels timers and sends RELEASE", async () => {
  const dom = new JSDOM(`<!doctype html><button id="btn">Back</button>`);
  const { window } = dom;
  const btn = window.document.getElementById("btn");

  const clock = createFakeClock();
  const sent = [];
  const ctrl = createInputController({
    send: async (key, type) => sent.push({ key, type }),
    ...clock,
  });
  const unbind = bindRemoteButton(btn, "BACK", ctrl);

  btn.dispatchEvent(new window.Event("pointerdown", { bubbles: true, cancelable: true }));
  clock.advance(150);
  assert.equal(ctrl.isHolding(), true);

  btn.dispatchEvent(new window.Event("pointercancel", { bubbles: true }));
  clock.advance(1000);
  await ctrl.flush();

  assert.equal(ctrl.isHolding(), false);
  assert.equal(clock.activeCount(), 0);
  assert.deepEqual(sent, [
    { key: "BACK", type: INPUT_TYPE.PRESS },
    { key: "BACK", type: INPUT_TYPE.RELEASE },
  ]);
  unbind();
});

test("window blur and visibilitychange cancel active holds and send RELEASE", async () => {
  const dom = new JSDOM(`<!doctype html><body></body>`, { url: "https://flipware-fw.dev/update/" });
  const { window } = dom;
  Object.assign(globalThis, { window, document: window.document, HTMLElement: window.HTMLElement });

  const sent = [];
  const fakeSession = {
    closed: false,
    onScreenFrame: () => () => {},
    startScreenStream: async () => {},
    stopScreenStream: async () => {},
    sendInputEvent: async (key, type) => sent.push({ key, type }),
  };

  const remote = createLiveScreenController({
    autoStream: false,
    keyboardOnlyWhenModalOpen: false,
  });
  await remote.attachSession(fakeSession);

  // Start keyboard hold via W key, ignore e.repeat, then blur window.
  window.document.body.dispatchEvent(new window.KeyboardEvent("keydown", { key: "w", bubbles: true, cancelable: true }));
  window.document.body.dispatchEvent(new window.KeyboardEvent("keydown", { key: "w", repeat: true, bubbles: true, cancelable: true }));
  assert.equal(remote.input.isHolding(), true);

  window.dispatchEvent(new window.Event("blur"));
  await remote.input.flush();

  assert.equal(remote.input.isHolding(), false);
  assert.deepEqual(sent, [
    { key: "UP", type: INPUT_TYPE.PRESS },
    { key: "UP", type: INPUT_TYPE.RELEASE },
  ]);

  // Start another hold via Space, then hide document (visibilitychange).
  sent.length = 0;
  window.document.body.dispatchEvent(new window.KeyboardEvent("keydown", { key: " ", bubbles: true, cancelable: true }));
  assert.equal(remote.input.isHolding(), true);
  Object.defineProperty(window.document, "hidden", { value: true, configurable: true });
  window.document.dispatchEvent(new window.Event("visibilitychange"));
  await remote.input.flush();

  assert.equal(remote.input.isHolding(), false);
  assert.deepEqual(sent, [
    { key: "OK", type: INPUT_TYPE.PRESS },
    { key: "OK", type: INPUT_TYPE.RELEASE },
  ]);

  remote.destroy();
  window.close();
});

test("mapKeyboardEventToKey maps Arrow keys, WASD, Enter, Space, and Backspace", () => {
  assert.equal(mapKeyboardEventToKey({ key: "ArrowUp" }), "UP");
  assert.equal(mapKeyboardEventToKey({ key: "ArrowDown" }), "DOWN");
  assert.equal(mapKeyboardEventToKey({ key: "ArrowLeft" }), "LEFT");
  assert.equal(mapKeyboardEventToKey({ key: "ArrowRight" }), "RIGHT");
  assert.equal(mapKeyboardEventToKey({ key: "w" }), "UP");
  assert.equal(mapKeyboardEventToKey({ key: "W" }), "UP");
  assert.equal(mapKeyboardEventToKey({ key: "a" }), "LEFT");
  assert.equal(mapKeyboardEventToKey({ key: "s" }), "DOWN");
  assert.equal(mapKeyboardEventToKey({ key: "d" }), "RIGHT");
  assert.equal(mapKeyboardEventToKey({ key: "Enter" }), "OK");
  assert.equal(mapKeyboardEventToKey({ key: " " }), "OK");
  assert.equal(mapKeyboardEventToKey({ key: "Backspace" }), "BACK");
  assert.equal(mapKeyboardEventToKey({ key: "Escape" }), null);
  assert.equal(mapKeyboardEventToKey({ key: "x" }), null);
});

test("rotateOrientation cycles 90 degrees clockwise across all four orientations", () => {
  assert.equal(rotateOrientation(SCREEN_ORIENTATION.HORIZONTAL, 0), SCREEN_ORIENTATION.HORIZONTAL);
  assert.equal(rotateOrientation(SCREEN_ORIENTATION.HORIZONTAL, 1), SCREEN_ORIENTATION.VERTICAL);
  assert.equal(rotateOrientation(SCREEN_ORIENTATION.HORIZONTAL, 2), SCREEN_ORIENTATION.HORIZONTAL_FLIP);
  assert.equal(rotateOrientation(SCREEN_ORIENTATION.HORIZONTAL, 3), SCREEN_ORIENTATION.VERTICAL_FLIP);
  assert.equal(rotateOrientation(SCREEN_ORIENTATION.HORIZONTAL, 4), SCREEN_ORIENTATION.HORIZONTAL);
  assert.equal(rotateOrientation(SCREEN_ORIENTATION.VERTICAL, 1), SCREEN_ORIENTATION.HORIZONTAL_FLIP);
});

test("setOverlay updates persistent modal role=status when modal is open and announcePolite when closed", async () => {
  const dom = new JSDOM(
    `<!doctype html><body><div id="overlay" hidden><span id="overlay-text"></span></div><button id="open" type="button">Open</button></body>`,
    { url: "https://flipware-fw.dev/files/" },
  );
  const { window } = dom;
  const prev = { window: globalThis.window, document: globalThis.document, HTMLElement: globalThis.HTMLElement };
  Object.assign(globalThis, { window, document: window.document, HTMLElement: window.HTMLElement });

  const fakeSession = {
    closed: false,
    onScreenFrame: () => () => {},
    startScreenStream: async () => {},
    stopScreenStream: async () => {},
    sendInputEvent: async () => {},
  };

  const remote = createLiveScreenController({
    autoStream: false,
    keyboardOnlyWhenModalOpen: true,
    inlineOverlay: window.document.getElementById("overlay"),
    inlineOverlayText: window.document.getElementById("overlay-text"),
    triggerBtn: window.document.getElementById("open"),
  });

  try {
    await remote.attachSession(fakeSession);

    // Modal closed: setOverlay routes to shared polite announcer
    remote.setOverlay("Paused during transfer…");
    const polite = window.document.getElementById("a11y-announce-polite");
    assert.ok(polite, "shared polite announcer should be mounted");
    assert.equal(polite.getAttribute("role"), "status");
    assert.equal(polite.getAttribute("aria-live"), "polite");
    assert.equal(polite.getAttribute("aria-atomic"), "true");
    assert.equal(polite.textContent, "Paused during transfer…");

    // Open modal: persistent status element exists inside <dialog> and is never hidden
    await remote.openModal(window.document.getElementById("open"));
    const dialog = window.document.getElementById("live-screen-dialog");
    assert.ok(dialog, "live screen dialog should be created");
    const modalStatus = dialog.querySelector('[role="status"]');
    assert.ok(modalStatus, "persistent role=status element should exist inside dialog");
    assert.equal(modalStatus.getAttribute("aria-live"), "polite");
    assert.equal(modalStatus.getAttribute("aria-atomic"), "true");
    assert.equal(modalStatus.hidden, false);
    assert.equal(modalStatus.textContent, "Connecting live screen…");
    // Shared body announcer must not be overwritten while modal is open
    assert.equal(polite.textContent, "Paused during transfer…");

    // Subsequent overlay updates while modal is open update modalStatus, not body announcer
    remote.setOverlay("Live screen unavailable");
    assert.equal(modalStatus.textContent, "Live screen unavailable");
    assert.equal(modalStatus.hidden, false);
    assert.equal(polite.textContent, "Paused during transfer…");

    // Clearing overlay clears modalStatus text while keeping it non-hidden
    remote.setOverlay("");
    assert.equal(modalStatus.textContent, "");
    assert.equal(modalStatus.hidden, false);

    // Closing modal clears modalStatus and routes future overlays back to announcePolite
    remote.setOverlay("Paused during transfer…");
    assert.equal(modalStatus.textContent, "Paused during transfer…");
    remote.closeModal();
    assert.equal(modalStatus.textContent, "");

    remote.setOverlay("Live screen unavailable");
    assert.equal(polite.textContent, "Live screen unavailable");
  } finally {
    remote.destroy();
    window.close();
    globalThis.window = prev.window;
    globalThis.document = prev.document;
    globalThis.HTMLElement = prev.HTMLElement;
  }
});

