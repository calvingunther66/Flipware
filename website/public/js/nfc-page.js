// The /nfc/ page: browser MIFARE Classic mfkey32v2 key recovery over Web Serial
// and offline manual/paste nonce cracking in a dedicated Web Worker.
// SPDX-License-Identifier: GPL-3.0-or-later

import { WebSerialTransport, NoCliError, RpcError } from "./flipper/rpc.js";
import { FlipperConnection, describePortOpenError } from "./flipper/connection.js";
import { inspectDevice } from "./flipper/installer.js";
import { createDialogFocus, transferFocus, captureFocusKey, restoreFocusKey, setHiddenWithFocus } from "./flipper/focus.js";
import { announcePolite } from "./a11y-announce.js";
import {
  parseMfkey32Log,
  validateManualNonces,
  mergeUserDictionary,
} from "./flipper/mfkey32.js";

export const MFKEY32_LOG_PATH = "/ext/nfc/.mfkey32.log";
export const USER_DICT_DIR_ROOT = "/ext/nfc";
export const USER_DICT_DIR = "/ext/nfc/assets";
export const USER_DICT_PATH = "/ext/nfc/assets/mf_classic_dict_user.nfc";
export const DEFAULT_TIMEOUT_SEC = 15;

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

const decoder = new TextDecoder();
const encoder = new TextEncoder();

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

export function initNfcPage({ createWorker = defaultCreateWorker } = {}) {
  const runner = createSolverRunner({ createWorker });

  const state = {
    session: null,
    device: null,
    busy: false,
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

  function transferFocusToFirst(fromEl, candidates) {
    if (!fromEl) return false;
    for (const candidate of candidates) {
      if (candidate && transferFocus(fromEl, candidate)) return true;
    }
    return false;
  }

  function clearManualFieldError(input) {
    if (!input) return;
    input.removeAttribute("aria-invalid");
    if (input.getAttribute("aria-describedby") === "manual-status") {
      input.removeAttribute("aria-describedby");
    }
  }

  function clearAllManualFieldErrors() {
    for (const id of Object.values(MANUAL_FIELD_IDS)) {
      clearManualFieldError($(id));
    }
  }

  function getTimeoutMs() {
    const input = $("timeout-sec");
    const parsed = Number.parseFloat(input ? input.value : String(DEFAULT_TIMEOUT_SEC));
    const sec = Number.isFinite(parsed) ? Math.min(120, Math.max(1, Math.round(parsed))) : DEFAULT_TIMEOUT_SEC;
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

  function updateControls() {
    const connected = Boolean(state.session && !state.session.closed);
    if ($("recover-btn")) $("recover-btn").disabled = !connected || state.busy;
    if ($("manual-solve-btn")) $("manual-solve-btn").disabled = state.busy;
    if ($("paste-solve-btn")) $("paste-solve-btn").disabled = state.busy;

    const fallbacks = [
      $("recover-btn"),
      $("manual-solve-btn"),
      $("paste-solve-btn"),
      $("timeout-sec"),
      $("disconnect"),
      $("connect"),
    ];

    const hideCancel = !state.busy;
    const cancelBtn = $("cancel-btn");
    if (cancelBtn) {
      if (hideCancel) transferFocusToFirst(cancelBtn, fallbacks);
      cancelBtn.hidden = hideCancel;
    }

    const hideClearLog = !connected || !state.writeVerified || state.busy;
    const clearLogBtn = $("clear-log-btn");
    if (clearLogBtn) {
      if (hideClearLog) transferFocusToFirst(clearLogBtn, fallbacks);
      clearLogBtn.hidden = hideClearLog;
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

  function renderResults() {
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
      if (copyAllBtn) copyAllBtn.hidden = true;
      return;
    }

    const focusKey = captureFocusKey(tbody);
    const active = document.activeElement;
    const focusInTbody = Boolean(active && tbody.contains(active));

    panel.hidden = false;
    tbody.textContent = "";

    const uniqueKeys = [];
    const seen = new Set();

    for (let i = 0; i < state.results.length; i++) {
      const row = state.results[i];
      if (row.key && !seen.has(row.key)) {
        seen.add(row.key);
        uniqueKeys.push(row.key);
      }

      const tr = document.createElement("tr");

      const tdSource = document.createElement("td");
      tdSource.textContent = row.source;

      const tdSector = document.createElement("td");
      tdSector.textContent = row.sectorLabel || "—";

      const tdStatus = document.createElement("td");
      const badge = document.createElement("span");
      badge.className = `nfc-badge ${row.statusKind || ""}`.trim();
      badge.textContent = row.status;
      tdStatus.append(badge);
      if (row.detail) {
        const detailEl = document.createElement("div");
        detailEl.className = "note small";
        detailEl.textContent = row.detail;
        tdStatus.append(detailEl);
      }

      const tdKey = document.createElement("td");
      if (row.key) {
        const code = document.createElement("code");
        code.className = "nfc-key-code";
        code.textContent = row.key;
        tdKey.append(code);
      } else {
        tdKey.textContent = "—";
      }

      const tdActions = document.createElement("td");
      tdActions.className = "col-actions";
      if (row.key) {
        const copyBtn = document.createElement("button");
        copyBtn.type = "button";
        copyBtn.className = "btn-inline";
        copyBtn.dataset.focusKey = `nfc:copy:${i}:${row.source}`;
        copyBtn.textContent = "Copy";
        copyBtn.setAttribute("aria-label", `Copy key ${row.key}`);
        copyBtn.addEventListener("click", () => copyText(row.key, copyBtn));
        tdActions.append(copyBtn);
      }

      tr.append(tdSource, tdSector, tdStatus, tdKey, tdActions);
      tbody.append(tr);
    }

    if (summary) {
      summary.textContent = `${uniqueKeys.length} unique key${uniqueKeys.length === 1 ? "" : "s"} recovered across ${state.results.length} row${state.results.length === 1 ? "" : "s"}.`;
    }
    if (copyAllBtn) {
      setHiddenWithFocus(copyAllBtn, uniqueKeys.length === 0, resultFallbacks);
      copyAllBtn.onclick = () => copyText(uniqueKeys.join("\n"), copyAllBtn);
    }

    if (focusKey || focusInTbody) {
      restoreFocusKey(tbody, focusKey, [copyAllBtn, ...resultFallbacks]);
    }
  }

  // ---- Confirm dialog for deleting .mfkey32.log --------------------------

  let confirmResolve = null;
  const confirmDialog = $("confirm-dialog");
  const dialogFocus = createDialogFocus({ fallback: () => $("recover-btn") });

  function openConfirmDelete() {
    if (!confirmDialog) return Promise.resolve(false);
    return new Promise((resolve) => {
      confirmResolve = resolve;
      dialogFocus.open(confirmDialog);
    });
  }

  function closeConfirm(value) {
    if (confirmDialog && confirmDialog.open) {
      dialogFocus.close(confirmDialog);
    }
    if (confirmResolve) {
      const r = confirmResolve;
      confirmResolve = null;
      r(value);
    }
  }

  if ($("confirm-cancel")) {
    $("confirm-cancel").addEventListener("click", () => closeConfirm(false));
  }
  if ($("confirm-ok")) {
    $("confirm-ok").addEventListener("click", () => closeConfirm(true));
  }
  if (confirmDialog) {
    confirmDialog.addEventListener("cancel", (e) => {
      e.preventDefault();
      closeConfirm(false);
    });
  }

  // ---- Shared batch solver for parsed log entries ------------------------

  async function solveEntries(entries, { sourceLabel, statusId }) {
    const timeoutMs = getTimeoutMs();
    const total = entries.length;
    let done = 0;
    const recoveredKeys = [];

    state.results = [];
    renderResults();
    setProgress(0, total);

    for (const entry of entries) {
      if (state.cancelled) {
        state.results.push({
          source: `${sourceLabel} line ${entry.lineNumber}`,
          sectorLabel: entry.ok ? `Sec ${entry.sector} Key ${entry.keyType}` : "—",
          status: "Cancelled",
          statusKind: "warn",
          key: null,
        });
        renderResults();
        continue;
      }

      if (!entry.ok) {
        done++;
        state.results.push({
          source: `${sourceLabel} line ${entry.lineNumber}`,
          sectorLabel: "—",
          status: "Invalid line",
          statusKind: "bad",
          key: null,
          detail: entry.error,
        });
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
      state.results.push(row);
      renderResults();
      setStatus(statusId, `Cracking nonce ${done + 1} of ${total} (${row.sectorLabel})…`);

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
      renderResults();
    }

    return recoveredKeys;
  }

  // ---- Automatic USB recovery --------------------------------------------

  async function runUsbRecovery() {
    if (!state.session || state.session.closed || state.busy) return;
    state.busy = true;
    state.cancelled = false;
    state.writeVerified = false;
    updateControls();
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
        return;
      }

      if (recoveredKeys.length === 0) {
        setStatus(
          "recover-status",
          "Finished scanning .mfkey32.log, but no keys were recovered.",
          "warn",
        );
        return;
      }

      // Read existing user dictionary if present; create /ext/nfc/assets if missing.
      setStatus("recover-status", `Reading ${USER_DICT_PATH}…`);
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

      const merged = mergeUserDictionary(existingDictText, recoveredKeys);

      if (!dictExists) {
        await state.session.mkdir(USER_DICT_DIR_ROOT);
        await state.session.mkdir(USER_DICT_DIR);
      }

      setStatus("recover-status", `Writing ${USER_DICT_PATH}…`);
      await state.session.writeFile(USER_DICT_PATH, encoder.encode(merged.text));
      state.writeVerified = true;

      const addedCount = merged.addedKeys.length;
      const uniqueRecoveredCount = new Set(recoveredKeys.map((k) => k.toUpperCase())).size;
      const alreadyCount = uniqueRecoveredCount - addedCount;
      const summaryMsg =
        addedCount > 0
          ? `Added ${addedCount} new key${addedCount === 1 ? "" : "s"} to ${USER_DICT_PATH} (${merged.totalCount} total${alreadyCount > 0 ? `, ${alreadyCount} already present` : ""}).`
          : `All ${uniqueRecoveredCount} recovered key${uniqueRecoveredCount === 1 ? "" : "s"} were already in ${USER_DICT_PATH} (${merged.totalCount} total).`;
      setStatus("recover-status", summaryMsg, "ok");
      log("info", summaryMsg);
      track("nfc_usb_recover", { recovered: uniqueRecoveredCount, added: addedCount });
    } catch (e) {
      log("error", e.stack || e.message);
      setStatus("recover-status", `Recovery failed: ${e.message}`, "bad");
    } finally {
      state.busy = false;
      updateControls();
    }
  }

  async function clearDeviceLog() {
    if (!state.session || state.session.closed || !state.writeVerified || state.busy) return;
    const confirmed = await openConfirmDelete();
    if (!confirmed) return;
    if (!state.session || state.session.closed) {
      setStatus("recover-status", "Flipper Zero disconnected before log could be cleared.", "warn");
      return;
    }

    state.busy = true;
    updateControls();
    try {
      await state.session.deletePath(MFKEY32_LOG_PATH);
      state.writeVerified = false;
      setStatus("recover-status", `Cleared ${MFKEY32_LOG_PATH} on your Flipper Zero.`, "ok");
      log("info", `Deleted ${MFKEY32_LOG_PATH}`);
    } catch (e) {
      log("error", e.stack || e.message);
      setStatus("recover-status", `Could not clear ${MFKEY32_LOG_PATH}: ${e.message}`, "bad");
    } finally {
      state.busy = false;
      updateControls();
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
      for (const fieldName of invalidFields) {
        const input = $(MANUAL_FIELD_IDS[fieldName]);
        if (!input) continue;
        input.setAttribute("aria-invalid", "true");
        input.setAttribute("aria-describedby", "manual-status");
        if (!firstInvalid) firstInvalid = input;
      }
      setStatus("manual-status", validation.errors[0], "bad");
      if (firstInvalid && typeof firstInvalid.focus === "function") {
        firstInvalid.focus();
      }
      return;
    }

    state.busy = true;
    state.cancelled = false;
    updateControls();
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

    try {
      const timeoutMs = getTimeoutMs();
      const res = await runner.solve(validation.params, { timeoutMs });
      if (res.cancelled || state.cancelled) {
        row.status = "Cancelled";
        row.statusKind = "warn";
        setStatus("manual-status", "Manual recovery cancelled.", "warn");
      } else if (res.timedOut) {
        row.status = "Timed out";
        row.statusKind = "warn";
        row.detail = `Exceeded ${Math.round(timeoutMs / 1000)}s limit`;
        setStatus("manual-status", "Recovery timed out before finding a key.", "warn");
      } else if (res.key) {
        row.status = "Recovered";
        row.statusKind = "ok";
        row.key = res.key;
        setStatus("manual-status", `Recovered key: ${res.key}`, "ok");
        track("nfc_manual_recover", { found: 1 });
      } else {
        row.status = "Not found";
        row.statusKind = "bad";
        row.detail = "No matching key found for this nonce pair.";
        setStatus("manual-status", "No matching key found for the entered nonces.", "bad");
      }
      setProgress(1, 1);
      renderResults();
    } catch (e) {
      row.status = "Error";
      row.statusKind = "bad";
      row.detail = e instanceof Error ? e.message : String(e);
      renderResults();
      setStatus("manual-status", `Recovery failed: ${e.message}`, "bad");
    } finally {
      state.busy = false;
      updateControls();
    }
  }

  async function runPastedLogRecovery(event) {
    event.preventDefault();
    if (state.busy) return;

    const raw = $("paste-log")?.value || "";
    const entries = parseMfkey32Log(raw);
    if (entries.length === 0) {
      setStatus("paste-status", "Paste at least one line from .mfkey32.log first.", "warn");
      return;
    }

    state.busy = true;
    state.cancelled = false;
    updateControls();

    try {
      const recovered = await solveEntries(entries, {
        sourceLabel: "Pasted log",
        statusId: "paste-status",
      });
      if (state.cancelled) {
        setStatus("paste-status", "Recovery cancelled.", "warn");
      } else if (recovered.length > 0) {
        const unique = new Set(recovered).size;
        setStatus(
          "paste-status",
          `Recovered ${unique} unique key${unique === 1 ? "" : "s"} from ${entries.length} line${entries.length === 1 ? "" : "s"}.`,
          "ok",
        );
        track("nfc_paste_recover", { lines: entries.length, unique });
      } else {
        setStatus("paste-status", "No keys recovered from pasted log lines.", "warn");
      }
    } finally {
      state.busy = false;
      updateControls();
    }
  }

  // ---- FlipperConnection wiring ------------------------------------------

  const conn = new FlipperConnection({
    log,
    canAutoReconnect: () => !state.busy,
    onConnected: async ({ session }) => {
      state.session = session;
      state.writeVerified = false;
      const dev = await inspectDevice(session);
      state.device = dev;

      if ($("d-name")) $("d-name").textContent = dev.name || "Flipper Zero";
      if ($("d-firmware")) {
        $("d-firmware").textContent = [dev.firmwareOrigin, dev.firmwareVersion].filter(Boolean).join(" ") || "connected";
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
      if (res.stage === "open") {
        setStatus("connect-status", describePortOpenError(res.error), "bad");
      } else if (res.error instanceof NoCliError) {
        setStatus("connect-status", res.error.message, "bad");
      } else {
        setStatus("connect-status", `Connection failed: ${res.error?.message || "unknown error"}`, "bad");
      }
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

  const webSerialSupported = WebSerialTransport.supported();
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
  for (const id of Object.values(MANUAL_FIELD_IDS)) {
    const input = $(id);
    if (input) {
      input.addEventListener("input", () => clearManualFieldError(input));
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
  if ($("paste-clear-btn")) {
    $("paste-clear-btn").addEventListener("click", () => {
      if ($("paste-log")) $("paste-log").value = "";
      setStatus("paste-status", "");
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
  };
}

if (typeof document !== "undefined" && !globalThis.__FLIPWARE_NFC_MANUAL_INIT__) {
  if (document.readyState === "loading") {
    document.addEventListener("DOMContentLoaded", () => initNfcPage());
  } else {
    initNfcPage();
  }
}
