// Flipware /paint/ page controller: 128x64 monochrome pixel editor,
// Floyd-Steinberg / Atkinson / Threshold image ditherer, PNG/XBM/BM exporter,
// and throttled live Virtual Display streaming over Web Serial RPC.
//
// SPDX-License-Identifier: GPL-3.0-or-later

import { FlipperConnection, describeConnectError } from "./flipper/connection.js";
import { WebSerialTransport, RpcSession, RpcError } from "./flipper/rpc.js";
import {
  SCREEN_WIDTH,
  SCREEN_HEIGHT,
  FRAME_BYTES,
  exportScaledPngDataUrl,
  encodePixelsToXbm,
  decodeXbmToPixels,
  formatXbmFile,
  parseXbmFile,
  encodeXbmToBm,
  decodeBmToPixels,
} from "./flipper/screen.js";
import {
  PAINT_WIDTH,
  PAINT_HEIGHT,
  DITHER_MODES,
  createPixelBuffer,
  clonePixelBuffer,
  clearPixelBuffer,
  getPixel,
  setPixel,
  drawLine,
  drawRect,
  floodFill,
  createHistory,
  renderPixelsToCanvas,
  rgbaToGrayscale,
  applyDither,
  createFrameThrottler,
} from "./flipper/paint.js";
import {
  createDialogFocus,
  transferFocus,
  setDisabledWithFocus,
  setHiddenWithFocus,
} from "./flipper/focus.js";
import { announcePolite } from "./a11y-announce.js";

const MIN_ZOOM = 1;
const MAX_ZOOM = 8;
const DEFAULT_ZOOM = 4;
const DEFAULT_STAGE_PADDING_X = 24;
const DEFAULT_BEZEL_PADDING_X = 24;
const DEFAULT_CURSOR_ANNOUNCE_DEBOUNCE_MS = 120;
const DEFAULT_AUTOSAVE_DEBOUNCE_MS = 400;
const DRAFT_SCHEMA_VERSION = 1;
export const PAINT_DRAFT_STORAGE_KEY = "flipware_paint_draft_v1";

function isPixelBufferEmpty(buf) {
  if (!buf) return true;
  for (let i = 0; i < buf.length; i++) {
    if (buf[i]) return false;
  }
  return true;
}

function bytesToBase64(bytes, win) {
  let binary = "";
  for (let i = 0; i < bytes.length; i++) {
    binary += String.fromCharCode(bytes[i]);
  }
  const encode = win?.btoa || globalThis.btoa;
  return encode(binary);
}

function base64ToBytes(b64, win) {
  const decode = win?.atob || globalThis.atob;
  const binary = decode(b64);
  const out = new Uint8Array(binary.length);
  for (let i = 0; i < binary.length; i++) {
    out[i] = binary.charCodeAt(i);
  }
  return out;
}

function serializeDraft(buf, win, savedAt = Date.now()) {
  const xbm = encodePixelsToXbm(buf, PAINT_WIDTH, PAINT_HEIGHT);
  return JSON.stringify({
    v: DRAFT_SCHEMA_VERSION,
    width: PAINT_WIDTH,
    height: PAINT_HEIGHT,
    savedAt,
    xbm: bytesToBase64(xbm, win),
  });
}

function parseDraft(raw, win) {
  if (typeof raw !== "string" || !raw) return null;
  try {
    const parsed = JSON.parse(raw);
    if (!parsed || typeof parsed !== "object") return null;
    if (parsed.v !== DRAFT_SCHEMA_VERSION) return null;
    if (parsed.width !== PAINT_WIDTH || parsed.height !== PAINT_HEIGHT) return null;
    if (typeof parsed.xbm !== "string" || !parsed.xbm) return null;
    const xbmBytes = base64ToBytes(parsed.xbm, win);
    if (xbmBytes.length !== FRAME_BYTES) return null;
    const pixels = decodeXbmToPixels(xbmBytes, PAINT_WIDTH, PAINT_HEIGHT);
    if (isPixelBufferEmpty(pixels)) return null;
    const savedAt = Number.isFinite(parsed.savedAt) ? parsed.savedAt : null;
    return { pixels, savedAt };
  } catch {
    return null;
  }
}

function getSafeLocalStorage(win) {
  try {
    return win?.localStorage || null;
  } catch {
    return null;
  }
}

async function readFileAsText(file) {
  if (typeof file.text === "function") {
    return file.text();
  }
  return new Promise((resolve, reject) => {
    const reader = new FileReader();
    reader.onload = () => resolve(String(reader.result ?? ""));
    reader.onerror = () => reject(new Error("Could not read the selected file."));
    reader.readAsText(file);
  });
}

async function readFileAsBytes(file) {
  if (typeof file.arrayBuffer === "function") {
    return new Uint8Array(await file.arrayBuffer());
  }
  return new Promise((resolve, reject) => {
    const reader = new FileReader();
    reader.onload = () => resolve(new Uint8Array(reader.result));
    reader.onerror = () => reject(new Error("Could not read the selected file."));
    reader.readAsArrayBuffer(file);
  });
}

const TOOL_LABELS = {
  pencil: "Pencil",
  eraser: "Eraser",
  line: "Line",
  rect: "Rectangle",
  fill: "Fill",
};

function getHorizontalPadding(el, win, fallback) {
  if (!el) return 0;
  if (!win || typeof win.getComputedStyle !== "function") return fallback;
  const style = win.getComputedStyle(el);
  const left = Number.parseFloat(style?.paddingLeft);
  const right = Number.parseFloat(style?.paddingRight);
  if (!Number.isFinite(left) && !Number.isFinite(right)) return fallback;
  return (Number.isFinite(left) ? left : 0) + (Number.isFinite(right) ? right : 0);
}

function computeInitialZoom(canvas, win) {
  const stage = canvas.closest?.(".paint-stage");
  const stageWidth = stage?.clientWidth ?? 0;
  if (!Number.isFinite(stageWidth) || stageWidth <= 0) {
    return DEFAULT_ZOOM;
  }
  const bezel = canvas.closest?.(".paint-bezel");
  const stagePaddingX = getHorizontalPadding(stage, win, DEFAULT_STAGE_PADDING_X);
  const bezelPaddingX = getHorizontalPadding(bezel, win, DEFAULT_BEZEL_PADDING_X);
  const availableWidth = stageWidth - stagePaddingX - bezelPaddingX;
  const fitZoom = Math.floor(availableWidth / PAINT_WIDTH);
  return Math.max(MIN_ZOOM, Math.min(DEFAULT_ZOOM, fitZoom));
}

function exportTimestamp() {
  return new Date().toISOString().replace(/[:.]/g, "-").slice(0, 19);
}

function defaultDownloadDataUrl(doc, dataUrl, filename) {
  const a = doc.createElement("a");
  a.href = dataUrl;
  a.download = filename;
  doc.body.append(a);
  a.click();
  a.remove();
}

function defaultDownloadBlob(doc, blob, filename) {
  if (typeof URL === "undefined" || typeof URL.createObjectURL !== "function") return;
  const url = URL.createObjectURL(blob);
  try {
    defaultDownloadDataUrl(doc, url, filename);
  } finally {
    setTimeout(() => URL.revokeObjectURL(url), 1000);
  }
}

// Decode an uploaded File into a 128x64 RGBA Uint8ClampedArray by scaling it
// onto an offscreen canvas (fit/contain on white background).
async function defaultLoadImageToRgba(file, doc) {
  const img = await new Promise((resolve, reject) => {
    const el = new (doc.defaultView?.Image || Image)();
    const url = URL.createObjectURL(file);
    el.onload = () => {
      URL.revokeObjectURL(url);
      resolve(el);
    };
    el.onerror = () => {
      URL.revokeObjectURL(url);
      reject(new Error("Could not decode the selected image."));
    };
    el.src = url;
  });

  const off = doc.createElement("canvas");
  off.width = PAINT_WIDTH;
  off.height = PAINT_HEIGHT;
  const ctx = off.getContext && off.getContext("2d");
  if (!ctx) throw new Error("Canvas 2D context unavailable.");

  ctx.fillStyle = "#ffffff";
  ctx.fillRect(0, 0, PAINT_WIDTH, PAINT_HEIGHT);

  const sw = img.naturalWidth || img.width || PAINT_WIDTH;
  const sh = img.naturalHeight || img.height || PAINT_HEIGHT;
  const scale = Math.min(PAINT_WIDTH / sw, PAINT_HEIGHT / sh);
  const dw = Math.max(1, Math.round(sw * scale));
  const dh = Math.max(1, Math.round(sh * scale));
  const dx = Math.floor((PAINT_WIDTH - dw) / 2);
  const dy = Math.floor((PAINT_HEIGHT - dh) / 2);
  ctx.drawImage(img, dx, dy, dw, dh);

  return ctx.getImageData(0, 0, PAINT_WIDTH, PAINT_HEIGHT).data;
}

export function initPaintPage(root = document, opts = {}) {
  const doc = root.ownerDocument || root;
  const win = opts.win || doc.defaultView || (typeof window !== "undefined" ? window : null);
  const nav = opts.nav || win?.navigator || (typeof navigator !== "undefined" ? navigator : null);
  const transportClass = opts.transportClass || WebSerialTransport;
  const sessionClass = opts.sessionClass || RpcSession;
  const downloadDataUrl =
    opts.downloadDataUrl || ((dataUrl, name) => defaultDownloadDataUrl(doc, dataUrl, name));
  const downloadBlob = opts.downloadBlob || ((blob, name) => defaultDownloadBlob(doc, blob, name));
  const loadImageToRgba = opts.loadImageToRgba || ((file) => defaultLoadImageToRgba(file, doc));
  const throttleMs = opts.throttleMs ?? 40;
  const cursorAnnounceDebounceMs =
    opts.cursorAnnounceDebounceMs ?? DEFAULT_CURSOR_ANNOUNCE_DEBOUNCE_MS;
  const autosaveDebounceMs = opts.autosaveDebounceMs ?? DEFAULT_AUTOSAVE_DEBOUNCE_MS;
  const draftStorage =
    opts.draftStorage !== undefined
      ? opts.draftStorage
      : opts.storage !== undefined
        ? opts.storage
        : getSafeLocalStorage(win);

  const canvas = doc.getElementById("paint-canvas");
  if (!canvas) return null;
  const stage = canvas.closest?.(".paint-stage") || null;

  const serialNote = doc.getElementById("paint-serial-note");
  const draftBanner = doc.getElementById("paint-draft-banner");
  const draftMessage = doc.getElementById("paint-draft-message");
  const draftRestoreBtn = doc.getElementById("paint-draft-restore");
  const draftDiscardBtn = doc.getElementById("paint-draft-discard");
  const statusEl = doc.getElementById("paint-device-status");
  const coordsEl = doc.getElementById("paint-coords");
  const connectBtn = doc.getElementById("paint-connect");
  const liveToggleBtn = doc.getElementById("paint-live-toggle");
  const disconnectBtn = doc.getElementById("paint-disconnect");
  const toolBtns = [...doc.querySelectorAll(".paint-tool[data-tool]")];
  const checkerBtn = doc.getElementById("paint-checkerboard");
  const undoBtn = doc.getElementById("paint-undo");
  const redoBtn = doc.getElementById("paint-redo");
  const clearBtn = doc.getElementById("paint-clear");
  const zoomOutBtn = doc.getElementById("paint-zoom-out");
  const zoomInBtn = doc.getElementById("paint-zoom-in");
  const zoomLabel = doc.getElementById("paint-zoom-label");
  const uploadBtn = doc.getElementById("paint-upload-btn");
  const uploadInput = doc.getElementById("paint-upload-input");
  const exportPng1xBtn = doc.getElementById("paint-export-png-1x");
  const exportPng4xBtn = doc.getElementById("paint-export-png-4x");
  const exportXbmBtn = doc.getElementById("paint-export-xbm");
  const exportBmBtn = doc.getElementById("paint-export-bm");

  const ditherDialog = doc.getElementById("dither-dialog");
  const ditherCloseBtn = doc.getElementById("dither-close");
  const ditherCancelBtn = doc.getElementById("dither-cancel");
  const ditherApplyBtn = doc.getElementById("dither-apply");
  const ditherThresholdInput = doc.getElementById("dither-threshold");
  const ditherThresholdVal = doc.getElementById("dither-threshold-val");
  const ditherInvertInput = doc.getElementById("dither-invert");
  const ditherCards = [...doc.querySelectorAll(".paint-dither-card[data-dither]")];
  const ditherPreviewCanvases = new Map();
  for (const mode of DITHER_MODES) {
    const previewCanvas = doc.querySelector(`[data-dither-canvas="${mode}"]`);
    if (previewCanvas) ditherPreviewCanvases.set(mode, previewCanvas);
  }

  const dialogFocus = createDialogFocus({ fallback: uploadBtn });

  // ---- Editor State -----------------------------------------------------

  let pixels = createPixelBuffer();
  const history = createHistory(pixels, { limit: 50 });
  let activeTool = "pencil";
  let checkerboard = false;
  let zoom = DEFAULT_ZOOM;
  let kbdCursor = { x: 0, y: 0, active: false };

  // Pointer drag & two-point anchor state
  let drawing = false;
  let activePointerId = null;
  let startPt = null;
  let lastPt = null;
  let anchorPt = null;
  let pointerDragged = false;
  let completingAnchor = false;
  let previewBuffer = null;

  // Dither dialog state
  let ditherGray = null;
  let selectedDitherMode = "floyd-steinberg";
  const ditherPreviews = new Map();
  const ditherWorkBuffer = new Float32Array(PAINT_WIDTH * PAINT_HEIGHT);
  let ditherRenderFrame = null;

  // Virtual Display state
  let virtualDisplayActive = false;
  let livePreviewWanted = false;

  // Draft autosave & unload guard state
  let isDirty = false;
  let beforeUnloadBound = false;
  let autosaveTimer = null;
  let hasLocalEdits = false;
  let pendingDraft = null;

  const serialSupported = Boolean(
    transportClass && typeof transportClass.supported === "function" && transportClass.supported(),
  );

  function onBeforeUnload(e) {
    if (!isDirty) return;
    e.preventDefault();
    e.returnValue = "";
  }

  function setDirty(nextDirty) {
    isDirty = Boolean(nextDirty);
    if (!win || typeof win.addEventListener !== "function") return;
    if (isDirty && !beforeUnloadBound) {
      win.addEventListener("beforeunload", onBeforeUnload);
      beforeUnloadBound = true;
    } else if (!isDirty && beforeUnloadBound) {
      win.removeEventListener("beforeunload", onBeforeUnload);
      beforeUnloadBound = false;
    }
  }

  function clearAutosaveTimer() {
    if (autosaveTimer !== null) {
      clearTimeout(autosaveTimer);
      autosaveTimer = null;
    }
  }

  function readSavedDraft() {
    if (!draftStorage) return null;
    try {
      const raw = draftStorage.getItem(PAINT_DRAFT_STORAGE_KEY);
      return parseDraft(raw, win);
    } catch {
      return null;
    }
  }

  function clearSavedDraft() {
    if (!draftStorage) return;
    try {
      draftStorage.removeItem(PAINT_DRAFT_STORAGE_KEY);
    } catch {
      // Ignore storage errors (private browsing, quota, security restrictions).
    }
  }

  function clearExportedDraftState() {
    setDirty(false);
    // An unanswered recovery banner still offers the stored draft, so exporting must not delete it.
    if (pendingDraft) return;
    clearAutosaveTimer();
    clearSavedDraft();
    hasLocalEdits = false;
  }

  function writeSavedDraft(buf) {
    if (!draftStorage) return;
    try {
      draftStorage.setItem(PAINT_DRAFT_STORAGE_KEY, serializeDraft(buf, win));
    } catch {
      // Ignore storage errors (private browsing, quota, security restrictions).
    }
  }

  function showDraftBanner(draft) {
    if (!draftBanner || !draft) return;
    if (draftMessage) {
      if (draft.savedAt) {
        try {
          const formatted = new Date(draft.savedAt).toLocaleString();
          draftMessage.textContent = `Unsaved draft found from ${formatted}.`;
        } catch {
          draftMessage.textContent = "Unsaved draft found from your previous session.";
        }
      } else {
        draftMessage.textContent = "Unsaved draft found from your previous session.";
      }
    }
    draftBanner.hidden = false;
  }

  function dismissDraftBanner({ focus = false } = {}) {
    pendingDraft = null;
    if (!draftBanner || draftBanner.hidden) return;
    if (focus) {
      transferFocus(draftBanner, canvas);
    }
    draftBanner.hidden = true;
  }

  function flushAutosave() {
    clearAutosaveTimer();
    if (!hasLocalEdits) return;
    if (isPixelBufferEmpty(pixels)) {
      clearSavedDraft();
    } else if (isDirty) {
      writeSavedDraft(pixels);
    }
  }

  function scheduleAutosave() {
    hasLocalEdits = true;
    if (pendingDraft) {
      dismissDraftBanner({ focus: false });
    }
    clearAutosaveTimer();
    if (autosaveDebounceMs <= 0) {
      flushAutosave();
      return;
    }
    autosaveTimer = setTimeout(() => {
      autosaveTimer = null;
      flushAutosave();
    }, autosaveDebounceMs);
    if (
      autosaveTimer &&
      typeof autosaveTimer === "object" &&
      typeof autosaveTimer.unref === "function"
    ) {
      autosaveTimer.unref();
    }
  }

  function restoreSavedDraft() {
    if (!pendingDraft) return;
    const restored = clonePixelBuffer(pendingDraft.pixels);
    dismissDraftBanner({ focus: true });
    clearAnchor({ rerender: false, syncDisplay: false });
    pixels = restored;
    commitMutation({ pushToHistory: true, immediateFrame: true });
    announcePolite("Draft restored onto canvas", { force: true });
  }

  function discardSavedDraft() {
    dismissDraftBanner({ focus: true });
    clearSavedDraft();
    if (isPixelBufferEmpty(pixels)) {
      setDirty(false);
    }
    announcePolite("Saved draft discarded", { force: true });
  }

  function onPageHide() {
    flushAutosave();
  }

  function onVisibilityChange() {
    if (doc.visibilityState === "hidden") {
      flushAutosave();
    }
  }

  function setStatus(msg) {
    if (statusEl) statusEl.textContent = msg;
  }

  function updateCoords(x = null, y = null) {
    if (!coordsEl) return;
    if (x === null || y === null) {
      coordsEl.textContent = `${PAINT_WIDTH}×${PAINT_HEIGHT}`;
    } else {
      coordsEl.textContent = `${x}, ${y} · ${PAINT_WIDTH}×${PAINT_HEIGHT}`;
    }
  }

  function updateHistoryButtons() {
    const disableUndo = !history.canUndo();
    const disableRedo = !history.canRedo();
    if (undoBtn && !disableUndo) undoBtn.disabled = false;
    if (redoBtn && !disableRedo) redoBtn.disabled = false;
    setDisabledWithFocus(undoBtn, disableUndo, [redoBtn, clearBtn, canvas]);
    setDisabledWithFocus(redoBtn, disableRedo, [undoBtn, clearBtn, canvas]);
  }

  function applyZoom(nextZoom) {
    zoom = Math.max(MIN_ZOOM, Math.min(MAX_ZOOM, Math.round(nextZoom)));
    canvas.style.width = `${PAINT_WIDTH * zoom}px`;
    canvas.style.height = `${PAINT_HEIGHT * zoom}px`;
    canvas.dataset.zoom = String(zoom);
    if (zoomLabel) zoomLabel.textContent = `${zoom}×`;
    const atMin = zoom <= MIN_ZOOM;
    const atMax = zoom >= MAX_ZOOM;
    if (zoomOutBtn && !atMin) zoomOutBtn.disabled = false;
    if (zoomInBtn && !atMax) zoomInBtn.disabled = false;
    setDisabledWithFocus(zoomOutBtn, atMin, [zoomInBtn, canvas]);
    setDisabledWithFocus(zoomInBtn, atMax, [zoomOutBtn, canvas]);
  }

  function renderShapePreview(fromPt, toPt) {
    previewBuffer = clonePixelBuffer(pixels);
    if (activeTool === "line") {
      drawLine(previewBuffer, fromPt.x, fromPt.y, toPt.x, toPt.y, 1, { checkerboard });
    } else if (activeTool === "rect") {
      drawRect(previewBuffer, fromPt.x, fromPt.y, toPt.x, toPt.y, 1, { checkerboard });
    }
    render(previewBuffer);
    scheduleVirtualDisplayFrame(previewBuffer, { immediate: false });
  }

  function clearAnchor({ rerender = true, syncDisplay = true } = {}) {
    const hadPreview = Boolean(anchorPt || previewBuffer);
    anchorPt = null;
    completingAnchor = false;
    previewBuffer = null;
    if (hadPreview && rerender) {
      render(pixels);
      if (syncDisplay) {
        scheduleVirtualDisplayFrame(pixels, { immediate: true });
      }
    }
  }

  function setTool(tool, { announce = false } = {}) {
    clearAnchor();
    activeTool = tool;
    for (const btn of toolBtns) {
      const active = btn.dataset.tool === tool;
      btn.classList.toggle("is-active", active);
      btn.setAttribute("aria-pressed", String(active));
    }
    if (announce) {
      const label = TOOL_LABELS[tool] || tool;
      announcePolite(`${label} tool selected`, { force: true });
    }
  }

  function setCheckerboard(enabled, { announce = false } = {}) {
    checkerboard = Boolean(enabled);
    if (checkerBtn) {
      checkerBtn.classList.toggle("is-active", checkerboard);
      checkerBtn.setAttribute("aria-pressed", String(checkerboard));
    }
    if (anchorPt && (activeTool === "line" || activeTool === "rect")) {
      const targetPt = kbdCursor.active ? kbdCursor : lastPt || anchorPt;
      renderShapePreview(anchorPt, targetPt);
    }
    if (announce) {
      announcePolite(`Checkerboard pattern ${checkerboard ? "on" : "off"}`, { force: true });
    }
  }

  function render(buf = pixels) {
    renderPixelsToCanvas(canvas, buf);
    if (kbdCursor.active) {
      drawKeyboardCursor(buf);
    }
  }

  function drawKeyboardCursor(buf = pixels) {
    let ctx = null;
    try {
      ctx = canvas.getContext && canvas.getContext("2d");
    } catch {
      ctx = null;
    }
    if (!ctx || typeof ctx.fillRect !== "function") return;
    const isInk = getPixel(buf, kbdCursor.x, kbdCursor.y);
    ctx.fillStyle = isInk ? "#6f9bff" : "#1d4ed8";
    ctx.fillRect(kbdCursor.x, kbdCursor.y, 1, 1);
  }

  // ---- Virtual Display Streaming ----------------------------------------

  const throttler = createFrameThrottler(async (buf) => {
    if (!virtualDisplayActive || !connection.connected || !connection.session) return;
    try {
      await connection.session.sendVirtualDisplayFrame(encodePixelsToXbm(buf));
    } catch (e) {
      setStatus(`Live preview error: ${e.message}`);
    }
  }, throttleMs);

  function scheduleVirtualDisplayFrame(buf = pixels, { immediate = false } = {}) {
    if (!virtualDisplayActive || !connection.connected) return;
    const snapshot = clonePixelBuffer(buf);
    if (immediate) {
      throttler.flushNow(snapshot).catch(() => {});
    } else {
      throttler.schedule(snapshot);
    }
  }

  function updateDeviceControls() {
    if (!serialSupported) {
      if (serialNote) serialNote.hidden = false;
      if (connectBtn) {
        setDisabledWithFocus(connectBtn, true, [canvas]);
        connectBtn.title = "Web Serial requires a Chromium browser";
      }
      if (liveToggleBtn) {
        setDisabledWithFocus(liveToggleBtn, true, [canvas]);
        liveToggleBtn.setAttribute("aria-pressed", "false");
        liveToggleBtn.textContent = "Live preview: Off";
      }
      setHiddenWithFocus(disconnectBtn, true, [canvas]);
      return;
    }

    const connected = connection.connected;
    const connecting = connection.connecting;

    if (connected) {
      if (disconnectBtn) {
        disconnectBtn.hidden = false;
        disconnectBtn.disabled = false;
      }
      if (liveToggleBtn) {
        liveToggleBtn.disabled = false;
      }
      if (connectBtn) {
        setHiddenWithFocus(connectBtn, true, [disconnectBtn, liveToggleBtn, canvas]);
        setDisabledWithFocus(connectBtn, connecting, [disconnectBtn, liveToggleBtn, canvas]);
        connectBtn.textContent = connecting ? "Connecting…" : "Connect Flipper";
      }
    } else {
      if (connectBtn) {
        connectBtn.hidden = false;
        setDisabledWithFocus(connectBtn, connecting, [canvas]);
        connectBtn.textContent = connecting ? "Connecting…" : "Connect Flipper";
      }
      if (disconnectBtn) {
        setHiddenWithFocus(disconnectBtn, true, [connectBtn, canvas]);
        setDisabledWithFocus(disconnectBtn, true, [connectBtn, canvas]);
      }
      if (liveToggleBtn) {
        setDisabledWithFocus(liveToggleBtn, true, [connectBtn, canvas]);
      }
    }
    if (liveToggleBtn) {
      liveToggleBtn.setAttribute("aria-pressed", String(virtualDisplayActive));
      liveToggleBtn.classList.toggle("is-active", virtualDisplayActive);
      liveToggleBtn.textContent = virtualDisplayActive ? "Live preview: On" : "Live preview: Off";
    }
  }

  async function startLivePreview() {
    if (!connection.connected || !connection.session) return false;
    livePreviewWanted = true;
    const firstFrame = encodePixelsToXbm(pixels);
    try {
      await connection.session.startVirtualDisplay({ firstFrame });
      virtualDisplayActive = true;
      setStatus("Connected — live Virtual Display active");
      updateDeviceControls();
      return true;
    } catch (e) {
      if (e instanceof RpcError && e.status === "ERROR_VIRTUAL_DISPLAY_ALREADY_STARTED") {
        // Virtual Display was already running on the Flipper; adopt it and push
        // the current canvas immediately so the session never gets stuck.
        virtualDisplayActive = true;
        setStatus("Connected — live Virtual Display active");
        updateDeviceControls();
        await connection.session.sendVirtualDisplayFrame(firstFrame).catch(() => {});
        return true;
      }
      virtualDisplayActive = false;
      livePreviewWanted = false;
      setStatus(`Could not start Virtual Display: ${e.message}`);
      updateDeviceControls();
      return false;
    }
  }

  async function stopLivePreview({ silent = false } = {}) {
    livePreviewWanted = false;
    throttler.cancel();
    const wasActive = virtualDisplayActive;
    virtualDisplayActive = false;
    if (wasActive && connection.connected && connection.session) {
      try {
        await connection.session.stopVirtualDisplay();
      } catch (e) {
        if (!silent) setStatus(`Could not stop Virtual Display: ${e.message}`);
      }
    }
    if (!silent && connection.connected) {
      setStatus("Connected — live preview paused");
    }
    updateDeviceControls();
  }

  const connection = new FlipperConnection({
    transportClass,
    sessionClass,
    storage: opts.storage,
    onConnected: async () => {
      updateDeviceControls();
      await startLivePreview();
    },
    onBeforeDisconnect: async ({ session }) => {
      throttler.cancel();
      const shouldStop = virtualDisplayActive || livePreviewWanted;
      virtualDisplayActive = false;
      livePreviewWanted = false;
      if (shouldStop && session && !session.closed) {
        try {
          await session.stopVirtualDisplay();
        } catch {
          // Ignore errors during disconnect/teardown.
        }
      }
    },
    onDisconnected: ({ manual }) => {
      throttler.cancel();
      virtualDisplayActive = false;
      livePreviewWanted = false;
      setStatus(
        manual
          ? "Disconnected — offline drawing still available"
          : "Flipper disconnected — offline drawing still available",
      );
      updateDeviceControls();
    },
    onStateChange: () => {
      updateDeviceControls();
    },
  });

  const unbindLifecycle = connection.bindLifecycle(win, nav);

  // ---- Canvas Coordinate Mapping & Drawing ------------------------------

  function eventToPixel(e) {
    const rect = canvas.getBoundingClientRect();
    const w = rect.width || PAINT_WIDTH * zoom;
    const h = rect.height || PAINT_HEIGHT * zoom;
    const x = Math.floor(((e.clientX - rect.left) / w) * PAINT_WIDTH);
    const y = Math.floor(((e.clientY - rect.top) / h) * PAINT_HEIGHT);
    return {
      x: Math.max(0, Math.min(PAINT_WIDTH - 1, x)),
      y: Math.max(0, Math.min(PAINT_HEIGHT - 1, y)),
    };
  }

  function commitMutation({
    pushToHistory = true,
    immediateFrame = true,
    dirty = !isPixelBufferEmpty(pixels),
  } = {}) {
    if (pushToHistory) {
      history.push(pixels);
      updateHistoryButtons();
    }
    render(pixels);
    scheduleVirtualDisplayFrame(pixels, { immediate: immediateFrame });
    setDirty(dirty);
    scheduleAutosave();
  }

  function releaseActivePointerCapture() {
    if (typeof canvas.releasePointerCapture === "function" && activePointerId !== null) {
      try {
        canvas.releasePointerCapture(activePointerId);
      } catch {
        // Ignore release errors.
      }
    }
    activePointerId = null;
  }

  function onPointerDown(e) {
    if (e.button !== undefined && e.button !== 0) return;
    e.preventDefault();
    kbdCursor.active = false;
    const pt = eventToPixel(e);
    updateCoords(pt.x, pt.y);

    if (activeTool === "fill") {
      const changed = floodFill(pixels, pt.x, pt.y, 1, { checkerboard });
      if (changed) commitMutation({ pushToHistory: true, immediateFrame: true });
      return;
    }

    drawing = true;
    activePointerId = e.pointerId ?? null;
    pointerDragged = false;
    lastPt = pt;
    if (typeof canvas.setPointerCapture === "function" && activePointerId !== null) {
      try {
        canvas.setPointerCapture(activePointerId);
      } catch {
        // Ignore capture errors in synthetic events.
      }
    }

    if (activeTool === "pencil" || activeTool === "eraser") {
      completingAnchor = false;
      startPt = pt;
      const val = activeTool === "pencil" ? 1 : 0;
      setPixel(pixels, pt.x, pt.y, val, { checkerboard: activeTool === "pencil" && checkerboard });
      render(pixels);
      scheduleVirtualDisplayFrame(pixels, { immediate: false });
    } else if (activeTool === "line" || activeTool === "rect") {
      if (anchorPt) {
        completingAnchor = true;
        startPt = anchorPt;
        renderShapePreview(anchorPt, pt);
      } else {
        completingAnchor = false;
        startPt = pt;
        renderShapePreview(pt, pt);
      }
    }
  }

  function onPointerMove(e) {
    const pt = eventToPixel(e);
    updateCoords(pt.x, pt.y);
    if (!drawing) {
      if (anchorPt && (activeTool === "line" || activeTool === "rect")) {
        lastPt = pt;
        renderShapePreview(anchorPt, pt);
      }
      return;
    }

    if (startPt && (pt.x !== startPt.x || pt.y !== startPt.y)) {
      pointerDragged = true;
    }

    if (activeTool === "pencil" || activeTool === "eraser") {
      const val = activeTool === "pencil" ? 1 : 0;
      drawLine(pixels, lastPt.x, lastPt.y, pt.x, pt.y, val, {
        checkerboard: activeTool === "pencil" && checkerboard,
      });
      lastPt = pt;
      render(pixels);
      scheduleVirtualDisplayFrame(pixels, { immediate: false });
    } else if (activeTool === "line" || activeTool === "rect") {
      lastPt = pt;
      renderShapePreview(startPt, pt);
    }
  }

  function finishStroke(commit = true) {
    if (!drawing) return;
    drawing = false;
    releaseActivePointerCapture();

    if (previewBuffer) {
      if (commit) {
        pixels = previewBuffer;
      }
      previewBuffer = null;
    }
    anchorPt = null;
    completingAnchor = false;
    pointerDragged = false;
    startPt = null;
    lastPt = null;
    if (commit) {
      commitMutation({ pushToHistory: true, immediateFrame: true });
    } else {
      render(pixels);
      scheduleVirtualDisplayFrame(pixels, { immediate: true });
    }
  }

  function onPointerUp(e) {
    if (!drawing) return;
    if (e && Number.isFinite(e.clientX) && Number.isFinite(e.clientY)) {
      const pt = eventToPixel(e);
      if (startPt && (pt.x !== startPt.x || pt.y !== startPt.y)) {
        pointerDragged = true;
        lastPt = pt;
        if (activeTool === "line" || activeTool === "rect") {
          renderShapePreview(startPt, pt);
        }
      }
    }
    if ((activeTool === "line" || activeTool === "rect") && !completingAnchor && !pointerDragged) {
      drawing = false;
      releaseActivePointerCapture();
      anchorPt = startPt;
      lastPt = startPt;
      startPt = null;
      return;
    }
    finishStroke(true);
  }

  function onPointerCancel() {
    finishStroke(false);
  }

  function onPointerLeave() {
    if (!drawing) updateCoords(null, null);
  }

  // ---- Keyboard Canvas Editing & Shortcuts ------------------------------

  function scrollCursorIntoView() {
    if (!stage) return;
    const viewportWidth = stage.clientWidth;
    const viewportHeight = stage.clientHeight;
    if (
      !Number.isFinite(viewportWidth) ||
      !Number.isFinite(viewportHeight) ||
      viewportWidth <= 0 ||
      viewportHeight <= 0
    ) {
      return;
    }

    const scrollWidth = Number.isFinite(stage.scrollWidth) ? stage.scrollWidth : viewportWidth;
    const scrollHeight = Number.isFinite(stage.scrollHeight) ? stage.scrollHeight : viewportHeight;
    const maxScrollLeft = Math.max(0, scrollWidth - viewportWidth);
    const maxScrollTop = Math.max(0, scrollHeight - viewportHeight);
    if (maxScrollLeft === 0 && maxScrollTop === 0) return;

    const currentScrollLeft = Number.isFinite(stage.scrollLeft) ? stage.scrollLeft : 0;
    const currentScrollTop = Number.isFinite(stage.scrollTop) ? stage.scrollTop : 0;

    let canvasOffsetLeft = 0;
    let canvasOffsetTop = 0;
    if (
      typeof canvas.getBoundingClientRect === "function" &&
      typeof stage.getBoundingClientRect === "function"
    ) {
      const canvasRect = canvas.getBoundingClientRect();
      const stageRect = stage.getBoundingClientRect();
      if (
        canvasRect.width > 0 &&
        canvasRect.height > 0 &&
        stageRect.width > 0 &&
        stageRect.height > 0
      ) {
        canvasOffsetLeft =
          canvasRect.left - stageRect.left - (stage.clientLeft || 0) + currentScrollLeft;
        canvasOffsetTop =
          canvasRect.top - stageRect.top - (stage.clientTop || 0) + currentScrollTop;
      }
    }

    const pixelLeft = canvasOffsetLeft + kbdCursor.x * zoom;
    const pixelRight = pixelLeft + zoom;
    const pixelTop = canvasOffsetTop + kbdCursor.y * zoom;
    const pixelBottom = pixelTop + zoom;

    if (maxScrollLeft > 0) {
      let nextScrollLeft = currentScrollLeft;
      if (pixelLeft < nextScrollLeft) {
        nextScrollLeft = pixelLeft;
      } else if (pixelRight > nextScrollLeft + viewportWidth) {
        nextScrollLeft = pixelRight - viewportWidth;
      }
      const clampedLeft = Math.max(0, Math.min(maxScrollLeft, nextScrollLeft));
      if (clampedLeft !== currentScrollLeft) {
        stage.scrollLeft = clampedLeft;
      }
    }

    if (maxScrollTop > 0) {
      let nextScrollTop = currentScrollTop;
      if (pixelTop < nextScrollTop) {
        nextScrollTop = pixelTop;
      } else if (pixelBottom > nextScrollTop + viewportHeight) {
        nextScrollTop = pixelBottom - viewportHeight;
      }
      const clampedTop = Math.max(0, Math.min(maxScrollTop, nextScrollTop));
      if (clampedTop !== currentScrollTop) {
        stage.scrollTop = clampedTop;
      }
    }
  }

  function onCanvasFocus() {
    kbdCursor.active = true;
    updateCoords(kbdCursor.x, kbdCursor.y);
    render(previewBuffer || pixels);
    scrollCursorIntoView();
  }

  function onCanvasBlur() {
    kbdCursor.active = false;
    const hadPreview = Boolean(anchorPt || previewBuffer);
    clearAnchor({ rerender: false, syncDisplay: false });
    updateCoords(null, null);
    render(pixels);
    if (hadPreview) {
      scheduleVirtualDisplayFrame(pixels, { immediate: true });
    }
  }

  function announceCursorPosition() {
    const state = getPixel(pixels, kbdCursor.x, kbdCursor.y) ? "ink" : "blank";
    announcePolite(`Cursor ${kbdCursor.x}, ${kbdCursor.y}, ${state}`, {
      debounceMs: cursorAnnounceDebounceMs,
    });
  }

  function onCanvasKeyDown(e) {
    if (e.ctrlKey || e.metaKey || e.altKey) return;
    if (e.key === "ArrowLeft") {
      e.preventDefault();
      kbdCursor.x = Math.max(0, kbdCursor.x - 1);
      kbdCursor.active = true;
      updateCoords(kbdCursor.x, kbdCursor.y);
      if (anchorPt && (activeTool === "line" || activeTool === "rect")) {
        renderShapePreview(anchorPt, kbdCursor);
      } else {
        render(pixels);
      }
      scrollCursorIntoView();
      announceCursorPosition();
    } else if (e.key === "ArrowRight") {
      e.preventDefault();
      kbdCursor.x = Math.min(PAINT_WIDTH - 1, kbdCursor.x + 1);
      kbdCursor.active = true;
      updateCoords(kbdCursor.x, kbdCursor.y);
      if (anchorPt && (activeTool === "line" || activeTool === "rect")) {
        renderShapePreview(anchorPt, kbdCursor);
      } else {
        render(pixels);
      }
      scrollCursorIntoView();
      announceCursorPosition();
    } else if (e.key === "ArrowUp") {
      e.preventDefault();
      kbdCursor.y = Math.max(0, kbdCursor.y - 1);
      kbdCursor.active = true;
      updateCoords(kbdCursor.x, kbdCursor.y);
      if (anchorPt && (activeTool === "line" || activeTool === "rect")) {
        renderShapePreview(anchorPt, kbdCursor);
      } else {
        render(pixels);
      }
      scrollCursorIntoView();
      announceCursorPosition();
    } else if (e.key === "ArrowDown") {
      e.preventDefault();
      kbdCursor.y = Math.min(PAINT_HEIGHT - 1, kbdCursor.y + 1);
      kbdCursor.active = true;
      updateCoords(kbdCursor.x, kbdCursor.y);
      if (anchorPt && (activeTool === "line" || activeTool === "rect")) {
        renderShapePreview(anchorPt, kbdCursor);
      } else {
        render(pixels);
      }
      scrollCursorIntoView();
      announceCursorPosition();
    } else if (e.key === "Escape") {
      if (anchorPt) {
        e.preventDefault();
        clearAnchor();
        announcePolite(`${TOOL_LABELS[activeTool] || "Shape"} cancelled`, { force: true });
      }
    } else if (e.key === " " || e.key === "Enter") {
      e.preventDefault();
      kbdCursor.active = true;
      if (activeTool === "fill") {
        if (floodFill(pixels, kbdCursor.x, kbdCursor.y, 1, { checkerboard })) {
          commitMutation({ pushToHistory: true, immediateFrame: true });
          announcePolite(`Filled area at ${kbdCursor.x}, ${kbdCursor.y}`, { force: true });
        }
      } else if (activeTool === "line" || activeTool === "rect") {
        if (!anchorPt) {
          anchorPt = { x: kbdCursor.x, y: kbdCursor.y };
          renderShapePreview(anchorPt, kbdCursor);
          announcePolite(`${TOOL_LABELS[activeTool]} start set at ${anchorPt.x}, ${anchorPt.y}`, {
            force: true,
          });
        } else {
          if (activeTool === "line") {
            drawLine(pixels, anchorPt.x, anchorPt.y, kbdCursor.x, kbdCursor.y, 1, { checkerboard });
          } else {
            drawRect(pixels, anchorPt.x, anchorPt.y, kbdCursor.x, kbdCursor.y, 1, { checkerboard });
          }
          clearAnchor({ rerender: false, syncDisplay: false });
          commitMutation({ pushToHistory: true, immediateFrame: true });
          announcePolite(`${TOOL_LABELS[activeTool]} drawn`, { force: true });
        }
      } else {
        const current = getPixel(pixels, kbdCursor.x, kbdCursor.y);
        const nextVal = activeTool === "eraser" ? 0 : current ? 0 : 1;
        const applyChecker = activeTool === "pencil" && nextVal === 1 && checkerboard;
        const changed = setPixel(pixels, kbdCursor.x, kbdCursor.y, nextVal, {
          checkerboard: applyChecker,
        });
        if (changed) {
          commitMutation({ pushToHistory: true, immediateFrame: true });
        }
        if (changed || !applyChecker) {
          announcePolite(`Pixel ${kbdCursor.x}, ${kbdCursor.y} ${nextVal ? "drawn" : "erased"}`, {
            force: true,
          });
        }
      }
    } else {
      switch (e.key.toLowerCase()) {
        case "p":
          e.preventDefault();
          setTool("pencil", { announce: true });
          break;
        case "e":
          e.preventDefault();
          setTool("eraser", { announce: true });
          break;
        case "l":
          e.preventDefault();
          setTool("line", { announce: true });
          break;
        case "r":
          e.preventDefault();
          setTool("rect", { announce: true });
          break;
        case "f":
          e.preventDefault();
          setTool("fill", { announce: true });
          break;
        case "c":
          e.preventDefault();
          setCheckerboard(!checkerboard, { announce: true });
          break;
        default:
          break;
      }
    }
  }

  function onDocumentKeyDown(e) {
    if (ditherDialog && (ditherDialog.open || ditherDialog.hasAttribute("open"))) return;
    const tag = e.target?.tagName;
    if (tag === "INPUT" || tag === "TEXTAREA" || tag === "SELECT") return;

    if (e.key === "Escape" && anchorPt) {
      e.preventDefault();
      clearAnchor();
      announcePolite(`${TOOL_LABELS[activeTool] || "Shape"} cancelled`, { force: true });
      return;
    }

    if ((e.ctrlKey || e.metaKey) && !e.altKey) {
      const k = e.key.toLowerCase();
      if (k === "z" && !e.shiftKey) {
        e.preventDefault();
        doUndo();
      } else if (k === "y" || (k === "z" && e.shiftKey)) {
        e.preventDefault();
        doRedo();
      }
    }
  }

  // ---- History & Clear --------------------------------------------------

  function doUndo() {
    const prev = history.undo();
    if (!prev) {
      clearAnchor();
      return;
    }
    clearAnchor({ rerender: false, syncDisplay: false });
    pixels = prev;
    updateHistoryButtons();
    render(pixels);
    scheduleVirtualDisplayFrame(pixels, { immediate: true });
    setDirty(!isPixelBufferEmpty(pixels));
    scheduleAutosave();
    announcePolite("Undid last edit");
  }

  function doRedo() {
    const next = history.redo();
    if (!next) {
      clearAnchor();
      return;
    }
    clearAnchor({ rerender: false, syncDisplay: false });
    pixels = next;
    updateHistoryButtons();
    render(pixels);
    scheduleVirtualDisplayFrame(pixels, { immediate: true });
    setDirty(!isPixelBufferEmpty(pixels));
    scheduleAutosave();
    announcePolite("Redid edit");
  }

  function doClear() {
    clearAnchor({ rerender: false, syncDisplay: false });
    clearPixelBuffer(pixels);
    commitMutation({ pushToHistory: true, immediateFrame: true, dirty: false });
    announcePolite("Canvas cleared");
  }

  // ---- Dither Import Flow -----------------------------------------------

  function selectDitherMode(mode) {
    selectedDitherMode = mode;
    for (const card of ditherCards) {
      const selected = card.dataset.dither === mode;
      card.classList.toggle("is-selected", selected);
      card.setAttribute("aria-pressed", String(selected));
    }
  }

  function cancelDitherPreviewRender() {
    if (ditherRenderFrame !== null) {
      if (win && typeof win.cancelAnimationFrame === "function") {
        win.cancelAnimationFrame(ditherRenderFrame);
      }
      ditherRenderFrame = null;
    }
  }

  function renderDitherPreviews() {
    if (!ditherGray) return;
    const threshold = Number(ditherThresholdInput?.value ?? 128);
    const invert = Boolean(ditherInvertInput?.checked);
    if (ditherThresholdVal) ditherThresholdVal.textContent = String(threshold);

    for (const mode of DITHER_MODES) {
      let out = ditherPreviews.get(mode);
      if (!out) {
        out = createPixelBuffer(PAINT_WIDTH, PAINT_HEIGHT);
        ditherPreviews.set(mode, out);
      }
      const result = applyDither(mode, ditherGray, PAINT_WIDTH, PAINT_HEIGHT, threshold, {
        invert,
        work: ditherWorkBuffer,
        out,
      });
      if (result !== out) {
        ditherPreviews.set(mode, result);
      }
      const previewCanvas = ditherPreviewCanvases.get(mode);
      if (previewCanvas) {
        renderPixelsToCanvas(previewCanvas, result);
      }
    }
  }

  function scheduleDitherPreviewRender() {
    if (!ditherGray) return;
    const threshold = Number(ditherThresholdInput?.value ?? 128);
    if (ditherThresholdVal) ditherThresholdVal.textContent = String(threshold);
    if (ditherRenderFrame !== null) return;
    if (win && typeof win.requestAnimationFrame === "function") {
      ditherRenderFrame = win.requestAnimationFrame(() => {
        ditherRenderFrame = null;
        renderDitherPreviews();
      });
    } else {
      renderDitherPreviews();
    }
  }

  function flushDitherPreviewRender() {
    if (ditherRenderFrame !== null) {
      cancelDitherPreviewRender();
      renderDitherPreviews();
    }
  }

  function openDitherWithRgba(rgba) {
    clearAnchor();
    cancelDitherPreviewRender();
    ditherGray = rgbaToGrayscale(rgba, PAINT_WIDTH, PAINT_HEIGHT);
    if (ditherThresholdInput) ditherThresholdInput.value = "128";
    if (ditherInvertInput) ditherInvertInput.checked = false;
    selectDitherMode("floyd-steinberg");
    renderDitherPreviews();
    if (ditherDialog) {
      dialogFocus.open(ditherDialog, { trigger: uploadBtn });
    }
  }

  function closeDitherDialog() {
    cancelDitherPreviewRender();
    if (ditherDialog) dialogFocus.close(ditherDialog);
  }

  function applySelectedDither() {
    flushDitherPreviewRender();
    const chosen = ditherPreviews.get(selectedDitherMode);
    if (!chosen) {
      closeDitherDialog();
      return;
    }
    pixels = clonePixelBuffer(chosen);
    commitMutation({ pushToHistory: true, immediateFrame: true });
    closeDitherDialog();
    announcePolite(`Loaded ${selectedDitherMode} image onto canvas`, { force: true });
  }

  // ---- Exports ----------------------------------------------------------

  function exportPng(scale) {
    const bg = scale === 1 ? "#ffffff" : "#c5d1be";
    const tmp = doc.createElement("canvas");
    tmp.width = SCREEN_WIDTH;
    tmp.height = SCREEN_HEIGHT;
    renderPixelsToCanvas(tmp, pixels);
    const dataUrl = exportScaledPngDataUrl(tmp, scale, { bg });
    if (dataUrl) {
      downloadDataUrl(dataUrl, `Paint_${exportTimestamp()}_${scale}x.png`);
      clearExportedDraftState();
      announcePolite(`Exported ${scale}x PNG`);
    }
    return dataUrl;
  }

  function exportXbm() {
    const xbmBytes = encodePixelsToXbm(pixels);
    const text = formatXbmFile(xbmBytes, "flipware_paint", PAINT_WIDTH, PAINT_HEIGHT);
    const blob = new Blob([text], { type: "text/plain;charset=utf-8" });
    downloadBlob(blob, `Paint_${exportTimestamp()}.xbm`);
    clearExportedDraftState();
    announcePolite("Exported XBM file");
    return text;
  }

  function exportBm() {
    const xbmBytes = encodePixelsToXbm(pixels);
    const bmBytes = encodeXbmToBm(xbmBytes);
    const blob = new Blob([bmBytes], { type: "application/octet-stream" });
    downloadBlob(blob, `Paint_${exportTimestamp()}.bm`);
    clearExportedDraftState();
    announcePolite("Exported BM file");
    return bmBytes;
  }

  // ---- Event Wiring -----------------------------------------------------

  canvas.addEventListener("pointerdown", onPointerDown);
  canvas.addEventListener("pointermove", onPointerMove);
  canvas.addEventListener("pointerup", onPointerUp);
  canvas.addEventListener("pointercancel", onPointerCancel);
  canvas.addEventListener("pointerleave", onPointerLeave);
  canvas.addEventListener("focus", onCanvasFocus);
  canvas.addEventListener("blur", onCanvasBlur);
  canvas.addEventListener("keydown", onCanvasKeyDown);
  doc.addEventListener("keydown", onDocumentKeyDown);

  for (const btn of toolBtns) {
    btn.addEventListener("click", () => setTool(btn.dataset.tool));
  }
  checkerBtn?.addEventListener("click", () => setCheckerboard(!checkerboard));
  undoBtn?.addEventListener("click", doUndo);
  redoBtn?.addEventListener("click", doRedo);
  clearBtn?.addEventListener("click", doClear);
  zoomOutBtn?.addEventListener("click", () => applyZoom(zoom - 1));
  zoomInBtn?.addEventListener("click", () => applyZoom(zoom + 1));

  uploadBtn?.addEventListener("click", () => uploadInput?.click());
  uploadInput?.addEventListener("change", async () => {
    const file = uploadInput.files?.[0];
    uploadInput.value = "";
    if (!file) return;
    const lowerName = String(file.name || "").toLowerCase();
    try {
      if (lowerName.endsWith(".xbm")) {
        const text = await readFileAsText(file);
        const decoded = parseXbmFile(text, {
          expectedWidth: PAINT_WIDTH,
          expectedHeight: PAINT_HEIGHT,
        });
        clearAnchor({ rerender: false, syncDisplay: false });
        pixels = clonePixelBuffer(decoded.pixels);
        commitMutation({ pushToHistory: true, immediateFrame: true });
        setStatus(`Imported ${file.name} (${PAINT_WIDTH}×${PAINT_HEIGHT})`);
        announcePolite(`Imported ${file.name} onto canvas`, { force: true });
        return;
      }
      if (lowerName.endsWith(".bm")) {
        const bytes = await readFileAsBytes(file);
        const decoded = decodeBmToPixels(bytes, { width: PAINT_WIDTH, height: PAINT_HEIGHT });
        clearAnchor({ rerender: false, syncDisplay: false });
        pixels = clonePixelBuffer(decoded.pixels);
        commitMutation({ pushToHistory: true, immediateFrame: true });
        setStatus(`Imported ${file.name} (${PAINT_WIDTH}×${PAINT_HEIGHT})`);
        announcePolite(`Imported ${file.name} onto canvas`, { force: true });
        return;
      }
      const rgba = await loadImageToRgba(file);
      openDitherWithRgba(rgba);
    } catch (e) {
      setStatus(`Import failed: ${e.message}`);
    }
  });

  draftRestoreBtn?.addEventListener("click", restoreSavedDraft);
  draftDiscardBtn?.addEventListener("click", discardSavedDraft);
  win?.addEventListener("pagehide", onPageHide);
  doc.addEventListener("visibilitychange", onVisibilityChange);

  for (const card of ditherCards) {
    card.addEventListener("click", () => selectDitherMode(card.dataset.dither));
  }
  ditherThresholdInput?.addEventListener("input", scheduleDitherPreviewRender);
  ditherInvertInput?.addEventListener("change", () => {
    cancelDitherPreviewRender();
    renderDitherPreviews();
  });
  ditherCloseBtn?.addEventListener("click", closeDitherDialog);
  ditherCancelBtn?.addEventListener("click", closeDitherDialog);
  ditherApplyBtn?.addEventListener("click", applySelectedDither);
  ditherDialog?.addEventListener("cancel", (e) => {
    e.preventDefault();
    closeDitherDialog();
  });

  exportPng1xBtn?.addEventListener("click", () => exportPng(1));
  exportPng4xBtn?.addEventListener("click", () => exportPng(4));
  exportXbmBtn?.addEventListener("click", () => exportXbm());
  exportBmBtn?.addEventListener("click", () => exportBm());

  connectBtn?.addEventListener("click", async () => {
    setStatus("Select your Flipper Zero in the browser prompt…");
    const res = await connection.connect();
    if (res.cancelled) {
      setStatus("Offline — drawing works without a Flipper connected");
    } else if (!res.ok) {
      setStatus(describeConnectError(res));
    }
  });

  liveToggleBtn?.addEventListener("click", async () => {
    if (!connection.connected) return;
    if (virtualDisplayActive) {
      await stopLivePreview();
    } else {
      await startLivePreview();
    }
  });

  disconnectBtn?.addEventListener("click", async () => {
    await connection.disconnect({ manual: true });
  });

  // Initial render & draft recovery check
  applyZoom(computeInitialZoom(canvas, win));
  updateHistoryButtons();
  updateDeviceControls();
  render(pixels);
  pendingDraft = readSavedDraft();
  if (pendingDraft) {
    showDraftBanner(pendingDraft);
  }

  function destroy() {
    clearAutosaveTimer();
    cancelDitherPreviewRender();
    setDirty(false);
    win?.removeEventListener("pagehide", onPageHide);
    doc.removeEventListener("visibilitychange", onVisibilityChange);
    throttler.cancel();
    unbindLifecycle();
    doc.removeEventListener("keydown", onDocumentKeyDown);
  }

  return {
    getPixels: () => clonePixelBuffer(pixels),
    setPixels: (next) => {
      clearAnchor({ rerender: false, syncDisplay: false });
      pixels = clonePixelBuffer(next);
      commitMutation({ pushToHistory: true, immediateFrame: true });
    },
    getZoom: () => zoom,
    getTool: () => activeTool,
    isDirty: () => isDirty,
    flushAutosave,
    isVirtualDisplayActive: () => virtualDisplayActive,
    openDitherWithRgba,
    exportPng,
    exportXbm,
    exportBm,
    connection,
    destroy,
  };
}

if (typeof document !== "undefined" && document.getElementById("paint-canvas")) {
  initPaintPage(document);
}
