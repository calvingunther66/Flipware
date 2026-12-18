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
    const kd = new window.KeyboardEvent("keydown", { key: keyName, bubbles: true, cancelable: true });
    btn.dispatchEvent(kd);
    assert.equal(kd.defaultPrevented, true, `${JSON.stringify(keyName)} keydown should preventDefault`);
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
  btn.dispatchEvent(new window.KeyboardEvent("keydown", { key: "Enter", bubbles: true, cancelable: true }));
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
  const modKd = new window.KeyboardEvent("keydown", { key: "Enter", ctrlKey: true, bubbles: true, cancelable: true });
  btn.dispatchEvent(modKd);
  assert.equal(modKd.defaultPrevented, false);
  assert.equal(ctrl.isHolding(), false);

  unbind();
  window.close();
});

test("live modal: holding Enter or Space on .live-modal-btn[data-key='OK'] and .live-modal-bezel sends hold+repeat; Close/Rotate/Save stay native", async () => {
  const dom = new JSDOM(`<!doctype html><body><button id="open">Open</button><button id="connect">Connect</button></body>`, {
    url: "https://flipware-fw.dev/update/",
  });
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
  assert.equal(window.document.activeElement, dialog.querySelector(".live-modal-close"), "initial modal focus stays on Close");

  const okBtn = dialog.querySelector('.live-modal-btn[data-key="OK"]');
  for (const target of [okBtn, bezel]) {
    for (const keyName of ["Enter", " "]) {
      sent.length = 0;
      target.focus();
      target.dispatchEvent(new window.KeyboardEvent("keydown", { key: keyName, bubbles: true, cancelable: true }));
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
      const kd = new window.KeyboardEvent("keydown", { key: keyName, bubbles: true, cancelable: true });
      control.dispatchEvent(kd);
      assert.equal(kd.defaultPrevented, false, `${selector} should keep native ${JSON.stringify(keyName)}`);
      control.dispatchEvent(new window.KeyboardEvent("keyup", { key: keyName, bubbles: true }));
    }
  }
  await remote.input.flush();
  assert.deepEqual(sent, [], "Close/Rotate/Save PNG must send no Flipper input");

  remote.destroy();
  window.close();
});

test("live modal: scopes WASD and Arrow keyboard capture to focused .live-modal-bezel and links aria-describedby hint", async () => {
  const dom = new JSDOM(`<!doctype html><body><button id="open">Open</button><button id="connect">Connect</button></body>`, {
    url: "https://flipware-fw.dev/update/",
  });
  const { window } = dom;
  const prev = { window: globalThis.window, document: globalThis.document, HTMLElement: globalThis.HTMLElement };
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
    const blockedKeys = ["w", "W", "a", "A", "s", "S", "d", "D", "ArrowUp", "ArrowDown", "ArrowLeft", "ArrowRight"];
    const nonBezelTargets = [closeBtn, rotateBtn, saveBtn, ...dpadBtns, dialog];
    for (const target of nonBezelTargets) {
      if (typeof target.focus === "function") target.focus();
      for (const key of blockedKeys) {
        const kd = new window.KeyboardEvent("keydown", { key, bubbles: true, cancelable: true });
        target.dispatchEvent(kd);
        assert.equal(kd.defaultPrevented, false, `${key} on ${target.className || target.tagName} must not preventDefault`);
        target.dispatchEvent(new window.KeyboardEvent("keyup", { key, bubbles: true }));
      }
    }
    await remote.input.flush();
    assert.deepEqual(sent, [], "No Flipper inputs should fire when focus is outside .live-modal-bezel");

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
    const canvasKd = new window.KeyboardEvent("keydown", { key: "w", bubbles: true, cancelable: true });
    canvas.dispatchEvent(canvasKd);
    assert.equal(canvasKd.defaultPrevented, true, "descendant of .live-modal-bezel should allow capture");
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
    const holdKd = new window.KeyboardEvent("keydown", { key: "w", bubbles: true, cancelable: true });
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
    const afterBlurKd = new window.KeyboardEvent("keydown", { key: "d", bubbles: true, cancelable: true });
    closeBtn.dispatchEvent(afterBlurKd);
    assert.equal(afterBlurKd.defaultPrevented, false);
    await remote.input.flush();
    assert.deepEqual(sent, [], "character-key capture must stay inactive after leaving .live-modal-bezel");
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
  screenWrap.dispatchEvent(new window.KeyboardEvent("keydown", { key: "ArrowUp", bubbles: true, cancelable: true }));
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
  screenWrap.dispatchEvent(new window.KeyboardEvent("keydown", { key: "Enter", bubbles: true, cancelable: true }));
  screenWrap.dispatchEvent(new window.KeyboardEvent("keyup", { key: "Enter", bubbles: true }));
  await remote.input.flush();
  assert.equal(sent.length, 3, "non-modal #consent must not block inline keyboard capture");

  // Modal open (showModal): blocked.
  sent.length = 0;
  modalDialog = consent;
  screenWrap.dispatchEvent(new window.KeyboardEvent("keydown", { key: "Enter", bubbles: true, cancelable: true }));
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
  assert.equal(window.document.activeElement, connectBtn, "detachSession moves focus to #connect fallback");

  // Re-attach and detach while modal is closed and focus is on #other -> must not steal focus.
  await remote.attachSession(fakeSession);
  otherBtn.focus();
  await remote.detachSession();
  assert.equal(window.document.activeElement, otherBtn, "detachSession must not steal unrelated focus");

  remote.destroy();
  window.close();
});

test("setOverlay routes through shared announcePolite in both modal and inline modes without .live-modal-status", async () => {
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

    // Modal closed: setOverlay routes to shared body polite announcer
    remote.setOverlay("Paused during transfer…");
    const polite = window.document.getElementById("a11y-announce-polite");
    assert.ok(polite, "shared polite announcer should be mounted");
    assert.equal(polite.getAttribute("role"), "status");
    assert.equal(polite.getAttribute("aria-live"), "polite");
    assert.equal(polite.getAttribute("aria-atomic"), "true");
    assert.equal(polite.textContent, "Paused during transfer…");

    // Open modal: shared announcer mounts polite region inside <dialog> without local .live-modal-status
    await remote.openModal(window.document.getElementById("open"));
    const dialog = window.document.getElementById("live-screen-dialog");
    assert.ok(dialog, "live screen dialog should be created");
    assert.equal(dialog.querySelector(".live-modal-status"), null, "local .live-modal-status workaround must be removed");
    const modalStatus = dialog.querySelector('[role="status"]');
    assert.ok(modalStatus, "shared modal role=status element should exist inside dialog");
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
