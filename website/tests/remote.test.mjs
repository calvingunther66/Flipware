// Unit tests for the shared remote control module (website/public/js/flipper/remote.js):
// hold-input state machine (100ms short vs 650ms long+repeat), blur/pointercancel/
// visibilitychange cancellation, keyboard mapping + e.repeat ignoring, and 90-degree
// orientation rotation.
import { test } from "node:test";
import assert from "node:assert/strict";
import { JSDOM } from "jsdom";

import { INPUT_TYPE, SCREEN_ORIENTATION } from "../public/js/flipper/protobuf.js";
import {
  LCD_THEMES,
  FRAME_BYTES,
  decodeFrameToRgba,
  renderScreenFrame,
  exportScaledPngBlob,
  parseCssColorToRgba,
  isForcedColorsActive,
  resolveForcedColorsPalette,
} from "../public/js/flipper/screen.js";
import {
  LONG_PRESS_MS,
  REPEAT_INTERVAL_MS,
  LCD_THEME_STORAGE_KEY,
  DEFAULT_LCD_THEME,
  normalizeLcdTheme,
  formatScreenshotFilename,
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
  window.document.body.dispatchEvent(
    new window.KeyboardEvent("keydown", { key: "w", bubbles: true, cancelable: true }),
  );
  window.document.body.dispatchEvent(
    new window.KeyboardEvent("keydown", {
      key: "w",
      repeat: true,
      bubbles: true,
      cancelable: true,
    }),
  );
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
  window.document.body.dispatchEvent(
    new window.KeyboardEvent("keydown", { key: " ", bubbles: true, cancelable: true }),
  );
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
  assert.equal(
    rotateOrientation(SCREEN_ORIENTATION.HORIZONTAL, 2),
    SCREEN_ORIENTATION.HORIZONTAL_FLIP,
  );
  assert.equal(
    rotateOrientation(SCREEN_ORIENTATION.HORIZONTAL, 3),
    SCREEN_ORIENTATION.VERTICAL_FLIP,
  );
  assert.equal(rotateOrientation(SCREEN_ORIENTATION.HORIZONTAL, 4), SCREEN_ORIENTATION.HORIZONTAL);
  assert.equal(
    rotateOrientation(SCREEN_ORIENTATION.VERTICAL, 1),
    SCREEN_ORIENTATION.HORIZONTAL_FLIP,
  );
});

test("bindRemoteButton: holding Enter or Space for 650ms sends PRESS, LONG, REPEAT, REPEAT, RELEASE without duplicate click tap", async () => {
  const dom = new JSDOM(`<!doctype html><button id="btn">OK</button>`);
  const { window } = dom;
  const btn = window.document.getElementById("btn");

  const clock = createFakeClock();
  const sent = [];
  const ctrl = createInputController({
    send: async (key, type) => sent.push({ key, type }),
    ...clock,
  });
  const unbind = bindRemoteButton(btn, "OK", ctrl);

  for (const keyName of ["Enter", " "]) {
    sent.length = 0;
    const kd = new window.KeyboardEvent("keydown", {
      key: keyName,
      bubbles: true,
      cancelable: true,
    });
    btn.dispatchEvent(kd);
    assert.equal(
      kd.defaultPrevented,
      true,
      `${JSON.stringify(keyName)} keydown should preventDefault`,
    );
    // Repeated keydowns while held must be ignored and still preventDefault.
    const repeatKd = new window.KeyboardEvent("keydown", {
      key: keyName,
      repeat: true,
      bubbles: true,
      cancelable: true,
    });
    btn.dispatchEvent(repeatKd);
    assert.equal(repeatKd.defaultPrevented, true);

    clock.advance(650);
    btn.dispatchEvent(new window.KeyboardEvent("keyup", { key: keyName, bubbles: true }));
    // Synthetic follow-up click must be suppressed so no duplicate SHORT tap fires.
    btn.dispatchEvent(new window.MouseEvent("click", { bubbles: true, cancelable: true }));
    clock.advance(500);
    await ctrl.flush();

    assert.deepEqual(sent, [
      { key: "OK", type: INPUT_TYPE.PRESS },
      { key: "OK", type: INPUT_TYPE.LONG },
      { key: "OK", type: INPUT_TYPE.REPEAT },
      { key: "OK", type: INPUT_TYPE.REPEAT },
      { key: "OK", type: INPUT_TYPE.RELEASE },
    ]);
    assert.equal(clock.activeCount(), 0);
  }

  // Blur during a keyboard hold cancels timers and sends RELEASE.
  sent.length = 0;
  btn.dispatchEvent(
    new window.KeyboardEvent("keydown", { key: "Enter", bubbles: true, cancelable: true }),
  );
  clock.advance(150);
  assert.equal(ctrl.isHolding(), true);
  btn.dispatchEvent(new window.Event("blur"));
  clock.advance(1000);
  await ctrl.flush();
  assert.equal(ctrl.isHolding(), false);
  assert.equal(clock.activeCount(), 0);
  assert.deepEqual(sent, [
    { key: "OK", type: INPUT_TYPE.PRESS },
    { key: "OK", type: INPUT_TYPE.RELEASE },
  ]);

  // Modifier combos (Ctrl+Enter) are ignored.
  sent.length = 0;
  const modKd = new window.KeyboardEvent("keydown", {
    key: "Enter",
    ctrlKey: true,
    bubbles: true,
    cancelable: true,
  });
  btn.dispatchEvent(modKd);
  assert.equal(modKd.defaultPrevented, false);
  assert.equal(ctrl.isHolding(), false);

  unbind();
  window.close();
});

test("live modal: holding Enter or Space on .live-modal-btn[data-key='OK'] and .live-modal-bezel sends hold+repeat; Close/Rotate/Save stay native", async () => {
  const dom = new JSDOM(
    `<!doctype html><body><button id="open">Open</button><button id="connect">Connect</button></body>`,
    {
      url: "https://flipware-fw.dev/update/",
    },
  );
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

  const openBtn = window.document.getElementById("open");
  const connectBtn = window.document.getElementById("connect");
  const remote = createLiveScreenController({
    autoStream: false,
    keyboardOnlyWhenModalOpen: true,
    triggerBtn: openBtn,
    fallbackFocusEl: connectBtn,
  });
  await remote.attachSession(fakeSession);
  await remote.openModal(openBtn);

  const dialog = remote.modal;
  const bezel = dialog.querySelector(".live-modal-bezel");
  assert.equal(bezel.getAttribute("tabindex"), "0");
  assert.equal(bezel.getAttribute("role"), "group");
  assert.equal(bezel.getAttribute("aria-label"), "Flipper Zero live screen");
  assert.equal(
    window.document.activeElement,
    dialog.querySelector(".live-modal-close"),
    "initial modal focus stays on Close",
  );

  const okBtn = dialog.querySelector('.live-modal-btn[data-key="OK"]');
  for (const target of [okBtn, bezel]) {
    for (const keyName of ["Enter", " "]) {
      sent.length = 0;
      target.focus();
      target.dispatchEvent(
        new window.KeyboardEvent("keydown", { key: keyName, bubbles: true, cancelable: true }),
      );
      await new Promise((r) => setTimeout(r, 650));
      target.dispatchEvent(new window.KeyboardEvent("keyup", { key: keyName, bubbles: true }));
      if (target === okBtn) {
        target.dispatchEvent(new window.MouseEvent("click", { bubbles: true, cancelable: true }));
      }
      await remote.input.flush();

      assert.deepEqual(
        sent,
        [
          { key: "OK", type: INPUT_TYPE.PRESS },
          { key: "OK", type: INPUT_TYPE.LONG },
          { key: "OK", type: INPUT_TYPE.REPEAT },
          { key: "OK", type: INPUT_TYPE.REPEAT },
          { key: "OK", type: INPUT_TYPE.RELEASE },
        ],
        `650ms hold with ${JSON.stringify(keyName)} on ${target.className}`,
      );
    }
  }

  // Pressing Enter or Space on Close, Rotate, or Save PNG must not preventDefault or send Flipper input.
  sent.length = 0;
  for (const selector of [".live-modal-close", ".live-modal-rotate", ".live-modal-save"]) {
    const control = dialog.querySelector(selector);
    control.disabled = false;
    control.focus();
    for (const keyName of ["Enter", " "]) {
      const kd = new window.KeyboardEvent("keydown", {
        key: keyName,
        bubbles: true,
        cancelable: true,
      });
      control.dispatchEvent(kd);
      assert.equal(
        kd.defaultPrevented,
        false,
        `${selector} should keep native ${JSON.stringify(keyName)}`,
      );
      control.dispatchEvent(new window.KeyboardEvent("keyup", { key: keyName, bubbles: true }));
    }
  }
  await remote.input.flush();
  assert.deepEqual(sent, [], "Close/Rotate/Save PNG must send no Flipper input");

  remote.destroy();
  window.close();
});

test("live modal: scopes WASD and Arrow keyboard capture to focused .live-modal-bezel and links aria-describedby hint", async () => {
  const dom = new JSDOM(
    `<!doctype html><body><button id="open">Open</button><button id="connect">Connect</button></body>`,
    {
      url: "https://flipware-fw.dev/update/",
    },
  );
  const { window } = dom;
  const prev = {
    window: globalThis.window,
    document: globalThis.document,
    HTMLElement: globalThis.HTMLElement,
  };
  Object.assign(globalThis, { window, document: window.document, HTMLElement: window.HTMLElement });

  const sent = [];
  const fakeSession = {
    closed: false,
    onScreenFrame: () => () => {},
    startScreenStream: async () => {},
    stopScreenStream: async () => {},
    sendInputEvent: async (key, type) => sent.push({ key, type }),
  };

  const openBtn = window.document.getElementById("open");
  const connectBtn = window.document.getElementById("connect");
  const remote = createLiveScreenController({
    autoStream: false,
    keyboardOnlyWhenModalOpen: true,
    triggerBtn: openBtn,
    fallbackFocusEl: connectBtn,
  });

  try {
    await remote.attachSession(fakeSession);
    await remote.openModal(openBtn);

    const dialog = remote.modal;
    const bezel = dialog.querySelector(".live-modal-bezel");
    const canvas = dialog.querySelector(".live-modal-canvas");
    const hint = dialog.querySelector(".live-modal-hint");
    const closeBtn = dialog.querySelector(".live-modal-close");
    const rotateBtn = dialog.querySelector(".live-modal-rotate");
    const saveBtn = dialog.querySelector(".live-modal-save");
    const dpadBtns = [...dialog.querySelectorAll(".live-modal-btn[data-key]")];

    // Initial focus lands on Close, and .live-modal-bezel references .live-modal-hint via aria-describedby.
    assert.equal(window.document.activeElement, closeBtn);
    assert.equal(bezel.getAttribute("tabindex"), "0");
    const describedById = bezel.getAttribute("aria-describedby");
    assert.ok(describedById, ".live-modal-bezel must have aria-describedby");
    assert.equal(hint.id, describedById, "aria-describedby must reference .live-modal-hint");
    assert.match(hint.textContent, /focus the live screen/i);
    assert.match(hint.textContent, /Arrow keys/i);
    assert.match(hint.textContent, /WASD/);
    assert.match(hint.textContent, /Enter/);
    assert.match(hint.textContent, /Space/);
    assert.match(hint.textContent, /Backspace/);
    assert.match(hint.textContent, /Tab/);

    // WASD and Arrow keys dispatched on modal buttons or dialog must not preventDefault or send input.
    rotateBtn.disabled = false;
    saveBtn.disabled = false;
    const blockedKeys = [
      "w",
      "W",
      "a",
      "A",
      "s",
      "S",
      "d",
      "D",
      "ArrowUp",
      "ArrowDown",
      "ArrowLeft",
      "ArrowRight",
    ];
    const nonBezelTargets = [closeBtn, rotateBtn, saveBtn, ...dpadBtns, dialog];
    for (const target of nonBezelTargets) {
      if (typeof target.focus === "function") target.focus();
      for (const key of blockedKeys) {
        const kd = new window.KeyboardEvent("keydown", { key, bubbles: true, cancelable: true });
        target.dispatchEvent(kd);
        assert.equal(
          kd.defaultPrevented,
          false,
          `${key} on ${target.className || target.tagName} must not preventDefault`,
        );
        target.dispatchEvent(new window.KeyboardEvent("keyup", { key, bubbles: true }));
      }
    }
    await remote.input.flush();
    assert.deepEqual(
      sent,
      [],
      "No Flipper inputs should fire when focus is outside .live-modal-bezel",
    );

    // Focusing .live-modal-bezel captures WASD, Arrow keys, Enter, Space, and Backspace.
    bezel.focus();
    const expectedMappings = [
      ["w", "UP"],
      ["W", "UP"],
      ["a", "LEFT"],
      ["A", "LEFT"],
      ["s", "DOWN"],
      ["S", "DOWN"],
      ["d", "RIGHT"],
      ["D", "RIGHT"],
      ["ArrowUp", "UP"],
      ["ArrowDown", "DOWN"],
      ["ArrowLeft", "LEFT"],
      ["ArrowRight", "RIGHT"],
      ["Enter", "OK"],
      [" ", "OK"],
      ["Backspace", "BACK"],
    ];
    for (const [key, flipperKey] of expectedMappings) {
      sent.length = 0;
      const kd = new window.KeyboardEvent("keydown", { key, bubbles: true, cancelable: true });
      bezel.dispatchEvent(kd);
      assert.equal(kd.defaultPrevented, true, `${key} on .live-modal-bezel should preventDefault`);
      bezel.dispatchEvent(new window.KeyboardEvent("keyup", { key, bubbles: true }));
      await remote.input.flush();
      assert.deepEqual(sent, [
        { key: flipperKey, type: INPUT_TYPE.PRESS },
        { key: flipperKey, type: INPUT_TYPE.SHORT },
        { key: flipperKey, type: INPUT_TYPE.RELEASE },
      ]);
    }

    // Events originating from a descendant of .live-modal-bezel (such as .live-modal-canvas) are also captured.
    sent.length = 0;
    const canvasKd = new window.KeyboardEvent("keydown", {
      key: "w",
      bubbles: true,
      cancelable: true,
    });
    canvas.dispatchEvent(canvasKd);
    assert.equal(
      canvasKd.defaultPrevented,
      true,
      "descendant of .live-modal-bezel should allow capture",
    );
    canvas.dispatchEvent(new window.KeyboardEvent("keyup", { key: "w", bubbles: true }));
    await remote.input.flush();
    assert.deepEqual(sent, [
      { key: "UP", type: INPUT_TYPE.PRESS },
      { key: "UP", type: INPUT_TYPE.SHORT },
      { key: "UP", type: INPUT_TYPE.RELEASE },
    ]);

    // Moving focus away from .live-modal-bezel cancels an active hold and stops character-key capture.
    sent.length = 0;
    bezel.focus();
    const holdKd = new window.KeyboardEvent("keydown", {
      key: "w",
      bubbles: true,
      cancelable: true,
    });
    bezel.dispatchEvent(holdKd);
    assert.equal(holdKd.defaultPrevented, true);
    assert.equal(remote.input.isHolding(), true);

    bezel.dispatchEvent(new window.Event("blur"));
    closeBtn.focus();
    await remote.input.flush();
    assert.equal(remote.input.isHolding(), false);
    assert.deepEqual(sent, [
      { key: "UP", type: INPUT_TYPE.PRESS },
      { key: "UP", type: INPUT_TYPE.RELEASE },
    ]);

    sent.length = 0;
    const afterBlurKd = new window.KeyboardEvent("keydown", {
      key: "d",
      bubbles: true,
      cancelable: true,
    });
    closeBtn.dispatchEvent(afterBlurKd);
    assert.equal(afterBlurKd.defaultPrevented, false);
    await remote.input.flush();
    assert.deepEqual(
      sent,
      [],
      "character-key capture must stay inactive after leaving .live-modal-bezel",
    );
  } finally {
    remote.destroy();
    window.close();
    globalThis.window = prev.window;
    globalThis.document = prev.document;
    globalThis.HTMLElement = prev.HTMLElement;
  }
});

test("live modal: syncDisabled toggles aria-disabled on .live-modal-bezel across busy, updating, pause/resume, and detach/reattach", async () => {
  const dom = new JSDOM(
    `<!doctype html><body><button id="open">Open</button><button id="connect">Connect</button></body>`,
    {
      url: "https://flipware-fw.dev/files/",
    },
  );
  const { window } = dom;
  const prev = {
    window: globalThis.window,
    document: globalThis.document,
    HTMLElement: globalThis.HTMLElement,
  };
  Object.assign(globalThis, { window, document: window.document, HTMLElement: window.HTMLElement });

  let busy = false;
  let updating = false;
  const makeSession = () => ({
    closed: false,
    onScreenFrame: () => () => {},
    startScreenStream: async () => {},
    stopScreenStream: async () => {},
    sendInputEvent: async () => {},
  });

  const openBtn = window.document.getElementById("open");
  const connectBtn = window.document.getElementById("connect");
  const remote = createLiveScreenController({
    autoStream: false,
    keyboardOnlyWhenModalOpen: true,
    triggerBtn: openBtn,
    fallbackFocusEl: connectBtn,
    isBusy: () => busy,
    isUpdating: () => updating,
  });

  try {
    await remote.attachSession(makeSession());
    await remote.openModal(openBtn);

    const bezel = remote.modal.querySelector(".live-modal-bezel");
    assert.ok(bezel, ".live-modal-bezel should exist");

    // Connected and unlocked: aria-disabled omitted, tabindex preserved.
    assert.equal(bezel.getAttribute("aria-disabled"), null);
    assert.equal(bezel.hasAttribute("aria-disabled"), false);
    assert.equal(bezel.getAttribute("tabindex"), "0");

    // Locked via isBusy()
    busy = true;
    remote.syncDisabled();
    assert.equal(bezel.getAttribute("aria-disabled"), "true");
    assert.equal(bezel.getAttribute("tabindex"), "0");

    busy = false;
    remote.syncDisabled();
    assert.equal(bezel.getAttribute("aria-disabled"), null);

    // Locked via isUpdating()
    updating = true;
    remote.syncDisabled();
    assert.equal(bezel.getAttribute("aria-disabled"), "true");
    assert.equal(bezel.getAttribute("tabindex"), "0");

    updating = false;
    remote.syncDisabled();
    assert.equal(bezel.getAttribute("aria-disabled"), null);

    // Locked via pauseForBusy() and unlocked via resumeAfterBusy()
    busy = true;
    await remote.pauseForBusy("Busy");
    assert.equal(bezel.getAttribute("aria-disabled"), "true");
    assert.equal(bezel.getAttribute("tabindex"), "0");

    busy = false;
    await remote.resumeAfterBusy();
    assert.equal(bezel.getAttribute("aria-disabled"), null);
    assert.equal(bezel.getAttribute("tabindex"), "0");

    // Locked via detachSession() and unlocked via reattach
    await remote.detachSession();
    assert.equal(bezel.getAttribute("aria-disabled"), "true");
    assert.equal(bezel.getAttribute("tabindex"), "0");

    await remote.attachSession(makeSession());
    assert.equal(bezel.getAttribute("aria-disabled"), null);
    assert.equal(bezel.getAttribute("tabindex"), "0");
  } finally {
    remote.destroy();
    window.close();
    globalThis.window = prev.window;
    globalThis.document = prev.document;
    globalThis.HTMLElement = prev.HTMLElement;
  }
});

test("inline keyboard capture allows open non-modal #consent and blocks true modal dialogs", async () => {
  const dom = new JSDOM(
    `<!doctype html><body>
      <div id="screen-wrap" tabindex="0"></div>
      <dialog id="consent" open><button id="c-ok">Allow</button></dialog>
    </body>`,
    { url: "https://flipware-fw.dev/update/" },
  );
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

  const screenWrap = window.document.getElementById("screen-wrap");
  const consent = window.document.getElementById("consent");
  const remote = createLiveScreenController({
    autoStream: false,
    keyboardOnlyWhenModalOpen: false,
    inlineKeyboardTarget: screenWrap,
  });
  await remote.attachSession(fakeSession);

  // 1. Default JSDOM (dialog:modal throws SyntaxError): must not throw and must allow inline capture.
  screenWrap.focus();
  screenWrap.dispatchEvent(
    new window.KeyboardEvent("keydown", { key: "ArrowUp", bubbles: true, cancelable: true }),
  );
  screenWrap.dispatchEvent(new window.KeyboardEvent("keyup", { key: "ArrowUp", bubbles: true }));
  await remote.input.flush();
  assert.deepEqual(sent, [
    { key: "UP", type: INPUT_TYPE.PRESS },
    { key: "UP", type: INPUT_TYPE.SHORT },
    { key: "UP", type: INPUT_TYPE.RELEASE },
  ]);

  // 2. Simulate browser :modal support: non-modal (show) -> allowed; modal (showModal) -> blocked.
  let modalDialog = null;
  const origQuerySelector = window.document.querySelector.bind(window.document);
  window.document.querySelector = (sel) => {
    if (sel === "dialog:modal") return modalDialog;
    return origQuerySelector(sel);
  };

  // Non-modal open: allowed.
  sent.length = 0;
  screenWrap.dispatchEvent(
    new window.KeyboardEvent("keydown", { key: "Enter", bubbles: true, cancelable: true }),
  );
  screenWrap.dispatchEvent(new window.KeyboardEvent("keyup", { key: "Enter", bubbles: true }));
  await remote.input.flush();
  assert.equal(sent.length, 3, "non-modal #consent must not block inline keyboard capture");

  // Modal open (showModal): blocked.
  sent.length = 0;
  modalDialog = consent;
  screenWrap.dispatchEvent(
    new window.KeyboardEvent("keydown", { key: "Enter", bubbles: true, cancelable: true }),
  );
  screenWrap.dispatchEvent(new window.KeyboardEvent("keyup", { key: "Enter", bubbles: true }));
  await remote.input.flush();
  assert.equal(sent.length, 0, "true modal dialog must block inline keyboard capture");

  remote.destroy();
  window.close();
});

test("closeModal closes native dialog before restoring focus, guards re-entrant close, and detachSession falls back to #connect", async () => {
  const dom = new JSDOM(
    `<!doctype html><body>
      <button id="connect">Connect</button>
      <button id="open">Open</button>
      <button id="other">Other</button>
    </body>`,
    { url: "https://flipware-fw.dev/files/" },
  );
  const { window } = dom;
  Object.assign(globalThis, { window, document: window.document, HTMLElement: window.HTMLElement });

  const openBtn = window.document.getElementById("open");
  const connectBtn = window.document.getElementById("connect");
  const otherBtn = window.document.getElementById("other");

  let stateChanges = 0;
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
    triggerBtn: openBtn,
    fallbackFocusEl: connectBtn,
    onStateChange: () => {
      stateChanges++;
    },
  });
  await remote.attachSession(fakeSession);
  await remote.openModal(openBtn);

  const dialog = remote.modal;
  const order = [];
  dialog.open = true;
  dialog.close = () => {
    order.push("dialog.close");
    dialog.open = false;
    dialog.removeAttribute("open");
    // Fire native close event synchronously to verify re-entrancy guard.
    dialog.dispatchEvent(new window.Event("close"));
  };
  const origFocus = openBtn.focus.bind(openBtn);
  openBtn.focus = () => {
    order.push("opener.focus");
    assert.equal(dialog.open, false, "dialog must already be closed before focus()");
    origFocus();
  };

  stateChanges = 0;
  remote.closeModal();
  assert.deepEqual(order, ["dialog.close", "opener.focus"]);
  assert.equal(stateChanges, 1, "re-entrant close event must not run finishModalClose twice");
  assert.equal(window.document.activeElement, openBtn);

  // Reopen modal, then detachSession -> triggerBtn becomes disabled, focus moves to fallbackFocusEl (#connect).
  dialog.showModal = () => {
    dialog.open = true;
    dialog.setAttribute("open", "");
  };
  await remote.openModal(openBtn);
  assert.equal(remote.modalOpen, true);
  await remote.detachSession();
  assert.equal(remote.modalOpen, false);
  assert.equal(openBtn.disabled, true);
  assert.equal(
    window.document.activeElement,
    connectBtn,
    "detachSession moves focus to #connect fallback",
  );

  // Re-attach and detach while modal is closed and focus is on #other -> must not steal focus.
  await remote.attachSession(fakeSession);
  otherBtn.focus();
  await remote.detachSession();
  assert.equal(
    window.document.activeElement,
    otherBtn,
    "detachSession must not steal unrelated focus",
  );

  remote.destroy();
  window.close();
});

test("setOverlay routes through shared announcePolite in both modal and inline modes without .live-modal-status", async () => {
  const dom = new JSDOM(
    `<!doctype html><body><div id="overlay" hidden><span id="overlay-text"></span></div><button id="open" type="button">Open</button></body>`,
    { url: "https://flipware-fw.dev/files/" },
  );
  const { window } = dom;
  const prev = {
    window: globalThis.window,
    document: globalThis.document,
    HTMLElement: globalThis.HTMLElement,
  };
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

    // Modal closed: setOverlay routes to shared body polite announcer
    remote.setOverlay("Paused during transfer…");
    const polite = window.document.getElementById("a11y-announce-polite");
    assert.ok(polite, "shared polite announcer should be mounted");
    assert.equal(polite.getAttribute("role"), "status");
    assert.equal(polite.getAttribute("aria-live"), "polite");
    assert.equal(polite.getAttribute("aria-atomic"), "true");
    await new Promise((r) => setTimeout(r, 70));
    assert.equal(polite.textContent, "Paused during transfer…");

    // Open modal: shared announcer mounts polite region inside <dialog> without local .live-modal-status
    await remote.openModal(window.document.getElementById("open"));
    const dialog = window.document.getElementById("live-screen-dialog");
    assert.ok(dialog, "live screen dialog should be created");
    assert.equal(
      dialog.querySelector(".live-modal-status"),
      null,
      "local .live-modal-status workaround must be removed",
    );
    const modalStatus = dialog.querySelector('[role="status"]');
    assert.ok(modalStatus, "shared modal role=status element should exist inside dialog");
    assert.equal(modalStatus.getAttribute("aria-live"), "polite");
    assert.equal(modalStatus.getAttribute("aria-atomic"), "true");
    assert.equal(modalStatus.hidden, false);
    await new Promise((r) => setTimeout(r, 70));
    assert.equal(modalStatus.textContent, "Connecting live screen…");
    // Shared body announcer must not be overwritten while modal is open
    assert.equal(polite.textContent, "Paused during transfer…");

    // Subsequent overlay updates while modal is open update modalStatus, not body announcer
    remote.setOverlay("Live screen unavailable");
    assert.equal(modalStatus.textContent, "Live screen unavailable");
    assert.equal(modalStatus.hidden, false);
    assert.equal(polite.textContent, "Paused during transfer…");

    // Closing modal clears and removes modalStatus and routes future overlays back to document.body
    remote.setOverlay("Paused during transfer…");
    assert.equal(modalStatus.textContent, "Paused during transfer…");
    remote.closeModal();
    assert.equal(modalStatus.textContent, "");
    assert.equal(dialog.querySelector('[role="status"]'), null);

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

function installMockCanvas(window, { fillCalls = [], blobPayload = "png-bytes" } = {}) {
  const proto = window.HTMLCanvasElement.prototype;
  const origGetContext = proto.getContext;
  const origToDataURL = proto.toDataURL;
  const origToBlob = proto.toBlob;

  proto.getContext = function getContext(type) {
    if (type !== "2d") return null;
    if (!this.__mockCtx) {
      this.__mockCtx = {
        fillStyle: "",
        imageSmoothingEnabled: true,
        createImageData: (w, h) => ({
          width: w,
          height: h,
          data: new Uint8ClampedArray(w * h * 4),
        }),
        putImageData: (img) => {
          this.__lastImageData = img;
        },
        clearRect: () => {
          this.__lastImageData = null;
        },
        fillRect: (x, y, w, h) => {
          fillCalls.push({ fillStyle: this.__mockCtx.fillStyle, x, y, w, h });
        },
        drawImage: () => {},
      };
    }
    return this.__mockCtx;
  };
  proto.toDataURL = function toDataURL() {
    return "data:image/png;base64,iVBORw0KGgo=";
  };
  proto.toBlob = function toBlob(cb, type = "image/png") {
    cb(blobPayload ? new Blob([blobPayload], { type }) : null);
  };

  return () => {
    proto.getContext = origGetContext;
    proto.toDataURL = origToDataURL;
    proto.toBlob = origToBlob;
  };
}

test("LCD_THEMES, custom ink decoding, and exportScaledPngBlob produce theme-accurate output", async () => {
  assert.deepEqual(Object.keys(LCD_THEMES).sort(), [
    "high-contrast",
    "monochrome",
    "orange",
    "white",
  ]);
  assert.equal(LCD_THEMES.orange.bg, "#ff8c29");
  assert.equal(LCD_THEMES.monochrome.bg, "#c5d1be");
  assert.equal(LCD_THEMES.white.bg, "#ffffff");
  assert.equal(LCD_THEMES["high-contrast"].bg, "#000000");
  assert.deepEqual(LCD_THEMES["high-contrast"].ink, [0xff, 0xff, 0xff, 0xff]);

  const frame = new Uint8Array(FRAME_BYTES);
  frame[0] = 0x01; // pixel (0, 0) active
  const hc = decodeFrameToRgba(
    frame,
    SCREEN_ORIENTATION.HORIZONTAL,
    null,
    LCD_THEMES["high-contrast"].ink,
  );
  assert.deepEqual([...hc.rgba.slice(0, 4)], [255, 255, 255, 255]);
  assert.deepEqual([...hc.rgba.slice(4, 8)], [0, 0, 0, 0]);

  const dom = new JSDOM(
    `<!doctype html><body><canvas id="c" width="128" height="64"></canvas></body>`,
    {
      url: "https://flipware-fw.dev/update/",
    },
  );
  const { window } = dom;
  const prev = {
    window: globalThis.window,
    document: globalThis.document,
    HTMLElement: globalThis.HTMLElement,
  };
  Object.assign(globalThis, { window, document: window.document, HTMLElement: window.HTMLElement });
  const fillCalls = [];
  const restoreCanvas = installMockCanvas(window, { fillCalls });

  try {
    const canvas = window.document.getElementById("c");
    assert.equal(
      renderScreenFrame(
        canvas,
        frame,
        SCREEN_ORIENTATION.HORIZONTAL,
        LCD_THEMES["high-contrast"].ink,
      ),
      true,
    );
    assert.deepEqual([...canvas.__lastImageData.data.slice(0, 4)], [255, 255, 255, 255]);

    const blob = await exportScaledPngBlob(canvas, 4, { bg: LCD_THEMES.orange.bg });
    assert.ok(blob instanceof Blob);
    assert.equal(blob.type, "image/png");
    assert.equal(fillCalls.at(-1)?.fillStyle, "#ff8c29");
    assert.equal(fillCalls.at(-1)?.w, 512);
    assert.equal(fillCalls.at(-1)?.h, 256);
  } finally {
    restoreCanvas();
    window.close();
    globalThis.window = prev.window;
    globalThis.document = prev.document;
    globalThis.HTMLElement = prev.HTMLElement;
  }
});

test("formatScreenshotFilename generates flipper-screen-YYYYMMDD-HHMMSS.png and savePng uses it with active theme bg", async () => {
  assert.equal(
    formatScreenshotFilename(new Date(2026, 0, 5, 9, 4, 7)),
    "flipper-screen-20260105-090407.png",
  );
  assert.equal(
    formatScreenshotFilename(new Date(2026, 11, 31, 23, 59, 58)),
    "flipper-screen-20261231-235958.png",
  );

  const dom = new JSDOM(
    `<!doctype html><body>
      <div class="lcd-screen"><canvas id="screen" width="128" height="64"></canvas></div>
      <select id="lcd-theme">
        <option value="monochrome">Monochrome</option>
        <option value="orange">Classic Orange</option>
        <option value="white">White</option>
        <option value="high-contrast">High Contrast</option>
      </select>
      <button id="save-png" type="button">Save PNG</button>
    </body>`,
    { url: "https://flipware-fw.dev/update/" },
  );
  const { window } = dom;
  const prev = {
    window: globalThis.window,
    document: globalThis.document,
    HTMLElement: globalThis.HTMLElement,
  };
  Object.assign(globalThis, { window, document: window.document, HTMLElement: window.HTMLElement });
  const fillCalls = [];
  const restoreCanvas = installMockCanvas(window, { fillCalls });

  let screenCb = null;
  const fakeSession = {
    closed: false,
    onScreenFrame: (cb) => {
      screenCb = cb;
      return () => {
        screenCb = null;
      };
    },
    startScreenStream: async () => {},
    stopScreenStream: async () => {},
    sendInputEvent: async () => {},
  };

  let clickedDownload = null;
  const origClick = window.HTMLAnchorElement.prototype.click;
  window.HTMLAnchorElement.prototype.click = function () {
    clickedDownload = this.download;
  };

  const remote = createLiveScreenController({
    autoStream: true,
    inlineCanvas: window.document.getElementById("screen"),
    inlineSaveBtn: window.document.getElementById("save-png"),
    inlineThemeSelect: window.document.getElementById("lcd-theme"),
  });

  try {
    await remote.attachSession(fakeSession);
    screenCb({ data: new Uint8Array(FRAME_BYTES), orientation: SCREEN_ORIENTATION.HORIZONTAL });
    remote.setLcdTheme("orange");
    remote.savePng();

    assert.match(clickedDownload, /^flipper-screen-\d{8}-\d{6}\.png$/);
    assert.equal(fillCalls.at(-1)?.fillStyle, "#ff8c29");
  } finally {
    window.HTMLAnchorElement.prototype.click = origClick;
    restoreCanvas();
    remote.destroy();
    window.close();
    globalThis.window = prev.window;
    globalThis.document = prev.document;
    globalThis.HTMLElement = prev.HTMLElement;
  }
});

test("savePng respects custom getScreenshotFilename override", async () => {
  const dom = new JSDOM(
    `<!doctype html><body>
      <div class="lcd-screen"><canvas id="screen" width="128" height="64"></canvas></div>
    </body>`,
    { url: "https://flipware-fw.dev/asset-packs/" },
  );
  const { window } = dom;
  const prev = {
    window: globalThis.window,
    document: globalThis.document,
    HTMLElement: globalThis.HTMLElement,
  };
  Object.assign(globalThis, { window, document: window.document, HTMLElement: window.HTMLElement });
  const restoreCanvas = installMockCanvas(window);

  let screenCb = null;
  const fakeSession = {
    closed: false,
    onScreenFrame: (cb) => {
      screenCb = cb;
      return () => {
        screenCb = null;
      };
    },
    startScreenStream: async () => {},
    stopScreenStream: async () => {},
    sendInputEvent: async () => {},
  };

  let clickedDownload = null;
  const origClick = window.HTMLAnchorElement.prototype.click;
  window.HTMLAnchorElement.prototype.click = function () {
    clickedDownload = this.download;
  };

  const remote = createLiveScreenController({
    autoStream: true,
    inlineCanvas: window.document.getElementById("screen"),
    getScreenshotFilename: () => "flipper-screen.png",
  });

  try {
    await remote.attachSession(fakeSession);
    screenCb({ data: new Uint8Array(FRAME_BYTES), orientation: SCREEN_ORIENTATION.HORIZONTAL });
    remote.savePng();
    assert.equal(clickedDownload, "flipper-screen.png");
  } finally {
    window.HTMLAnchorElement.prototype.click = origClick;
    restoreCanvas();
    remote.destroy();
    window.close();
    globalThis.window = prev.window;
    globalThis.document = prev.document;
    globalThis.HTMLElement = prev.HTMLElement;
  }
});

test("copyPng writes PNG Blob via ClipboardItem, announces status, and handles unavailable/denied clipboard gracefully", async () => {
  const dom = new JSDOM(
    `<!doctype html><body>
      <div class="lcd-screen"><canvas id="screen" width="128" height="64"></canvas></div>
      <button id="open" type="button">Expand</button>
      <button id="copy-png" type="button" disabled>Copy PNG</button>
      <button id="save-png" type="button" disabled>Save PNG</button>
    </body>`,
    { url: "https://flipware-fw.dev/update/" },
  );
  const { window } = dom;
  const prev = {
    window: globalThis.window,
    document: globalThis.document,
    HTMLElement: globalThis.HTMLElement,
    ClipboardItem: globalThis.ClipboardItem,
    navigatorDesc: Object.getOwnPropertyDescriptor(globalThis, "navigator"),
  };
  Object.assign(globalThis, { window, document: window.document, HTMLElement: window.HTMLElement });
  const restoreCanvas = installMockCanvas(window);

  let screenCb = null;
  const fakeSession = {
    closed: false,
    onScreenFrame: (cb) => {
      screenCb = cb;
      return () => {
        screenCb = null;
      };
    },
    startScreenStream: async () => {},
    stopScreenStream: async () => {},
    sendInputEvent: async () => {},
  };

  class FakeClipboardItem {
    constructor(items) {
      this.items = items;
    }
  }

  let writtenItems = null;
  let clipboardImpl = {
    write: async (items) => {
      writtenItems = items;
    },
  };
  Object.defineProperty(globalThis, "navigator", {
    value: {
      get clipboard() {
        return clipboardImpl;
      },
    },
    configurable: true,
  });
  globalThis.ClipboardItem = FakeClipboardItem;

  const copyBtn = window.document.getElementById("copy-png");
  const openBtn = window.document.getElementById("open");
  const remote = createLiveScreenController({
    autoStream: true,
    inlineCanvas: window.document.getElementById("screen"),
    inlineCopyBtn: copyBtn,
    inlineSaveBtn: window.document.getElementById("save-png"),
    triggerBtn: openBtn,
  });

  try {
    await remote.attachSession(fakeSession);
    assert.equal(copyBtn.disabled, true, "Copy PNG stays disabled before first frame");
    screenCb({ data: new Uint8Array(FRAME_BYTES), orientation: SCREEN_ORIENTATION.HORIZONTAL });
    assert.equal(copyBtn.disabled, false, "Copy PNG enables once a frame arrives");

    // 1. Inline copy success announces via shared polite live region
    const okInline = await remote.copyPng();
    assert.equal(okInline, true);
    assert.equal(writtenItems.length, 1);
    assert.ok(writtenItems[0] instanceof FakeClipboardItem);
    assert.ok(writtenItems[0].items["image/png"] instanceof Blob);
    await new Promise((r) => setTimeout(r, 70));
    assert.equal(
      window.document.getElementById("a11y-announce-polite")?.textContent,
      "Screenshot copied to clipboard.",
    );

    // 2. Modal copy success announces via shared modal polite live region
    await remote.openModal(openBtn);
    const dialog = remote.modal;
    assert.equal(dialog.querySelector(".live-modal-status"), null);
    const modalStatus = dialog.querySelector('[data-a11y-announce="polite"]');
    assert.ok(modalStatus, "shared modal polite live region should exist inside dialog");
    const modalCopyBtn = dialog.querySelector(".live-modal-copy");
    assert.equal(modalCopyBtn.disabled, false);

    writtenItems = null;
    const okModal = await remote.copyPng();
    assert.equal(okModal, true);
    assert.equal(writtenItems.length, 1);
    await new Promise((r) => setTimeout(r, 70));
    assert.equal(modalStatus.textContent, "Screenshot copied to clipboard.");

    // 3. Clipboard write denied/rejected -> fallback message directing to Save PNG, no throw
    clipboardImpl = {
      write: async () => {
        throw new Error("Permission denied");
      },
    };
    const denied = await remote.copyPng();
    assert.equal(denied, false);
    assert.match(modalStatus.textContent, /Save PNG/);

    // 4. Clipboard API unavailable -> fallback message directing to Save PNG, no throw
    clipboardImpl = undefined;
    const unavail = await remote.copyPng();
    assert.equal(unavail, false);
    assert.match(modalStatus.textContent, /Save PNG/);
  } finally {
    restoreCanvas();
    remote.destroy();
    window.close();
    globalThis.window = prev.window;
    globalThis.document = prev.document;
    globalThis.HTMLElement = prev.HTMLElement;
    globalThis.ClipboardItem = prev.ClipboardItem;
    if (prev.navigatorDesc) Object.defineProperty(globalThis, "navigator", prev.navigatorDesc);
  }
});

test("modal Ctrl+C and Cmd+C copy screenshot unless text is selected, focus is on a form control, or modal is closed", async () => {
  const dom = new JSDOM(
    `<!doctype html><body>
      <div class="lcd-screen"><canvas id="screen" width="128" height="64"></canvas></div>
      <button id="open" type="button">Expand</button>
    </body>`,
    { url: "https://flipware-fw.dev/update/" },
  );
  const { window } = dom;
  const prev = {
    window: globalThis.window,
    document: globalThis.document,
    HTMLElement: globalThis.HTMLElement,
    ClipboardItem: globalThis.ClipboardItem,
    navigatorDesc: Object.getOwnPropertyDescriptor(globalThis, "navigator"),
  };
  Object.assign(globalThis, { window, document: window.document, HTMLElement: window.HTMLElement });
  const restoreCanvas = installMockCanvas(window);

  let screenCb = null;
  const fakeSession = {
    closed: false,
    onScreenFrame: (cb) => {
      screenCb = cb;
      return () => {
        screenCb = null;
      };
    },
    startScreenStream: async () => {},
    stopScreenStream: async () => {},
    sendInputEvent: async () => {},
  };

  let writeCount = 0;
  Object.defineProperty(globalThis, "navigator", {
    value: {
      clipboard: {
        write: async () => {
          writeCount++;
        },
      },
    },
    configurable: true,
  });
  globalThis.ClipboardItem = class {
    constructor(items) {
      this.items = items;
    }
  };

  const openBtn = window.document.getElementById("open");
  const remote = createLiveScreenController({
    autoStream: true,
    inlineCanvas: window.document.getElementById("screen"),
    triggerBtn: openBtn,
  });

  try {
    await remote.attachSession(fakeSession);
    screenCb({ data: new Uint8Array(FRAME_BYTES), orientation: SCREEN_ORIENTATION.HORIZONTAL });

    // Modal closed: Ctrl+C is not intercepted
    const closedEv = new window.KeyboardEvent("keydown", {
      key: "c",
      ctrlKey: true,
      bubbles: true,
      cancelable: true,
    });
    window.document.body.dispatchEvent(closedEv);
    await new Promise((r) => setTimeout(r, 10));
    assert.equal(closedEv.defaultPrevented, false);
    assert.equal(writeCount, 0);

    // Modal open: Ctrl+C and Cmd+C copy screenshot
    await remote.openModal(openBtn);
    const dialog = remote.modal;
    const bezel = dialog.querySelector(".live-modal-bezel");
    bezel.focus();

    const ctrlEv = new window.KeyboardEvent("keydown", {
      key: "c",
      ctrlKey: true,
      bubbles: true,
      cancelable: true,
    });
    bezel.dispatchEvent(ctrlEv);
    await new Promise((r) => setTimeout(r, 10));
    assert.equal(ctrlEv.defaultPrevented, true);
    assert.equal(writeCount, 1);

    const cmdEv = new window.KeyboardEvent("keydown", {
      key: "C",
      metaKey: true,
      bubbles: true,
      cancelable: true,
    });
    bezel.dispatchEvent(cmdEv);
    await new Promise((r) => setTimeout(r, 10));
    assert.equal(cmdEv.defaultPrevented, true);
    assert.equal(writeCount, 2);

    // Focused form control (<select>): Ctrl+C is not intercepted
    const themeSelect = dialog.querySelector(".live-modal-theme");
    themeSelect.focus();
    const selectEv = new window.KeyboardEvent("keydown", {
      key: "c",
      ctrlKey: true,
      bubbles: true,
      cancelable: true,
    });
    themeSelect.dispatchEvent(selectEv);
    await new Promise((r) => setTimeout(r, 10));
    assert.equal(selectEv.defaultPrevented, false);
    assert.equal(writeCount, 2);

    // Non-empty text selection: Cmd+C is not intercepted
    bezel.focus();
    const origGetSelection = window.getSelection;
    window.getSelection = () => ({ toString: () => "selected text" });
    const selEv = new window.KeyboardEvent("keydown", {
      key: "c",
      metaKey: true,
      bubbles: true,
      cancelable: true,
    });
    bezel.dispatchEvent(selEv);
    await new Promise((r) => setTimeout(r, 10));
    window.getSelection = origGetSelection;
    assert.equal(selEv.defaultPrevented, false);
    assert.equal(writeCount, 2);
  } finally {
    restoreCanvas();
    remote.destroy();
    window.close();
    globalThis.window = prev.window;
    globalThis.document = prev.document;
    globalThis.HTMLElement = prev.HTMLElement;
    globalThis.ClipboardItem = prev.ClipboardItem;
    if (prev.navigatorDesc) Object.defineProperty(globalThis, "navigator", prev.navigatorDesc);
  }
});

test("LCD theme persists in localStorage under flipware_lcd_theme and falls back to monochrome on unknown values or storage errors", async () => {
  const dom = new JSDOM(
    `<!doctype html><body>
      <div id="inline-screen" class="lcd-screen"><canvas id="screen" width="128" height="64"></canvas></div>
      <select id="lcd-theme">
        <option value="monochrome">Monochrome</option>
        <option value="orange">Classic Orange</option>
        <option value="white">White</option>
        <option value="high-contrast">High Contrast</option>
      </select>
      <button id="open" type="button">Expand</button>
    </body>`,
    { url: "https://flipware-fw.dev/update/" },
  );
  const { window } = dom;
  const prev = {
    window: globalThis.window,
    document: globalThis.document,
    HTMLElement: globalThis.HTMLElement,
  };
  Object.assign(globalThis, { window, document: window.document, HTMLElement: window.HTMLElement });
  const restoreCanvas = installMockCanvas(window);

  const fakeSession = {
    closed: false,
    onScreenFrame: () => () => {},
    startScreenStream: async () => {},
    stopScreenStream: async () => {},
    sendInputEvent: async () => {},
  };

  try {
    // 1. Unknown stored value falls back to monochrome
    window.localStorage.setItem(LCD_THEME_STORAGE_KEY, "neon-purple");
    const inlineScreen = window.document.getElementById("inline-screen");
    const inlineSelect = window.document.getElementById("lcd-theme");
    const openBtn = window.document.getElementById("open");

    const remote1 = createLiveScreenController({
      inlineCanvas: window.document.getElementById("screen"),
      inlineThemeSelect: inlineSelect,
      triggerBtn: openBtn,
    });
    assert.equal(remote1.lcdTheme, DEFAULT_LCD_THEME);
    assert.equal(inlineScreen.getAttribute("data-lcd-theme"), "monochrome");
    assert.equal(inlineSelect.value, "monochrome");

    // 2. Changing inline select persists and syncs to modal
    await remote1.attachSession(fakeSession);
    inlineSelect.value = "high-contrast";
    inlineSelect.dispatchEvent(new window.Event("change", { bubbles: true }));
    assert.equal(remote1.lcdTheme, "high-contrast");
    assert.equal(window.localStorage.getItem(LCD_THEME_STORAGE_KEY), "high-contrast");
    assert.equal(inlineScreen.getAttribute("data-lcd-theme"), "high-contrast");

    await remote1.openModal(openBtn);
    const modalScreen = remote1.modal.querySelector(".live-modal-screen");
    const modalSelect = remote1.modal.querySelector(".live-modal-theme");
    assert.equal(modalScreen.getAttribute("data-lcd-theme"), "high-contrast");
    assert.equal(modalSelect.value, "high-contrast");

    // 3. Changing modal select persists and syncs back to inline
    modalSelect.value = "orange";
    modalSelect.dispatchEvent(new window.Event("change", { bubbles: true }));
    assert.equal(remote1.lcdTheme, "orange");
    assert.equal(window.localStorage.getItem(LCD_THEME_STORAGE_KEY), "orange");
    assert.equal(inlineScreen.getAttribute("data-lcd-theme"), "orange");
    assert.equal(inlineSelect.value, "orange");
    remote1.destroy();

    // 4. New controller restores persisted theme
    const remote2 = createLiveScreenController({
      inlineCanvas: window.document.getElementById("screen"),
      inlineThemeSelect: inlineSelect,
    });
    assert.equal(remote2.lcdTheme, "orange");
    assert.equal(inlineScreen.getAttribute("data-lcd-theme"), "orange");
    remote2.destroy();

    // 5. Private browsing (localStorage throws) falls back cleanly to monochrome
    Object.defineProperty(window, "localStorage", {
      get() {
        throw new Error("SecurityError: storage disabled");
      },
      configurable: true,
    });
    const remote3 = createLiveScreenController({
      inlineCanvas: window.document.getElementById("screen"),
      inlineThemeSelect: inlineSelect,
    });
    assert.equal(remote3.lcdTheme, "monochrome");
    assert.doesNotThrow(() => remote3.setLcdTheme("white"));
    assert.equal(remote3.lcdTheme, "white");
    remote3.destroy();
  } finally {
    restoreCanvas();
    window.close();
    globalThis.window = prev.window;
    globalThis.document = prev.document;
    globalThis.HTMLElement = prev.HTMLElement;
  }
});

test("decodeFrameToRgba fills optional RGBA background and keeps transparent default when omitted", () => {
  const frame = new Uint8Array(FRAME_BYTES);
  frame[0] = 0x01; // pixel (0, 0) active

  // Default behavior: inactive pixel (1, 0) is transparent [0, 0, 0, 0].
  const defaultOut = decodeFrameToRgba(frame, SCREEN_ORIENTATION.HORIZONTAL);
  assert.deepEqual([...defaultOut.rgba.slice(0, 4)], [0x11, 0x11, 0x11, 0xff]);
  assert.deepEqual([...defaultOut.rgba.slice(4, 8)], [0, 0, 0, 0]);

  // Explicit RGBA background fills inactive pixels while active pixels use ink.
  const forcedOut = decodeFrameToRgba(
    frame,
    SCREEN_ORIENTATION.HORIZONTAL,
    null,
    [255, 255, 255, 255],
    [16, 24, 32, 255],
  );
  assert.deepEqual([...forcedOut.rgba.slice(0, 4)], [255, 255, 255, 255]);
  assert.deepEqual([...forcedOut.rgba.slice(4, 8)], [16, 24, 32, 255]);

  // Reusing the same output buffer without bg resets inactive pixels back to transparent.
  decodeFrameToRgba(
    frame,
    SCREEN_ORIENTATION.HORIZONTAL,
    forcedOut.rgba,
    LCD_THEMES.monochrome.ink,
  );
  assert.deepEqual([...forcedOut.rgba.slice(0, 4)], [0x11, 0x11, 0x11, 0xff]);
  assert.deepEqual([...forcedOut.rgba.slice(4, 8)], [0, 0, 0, 0]);
});

test("parseCssColorToRgba and resolveForcedColorsPalette parse system colors and fall back safely", () => {
  assert.deepEqual(parseCssColorToRgba("rgb(255, 255, 255)"), [255, 255, 255, 255]);
  assert.deepEqual(parseCssColorToRgba("rgba(10, 20, 30, 0.5)"), [10, 20, 30, 128]);
  assert.deepEqual(parseCssColorToRgba("rgb(12 34 56 / 100%)"), [12, 34, 56, 255]);
  assert.deepEqual(parseCssColorToRgba("#0f8"), [0, 255, 136, 255]);
  assert.equal(parseCssColorToRgba("CanvasText"), null);
  assert.equal(parseCssColorToRgba("Canvas"), null);
  assert.equal(parseCssColorToRgba(""), null);

  const dom = new JSDOM("<!doctype html><body></body>", {
    url: "https://flipware-fw.dev/update/",
  });
  const { window } = dom;
  let forcedActive = false;
  let prefersDark = false;
  window.matchMedia = (query) => ({
    media: query,
    matches:
      query === "(forced-colors: active)"
        ? forcedActive
        : query === "(prefers-color-scheme: dark)"
          ? prefersDark
          : false,
  });

  try {
    assert.equal(isForcedColorsActive(window), false);
    assert.equal(resolveForcedColorsPalette(window.document, window), null);

    // When forced-colors is active with computed rgb() values, resolver uses them.
    forcedActive = true;
    const origGetComputedStyle = window.getComputedStyle;
    window.getComputedStyle = (el) => {
      if (el?.style?.visibility === "hidden" && el?.style?.pointerEvents === "none") {
        return { color: "rgb(255, 255, 0)", backgroundColor: "rgb(0, 0, 128)" };
      }
      return origGetComputedStyle.call(window, el);
    };
    const resolved = resolveForcedColorsPalette(window.document, window);
    assert.deepEqual(resolved, {
      ink: [255, 255, 0, 255],
      bg: [0, 0, 128, 255],
      bgCss: "rgb(0, 0, 128)",
    });

    // When getComputedStyle returns unparsed system keywords (minimal DOMs), fall back safely.
    window.getComputedStyle = () => ({ color: "CanvasText", backgroundColor: "Canvas" });
    prefersDark = true;
    assert.deepEqual(resolveForcedColorsPalette(window.document, window), {
      ink: [255, 255, 255, 255],
      bg: [0, 0, 0, 255],
      bgCss: "rgb(0, 0, 0)",
    });

    prefersDark = false;
    assert.deepEqual(resolveForcedColorsPalette(window.document, window), {
      ink: [0, 0, 0, 255],
      bg: [255, 255, 255, 255],
      bgCss: "rgb(255, 255, 255)",
    });
  } finally {
    window.close();
  }
});

test("createLiveScreenController adapts inline/modal canvases and PNG export to forced-colors changes and cleans up listeners", async () => {
  const dom = new JSDOM(
    `<!doctype html><body>
      <div class="lcd-screen"><canvas id="screen" width="128" height="64"></canvas></div>
      <button id="open-modal" type="button">Live screen</button>
    </body>`,
    { url: "https://flipware-fw.dev/update/" },
  );
  const { window } = dom;
  const prev = {
    window: globalThis.window,
    document: globalThis.document,
    HTMLElement: globalThis.HTMLElement,
    navigator: globalThis.navigator,
    ClipboardItem: globalThis.ClipboardItem,
  };
  Object.assign(globalThis, { window, document: window.document, HTMLElement: window.HTMLElement });
  const fillCalls = [];
  const restoreCanvas = installMockCanvas(window, { fillCalls });

  const mediaState = {
    "(forced-colors: active)": false,
    "(prefers-color-scheme: dark)": false,
  };
  const listenersByQuery = new Map();
  const mqlByQuery = new Map();
  window.matchMedia = (query) => {
    if (!mqlByQuery.has(query)) {
      const listeners = new Set();
      listenersByQuery.set(query, listeners);
      mqlByQuery.set(query, {
        media: query,
        get matches() {
          return Boolean(mediaState[query]);
        },
        addEventListener(type, fn) {
          if (type === "change") listeners.add(fn);
        },
        removeEventListener(type, fn) {
          if (type === "change") listeners.delete(fn);
        },
      });
    }
    return mqlByQuery.get(query);
  };

  let systemInk = "rgb(255, 255, 255)";
  let systemBg = "rgb(0, 0, 0)";
  const origGetComputedStyle = window.getComputedStyle;
  window.getComputedStyle = (el) => {
    if (el?.style?.visibility === "hidden" && el?.style?.pointerEvents === "none") {
      return { color: systemInk, backgroundColor: systemBg };
    }
    return origGetComputedStyle.call(window, el);
  };

  let screenCb = null;
  const fakeSession = {
    closed: false,
    onScreenFrame: (cb) => {
      screenCb = cb;
      return () => {
        screenCb = null;
      };
    },
    startScreenStream: async () => {},
    stopScreenStream: async () => {},
    sendInputEvent: async () => {},
  };

  let clickedHref = null;
  const origClick = window.HTMLAnchorElement.prototype.click;
  window.HTMLAnchorElement.prototype.click = function () {
    clickedHref = this.href;
  };

  const clipboardWrites = [];
  Object.defineProperty(globalThis, "navigator", {
    value: {
      clipboard: {
        write: async (items) => {
          clipboardWrites.push(items);
        },
      },
    },
    configurable: true,
  });
  globalThis.ClipboardItem = class FakeClipboardItem {
    constructor(data) {
      this.data = data;
    }
  };

  const inlineCanvas = window.document.getElementById("screen");
  const openBtn = window.document.getElementById("open-modal");
  const remote = createLiveScreenController({
    autoStream: true,
    inlineCanvas,
    triggerBtn: openBtn,
  });

  const emitMediaChange = (query) => {
    for (const fn of [...(listenersByQuery.get(query) || [])]) {
      fn({ matches: mediaState[query], media: query });
    }
  };

  try {
    assert.equal(listenersByQuery.get("(forced-colors: active)")?.size, 1);
    assert.equal(listenersByQuery.get("(prefers-color-scheme: dark)")?.size, 1);

    await remote.attachSession(fakeSession);
    await remote.openModal(openBtn);
    const modalCanvas = remote.modal.querySelector(".live-modal-canvas");

    const frame = new Uint8Array(FRAME_BYTES);
    frame[0] = 0x01; // pixel (0, 0) active; pixel (1, 0) inactive
    screenCb({ data: frame, orientation: SCREEN_ORIENTATION.HORIZONTAL });

    // Normal mode: dark monochrome ink over transparent inactive pixels.
    assert.deepEqual([...inlineCanvas.__lastImageData.data.slice(0, 4)], [0x11, 0x11, 0x11, 0xff]);
    assert.deepEqual([...inlineCanvas.__lastImageData.data.slice(4, 8)], [0, 0, 0, 0]);
    assert.deepEqual([...modalCanvas.__lastImageData.data.slice(0, 4)], [0x11, 0x11, 0x11, 0xff]);
    assert.deepEqual([...modalCanvas.__lastImageData.data.slice(4, 8)], [0, 0, 0, 0]);

    // Enable dark forced-colors dynamically: both canvases re-render with CanvasText on Canvas.
    mediaState["(forced-colors: active)"] = true;
    mediaState["(prefers-color-scheme: dark)"] = true;
    systemInk = "rgb(255, 255, 255)";
    systemBg = "rgb(10, 12, 14)";
    emitMediaChange("(forced-colors: active)");

    assert.deepEqual([...inlineCanvas.__lastImageData.data.slice(0, 4)], [255, 255, 255, 255]);
    assert.deepEqual([...inlineCanvas.__lastImageData.data.slice(4, 8)], [10, 12, 14, 255]);
    assert.deepEqual([...modalCanvas.__lastImageData.data.slice(0, 4)], [255, 255, 255, 255]);
    assert.deepEqual([...modalCanvas.__lastImageData.data.slice(4, 8)], [10, 12, 14, 255]);

    // savePng and copyPng use the opaque resolved Canvas background in forced-colors mode.
    remote.savePng(inlineCanvas);
    assert.ok(clickedHref);
    assert.equal(fillCalls.at(-1)?.fillStyle, "rgb(10, 12, 14)");

    const copied = await remote.copyPng(modalCanvas);
    assert.equal(copied, true);
    assert.equal(clipboardWrites.length, 1);
    assert.equal(fillCalls.at(-1)?.fillStyle, "rgb(10, 12, 14)");

    // Switch to light forced-colors theme without reload: canvases re-render immediately.
    mediaState["(prefers-color-scheme: dark)"] = false;
    systemInk = "rgb(0, 0, 0)";
    systemBg = "rgb(255, 250, 239)";
    emitMediaChange("(prefers-color-scheme: dark)");

    assert.deepEqual([...inlineCanvas.__lastImageData.data.slice(0, 4)], [0, 0, 0, 255]);
    assert.deepEqual([...inlineCanvas.__lastImageData.data.slice(4, 8)], [255, 250, 239, 255]);
    assert.deepEqual([...modalCanvas.__lastImageData.data.slice(0, 4)], [0, 0, 0, 255]);
    assert.deepEqual([...modalCanvas.__lastImageData.data.slice(4, 8)], [255, 250, 239, 255]);

    // Disable forced-colors: restores normal LCD theme rendering.
    mediaState["(forced-colors: active)"] = false;
    emitMediaChange("(forced-colors: active)");
    assert.deepEqual([...inlineCanvas.__lastImageData.data.slice(0, 4)], [0x11, 0x11, 0x11, 0xff]);
    assert.deepEqual([...inlineCanvas.__lastImageData.data.slice(4, 8)], [0, 0, 0, 0]);

    // destroy() removes all media query listeners.
    remote.destroy();
    assert.equal(listenersByQuery.get("(forced-colors: active)")?.size, 0);
    assert.equal(listenersByQuery.get("(prefers-color-scheme: dark)")?.size, 0);
  } finally {
    window.HTMLAnchorElement.prototype.click = origClick;
    restoreCanvas();
    remote.destroy();
    window.close();
    globalThis.window = prev.window;
    globalThis.document = prev.document;
    globalThis.HTMLElement = prev.HTMLElement;
    Object.defineProperty(globalThis, "navigator", { value: prev.navigator, configurable: true });
    globalThis.ClipboardItem = prev.ClipboardItem;
  }
});

test("normalizeLcdTheme rejects prototype keys via Object.hasOwn and falls back to monochrome", () => {
  for (const theme of Object.keys(LCD_THEMES)) {
    assert.equal(normalizeLcdTheme(theme), theme);
  }
  for (const protoKey of ["toString", "__proto__", "constructor", "hasOwnProperty"]) {
    assert.equal(normalizeLcdTheme(protoKey), DEFAULT_LCD_THEME, protoKey);
  }
});

test("live modal: syncDisabled and pauseForBusy transfer focus from focused modal controls to .live-modal-close (and .live-modal-bezel fallback)", async () => {
  const dom = new JSDOM(
    `<!doctype html><body>
      <button id="open" type="button">Live screen</button>
      <button id="disconnect" type="button">Disconnect</button>
      <button id="connect" type="button" hidden>Connect</button>
      <button id="other" type="button">Other</button>
    </body>`,
    { url: "https://flipware-fw.dev/files/" },
  );
  const { window } = dom;
  const prev = {
    window: globalThis.window,
    document: globalThis.document,
    HTMLElement: globalThis.HTMLElement,
  };
  Object.assign(globalThis, { window, document: window.document, HTMLElement: window.HTMLElement });
  const restoreCanvas = installMockCanvas(window);

  let busy = false;
  let updating = false;
  let screenCb = null;
  const fakeSession = {
    closed: false,
    onScreenFrame: (cb) => {
      screenCb = cb;
      return () => {
        screenCb = null;
      };
    },
    startScreenStream: async () => {},
    stopScreenStream: async () => {},
    sendInputEvent: async () => {},
  };

  const openBtn = window.document.getElementById("open");
  const disconnectBtn = window.document.getElementById("disconnect");
  const connectBtn = window.document.getElementById("connect");
  const otherBtn = window.document.getElementById("other");

  const remote = createLiveScreenController({
    autoStream: false,
    keyboardOnlyWhenModalOpen: true,
    triggerBtn: openBtn,
    fallbackFocusEl: () => [disconnectBtn, connectBtn],
    isBusy: () => busy,
    isUpdating: () => updating,
  });

  try {
    await remote.attachSession(fakeSession);
    await remote.openModal(openBtn);
    screenCb({ data: new Uint8Array(FRAME_BYTES), orientation: SCREEN_ORIENTATION.HORIZONTAL });

    const dialog = remote.modal;
    const closeBtn = dialog.querySelector(".live-modal-close");
    const bezel = dialog.querySelector(".live-modal-bezel");
    const keyButtons = [...dialog.querySelectorAll(".live-modal-btn[data-key]")];
    const themeSelect = dialog.querySelector(".live-modal-theme");
    const rotateBtn = dialog.querySelector(".live-modal-rotate");
    const copyBtn = dialog.querySelector(".live-modal-copy");
    const saveBtn = dialog.querySelector(".live-modal-save");

    // 1. Locking keyButtons via pauseForBusy() moves focus to .live-modal-close.
    for (const btn of [keyButtons[0], keyButtons.at(-1)]) {
      busy = false;
      await remote.resumeAfterBusy();
      btn.focus();
      assert.equal(window.document.activeElement, btn);

      busy = true;
      await remote.pauseForBusy("Busy");
      assert.equal(btn.disabled, true);
      assert.equal(
        window.document.activeElement,
        closeBtn,
        `pauseForBusy must move focus from ${btn.dataset.key} to .live-modal-close`,
      );
      assert.notEqual(window.document.activeElement, window.document.body);
      assert.equal(bezel.getAttribute("aria-disabled"), "true");
    }

    // 2. Locking themeSelect, rotateBtn, copyBtn, saveBtn via syncDisabled() (isUpdating) moves focus to .live-modal-close.
    busy = false;
    await remote.resumeAfterBusy();
    screenCb({ data: new Uint8Array(FRAME_BYTES), orientation: SCREEN_ORIENTATION.HORIZONTAL });

    for (const [label, control] of [
      ["themeSelect", themeSelect],
      ["rotateBtn", rotateBtn],
      ["copyBtn", copyBtn],
      ["saveBtn", saveBtn],
    ]) {
      updating = false;
      remote.syncDisabled();
      assert.equal(control.disabled, false, `${label} should be enabled before locking`);
      control.focus();
      assert.equal(window.document.activeElement, control);

      updating = true;
      remote.syncDisabled();
      assert.equal(control.disabled, true, `${label} should be disabled while updating`);
      assert.equal(
        window.document.activeElement,
        closeBtn,
        `syncDisabled must move focus from ${label} to .live-modal-close`,
      );
      assert.notEqual(window.document.activeElement, window.document.body);
    }

    // 3. When .live-modal-close is unavailable, focus falls back to .live-modal-bezel (still focusable with aria-disabled="true").
    updating = false;
    remote.syncDisabled();
    closeBtn.hidden = true;
    keyButtons[0].focus();
    busy = true;
    remote.syncDisabled();
    assert.equal(keyButtons[0].disabled, true);
    assert.equal(window.document.activeElement, bezel);
    assert.equal(bezel.getAttribute("aria-disabled"), "true");
    closeBtn.hidden = false;

    // 4. Unrelated focused control is untouched when syncDisabled() runs.
    busy = false;
    remote.syncDisabled();
    otherBtn.focus();
    busy = true;
    remote.syncDisabled();
    assert.equal(window.document.activeElement, otherBtn);
  } finally {
    remote.destroy();
    restoreCanvas();
    window.close();
    globalThis.window = prev.window;
    globalThis.document = prev.document;
    globalThis.HTMLElement = prev.HTMLElement;
  }
});

test("inline controls on /update/: syncDisabled transfers focus to #screen-wrap or enabled page fallback and leaves unrelated focus intact", async () => {
  const dom = new JSDOM(
    `<!doctype html><body>
      <div id="screen-wrap" tabindex="0">
        <div class="lcd-screen"><canvas id="screen" width="128" height="64"></canvas></div>
      </div>
      <button class="remote-btn" data-key="UP" type="button">Up</button>
      <button class="remote-btn" data-key="OK" type="button">OK</button>
      <button id="copy-png" type="button">Copy PNG</button>
      <button id="save-png" type="button">Save PNG</button>
      <select id="lcd-theme">
        <option value="monochrome">Monochrome</option>
        <option value="orange">Classic Orange</option>
      </select>
      <button id="expand-screen" type="button">Expand</button>
      <button id="connect" type="button">Connect</button>
      <button id="other" type="button">Other</button>
    </body>`,
    { url: "https://flipware-fw.dev/update/" },
  );
  const { window } = dom;
  const prev = {
    window: globalThis.window,
    document: globalThis.document,
    HTMLElement: globalThis.HTMLElement,
  };
  Object.assign(globalThis, { window, document: window.document, HTMLElement: window.HTMLElement });
  const restoreCanvas = installMockCanvas(window);

  let busy = false;
  let updating = false;
  let screenCb = null;
  const fakeSession = {
    closed: false,
    onScreenFrame: (cb) => {
      screenCb = cb;
      return () => {
        screenCb = null;
      };
    },
    startScreenStream: async () => {},
    stopScreenStream: async () => {},
    sendInputEvent: async () => {},
  };

  const screenWrap = window.document.getElementById("screen-wrap");
  const inlineCanvas = window.document.getElementById("screen");
  const inlineButtons = [...window.document.querySelectorAll(".remote-btn")];
  const copyBtn = window.document.getElementById("copy-png");
  const saveBtn = window.document.getElementById("save-png");
  const themeSelect = window.document.getElementById("lcd-theme");
  const expandBtn = window.document.getElementById("expand-screen");
  const connectBtn = window.document.getElementById("connect");
  const otherBtn = window.document.getElementById("other");

  const remote = createLiveScreenController({
    autoStream: true,
    keyboardOnlyWhenModalOpen: false,
    inlineCanvas,
    inlineButtons,
    inlineCopyBtn: copyBtn,
    inlineSaveBtn: saveBtn,
    inlineThemeSelect: themeSelect,
    inlineKeyboardTarget: screenWrap,
    triggerBtn: expandBtn,
    fallbackFocusEl: () => [null, connectBtn],
    isBusy: () => busy,
    isUpdating: () => updating,
  });

  try {
    await remote.attachSession(fakeSession);
    screenCb({ data: new Uint8Array(FRAME_BYTES), orientation: SCREEN_ORIENTATION.HORIZONTAL });

    // Locking each inline control moves focus to #screen-wrap (inlineKeyboardTarget) with aria-disabled="true".
    for (const [label, control, lockFn] of [
      [
        "inlineButtons[0]",
        inlineButtons[0],
        () => {
          busy = true;
        },
      ],
      [
        "inlineCopyBtn",
        copyBtn,
        () => {
          updating = true;
        },
      ],
      [
        "inlineSaveBtn",
        saveBtn,
        () => {
          updating = true;
        },
      ],
      [
        "inlineThemeSelect",
        themeSelect,
        () => {
          updating = true;
        },
      ],
      [
        "triggerBtn",
        expandBtn,
        () => {
          busy = true;
        },
      ],
    ]) {
      busy = false;
      updating = false;
      remote.syncDisabled();
      assert.equal(control.disabled, false, `${label} should start enabled`);
      control.focus();
      assert.equal(window.document.activeElement, control);

      lockFn();
      remote.syncDisabled();
      assert.equal(control.disabled, true, `${label} should be disabled`);
      assert.equal(
        window.document.activeElement,
        screenWrap,
        `focus should move from ${label} to #screen-wrap`,
      );
      assert.equal(screenWrap.getAttribute("aria-disabled"), "true");
    }

    // When #screen-wrap is hidden, focus falls through to the enabled page fallback (#connect).
    busy = false;
    updating = false;
    remote.syncDisabled();
    screenWrap.hidden = true;
    inlineButtons[1].focus();
    busy = true;
    remote.syncDisabled();
    assert.equal(inlineButtons[1].disabled, true);
    assert.equal(window.document.activeElement, connectBtn);
    screenWrap.hidden = false;

    // Unrelated focused control is untouched.
    busy = false;
    remote.syncDisabled();
    otherBtn.focus();
    busy = true;
    remote.syncDisabled();
    assert.equal(window.document.activeElement, otherBtn);
  } finally {
    remote.destroy();
    restoreCanvas();
    window.close();
    globalThis.window = prev.window;
    globalThis.document = prev.document;
    globalThis.HTMLElement = prev.HTMLElement;
  }
});

test("connected-busy #live-screen-btn moves focus to #disconnect when #connect is hidden, and detachSession restores focus to visible #connect", async () => {
  const dom = new JSDOM(
    `<!doctype html><body>
      <button id="live-screen-btn" type="button">Live screen</button>
      <button id="disconnect" type="button">Disconnect</button>
      <button id="connect" type="button" hidden>Connect</button>
      <button id="other" type="button">Other</button>
    </body>`,
    { url: "https://flipware-fw.dev/apps/" },
  );
  const { window } = dom;
  const prev = {
    window: globalThis.window,
    document: globalThis.document,
    HTMLElement: globalThis.HTMLElement,
  };
  Object.assign(globalThis, { window, document: window.document, HTMLElement: window.HTMLElement });
  const restoreCanvas = installMockCanvas(window);

  let busy = false;
  let connected = true;
  const fakeSession = {
    closed: false,
    onScreenFrame: () => () => {},
    startScreenStream: async () => {},
    stopScreenStream: async () => {},
    sendInputEvent: async () => {},
  };

  const liveScreenBtn = window.document.getElementById("live-screen-btn");
  const disconnectBtn = window.document.getElementById("disconnect");
  const connectBtn = window.document.getElementById("connect");
  const otherBtn = window.document.getElementById("other");

  // Verify both array and getter forms of fallbackFocusEl.
  for (const fallbackFocusEl of [() => [disconnectBtn, connectBtn], [disconnectBtn, connectBtn]]) {
    busy = false;
    connected = true;
    disconnectBtn.hidden = false;
    connectBtn.hidden = true;

    const remote = createLiveScreenController({
      autoStream: false,
      keyboardOnlyWhenModalOpen: true,
      triggerBtn: liveScreenBtn,
      fallbackFocusEl,
      isBusy: () => busy,
      onStateChange: () => {
        if (!connected) {
          disconnectBtn.hidden = true;
          connectBtn.hidden = false;
        }
      },
    });

    try {
      await remote.attachSession(fakeSession);
      assert.equal(liveScreenBtn.disabled, false);

      // 1. Connected & busy with #connect hidden: focusing #live-screen-btn moves focus to #disconnect.
      liveScreenBtn.focus();
      assert.equal(window.document.activeElement, liveScreenBtn);
      busy = true;
      await remote.pauseForBusy("Installing…");
      assert.equal(liveScreenBtn.disabled, true);
      assert.equal(
        window.document.activeElement,
        disconnectBtn,
        "connected-busy lock must transfer focus to #disconnect instead of hidden #connect or body",
      );
      assert.notEqual(window.document.activeElement, window.document.body);

      // 2. Resume, open modal, focus a modal control, then disconnect via detachSession():
      //    modal closes, onStateChange hides #disconnect and reveals #connect, focus lands on #connect.
      busy = false;
      await remote.resumeAfterBusy();
      await remote.openModal(liveScreenBtn);
      const okBtn = remote.modal.querySelector('.live-modal-btn[data-key="OK"]');
      okBtn.focus();
      assert.equal(window.document.activeElement, okBtn);

      connected = false;
      await remote.detachSession();
      assert.equal(remote.modalOpen, false);
      assert.equal(liveScreenBtn.disabled, true);
      assert.equal(
        window.document.activeElement,
        connectBtn,
        "detachSession must restore focus to visible #connect without dropping to body",
      );

      // 3. Unrelated focus is preserved on syncDisabled().
      otherBtn.focus();
      remote.syncDisabled();
      assert.equal(window.document.activeElement, otherBtn);
    } finally {
      remote.destroy();
    }
  }

  restoreCanvas();
  window.close();
  globalThis.window = prev.window;
  globalThis.document = prev.document;
  globalThis.HTMLElement = prev.HTMLElement;
});
