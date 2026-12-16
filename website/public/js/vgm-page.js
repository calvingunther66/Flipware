// Flipware /vgm/ WebSerial USB Display Viewer page controller.
// SPDX-License-Identifier: GPL-3.0-or-later

import {
  VGM_USB_FILTERS,
  VgmStreamParser,
  encodeRefresh,
  encodeKey,
  encodeClick,
  encodeWheel,
  mapKeyboardEvent,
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
const btnDisconnect = $("btn-disconnect");
const btnRefresh = $("btn-refresh");
const btnCaptureKeys = $("btn-capture-keys");
const btnFullscreen = $("btn-fullscreen");
const scaleButtons = [...document.querySelectorAll(".scale-btn")];
const bezelEl = $("vgm-bezel");
const canvas = $("vgm-canvas");
const overlayEl = $("vgm-overlay");
const overlayText = $("vgm-overlay-text");
const inputHint = $("input-hint");
const metaResolution = $("vgm-meta-resolution");
const metaLink = $("vgm-meta-link");
const metaStream = $("vgm-meta-stream");
const metaInput = $("vgm-meta-input");
const downloadUf2Link = $("vgm-download-uf2");
const uf2StatusEl = $("vgm-uf2-status");

const DEFAULT_W = 320;
const DEFAULT_H = 240;

let port = null;
let reader = null;
let writer = null;
let readLoopPromise = null;
let disconnecting = false;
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
      "Keyboard captured: arrow, Enter, Esc, Tab, and Backspace keys stream to the VGM. Press Alt+Shift+E to release keyboard capture.";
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
      transferFocus(btnRefresh, btnConnect) ||
      transferFocus(btnCaptureKeys, btnConnect);
    if (btnDisconnect) btnDisconnect.hidden = true;
    if (btnRefresh) btnRefresh.disabled = true;
    if (btnCaptureKeys) btnCaptureKeys.disabled = true;
    setKeyboardCaptured(false);
  }
  if (overlayEl) overlayEl.hidden = connected && hasFrame;
  if (metaLink) {
    metaLink.textContent = connected ? "Connected (USB-C CDC)" : "Not connected";
  }
}

function renderFrame(width, height, rgba) {
  if (!canvas || !ctx) return;
  if (canvas.width !== width || canvas.height !== height) {
    canvas.width = width;
    canvas.height = height;
    fbWidth = width;
    fbHeight = height;
    imageData = null;
    updateCanvasScale(currentScale);
  }
  if (!imageData && typeof ctx.createImageData === "function") {
    imageData = ctx.createImageData(width, height);
  }
  if (imageData && imageData.data && typeof ctx.putImageData === "function") {
    imageData.data.set(rgba);
    ctx.putImageData(imageData, 0, 0);
  }
}

const parser = new VgmStreamParser({
  onHello({ width, height, paletteCount: count }) {
    fbWidth = width;
    fbHeight = height;
    paletteCount = count;
    if (canvas && (canvas.width !== width || canvas.height !== height)) {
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
  onFrame({ seq, width, height, rgba }) {
    hasFrame = true;
    if (overlayEl) overlayEl.hidden = true;
    renderFrame(width, height, rgba);

    const now = Date.now();
    if (fpsWindowStart === 0) fpsWindowStart = now;
    frameCount++;
    const elapsed = now - fpsWindowStart;
    if (elapsed >= 500) {
      fps = Math.round((frameCount * 1000) / elapsed);
      frameCount = 0;
      fpsWindowStart = now;
      if (fpsEl) fpsEl.textContent = fps > 0 ? `· ${fps} FPS` : "";
    }
    if (metaStream) {
      metaStream.textContent = `Row-diffed RLE (frame #${seq})`;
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

async function disconnect(reasonText = "Not connected — plug in your VGM over USB-C") {
  if (disconnecting) return;
  disconnecting = true;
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
    hasFrame = false;
    fps = 0;
    frameCount = 0;
    fpsWindowStart = 0;
    parser.resetBuffer();
    disconnecting = false;
    setKeyboardCaptured(false);
    updateControls(false);
    if (overlayText) {
      overlayText.textContent = "Connect your Video Game Module over USB-C and pick the VGM Display port.";
    }
    if (fpsEl) fpsEl.textContent = "";
    if (metaStream) metaStream.textContent = "Row-diffed RLE (idle)";
    setStatus(reasonText, false);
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
      await disconnect(`Disconnected: ${err?.message || "USB port closed"}`);
      return;
    }
  }
  if (!disconnecting && port === activePort) {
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
    await selected.open({ baudRate: 115200 });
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
  hasFrame = false;
  fps = 0;
  frameCount = 0;
  fpsWindowStart = 0;
  parser.resetBuffer();
  setKeyboardCaptured(false);
  updateControls(true);
  if (overlayText) {
    overlayText.textContent = "Waiting for HELLO from VGM Display…";
  }
  if (fpsEl) fpsEl.textContent = "";
  setStatus("Connected — waiting for first frame…");

  readLoopPromise = runReadLoop(port);
  await sendBytes(encodeRefresh());
}

function wireEvents() {
  btnConnect?.addEventListener("click", () => {
    connect();
  });

  btnDisconnect?.addEventListener("click", () => {
    disconnect();
  });

  btnRefresh?.addEventListener("click", async () => {
    if (!writer) return;
    setStatus("Refreshing frame buffer…");
    await sendBytes(encodeRefresh());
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
        (event.key === "Enter" || event.key === " " || event.key === "Spacebar" || event.code === "Space");
      if (isCaptureTrigger) {
        event.preventDefault();
        setKeyboardCaptured(true, { announce: true });
      }
      return;
    }
    const mapped = mapKeyboardEvent(event);
    if (!mapped) return;
    event.preventDefault();
    sendBytes(encodeKey(mapped.key, mapped.longPress));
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
  uf2StatusEl.textContent = message;
  uf2StatusEl.hidden = !message;
}

async function resolveLatestUf2Link() {
  if (!downloadUf2Link) return;
  try {
    const { releases } = await loadReleases();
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
  if (metaResolution) metaResolution.textContent = `${DEFAULT_W}×${DEFAULT_H} (awaiting HELLO)`;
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
      overlayText.textContent = "Web Serial is not available in this browser. Open this page in Chrome or Edge on desktop.";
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
