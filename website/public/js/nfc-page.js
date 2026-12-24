// The /nfc/ page: browser MIFARE Classic mfkey32v2 key recovery over Web Serial
// and offline manual/paste nonce cracking in a dedicated Web Worker.
// SPDX-License-Identifier: GPL-3.0-or-later

import { WebSerialTransport, RpcError } from "./flipper/rpc.js";
import { FlipperConnection, describeConnectError } from "./flipper/connection.js";
import { inspectDevice } from "./flipper/installer.js";
import {
  createDialogFocus,
  transferFocus,
  captureFocusKey,
  restoreFocusKey,
  setDisabledWithFocus,
  setHiddenWithFocus,
} from "./flipper/focus.js";
import { createConfirmModal } from "./flipper/confirm-modal.js";
import { announcePolite } from "./a11y-announce.js";
import { parseMfkey32Log, validateManualNonces, mergeUserDictionary } from "./flipper/mfkey32.js";
import { hasNulByte } from "./flipper/binary-check.js";

export const MFKEY32_LOG_PATH = "/ext/nfc/.mfkey32.log";
export const USER_DICT_DIR_ROOT = "/ext/nfc";
export const USER_DICT_DIR = "/ext/nfc/assets";
export const USER_DICT_PATH = "/ext/nfc/assets/mf_classic_dict_user.nfc";
export const USER_DICT_FILENAME = "mf_classic_dict_user.nfc";
export const DEFAULT_TIMEOUT_SEC = 15;
export const MAX_LOG_FILE_BYTES = 1024 * 1024; // 1 MiB safe cap for local log parsing

const $ = (id) => document.getElementById(id);
const track = (name, params) => {
  if (window.gtag) window.gtag("event", name, params || {});
};

const MANUAL_FIELD_IDS = {
  cuid: "m-cuid",
  nt0: "m-nt0",
  nr0: "m-nr0",
  ar0: "m-ar0",
  nt1: "m-nt1",
  nr1: "m-nr1",
  ar1: "m-ar1",
};

const MANUAL_FIELD_ERROR_IDS = {
  cuid: "m-cuid-error",
  nt0: "m-nt0-error",
  nr0: "m-nr0-error",
  ar0: "m-ar0-error",
  nt1: "m-nt1-error",
  nr1: "m-nr1-error",
  ar1: "m-ar1-error",
};

const decoder = new TextDecoder();
const encoder = new TextEncoder();

function defaultDownloadBlob(blob, filename) {
  if (typeof URL === "undefined" || typeof URL.createObjectURL !== "function") return;
  const url = URL.createObjectURL(blob);
  try {
    const a = document.createElement("a");
    a.href = url;
    a.download = filename;
    document.body.append(a);
    a.click();
    a.remove();
  } finally {
    setTimeout(() => URL.revokeObjectURL(url), 1000);
  }
}

const BINARY_FILE_ERROR =
  "Binary file detected (contains NUL bytes). Only text .mfkey32.log files are supported.";

async function readLocalTextFile(file) {
  if (typeof file.arrayBuffer === "function") {
    const bytes = new Uint8Array(await file.arrayBuffer());
    if (hasNulByte(bytes)) {
      throw new Error(BINARY_FILE_ERROR);
    }
    return decoder.decode(bytes);
  }
  if (typeof file.text === "function") {
    const text = await file.text();
    if (text.includes("\0")) {
      throw new Error(BINARY_FILE_ERROR);
    }
    return text;
  }
  if (typeof FileReader !== "undefined") {
    const text = await new Promise((resolve, reject) => {
      const reader = new FileReader();
      reader.onload = () => resolve(typeof reader.result === "string" ? reader.result : "");
      reader.onerror = () => reject(reader.error || new Error("Could not read file."));
      reader.readAsText(file, "utf-8");
    });
    if (text.includes("\0")) {
      throw new Error(BINARY_FILE_ERROR);
    }
    return text;
  }
  throw new Error("File reading is not supported in this browser.");
}

// ---- Worker runner with per-nonce timeout & cancellation -----------------

function defaultCreateWorker() {
  return new Worker(new URL("./flipper/mfkey32-worker.js", import.meta.url), {
    type: "module",
  });
}

export function createSolverRunner({ createWorker = defaultCreateWorker } = {}) {
  let worker = null;
  let seq = 0;
  let active = null; // { id, timer, resolve, reject }

  function terminateWorker() {
    if (worker) {
      try {
        worker.terminate();
      } catch {
        // Ignore termination errors.
      }
      worker = null;
    }
  }

  function ensureWorker() {
    if (!worker) {
      worker = createWorker();
      worker.addEventListener("message", (event) => {
        const data = event.data || {};
        if (!active || data.id !== active.id) return;
        const cur = active;
        active = null;
        if (cur.timer) clearTimeout(cur.timer);
        if (data.ok) {
          cur.resolve({
            key: data.key || null,
            timedOut: Boolean(data.timedOut),
            durationMs: data.durationMs ?? 0,
          });
        } else {
          cur.reject(new Error(data.error || "Worker solver error"));
        }
      });
      worker.addEventListener("error", (err) => {
        const cur = active;
        active = null;
        if (cur?.timer) clearTimeout(cur.timer);
        terminateWorker();
        if (cur) {
          cur.reject(new Error(err?.message || "Worker execution failed"));
        }
      });
    }
    return worker;
  }

  function solve(params, { timeoutMs = DEFAULT_TIMEOUT_SEC * 1000 } = {}) {
    if (active) {
      return Promise.reject(new Error("Solver is already busy"));
    }
    const id = ++seq;
    const w = ensureWorker();
    return new Promise((resolve, reject) => {
      const timer =
        timeoutMs > 0
          ? setTimeout(() => {
              if (!active || active.id !== id) return;
              active = null;
              terminateWorker();
              resolve({ key: null, timedOut: true, durationMs: timeoutMs });
            }, timeoutMs + 150)
          : null;
      active = { id, timer, resolve, reject };
      w.postMessage({ id, params, timeoutMs });
    });
  }

  function cancel() {
    if (active) {
      const cur = active;
      active = null;
      if (cur.timer) clearTimeout(cur.timer);
      terminateWorker();
      cur.resolve({ key: null, timedOut: false, cancelled: true, durationMs: 0 });
    }
  }

  function dispose() {
    cancel();
    terminateWorker();
  }

  return { solve, cancel, dispose };
}

// ---- Page controller -----------------------------------------------------

export function initNfcPage({
  createWorker = defaultCreateWorker,
  downloadBlob = defaultDownloadBlob,
} = {}) {
  const runner = createSolverRunner({ createWorker });
  const webSerialSupported = WebSerialTransport.supported();

  const state = {
    session: null,
    device: null,
    busy: false,
    busyTrigger: null,
    cancelled: false,
    writeVerified: false,
    results: [], // { source, sectorLabel, status, statusKind, key, detail }
  };

  function log(level, msg) {
    const el = $("log");
    if (!el) return;
    const t = new Date().toTimeString().slice(0, 8);
    el.textContent += `${t} [${level}] ${msg}\n`;
    el.scrollTop = el.scrollHeight;
  }

  function isLiveRegion(el) {
    if (!el || typeof el.getAttribute !== "function") return false;
    const ariaLive = (el.getAttribute("aria-live") || "").trim().toLowerCase();
    if (ariaLive === "off") return false;
    if (ariaLive) return true;
    const role = (el.getAttribute("role") || "").trim().toLowerCase();
    return role === "status" || role === "alert";
  }

  function setStatus(id, text, kind = "") {
    const el = $(id);
    if (!el) return;
    el.textContent = text || "";
    el.className = kind ? `status ${kind}` : "status";
    if (text && !isLiveRegion(el)) announcePolite(text);
  }

  function setBusy(busy) {
    const next = Boolean(busy);
    if (next && !state.busy) {
      const active = document.activeElement;
      const busyTriggers = [
        $("recover-btn"),
        $("manual-solve-btn"),
        $("paste-solve-btn"),
        $("log-pick-btn"),
        $("log-file-input"),
        $("save-flipper-btn"),
        $("clear-log-btn"),
      ];
      state.busyTrigger = busyTriggers.includes(active) ? active : null;
    }
    state.busy = next;
    updateControls();
    if (!next) {
      state.busyTrigger = null;
    }
  }

  function addDescribedByToken(el, token) {
    if (!el || !token) return;
    const tokens = (el.getAttribute("aria-describedby") || "").split(/\s+/).filter(Boolean);
    if (!tokens.includes(token)) {
      tokens.push(token);
    }
    el.setAttribute("aria-describedby", tokens.join(" "));
  }

  function removeDescribedByToken(el, token) {
    if (!el || !token) return;
    const raw = el.getAttribute("aria-describedby");
    if (!raw) return;
    const remaining = raw.split(/\s+/).filter((id) => id && id !== token);
    if (remaining.length > 0) {
      el.setAttribute("aria-describedby", remaining.join(" "));
    } else {
      el.removeAttribute("aria-describedby");
    }
  }

  function clearFieldError(input, describedById) {
    if (!input) return;
    input.removeAttribute("aria-invalid");
    removeDescribedByToken(input, describedById);
  }

  function clearManualFieldError(fieldName) {
    const input = $(MANUAL_FIELD_IDS[fieldName]);
    const errorId = MANUAL_FIELD_ERROR_IDS[fieldName];
    const errorEl = errorId ? $(errorId) : null;
    if (errorEl) {
      errorEl.textContent = "";
      errorEl.hidden = true;
    }
    if (input) {
      clearFieldError(input, errorId);
      removeDescribedByToken(input, "manual-status");
    }
  }

  function clearAllManualFieldErrors() {
    for (const fieldName of Object.keys(MANUAL_FIELD_IDS)) {
      clearManualFieldError(fieldName);
    }
  }

  function getTimeoutMs() {
    const input = $("timeout-sec");
    const parsed = Number.parseFloat(input ? input.value : String(DEFAULT_TIMEOUT_SEC));
    const sec = Number.isFinite(parsed)
      ? Math.min(120, Math.max(1, Math.round(parsed)))
      : DEFAULT_TIMEOUT_SEC;
    if (input) input.value = String(sec);
    return sec * 1000;
  }

  function setProgress(done, total) {
    const wrap = $("progress");
    const barWrap = $("progress-bar");
    const bar = $("bar");
    if (!wrap || !barWrap || !bar) return;
    if (total <= 0) {
      wrap.hidden = true;
      return;
    }
    const pct = Math.min(100, Math.max(0, Math.round((done / total) * 100)));
    wrap.hidden = false;
    bar.style.width = `${pct}%`;
    barWrap.setAttribute("aria-valuenow", String(pct));
    barWrap.setAttribute("aria-valuetext", `${pct}% (${done}/${total})`);
  }

  function getUniqueRecoveredKeys() {
    const uniqueKeys = [];
    const seen = new Set();
    for (const row of state.results) {
      if (!row.key) continue;
      const normalized = row.key.toUpperCase();
      if (!seen.has(normalized)) {
        seen.add(normalized);
        uniqueKeys.push(normalized);
      }
    }
    return uniqueKeys;
  }

  function updateResultsActions({
    hasUniqueKeys = getUniqueRecoveredKeys().length > 0,
    fallbacks = [],
  } = {}) {
    const copyAllBtn = $("copy-all-btn");
    const downloadDictBtn = $("download-dict-btn");
    const saveFlipperBtn = $("save-flipper-btn");
    const connected = Boolean(state.session && !state.session.closed);
    const connecting = Boolean(conn?.connecting);
    const sdPresent = Boolean(state.device?.sdPresent);
    const actionFallbacks = state.busy
      ? [...fallbacks, downloadDictBtn, copyAllBtn]
      : [downloadDictBtn, copyAllBtn, ...fallbacks];

    if (copyAllBtn) {
      setHiddenWithFocus(copyAllBtn, !hasUniqueKeys, fallbacks);
    }

    if (!hasUniqueKeys) {
      if (downloadDictBtn) {
        downloadDictBtn.classList.remove("primary");
        setHiddenWithFocus(downloadDictBtn, true, fallbacks);
      }
      if (saveFlipperBtn) {
        saveFlipperBtn.classList.remove("primary");
        saveFlipperBtn.removeAttribute("title");
        setHiddenWithFocus(saveFlipperBtn, true, fallbacks);
        setDisabledWithFocus(saveFlipperBtn, true, fallbacks);
      }
      return;
    }

    if (downloadDictBtn) {
      setHiddenWithFocus(downloadDictBtn, false, fallbacks);
    }

    if (!webSerialSupported) {
      if (downloadDictBtn) downloadDictBtn.classList.add("primary");
      if (saveFlipperBtn) {
        saveFlipperBtn.classList.remove("primary");
        saveFlipperBtn.removeAttribute("title");
        setHiddenWithFocus(saveFlipperBtn, true, actionFallbacks);
        setDisabledWithFocus(saveFlipperBtn, true, actionFallbacks);
      }
      return;
    }

    if (!connected) {
      if (downloadDictBtn) downloadDictBtn.classList.add("primary");
      if (saveFlipperBtn) {
        saveFlipperBtn.textContent = "Connect Flipper to save";
        saveFlipperBtn.classList.remove("primary");
        saveFlipperBtn.removeAttribute("title");
        setHiddenWithFocus(saveFlipperBtn, false, actionFallbacks);
        setDisabledWithFocus(saveFlipperBtn, state.busy || connecting, actionFallbacks);
      }
      return;
    }

    if (sdPresent) {
      if (downloadDictBtn) downloadDictBtn.classList.remove("primary");
      if (saveFlipperBtn) {
        saveFlipperBtn.textContent = "Save to Flipper";
        saveFlipperBtn.classList.add("primary");
        saveFlipperBtn.removeAttribute("title");
        setHiddenWithFocus(saveFlipperBtn, false, actionFallbacks);
        setDisabledWithFocus(saveFlipperBtn, state.busy || connecting, actionFallbacks);
      }
      return;
    }

    if (downloadDictBtn) downloadDictBtn.classList.add("primary");
    if (saveFlipperBtn) {
      saveFlipperBtn.textContent = "Save to Flipper";
      saveFlipperBtn.classList.remove("primary");
      saveFlipperBtn.title = "Insert an SD card to save to Flipper";
      setHiddenWithFocus(saveFlipperBtn, false, actionFallbacks);
      setDisabledWithFocus(saveFlipperBtn, true, actionFallbacks);
    }
  }

  function updateControls() {
    const connected = Boolean(state.session && !state.session.closed);
    const hasUniqueKeys = getUniqueRecoveredKeys().length > 0;
    const cancelBtn = $("cancel-btn");
    const recoverBtn = $("recover-btn");
    const manualSolveBtn = $("manual-solve-btn");
    const pasteSolveBtn = $("paste-solve-btn");
    const logPickBtn = $("log-pick-btn");
    const logFileInput = $("log-file-input");
    const logDropzone = $("log-dropzone");
    const clearLogBtn = $("clear-log-btn");
    const timeoutSec = $("timeout-sec");
    const disconnectBtn = $("disconnect");
    const connectBtn = $("connect");

    if (cancelBtn && state.busy) {
      cancelBtn.hidden = false;
    }

    const busyFallbacks = [cancelBtn, timeoutSec, disconnectBtn, connectBtn];
    const idleFallbacks = [
      state.busyTrigger,
      recoverBtn,
      manualSolveBtn,
      pasteSolveBtn,
      logPickBtn,
      timeoutSec,
      disconnectBtn,
      connectBtn,
    ];
    const disableFallbacks = state.busy ? busyFallbacks : idleFallbacks;

    setDisabledWithFocus(recoverBtn, !connected || state.busy, disableFallbacks);
    setDisabledWithFocus(manualSolveBtn, state.busy, disableFallbacks);
    setDisabledWithFocus(pasteSolveBtn, state.busy, disableFallbacks);
    setDisabledWithFocus(logPickBtn, state.busy, disableFallbacks);
    setDisabledWithFocus(logFileInput, state.busy, disableFallbacks);
    if (logDropzone) logDropzone.classList.toggle("is-disabled", state.busy);
    updateResultsActions({ hasUniqueKeys, fallbacks: disableFallbacks });

    if (cancelBtn && !state.busy) {
      setHiddenWithFocus(cancelBtn, true, idleFallbacks);
    }

    const hideClearLog = !connected || !state.writeVerified || state.busy;
    if (clearLogBtn) {
      setHiddenWithFocus(clearLogBtn, hideClearLog, state.busy ? busyFallbacks : idleFallbacks);
    }
  }

  async function copyText(text, feedbackBtn) {
    try {
      if (navigator.clipboard && typeof navigator.clipboard.writeText === "function") {
        await navigator.clipboard.writeText(text);
      } else {
        throw new Error("Clipboard API unavailable");
      }
      if (feedbackBtn) {
        const orig = feedbackBtn.textContent;
        feedbackBtn.textContent = "Copied";
        setTimeout(() => {
          if (feedbackBtn.isConnected) feedbackBtn.textContent = orig;
        }, 1500);
      }
      announcePolite("Copied to clipboard.");
    } catch {
      announcePolite("Could not copy automatically; select the key text to copy.");
    }
  }

  let renderedResultsRef = state.results;
  const renderedRows = [];
  const uniqueKeys = new Set();

  function recomputeUniqueKeys() {
    uniqueKeys.clear();
    for (const row of state.results) {
      if (row.key) uniqueKeys.add(row.key.toUpperCase());
    }
  }

  function patchRowView(view, row, index) {
    if (view.source !== row.source) {
      view.tdSource.textContent = row.source;
      view.source = row.source;
      if (view.copyBtn) {
        view.copyBtn.dataset.focusKey = `nfc:copy:${index}:${row.source}`;
      }
    }

    const sectorLabel = row.sectorLabel || "—";
    if (view.sectorLabel !== sectorLabel) {
      view.tdSector.textContent = sectorLabel;
      view.sectorLabel = sectorLabel;
    }

    const badgeClass = `nfc-badge ${row.statusKind || ""}`.trim();
    if (view.statusKind !== badgeClass) {
      view.badge.className = badgeClass;
      view.statusKind = badgeClass;
    }
    if (view.status !== row.status) {
      view.badge.textContent = row.status;
      view.status = row.status;
    }

    const detail = row.detail || "";
    if (view.detail !== detail) {
      if (detail) {
        if (!view.detailEl) {
          view.detailEl = document.createElement("div");
          view.detailEl.className = "note small";
          view.tdStatus.append(view.detailEl);
        }
        view.detailEl.textContent = detail;
      } else if (view.detailEl) {
        view.detailEl.remove();
        view.detailEl = null;
      }
      view.detail = detail;
    }

    const key = row.key || null;
    if (view.key !== key) {
      if (key) {
        if (!view.keyCodeEl) {
          view.tdKey.textContent = "";
          view.keyCodeEl = document.createElement("code");
          view.keyCodeEl.className = "nfc-key-code";
          view.tdKey.append(view.keyCodeEl);
        }
        view.keyCodeEl.textContent = key;

        if (!view.copyBtn) {
          const copyBtn = document.createElement("button");
          copyBtn.type = "button";
          copyBtn.className = "btn-inline";
          copyBtn.textContent = "Copy";
          view.tdActions.append(copyBtn);
          view.copyBtn = copyBtn;
        }
        view.copyBtn.dataset.focusKey = `nfc:copy:${index}:${row.source}`;
        view.copyBtn.dataset.resultIndex = String(index);
        view.copyBtn.setAttribute("aria-label", `Copy key ${key}`);
      } else {
        if (view.keyCodeEl) {
          view.keyCodeEl.remove();
          view.keyCodeEl = null;
        }
        view.tdKey.textContent = "—";
        if (view.copyBtn) {
          view.copyBtn.remove();
          view.copyBtn = null;
        }
      }
      view.key = key;
    }
  }

  function createRowView(row, index) {
    const tr = document.createElement("tr");
    const tdSource = document.createElement("td");
    const tdSector = document.createElement("td");
    const tdStatus = document.createElement("td");
    const badge = document.createElement("span");
    tdStatus.append(badge);
    const tdKey = document.createElement("td");
    const tdActions = document.createElement("td");
    tdActions.className = "col-actions";
    tr.append(tdSource, tdSector, tdStatus, tdKey, tdActions);

    const view = {
      tr,
      tdSource,
      tdSector,
      tdStatus,
      badge,
      detailEl: null,
      tdKey,
      keyCodeEl: null,
      tdActions,
      copyBtn: null,
      source: null,
      sectorLabel: null,
      status: null,
      statusKind: null,
      detail: "",
      key: undefined,
    };
    patchRowView(view, row, index);
    return view;
  }

  function renderResults(updatedIndex) {
    const panel = $("results-panel");
    const tbody = $("results-body");
    const summary = $("results-summary");
    const copyAllBtn = $("copy-all-btn");
    if (!panel || !tbody) return;

    const resultFallbacks = [
      $("cancel-btn"),
      $("recover-btn"),
      $("manual-solve-btn"),
      $("paste-solve-btn"),
      $("timeout-sec"),
      $("disconnect"),
      $("connect"),
    ];

    if (state.results.length === 0) {
      setHiddenWithFocus(panel, true, resultFallbacks);
      tbody.textContent = "";
      renderedRows.length = 0;
      uniqueKeys.clear();
      renderedResultsRef = state.results;
      updateResultsActions({ hasUniqueKeys: false, fallbacks: resultFallbacks });
      setStatus("results-status", "");
      return;
    }

    const isReset =
      renderedResultsRef !== state.results || renderedRows.length > state.results.length;
    const focusKey = isReset ? captureFocusKey(tbody) : null;
    const active = document.activeElement;
    const focusInTbody = Boolean(isReset && active && tbody.contains(active));

    panel.hidden = false;

    if (isReset) {
      tbody.textContent = "";
      renderedRows.length = 0;
      uniqueKeys.clear();
      renderedResultsRef = state.results;
    }

    const appended = renderedRows.length < state.results.length;
    if (appended) {
      const fragment = document.createDocumentFragment();
      for (let i = renderedRows.length; i < state.results.length; i++) {
        const row = state.results[i];
        if (row.key) uniqueKeys.add(row.key.toUpperCase());
        const view = createRowView(row, i);
        renderedRows.push(view);
        fragment.append(view.tr);
      }
      tbody.append(fragment);
    }

    if (
      typeof updatedIndex === "number" &&
      updatedIndex >= 0 &&
      updatedIndex < renderedRows.length
    ) {
      const view = renderedRows[updatedIndex];
      const row = state.results[updatedIndex];
      const prevKey = view.key;
      const nextKey = row.key || null;
      if (prevKey && prevKey !== nextKey) {
        recomputeUniqueKeys();
      } else if (!prevKey && nextKey) {
        uniqueKeys.add(nextKey.toUpperCase());
      }
      patchRowView(view, row, updatedIndex);
    } else if (!isReset && !appended && updatedIndex === undefined) {
      let keysDirty = false;
      for (let i = 0; i < renderedRows.length; i++) {
        const view = renderedRows[i];
        const row = state.results[i];
        const prevKey = view.key;
        const nextKey = row.key || null;
        if (prevKey && prevKey !== nextKey) {
          keysDirty = true;
        } else if (!prevKey && nextKey) {
          uniqueKeys.add(nextKey.toUpperCase());
        }
        patchRowView(view, row, i);
      }
      if (keysDirty) recomputeUniqueKeys();
    }

    const hasUniqueKeys = uniqueKeys.size > 0;
    if (summary) {
      summary.textContent = `${uniqueKeys.size} unique key${uniqueKeys.size === 1 ? "" : "s"} recovered across ${state.results.length} row${state.results.length === 1 ? "" : "s"}.`;
    }
    updateResultsActions({ hasUniqueKeys, fallbacks: resultFallbacks });

    if (focusKey || focusInTbody) {
      restoreFocusKey(tbody, focusKey, [copyAllBtn, ...resultFallbacks]);
    }
  }

  function downloadUserDictionary() {
    const uniqueKeys = getUniqueRecoveredKeys();
    if (uniqueKeys.length === 0) return;
    const merged = mergeUserDictionary("", uniqueKeys);
    if (!merged.text) return;
    const blob = new Blob([merged.text], { type: "text/plain;charset=utf-8" });
    downloadBlob(blob, USER_DICT_FILENAME);
    announcePolite(`Downloaded ${USER_DICT_FILENAME}.`);
    track("nfc_download_dict", { keys: merged.totalCount });
  }

  async function saveKeysToFlipperDictionary(keys, { statusId }) {
    setStatus(statusId, `Reading ${USER_DICT_PATH}…`);
    let existingDictText = "";
    let dictExists = false;
    try {
      const dictBytes = await state.session.readFile(USER_DICT_PATH);
      existingDictText = decoder.decode(dictBytes);
      dictExists = true;
    } catch (e) {
      if (e instanceof RpcError && e.status === "ERROR_STORAGE_NOT_EXIST") {
        log("info", `${USER_DICT_PATH} does not exist yet; will create it`);
      } else {
        throw e;
      }
    }

    const merged = mergeUserDictionary(existingDictText, keys);

    if (!dictExists) {
      await state.session.mkdir(USER_DICT_DIR_ROOT);
      await state.session.mkdir(USER_DICT_DIR);
    }

    setStatus(statusId, `Writing ${USER_DICT_PATH}…`);
    await state.session.writeFile(USER_DICT_PATH, encoder.encode(merged.text));

    const addedCount = merged.addedKeys.length;
    const uniqueRecoveredCount = new Set(keys.map((k) => k.toUpperCase())).size;
    const alreadyCount = uniqueRecoveredCount - addedCount;
    const summaryMsg =
      addedCount > 0
        ? `Added ${addedCount} new key${addedCount === 1 ? "" : "s"} to ${USER_DICT_PATH} (${merged.totalCount} total${alreadyCount > 0 ? `, ${alreadyCount} already present` : ""}).`
        : `All ${uniqueRecoveredCount} recovered key${uniqueRecoveredCount === 1 ? "" : "s"} were already in ${USER_DICT_PATH} (${merged.totalCount} total).`;

    return { merged, addedCount, uniqueRecoveredCount, alreadyCount, summaryMsg };
  }

  async function saveResultsToFlipper() {
    if (!state.session || state.session.closed || state.busy) return;
    if (!state.device?.sdPresent) {
      setStatus(
        "results-status",
        "Insert an SD card in your Flipper Zero to save the user dictionary.",
        "warn",
      );
      return;
    }
    const uniqueKeys = getUniqueRecoveredKeys();
    if (uniqueKeys.length === 0) return;

    setBusy(true);
    try {
      const { addedCount, uniqueRecoveredCount, summaryMsg } = await saveKeysToFlipperDictionary(
        uniqueKeys,
        {
          statusId: "results-status",
        },
      );
      setStatus("results-status", summaryMsg, "ok");
      log("info", summaryMsg);
      track("nfc_results_save_flipper", { recovered: uniqueRecoveredCount, added: addedCount });
    } catch (e) {
      log("error", e.stack || e.message);
      setStatus("results-status", `Could not save to Flipper: ${e.message}`, "bad");
    } finally {
      setBusy(false);
    }
  }

  // ---- Confirm dialog for deleting .mfkey32.log --------------------------

  const dialogFocus = createDialogFocus({ fallback: () => $("recover-btn") });
  const confirmDelete = createConfirmModal({
    dialog: $("confirm-dialog"),
    cancelBtn: $("confirm-cancel"),
    okBtn: $("confirm-ok"),
    dialogFocus,
  });

  // ---- Shared batch solver for parsed log entries ------------------------

  async function solveEntries(entries, { sourceLabel, statusId }) {
    const timeoutMs = getTimeoutMs();
    const total = entries.length;
    let done = 0;
    const recoveredKeys = [];

    state.results = [];
    renderResults();
    setProgress(0, total);

    for (let i = 0; i < total; i++) {
      const entry = entries[i];
      if (state.cancelled) {
        for (let j = i; j < total; j++) {
          const remaining = entries[j];
          state.results.push({
            source: `${sourceLabel} line ${remaining.lineNumber}`,
            sectorLabel: remaining.ok ? `Sec ${remaining.sector} Key ${remaining.keyType}` : "—",
            status: "Cancelled",
            statusKind: "warn",
            key: null,
          });
        }
        renderResults();
        break;
      }

      if (!entry.ok) {
        while (i < total && !entries[i].ok) {
          const invalid = entries[i];
          done++;
          state.results.push({
            source: `${sourceLabel} line ${invalid.lineNumber}`,
            sectorLabel: "—",
            status: "Invalid line",
            statusKind: "bad",
            key: null,
            detail: invalid.error,
          });
          i++;
        }
        i--;
        setProgress(done, total);
        renderResults();
        continue;
      }

      const row = {
        source: `${sourceLabel} line ${entry.lineNumber}`,
        sectorLabel: `Sec ${entry.sector} Key ${entry.keyType}`,
        status: "Solving…",
        statusKind: "",
        key: null,
      };
      const rowIndex = state.results.length;
      state.results.push(row);
      renderResults();
      const progressMsg = `Cracking nonce ${done + 1} of ${total} (${row.sectorLabel})…`;
      setStatus(statusId, progressMsg);
      setStatus("solver-status", progressMsg);

      try {
        const res = await runner.solve(
          {
            uid: entry.uid,
            nt0: entry.nt0,
            nr0: entry.nr0,
            ar0: entry.ar0,
            nt1: entry.nt1,
            nr1: entry.nr1,
            ar1: entry.ar1,
          },
          { timeoutMs },
        );
        if (res.cancelled || state.cancelled) {
          row.status = "Cancelled";
          row.statusKind = "warn";
        } else if (res.timedOut) {
          row.status = "Timed out";
          row.statusKind = "warn";
          row.detail = `Exceeded ${Math.round(timeoutMs / 1000)}s limit`;
        } else if (res.key) {
          row.status = "Recovered";
          row.statusKind = "ok";
          row.key = res.key;
          recoveredKeys.push(res.key);
        } else {
          row.status = "Not found";
          row.statusKind = "bad";
          row.detail = "No matching key found for this nonce pair.";
        }
      } catch (err) {
        row.status = "Error";
        row.statusKind = "bad";
        row.detail = err instanceof Error ? err.message : String(err);
      }

      done++;
      setProgress(done, total);
      renderResults(rowIndex);
    }

    return recoveredKeys;
  }

  // ---- Automatic USB recovery --------------------------------------------

  async function runUsbRecovery() {
    if (!state.session || state.session.closed || state.busy) return;
    state.cancelled = false;
    state.writeVerified = false;
    setBusy(true);
    setProgress(0, 0);

    try {
      setStatus("recover-status", `Reading ${MFKEY32_LOG_PATH} from Flipper…`);
      let logBytes;
      try {
        logBytes = await state.session.readFile(MFKEY32_LOG_PATH);
      } catch (e) {
        if (e instanceof RpcError && e.status === "ERROR_STORAGE_NOT_EXIST") {
          setStatus(
            "recover-status",
            `No ${MFKEY32_LOG_PATH} file found on your Flipper Zero. Capture reader nonces first via NFC → Extra Actions → MIFARE Classic → Detect Reader, then try again.`,
            "warn",
          );
          log("info", `${MFKEY32_LOG_PATH} does not exist on SD card`);
          return;
        }
        throw e;
      }

      const logText = decoder.decode(logBytes);
      const entries = parseMfkey32Log(logText);
      if (entries.length === 0) {
        setStatus(
          "recover-status",
          `${MFKEY32_LOG_PATH} is empty. Capture reader nonces on your Flipper Zero (NFC → Extra Actions → MIFARE Classic → Detect Reader) and try again.`,
          "warn",
        );
        return;
      }

      log("info", `Read ${entries.length} line(s) from ${MFKEY32_LOG_PATH}`);
      const recoveredKeys = await solveEntries(entries, {
        sourceLabel: ".mfkey32.log",
        statusId: "recover-status",
      });

      if (state.cancelled) {
        setStatus("recover-status", "Key recovery cancelled.", "warn");
        setStatus("solver-status", "Key recovery cancelled.", "warn");
        return;
      }

      if (recoveredKeys.length === 0) {
        setStatus(
          "recover-status",
          "Finished scanning .mfkey32.log, but no keys were recovered.",
          "warn",
        );
        setStatus("solver-status", "No keys recovered from .mfkey32.log.", "warn");
        return;
      }

      const { addedCount, uniqueRecoveredCount, summaryMsg } = await saveKeysToFlipperDictionary(
        recoveredKeys,
        {
          statusId: "recover-status",
        },
      );
      state.writeVerified = true;

      setStatus("recover-status", summaryMsg, "ok");
      setStatus(
        "solver-status",
        `Recovered ${uniqueRecoveredCount} unique key${uniqueRecoveredCount === 1 ? "" : "s"} from ${entries.length} line${entries.length === 1 ? "" : "s"}.`,
        "ok",
      );
      log("info", summaryMsg);
      track("nfc_usb_recover", { recovered: uniqueRecoveredCount, added: addedCount });
    } catch (e) {
      log("error", e.stack || e.message);
      setStatus("recover-status", `Recovery failed: ${e.message}`, "bad");
      setStatus("solver-status", `Recovery failed: ${e.message}`, "bad");
    } finally {
      setBusy(false);
    }
  }

  async function clearDeviceLog() {
    if (!state.session || state.session.closed || !state.writeVerified || state.busy) return;
    const confirmed = await confirmDelete();
    if (!confirmed) return;
    if (!state.session || state.session.closed) {
      setStatus("recover-status", "Flipper Zero disconnected before log could be cleared.", "warn");
      return;
    }

    setBusy(true);
    try {
      await state.session.deletePath(MFKEY32_LOG_PATH);
      state.writeVerified = false;
      setStatus("recover-status", `Cleared ${MFKEY32_LOG_PATH} on your Flipper Zero.`, "ok");
      log("info", `Deleted ${MFKEY32_LOG_PATH}`);
    } catch (e) {
      log("error", e.stack || e.message);
      setStatus("recover-status", `Could not clear ${MFKEY32_LOG_PATH}: ${e.message}`, "bad");
    } finally {
      setBusy(false);
    }
  }

  // ---- Offline manual entry & pasted log recovery ------------------------

  async function runManualRecovery(event) {
    event.preventDefault();
    if (state.busy) return;

    const fields = {
      cuid: $("m-cuid")?.value || "",
      nt0: $("m-nt0")?.value || "",
      nr0: $("m-nr0")?.value || "",
      ar0: $("m-ar0")?.value || "",
      nt1: $("m-nt1")?.value || "",
      nr1: $("m-nr1")?.value || "",
      ar1: $("m-ar1")?.value || "",
    };

    clearAllManualFieldErrors();
    const validation = validateManualNonces(fields);
    if (!validation.ok) {
      let firstInvalid = null;
      const invalidFields = Array.isArray(validation.invalidFields) ? validation.invalidFields : [];
      const errors = Array.isArray(validation.errors) ? validation.errors : [];
      for (let i = 0; i < invalidFields.length; i++) {
        const fieldName = invalidFields[i];
        const input = $(MANUAL_FIELD_IDS[fieldName]);
        if (!input) continue;
        const errorId = MANUAL_FIELD_ERROR_IDS[fieldName];
        const errorEl = errorId ? $(errorId) : null;
        const message = errors[i] || errors[0] || `${fieldName} is invalid.`;
        input.setAttribute("aria-invalid", "true");
        if (errorEl) {
          errorEl.textContent = message;
          errorEl.hidden = false;
          addDescribedByToken(input, errorId);
        } else {
          addDescribedByToken(input, "manual-status");
        }
        if (!firstInvalid) firstInvalid = input;
      }
      const summary =
        invalidFields.length <= 1
          ? errors[0] || "Check the highlighted nonce field."
          : `${invalidFields.length} fields need valid 1 to 8 character hex values: ${invalidFields.join(", ")}.`;
      setStatus("manual-status", summary, "bad");
      if (firstInvalid && typeof firstInvalid.focus === "function") {
        firstInvalid.focus();
      }
      return;
    }

    state.cancelled = false;
    setBusy(true);
    setProgress(0, 1);

    const row = {
      source: "Manual input",
      sectorLabel: `cuid ${fields.cuid.trim().replace(/^0x/i, "").toLowerCase().padStart(8, "0")}`,
      status: "Solving…",
      statusKind: "",
      key: null,
    };
    state.results = [row];
    renderResults();
    setStatus("manual-status", "Cracking key in background worker…");
    setStatus("solver-status", "Cracking key in background worker…");

    try {
      const timeoutMs = getTimeoutMs();
      const res = await runner.solve(validation.params, { timeoutMs });
      if (res.cancelled || state.cancelled) {
        row.status = "Cancelled";
        row.statusKind = "warn";
        setStatus("manual-status", "Manual recovery cancelled.", "warn");
        setStatus("solver-status", "Key recovery cancelled.", "warn");
      } else if (res.timedOut) {
        row.status = "Timed out";
        row.statusKind = "warn";
        row.detail = `Exceeded ${Math.round(timeoutMs / 1000)}s limit`;
        setStatus("manual-status", "Recovery timed out before finding a key.", "warn");
        setStatus("solver-status", "Recovery timed out before finding a key.", "warn");
      } else if (res.key) {
        row.status = "Recovered";
        row.statusKind = "ok";
        row.key = res.key;
        setStatus("manual-status", `Recovered key: ${res.key}`, "ok");
        setStatus("solver-status", `Recovered key: ${res.key}`, "ok");
        track("nfc_manual_recover", { found: 1 });
      } else {
        row.status = "Not found";
        row.statusKind = "bad";
        row.detail = "No matching key found for this nonce pair.";
        setStatus("manual-status", "No matching key found for the entered nonces.", "bad");
        setStatus("solver-status", "No matching key found.", "bad");
      }
      setProgress(1, 1);
      renderResults(0);
    } catch (e) {
      row.status = "Error";
      row.statusKind = "bad";
      row.detail = e instanceof Error ? e.message : String(e);
      renderResults(0);
      setStatus("manual-status", `Recovery failed: ${e.message}`, "bad");
      setStatus("solver-status", `Recovery failed: ${e.message}`, "bad");
    } finally {
      setBusy(false);
    }
  }

  async function runLogFileRecovery(file) {
    if (!file || state.busy) return;

    const fileName = file.name || ".mfkey32.log";
    if (typeof file.size === "number" && file.size === 0) {
      setStatus("file-status", `${fileName} is empty.`, "warn");
      return;
    }
    if (typeof file.size === "number" && file.size > MAX_LOG_FILE_BYTES) {
      setStatus(
        "file-status",
        `${fileName} is too large (max ${Math.round(MAX_LOG_FILE_BYTES / (1024 * 1024))} MB). Split the log into smaller files and try again.`,
        "bad",
      );
      return;
    }

    let raw;
    try {
      raw = await readLocalTextFile(file);
    } catch (e) {
      setStatus("file-status", `Could not read ${fileName}: ${e.message}`, "bad");
      return;
    }

    if (!raw || !raw.trim()) {
      setStatus("file-status", `${fileName} is empty.`, "warn");
      return;
    }

    const entries = parseMfkey32Log(raw);
    if (!entries.some((entry) => entry.ok)) {
      setStatus(
        "file-status",
        `No valid mfkey32 nonce entries found in ${fileName}. Expected lines like "Sec 0 key A cuid …".`,
        "warn",
      );
      return;
    }

    if ($("paste-log")) {
      $("paste-log").value = raw;
    }
    setStatus("paste-status", "");

    state.cancelled = false;
    setBusy(true);

    try {
      const recovered = await solveEntries(entries, {
        sourceLabel: fileName,
        statusId: "file-status",
      });
      if (state.cancelled) {
        setStatus("file-status", "Recovery cancelled.", "warn");
        setStatus("solver-status", "Key recovery cancelled.", "warn");
      } else if (recovered.length > 0) {
        const unique = new Set(recovered.map((k) => k.toUpperCase())).size;
        const msg = `Recovered ${unique} unique key${unique === 1 ? "" : "s"} from ${fileName} (${entries.length} line${entries.length === 1 ? "" : "s"}).`;
        setStatus("file-status", msg, "ok");
        setStatus("solver-status", msg, "ok");
        track("nfc_file_recover", { lines: entries.length, unique });
      } else {
        const msg = `No keys recovered from ${fileName}.`;
        setStatus("file-status", msg, "warn");
        setStatus("solver-status", msg, "warn");
      }
    } finally {
      setBusy(false);
    }
  }

  async function runPastedLogRecovery(event) {
    event.preventDefault();
    if (state.busy) return;

    const pasteLog = $("paste-log");
    clearFieldError(pasteLog, "paste-status");
    const raw = pasteLog?.value || "";
    const entries = parseMfkey32Log(raw);
    if (entries.length === 0) {
      if (pasteLog) {
        pasteLog.setAttribute("aria-invalid", "true");
        addDescribedByToken(pasteLog, "paste-status");
      }
      setStatus("paste-status", "Paste at least one line from .mfkey32.log first.", "warn");
      if (pasteLog && typeof pasteLog.focus === "function") {
        pasteLog.focus();
      }
      return;
    }

    state.cancelled = false;
    setBusy(true);

    try {
      const recovered = await solveEntries(entries, {
        sourceLabel: "Pasted log",
        statusId: "paste-status",
      });
      if (state.cancelled) {
        setStatus("paste-status", "Recovery cancelled.", "warn");
        setStatus("solver-status", "Key recovery cancelled.", "warn");
      } else if (recovered.length > 0) {
        const unique = new Set(recovered.map((k) => k.toUpperCase())).size;
        const msg = `Recovered ${unique} unique key${unique === 1 ? "" : "s"} from ${entries.length} line${entries.length === 1 ? "" : "s"}.`;
        setStatus("paste-status", msg, "ok");
        setStatus("solver-status", msg, "ok");
        track("nfc_paste_recover", { lines: entries.length, unique });
      } else {
        setStatus("paste-status", "No keys recovered from pasted log lines.", "warn");
        setStatus("solver-status", "No keys recovered from pasted log lines.", "warn");
      }
    } finally {
      setBusy(false);
    }
  }

  // ---- FlipperConnection wiring ------------------------------------------

  const conn = new FlipperConnection({
    log,
    canAutoReconnect: () => !state.busy,
    onStateChange: () => {
      updateControls();
    },
    onConnected: async ({ session }) => {
      state.session = session;
      state.writeVerified = false;
      const dev = await inspectDevice(session);
      state.device = dev;

      if ($("d-name")) $("d-name").textContent = dev.name || "Flipper Zero";
      if ($("d-firmware")) {
        $("d-firmware").textContent =
          [dev.firmwareOrigin, dev.firmwareVersion].filter(Boolean).join(" ") || "connected";
      }
      const connectBar = $("connect-bar");
      const connectedBar = $("connected-bar");
      if (connectedBar) connectedBar.hidden = false;
      transferFocus(connectBar, $("disconnect"));
      if (connectBar) connectBar.hidden = true;
      setStatus("connect-status", "");
      updateControls();
      log("info", `Connected to ${dev.name || "Flipper Zero"}`);
    },
    onDisconnected: ({ reason, manual }) => {
      state.session = null;
      state.device = null;
      state.writeVerified = false;
      const connectBar = $("connect-bar");
      const connectedBar = $("connected-bar");
      if (connectBar) connectBar.hidden = false;
      transferFocus(connectedBar, $("connect"));
      if (connectedBar) connectedBar.hidden = true;
      updateControls();
      if (!manual && reason === "unexpected") {
        setStatus("connect-status", "Flipper Zero disconnected.", "warn");
      }
    },
  });

  async function handleConnectClick() {
    if (conn.connecting || conn.connected) return;
    setStatus("connect-status", "Connecting to Flipper Zero…");
    const res = await conn.connect();
    if (!res.ok) {
      if (res.cancelled) {
        setStatus("connect-status", "");
        return;
      }
      setStatus("connect-status", describeConnectError(res), "bad");
    }
  }

  async function handleDisconnectClick() {
    if (state.busy) {
      state.cancelled = true;
      runner.cancel();
    }
    await conn.disconnect({ manual: true });
    setStatus("connect-status", "Disconnected.");
  }

  // ---- Wire DOM listeners ------------------------------------------------

  if (!webSerialSupported) {
    if ($("usb-unsupported")) $("usb-unsupported").hidden = false;
    if ($("usb-controls")) $("usb-controls").hidden = true;
  } else {
    if ($("usb-unsupported")) $("usb-unsupported").hidden = true;
    if ($("usb-controls")) $("usb-controls").hidden = false;
    if ($("connect")) $("connect").addEventListener("click", handleConnectClick);
    if ($("disconnect")) $("disconnect").addEventListener("click", handleDisconnectClick);
    if ($("recover-btn")) $("recover-btn").addEventListener("click", runUsbRecovery);
    if ($("clear-log-btn")) $("clear-log-btn").addEventListener("click", clearDeviceLog);
    conn.bindLifecycle();
    conn.tryAutoReconnect().catch(() => {});
  }

  if ($("cancel-btn")) {
    $("cancel-btn").addEventListener("click", () => {
      state.cancelled = true;
      runner.cancel();
    });
  }

  if ($("manual-form")) {
    $("manual-form").addEventListener("submit", runManualRecovery);
  }
  for (const [fieldName, id] of Object.entries(MANUAL_FIELD_IDS)) {
    const input = $(id);
    if (input) {
      input.addEventListener("input", () => clearManualFieldError(fieldName));
    }
  }
  if ($("manual-clear-btn")) {
    $("manual-clear-btn").addEventListener("click", () => {
      $("manual-form")?.reset();
      clearAllManualFieldErrors();
      setStatus("manual-status", "");
    });
  }

  if ($("paste-form")) {
    $("paste-form").addEventListener("submit", runPastedLogRecovery);
  }
  const pasteLog = $("paste-log");
  if (pasteLog) {
    pasteLog.addEventListener("input", () => clearFieldError(pasteLog, "paste-status"));
  }
  if ($("paste-clear-btn")) {
    $("paste-clear-btn").addEventListener("click", () => {
      if (pasteLog) {
        pasteLog.value = "";
        clearFieldError(pasteLog, "paste-status");
      }
      setStatus("paste-status", "");
      setStatus("file-status", "");
    });
  }

  const logFileInput = $("log-file-input");
  const logPickBtn = $("log-pick-btn");
  const logDropzone = $("log-dropzone");
  if (logPickBtn && logFileInput) {
    logPickBtn.addEventListener("click", () => {
      if (!state.busy) logFileInput.click();
    });
  }
  if (logFileInput) {
    logFileInput.addEventListener("change", () => {
      const file = logFileInput.files?.[0];
      logFileInput.value = "";
      if (file) runLogFileRecovery(file);
    });
  }
  if (logDropzone) {
    logDropzone.addEventListener("click", (e) => {
      if (state.busy || !logFileInput) return;
      if (e.target === logPickBtn || logPickBtn?.contains(e.target)) return;
      logFileInput.click();
    });
    for (const type of ["dragenter", "dragover"]) {
      logDropzone.addEventListener(type, (e) => {
        e.preventDefault();
        if (!state.busy) logDropzone.classList.add("drag-over");
      });
    }
    for (const type of ["dragleave", "dragend"]) {
      logDropzone.addEventListener(type, () => {
        logDropzone.classList.remove("drag-over");
      });
    }
    logDropzone.addEventListener("drop", (e) => {
      e.preventDefault();
      logDropzone.classList.remove("drag-over");
      if (state.busy) return;
      const file = e.dataTransfer?.files?.[0];
      if (file) runLogFileRecovery(file);
    });
  }

  const resultsBody = $("results-body");
  if (resultsBody) {
    resultsBody.addEventListener("click", (event) => {
      const target = event.target;
      const el =
        target && typeof target.closest === "function" ? target : target?.parentElement || null;
      const copyBtn = el ? el.closest("button.btn-inline[data-result-index]") : null;
      if (!copyBtn || !resultsBody.contains(copyBtn)) return;
      const index = Number.parseInt(copyBtn.dataset.resultIndex || "", 10);
      if (!Number.isInteger(index) || index < 0 || index >= state.results.length) return;
      const key = state.results[index]?.key;
      if (key) {
        copyText(key, copyBtn);
      }
    });
  }

  const copyAllBtn = $("copy-all-btn");
  if (copyAllBtn) {
    copyAllBtn.addEventListener("click", () => {
      if (uniqueKeys.size === 0) return;
      copyText([...uniqueKeys].join("\n"), copyAllBtn);
    });
  }

  if ($("download-dict-btn")) {
    $("download-dict-btn").addEventListener("click", downloadUserDictionary);
  }
  if ($("save-flipper-btn")) {
    $("save-flipper-btn").addEventListener("click", () => {
      if (!webSerialSupported || state.busy || conn.connecting) return;
      if (!state.session || state.session.closed) {
        handleConnectClick();
        return;
      }
      saveResultsToFlipper();
    });
  }

  window.addEventListener("pagehide", () => {
    runner.dispose();
  });

  updateControls();

  return {
    state,
    conn,
    runner,
    runUsbRecovery,
    clearDeviceLog,
    runManualRecovery,
    runPastedLogRecovery,
    runLogFileRecovery,
    downloadUserDictionary,
    saveResultsToFlipper,
  };
}

if (typeof document !== "undefined" && !globalThis.__FLIPWARE_NFC_MANUAL_INIT__) {
  if (document.readyState === "loading") {
    document.addEventListener("DOMContentLoaded", () => initNfcPage());
  } else {
    initNfcPage();
  }
}
