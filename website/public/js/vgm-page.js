// Flipware /vgm/ WebSerial USB Display Viewer page controller.
// SPDX-License-Identifier: GPL-3.0-or-later

import {
  VGM_USB_FILTERS,
  VgmStreamParser,
  CAP_TEXT,
  CAP_BUTTONS,
  encodeRefresh,
  encodeKey,
  encodeClick,
  encodeWheel,
  encodeText,
  mapKeyboardEvent,
  mapTextEvent,
  mapPointerToFramebuffer,
} from "./vgm-protocol.js";
import { loadReleases } from "./releases-api.js";
import { transferFocus } from "./flipper/focus.js";
import { announcePolite } from "./a11y-announce.js";

const $ = (id) => document.getElementById(id);

const unsupportedEl = $("unsupported");
const statusEl = $("connection-status");
const fpsEl = $("vgm-fps");
const btnConnect = $("btn-connect");
const btnSwitchPort = $("btn-switch-port");
const btnDisconnect = $("btn-disconnect");
const btnRefresh = $("btn-refresh");
const btnCaptureKeys = $("btn-capture-keys");
const btnFullscreen = $("btn-fullscreen");
const scaleButtons = [...document.querySelectorAll(".scale-btn")];
const bezelEl = $("vgm-bezel");
const canvas = $("vgm-canvas");
const overlayEl = $("vgm-overlay");
const overlayText = $("vgm-overlay-text");
const overlayActionsEl = $("vgm-overlay-actions");
const btnOverlaySwitchPort = $("btn-overlay-switch-port");
const inputHint = $("input-hint");
const metaResolution = $("vgm-meta-resolution");
const metaLink = $("vgm-meta-link");
const metaStream = $("vgm-meta-stream");
const metaInput = $("vgm-meta-input");
const downloadUf2Link = $("vgm-download-uf2");
const uf2StatusEl = $("vgm-uf2-status");

const DEFAULT_W = 320;
const DEFAULT_H = 240;
const HANDSHAKE_TIMEOUT_MS = 5000;

let port = null;
let reader = null;
let writer = null;
let readLoopPromise = null;
let disconnecting = false;
let handshakeTimer = null;
let handshakeCompleted = false;
let handshakeTimedOut = false;
let pendingRefresh = false;
let currentScale = 2;
let fbWidth = DEFAULT_W;
let fbHeight = DEFAULT_H;
let paletteCount = 0;
let frameCount = 0;
let fpsWindowStart = 0;
let fps = 0;
let hasFrame = false;
let keyboardCaptured = false;

const ctx = canvas?.getContext ? canvas.getContext("2d") : null;
let imageData = null;
let pendingFrameId = null;
let pendingWidth = 0;
let pendingHeight = 0;
let pendingRgba = null;
let pendingDirtyMinY = -1;
let pendingDirtyMaxY = -1;

function setStatus(text, isError = false) {
  if (!statusEl) return;
  statusEl.textContent = text;
  statusEl.classList.toggle("bad", isError);
}

function updateCanvasScale(scale) {
  currentScale = scale;
  if (canvas) {
    canvas.style.width = `${fbWidth * scale}px`;
    canvas.style.aspectRatio = `${fbWidth} / ${fbHeight}`;
  }
  for (const btn of scaleButtons) {
    const active = Number(btn.getAttribute("data-scale")) === scale;
    btn.setAttribute("aria-pressed", active ? "true" : "false");
    btn.classList.toggle("is-active", active);
  }
}

function updateInputHint({ announce = false } = {}) {
  if (!inputHint) return;
  let hintText;
  if (!writer) {
    hintText = "Connect a Flipware VGM to stream mouse clicks, scroll wheel, and keyboard input.";
  } else if (keyboardCaptured) {
    hintText =
      "Keyboard captured: arrow, Enter, Esc, Tab, and Backspace keys and typed text stream to the VGM; hold Shift for a long press. Press Alt+Shift+E to release keyboard capture.";
  } else {
    hintText =
      "Keyboard not captured (Tab navigates the page). Click the screen, press Enter or Space, or use Capture keys to send keyboard input (Alt+Shift+E to release).";
  }
  inputHint.textContent = hintText;
  if (announce) announcePolite(hintText);
}

function setKeyboardCaptured(captured, { announce = false } = {}) {
  keyboardCaptured = Boolean(captured && writer);
  if (btnCaptureKeys) {
    btnCaptureKeys.setAttribute("aria-pressed", keyboardCaptured ? "true" : "false");
    btnCaptureKeys.classList.toggle("is-active", keyboardCaptured);
  }
  updateInputHint({ announce });
}

function syncFullscreenButton() {
  if (!btnFullscreen) return;
  const active = Boolean(document.fullscreenElement);
  btnFullscreen.setAttribute("aria-pressed", active ? "true" : "false");
  btnFullscreen.classList.toggle("is-active", active);
}

function clearHandshakeTimer() {
  if (handshakeTimer !== null) {
    clearTimeout(handshakeTimer);
    handshakeTimer = null;
  }
}

function setTimeoutRecoveryVisible(visible, { focusFallback = null } = {}) {
  handshakeTimedOut = Boolean(visible);
  if (!visible && focusFallback) {
    transferFocus(btnSwitchPort, focusFallback) ||
      transferFocus(btnOverlaySwitchPort, focusFallback);
  }
  if (btnSwitchPort) btnSwitchPort.hidden = !visible;
  if (overlayActionsEl) overlayActionsEl.hidden = !visible;
}

function handleHandshakeTimeout() {
  handshakeTimer = null;
  if (!port || disconnecting || handshakeCompleted) return;
  setKeyboardCaptured(false);
  if (btnRefresh) btnRefresh.disabled = true;
  if (btnCaptureKeys) btnCaptureKeys.disabled = true;
  setTimeoutRecoveryVisible(true);
  if (overlayEl) overlayEl.hidden = false;
  if (overlayText) {
    overlayText.textContent =
      "No display response after 5 seconds. Your Video Game Module exposes two USB-C ports. Pick the VGM Display port or verify Flipware VGM firmware.";
  }
  setStatus("No display signal — try the other USB-C port", true);
}

function updateControls(connected) {
  if (connected) {
    if (btnDisconnect) btnDisconnect.hidden = false;
    transferFocus(btnConnect, btnDisconnect);
    if (btnConnect) btnConnect.hidden = true;
    if (btnRefresh) btnRefresh.disabled = false;
    if (btnCaptureKeys) btnCaptureKeys.disabled = false;
    updateInputHint();
  } else {
    if (btnConnect) btnConnect.hidden = false;
    transferFocus(btnDisconnect, btnConnect) ||
      transferFocus(btnSwitchPort, btnConnect) ||
      transferFocus(btnOverlaySwitchPort, btnConnect) ||
      transferFocus(btnRefresh, btnConnect) ||
      transferFocus(btnCaptureKeys, btnConnect);
    if (btnDisconnect) btnDisconnect.hidden = true;
    if (btnSwitchPort) btnSwitchPort.hidden = true;
    if (overlayActionsEl) overlayActionsEl.hidden = true;
    if (btnRefresh) btnRefresh.disabled = true;
    if (btnCaptureKeys) btnCaptureKeys.disabled = true;
    setKeyboardCaptured(false);
  }
  if (overlayEl) overlayEl.hidden = connected && hasFrame;
  if (metaLink) {
    metaLink.textContent = connected ? "USB-C connected" : "Not connected";
  }
}

function renderFrame(width, height, rgba, dirtyMinY, dirtyMaxY) {
  if (!canvas || !ctx) return;
  let fullUpload = false;
  if (canvas.width !== width || canvas.height !== height) {
    canvas.width = width;
    canvas.height = height;
    fbWidth = width;
    fbHeight = height;
    imageData = null;
    updateCanvasScale(currentScale);
    fullUpload = true;
  }
  if (!imageData && typeof ctx.createImageData === "function") {
    imageData = ctx.createImageData(width, height);
    fullUpload = true;
  }
  if (!imageData || !imageData.data || typeof ctx.putImageData !== "function") return;

  let minY;
  let maxY;
  if (fullUpload || dirtyMinY === undefined || dirtyMaxY === undefined) {
    minY = 0;
    maxY = height - 1;
  } else {
    if (dirtyMinY < 0 || dirtyMaxY < dirtyMinY) return;
    minY = Math.max(0, Math.min(height - 1, dirtyMinY));
    maxY = Math.max(minY, Math.min(height - 1, dirtyMaxY));
  }

  const rowBytes = width * 4;
  const byteStart = minY * rowBytes;
  const byteEnd = (maxY + 1) * rowBytes;
  const dirtyHeight = maxY - minY + 1;
  if (byteStart === 0 && byteEnd === rgba.length) {
    imageData.data.set(rgba);
  } else {
    imageData.data.set(rgba.subarray(byteStart, byteEnd), byteStart);
  }
  ctx.putImageData(imageData, 0, 0, 0, minY, width, dirtyHeight);
}

function cancelPendingRender() {
  if (pendingFrameId !== null) {
    if (typeof globalThis.cancelAnimationFrame === "function") {
      globalThis.cancelAnimationFrame(pendingFrameId);
    }
    pendingFrameId = null;
  }
  pendingWidth = 0;
  pendingHeight = 0;
  pendingRgba = null;
  pendingDirtyMinY = -1;
  pendingDirtyMaxY = -1;
}

function flushPendingRender() {
  pendingFrameId = null;
  const width = pendingWidth;
  const height = pendingHeight;
  const rgba = pendingRgba;
  const minY = pendingDirtyMinY;
  const maxY = pendingDirtyMaxY;
  pendingDirtyMinY = -1;
  pendingDirtyMaxY = -1;
  if (!rgba || width <= 0 || height <= 0) return;
  renderFrame(width, height, rgba, minY, maxY);
}

function scheduleRender(width, height, rgba, dirtyMinY, dirtyMaxY) {
  const hasDirty = dirtyMinY >= 0 && dirtyMaxY >= dirtyMinY;
  const sizeChanged = pendingWidth !== width || pendingHeight !== height || !imageData;
  pendingWidth = width;
  pendingHeight = height;
  pendingRgba = rgba;
  if (sizeChanged) {
    pendingDirtyMinY = 0;
    pendingDirtyMaxY = height - 1;
  } else if (hasDirty) {
    if (pendingDirtyMinY < 0 || dirtyMinY < pendingDirtyMinY) {
      pendingDirtyMinY = dirtyMinY;
    }
    if (dirtyMaxY > pendingDirtyMaxY) {
      pendingDirtyMaxY = dirtyMaxY;
    }
  } else if (pendingDirtyMinY < 0) {
    return;
  }

  if (typeof globalThis.requestAnimationFrame === "function") {
    if (pendingFrameId === null) {
      pendingFrameId = globalThis.requestAnimationFrame(flushPendingRender);
    }
  } else {
    flushPendingRender();
  }
}

const parser = new VgmStreamParser({
  onHello({ width, height, paletteCount: count }) {
    handshakeCompleted = true;
    clearHandshakeTimer();
    if (handshakeTimedOut) {
      setTimeoutRecoveryVisible(false, { focusFallback: btnDisconnect });
      if (btnRefresh) btnRefresh.disabled = false;
      if (btnCaptureKeys) btnCaptureKeys.disabled = false;
    }
    fbWidth = width;
    fbHeight = height;
    paletteCount = count;
    if (canvas && (canvas.width !== width || canvas.height !== height)) {
      cancelPendingRender();
      canvas.width = width;
      canvas.height = height;
      imageData = null;
      updateCanvasScale(currentScale);
    }
    if (metaResolution) {
      metaResolution.textContent = `${width}×${height} (${count} colors)`;
    }
    if (fpsEl) fpsEl.textContent = "";
    setStatus(`Connected: Flipware VGM (${width}×${height})`);
  },
  onFrame({ seq, width, height, rgba, dirtyMinY, dirtyMaxY }) {
    const isFirstFrame = !hasFrame;
    const recoveredFromTimeout = handshakeTimedOut;
    handshakeCompleted = true;
    clearHandshakeTimer();
    if (recoveredFromTimeout) {
      setTimeoutRecoveryVisible(false, { focusFallback: btnDisconnect });
      if (btnRefresh) btnRefresh.disabled = false;
      if (btnCaptureKeys) btnCaptureKeys.disabled = false;
    }
    hasFrame = true;
    if (overlayEl) overlayEl.hidden = true;
    if (pendingRefresh || recoveredFromTimeout) {
      pendingRefresh = false;
      setStatus(`Connected: Flipware VGM (${width}×${height})`);
    }
    scheduleRender(width, height, rgba, dirtyMinY, dirtyMaxY);

    const now = Date.now();
    if (fpsWindowStart === 0) fpsWindowStart = now;
    frameCount++;
    const elapsed = now - fpsWindowStart;
    if (elapsed >= 500) {
      fps = Math.round((frameCount * 1000) / elapsed);
      frameCount = 0;
      fpsWindowStart = now;
      if (fpsEl) fpsEl.textContent = fps > 0 ? `· ${fps} FPS` : "";
      if (metaStream) {
        metaStream.textContent = `Streaming (frame #${seq})`;
      }
    } else if (isFirstFrame && metaStream) {
      metaStream.textContent = `Streaming (frame #${seq})`;
    }
  },
});

async function sendBytes(bytes) {
  if (!writer) return false;
  try {
    await writer.write(bytes);
    return true;
  } catch (err) {
    if (!disconnecting) {
      setStatus(`Write error: ${err?.message || err}`, true);
    }
    return false;
  }
}

async function disconnect(
  reasonText = "Not connected — plug in your VGM over USB-C",
  { isError = false } = {},
) {
  if (disconnecting) return;
  disconnecting = true;
  clearHandshakeTimer();
  cancelPendingRender();
  try {
    if (reader) {
      try {
        await reader.cancel();
      } catch {
        // Ignore cancel errors during teardown.
      }
      try {
        reader.releaseLock();
      } catch {
        // Ignore release errors.
      }
      reader = null;
    }
    if (readLoopPromise) {
      try {
        await readLoopPromise;
      } catch {
        // Ignore read loop shutdown errors.
      }
      readLoopPromise = null;
    }
    if (writer) {
      try {
        writer.releaseLock();
      } catch {
        // Ignore release errors.
      }
      writer = null;
    }
    if (port) {
      try {
        await port.close();
      } catch {
        // Ignore close errors.
      }
      port = null;
    }
  } finally {
    clearHandshakeTimer();
    cancelPendingRender();
    hasFrame = false;
    handshakeCompleted = false;
    handshakeTimedOut = false;
    pendingRefresh = false;
    fbWidth = DEFAULT_W;
    fbHeight = DEFAULT_H;
    paletteCount = 0;
    fps = 0;
    frameCount = 0;
    fpsWindowStart = 0;
    parser.resetBuffer();
    disconnecting = false;
    setKeyboardCaptured(false);
    updateControls(false);
    if (overlayText) {
      overlayText.textContent =
        "Connect your Video Game Module over USB-C and pick the VGM Display port.";
    }
    if (fpsEl) fpsEl.textContent = "";
    if (metaResolution) metaResolution.textContent = "Waiting for device";
    if (metaStream) metaStream.textContent = "Idle";
    setStatus(reasonText, isError);
  }
}

async function runReadLoop(activePort) {
  try {
    while (activePort.readable && !disconnecting) {
      reader = activePort.readable.getReader();
      try {
        while (true) {
          const { value, done } = await reader.read();
          if (done) break;
          if (value && value.length) {
            parser.feed(value);
          }
        }
      } finally {
        try {
          reader.releaseLock();
        } catch {
          // Ignore.
        }
        reader = null;
      }
      break;
    }
  } catch (err) {
    if (!disconnecting) {
      if (port === activePort) readLoopPromise = null;
      await disconnect(`Disconnected: ${err?.message || "USB port closed"}`, { isError: true });
      return;
    }
  }
  if (!disconnecting && port === activePort) {
    readLoopPromise = null;
    await disconnect("Disconnected — VGM USB port closed");
  }
}

async function connect() {
  if (!("serial" in navigator)) return;
  if (port) await disconnect();

  let selected;
  try {
    selected = await navigator.serial.requestPort({ filters: VGM_USB_FILTERS });
  } catch (err) {
    if (err?.name === "NotFoundError") {
      setStatus("No port selected — click Connect to choose the VGM Display port");
    } else {
      setStatus(`Could not open port picker: ${err?.message || err}`, true);
    }
    return;
  }

  try {
    setStatus("Opening VGM Display port…");
    await selected.open({ baudRate: 115200, bufferSize: 65536 });
    if (typeof selected.setSignals === "function") {
      await selected.setSignals({ dataTerminalReady: true, requestToSend: true });
    }
  } catch (err) {
    setStatus(`Could not open VGM port: ${err?.message || err}`, true);
    try {
      await selected.close();
    } catch {
      // Ignore.
    }
    return;
  }

  port = selected;
  writer = port.writable ? port.writable.getWriter() : null;
  clearHandshakeTimer();
  cancelPendingRender();
  hasFrame = false;
  handshakeCompleted = false;
  handshakeTimedOut = false;
  pendingRefresh = false;
  fps = 0;
  frameCount = 0;
  fpsWindowStart = 0;
  parser.resetBuffer();
  setTimeoutRecoveryVisible(false);
  setKeyboardCaptured(false);
  updateControls(true);
  if (overlayText) {
    overlayText.textContent = "Waiting for VGM display…";
  }
  if (fpsEl) fpsEl.textContent = "";
  setStatus("Connected — waiting for first frame…");

  readLoopPromise = runReadLoop(port);
  await sendBytes(encodeRefresh());
  if (port === selected && !disconnecting && !handshakeCompleted) {
    handshakeTimer = setTimeout(handleHandshakeTimeout, HANDSHAKE_TIMEOUT_MS);
  }
}

async function switchPort() {
  if (port) {
    await disconnect("Select the VGM Display USB-C port…");
  }
  await connect();
}

function wireEvents() {
  btnConnect?.addEventListener("click", () => {
    connect();
  });

  btnSwitchPort?.addEventListener("click", () => {
    switchPort();
  });

  btnOverlaySwitchPort?.addEventListener("click", () => {
    switchPort();
  });

  btnDisconnect?.addEventListener("click", () => {
    disconnect();
  });

  btnRefresh?.addEventListener("click", async () => {
    if (!writer) return;
    pendingRefresh = true;
    setStatus("Refreshing screen…");
    const ok = await sendBytes(encodeRefresh());
    if (!ok) {
      pendingRefresh = false;
    }
  });

  for (const btn of scaleButtons) {
    btn.addEventListener("click", () => {
      const scale = Number(btn.getAttribute("data-scale"));
      if (scale >= 1 && scale <= 3) updateCanvasScale(scale);
    });
  }

  btnCaptureKeys?.addEventListener("click", () => {
    if (!writer) return;
    const next = !keyboardCaptured;
    setKeyboardCaptured(next, { announce: true });
    if (next) canvas?.focus?.();
  });

  btnFullscreen?.addEventListener("click", () => {
    const target = bezelEl || canvas;
    if (!target) return;
    if (!document.fullscreenElement) {
      target.requestFullscreen?.().catch?.(() => {});
    } else {
      document.exitFullscreen?.().catch?.(() => {});
    }
  });

  document.addEventListener("fullscreenchange", syncFullscreenButton);

  canvas?.addEventListener("click", (event) => {
    canvas.focus?.();
    if (!writer) {
      setKeyboardCaptured(false, { announce: true });
      return;
    }
    setKeyboardCaptured(true, { announce: true });
    const rect = canvas.getBoundingClientRect();
    const pt = mapPointerToFramebuffer(event.clientX, event.clientY, rect, fbWidth, fbHeight);
    if (pt) {
      sendBytes(encodeClick(pt.x, pt.y, event.button ?? 0));
    }
  });

  // The middle and right button go to the VGM too, once its firmware takes them.
  const takesButtons = () => Boolean(writer && parser.caps & CAP_BUTTONS);
  canvas?.addEventListener("auxclick", (event) => {
    if (!takesButtons() || (event.button !== 1 && event.button !== 2)) return;
    event.preventDefault();
    const rect = canvas.getBoundingClientRect();
    const pt = mapPointerToFramebuffer(event.clientX, event.clientY, rect, fbWidth, fbHeight);
    if (pt) sendBytes(encodeClick(pt.x, pt.y, event.button));
  });
  canvas?.addEventListener("contextmenu", (event) => {
    if (takesButtons()) event.preventDefault();
  });
  canvas?.addEventListener("mousedown", (event) => {
    // No autoscroll from the middle button.
    if (event.button === 1 && takesButtons()) event.preventDefault();
  });

  canvas?.addEventListener("blur", (event) => {
    if (event.relatedTarget === btnCaptureKeys) return;
    if (keyboardCaptured) setKeyboardCaptured(false, { announce: true });
  });

  canvas?.addEventListener(
    "wheel",
    (event) => {
      if (!writer) return;
      event.preventDefault();
      const delta = event.deltaY > 0 ? 1 : event.deltaY < 0 ? -1 : 0;
      if (delta !== 0) sendBytes(encodeWheel(delta));
    },
    { passive: false },
  );

  canvas?.addEventListener("keydown", (event) => {
    if (!writer) return;
    const isReleaseChord =
      event.altKey &&
      event.shiftKey &&
      !event.ctrlKey &&
      !event.metaKey &&
      (event.code === "KeyE" || event.key?.toLowerCase() === "e");
    if (keyboardCaptured && isReleaseChord) {
      event.preventDefault();
      setKeyboardCaptured(false, { announce: true });
      return;
    }
    if (!keyboardCaptured) {
      const isCaptureTrigger =
        !event.altKey &&
        !event.ctrlKey &&
        !event.metaKey &&
        !event.shiftKey &&
        (event.key === "Enter" ||
          event.key === " " ||
          event.key === "Spacebar" ||
          event.code === "Space");
      if (isCaptureTrigger) {
        event.preventDefault();
        setKeyboardCaptured(true, { announce: true });
      }
      return;
    }
    const mapped = mapKeyboardEvent(event);
    if (mapped) {
      event.preventDefault();
      sendBytes(encodeKey(mapped.key, mapped.longPress));
      return;
    }
    const text = parser.caps & CAP_TEXT ? mapTextEvent(event) : null;
    if (text) {
      event.preventDefault();
      sendBytes(encodeText(text));
    }
  });

  if (typeof navigator !== "undefined" && navigator.serial?.addEventListener) {
    navigator.serial.addEventListener("disconnect", (event) => {
      if (port && event.target === port) {
        disconnect("VGM disconnected over USB");
      }
    });
  }
}

function setUf2Status(message) {
  if (!uf2StatusEl) return;
  const text = message || "";
  const changed = uf2StatusEl.hidden || uf2StatusEl.textContent !== text;
  uf2StatusEl.textContent = text;
  uf2StatusEl.hidden = !text;
  if (text && changed) announcePolite(text);
}

async function resolveLatestUf2Link() {
  if (!downloadUf2Link) return;
  try {
    const { releases } = await loadReleases({ view: "vgm" });
    for (const rel of releases || []) {
      const uf2 = (rel.assets || []).find((a) => /\.uf2$/i.test(a.name));
      if (uf2?.url) {
        downloadUf2Link.href = uf2.url;
        downloadUf2Link.textContent = `Download ${uf2.name}`;
        setUf2Status("");
        return;
      }
    }
    downloadUf2Link.href = "/releases/";
    downloadUf2Link.textContent = "Browse releases (no .uf2 yet)";
    setUf2Status(
      "No prebuilt VGM .uf2 firmware asset is published in Flipware releases yet. Check Releases for updates.",
    );
  } catch {
    downloadUf2Link.href = "/releases/";
    downloadUf2Link.textContent = "Check Releases for VGM .uf2";
    setUf2Status(
      "Could not load release metadata right now. Check Releases for the latest VGM .uf2 firmware.",
    );
  }
}

function init() {
  updateCanvasScale(2);
  if (metaResolution) metaResolution.textContent = "Waiting for device";
  if (metaInput) metaInput.textContent = "Keyboard & Mouse";

  const supported = typeof navigator !== "undefined" && "serial" in navigator;
  setKeyboardCaptured(false);
  syncFullscreenButton();
  if (!supported) {
    if (unsupportedEl) unsupportedEl.hidden = false;
    if (btnConnect) btnConnect.disabled = true;
    if (btnRefresh) btnRefresh.disabled = true;
    if (btnCaptureKeys) btnCaptureKeys.disabled = true;
    if (overlayText) {
      overlayText.textContent =
        "Web Serial is not available in this browser. Open this page in Chrome or Edge on desktop.";
    }
    setStatus("Web Serial unavailable in this browser");
  } else {
    if (unsupportedEl) unsupportedEl.hidden = true;
    updateControls(false);
    setStatus("Not connected — plug in your VGM over USB-C");
  }

  wireEvents();
  resolveLatestUf2Link();
}

init();
