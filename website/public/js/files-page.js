// The /files/ page: browser SD & internal file manager and .tgz backup/restore
// over Web Serial using the Flipper RPC storage protocol.
// SPDX-License-Identifier: GPL-3.0-or-later

import { WebSerialTransport, NoCliError, RpcError } from "./flipper/rpc.js";
import { FlipperConnection, clearStaleReconnectStatus } from "./flipper/connection.js";
import { createTgz } from "./flipper/tar.js";
import {
  isAsciiPath,
  readRestoreArchive,
  triggerDownload,
  backupInternalStorage,
  restoreInternalStorage,
} from "./flipper/backup.js";
import { inspectDevice } from "./flipper/installer.js";
import {
  supportsTarExtract,
  createAbortError,
  isAbortError,
  throwIfAborted,
} from "./flipper/packs.js";
import {
  transferFocus,
  setBusyButtonState,
  setDisabledWithFocus,
  setHiddenWithFocus,
  captureFocusKey,
  restoreFocusKey,
  isFocusable,
  createDialogFocus,
  preserveFocus,
} from "./flipper/focus.js";
import { createConfirmModal } from "./flipper/confirm-modal.js";
import { createLiveScreenController } from "./flipper/remote.js";
import {
  isInspectableSignalFile,
  isRiflBinary,
  parseSignalFile,
  createWaveformViewer,
} from "./flipper/signal-preview.js";
import { PLOTTER_HANDOFF_KEY } from "./flipper/pulse-slicer.js";
import { isSyntaxHighlightedFile, renderHighlightedHtml } from "./flipper/syntax-highlight.js";
import { announcePolite, announceAssertive } from "./a11y-announce.js";
import { createProgressScheduler } from "./flipper/progress-scheduler.js";
import { initLogToolbar } from "./log-toolbar.js";
import { setStatus, renderConnectError, TROUBLESHOOTING_FAQ_LINK } from "./status-banner.js";

const $ = (id) => document.getElementById(id);
const track = (name, params) => {
  if (window.gtag) window.gtag("event", name, params || {});
};

const EXT_RESTORE_TEMP_TGZ = "/ext/.flipware-ext-restore.tgz";
const EXT_RESTORE_TEMP_TAR = "/ext/.flipware-ext-restore.tar";
const EXT_UPLOAD_TEMP_TGZ = "/ext/.flipware-ext-upload.tgz";
const TAR_UPLOAD_MIN_ITEMS = 4;
export const MAX_EDITOR_BYTES = 512 * 1024;
export const HIDDEN_FILES_STORAGE_KEY = "flipware.files.showHidden";
export const LAST_PATH_STORAGE_KEY = "flipware.files.lastPath";
const EDITOR_UPDATE_DEBOUNCE_MS = 150;
const textEncoder = new TextEncoder();
export const EDITABLE_EXTENSIONS = new Set([
  ".sub",
  ".ir",
  ".nfc",
  ".rfid",
  ".ibtn",
  ".txt",
  ".js",
  ".json",
  ".md",
  ".log",
  ".cfg",
  ".ini",
]);

function readStorageItem(key) {
  try {
    return typeof window !== "undefined" && window.localStorage
      ? window.localStorage.getItem(key)
      : null;
  } catch {
    return null;
  }
}

function writeStorageItem(key, value) {
  try {
    if (typeof window !== "undefined" && window.localStorage) {
      window.localStorage.setItem(key, value);
    }
  } catch {
    /* ignore restricted or full localStorage */
  }
}

function removeStorageItem(key) {
  try {
    if (typeof window !== "undefined" && window.localStorage) {
      window.localStorage.removeItem(key);
    }
  } catch {
    /* ignore restricted localStorage */
  }
}

function parseSavedPath(raw) {
  if (typeof raw !== "string") return null;
  const trimmed = raw.trim().replace(/\/+$/, "");
  let root = null;
  if (trimmed === "/ext" || trimmed.startsWith("/ext/")) root = "/ext";
  else if (trimmed === "/int" || trimmed.startsWith("/int/")) root = "/int";
  else return null;
  if (trimmed === root) return { root, path: root };
  const rel = trimmed.slice(root.length + 1);
  const parts = rel.split("/");
  if (parts.some((seg) => !seg || seg === "." || seg === "..")) return null;
  return { root, path: trimmed };
}

function isHiddenEntry(entry) {
  return typeof entry?.name === "string" && entry.name.startsWith(".");
}

const state = {
  transport: null,
  session: null,
  device: null,
  root: "/ext",
  path: "/ext",
  storageInfo: null, // { totalSpace, freeSpace }
  entries: [], // [{ name, type: "DIR" | "FILE", size }]
  selected: new Set(), // full paths in current dir
  sortBy: "name",
  sortDir: "asc",
  showHidden: readStorageItem(HIDDEN_FILES_STORAGE_KEY) === "true",
  busy: false,
  activeAbort: null, // { controller, cancelling }
  pendingRestore: null, // { fileName, rawBytes, entries }
  editor: null, // { entry, fullPath, originalText, dirty }
};

let remote = null;
let waveformViewer = null;
let editorUpdateTimer = null;
let lastEditorGutterLineCount = -1;
let allowDirtyUnload = false;

// ---- Helpers -------------------------------------------------------------

export { isInspectableSignalFile, isSyntaxHighlightedFile, isAsciiPath };

export function isFapFile(name) {
  return typeof name === "string" && name.length > 4 && name.toLowerCase().endsWith(".fap");
}

export function validateEntryName(name) {
  if (!name || !name.trim()) return "Name cannot be empty.";
  if (name === "." || name === "..") return "Name cannot be '.' or '..'.";
  if (name.includes("/") || name.includes("\\")) return "Name cannot contain '/' or '\\'.";
  if (!/^[\x20-\x7e]+$/.test(name))
    return "Flipper storage only supports ASCII characters in names.";
  return null;
}

export function validateRelativePath(relPath) {
  if (typeof relPath !== "string" || !relPath.trim()) return "Path cannot be empty.";
  if (relPath.includes("\\")) return "Path cannot contain '\\'.";
  const parts = relPath.split("/");
  for (const seg of parts) {
    const err = validateEntryName(seg);
    if (err) return err;
  }
  return null;
}

export function isEditableFile(name) {
  if (typeof name !== "string") return false;
  const dot = name.lastIndexOf(".");
  if (dot <= 0) return false;
  return EDITABLE_EXTENSIONS.has(name.slice(dot).toLowerCase());
}

export function hasNulByte(bytes) {
  for (let i = 0; i < bytes.length; i++) {
    if (bytes[i] === 0) return true;
  }
  return false;
}

function createEnsureDir(session, basePath) {
  const made = new Set([basePath]);
  return async (relDir) => {
    const parts = relDir.split("/").filter(Boolean);
    let cur = basePath;
    for (const p of parts) {
      cur = joinPath(cur, p);
      if (!made.has(cur)) {
        await session.mkdir(cur);
        made.add(cur);
      }
    }
  };
}

function readAllDirectoryEntries(reader) {
  return new Promise((resolve, reject) => {
    const out = [];
    const step = () => {
      reader.readEntries(
        (batch) => {
          if (!batch || batch.length === 0) {
            resolve(out);
          } else {
            out.push(...batch);
            step();
          }
        },
        (err) => reject(err),
      );
    };
    step();
  });
}

function readFileEntry(fileEntry) {
  return new Promise((resolve, reject) => {
    fileEntry.file(resolve, reject);
  });
}

async function traverseFileSystemEntry(entry, prefix, files, dirs) {
  const relPath = prefix ? `${prefix}/${entry.name}` : entry.name;
  if (entry.isFile) {
    const file = await readFileEntry(entry);
    files.push({ file, relPath });
  } else if (entry.isDirectory) {
    dirs.push(relPath);
    const reader = entry.createReader();
    const children = await readAllDirectoryEntries(reader);
    for (const child of children) {
      await traverseFileSystemEntry(child, relPath, files, dirs);
    }
  }
}

export async function collectDroppedItems(dataTransfer) {
  const files = [];
  const dirs = [];
  if (!dataTransfer) return { files, dirs };

  const items = dataTransfer.items ? Array.from(dataTransfer.items) : [];
  const entries = [];
  for (const item of items) {
    if (typeof item.webkitGetAsEntry === "function") {
      const entry = item.webkitGetAsEntry();
      if (entry) entries.push(entry);
    }
  }

  if (entries.length) {
    for (const entry of entries) {
      await traverseFileSystemEntry(entry, "", files, dirs);
    }
    return { files, dirs };
  }

  const flatFiles = dataTransfer.files ? Array.from(dataTransfer.files) : [];
  for (const file of flatFiles) {
    const relPath = (file.webkitRelativePath || file.name || "").replace(/^\/+/, "");
    files.push({ file, relPath });
  }
  return { files, dirs };
}

export function isProtectedIntPath(p) {
  return p === "/int" || p.startsWith("/int/");
}

export function formatBytes(n) {
  if (!Number.isFinite(n) || n < 0) return "0 B";
  if (n < 1024) return `${n} B`;
  if (n < 1024 * 1024) return `${(n / 1024).toFixed(1)} KB`;
  if (n < 1024 * 1024 * 1024) return `${(n / (1024 * 1024)).toFixed(1)} MB`;
  return `${(n / (1024 * 1024 * 1024)).toFixed(1)} GB`;
}

function joinPath(dir, name) {
  return dir.endsWith("/") ? dir + name : `${dir}/${name}`;
}

function parentPath(p, root) {
  if (p === root) return root;
  const idx = p.lastIndexOf("/");
  if (idx <= root.length) return root;
  return p.slice(0, idx);
}

export function formatRpcError(err) {
  if (err instanceof NoCliError) {
    return "The Flipper didn't answer. If it has a PIN, unlock it, then connect again. If it's on a screen that uses USB (like Bad USB or U2F), go back to the desktop first.";
  }
  if (err instanceof RpcError) {
    switch (err.status) {
      case "ERROR_STORAGE_NOT_READY":
        return "Storage is not ready. Make sure an SD card is inserted and mounted, then try again.";
      case "ERROR_STORAGE_EXIST":
        return "A file or folder with that name already exists.";
      case "ERROR_STORAGE_NOT_EXIST":
        return "That file or folder no longer exists on the Flipper. Try refreshing the folder.";
      case "ERROR_STORAGE_DENIED":
        return "Access denied by the Flipper for that path. System files on /int may be protected.";
      case "ERROR_STORAGE_INVALID_NAME":
        return "The Flipper rejected that name. Use only printable ASCII characters and avoid special symbols.";
      case "ERROR_STORAGE_DIR_NOT_EMPTY":
        return "That folder is not empty. Confirm recursive deletion to remove it and its contents.";
      case "ERROR_STORAGE_INTERNAL":
        return "The Flipper reported an internal storage error. Check that the SD card has free space and is seated properly.";
      case "ERROR_BUSY":
        return "The Flipper is busy with another operation. Close any running app on the Flipper and try again.";
      case "ERROR_APP_SYSTEM_LOCKED":
        return "Another app is already running on the Flipper. Exit the current app on the Flipper and try again.";
      case "ERROR_APP_CANT_START":
        return "Could not start that app on the Flipper. Check that the .fap file matches your firmware API version and try again.";
      default:
        return `The Flipper returned an error (${err.status}). Check the USB cable and storage, then try again.`;
    }
  }
  return err && err.message ? err.message : String(err);
}

function log(level, msg) {
  const el = $("log");
  if (!el) return;
  el.textContent += `[${new Date().toISOString().slice(11, 19)}] ${level}: ${msg}\n`;
}

function clearEditorError() {
  setStatus("editor-error", "");
  const actionsEl = $("editor-error-actions");
  if (actionsEl) {
    actionsEl.textContent = "";
    actionsEl.hidden = true;
  }
}

function setEditorError(message, { link = null } = {}) {
  setStatus("editor-error", message, "bad");
  const actionsEl = $("editor-error-actions");
  if (!actionsEl) return;
  actionsEl.textContent = "";
  if (link && link.href && link.text) {
    const a = document.createElement("a");
    a.className = link.className ? `status-link ${link.className}` : "status-link";
    a.href = link.href;
    if (link.target) a.target = link.target;
    if (link.rel) a.rel = link.rel;
    a.textContent = link.text;
    actionsEl.append(a);
    actionsEl.hidden = false;
  } else {
    actionsEl.hidden = true;
  }
}

function busyExplorerFocusFallbacks() {
  return [document.querySelector(".file-table-wrap"), $("connect"), $("main")];
}

function cancelTransferFocusFallbacks() {
  return [
    firstInteractiveRowControl(),
    activeRootButton(),
    $("mkdir-btn"),
    document.querySelector(".file-table-wrap"),
    $("disconnect"),
    $("connect"),
    $("main"),
  ];
}

function syncCancelTransferButton() {
  const btn = $("cancel-transfer-btn");
  if (!btn) return;
  const active = state.activeAbort;
  const progressWrap = $("progress");
  const show = Boolean(active && !active.locked && progressWrap && !progressWrap.hidden);
  setHiddenWithFocus(btn, !show, cancelTransferFocusFallbacks);
  if (!show) {
    btn.disabled = false;
    btn.textContent = "Cancel";
    return;
  }
  setDisabledWithFocus(btn, Boolean(active.cancelling), cancelTransferFocusFallbacks);
  btn.textContent = active.cancelling ? "Cancelling…" : "Cancel";
}

function lockActiveTransferCancel(locked = true) {
  if (!state.activeAbort) return;
  state.activeAbort.locked = Boolean(locked);
  syncCancelTransferButton();
}

function cancelActiveTransfer() {
  if (!state.activeAbort || state.activeAbort.cancelling || state.activeAbort.locked) return;
  state.activeAbort.cancelling = true;
  state.activeAbort.controller.abort(createAbortError());
  progressScheduler.cancel("transfer");
  const stageEl = $("stage");
  if (stageEl) stageEl.textContent = "Cancelling…";
  syncCancelTransferButton();
  announcePolite("Cancelling transfer…", { force: true });
}
const progressScheduler = createProgressScheduler((_id, { stage, percent }) => {
  const wrap = $("progress");
  if (!wrap) return;
  wrap.hidden = false;
  const rounded = Math.round(percent);
  $("bar").style.width = `${percent === 0 || percent === 100 ? percent : percent.toFixed(1)}%`;
  const bar = $("progress-bar");
  bar.setAttribute("aria-valuenow", String(rounded));
  bar.setAttribute("aria-valuetext", `${rounded}%`);
  const stageEl = $("stage");
  const displayStage = state.activeAbort?.cancelling ? "Cancelling…" : stage;
  if (stageEl) stageEl.textContent = displayStage;
  syncCancelTransferButton();
  if (displayStage && !state.activeAbort?.cancelling)
    announcePolite(displayStage, { throttleMs: 1000 });
});

function setProgress(percent, stageText = "") {
  const wrap = $("progress");
  if (percent === null) {
    progressScheduler.cancel("transfer");
    if (wrap) setHiddenWithFocus(wrap, true, cancelTransferFocusFallbacks);
    const stage = $("stage");
    if (stage) stage.textContent = "";
    syncCancelTransferButton();
    return;
  }
  if (state.activeAbort?.cancelling) {
    if (wrap) wrap.hidden = false;
    const stage = $("stage");
    if (stage) stage.textContent = "Cancelling…";
    syncCancelTransferButton();
    return;
  }
  const clamped = Number.isFinite(percent) ? Math.min(100, Math.max(0, percent)) : 0;
  const normalized = Math.round(clamped * 10) / 10;
  progressScheduler.schedule("transfer", {
    stage: stageText ?? "",
    percent: normalized,
  });
}

const dialogFocus = createDialogFocus({
  container: () => $("explorer"),
  fallback: () => [firstInteractiveRowControl(), $("mkdir-btn"), $("connect")],
});

function openDialog(dialog, options) {
  dialogFocus.open(dialog, options);
}

function closeDialog(dialog, options) {
  dialogFocus.close(dialog, options);
}

let confirmAction = () => Promise.resolve(false);

// ---- UI Rendering --------------------------------------------------------

function activeRootButton() {
  return state.root === "/int" ? $("root-int") : $("root-ext");
}

function firstInteractiveRowControl() {
  const tbody = $("file-list");
  if (!tbody) return null;
  for (const el of tbody.querySelectorAll("button, input, a[href]")) {
    if (isFocusable(el)) return el;
  }
  return null;
}

function focusedRowIndex() {
  const tbody = $("file-list");
  const active = document.activeElement;
  if (!tbody || !active || !tbody.contains(active)) return -1;
  const tr = active.closest("tr");
  if (!tr) return -1;
  const rows = [...tbody.querySelectorAll("tr:not(.empty-row)")];
  return rows.indexOf(tr);
}

function nearestRowControl(rowIndex) {
  if (rowIndex < 0) return null;
  const tbody = $("file-list");
  if (!tbody) return null;
  const rows = [...tbody.querySelectorAll("tr:not(.empty-row)")];
  if (!rows.length) return null;
  const targetRow = rows[Math.min(rowIndex, rows.length - 1)];
  for (const el of targetRow.querySelectorAll("button, input, a[href]")) {
    if (isFocusable(el)) return el;
  }
  return null;
}

function refreshControls() {
  const connected = !!state.session;
  const connectBar = $("connect-bar");
  const connectedBar = $("connected-bar");
  const explorer = $("explorer");
  const connectBtn = $("connect");
  const disconnectBtn = $("disconnect");

  const connectBlocked = state.busy || connection.connecting;
  const controlFallbacks = state.busy ? busyExplorerFocusFallbacks : cancelTransferFocusFallbacks;
  setBusyButtonState(connectBtn, connectBlocked);
  connectBtn.textContent = connection.reconnecting
    ? "Reconnecting…"
    : connection.connecting
      ? "Connecting…"
      : "Connect";
  setDisabledWithFocus(disconnectBtn, state.busy || connection.connecting, controlFallbacks);
  setDisabledWithFocus($("root-ext"), state.busy || !connected, controlFallbacks);
  setDisabledWithFocus($("root-int"), state.busy || !connected, controlFallbacks);
  setDisabledWithFocus($("refresh-btn"), state.busy || !connected, controlFallbacks);
  if ($("toggle-hidden-btn")) {
    setDisabledWithFocus($("toggle-hidden-btn"), state.busy || !connected, controlFallbacks);
    $("toggle-hidden-btn").setAttribute("aria-pressed", String(state.showHidden));
  }
  setDisabledWithFocus($("upload-btn"), state.busy || !connected, controlFallbacks);
  setDisabledWithFocus($("upload-folder-btn"), state.busy || !connected, controlFallbacks);
  setDisabledWithFocus($("mkdir-btn"), state.busy || !connected, controlFallbacks);
  setDisabledWithFocus($("backup-btn"), state.busy || !connected, controlFallbacks);
  setDisabledWithFocus($("restore-btn"), state.busy || !connected, controlFallbacks);

  const editorDialog = $("editor-dialog");
  const editorOpen = Boolean(
    state.editor && editorDialog && (editorDialog.open || editorDialog.hasAttribute("open")),
  );

  if (connected) {
    connectedBar.hidden = false;
    explorer.hidden = false;
    if (!editorOpen) transferFocus(connectBar, disconnectBtn);
    connectBar.hidden = true;
    $("empty-state").hidden = true;
  } else {
    connectBar.hidden = false;
    $("empty-state").hidden = false;
    if (!editorOpen) transferFocus(connectedBar, connectBtn) || transferFocus(explorer, connectBtn);
    connectedBar.hidden = true;
    explorer.hidden = true;
  }
  setDisabledWithFocus($("live-screen-btn"), state.busy || !connected, controlFallbacks);
  if (remote) remote.syncDisabled();
  const editorSave = $("editor-save");
  const editorClose = $("editor-close");
  const editorDisconnectBanner = $("editor-disconnect-banner");
  const editorDownloadCopy = $("editor-download-copy");
  const editorCopyText = $("editor-copy-text");
  const editorReconnect = $("editor-reconnect");
  const plotterSaveOpen = $("waveform-plotter-save-open");
  const plotterOpenUnsaved = $("waveform-plotter-open-unsaved");
  const plotterCancel = $("waveform-plotter-cancel");
  const showDisconnectBanner = Boolean(state.editor && !connected);
  const editorControlFallbacks = () => [
    showDisconnectBanner ? editorReconnect : null,
    $("editor-textarea"),
    $("waveform-canvas"),
    editorClose,
    editorDialog,
  ];

  if (editorSave) {
    setDisabledWithFocus(editorSave, state.busy || !connected, editorControlFallbacks);
  }
  setDisabledWithFocus(editorClose, state.busy, editorControlFallbacks);
  setDisabledWithFocus(editorDownloadCopy, state.busy, editorControlFallbacks);
  setDisabledWithFocus(editorCopyText, state.busy, editorControlFallbacks);
  if (editorReconnect) {
    setBusyButtonState(editorReconnect, connectBlocked);
    editorReconnect.textContent = connection.reconnecting
      ? "Reconnecting…"
      : connection.connecting
        ? "Connecting…"
        : "Reconnect";
  }
  if (editorDisconnectBanner) {
    const wasHidden = editorDisconnectBanner.hidden;
    setHiddenWithFocus(editorDisconnectBanner, !showDisconnectBanner, [
      editorSave,
      $("editor-textarea"),
      editorClose,
    ]);
    if (showDisconnectBanner && wasHidden && editorOpen) {
      announceAssertive(
        "Flipper disconnected. Your unsaved edits are still here. Reconnect to save back to your Flipper, or keep a local copy.",
        { force: true },
      );
    }
  }
  if (plotterSaveOpen) {
    if (!connected) {
      setBusyButtonState(plotterSaveOpen, false);
      setDisabledWithFocus(plotterSaveOpen, true, editorControlFallbacks);
    } else {
      setBusyButtonState(plotterSaveOpen, state.busy);
    }
  }
  setDisabledWithFocus(plotterOpenUnsaved, state.busy, editorControlFallbacks);
  setDisabledWithFocus(plotterCancel, state.busy, editorControlFallbacks);

  $("root-ext").setAttribute("aria-pressed", String(state.root === "/ext"));
  $("root-int").setAttribute("aria-pressed", String(state.root === "/int"));
  $("backup-btn").textContent =
    state.root === "/int" ? "Back up Internal (.tgz)" : "Back up SD (.tgz)";
  $("dropzone").textContent = `Drop files or folders here to upload to ${state.path}`;
  syncSelectAll();

  if (state.device) {
    $("d-name").textContent = state.device.name;
    $("d-firmware").textContent = state.device.firmware;
    const label = state.root === "/int" ? "Internal" : "SD card";
    if (state.storageInfo) {
      $("d-storage").textContent = `${label}: ${formatBytes(state.storageInfo.freeSpace)} free`;
      $("storage-detail").textContent =
        `${formatBytes(state.storageInfo.freeSpace)} free of ${formatBytes(state.storageInfo.totalSpace)}`;
    } else {
      $("d-storage").textContent = `${label}: unavailable`;
      $("storage-detail").textContent = "";
    }
  }
}

function renderBreadcrumbs() {
  const nav = $("breadcrumbs");
  nav.innerHTML = "";
  const parts = state.path.split("/").filter(Boolean); // ["ext", "subghz", ...]
  let accum = "";
  parts.forEach((part, idx) => {
    if (idx > 0) {
      const sep = document.createElement("span");
      sep.className = "crumb-sep";
      sep.setAttribute("aria-hidden", "true");
      sep.textContent = "/";
      nav.append(sep);
    }
    accum += "/" + part;
    const target = accum;
    const btn = document.createElement("button");
    btn.type = "button";
    btn.className = "crumb-btn";
    btn.dataset.focusKey = `crumb:${target}`;
    btn.textContent = idx === 0 ? "/" + part : part;
    if (idx === parts.length - 1) {
      btn.setAttribute("aria-current", "location");
      btn.disabled = true;
    } else {
      btn.disabled = state.busy;
      btn.addEventListener("click", () => navigateTo(target));
    }
    nav.append(btn);
  });
}

function visibleEntries() {
  return state.showHidden ? state.entries : state.entries.filter((entry) => !isHiddenEntry(entry));
}

function formatEmptyDirectoryMessage() {
  const hiddenCount = state.entries.length;
  if (!state.showHidden && hiddenCount > 0) {
    return `No visible items (${hiddenCount} hidden item${hiddenCount === 1 ? "" : "s"}). Enable Hidden files to view them.`;
  }
  return "This folder is empty.";
}

function formatDirectorySummary() {
  const visibleCount = visibleEntries().length;
  if (visibleCount === 0) {
    return formatEmptyDirectoryMessage();
  }
  return `${visibleCount} item${visibleCount === 1 ? "" : "s"}.`;
}

function formatStorageRootLabel(root = state.root) {
  return root === "/int" ? "Internal (/int)" : "SD card (/ext)";
}

function announceDirectoryStatus(action, { deselectedCount = 0 } = {}) {
  const summary = formatDirectorySummary();
  if (action === "refresh") {
    announcePolite(`Refreshed ${state.path}. ${summary}`, { force: true });
    return;
  }
  if (action === "toggleHidden") {
    const toggleLabel = state.showHidden ? "Hidden files shown." : "Hidden files hidden.";
    const deselectedSuffix =
      deselectedCount > 0
        ? ` ${deselectedCount} hidden item${deselectedCount === 1 ? "" : "s"} deselected.`
        : "";
    announcePolite(`${toggleLabel} ${summary}${deselectedSuffix}`);
    return;
  }
  if (action === "navigate") {
    announcePolite(`Opened ${state.path}. ${summary}`);
    return;
  }
  if (action === "switchRoot") {
    announcePolite(`Switched to ${formatStorageRootLabel(state.root)}. ${summary}`);
  }
}

function sortedEntries() {
  const dir = state.sortDir === "asc" ? 1 : -1;
  return [...visibleEntries()].sort((a, b) => {
    if (state.sortBy === "type") {
      if (a.type !== b.type) return (a.type === "DIR" ? -1 : 1) * dir;
      return a.name.localeCompare(b.name);
    }
    if (state.sortBy === "size") {
      const sa = a.type === "DIR" ? -1 : a.size;
      const sb = b.type === "DIR" ? -1 : b.size;
      if (sa !== sb) return (sa - sb) * dir;
      return a.name.localeCompare(b.name);
    }
    // Default "name": folders first, then alphabetical
    if (a.type !== b.type) return a.type === "DIR" ? -1 : 1;
    return a.name.localeCompare(b.name) * dir;
  });
}

function updateSortHeaders() {
  for (const th of document.querySelectorAll("#file-explorer-table thead th[aria-sort]")) {
    const btn = th.querySelector(".sort-btn");
    if (!btn) continue;
    const col = btn.dataset.sort;
    th.setAttribute(
      "aria-sort",
      col === state.sortBy ? (state.sortDir === "asc" ? "ascending" : "descending") : "none",
    );
  }
}

function renderTable() {
  const tbody = $("file-list");
  const prevKey = !state.busy ? captureFocusKey(tbody) : null;
  const prevRowIdx = prevKey ? focusedRowIndex() : -1;
  const frag = document.createDocumentFragment();
  updateSortHeaders();

  if (state.path !== state.root) {
    const tr = document.createElement("tr");
    tr.innerHTML = `<td class="col-select"></td><td></td><td class="col-type">Parent folder</td><td class="col-size">—</td><td class="col-actions"></td>`;
    const btn = document.createElement("button");
    btn.type = "button";
    btn.className = "entry-link";
    btn.dataset.focusKey = "entry:..:open";
    btn.textContent = "..";
    btn.setAttribute("aria-label", "Go to parent folder");
    btn.disabled = state.busy;
    btn.addEventListener("click", () => navigateTo(parentPath(state.path, state.root)));
    tr.children[1].append(btn);
    frag.append(tr);
  }

  const list = sortedEntries();
  if (!list.length) {
    const tr = document.createElement("tr");
    tr.className = "empty-row";
    const td = document.createElement("td");
    td.colSpan = 5;
    td.textContent = formatEmptyDirectoryMessage();
    tr.append(td);
    frag.append(tr);
  }

  for (const entry of list) {
    const fullPath = joinPath(state.path, entry.name);
    const isDir = entry.type === "DIR";
    const tr = document.createElement("tr");

    // Selection checkbox
    const tdSel = document.createElement("td");
    tdSel.className = "col-select";
    const cb = document.createElement("input");
    cb.type = "checkbox";
    cb.dataset.focusKey = `entry:${fullPath}:select`;
    cb.dataset.entryPath = fullPath;
    cb.checked = state.selected.has(fullPath);
    if (cb.checked) tr.classList.add("row-selected");
    cb.disabled = state.busy;
    cb.setAttribute("aria-label", `Select ${entry.name}`);
    cb.addEventListener("change", () => {
      if (cb.checked) state.selected.add(fullPath);
      else state.selected.delete(fullPath);
      tr.classList.toggle("row-selected", cb.checked);
      syncSelectAll();
    });
    tdSel.append(cb);
    tr.append(tdSel);

    // Name
    const tdName = document.createElement("td");
    const editable = !isDir && isEditableFile(entry.name);
    if (isDir) {
      const btn = document.createElement("button");
      btn.type = "button";
      btn.className = "entry-link";
      btn.dataset.focusKey = `entry:${fullPath}:open`;
      btn.textContent = entry.name + "/";
      btn.disabled = state.busy;
      btn.addEventListener("click", () => navigateTo(fullPath));
      tdName.append(btn);
    } else if (editable) {
      const btn = document.createElement("button");
      btn.type = "button";
      btn.className = "entry-link entry-file-link";
      btn.dataset.focusKey = `entry:${fullPath}:open`;
      btn.textContent = entry.name;
      btn.disabled = state.busy;
      btn.addEventListener("click", () => openEditor(entry));
      tdName.append(btn);
    } else {
      tdName.textContent = entry.name;
    }
    tr.append(tdName);

    // Type
    const tdType = document.createElement("td");
    tdType.className = "col-type";
    tdType.textContent = isDir ? "Folder" : "File";
    tr.append(tdType);

    // Size
    const tdSize = document.createElement("td");
    tdSize.className = "col-size";
    tdSize.textContent = isDir ? "—" : formatBytes(entry.size);
    tr.append(tdSize);

    // Actions
    const tdAct = document.createElement("td");
    tdAct.className = "col-actions";
    const addAction = (label, handler, sepBefore = false) => {
      if (sepBefore) {
        const sep = document.createElement("span");
        sep.className = "action-sep";
        sep.setAttribute("aria-hidden", "true");
        sep.textContent = "·";
        tdAct.append(sep);
      }
      const btn = document.createElement("button");
      btn.type = "button";
      btn.className = "action-link";
      btn.dataset.focusKey = `entry:${fullPath}:${label.toLowerCase()}`;
      btn.textContent = label;
      btn.setAttribute("aria-label", `${label} ${entry.name}`);
      btn.disabled = state.busy;
      btn.addEventListener("click", handler);
      tdAct.append(btn);
    };
    const launchable = !isDir && isFapFile(entry.name) && fullPath.startsWith("/ext/");
    const inspectable = !isDir && isInspectableSignalFile(entry.name);
    if (!isDir) {
      let hasPrior = false;
      if (launchable) {
        addAction("Open", () => launchApp(entry), hasPrior);
        hasPrior = true;
      }
      if (inspectable) {
        addAction("Inspect", () => openEditor(entry, { focusWaveform: true }), hasPrior);
        hasPrior = true;
        addAction("Open in Pulse Plotter", () => openEntryInPulsePlotter(entry), hasPrior);
      }
      if (editable) {
        addAction("Edit", () => openEditor(entry, { focusWaveform: false }), hasPrior);
        hasPrior = true;
      }
      addAction("Download", () => downloadEntry(entry), hasPrior);
      addAction("Rename", () => openRenameDialog(entry), true);
      addAction("Delete", () => deleteEntry(entry), true);
    } else {
      addAction("Download", () => downloadFolder(entry), false);
      addAction("Rename", () => openRenameDialog(entry), true);
      addAction("Delete", () => deleteEntry(entry), true);
    }
    tr.append(tdAct);
    frag.append(tr);
  }
  tbody.replaceChildren(frag);
  syncSelectAll();
  if (prevKey) {
    restoreFocusKey(tbody, prevKey, [
      nearestRowControl(prevRowIdx),
      firstInteractiveRowControl(),
      $("mkdir-btn"),
    ]);
  }
}

function syncRowSelection() {
  const tbody = $("file-list");
  if (tbody) {
    for (const cb of tbody.querySelectorAll('input[type="checkbox"]')) {
      const selected = state.selected.has(cb.dataset.entryPath);
      cb.checked = selected;
      cb.closest("tr")?.classList.toggle("row-selected", selected);
    }
  }
  syncSelectAll();
}

function syncBusyState() {
  refreshControls();
  if (!state.session) return;
  const fallbacks = state.busy ? busyExplorerFocusFallbacks : cancelTransferFocusFallbacks;
  const nav = $("breadcrumbs");
  if (nav) {
    for (const btn of nav.querySelectorAll('.crumb-btn:not([aria-current="location"])')) {
      setDisabledWithFocus(btn, state.busy, fallbacks);
    }
  }
  const tbody = $("file-list");
  if (tbody) {
    for (const el of tbody.querySelectorAll("button, input")) {
      setDisabledWithFocus(el, state.busy, fallbacks);
    }
  }
}

function syncSelectAll() {
  const fallbacks = state.busy ? busyExplorerFocusFallbacks : cancelTransferFocusFallbacks;
  const all = $("select-all");
  if (all) {
    const totalCount = visibleEntries().length;
    const selectedCount = state.selected.size;
    setDisabledWithFocus(all, state.busy || totalCount === 0, fallbacks);
    all.checked = totalCount > 0 && selectedCount === totalCount;
    all.indeterminate = selectedCount > 0 && selectedCount < totalCount;
  }
  const delBtn = $("delete-selected-btn");
  if (delBtn) {
    const count = state.selected.size;
    setHiddenWithFocus(delBtn, !state.session || count === 0, fallbacks);
    setDisabledWithFocus(delBtn, state.busy || !state.session || count === 0, fallbacks);
    delBtn.textContent = `Delete selected (${count})`;
  }
}

function renderAll() {
  refreshControls();
  if (state.session) {
    renderBreadcrumbs();
    renderTable();
  }
}

// ---- Connection Lifecycle ------------------------------------------------

function clearSessionState() {
  state.session = null;
  state.transport = null;
  state.device = null;
  state.storageInfo = null;
  state.entries = [];
  state.selected.clear();
  if (remote) remote.detachSession();
  if (state.editor && !state.editor.dirty) {
    cancelPendingEditorUpdate();
    hidePlotterPrompt();
    clearEditorError();
    state.editor = null;
    const editorDialog = $("editor-dialog");
    if (editorDialog) closeDialog(editorDialog);
  }
  setProgress(null);
}

const connection = new FlipperConnection({
  log,
  canAutoReconnect: () => !state.busy,
  onStateChange: (status) => {
    if (status === "reconnecting") {
      setStatus("connect-status", "Reconnecting to Flipper…");
    } else if (status === "connecting") {
      setStatus("connect-status", "Connecting…");
    }
    renderAll();
  },
  onConnected: async ({ session, transport, auto }) => {
    const device = await inspectDevice(session, {
      protobuf: false,
      extStorage: false,
      intStorage: false,
      power: false,
      extFiles: false,
    });
    state.transport = transport;
    state.session = session;
    state.device = device;
    if (remote) await remote.attachSession(session);
    const saved = parseSavedPath(readStorageItem(LAST_PATH_STORAGE_KEY));
    const initialRoot = saved ? saved.root : "/ext";
    const initialPath = saved ? saved.path : "/ext";
    state.root = initialRoot;
    state.path = initialPath;
    track("files_connect", { result: "ok" });
    if (initialPath !== "/ext") {
      try {
        await loadDirectory(initialPath, { refreshStorage: true });
      } catch (err) {
        log("warn", `Saved path ${initialPath} unavailable (${err.message}); falling back to /ext`);
        removeStorageItem(LAST_PATH_STORAGE_KEY);
        state.root = "/ext";
        state.path = "/ext";
        await loadDirectory("/ext", { refreshStorage: true });
      }
    } else {
      await loadDirectory("/ext", { refreshStorage: true });
    }
    setStatus("connect-status", auto ? "Auto-connected via USB." : "Connected.", "ok");
    if (state.editor) {
      clearEditorError();
      setStatus("editor-status", "Reconnected. You can now save your changes.", "ok");
    }
    renderAll();
    const editorDialog = $("editor-dialog");
    if (state.editor && editorDialog && (editorDialog.open || editorDialog.hasAttribute("open"))) {
      if (!editorDialog.contains(document.activeElement)) {
        const target =
          (isFocusable($("editor-save")) && $("editor-save")) ||
          (isFocusable($("editor-textarea")) && $("editor-textarea")) ||
          $("editor-close");
        if (isFocusable(target)) target.focus();
      }
    }
  },
  onBeforeDisconnect: async () => {
    if (state.activeAbort && !state.activeAbort.cancelling) {
      state.activeAbort.cancelling = true;
      state.activeAbort.controller.abort(createAbortError("The Flipper was disconnected."));
    }
    if (remote) await remote.detachSession();
  },
  onDisconnected: ({ reason }) => {
    clearSessionState();
    setStatus("files-status", "");
    if (reason === "manual") {
      setStatus("connect-status", "Disconnected.");
    } else if (reason === "unexpected" && !state.busy) {
      setStatus("connect-status", "The Flipper was disconnected.", "warn");
    }
    renderAll();
  },
});

async function disconnect({ quiet = false, manual = true } = {}) {
  await connection.disconnect({ manual, reason: quiet ? "quiet" : manual ? "manual" : "teardown" });
}

async function tryAutoConnect() {
  const res = await connection.tryAutoReconnect();
  clearStaleReconnectStatus(res, connection, $("connect-status"), () =>
    setStatus("connect-status", ""),
  );
  renderAll();
  return res.ok;
}

async function connect() {
  if (state.busy || connection.connecting) return;
  const container = $("connect-status")?.closest(".device-bar") || $("file-manager");
  return preserveFocus(
    container,
    async () => {
      setStatus("connect-status", "");
      setStatus("files-status", "");
      if (state.editor) clearEditorError();
      const res = await connection.connect();
      if (res.ok || res.cancelled) {
        renderAll();
        return;
      }
      if (res.stage !== "request" && res.stage !== "open") {
        clearSessionState();
      }
      const { reason, message } = renderConnectError("connect-status", res, {
        onRetry: connect,
        formatError: formatRpcError,
      });
      if (reason === "no_answer" || reason === "error") {
        track("files_connect", { result: reason });
      }
      if (state.editor) {
        if (message) setEditorError(message, { link: TROUBLESHOOTING_FAQ_LINK });
        else clearEditorError();
      }
      renderAll();
    },
    { fallback: () => [$("disconnect"), $("connect")] },
  );
}

// ---- Directory Navigation & Storage --------------------------------------

async function refreshStorageInfo(root = state.root) {
  if (!state.session) return;
  try {
    state.storageInfo = await state.session.storageInfo(root);
  } catch (e) {
    state.storageInfo = null;
    log("warn", `storageInfo(${root}): ${e.message}`);
  }
}

async function loadDirectory(targetPath, { refreshStorage = false } = {}) {
  if (!state.session) return;
  if (refreshStorage) await refreshStorageInfo(state.root);
  const entries = await state.session.list(targetPath);
  state.path = targetPath;
  state.entries = entries;
  state.selected.clear();
  writeStorageItem(LAST_PATH_STORAGE_KEY, targetPath);
}

async function refreshCurrentDirectory() {
  if (!state.session || state.busy) return;
  let refreshed = false;
  await runBusy(async () => {
    await loadDirectory(state.path, { refreshStorage: true });
    refreshed = true;
  });
  if (refreshed && state.session) {
    announceDirectoryStatus("refresh");
  }
}

function toggleHiddenFiles() {
  if (!state.session || state.busy) return;
  state.showHidden = !state.showHidden;
  writeStorageItem(HIDDEN_FILES_STORAGE_KEY, String(state.showHidden));
  let deselectedCount = 0;
  if (!state.showHidden) {
    for (const entry of state.entries) {
      if (isHiddenEntry(entry) && state.selected.delete(joinPath(state.path, entry.name))) {
        deselectedCount++;
      }
    }
  }
  const btn = $("toggle-hidden-btn");
  if (btn) btn.setAttribute("aria-pressed", String(state.showHidden));
  renderTable();
  announceDirectoryStatus("toggleHidden", { deselectedCount });
}

async function navigateTo(targetPath) {
  if (!state.session || state.busy) return;
  const explorer = $("explorer");
  const hadExplorerFocus = Boolean(
    explorer &&
      document.activeElement &&
      (document.activeElement === explorer || explorer.contains(document.activeElement)),
  );
  const prevEntries = state.entries;
  const prevPath = state.path;
  state.busy = true;
  setStatus("files-status", "");
  syncBusyState();
  if (remote && (remote.streaming || remote.input.isHolding())) {
    await remote.pauseForBusy("Paused during transfer…");
  }
  let loaded = false;
  try {
    await loadDirectory(targetPath);
    loaded = true;
  } catch (e) {
    log("error", `list(${targetPath}): ${e.message}`);
    setStatus("files-status", formatRpcError(e), "bad");
  }
  state.busy = false;
  if (state.entries !== prevEntries || state.path !== prevPath) {
    renderAll();
  } else {
    syncBusyState();
  }
  if (hadExplorerFocus) {
    restoreFocusKey(null, null, [firstInteractiveRowControl(), activeRootButton()]);
  }
  if (loaded && state.session) {
    announceDirectoryStatus("navigate");
  }
  if (remote && remote.modalOpen) await remote.resumeAfterBusy();
}

async function switchRoot(root) {
  if (!state.session || state.busy || state.root === root) return;
  const explorer = $("explorer");
  const hadExplorerFocus = Boolean(
    explorer &&
      document.activeElement &&
      (document.activeElement === explorer || explorer.contains(document.activeElement)),
  );
  const prevEntries = state.entries;
  const prevPath = state.path;
  state.busy = true;
  setStatus("files-status", "");
  const prevRoot = state.root;
  state.root = root;
  syncBusyState();
  if (remote && (remote.streaming || remote.input.isHolding())) {
    await remote.pauseForBusy("Paused during transfer…");
  }
  let switched = false;
  try {
    await loadDirectory(root, { refreshStorage: true });
    switched = true;
  } catch (e) {
    log("error", `switchRoot(${root}): ${e.message}`);
    state.root = prevRoot;
    setStatus("files-status", formatRpcError(e), "bad");
  }
  state.busy = false;
  if (state.entries !== prevEntries || state.path !== prevPath) {
    renderAll();
  } else {
    syncBusyState();
  }
  if (hadExplorerFocus) {
    restoreFocusKey(null, null, [firstInteractiveRowControl(), activeRootButton()]);
  }
  if (switched && state.session) {
    announceDirectoryStatus("switchRoot");
  }
  if (remote && remote.modalOpen) await remote.resumeAfterBusy();
}

// ---- File Operations -----------------------------------------------------

async function runBusy(fn, { cancellable = false } = {}) {
  if (!state.session || state.busy) return;
  const explorer = $("explorer");
  const rowIndex = focusedRowIndex();
  await preserveFocus(
    explorer,
    async () => {
      const prevEntries = state.entries;
      const prevPath = state.path;
      const controller = cancellable ? new AbortController() : null;
      state.busy = true;
      state.activeAbort = controller ? { controller, cancelling: false, locked: false } : null;
      setStatus("files-status", "");
      syncBusyState();
      if (remote && (remote.streaming || remote.input.isHolding())) {
        await remote.pauseForBusy("Paused during transfer…");
      }
      try {
        await fn(controller ? controller.signal : null);
      } catch (e) {
        if (isAbortError(e)) {
          log("info", "Transfer cancelled.");
          setStatus("files-status", "Transfer cancelled.");
          announcePolite("Transfer cancelled.", { force: true });
        } else {
          log("error", e.stack || e.message);
          setStatus("files-status", formatRpcError(e), "bad");
        }
      } finally {
        state.activeAbort = null;
        setProgress(null);
        state.busy = false;
        if (state.entries !== prevEntries || state.path !== prevPath) {
          renderAll();
        } else {
          syncBusyState();
        }
      }
    },
    { fallback: () => [nearestRowControl(rowIndex), firstInteractiveRowControl(), $("mkdir-btn")] },
  );
  if (remote && remote.modalOpen) await remote.resumeAfterBusy();
}

async function launchApp(entry) {
  if (!state.session || state.busy) return;
  const fullPath = joinPath(state.path, entry.name);
  let launched = false;
  await runBusy(async () => {
    setProgress(0, `Launching ${entry.name}…`);
    await state.session.appStart(fullPath);
    setProgress(100, `Launched ${entry.name}`);
    setStatus("files-status", `Launched ${entry.name}.`, "ok");
    track("files_app_launch", {});
    launched = true;
  });
  if (launched && remote && state.session) {
    const opener =
      document.activeElement && document.activeElement !== document.body
        ? document.activeElement
        : $("live-screen-btn");
    await remote.openModal(opener);
  }
}

async function downloadEntry(entry) {
  const fullPath = joinPath(state.path, entry.name);
  await runBusy(
    async (signal) => {
      throwIfAborted(signal);
      setProgress(0, `Downloading ${entry.name}…`);
      const bytes = await state.session.readFile(
        fullPath,
        (received) => {
          const pct = entry.size > 0 ? (received / entry.size) * 100 : 100;
          setProgress(
            pct,
            `Downloading ${entry.name} (${formatBytes(received)}${entry.size ? " / " + formatBytes(entry.size) : ""})`,
          );
        },
        { signal },
      );
      throwIfAborted(signal);
      setProgress(100, `Downloaded ${entry.name}`);
      triggerDownload(bytes, entry.name);
      setStatus("files-status", `Downloaded ${entry.name} (${formatBytes(bytes.length)}).`, "ok");
      track("files_download", {});
    },
    { cancellable: true },
  );
}

async function downloadFolder(entry) {
  const fullPath = joinPath(state.path, entry.name);
  await runBusy(
    async (signal) => {
      const plan = [];
      setProgress(0, `Scanning ${entry.name}/…`);
      await collectTree(
        state.session,
        fullPath,
        entry.name,
        plan,
        (p) => setProgress(0, `Scanning ${p}…`),
        signal,
      );
      const { tgz, fileCount } = await archiveTreePlan(plan, signal);
      throwIfAborted(signal);
      const filename = `${entry.name}.tgz`;
      triggerDownload(tgz, filename, "application/gzip");
      setProgress(100, "Download complete");
      setStatus(
        "files-status",
        `Downloaded ${filename} (${fileCount} file${fileCount === 1 ? "" : "s"}, ${formatBytes(tgz.length)}).`,
        "ok",
      );
      track("files_download_folder", { files: fileCount });
    },
    { cancellable: true },
  );
}

function collectUploadDirs(normalizedDirs, normalizedFiles) {
  const dirSet = new Set();
  const addPrefixes = (parts, count) => {
    let cur = "";
    for (let i = 0; i < count; i++) {
      cur = cur ? `${cur}/${parts[i]}` : parts[i];
      dirSet.add(cur);
    }
  };
  for (const d of normalizedDirs) {
    const parts = d.split("/").filter(Boolean);
    addPrefixes(parts, parts.length);
  }
  for (const f of normalizedFiles) {
    const parts = f.relPath.split("/").filter(Boolean);
    addPrefixes(parts, parts.length - 1);
  }
  return [...dirSet].sort((a, b) => {
    const depthDiff = a.split("/").length - b.split("/").length;
    if (depthDiff !== 0) return depthDiff;
    return a < b ? -1 : a > b ? 1 : 0;
  });
}

// Write one file; if the user cancels partway, delete the truncated file and record it in stats.
async function writeFileOrCleanUp(target, name, bytes, onSent, signal, stats) {
  try {
    await state.session.writeFile(target, bytes, onSent, { signal });
  } catch (e) {
    if (isAbortError(e)) {
      stats.partial = { name, removed: false };
      if (state.session && !state.session.closed) {
        try {
          await state.session.deletePath(target);
          stats.partial.removed = true;
        } catch (err) {
          log("warn", `cleanup ${target}: ${err.message}`);
        }
      }
    }
    throw e;
  }
}

function describePartialFile({ partial }) {
  if (!partial) return "";
  return partial.removed
    ? ` Deleted the incomplete "${partial.name}".`
    : ` "${partial.name}" is incomplete on the Flipper; delete it or copy it again.`;
}

async function uploadSequential(
  normalizedDirs,
  normalizedFiles,
  preloadedBytes = null,
  signal = null,
  stats = { dirs: 0, files: 0, modified: false },
) {
  const ensureDir = createEnsureDir(state.session, state.path);
  for (const d of normalizedDirs) {
    throwIfAborted(signal);
    setProgress(0, `Creating folder ${d}/…`);
    await ensureDir(d);
    stats.dirs++;
    stats.modified = true;
  }

  const totalBytes = normalizedFiles.reduce(
    (sum, item, idx) =>
      sum +
      (preloadedBytes && preloadedBytes[idx] ? preloadedBytes[idx].length : item.file.size || 0),
    0,
  );
  let sentBefore = 0;
  for (let i = 0; i < normalizedFiles.length; i++) {
    throwIfAborted(signal);
    const { file, relPath } = normalizedFiles[i];
    const slash = relPath.lastIndexOf("/");
    if (slash > 0) {
      await ensureDir(relPath.slice(0, slash));
      stats.modified = true;
    }
    throwIfAborted(signal);
    const bytes =
      preloadedBytes && preloadedBytes[i]
        ? preloadedBytes[i]
        : new Uint8Array(await file.arrayBuffer());
    throwIfAborted(signal);
    const target = joinPath(state.path, relPath);
    setProgress(
      totalBytes > 0 ? (sentBefore / totalBytes) * 100 : 0,
      `Uploading ${relPath} (${i + 1}/${normalizedFiles.length})…`,
    );
    stats.modified = true;
    await writeFileOrCleanUp(
      target,
      relPath,
      bytes,
      (sent) => {
        const pct = totalBytes > 0 ? ((sentBefore + sent) / totalBytes) * 100 : 100;
        setProgress(pct, `Uploading ${relPath} (${i + 1}/${normalizedFiles.length})`);
      },
      signal,
      stats,
    );
    sentBefore += bytes.length;
    stats.files++;
  }
}

async function uploadEntries({ files = [], dirs = [] }) {
  if ((!files.length && !dirs.length) || !state.session || state.busy) return;

  const normalizedDirs = [];
  for (const d of dirs) {
    const clean = String(d || "")
      .replace(/^\/+/, "")
      .replace(/\/+$/, "");
    const err = validateRelativePath(clean);
    if (err) {
      setStatus("files-status", `Cannot upload "${d}": ${err}`, "bad");
      return;
    }
    normalizedDirs.push(clean);
  }

  const normalizedFiles = [];
  for (const item of files) {
    const rawRel =
      item.relPath != null ? item.relPath : item.file.webkitRelativePath || item.file.name;
    const clean = String(rawRel || "").replace(/^\/+/, "");
    const err = validateRelativePath(clean);
    if (err) {
      setStatus("files-status", `Cannot upload "${rawRel}": ${err}`, "bad");
      return;
    }
    normalizedFiles.push({ file: item.file, relPath: clean });
  }

  if (isProtectedIntPath(state.path)) {
    const itemDesc = normalizedFiles.length
      ? `${normalizedFiles.length} file${normalizedFiles.length === 1 ? "" : "s"}`
      : `${normalizedDirs.length} folder${normalizedDirs.length === 1 ? "" : "s"}`;
    const ok = await confirmAction({
      title: "Write to internal storage (/int)?",
      message: `You are about to upload ${itemDesc} to ${state.path}. Modifying internal storage can affect Flipper system settings or keys.`,
      confirmText: "Upload to /int",
    });
    if (!ok) return;
  }

  const topLevelMap = new Map();
  for (const d of normalizedDirs) {
    const top = d.split("/")[0];
    if (!topLevelMap.has(top.toLowerCase())) topLevelMap.set(top.toLowerCase(), top);
  }
  for (const f of normalizedFiles) {
    const top = f.relPath.split("/")[0];
    if (!topLevelMap.has(top.toLowerCase())) topLevelMap.set(top.toLowerCase(), top);
  }

  const existingNames = new Set(state.entries.map((e) => e.name.toLowerCase()));
  const conflicts = [];
  for (const [lower, original] of topLevelMap.entries()) {
    if (existingNames.has(lower)) conflicts.push(original);
  }
  if (conflicts.length) {
    const ok = await confirmAction({
      title: "Overwrite existing files?",
      message: `${conflicts.join(", ")} already exist${conflicts.length === 1 ? "s" : ""} in ${state.path}. Overwrite?`,
      confirmText: "Overwrite",
    });
    if (!ok) return;
  }

  const orderedDirs = collectUploadDirs(normalizedDirs, normalizedFiles);
  const archiveEligible =
    state.root === "/ext" &&
    typeof CompressionStream !== "undefined" &&
    orderedDirs.length + normalizedFiles.length >= TAR_UPLOAD_MIN_ITEMS;

  await runBusy(
    async (signal) => {
      const stats = { dirs: 0, files: 0, modified: false };
      try {
        throwIfAborted(signal);
        let usedTarExtract = false;
        let preloadedBytes = null;
        const knownFreeSpace =
          state.storageInfo && typeof state.storageInfo.freeSpace === "number"
            ? state.storageInfo.freeSpace
            : null;
        const estimatedBytes = normalizedFiles.reduce(
          (sum, item) => sum + (item.file.size || 0),
          0,
        );
        const hasSpaceForEstimate = knownFreeSpace === null || knownFreeSpace >= estimatedBytes;

        if (archiveEligible && hasSpaceForEstimate && (await canUseTarExtract())) {
          throwIfAborted(signal);
          setProgress(0, "Packing upload archive (.tgz)…");
          const tarEntries = orderedDirs.map((name) => ({ name, type: "dir" }));
          preloadedBytes = new Array(normalizedFiles.length);
          let uncompressedBytes = 0;
          for (let i = 0; i < normalizedFiles.length; i++) {
            throwIfAborted(signal);
            const { file, relPath } = normalizedFiles[i];
            const data = new Uint8Array(await file.arrayBuffer());
            throwIfAborted(signal);
            preloadedBytes[i] = data;
            uncompressedBytes += data.length;
            tarEntries.push({ name: relPath, type: "file", data });
          }
          setProgress(10, "Compressing upload archive (.tgz)…");
          const archiveBytes = await createTgz(tarEntries);
          throwIfAborted(signal);

          if (knownFreeSpace !== null && knownFreeSpace < archiveBytes.length + uncompressedBytes) {
            log(
              "info",
              "SD free space too low for temporary upload archive; falling back to per-file upload",
            );
          } else {
            setProgress(15, "Uploading archive to Flipper…");
            try {
              await state.session.writeFile(
                EXT_UPLOAD_TEMP_TGZ,
                archiveBytes,
                (sent, total) => {
                  const pct = total > 0 ? 15 + (sent / total) * 70 : 85;
                  setProgress(
                    pct,
                    `Uploading archive (${formatBytes(sent)} / ${formatBytes(total)})`,
                  );
                },
                { signal },
              );
              throwIfAborted(signal);
              lockActiveTransferCancel(true);
              setProgress(85, "Extracting archive on Flipper…");
              await state.session.tarExtract(EXT_UPLOAD_TEMP_TGZ, state.path);
              usedTarExtract = true;
            } catch (err) {
              if (err instanceof RpcError && err.status === "ERROR_NOT_IMPLEMENTED") {
                lockActiveTransferCancel(false);
                log("warn", "storageTarExtract not supported; falling back to per-file upload");
              } else {
                throw err;
              }
            } finally {
              if (state.session && !state.session.closed) {
                try {
                  await state.session.deletePath(EXT_UPLOAD_TEMP_TGZ);
                } catch (err) {
                  log("warn", `cleanup ${EXT_UPLOAD_TEMP_TGZ}: ${err.message}`);
                }
              }
            }
          }
        }

        if (!usedTarExtract) {
          throwIfAborted(signal);
          await uploadSequential(normalizedDirs, normalizedFiles, preloadedBytes, signal, stats);
        }

        setProgress(100, "Upload complete");
        await loadDirectory(state.path, { refreshStorage: true });
        if (normalizedFiles.length) {
          setStatus(
            "files-status",
            `Uploaded ${normalizedFiles.length} file${normalizedFiles.length === 1 ? "" : "s"} to ${state.path}.`,
            "ok",
          );
        } else {
          setStatus(
            "files-status",
            `Created ${normalizedDirs.length} folder${normalizedDirs.length === 1 ? "" : "s"} in ${state.path}.`,
            "ok",
          );
        }
        track("files_upload", { count: normalizedFiles.length, dirs: normalizedDirs.length });
      } catch (e) {
        if (isAbortError(e) && stats.modified) {
          if (state.session && !state.session.closed) {
            try {
              await loadDirectory(state.path, { refreshStorage: true });
            } catch (refreshErr) {
              log("warn", `refresh after cancel: ${refreshErr.message}`);
            }
          }
          const msg =
            (stats.files > 0
              ? `Cancelled after uploading ${stats.files} of ${normalizedFiles.length} file${normalizedFiles.length === 1 ? "" : "s"}.`
              : stats.dirs > 0
                ? `Cancelled after creating ${stats.dirs} of ${normalizedDirs.length} folder${normalizedDirs.length === 1 ? "" : "s"}.`
                : "Transfer cancelled.") + describePartialFile(stats);
          log("info", msg);
          setStatus("files-status", msg);
          announcePolite(msg, { force: true });
          return;
        }
        throw e;
      }
    },
    { cancellable: true },
  );
}

async function uploadFiles(fileList) {
  const list = Array.from(fileList || []);
  if (!list.length) return;
  const files = list.map((file) => ({
    file,
    relPath: (file.webkitRelativePath || file.name || "").replace(/^\/+/, ""),
  }));
  await uploadEntries({ files, dirs: [] });
}

function openMkdirDialog() {
  if (!state.session || state.busy) return;
  const input = $("mkdir-name");
  input.value = "";
  input.removeAttribute("aria-invalid");
  setStatus("mkdir-error", "");
  openDialog($("mkdir-dialog"));
  input.focus();
}

async function submitMkdir(e) {
  e.preventDefault();
  const input = $("mkdir-name");
  const name = input.value.trim();
  const err = validateEntryName(name);
  if (err) {
    input.setAttribute("aria-invalid", "true");
    setStatus("mkdir-error", err, "bad");
    return;
  }
  input.removeAttribute("aria-invalid");
  setStatus("mkdir-error", "");
  closeDialog($("mkdir-dialog"));

  const target = joinPath(state.path, name);
  if (isProtectedIntPath(target)) {
    const ok = await confirmAction({
      title: "Create folder in /int?",
      message: `Create "${target}" inside internal storage? Modifying /int can affect Flipper system settings.`,
      confirmText: "Create folder",
    });
    if (!ok) return;
  }

  await runBusy(async () => {
    await state.session.mkdir(target);
    await loadDirectory(state.path);
    setStatus("files-status", `Created folder ${name}/.`, "ok");
    track("files_mkdir", {});
  });
}

let renameTarget = null;
function openRenameDialog(entry) {
  if (!state.session || state.busy) return;
  renameTarget = entry;
  const input = $("rename-name");
  $("rename-title").textContent = `Rename ${entry.type === "DIR" ? "folder" : "file"}`;
  input.value = entry.name;
  input.removeAttribute("aria-invalid");
  setStatus("rename-error", "");
  openDialog($("rename-dialog"));
  input.focus();
}

async function submitRename(e) {
  e.preventDefault();
  if (!renameTarget) return;
  const input = $("rename-name");
  const newName = input.value.trim();
  const err = validateEntryName(newName);
  if (err) {
    input.setAttribute("aria-invalid", "true");
    setStatus("rename-error", err, "bad");
    return;
  }
  input.removeAttribute("aria-invalid");
  setStatus("rename-error", "");
  const entry = renameTarget;
  renameTarget = null;
  closeDialog($("rename-dialog"));
  if (newName === entry.name) return;

  const oldPath = joinPath(state.path, entry.name);
  const newPath = joinPath(state.path, newName);

  if (isProtectedIntPath(oldPath)) {
    const ok = await confirmAction({
      title: "Rename item in /int?",
      message: `Rename "${oldPath}" to "${newPath}"? Renaming internal system files can reset Flipper settings or keys.`,
      confirmText: "Rename",
    });
    if (!ok) return;
  }

  await runBusy(async () => {
    await state.session.rename(oldPath, newPath);
    await loadDirectory(state.path);
    setStatus("files-status", `Renamed ${entry.name} to ${newName}.`, "ok");
    track("files_rename", {});
  });
}

async function deleteEntry(entry) {
  if (!state.session || state.busy) return;
  const fullPath = joinPath(state.path, entry.name);
  if (fullPath === "/ext" || fullPath === "/int") return;
  const isDir = entry.type === "DIR";
  const intWarn = isProtectedIntPath(fullPath)
    ? " Warning: this is inside internal storage (/int) and may affect Flipper system settings or keys."
    : "";
  const ok = await confirmAction({
    title: isDir ? `Delete folder "${entry.name}"?` : `Delete "${entry.name}"?`,
    message: isDir
      ? `This will permanently delete "${fullPath}" and every file and subfolder inside it.${intWarn}`
      : `This will permanently delete "${fullPath}" from your Flipper.${intWarn}`,
    confirmText: "Delete",
  });
  if (!ok) return;

  await runBusy(async () => {
    await state.session.delete(fullPath, isDir);
    await loadDirectory(state.path, { refreshStorage: true });
    setStatus("files-status", `Deleted ${entry.name}${isDir ? "/" : ""}.`, "ok");
    track("files_delete", { type: isDir ? "dir" : "file" });
  });
}

async function deleteSelected() {
  if (!state.session || state.busy || state.selected.size === 0) return;
  const targets = [];
  for (const fullPath of state.selected) {
    if (fullPath === "/ext" || fullPath === "/int") continue;
    const entry = state.entries.find((item) => joinPath(state.path, item.name) === fullPath);
    if (entry) targets.push({ entry, fullPath });
  }
  if (!targets.length) return;

  const hasDirs = targets.some((t) => t.entry.type === "DIR");
  const intWarn = isProtectedIntPath(state.path)
    ? " Warning: these items are inside internal storage (/int) and deleting them may affect Flipper system settings or keys."
    : "";
  const dirNote = hasDirs
    ? " Selected folders and all of their contents will be removed recursively."
    : "";
  const ok = await confirmAction({
    title: `Delete ${targets.length} selected item${targets.length === 1 ? "" : "s"}?`,
    message: `This will permanently delete ${targets.length} item${targets.length === 1 ? "" : "s"} from ${state.path}.${dirNote}${intWarn}`,
    confirmText: "Delete",
  });
  if (!ok) return;

  await runBusy(
    async (signal) => {
      let deleted = 0;
      try {
        for (let i = 0; i < targets.length; i++) {
          throwIfAborted(signal);
          const { entry, fullPath } = targets[i];
          setProgress(
            (i / targets.length) * 100,
            `Deleting ${entry.name} (${i + 1}/${targets.length})…`,
          );
          await state.session.delete(fullPath, entry.type === "DIR");
          deleted++;
        }
      } catch (e) {
        if (isAbortError(e) && deleted > 0) {
          if (state.session && !state.session.closed) {
            try {
              await loadDirectory(state.path, { refreshStorage: true });
            } catch (refreshErr) {
              log("warn", `refresh after cancel: ${refreshErr.message}`);
            }
          }
          const msg = `Cancelled after deleting ${deleted} of ${targets.length} item${targets.length === 1 ? "" : "s"}.`;
          log("info", msg);
          setStatus("files-status", msg);
          announcePolite(msg, { force: true });
          return;
        }
        throw e;
      }
      setProgress(100, "Delete complete");
      await loadDirectory(state.path, { refreshStorage: true });
      setStatus(
        "files-status",
        `Deleted ${targets.length} item${targets.length === 1 ? "" : "s"}.`,
        "ok",
      );
      track("files_batch_delete", { count: targets.length });
    },
    { cancellable: true },
  );
}

// ---- Modal Text Editor & Signal Preview ----------------------------------

function syncEditorHighlightScroll() {
  const ta = $("editor-textarea");
  const pre = $("editor-highlight");
  const gutter = $("editor-gutter");
  if (!ta) return;
  if (pre) {
    pre.scrollTop = ta.scrollTop;
    pre.scrollLeft = ta.scrollLeft;
  }
  if (gutter) {
    gutter.scrollTop = ta.scrollTop;
  }
}

function clearEditorHighlightPending() {
  const wrap = $("editor-code-wrap");
  if (wrap) delete wrap.dataset.highlightPending;
}

function cancelPendingEditorUpdate({ clearPending = true } = {}) {
  if (editorUpdateTimer !== null) {
    clearTimeout(editorUpdateTimer);
    editorUpdateTimer = null;
  }
  if (clearPending) clearEditorHighlightPending();
}

function countLines(text) {
  let count = 1;
  for (let i = 0; i < text.length; i++) {
    if (text.charCodeAt(i) === 10) count++;
  }
  return count;
}

function renderEditorHighlight(text, filename, highlighted) {
  const wrap = $("editor-code-wrap");
  const pre = $("editor-highlight");
  const code = $("editor-highlight-code");
  const gutter = $("editor-gutter");
  if (!wrap || !pre || !code || !gutter) return;

  wrap.dataset.highlighted = highlighted ? "true" : "false";
  delete wrap.dataset.highlightPending;
  pre.hidden = !highlighted;
  gutter.hidden = !highlighted;
  if (!highlighted) {
    code.textContent = "";
    gutter.textContent = "";
    lastEditorGutterLineCount = -1;
    return;
  }

  code.innerHTML = renderHighlightedHtml(text, filename);
  const lineCount = countLines(text);
  if (lineCount !== lastEditorGutterLineCount || gutter.textContent === "") {
    let nums = "";
    for (let i = 1; i <= lineCount; i++) {
      nums += i === lineCount ? String(i) : `${i}\n`;
    }
    gutter.textContent = nums;
    lastEditorGutterLineCount = lineCount;
  }
  syncEditorHighlightScroll();
}

function updateEditorWaveform(
  text,
  filename,
  { forceShow = false, emptyMessage = "", preserveView = false, canOpenPlotter = false } = {},
) {
  const section = $("editor-waveform-section");
  const openPlotterBtn = $("waveform-open-plotter");
  if (!section || !waveformViewer) return;
  const inspectable = isInspectableSignalFile(filename);
  if (!inspectable) {
    section.hidden = true;
    if (openPlotterBtn) openPlotterBtn.hidden = true;
    return;
  }
  const parsed = parseSignalFile(text, filename);
  if (parsed.hasWaveform || forceShow) {
    section.hidden = false;
    if (openPlotterBtn) openPlotterBtn.hidden = !canOpenPlotter;
    waveformViewer.setParsed(parsed, { emptyMessage, preserveView });
  } else {
    section.hidden = true;
    if (openPlotterBtn) openPlotterBtn.hidden = true;
  }
}

function hidePlotterPrompt({ restoreFocus = false } = {}) {
  const prompt = $("waveform-plotter-prompt");
  if (!prompt || prompt.hidden) return;
  if (restoreFocus) {
    transferFocus(prompt, $("waveform-open-plotter")) ||
      transferFocus(prompt, $("editor-textarea"));
  }
  prompt.hidden = true;
}

function showPlotterPrompt() {
  const prompt = $("waveform-plotter-prompt");
  if (!prompt) return;
  prompt.hidden = false;
  const saveOpenBtn = $("waveform-plotter-save-open");
  const openUnsavedBtn = $("waveform-plotter-open-unsaved");
  const cancelBtn = $("waveform-plotter-cancel");
  if (saveOpenBtn) saveOpenBtn.disabled = state.busy || !state.session;
  if (openUnsavedBtn) openUnsavedBtn.disabled = state.busy;
  if (cancelBtn) cancelBtn.disabled = state.busy;
  const target =
    (isFocusable(saveOpenBtn) && saveOpenBtn) ||
    (isFocusable(openUnsavedBtn) && openUnsavedBtn) ||
    cancelBtn;
  if (isFocusable(target)) target.focus();
}

function downloadEditorCopy() {
  if (!state.editor || state.busy) return;
  if (state.editor.rawBytes) {
    triggerDownload(state.editor.rawBytes, state.editor.entry.name, "application/octet-stream");
  } else {
    const text = state.editor.editable ? $("editor-textarea").value : state.editor.originalText;
    const bytes = textEncoder.encode(text);
    triggerDownload(bytes, state.editor.entry.name, "text/plain;charset=utf-8");
  }
  clearEditorError();
  setStatus("editor-status", `Downloaded local copy as ${state.editor.entry.name}.`, "ok");
}

async function copyEditorText() {
  if (!state.editor || state.busy) return;
  const text = state.editor.editable ? $("editor-textarea").value : state.editor.originalText;
  clearEditorError();
  const nav = typeof navigator !== "undefined" ? navigator : null;
  if (nav && nav.clipboard && typeof nav.clipboard.writeText === "function") {
    try {
      await nav.clipboard.writeText(text);
      setStatus("editor-status", "Copied editor text to clipboard.", "ok");
      return true;
    } catch {
      // Clipboard access denied or unavailable; report error below.
    }
  }
  setStatus("editor-status", "");
  setEditorError("Could not copy text to clipboard. Use Download copy instead.");
  return false;
}

function bytesToBase64(bytes) {
  const CHUNK = 0x8000;
  let binary = "";
  for (let i = 0; i < bytes.length; i += CHUNK) {
    binary += String.fromCharCode.apply(null, bytes.subarray(i, i + CHUNK));
  }
  return btoa(binary);
}

function handoffToPulsePlotter({ filename, path, text, bytes = null, bypassUnloadGuard = false }) {
  try {
    const payload =
      bytes instanceof Uint8Array
        ? { filename, path, base64: bytesToBase64(bytes), encoding: "base64", source: "files" }
        : { filename, path, text, source: "files" };
    window.sessionStorage.setItem(PLOTTER_HANDOFF_KEY, JSON.stringify(payload));
  } catch (err) {
    const msg = `Could not hand off "${filename}" to Pulse Plotter: ${err && err.message ? err.message : "sessionStorage unavailable"}.`;
    setStatus("files-status", msg, "bad");
    if (state.editor) {
      setStatus("editor-error", msg, "bad");
    }
    return false;
  }
  if (bypassUnloadGuard) {
    allowDirtyUnload = true;
  }
  track("files_open_pulse_plotter", {});
  if (typeof window.__navigateToPlotter === "function") {
    window.__navigateToPlotter("/pulse-plotter/");
  } else {
    window.location.assign("/pulse-plotter/");
  }
  return true;
}

async function openEntryInPulsePlotter(entry) {
  if (!state.session || state.busy) return;
  const fullPath = joinPath(state.path, entry.name);
  if (entry.size > MAX_EDITOR_BYTES) {
    setStatus(
      "files-status",
      `Cannot open "${entry.name}" in Pulse Plotter: file is larger than 512 KB (${formatBytes(entry.size)}).`,
      "bad",
    );
    return;
  }

  let loadedText = null;
  let loadedBytes = null;
  await runBusy(
    async (signal) => {
      throwIfAborted(signal);
      setProgress(0, `Opening ${entry.name} for Pulse Plotter…`);
      const bytes = await state.session.readFile(
        fullPath,
        (received) => {
          const pct = entry.size > 0 ? (received / entry.size) * 100 : 100;
          setProgress(pct, `Opening ${entry.name} (${formatBytes(received)})…`);
        },
        { signal },
      );
      throwIfAborted(signal);
      if (bytes.length > MAX_EDITOR_BYTES) {
        setStatus(
          "files-status",
          `Cannot open "${entry.name}" in Pulse Plotter: file is larger than 512 KB (${formatBytes(bytes.length)}).`,
          "bad",
        );
        return;
      }
      const rifl = isRiflBinary(bytes);
      if (!rifl && hasNulByte(bytes)) {
        setStatus(
          "files-status",
          `Cannot open "${entry.name}" in Pulse Plotter: binary file detected (contains NUL bytes).`,
          "bad",
        );
        return;
      }
      if (rifl) {
        loadedBytes = bytes;
      } else {
        loadedText = new TextDecoder("utf-8").decode(bytes);
      }
    },
    { cancellable: true },
  );

  if (loadedBytes !== null) {
    handoffToPulsePlotter({ filename: entry.name, path: fullPath, bytes: loadedBytes });
    return;
  }
  if (loadedText === null) return;
  handoffToPulsePlotter({ filename: entry.name, path: fullPath, text: loadedText });
}

function flushEditorUi() {
  editorUpdateTimer = null;
  if (!state.editor) {
    clearEditorHighlightPending();
    return;
  }
  const text = $("editor-textarea").value;
  const byteLen = textEncoder.encode(text).length;
  $("editor-meta").textContent = `${formatBytes(byteLen)} · UTF-8`;
  if (state.editor.highlighted) {
    renderEditorHighlight(text, state.editor.entry.name, true);
  }
  if (state.editor.inspectable) {
    updateEditorWaveform(text, state.editor.entry.name, {
      forceShow: state.editor.inspectMode,
      preserveView: true,
      canOpenPlotter: !state.editor.isBinary,
    });
  }
}

function updateEditorUi() {
  if (!state.editor) return;
  allowDirtyUnload = false;
  const text = $("editor-textarea").value;
  const dirty = state.editor.editable && text !== state.editor.originalText;
  state.editor.dirty = dirty;
  $("editor-dirty").hidden = !dirty;
  if (!dirty) hidePlotterPrompt();
  if (state.editor.highlighted) {
    const wrap = $("editor-code-wrap");
    if (wrap) wrap.dataset.highlightPending = "true";
  }
  if (editorUpdateTimer !== null) {
    clearTimeout(editorUpdateTimer);
  }
  editorUpdateTimer = setTimeout(flushEditorUi, EDITOR_UPDATE_DEBOUNCE_MS);
}

async function openEditor(entry, { focusWaveform = false } = {}) {
  if (!state.session || state.busy) return;
  const fullPath = joinPath(state.path, entry.name);
  const editable = isEditableFile(entry.name);
  const inspectable = isInspectableSignalFile(entry.name);
  const highlighted = editable && isSyntaxHighlightedFile(entry.name);

  if (entry.size > MAX_EDITOR_BYTES) {
    setStatus(
      "files-status",
      `Cannot ${editable ? "edit" : "inspect"} "${entry.name}": file is larger than 512 KB (${formatBytes(entry.size)}).`,
      "bad",
    );
    return;
  }

  let loadedText = null;
  let loadedBytes = null;
  let loadedBytesLen = 0;
  let isBinary = false;
  let isRifl = false;
  await runBusy(
    async (signal) => {
      throwIfAborted(signal);
      setProgress(0, `Opening ${entry.name}…`);
      const bytes = await state.session.readFile(
        fullPath,
        (received) => {
          const pct = entry.size > 0 ? (received / entry.size) * 100 : 100;
          setProgress(pct, `Opening ${entry.name} (${formatBytes(received)})…`);
        },
        { signal },
      );
      throwIfAborted(signal);
      if (bytes.length > MAX_EDITOR_BYTES) {
        setStatus(
          "files-status",
          `Cannot ${editable ? "edit" : "inspect"} "${entry.name}": file is larger than 512 KB (${formatBytes(bytes.length)}).`,
          "bad",
        );
        return;
      }
      const rifl = isRiflBinary(bytes);
      if (rifl || hasNulByte(bytes)) {
        if (!inspectable || editable) {
          setStatus(
            "files-status",
            `Cannot edit "${entry.name}": binary file detected (contains NUL bytes).`,
            "bad",
          );
          return;
        }
        isBinary = true;
        isRifl = rifl;
        loadedBytes = rifl ? bytes : null;
        loadedText = "";
        loadedBytesLen = bytes.length;
        return;
      }
      loadedText = new TextDecoder("utf-8").decode(bytes);
      loadedBytesLen = bytes.length;
    },
    { cancellable: true },
  );

  if (loadedText === null) return;

  cancelPendingEditorUpdate();
  allowDirtyUnload = false;
  lastEditorGutterLineCount = -1;
  const canEdit = editable && !isBinary;
  state.editor = {
    entry,
    fullPath,
    originalText: loadedText,
    rawBytes: loadedBytes,
    dirty: false,
    editable: canEdit,
    inspectable,
    isBinary,
    isRifl,
    inspectMode: focusWaveform,
    highlighted,
  };
  $("editor-title").textContent = `${canEdit ? "Edit" : "Inspect"} ${entry.name}`;
  $("editor-path").textContent = fullPath;
  $("editor-textarea").value = loadedText;
  $("editor-dirty").hidden = true;
  setStatus("editor-status", "");
  clearEditorError();
  hidePlotterPrompt();
  if ($("editor-disconnect-banner")) $("editor-disconnect-banner").hidden = Boolean(state.session);
  $("editor-meta").textContent = isRifl
    ? `${formatBytes(loadedBytesLen)} · Binary RIFL`
    : isBinary
      ? `${formatBytes(loadedBytesLen)} · Binary`
      : `${formatBytes(loadedBytesLen)} · UTF-8`;

  const codeWrap = $("editor-code-wrap");
  if (codeWrap) codeWrap.hidden = !canEdit;
  const saveBtn = $("editor-save");
  if (saveBtn) saveBtn.hidden = !canEdit;

  renderEditorHighlight(loadedText, entry.name, canEdit && highlighted);
  const binaryMsg = isRifl
    ? "Could not decode binary RIFL pulse timings from this file."
    : isBinary
      ? "Binary raw capture detected. Only text-encoded RAW_Data / IR raw pulse timings or binary RIFL captures can be plotted inline."
      : "";
  updateEditorWaveform(isRifl ? loadedBytes : loadedText, entry.name, {
    forceShow: focusWaveform,
    emptyMessage: binaryMsg,
    canOpenPlotter: !isBinary || isRifl,
  });

  openDialog($("editor-dialog"));
  if (waveformViewer && !$("editor-waveform-section").hidden) {
    waveformViewer.draw();
  }
  if (
    focusWaveform &&
    !$("editor-waveform-section").hidden &&
    !$("waveform-stage").hidden &&
    $("waveform-canvas")
  ) {
    $("waveform-canvas").focus();
  } else if (canEdit) {
    $("editor-textarea").focus();
  } else {
    $("editor-close").focus();
  }
  track("files_editor_open", { mode: focusWaveform ? "inspect" : "edit" });
}

async function requestCloseEditor() {
  if (!state.editor || state.busy) return;
  if (state.editor.dirty) {
    const ok = await confirmAction({
      title: "Discard unsaved changes?",
      message: `You have unsaved edits to "${state.editor.entry.name}". Close without saving?`,
      confirmText: "Discard",
    });
    if (!ok) {
      $("editor-textarea").focus();
      return;
    }
  }
  cancelPendingEditorUpdate();
  allowDirtyUnload = false;
  hidePlotterPrompt();
  setStatus("editor-status", "");
  clearEditorError();
  state.editor = null;
  if ($("editor-disconnect-banner")) $("editor-disconnect-banner").hidden = true;
  closeDialog($("editor-dialog"));
}

async function saveEditor({ closeOnSuccess = true } = {}) {
  if (!state.editor || !state.session || state.busy) return false;
  const hadPendingUpdate =
    editorUpdateTimer !== null || $("editor-code-wrap")?.dataset.highlightPending === "true";
  cancelPendingEditorUpdate({ clearPending: false });
  const flushPendingIfNeeded = () => {
    if (
      hadPendingUpdate ||
      editorUpdateTimer !== null ||
      $("editor-code-wrap")?.dataset.highlightPending === "true"
    ) {
      cancelPendingEditorUpdate({ clearPending: false });
      flushEditorUi();
    }
  };
  setStatus("editor-status", "");
  clearEditorError();
  const text = $("editor-textarea").value;
  const bytes = textEncoder.encode(text);
  if (bytes.length > MAX_EDITOR_BYTES) {
    setEditorError(`File exceeds the 512 KB editor limit (${formatBytes(bytes.length)}).`);
    flushPendingIfNeeded();
    return false;
  }

  const { entry, fullPath } = state.editor;
  if (isProtectedIntPath(fullPath)) {
    const ok = await confirmAction({
      title: "Save changes to internal storage (/int)?",
      message: `Save edits to "${fullPath}"? Modifying internal storage can affect Flipper system settings or keys.`,
      confirmText: "Save to /int",
    });
    if (!ok) {
      flushPendingIfNeeded();
      return false;
    }
  }

  let saved = false;
  await runBusy(async () => {
    try {
      setProgress(0, `Saving ${entry.name}…`);
      await state.session.writeFile(fullPath, bytes, (sent, total) => {
        const pct = total > 0 ? (sent / total) * 100 : 100;
        setProgress(pct, `Saving ${entry.name}`);
      });
      setProgress(100, "Saved");
      await loadDirectory(state.path, { refreshStorage: true });
      saved = true;
    } catch (e) {
      setEditorError(formatRpcError(e));
      throw e;
    }
  });

  if (saved) {
    cancelPendingEditorUpdate();
    hidePlotterPrompt();
    if (closeOnSuccess) {
      state.editor = null;
      if ($("editor-disconnect-banner")) $("editor-disconnect-banner").hidden = true;
      closeDialog($("editor-dialog"));
    } else if (state.editor) {
      state.editor.originalText = text;
      state.editor.dirty = false;
      $("editor-dirty").hidden = true;
    }
    setStatus("files-status", `Saved ${entry.name} (${formatBytes(bytes.length)}).`, "ok");
    track("files_editor_save", { bytes: bytes.length });
    return true;
  } else {
    flushPendingIfNeeded();
    if (!document.activeElement || document.activeElement === document.body) {
      const target = isFocusable($("editor-save")) ? $("editor-save") : $("editor-textarea");
      if (isFocusable(target)) target.focus();
    }
    return false;
  }
}

// ---- Backup & Restore ----------------------------------------------------

function openBackupDialog() {
  if (!state.session || state.busy) return;
  const isInt = state.root === "/int";
  $("backup-title").textContent = isInt
    ? "Back up internal storage (.tgz)"
    : "Back up SD card (.tgz)";
  $("backup-ext-options").hidden = isInt;
  $("backup-int-note").hidden = !isInt;
  if (!isInt) {
    $("backup-current-path").textContent = state.path;
    const count = state.selected.size;
    $("backup-selected-count").textContent = String(count);
    $("backup-selected-radio").disabled = count === 0;
    const currentRadio = document.querySelector('input[name="backup-scope"][value="current"]');
    if (count > 0) $("backup-selected-radio").checked = true;
    else if (currentRadio) currentRadio.checked = true;
  }
  openDialog($("backup-dialog"));
}

async function collectTree(session, remotePath, archivePrefix, out, onScan, signal = null) {
  throwIfAborted(signal);
  const items = await session.list(remotePath);
  throwIfAborted(signal);
  if (archivePrefix) out.push({ type: "dir", archiveName: archivePrefix, remotePath, size: 0 });
  for (const item of items) {
    throwIfAborted(signal);
    const childRemote = joinPath(remotePath, item.name);
    const childArchive = archivePrefix ? `${archivePrefix}/${item.name}` : item.name;
    if (item.type === "DIR") {
      onScan(childRemote);
      await collectTree(session, childRemote, childArchive, out, onScan, signal);
    } else {
      out.push({
        type: "file",
        archiveName: childArchive,
        remotePath: childRemote,
        size: item.size || 0,
      });
    }
  }
}

async function archiveTreePlan(plan, signal = null) {
  throwIfAborted(signal);
  const fileItems = plan.filter((x) => x.type === "file");
  const totalBytes = fileItems.reduce((sum, f) => sum + f.size, 0);
  let readBefore = 0;
  const tarEntries = [];

  for (const item of plan) {
    throwIfAborted(signal);
    if (item.type === "dir") {
      tarEntries.push({ name: item.archiveName, type: "dir" });
      continue;
    }
    setProgress(totalBytes > 0 ? (readBefore / totalBytes) * 90 : 0, `Reading ${item.remotePath}…`);
    const data = await state.session.readFile(
      item.remotePath,
      (got) => {
        const pct = totalBytes > 0 ? ((readBefore + got) / totalBytes) * 90 : 50;
        setProgress(pct, `Reading ${item.remotePath}`);
      },
      { signal },
    );
    throwIfAborted(signal);
    readBefore += data.length;
    tarEntries.push({ name: item.archiveName, type: "file", data });
  }

  throwIfAborted(signal);
  setProgress(95, "Compressing archive (.tgz)…");
  const tgz = await createTgz(tarEntries);
  throwIfAborted(signal);
  return { tgz, fileCount: fileItems.length };
}

async function submitBackup(e) {
  e.preventDefault();
  closeDialog($("backup-dialog"));
  const stamp = new Date().toISOString().slice(0, 10);
  const devName = (state.device && state.device.name ? state.device.name : "flipper").replace(
    /[^A-Za-z0-9_-]+/g,
    "_",
  );

  if (state.root === "/int") {
    await runBusy(
      async (signal) => {
        const { tgz, filename } = await backupInternalStorage(state.session, {
          deviceName: state.device && state.device.name ? state.device.name : "flipper",
          onProgress: (pct, stage) => setProgress(pct, stage),
          onLog: log,
          signal,
          onCancellableChange: (cancellable) => lockActiveTransferCancel(!cancellable),
        });
        throwIfAborted(signal);
        triggerDownload(tgz, filename, "application/gzip");
        setProgress(100, "Backup complete");
        setStatus(
          "files-status",
          `Saved internal storage backup as ${filename} (${formatBytes(tgz.length)}).`,
          "ok",
        );
        track("files_backup", { scope: "int" });
      },
      { cancellable: true },
    );
    return;
  }

  const scopeEl = document.querySelector('input[name="backup-scope"]:checked');
  const scope = scopeEl ? scopeEl.value : "current";

  await runBusy(
    async (signal) => {
      const plan = [];
      setProgress(0, "Scanning folders…");
      if (scope === "full") {
        await collectTree(
          state.session,
          "/ext",
          "",
          plan,
          (p) => setProgress(0, `Scanning ${p}…`),
          signal,
        );
      } else if (scope === "selected") {
        for (const fullPath of state.selected) {
          throwIfAborted(signal);
          const entry = state.entries.find((item) => joinPath(state.path, item.name) === fullPath);
          if (!entry) continue;
          if (entry.type === "DIR") {
            await collectTree(
              state.session,
              fullPath,
              entry.name,
              plan,
              (p) => setProgress(0, `Scanning ${p}…`),
              signal,
            );
          } else {
            plan.push({
              type: "file",
              archiveName: entry.name,
              remotePath: fullPath,
              size: entry.size || 0,
            });
          }
        }
      } else {
        const prefix =
          state.path === "/ext" ? "" : state.path.slice(state.path.lastIndexOf("/") + 1);
        await collectTree(
          state.session,
          state.path,
          prefix,
          plan,
          (p) => setProgress(0, `Scanning ${p}…`),
          signal,
        );
      }

      const { tgz, fileCount } = await archiveTreePlan(plan, signal);
      throwIfAborted(signal);
      const label =
        scope === "full"
          ? "ext-backup"
          : scope === "selected"
            ? "selected-backup"
            : (state.path.split("/").pop() || "ext") + "-backup";
      const filename = `${devName}-${label}-${stamp}.tgz`;
      triggerDownload(tgz, filename, "application/gzip");
      setProgress(100, "Backup complete");
      setStatus(
        "files-status",
        `Saved backup ${filename} (${fileCount} file${fileCount === 1 ? "" : "s"}, ${formatBytes(tgz.length)}).`,
        "ok",
      );
      track("files_backup", { scope, files: fileCount });
    },
    { cancellable: true },
  );
}

function openRestoreDialog() {
  if (!state.session || state.busy) return;
  state.pendingRestore = null;
  const input = $("restore-input");
  input.value = "";
  input.removeAttribute("aria-invalid");
  $("restore-start").disabled = true;
  setStatus("restore-error", "");
  $("restore-summary").textContent = "";
  $("restore-target").textContent =
    state.root === "/int"
      ? "Target: Internal storage (/int) via storageBackupRestore. Existing internal settings will be overwritten."
      : `Target folder: ${state.path}. Matching files in this folder will be overwritten.`;
  openDialog($("restore-dialog"));
}

async function onRestoreFileChange() {
  state.pendingRestore = null;
  const input = $("restore-input");
  input.removeAttribute("aria-invalid");
  $("restore-start").disabled = true;
  setStatus("restore-error", "");
  $("restore-summary").textContent = "";
  const file = input.files && input.files[0];
  if (!file) return;
  try {
    const rawBytes = new Uint8Array(await file.arrayBuffer());
    const parsed = await readRestoreArchive(rawBytes);
    state.pendingRestore = { fileName: file.name, ...parsed };
    const summary = `Ready: ${parsed.files.length} file${parsed.files.length === 1 ? "" : "s"}, ${parsed.dirs.length} folder${parsed.dirs.length === 1 ? "" : "s"} (${formatBytes(parsed.totalBytes)}).`;
    $("restore-summary").textContent = summary;
    announcePolite(summary);
    $("restore-start").disabled = false;
  } catch (e) {
    input.setAttribute("aria-invalid", "true");
    setStatus("restore-error", "Couldn't read archive: " + e.message, "bad");
  }
}

async function canUseTarExtract() {
  if (!state.device) return false;
  if (state.device.protobufMajor === null) {
    try {
      const proto = await state.session.protobufVersion();
      if (proto && typeof proto.major === "number" && typeof proto.minor === "number") {
        state.device.protobufMajor = proto.major;
        state.device.protobufMinor = proto.minor;
      } else {
        state.device.protobufMajor = 0;
        state.device.protobufMinor = 0;
      }
    } catch (e) {
      if (e instanceof RpcError && e.status === "ERROR_NOT_IMPLEMENTED") {
        state.device.protobufMajor = 0;
        state.device.protobufMinor = 0;
        return false;
      }
      throw e;
    }
  }
  return supportsTarExtract({
    major: state.device.protobufMajor,
    minor: state.device.protobufMinor,
  });
}

async function restoreSequential(
  pending,
  signal = null,
  stats = { dirs: 0, files: 0, modified: false },
) {
  const ensureDir = createEnsureDir(state.session, state.path);

  for (const d of pending.dirs) {
    throwIfAborted(signal);
    await ensureDir(d);
    stats.dirs++;
    stats.modified = true;
  }

  const totalBytes = pending.files.reduce((s, f) => s + f.data.length, 0);
  let sentBefore = 0;
  for (let i = 0; i < pending.files.length; i++) {
    throwIfAborted(signal);
    const f = pending.files[i];
    const slash = f.name.lastIndexOf("/");
    if (slash > 0) {
      await ensureDir(f.name.slice(0, slash));
      stats.modified = true;
    }
    throwIfAborted(signal);
    const target = joinPath(state.path, f.name);
    setProgress(
      totalBytes > 0 ? (sentBefore / totalBytes) * 100 : 0,
      `Restoring ${f.name} (${i + 1}/${pending.files.length})…`,
    );
    stats.modified = true;
    await writeFileOrCleanUp(
      target,
      f.name,
      f.data,
      (sent) => {
        const pct = totalBytes > 0 ? ((sentBefore + sent) / totalBytes) * 100 : 100;
        setProgress(pct, `Restoring ${f.name} (${i + 1}/${pending.files.length})`);
      },
      signal,
      stats,
    );
    sentBefore += f.data.length;
    stats.files++;
  }
}

async function submitRestore(e) {
  e.preventDefault();
  const pending = state.pendingRestore;
  if (!pending) return;
  closeDialog($("restore-dialog"));

  const isInt = state.root === "/int";
  const ok = await confirmAction({
    title: isInt ? "Restore internal storage (/int)?" : `Restore archive to ${state.path}?`,
    message: isInt
      ? `Restore "${pending.fileName}" to /int? This overwrites Flipper internal settings and keys.`
      : `Extract ${pending.files.length} file${pending.files.length === 1 ? "" : "s"} from "${pending.fileName}" into ${state.path}? Existing files with the same paths will be overwritten.`,
    confirmText: "Restore",
  });
  if (!ok) return;

  await runBusy(
    async (signal) => {
      if (isInt) {
        await restoreInternalStorage(state.session, pending.tarBytes, {
          onProgress: (pct, stage) => setProgress(pct, stage),
          onLog: log,
          signal,
          onCancellableChange: (cancellable) => lockActiveTransferCancel(!cancellable),
        });
        await loadDirectory(state.path, { refreshStorage: true });
        setProgress(100, "Restore complete");
        setStatus("files-status", `Restored internal storage from ${pending.fileName}.`, "ok");
        track("files_restore", { scope: "int" });
        return;
      }

      const stats = { dirs: 0, files: 0, modified: false };
      try {
        throwIfAborted(signal);
        let usedTarExtract = false;
        if (await canUseTarExtract()) {
          throwIfAborted(signal);
          const tempPath = pending.compressed ? EXT_RESTORE_TEMP_TGZ : EXT_RESTORE_TEMP_TAR;
          const dirSet = new Set(pending.dirs);
          let ensureDir = null;
          for (const f of pending.files) {
            throwIfAborted(signal);
            const parts = f.name.split("/");
            let cur = "";
            for (let i = 0; i < parts.length - 1; i++) {
              throwIfAborted(signal);
              cur = cur ? `${cur}/${parts[i]}` : parts[i];
              if (!dirSet.has(cur)) {
                if (!ensureDir) ensureDir = createEnsureDir(state.session, state.path);
                await ensureDir(cur);
                dirSet.add(cur);
                stats.dirs++;
                stats.modified = true;
              }
            }
          }
          throwIfAborted(signal);
          setProgress(0, "Uploading backup archive to Flipper…");
          try {
            await state.session.writeFile(
              tempPath,
              pending.rawBytes,
              (sent, total) => {
                setProgress(
                  total > 0 ? (sent / total) * 80 : 50,
                  `Uploading archive (${formatBytes(sent)} / ${formatBytes(total)})`,
                );
              },
              { signal },
            );
            throwIfAborted(signal);
            lockActiveTransferCancel(true);
            setProgress(85, "Extracting archive on Flipper…");
            await state.session.tarExtract(tempPath, state.path);
            usedTarExtract = true;
          } catch (err) {
            if (err instanceof RpcError && err.status === "ERROR_NOT_IMPLEMENTED") {
              lockActiveTransferCancel(false);
              log("warn", "storageTarExtract not supported; falling back to per-file restore");
            } else {
              throw err;
            }
          } finally {
            if (state.session && !state.session.closed) {
              try {
                await state.session.deletePath(tempPath);
              } catch (err) {
                log("warn", `cleanup ${tempPath}: ${err.message}`);
              }
            }
          }
        }

        if (!usedTarExtract) {
          throwIfAborted(signal);
          await restoreSequential(pending, signal, stats);
        }

        await loadDirectory(state.path, { refreshStorage: true });
        setProgress(100, "Restore complete");
        setStatus(
          "files-status",
          `Restored ${pending.files.length} file${pending.files.length === 1 ? "" : "s"} to ${state.path}.`,
          "ok",
        );
        track("files_restore", { scope: "ext", files: pending.files.length });
      } catch (e) {
        if (isAbortError(e) && stats.modified) {
          if (state.session && !state.session.closed) {
            try {
              await loadDirectory(state.path, { refreshStorage: true });
            } catch (refreshErr) {
              log("warn", `refresh after cancel: ${refreshErr.message}`);
            }
          }
          const msg =
            (stats.files > 0
              ? `Cancelled after restoring ${stats.files} of ${pending.files.length} file${pending.files.length === 1 ? "" : "s"}.`
              : stats.dirs > 0
                ? `Cancelled after creating ${stats.dirs} folder${stats.dirs === 1 ? "" : "s"}.`
                : "Transfer cancelled.") + describePartialFile(stats);
          log("info", msg);
          setStatus("files-status", msg);
          announcePolite(msg, { force: true });
          return;
        }
        throw e;
      }
    },
    { cancellable: true },
  );
}

// ---- Page Setup ----------------------------------------------------------

function init() {
  initLogToolbar({ filename: "flipware-files-log.txt" });

  if (!WebSerialTransport.supported() || !window.isSecureContext) {
    $("unsupported").hidden = false;
    $("file-manager").hidden = true;
    track("files_unsupported", {});
    return;
  }

  for (const id of [
    "root-ext",
    "root-int",
    "refresh-btn",
    "toggle-hidden-btn",
    "upload-btn",
    "upload-folder-btn",
    "mkdir-btn",
    "delete-selected-btn",
    "backup-btn",
    "restore-btn",
    "select-all",
  ]) {
    const el = $(id);
    if (el) el.dataset.focusKey = `toolbar:${id}`;
  }
  for (const btn of document.querySelectorAll(".sort-btn")) {
    if (btn.dataset.sort) btn.dataset.focusKey = `sort:${btn.dataset.sort}`;
  }

  $("connect").addEventListener("click", connect);
  $("disconnect").addEventListener("click", () => disconnect());
  const liveScreenBtn = $("live-screen-btn");
  remote = createLiveScreenController({
    autoStream: false,
    keyboardOnlyWhenModalOpen: true,
    triggerBtn: liveScreenBtn,
    fallbackFocusEl: () => [$("disconnect"), $("connect")],
    isBusy: () => state.busy,
    log,
    onStateChange: refreshControls,
  });
  if (liveScreenBtn) liveScreenBtn.addEventListener("click", () => remote.openModal(liveScreenBtn));
  $("root-ext").addEventListener("click", () => switchRoot("/ext"));
  $("root-int").addEventListener("click", () => switchRoot("/int"));
  if ($("refresh-btn")) $("refresh-btn").addEventListener("click", refreshCurrentDirectory);
  if ($("toggle-hidden-btn")) $("toggle-hidden-btn").addEventListener("click", toggleHiddenFiles);

  $("upload-btn").addEventListener("click", () => {
    $("upload-input").value = "";
    $("upload-input").click();
  });
  $("upload-input").addEventListener("change", () => uploadFiles($("upload-input").files));

  $("upload-folder-btn").addEventListener("click", () => {
    $("upload-folder-input").value = "";
    $("upload-folder-input").click();
  });
  $("upload-folder-input").addEventListener("change", () =>
    uploadFiles($("upload-folder-input").files),
  );

  $("mkdir-btn").addEventListener("click", openMkdirDialog);
  $("mkdir-form").addEventListener("submit", submitMkdir);
  $("mkdir-name").addEventListener("input", () => {
    if (!validateEntryName($("mkdir-name").value.trim())) {
      $("mkdir-name").removeAttribute("aria-invalid");
      setStatus("mkdir-error", "");
    }
  });
  $("rename-form").addEventListener("submit", submitRename);
  $("rename-name").addEventListener("input", () => {
    if (!validateEntryName($("rename-name").value.trim())) {
      $("rename-name").removeAttribute("aria-invalid");
      setStatus("rename-error", "");
    }
  });
  $("delete-selected-btn").addEventListener("click", deleteSelected);

  waveformViewer = createWaveformViewer({
    stage: $("waveform-stage"),
    canvas: $("waveform-canvas"),
    tooltip: $("waveform-tooltip"),
    tooltipDot: $("waveform-tooltip-dot"),
    tooltipText: $("waveform-tooltip-text"),
    metaEl: $("waveform-meta"),
    emptyEl: $("waveform-empty"),
    signalSelect: $("waveform-signal-select"),
    panLeftBtn: $("waveform-pan-left"),
    panRightBtn: $("waveform-pan-right"),
    zoomInBtn: $("waveform-zoom-in"),
    zoomOutBtn: $("waveform-zoom-out"),
    resetBtn: $("waveform-reset"),
    statusEl: $("waveform-status"),
    onAnnounce: (msg) => announcePolite(msg, { debounceMs: 120 }),
  });
  window.addEventListener("resize", () => {
    if (state.editor && waveformViewer && !$("editor-waveform-section").hidden) {
      waveformViewer.draw();
    }
  });

  $("editor-textarea").addEventListener("input", updateEditorUi);
  $("editor-textarea").addEventListener("scroll", syncEditorHighlightScroll);
  $("editor-textarea").addEventListener("keydown", (e) => {
    if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === "s") {
      e.preventDefault();
      if (state.editor && state.editor.editable) saveEditor();
    }
  });
  $("editor-save").addEventListener("click", () => saveEditor());
  $("editor-close").addEventListener("click", requestCloseEditor);
  if ($("editor-download-copy"))
    $("editor-download-copy").addEventListener("click", downloadEditorCopy);
  if ($("editor-copy-text")) $("editor-copy-text").addEventListener("click", copyEditorText);
  if ($("editor-reconnect")) $("editor-reconnect").addEventListener("click", connect);
  const openPlotterBtn = $("waveform-open-plotter");
  if (openPlotterBtn) {
    openPlotterBtn.addEventListener("click", () => {
      if (!state.editor) return;
      if (state.editor.isBinary) {
        if (!state.editor.rawBytes) return;
        handoffToPulsePlotter({
          filename: state.editor.entry.name,
          path: state.editor.fullPath,
          bytes: state.editor.rawBytes,
        });
        return;
      }
      if (state.editor.dirty) {
        showPlotterPrompt();
        return;
      }
      const text = state.editor.editable ? $("editor-textarea").value : state.editor.originalText;
      handoffToPulsePlotter({
        filename: state.editor.entry.name,
        path: state.editor.fullPath,
        text,
      });
    });
  }
  if ($("waveform-plotter-save-open")) {
    $("waveform-plotter-save-open").addEventListener("click", async () => {
      if (
        !state.editor ||
        state.editor.isBinary ||
        state.busy ||
        $("waveform-plotter-save-open")?.getAttribute("aria-disabled") === "true"
      )
        return;
      const { entry, fullPath, editable } = state.editor;
      const text = editable ? $("editor-textarea").value : state.editor.originalText;
      const saved = await saveEditor({ closeOnSuccess: false });
      if (!saved) return;
      handoffToPulsePlotter({
        filename: entry.name,
        path: fullPath,
        text,
      });
    });
  }
  if ($("waveform-plotter-open-unsaved")) {
    $("waveform-plotter-open-unsaved").addEventListener("click", () => {
      if (!state.editor || state.editor.isBinary || state.busy) return;
      const text = state.editor.editable ? $("editor-textarea").value : state.editor.originalText;
      hidePlotterPrompt();
      handoffToPulsePlotter({
        filename: state.editor.entry.name,
        path: state.editor.fullPath,
        text,
        bypassUnloadGuard: true,
      });
    });
  }
  if ($("waveform-plotter-cancel")) {
    $("waveform-plotter-cancel").addEventListener("click", () => {
      hidePlotterPrompt({ restoreFocus: true });
    });
  }
  $("editor-dialog").addEventListener("cancel", (e) => {
    e.preventDefault();
    requestCloseEditor();
  });

  $("backup-btn").addEventListener("click", openBackupDialog);
  $("backup-form").addEventListener("submit", submitBackup);
  if ($("cancel-transfer-btn")) {
    $("cancel-transfer-btn").addEventListener("click", cancelActiveTransfer);
  }

  $("restore-btn").addEventListener("click", openRestoreDialog);
  $("restore-input").addEventListener("change", onRestoreFileChange);
  $("restore-form").addEventListener("submit", submitRestore);

  for (const btn of document.querySelectorAll("[data-modal-cancel]")) {
    btn.addEventListener("click", () => {
      const dialog = btn.closest("dialog");
      if (dialog) closeDialog(dialog);
    });
  }

  $("select-all").addEventListener("change", () => {
    const checked = $("select-all").checked;
    state.selected.clear();
    if (checked) {
      for (const e of visibleEntries()) state.selected.add(joinPath(state.path, e.name));
    }
    syncRowSelection();
  });

  const fileTable = $("file-explorer-table");
  if (fileTable) {
    fileTable.addEventListener("keydown", (e) => {
      if (!state.session || state.busy) return;
      if (e.ctrlKey || e.metaKey || e.altKey || e.isComposing) return;
      if (document.querySelector("dialog[open]")) return;
      const tbody = $("file-list");
      const active = document.activeElement;
      if (!tbody || !active || !tbody.contains(active)) return;
      if (active.matches('input:not([type="checkbox"]), textarea, select')) return;

      if (e.key === "ArrowDown" || e.key === "ArrowUp") {
        const rows = [...tbody.querySelectorAll("tr:not(.empty-row)")];
        if (!rows.length) return;
        const currentIdx = focusedRowIndex();
        const nextIdx =
          e.key === "ArrowDown"
            ? currentIdx < 0
              ? 0
              : Math.min(currentIdx + 1, rows.length - 1)
            : currentIdx <= 0
              ? 0
              : currentIdx - 1;
        const target = nearestRowControl(nextIdx);
        if (target) {
          e.preventDefault();
          target.focus();
        }
        return;
      }

      if (e.key === "Enter") {
        if (active.matches("button:not(.entry-link), a[href]")) return;
        const tr = active.closest("tr");
        if (!tr || tr.classList.contains("empty-row")) return;
        const primary = tr.querySelector(".entry-link");
        if (primary && !primary.disabled) {
          e.preventDefault();
          primary.click();
        }
        return;
      }

      if (e.key === "Backspace") {
        if (state.path !== state.root) {
          e.preventDefault();
          navigateTo(parentPath(state.path, state.root));
        }
      }
    });
  }

  for (const btn of document.querySelectorAll(".sort-btn")) {
    btn.addEventListener("click", () => {
      const col = btn.dataset.sort;
      if (state.sortBy === col) state.sortDir = state.sortDir === "asc" ? "desc" : "asc";
      else {
        state.sortBy = col;
        state.sortDir = "asc";
      }
      renderTable();
    });
  }

  const dropzone = $("dropzone");
  const explorer = $("explorer");
  const setDrag = (on) => dropzone.classList.toggle("drag-over", on);
  for (const el of [explorer, dropzone]) {
    el.addEventListener("dragover", (e) => {
      e.preventDefault();
      if (!state.busy && state.session) setDrag(true);
    });
    el.addEventListener("dragleave", (e) => {
      if (!explorer.contains(e.relatedTarget)) setDrag(false);
    });
    el.addEventListener("drop", async (e) => {
      e.preventDefault();
      e.stopPropagation();
      setDrag(false);
      if (!state.session || state.busy) return;
      try {
        const dropped = await collectDroppedItems(e.dataTransfer);
        if (dropped.files.length || dropped.dirs.length) {
          await uploadEntries(dropped);
        }
      } catch (err) {
        log("error", err.stack || err.message);
        setStatus(
          "files-status",
          "Couldn't read dropped files: " + (err.message || String(err)),
          "bad",
        );
      }
    });
  }

  window.addEventListener("beforeunload", (e) => {
    if (allowDirtyUnload) return;
    if (state.busy || (state.editor && state.editor.dirty)) e.preventDefault();
  });

  confirmAction = createConfirmModal({
    dialog: $("confirm-dialog"),
    titleEl: $("confirm-title"),
    messageEl: $("confirm-message"),
    cancelBtn: $("confirm-cancel"),
    okBtn: $("confirm-ok"),
    dialogFocus,
  });

  connection.bindLifecycle();
  renderAll();
  tryAutoConnect();
}

init();
