// Shared Flipper Zero live screen stream, hold-capable remote input state
// machine, and 4x expanded <dialog> modal for /update/, /files/, and
// /asset-packs/.
// SPDX-License-Identifier: GPL-3.0-or-later

import { INPUT_TYPE, SCREEN_ORIENTATION } from "./protobuf.js";
import {
  LCD_THEMES,
  renderScreenFrame,
  clearScreen,
  exportScaledPngDataUrl,
  exportScaledPngBlob,
  resolveForcedColorsPalette,
} from "./screen.js";
import { isFocusable, createDialogFocus, setDisabledWithFocus } from "./focus.js";
import { announcePolite } from "../a11y-announce.js";

export const LONG_PRESS_MS = 300;
export const REPEAT_INTERVAL_MS = 150;
export const LCD_THEME_STORAGE_KEY = "flipware_lcd_theme";
export const DEFAULT_LCD_THEME = "monochrome";

function pad2(n) {
  return String(n).padStart(2, "0");
}

export function formatScreenshotFilename(date = new Date()) {
  const d = date instanceof Date && !Number.isNaN(date.getTime()) ? date : new Date();
  const y = d.getFullYear();
  const m = pad2(d.getMonth() + 1);
  const day = pad2(d.getDate());
  const hh = pad2(d.getHours());
  const mm = pad2(d.getMinutes());
  const ss = pad2(d.getSeconds());
  return `flipper-screen-${y}${m}${day}-${hh}${mm}${ss}.png`;
}

export function normalizeLcdTheme(theme) {
  if (typeof theme === "string" && Object.hasOwn(LCD_THEMES, theme)) {
    return theme;
  }
  return DEFAULT_LCD_THEME;
}

function readSavedLcdTheme() {
  try {
    return normalizeLcdTheme(window.localStorage?.getItem(LCD_THEME_STORAGE_KEY));
  } catch {
    return DEFAULT_LCD_THEME;
  }
}

function saveLcdTheme(theme) {
  try {
    window.localStorage?.setItem(LCD_THEME_STORAGE_KEY, theme);
  } catch {
    /* ignore storage errors (e.g. private browsing) */
  }
}

function hasSelectedText() {
  try {
    const sel = window.getSelection && window.getSelection();
    if (!sel) return false;
    if (typeof sel.toString === "function") return sel.toString().length > 0;
    return String(sel).length > 0;
  } catch {
    return false;
  }
}

export const REMOTE_KEY_MAP = Object.freeze({
  ArrowUp: "UP",
  ArrowDown: "DOWN",
  ArrowLeft: "LEFT",
  ArrowRight: "RIGHT",
  w: "UP",
  W: "UP",
  s: "DOWN",
  S: "DOWN",
  a: "LEFT",
  A: "LEFT",
  d: "RIGHT",
  D: "RIGHT",
  Enter: "OK",
  " ": "OK",
  Backspace: "BACK",
});

// 90-degree clockwise orientation cycle matching decodeFrameToRgba in screen.js.
const ROTATION_ORDER = [
  SCREEN_ORIENTATION.HORIZONTAL,
  SCREEN_ORIENTATION.VERTICAL,
  SCREEN_ORIENTATION.HORIZONTAL_FLIP,
  SCREEN_ORIENTATION.VERTICAL_FLIP,
];

export function rotateOrientation(orientation = SCREEN_ORIENTATION.HORIZONTAL, steps = 0) {
  const baseIdx = ROTATION_ORDER.indexOf(orientation);
  const idx = baseIdx >= 0 ? baseIdx : 0;
  const normalized = ((steps % 4) + 4) % 4;
  return ROTATION_ORDER[(idx + normalized) % 4];
}

export function mapKeyboardEventToKey(e, { allowEscape = false } = {}) {
  if (!e || typeof e.key !== "string") return null;
  if (allowEscape && e.key === "Escape") return "BACK";
  return REMOTE_KEY_MAP[e.key] || null;
}

export function isFormControl(el) {
  if (!el || !el.tagName) return false;
  const tag = el.tagName.toUpperCase();
  if (tag === "INPUT" || tag === "SELECT" || tag === "TEXTAREA") return true;
  if (el.isContentEditable) return true;
  return false;
}

// Serialized pointer/keyboard hold-input state machine:
// - press(): sends PRESS immediately; at 300ms sends LONG; every 150ms after sends REPEAT.
// - release(): if < 300ms sends SHORT then RELEASE; if >= 300ms sends RELEASE.
// - cancel(): clears timers and sends RELEASE so keys never stick.
// - tap(): sends PRESS, SHORT, RELEASE (for programmatic .click() / keyboard button activation).
export function createInputController({
  send,
  isEnabled = () => true,
  onError = () => {},
  longPressMs = LONG_PRESS_MS,
  repeatIntervalMs = REPEAT_INTERVAL_MS,
  setTimer = (fn, ms) => setTimeout(fn, ms),
  clearTimer = (id) => clearTimeout(id),
  setIntervalFn = (fn, ms) => setInterval(fn, ms),
  clearIntervalFn = (id) => clearInterval(id),
} = {}) {
  let queue = Promise.resolve();
  let active = null; // { key, source, longFired, longTimer, repeatTimer }

  function enqueue(key, type, { allowWhenDisabled = false } = {}) {
    queue = queue
      .catch(() => {})
      .then(async () => {
        if (!allowWhenDisabled && !isEnabled()) return;
        try {
          await send(key, type);
        } catch (e) {
          onError(key, e);
        }
      });
  }

  function clearHoldTimers(hold) {
    if (!hold) return;
    if (hold.longTimer !== null) {
      clearTimer(hold.longTimer);
      hold.longTimer = null;
    }
    if (hold.repeatTimer !== null) {
      clearIntervalFn(hold.repeatTimer);
      hold.repeatTimer = null;
    }
  }

  function cancel() {
    if (!active) return false;
    const held = active;
    active = null;
    clearHoldTimers(held);
    enqueue(held.key, INPUT_TYPE.RELEASE, { allowWhenDisabled: true });
    return true;
  }

  function press(key, source = "pointer") {
    if (!key || !isEnabled()) return false;
    if (active) {
      if (active.key === key && active.source === source) return false;
      cancel();
    }
    const hold = {
      key,
      source,
      longFired: false,
      longTimer: null,
      repeatTimer: null,
    };
    active = hold;
    enqueue(key, INPUT_TYPE.PRESS);
    hold.longTimer = setTimer(() => {
      if (active !== hold) return;
      hold.longTimer = null;
      if (!isEnabled()) {
        cancel();
        return;
      }
      hold.longFired = true;
      enqueue(key, INPUT_TYPE.LONG);
      hold.repeatTimer = setIntervalFn(() => {
        if (active !== hold) return;
        if (!isEnabled()) {
          cancel();
          return;
        }
        enqueue(key, INPUT_TYPE.REPEAT);
      }, repeatIntervalMs);
      if (hold.repeatTimer && typeof hold.repeatTimer.unref === "function") {
        hold.repeatTimer.unref();
      }
    }, longPressMs);
    if (hold.longTimer && typeof hold.longTimer.unref === "function") {
      hold.longTimer.unref();
    }
    return true;
  }

  function release(key, source) {
    if (!active) return false;
    if (key !== undefined && active.key !== key) return false;
    if (source !== undefined && active.source !== source) return false;
    const held = active;
    active = null;
    clearHoldTimers(held);
    if (!held.longFired) {
      enqueue(held.key, INPUT_TYPE.SHORT, { allowWhenDisabled: true });
    }
    enqueue(held.key, INPUT_TYPE.RELEASE, { allowWhenDisabled: true });
    return true;
  }

  function tap(key) {
    if (!key || !isEnabled()) return false;
    if (active) cancel();
    enqueue(key, INPUT_TYPE.PRESS);
    enqueue(key, INPUT_TYPE.SHORT);
    enqueue(key, INPUT_TYPE.RELEASE);
    return true;
  }

  function flush() {
    return queue.catch(() => {});
  }

  function isHolding() {
    return active !== null;
  }

  return { press, release, cancel, tap, flush, isHolding };
}

export function bindRemoteButton(btn, key, inputController) {
  let suppressNextClick = false;
  let pointerId = null;
  let keyboardHeld = false;

  const onPointerDown = (e) => {
    if (btn.disabled) return;
    if (typeof e.button === "number" && e.button !== 0) return;
    if (typeof e.preventDefault === "function") e.preventDefault();
    pointerId = typeof e.pointerId === "number" ? e.pointerId : null;
    if (pointerId !== null && typeof btn.setPointerCapture === "function") {
      try {
        btn.setPointerCapture(pointerId);
      } catch {
        /* ignore synthetic pointer events */
      }
    }
    if (inputController.press(key, "pointer")) {
      suppressNextClick = true;
    }
  };

  const onPointerUp = (e) => {
    if (pointerId !== null && typeof btn.releasePointerCapture === "function") {
      try {
        if (!btn.hasPointerCapture || btn.hasPointerCapture(pointerId)) {
          btn.releasePointerCapture(pointerId);
        }
      } catch {
        /* ignore */
      }
    }
    pointerId = null;
    inputController.release(key, "pointer");
  };

  const onPointerCancel = () => {
    pointerId = null;
    inputController.cancel();
  };

  const onLostPointerCapture = () => {
    if (pointerId !== null) {
      pointerId = null;
      inputController.cancel();
    }
  };

  const onKeydown = (e) => {
    if (e.metaKey || e.ctrlKey || e.altKey || e.shiftKey) return;
    if (e.key !== "Enter" && e.key !== " ") return;
    if (btn.disabled) return;
    if (typeof e.preventDefault === "function") e.preventDefault();
    if (e.repeat) return;
    if (inputController.press(key, "keyboard")) {
      suppressNextClick = true;
      keyboardHeld = true;
    }
  };

  const onKeyup = (e) => {
    if (e.key !== "Enter" && e.key !== " ") return;
    keyboardHeld = false;
    inputController.release(key, "keyboard");
  };

  const onBlur = () => {
    if (keyboardHeld) {
      keyboardHeld = false;
      suppressNextClick = false;
    }
    inputController.cancel();
  };

  const onClick = () => {
    if (suppressNextClick) {
      suppressNextClick = false;
      return;
    }
    if (btn.disabled) return;
    inputController.tap(key);
  };

  btn.addEventListener("pointerdown", onPointerDown);
  btn.addEventListener("pointerup", onPointerUp);
  btn.addEventListener("pointercancel", onPointerCancel);
  btn.addEventListener("lostpointercapture", onLostPointerCapture);
  btn.addEventListener("keydown", onKeydown);
  btn.addEventListener("keyup", onKeyup);
  btn.addEventListener("blur", onBlur);
  btn.addEventListener("click", onClick);

  return () => {
    btn.removeEventListener("pointerdown", onPointerDown);
    btn.removeEventListener("pointerup", onPointerUp);
    btn.removeEventListener("pointercancel", onPointerCancel);
    btn.removeEventListener("lostpointercapture", onLostPointerCapture);
    btn.removeEventListener("keydown", onKeydown);
    btn.removeEventListener("keyup", onKeyup);
    btn.removeEventListener("blur", onBlur);
    btn.removeEventListener("click", onClick);
  };
}

function queryOpenModalDialog() {
  try {
    return document.querySelector("dialog:modal");
  } catch {
    return null;
  }
}

function createModalDom() {
  const dialog = document.createElement("dialog");
  dialog.id = "live-screen-dialog";
  dialog.className = "modal live-screen-modal";
  dialog.setAttribute("aria-labelledby", "live-screen-title");

  dialog.innerHTML = `
    <div class="live-modal-header">
      <h2 id="live-screen-title" class="modal-title">Live Flipper screen</h2>
      <button type="button" class="btn btn-sm live-modal-close">Close</button>
    </div>
    <div class="lcd-bezel live-modal-bezel" tabindex="0" role="group" aria-label="Flipper Zero live screen" aria-describedby="live-screen-hint">
      <div class="lcd-screen live-modal-screen">
        <canvas class="live-modal-canvas" width="128" height="64" role="img" aria-label="Live Flipper Zero screen"></canvas>
        <div class="lcd-overlay live-modal-overlay" hidden>
          <span class="live-modal-overlay-text"></span>
        </div>
      </div>
    </div>
    <div class="live-modal-controls">
      <div class="live-modal-pad">
        <div class="live-modal-keys" role="group" aria-label="Flipper remote controls">
          <button type="button" class="live-modal-btn" data-key="UP" aria-label="Up" title="Up (Arrow Up / W)">↑</button>
          <button type="button" class="live-modal-btn" data-key="DOWN" aria-label="Down" title="Down (Arrow Down / S)">↓</button>
          <button type="button" class="live-modal-btn" data-key="LEFT" aria-label="Left" title="Left (Arrow Left / A)">←</button>
          <button type="button" class="live-modal-btn" data-key="RIGHT" aria-label="Right" title="Right (Arrow Right / D)">→</button>
          <button type="button" class="live-modal-btn live-modal-ok" data-key="OK" title="OK (Enter / Space)">OK</button>
          <button type="button" class="live-modal-btn live-modal-back" data-key="BACK" title="Back (Backspace)">Back</button>
        </div>
        <p id="live-screen-hint" class="live-modal-hint">Focus the live screen to use Arrow keys, WASD, Enter, Space, or Backspace; press Tab to leave. Click buttons for short press or hold for long press &amp; repeat.</p>
      </div>
      <div class="live-modal-actions">
        <label class="sr-only" for="live-modal-theme">LCD color theme</label>
        <select id="live-modal-theme" class="live-modal-theme" aria-label="LCD color theme" title="LCD color theme">
          <option value="monochrome">Monochrome</option>
          <option value="orange">Classic Orange</option>
          <option value="white">White</option>
          <option value="high-contrast">High Contrast</option>
        </select>
        <button type="button" class="btn btn-sm live-modal-rotate" title="Rotate 90°">Rotate</button>
        <button type="button" class="btn btn-sm live-modal-copy" title="Copy PNG (Ctrl+C / Cmd+C)" disabled>Copy PNG</button>
        <button type="button" class="btn btn-sm live-modal-save" disabled>Save PNG</button>
      </div>
    </div>
  `;

  document.body.append(dialog);
  return {
    dialog,
    bezel: dialog.querySelector(".live-modal-bezel"),
    screen: dialog.querySelector(".live-modal-screen"),
    closeBtn: dialog.querySelector(".live-modal-close"),
    canvas: dialog.querySelector(".live-modal-canvas"),
    overlay: dialog.querySelector(".live-modal-overlay"),
    overlayText: dialog.querySelector(".live-modal-overlay-text"),
    keyButtons: [...dialog.querySelectorAll(".live-modal-btn[data-key]")],
    themeSelect: dialog.querySelector(".live-modal-theme"),
    rotateBtn: dialog.querySelector(".live-modal-rotate"),
    copyBtn: dialog.querySelector(".live-modal-copy"),
    saveBtn: dialog.querySelector(".live-modal-save"),
  };
}

// Shared live screen + remote controller for /update/, /files/, and /asset-packs/.
export function createLiveScreenController({
  autoStream = false,
  keyboardOnlyWhenModalOpen = true,
  inlineCanvas = null,
  inlineOverlay = null,
  inlineOverlayText = null,
  inlineButtons = [],
  inlineCopyBtn = null,
  inlineSaveBtn = null,
  inlineThemeSelect = null,
  inlineScreen = null,
  inlineKeyboardTarget = null,
  triggerBtn = null,
  fallbackFocusEl = null,
  isBusy = () => false,
  isUpdating = () => false,
  getScreenshotFilename = formatScreenshotFilename,
  log = () => {},
  onOverlay = () => {},
  onStateChange = () => {},
} = {}) {
  let session = null;
  let streaming = false;
  let unsubscribeScreen = null;
  let hasFrame = false;
  let lastFrame = null; // { data, orientation }
  let rotationSteps = 0;
  let lcdTheme = readSavedLcdTheme();
  let modalOpen = false;
  let closingModal = false;
  let modalDom = null;
  let returnFocusEl = null;
  const cleanups = [];
  function resolvePageFallbacks() {
    const resolved = typeof fallbackFocusEl === "function" ? fallbackFocusEl() : fallbackFocusEl;
    if (!resolved) return [];
    return Array.isArray(resolved) ? resolved.filter(Boolean) : [resolved];
  }

  const modalFocus = createDialogFocus({
    fallback: () => [triggerBtn, ...resolvePageFallbacks()],
  });
  const resolvedInlineScreen =
    inlineScreen ||
    (inlineCanvas && typeof inlineCanvas.closest === "function"
      ? inlineCanvas.closest(".lcd-screen")
      : null);

  function restoreModalFocus(preferredEl) {
    const candidates = [preferredEl, triggerBtn, ...resolvePageFallbacks()];
    for (const candidate of candidates) {
      if (isFocusable(candidate)) {
        candidate.focus();
        return true;
      }
    }
    return false;
  }

  const canSendInput = () => !!session && !session.closed && !isBusy() && !isUpdating();

  const input = createInputController({
    send: async (key, type) => {
      if (!session || session.closed) return;
      await session.sendInputEvent(key, type);
    },
    isEnabled: canSendInput,
    onError: (key, e) => log("warn", `Remote input ${key} failed: ${e.message}`),
  });

  for (const btn of inlineButtons) {
    if (btn && btn.dataset && btn.dataset.key) {
      cleanups.push(bindRemoteButton(btn, btn.dataset.key, input));
    }
  }

  function setOverlay(text) {
    const normalized = String(text ?? "").trim();
    if (inlineOverlay && inlineOverlayText) {
      inlineOverlayText.textContent = text || "";
      inlineOverlay.hidden = !text;
    }
    if (modalDom) {
      modalDom.overlayText.textContent = text || "";
      modalDom.overlay.hidden = !text;
    }
    if (normalized) {
      announcePolite(normalized);
      onOverlay(text);
    }
  }

  function activeTheme() {
    return LCD_THEMES[lcdTheme] || LCD_THEMES[DEFAULT_LCD_THEME];
  }

  function activeScreenColors() {
    const forced = resolveForcedColorsPalette();
    if (forced) {
      return {
        ink: forced.ink,
        bgRgba: forced.bg,
        exportBg: forced.bgCss,
      };
    }
    const theme = activeTheme();
    return {
      ink: theme.ink,
      bgRgba: null,
      exportBg: theme.bg,
    };
  }

  function announceStatus(message) {
    const normalized = String(message ?? "").trim();
    if (!normalized) return;
    announcePolite(normalized);
  }

  function applyLcdTheme(nextTheme, { persist = true } = {}) {
    lcdTheme = normalizeLcdTheme(nextTheme);
    if (persist) saveLcdTheme(lcdTheme);
    if (resolvedInlineScreen) {
      resolvedInlineScreen.setAttribute("data-lcd-theme", lcdTheme);
    }
    if (modalDom?.screen) {
      modalDom.screen.setAttribute("data-lcd-theme", lcdTheme);
    }
    if (inlineThemeSelect && inlineThemeSelect.value !== lcdTheme) {
      inlineThemeSelect.value = lcdTheme;
    }
    if (modalDom?.themeSelect && modalDom.themeSelect.value !== lcdTheme) {
      modalDom.themeSelect.value = lcdTheme;
    }
    if (lastFrame) {
      renderFrameToTargets(lastFrame);
    }
    return lcdTheme;
  }

  // Returns false when a target rejected the frame (short or unusable),
  // true when it was drawn, and null when there is nowhere to draw it.
  function renderFrameToTargets(frame) {
    if (!frame || !frame.data) return false;
    const { ink, bgRgba } = activeScreenColors();
    let result = null;
    if (inlineCanvas) {
      result =
        renderScreenFrame(inlineCanvas, frame.data, frame.orientation, ink, bgRgba) !== false;
    }
    if (modalDom && modalOpen) {
      const oriented = rotateOrientation(frame.orientation, rotationSteps);
      const ok = renderScreenFrame(modalDom.canvas, frame.data, oriented, ink, bgRgba) !== false;
      result = result === null ? ok : result && ok;
    }
    return result;
  }

  function syncDisabled() {
    const connected = !!session && !session.closed;
    const locked = !connected || isBusy() || isUpdating();
    const pageFallbacks = resolvePageFallbacks();
    const inlineFallbacks = inlineKeyboardTarget
      ? [inlineKeyboardTarget, ...pageFallbacks]
      : pageFallbacks;

    for (const btn of inlineButtons) {
      if (btn) setDisabledWithFocus(btn, locked, inlineFallbacks);
    }
    if (inlineKeyboardTarget) {
      if (locked) inlineKeyboardTarget.setAttribute("aria-disabled", "true");
      else inlineKeyboardTarget.removeAttribute("aria-disabled");
    }
    if (inlineCopyBtn) {
      setDisabledWithFocus(inlineCopyBtn, !connected || !hasFrame || isUpdating(), inlineFallbacks);
    }
    if (inlineSaveBtn) {
      setDisabledWithFocus(inlineSaveBtn, !connected || !hasFrame || isUpdating(), inlineFallbacks);
    }
    if (inlineThemeSelect) {
      setDisabledWithFocus(inlineThemeSelect, !connected || isUpdating(), inlineFallbacks);
    }
    if (triggerBtn) {
      setDisabledWithFocus(triggerBtn, locked, inlineFallbacks);
    }
    if (modalDom) {
      const modalFallbacks = [modalDom.closeBtn, modalDom.bezel, ...pageFallbacks];
      if (modalDom.bezel) {
        if (locked) modalDom.bezel.setAttribute("aria-disabled", "true");
        else modalDom.bezel.removeAttribute("aria-disabled");
      }
      for (const btn of modalDom.keyButtons) {
        setDisabledWithFocus(btn, locked, modalFallbacks);
      }
      setDisabledWithFocus(modalDom.themeSelect, !connected || isUpdating(), modalFallbacks);
      setDisabledWithFocus(
        modalDom.rotateBtn,
        !connected || !hasFrame || isUpdating(),
        modalFallbacks,
      );
      setDisabledWithFocus(
        modalDom.copyBtn,
        !connected || !hasFrame || isUpdating(),
        modalFallbacks,
      );
      setDisabledWithFocus(
        modalDom.saveBtn,
        !connected || !hasFrame || isUpdating(),
        modalFallbacks,
      );
    }
  }

  function savePng(canvasOverride = null) {
    if (!hasFrame || isUpdating()) return;
    const canvas = canvasOverride || (modalOpen && modalDom ? modalDom.canvas : inlineCanvas);
    if (!canvas) return;
    const url = exportScaledPngDataUrl(canvas, 4, { bg: activeScreenColors().exportBg });
    if (!url) return;
    const a = document.createElement("a");
    a.href = url;
    a.download =
      typeof getScreenshotFilename === "function"
        ? getScreenshotFilename()
        : formatScreenshotFilename();
    document.body.append(a);
    a.click();
    a.remove();
  }

  async function copyPng(canvasOverride = null) {
    if (!hasFrame || isUpdating()) return false;
    const canvas = canvasOverride || (modalOpen && modalDom ? modalDom.canvas : inlineCanvas);
    if (!canvas) return false;
    const clipboard = navigator?.clipboard;
    const ClipboardItemCtor = globalThis.ClipboardItem || window?.ClipboardItem;
    if (
      !clipboard ||
      typeof clipboard.write !== "function" ||
      typeof ClipboardItemCtor !== "function"
    ) {
      announceStatus("Clipboard image copy is unavailable in this browser. Use Save PNG instead.");
      return false;
    }
    const blob = await exportScaledPngBlob(canvas, 4, { bg: activeScreenColors().exportBg });
    if (!blob) {
      announceStatus("Could not copy screenshot to clipboard. Use Save PNG instead.");
      return false;
    }
    try {
      await clipboard.write([new ClipboardItemCtor({ "image/png": blob })]);
      announceStatus("Screenshot copied to clipboard.");
      return true;
    } catch (e) {
      announceStatus("Could not copy screenshot to clipboard. Use Save PNG instead.");
      log("warn", "Copy screenshot failed: " + (e?.message || e));
      return false;
    }
  }

  if (inlineCopyBtn) {
    const onInlineCopy = () => {
      copyPng(inlineCanvas);
    };
    inlineCopyBtn.addEventListener("click", onInlineCopy);
    cleanups.push(() => inlineCopyBtn.removeEventListener("click", onInlineCopy));
  }

  if (inlineSaveBtn) {
    const onInlineSave = () => savePng(inlineCanvas);
    inlineSaveBtn.addEventListener("click", onInlineSave);
    cleanups.push(() => inlineSaveBtn.removeEventListener("click", onInlineSave));
  }

  if (inlineThemeSelect) {
    const onInlineThemeChange = (e) => applyLcdTheme(e.target.value, { persist: true });
    inlineThemeSelect.addEventListener("change", onInlineThemeChange);
    cleanups.push(() => inlineThemeSelect.removeEventListener("change", onInlineThemeChange));
  }

  applyLcdTheme(lcdTheme, { persist: false });

  function ensureModal() {
    if (modalDom) return modalDom;
    modalDom = createModalDom();
    for (const btn of modalDom.keyButtons) {
      cleanups.push(bindRemoteButton(btn, btn.dataset.key, input));
    }
    modalDom.closeBtn.addEventListener("click", () => closeModal());
    modalDom.themeSelect.addEventListener("change", (e) =>
      applyLcdTheme(e.target.value, { persist: true }),
    );
    modalDom.rotateBtn.addEventListener("click", () => {
      rotationSteps = (rotationSteps + 1) % 4;
      modalDom.rotateBtn.setAttribute("aria-label", `Rotate (${rotationSteps * 90}°)`);
      if (lastFrame) renderFrameToTargets(lastFrame);
    });
    modalDom.copyBtn.addEventListener("click", () => {
      copyPng(modalDom.canvas);
    });
    modalDom.saveBtn.addEventListener("click", () => savePng(modalDom.canvas));
    modalDom.dialog.addEventListener("cancel", (e) => {
      e.preventDefault();
      closeModal();
    });
    modalDom.dialog.addEventListener("close", () => {
      if (modalOpen && !closingModal) finishModalClose();
    });
    modalDom.dialog.addEventListener("click", (e) => {
      if (e.target === modalDom.dialog) closeModal();
    });
    if (modalDom.bezel) {
      modalDom.bezel.addEventListener("blur", onBlur);
      cleanups.push(
        () => modalDom && modalDom.bezel && modalDom.bezel.removeEventListener("blur", onBlur),
      );
    }
    applyLcdTheme(lcdTheme, { persist: false });
    syncDisabled();
    return modalDom;
  }

  function resetStreamState({ clearCanvases = true, clearOverlay = true } = {}) {
    if (unsubscribeScreen) {
      unsubscribeScreen();
      unsubscribeScreen = null;
    }
    streaming = false;
    hasFrame = false;
    lastFrame = null;
    if (clearOverlay) setOverlay("");
    if (clearCanvases) {
      if (inlineCanvas) clearScreen(inlineCanvas);
      if (modalDom) clearScreen(modalDom.canvas);
    }
  }

  async function startStream(targetSession = session, { keepOverlay = false } = {}) {
    if (!targetSession || targetSession.closed) return false;
    if (streaming && session === targetSession) return true;
    resetStreamState({ clearCanvases: false, clearOverlay: !keepOverlay });
    streaming = true;
    unsubscribeScreen = targetSession.onScreenFrame((frame) => {
      if (session !== targetSession || !streaming || isUpdating()) return;
      const next = { data: frame.data, orientation: frame.orientation };
      // Only a frame that actually rendered counts, and only the first one
      // needs to clear the overlay and refresh the page (#255).
      if (renderFrameToTargets(next) === false) return;
      lastFrame = next;
      if (!hasFrame) {
        hasFrame = true;
        setOverlay("");
        syncDisabled();
        onStateChange();
      }
    });
    try {
      await targetSession.startScreenStream();
      return true;
    } catch (e) {
      resetStreamState({ clearCanvases: false });
      if (session === targetSession) setOverlay("Live screen unavailable");
      log("warn", "Live screen preview unavailable: " + e.message);
      syncDisabled();
      onStateChange();
      return false;
    }
  }

  async function stopStream(targetSession = session) {
    const wasStreaming = streaming;
    if (unsubscribeScreen) {
      unsubscribeScreen();
      unsubscribeScreen = null;
    }
    streaming = false;
    if (!wasStreaming || !targetSession || targetSession.closed) return;
    try {
      await targetSession.stopScreenStream();
    } catch (e) {
      log("warn", "Could not stop screen stream cleanly: " + e.message);
    }
  }

  async function openModal(opener = triggerBtn) {
    if (!session || session.closed || isBusy() || isUpdating()) return false;
    const dom = ensureModal();
    returnFocusEl = opener || triggerBtn || document.activeElement;
    modalOpen = true;
    modalFocus.open(dom.dialog, { trigger: returnFocusEl });
    if (lastFrame) {
      renderFrameToTargets(lastFrame);
      setOverlay("");
    } else if (!streaming) {
      setOverlay("Connecting live screen…");
    }
    syncDisabled();
    if (dom.closeBtn && typeof dom.closeBtn.focus === "function") {
      dom.closeBtn.focus();
    }
    if (!autoStream && !streaming) {
      await startStream(session, { keepOverlay: true });
    }
    return true;
  }

  function finishModalClose({ restoreFocus = true } = {}) {
    if (!modalOpen) return;
    modalOpen = false;
    input.cancel();
    const target = returnFocusEl;
    returnFocusEl = null;
    if (!autoStream) {
      stopStream(session);
      hasFrame = false;
      lastFrame = null;
      if (modalDom) clearScreen(modalDom.canvas);
    }
    syncDisabled();
    onStateChange();
    if (restoreFocus) {
      restoreModalFocus(target);
    }
  }

  function closeModal({ restoreFocus = true } = {}) {
    if (!modalOpen || closingModal) return;
    const dom = modalDom;
    closingModal = true;
    try {
      const restored = dom ? modalFocus.close(dom.dialog, { restoreFocus }) : false;
      finishModalClose({ restoreFocus: restoreFocus && !restored });
    } finally {
      closingModal = false;
    }
  }

  async function attachSession(nextSession) {
    session = nextSession;
    rotationSteps = 0;
    if (modalDom) {
      modalDom.rotateBtn.removeAttribute("aria-label");
    }
    syncDisabled();
    if (autoStream && nextSession) {
      await startStream(nextSession);
    }
  }

  async function detachSession() {
    const prev = session;
    const wasModalOpen = modalOpen;
    const active = document.activeElement;
    const focusWasInModal = !!(
      modalDom &&
      active &&
      (active === modalDom.dialog ||
        (typeof modalDom.dialog.contains === "function" && modalDom.dialog.contains(active)))
    );
    const savedReturnFocus = returnFocusEl;
    input.cancel();
    if (modalOpen) {
      modalOpen = false;
      returnFocusEl = null;
      if (modalDom) modalFocus.close(modalDom.dialog, { restoreFocus: false });
    }
    session = null;
    rotationSteps = 0;
    await stopStream(prev);
    resetStreamState({ clearCanvases: true });
    syncDisabled();
    onStateChange();
    if (wasModalOpen || focusWasInModal) {
      restoreModalFocus(savedReturnFocus);
    }
  }

  async function pauseForBusy(overlayText = "") {
    input.cancel();
    syncDisabled();
    if (overlayText) setOverlay(overlayText);
    await input.flush();
    await stopStream(session);
  }

  async function resumeAfterBusy() {
    syncDisabled();
    if (!session || session.closed || isBusy() || isUpdating()) return;
    if (autoStream || modalOpen) {
      if (!streaming) await startStream(session);
    }
  }

  function isTargetInside(container, target) {
    if (!container || !target) return false;
    return (
      target === container ||
      (typeof container.contains === "function" && container.contains(target))
    );
  }

  function isKeyboardCaptureAllowed(e) {
    if (!canSendInput()) return false;
    if (modalOpen) {
      return isTargetInside(modalDom && modalDom.bezel, e.target);
    }
    if (keyboardOnlyWhenModalOpen) return false;
    const openDialog = queryOpenModalDialog();
    if (openDialog && (!modalDom || openDialog !== modalDom.dialog)) return false;
    if (e.target && e.target.closest && e.target.closest("dialog")) return false;
    if (inlineKeyboardTarget) {
      if (!isTargetInside(inlineKeyboardTarget, e.target)) {
        return false;
      }
    }
    return true;
  }

  const onKeydown = (e) => {
    if (
      (e.metaKey || e.ctrlKey) &&
      !e.altKey &&
      !e.shiftKey &&
      typeof e.key === "string" &&
      e.key.toLowerCase() === "c"
    ) {
      if (
        modalOpen &&
        hasFrame &&
        !isUpdating() &&
        !isFormControl(e.target) &&
        !hasSelectedText()
      ) {
        e.preventDefault();
        if (!e.repeat) copyPng(modalDom?.canvas);
      }
      return;
    }
    if (e.metaKey || e.ctrlKey || e.altKey) return;
    const allowEscape = !modalOpen && !!inlineKeyboardTarget;
    const key = mapKeyboardEventToKey(e, { allowEscape });
    if (!key) return;
    if (!isKeyboardCaptureAllowed(e)) return;
    if (isFormControl(e.target)) return;
    if (
      (e.key === "Enter" || e.key === " ") &&
      e.target &&
      e.target.closest &&
      e.target.closest("button, a, summary")
    ) {
      return;
    }
    e.preventDefault();
    if (e.repeat) return;
    input.press(key, "keyboard");
  };

  const onKeyup = (e) => {
    const key = mapKeyboardEventToKey(e, { allowEscape: true });
    if (!key) return;
    input.release(key, "keyboard");
  };

  const onBlur = () => input.cancel();
  const onVisibilityChange = () => {
    if (document.hidden) input.cancel();
  };

  window.addEventListener("keydown", onKeydown);
  window.addEventListener("keyup", onKeyup);
  window.addEventListener("blur", onBlur);
  document.addEventListener("visibilitychange", onVisibilityChange);
  if (inlineKeyboardTarget) {
    inlineKeyboardTarget.addEventListener("blur", onBlur);
    cleanups.push(() => inlineKeyboardTarget.removeEventListener("blur", onBlur));
  }

  const matchMediaFn =
    typeof window !== "undefined" && typeof window.matchMedia === "function"
      ? window.matchMedia.bind(window)
      : typeof matchMedia === "function"
        ? matchMedia
        : null;
  if (matchMediaFn) {
    const onColorSchemeChange = () => {
      if (lastFrame) renderFrameToTargets(lastFrame);
    };
    for (const query of ["(forced-colors: active)", "(prefers-color-scheme: dark)"]) {
      try {
        const mql = matchMediaFn(query);
        if (mql && typeof mql.addEventListener === "function") {
          mql.addEventListener("change", onColorSchemeChange);
          cleanups.push(() => mql.removeEventListener("change", onColorSchemeChange));
        } else if (mql && typeof mql.addListener === "function") {
          mql.addListener(onColorSchemeChange);
          cleanups.push(() => {
            if (typeof mql.removeListener === "function") {
              mql.removeListener(onColorSchemeChange);
            }
          });
        }
      } catch {
        /* ignore in minimal test mocks */
      }
    }
  }

  function destroy() {
    input.cancel();
    window.removeEventListener("keydown", onKeydown);
    window.removeEventListener("keyup", onKeyup);
    window.removeEventListener("blur", onBlur);
    document.removeEventListener("visibilitychange", onVisibilityChange);
    for (const fn of cleanups) fn();
    if (modalDom && modalDom.dialog) modalDom.dialog.remove();
    modalDom = null;
  }

  return {
    input,
    attachSession,
    detachSession,
    startStream,
    stopStream,
    openModal,
    closeModal,
    pauseForBusy,
    resumeAfterBusy,
    syncDisabled,
    copyPng,
    savePng,
    setLcdTheme: (theme) => applyLcdTheme(theme, { persist: true }),
    setOverlay,
    destroy,
    get streaming() {
      return streaming;
    },
    get hasFrame() {
      return hasFrame;
    },
    get modalOpen() {
      return modalOpen;
    },
    get rotationSteps() {
      return rotationSteps;
    },
    get lcdTheme() {
      return lcdTheme;
    },
    get modal() {
      return modalDom ? modalDom.dialog : null;
    },
  };
}
