// The /apps/ page: ABI-matched API 88.3 .fap catalog browser and Web Serial
// one-click SD card installer, updater, and uninstaller.
// SPDX-License-Identifier: GPL-3.0-or-later

import { WebSerialTransport, RpcError } from "./flipper/rpc.js";
import { FlipperConnection, clearStaleReconnectStatus } from "./flipper/connection.js";
import { inspectDevice } from "./flipper/installer.js";
import { PackQueue, isAbortError, throwIfAborted } from "./flipper/packs.js";
import { createConfirmModal } from "./flipper/confirm-modal.js";
import { safeHttpUrl } from "./url.js";
import { REPO } from "./releases-api.js";
import {
  CATEGORIES,
  AppInstallError,
  appSdPath,
  checkApiCompatibility,
  filterApps,
  sortApps,
  getAppStatus,
  isValidFapFile,
  scanInstalledApps,
  installApp,
  uninstallApp,
} from "./flipper/apps.js";
import {
  transferFocus,
  captureFocusKey,
  restoreFocusKey,
  isFocusable,
  createDialogFocus,
  preserveFocus,
} from "./flipper/focus.js";
import { announcePolite, announceAssertive } from "./a11y-announce.js";
import { createProgressScheduler } from "./flipper/progress-scheduler.js";
import { createLiveScreenController } from "./flipper/remote.js";
import { initLogToolbar } from "./log-toolbar.js";
import { setStatus, renderConnectError } from "./status-banner.js";
import {
  getCatalogBadge,
  getCatalogCardActionState,
  getCatalogConnectState,
  getCatalogQueuedCancelState,
} from "./flipper/catalog-actions.js";

const $ = (id) => document.getElementById(id);
const track = (name, params) => {
  if (window.gtag) window.gtag("event", name, params || {});
};

const REPO_RELEASES_BASE = "https://github.com/calvingunther66/Flipware/releases";
const SDK_ASSET_RE = /^flipper-z-f7-sdk-[A-Za-z0-9._-]+\.zip$/;
const VALID_SORTS = new Set(["popular", "updated", "name"]);
const VALID_STATUSES = new Set(["all", "installed", "updates"]);

const state = {
  tag: null,
  apiVersion: "88.3",
  sdkAsset: null,
  sdkUrl: null,
  apps: [],
  unlisted: [],
  catalogLoaded: false,
  catalogLoading: false,
  catalogFailed: false,
  catalogFallback: false,
  catalogNotice: "",
  upstreamDegraded: false,
  upstreamNotice: "",
  query: "",
  category: "All",
  sortBy: "popular", // "popular" | "updated" | "name"
  statusFilter: "all", // "all" | "installed" | "updates"
  pendingStatusFilter: null,
  autoInstalledFilter: false,
  transport: null,
  session: null,
  device: null,
  connecting: false,
  reconnecting: false,
  updatingAll: false,
  installed: new Map(), // app.id -> { path, md5, status }
  progress: new Map(), // app.id -> { stage, percent }
  errors: new Map(), // app.id -> string | { message, showFilesLink, locked, action }
  errorRevisions: new Map(), // app.id -> monotonic revision number
  launching: new Set(), // app.id currently launching
  detailAppId: null,
  pendingAppId: null,
  detailCache: new Map(), // uid -> detail payload
};

let remote = null;
let detailCopyTimer = null;
let errorSeq = 0;
let detailAlertRaf = null;
let detailAlertRafUsesTimeout = false;
let lastModalAlertAppId = null;
let lastModalAlertMessage = "";
let lastModalAlertRev = 0;

function setAppError(appId, err) {
  state.errors.set(appId, err);
  state.errorRevisions.set(appId, ++errorSeq);
}

function clearAppError(appId, { resetModalAlert = false } = {}) {
  state.errors.delete(appId);
  state.errorRevisions.delete(appId);
  if (resetModalAlert && lastModalAlertAppId === appId) {
    lastModalAlertMessage = "";
    lastModalAlertRev = 0;
  }
}

function resetModalAlertTracking() {
  cancelDetailAlertFrame();
  lastModalAlertAppId = null;
  lastModalAlertMessage = "";
  lastModalAlertRev = 0;
}

function clearAllAppErrors() {
  state.errors.clear();
  state.errorRevisions.clear();
  resetModalAlertTracking();
}

function cancelDetailAlertFrame() {
  if (detailAlertRaf === null) return;
  const id = detailAlertRaf;
  const usedTimeout = detailAlertRafUsesTimeout;
  detailAlertRaf = null;
  detailAlertRafUsesTimeout = false;
  if (usedTimeout) {
    clearTimeout(id);
  } else if (typeof globalThis.cancelAnimationFrame === "function") {
    globalThis.cancelAnimationFrame(id);
  } else if (typeof window !== "undefined" && typeof window.cancelAnimationFrame === "function") {
    window.cancelAnimationFrame(id);
  }
}

function scheduleDetailAlertFrame(cb) {
  cancelDetailAlertFrame();
  const raf =
    typeof globalThis.requestAnimationFrame === "function"
      ? (fn) => globalThis.requestAnimationFrame(fn)
      : typeof window !== "undefined" && typeof window.requestAnimationFrame === "function"
        ? (fn) => window.requestAnimationFrame(fn)
        : null;
  if (raf) {
    detailAlertRafUsesTimeout = false;
    detailAlertRaf = raf(() => {
      detailAlertRaf = null;
      detailAlertRafUsesTimeout = false;
      cb();
    });
  } else {
    detailAlertRafUsesTimeout = true;
    const timer = setTimeout(() => {
      detailAlertRaf = null;
      detailAlertRafUsesTimeout = false;
      cb();
    }, 0);
    if (timer && typeof timer.unref === "function") timer.unref();
    detailAlertRaf = timer;
  }
}

function isDeviceConnected() {
  return Boolean(state.session && state.device);
}

function canManageInstalledApps() {
  return Boolean(state.session && state.device?.sdPresent);
}

function canInstallFromCatalog() {
  return Boolean(state.session && state.device?.sdPresent && !state.catalogFallback);
}

function findAppById(appId) {
  return (
    state.apps.find((a) => a.id === appId) || state.unlisted.find((a) => a.id === appId) || null
  );
}

function getActiveAppPool() {
  return state.statusFilter === "installed" ? [...state.apps, ...state.unlisted] : state.apps;
}

function pruneUnlistedRowCache() {
  const activeUnlisted = new Set(state.unlisted.map((a) => a.id));
  for (const key of rowCache.keys()) {
    if (key.startsWith("unlisted:") && !activeUnlisted.has(key)) {
      rowCache.delete(key);
    }
  }
}

function parseCatalogUrlParams(search = window.location.search) {
  const params = new URLSearchParams(search);
  const rawQuery = params.get("q") || "";
  const rawCategory = (params.get("category") || "").trim();
  const category = CATEGORIES.find((c) => c.toLowerCase() === rawCategory.toLowerCase()) || "All";
  const rawSort = (params.get("sort") || "").trim().toLowerCase();
  const sortBy = VALID_SORTS.has(rawSort) ? rawSort : "popular";
  const rawStatus = (params.get("status") || "").trim().toLowerCase();
  const statusFilter = VALID_STATUSES.has(rawStatus) ? rawStatus : "all";
  const appId = (params.get("app") || "").trim() || null;
  return { query: rawQuery, category, sortBy, statusFilter, appId };
}

function syncUrlFromState() {
  try {
    const url = new URL(window.location.href);
    const q = state.query.trim();
    if (q) url.searchParams.set("q", q);
    else url.searchParams.delete("q");

    if (state.category && state.category !== "All")
      url.searchParams.set("category", state.category);
    else url.searchParams.delete("category");

    if (state.sortBy && state.sortBy !== "popular") url.searchParams.set("sort", state.sortBy);
    else url.searchParams.delete("sort");

    if (state.statusFilter && state.statusFilter !== "all" && isDeviceConnected()) {
      url.searchParams.set("status", state.statusFilter);
    } else {
      url.searchParams.delete("status");
    }

    if (state.detailAppId) url.searchParams.set("app", state.detailAppId);
    else url.searchParams.delete("app");

    window.history.replaceState(null, "", url.pathname + url.search + url.hash);
  } catch {
    // Ignore history errors in restricted environments.
  }
}

function buildShareableAppUrl(appId) {
  const url = new URL(window.location.href);
  url.search = "";
  url.hash = "";
  if (appId) url.searchParams.set("app", appId);
  return url.toString();
}

function applyUrlStateToControls() {
  const searchInput = $("app-search");
  if (searchInput && searchInput.value !== state.query) {
    searchInput.value = state.query;
  }
  const sortSelect = $("app-sort");
  if (sortSelect && sortSelect.value !== state.sortBy) {
    sortSelect.value = state.sortBy;
  }
  renderCategoryFilters();
  syncStatusFilterButtons();
}

function applyPendingAppFromUrl() {
  if (!state.pendingAppId || !state.catalogLoaded) return;
  const targetId = state.pendingAppId;
  state.pendingAppId = null;
  const app = state.apps.find((a) => a.id === targetId);
  if (app) {
    openAppDetail(app, findAppDetailTrigger(app.id), {
      syncUrl: false,
      focusKey: `app:${app.id}:detail`,
    });
  }
}

function applyUrlStateFromLocation({ render = true } = {}) {
  const parsed = parseCatalogUrlParams(window.location.search);
  state.query = parsed.query;
  state.category = parsed.category;
  state.sortBy = parsed.sortBy;

  if (parsed.statusFilter !== "all" && isDeviceConnected()) {
    state.statusFilter = parsed.statusFilter;
    state.pendingStatusFilter = null;
  } else {
    state.statusFilter = "all";
    state.pendingStatusFilter = parsed.statusFilter !== "all" ? parsed.statusFilter : null;
  }

  applyUrlStateToControls();
  if (render && (state.catalogLoaded || canManageInstalledApps())) {
    renderApps();
  }

  if (parsed.appId) {
    if (state.catalogLoaded) {
      state.pendingAppId = null;
      const app = state.apps.find((a) => a.id === parsed.appId);
      if (app) {
        if (state.detailAppId !== app.id || !isDialogOpen($("app-detail-dialog"))) {
          openAppDetail(app, findAppDetailTrigger(app.id), {
            syncUrl: false,
            focusKey: `app:${app.id}:detail`,
          });
        }
      } else if (isDialogOpen($("app-detail-dialog"))) {
        closeAppDetail({ syncUrl: false });
      }
    } else {
      state.pendingAppId = parsed.appId;
    }
  } else {
    state.pendingAppId = null;
    if (isDialogOpen($("app-detail-dialog"))) {
      closeAppDetail({ syncUrl: false });
    }
  }
}

const rowCache = new Map(); // appId -> article.app-row
const SEARCH_DEBOUNCE_MS = 100;
const SEARCH_ANNOUNCE_DEBOUNCE_MS = 200;
let searchDebounceTimer = null;

function cancelPendingSearchRender() {
  if (searchDebounceTimer !== null) {
    clearTimeout(searchDebounceTimer);
    searchDebounceTimer = null;
  }
}

function scheduleSearchRender() {
  cancelPendingSearchRender();
  searchDebounceTimer = setTimeout(() => {
    searchDebounceTimer = null;
    if (typeof document === "undefined") return;
    renderApps({ updateChrome: false, announceDebounceMs: SEARCH_ANNOUNCE_DEBOUNCE_MS });
  }, SEARCH_DEBOUNCE_MS);
  if (
    searchDebounceTimer &&
    typeof searchDebounceTimer === "object" &&
    typeof searchDebounceTimer.unref === "function"
  ) {
    searchDebounceTimer.unref();
  }
}

const prevQueueState = new Map();
function onQueueChange() {
  const next = new Map();
  if (queue.active?.packId) {
    next.set(queue.active.packId, queue.active.cancelling ? "cancelling" : "active");
  }
  for (const job of queue.pending) next.set(job.packId, "queued");
  const affected = new Set([...prevQueueState.keys(), ...next.keys()]);
  for (const id of affected) {
    if (prevQueueState.get(id) !== next.get(id)) {
      patchAppRow(id);
    }
  }
  prevQueueState.clear();
  for (const [k, v] of next) prevQueueState.set(k, v);
  renderDeviceBar();
  renderStatusBar();
  if (!queue.busy && state.launching.size === 0 && remote) remote.resumeAfterBusy();
}

const queue = new PackQueue({
  onChange: onQueueChange,
});

const progressScheduler = createProgressScheduler((appId) => {
  updateAppProgress(appId);
});

function log(level, msg) {
  const el = $("log");
  if (!el) return;
  const line = `[${new Date().toISOString().slice(11, 19)}] ${level}: ${msg}\n`;
  el.textContent += line;
}

function formatBytes(n) {
  if (!Number.isFinite(n) || n <= 0) return "0 KB";
  if (n >= 1073741824) return (n / 1073741824).toFixed(1) + " GB";
  if (n >= 1048576) return (n / 1048576).toFixed(1) + " MB";
  return Math.max(1, Math.round(n / 1024)) + " KB";
}

function isWebSerialAvailable() {
  return WebSerialTransport.supported() && window.isSecureContext;
}

function downloadUrlFor(app) {
  if (state.catalogFallback && app?.download_url) {
    return safeHttpUrl(app.download_url) || "#";
  }
  if (typeof app?.download_path === "string" && app.download_path.startsWith("/api/apps/")) {
    return app.download_path;
  }
  if (!state.tag || !app?.file) return "#";
  return `/api/apps/download/${encodeURIComponent(state.tag)}/${encodeURIComponent(app.file)}`;
}

function formatDownloads(n) {
  const num = Number(n);
  if (!Number.isFinite(num) || num <= 0) return "";
  if (num >= 1_000_000) return `${(num / 1_000_000).toFixed(1)}M downloads`;
  if (num >= 1_000) return `${(num / 1_000).toFixed(1)}k downloads`;
  return `${num} downloads`;
}

function createFallbackIconSvg(category) {
  const ns = "http://www.w3.org/2000/svg";
  const svg = document.createElementNS(ns, "svg");
  svg.setAttribute("viewBox", "0 0 16 16");
  svg.setAttribute("class", "pixel-art");
  svg.setAttribute("fill", "none");
  svg.setAttribute("aria-hidden", "true");

  const rect = (x, y, w, h, stroke = false) => {
    const r = document.createElementNS(ns, "rect");
    r.setAttribute("x", String(x));
    r.setAttribute("y", String(y));
    r.setAttribute("width", String(w));
    r.setAttribute("height", String(h));
    if (stroke) {
      r.setAttribute("stroke", "currentColor");
      r.setAttribute("stroke-width", "1.5");
    } else {
      r.setAttribute("fill", "currentColor");
    }
    svg.append(r);
  };

  switch (category) {
    case "Sub-GHz":
      rect(7, 7, 2, 6);
      rect(5, 4, 2, 2);
      rect(9, 4, 2, 2);
      rect(3, 2, 2, 2);
      rect(11, 2, 2, 2);
      rect(6, 13, 4, 1);
      break;
    case "NFC":
    case "RFID":
      rect(3, 3, 10, 10, true);
      rect(6, 6, 4, 4);
      break;
    case "Infrared":
      rect(7, 2, 2, 12);
      rect(2, 7, 12, 2);
      break;
    case "GPIO":
      rect(2, 3, 12, 10, true);
      rect(4, 6, 2, 1);
      rect(5, 7, 2, 1);
      rect(4, 8, 2, 1);
      rect(8, 9, 4, 1);
      break;
    case "Games":
      rect(2, 4, 12, 8, true);
      rect(4, 7, 3, 1);
      rect(5, 6, 1, 3);
      rect(10, 7, 1, 1);
      rect(12, 6, 1, 1);
      break;
    case "Bluetooth":
      rect(7, 2, 2, 12);
      rect(9, 4, 2, 2);
      rect(9, 10, 2, 2);
      rect(5, 5, 2, 2);
      rect(5, 9, 2, 2);
      break;
    case "USB":
      rect(4, 2, 8, 4, true);
      rect(3, 6, 10, 6);
      rect(7, 12, 2, 2);
      break;
    case "Media":
      rect(3, 3, 10, 10, true);
      rect(6, 5, 2, 6);
      rect(8, 6, 2, 4);
      rect(10, 7, 1, 2);
      break;
    case "iButton":
      rect(4, 4, 8, 8, true);
      rect(6, 6, 4, 4, true);
      break;
    default:
      rect(5, 3, 6, 4, true);
      rect(3, 7, 10, 6);
      break;
  }
  return svg;
}

function buildAppIcon(app) {
  const wrap = document.createElement("div");
  wrap.className = "app-icon-wrap";
  wrap.setAttribute("aria-hidden", "true");
  const iconUrl = safeHttpUrl(app?.icon_uri);
  if (iconUrl) {
    const img = document.createElement("img");
    img.className = "app-icon";
    img.src = iconUrl;
    img.alt = "";
    img.width = 24;
    img.height = 24;
    img.loading = "lazy";
    img.decoding = "async";
    img.addEventListener("error", () => {
      wrap.textContent = "";
      wrap.append(createFallbackIconSvg(app?.category));
    });
    wrap.append(img);
  } else {
    wrap.append(createFallbackIconSvg(app?.category));
  }
  return wrap;
}

function renderCategoryFilters() {
  const counts = new Map(CATEGORIES.map((c) => [c, 0]));
  const st = state.statusFilter || "all";
  let total = 0;
  for (const app of getActiveAppPool()) {
    if (st === "installed" || st === "updates") {
      const appStatus = getAppStatus(app, state.installed);
      if (st === "installed" && appStatus === "available") continue;
      if (st === "updates" && appStatus !== "outdated") continue;
    }
    total++;
    if (counts.has(app.category)) {
      counts.set(app.category, counts.get(app.category) + 1);
    }
  }
  counts.set("All", total);
  const buttons = [...document.querySelectorAll(".category-btn")];
  for (const btn of buttons) {
    const cat = btn.dataset.category || "All";
    const active = cat === state.category;
    btn.classList.toggle("active", active);
    btn.setAttribute("aria-pressed", String(active));
    const countEl = btn.querySelector(".category-count");
    if (countEl && (state.catalogLoaded || canManageInstalledApps())) {
      countEl.textContent = String(counts.get(cat) ?? 0);
    }
  }
}

function inferFallbackCategory(fileName) {
  const lower = String(fileName || "").toLowerCase();
  if (lower.includes("subghz") || lower.includes("sub_ghz")) return "Sub-GHz";
  if (lower.includes("nfc") || lower.includes("rfid")) return "NFC";
  if (lower.includes("ir_") || lower.includes("infrared") || lower.includes("remote"))
    return "Infrared";
  if (
    lower.includes("uart") ||
    lower.includes("gpio") ||
    lower.includes("esp") ||
    lower.includes("i2c")
  )
    return "GPIO";
  return "Tools";
}

function formatFallbackAppName(fileName) {
  return String(fileName || "")
    .replace(/\.fap$/i, "")
    .replace(/[_-]+/g, " ")
    .replace(/\b\w/g, (c) => c.toUpperCase());
}

function getStatusCounts() {
  let installed = 0;
  let updates = 0;
  let hasUnqueuedOutdated = false;
  for (const app of state.apps) {
    const st = getAppStatus(app, state.installed);
    if (st !== "available") installed++;
    if (st === "outdated") {
      updates++;
      if (!hasUnqueuedOutdated && !queue.has(app.id)) {
        hasUnqueuedOutdated = true;
      }
    }
  }
  installed += state.unlisted.length;
  return { total: state.apps.length, installed, updates, hasUnqueuedOutdated };
}

function syncStatusFilterButtons(counts = getStatusCounts()) {
  const buttons = [...document.querySelectorAll(".status-filter-btn")];
  const labels = {
    all: `All (${counts.total})`,
    installed: `Installed (${counts.installed})`,
    updates: `Updates (${counts.updates})`,
  };
  for (const btn of buttons) {
    const key = btn.dataset.status || "all";
    if (labels[key]) btn.textContent = labels[key];
    const active = key === state.statusFilter;
    btn.classList.toggle("active", active);
    btn.setAttribute("aria-pressed", String(active));
  }
}

function renderStatusBar() {
  const bar = $("apps-status-bar");
  const updateAllBtn = $("update-all-btn");
  const cancelQueueBtn = $("cancel-queue-btn");
  if (!bar) return;

  const showBar = Boolean(
    state.session &&
      state.device &&
      (state.device.sdPresent || (state.catalogLoaded && !state.catalogFallback)),
  );
  if (!showBar) {
    if (!bar.hidden) {
      const activeEl = document.activeElement;
      if (activeEl && bar.contains(activeEl)) {
        const fallback = !$("connect")?.hidden ? $("connect") : $("app-search");
        transferFocus(activeEl, fallback);
      }
      bar.hidden = true;
    }
    if (updateAllBtn) updateAllBtn.hidden = true;
    if (cancelQueueBtn) cancelQueueBtn.hidden = true;
    return;
  }

  bar.hidden = false;
  const counts = getStatusCounts();
  syncStatusFilterButtons(counts);

  if (updateAllBtn) {
    const shouldShow = canInstallFromCatalog() && (counts.updates > 0 || state.updatingAll);
    if (!shouldShow) {
      if (!updateAllBtn.hidden) {
        const activeFilter = document.querySelector(".status-filter-btn.active") || $("app-search");
        transferFocus(updateAllBtn, activeFilter);
        updateAllBtn.hidden = true;
      }
    } else {
      updateAllBtn.hidden = false;
      const shouldDisable =
        state.updatingAll ||
        !state.device?.sdPresent ||
        counts.updates === 0 ||
        !counts.hasUnqueuedOutdated;
      if (shouldDisable && document.activeElement === updateAllBtn) {
        const activeFilter = document.querySelector(".status-filter-btn.active") || $("app-search");
        transferFocus(updateAllBtn, activeFilter);
      }
      updateAllBtn.disabled = shouldDisable;
      updateAllBtn.textContent = state.updatingAll ? "Updating…" : `Update all (${counts.updates})`;
    }
  }

  if (cancelQueueBtn) {
    const showCancelQueue = Boolean(state.updatingAll || queue.totalCount > 1);
    if (!showCancelQueue) {
      if (!cancelQueueBtn.hidden) {
        const fallback =
          (updateAllBtn && isFocusable(updateAllBtn) ? updateAllBtn : null) ||
          document.querySelector(".status-filter-btn.active") ||
          $("app-search");
        transferFocus(cancelQueueBtn, fallback);
        cancelQueueBtn.hidden = true;
      }
    } else {
      cancelQueueBtn.hidden = false;
      const allCancelling = Boolean(queue.active?.cancelling && queue.pending.length === 0);
      cancelQueueBtn.disabled = allCancelling;
      cancelQueueBtn.textContent = allCancelling ? "Cancelling…" : "Cancel queue";
    }
  }
}

// ---- SDK Rebuild Panel ---------------------------------------------------

function renderSdkPanel() {
  const heading = $("sdk-heading");
  const link = $("sdk-download-link");
  const cmd = $("sdk-command");
  const api = state.apiVersion || "88.3";
  if (heading) heading.textContent = `Missing a Momentum app? Rebuild it with SDK ${api}`;

  const tag = state.tag || "<tag>";
  const sdkAsset = state.sdkAsset || `flipper-z-f7-sdk-${tag}.zip`;
  const fallbackSdkUrl = state.tag
    ? `${REPO_RELEASES_BASE}/download/${encodeURIComponent(state.tag)}/${encodeURIComponent(sdkAsset)}`
    : `${REPO_RELEASES_BASE}/latest`;
  const sdkUrl = safeHttpUrl(state.sdkUrl) || fallbackSdkUrl;

  if (link) {
    link.href = sdkUrl;
    link.textContent = state.tag ? sdkAsset : "Flipware SDK archive";
  }
  if (cmd) {
    const cmdUrl = state.tag
      ? `${REPO_RELEASES_BASE}/download/${state.tag}/${sdkAsset}`
      : `${REPO_RELEASES_BASE}/download/<tag>/flipper-z-f7-sdk-<tag>.zip`;
    cmd.textContent = `ufbt update --url=${cmdUrl} && ufbt`;
  }
}

// ---- Device Bar ----------------------------------------------------------

function renderDeviceBar() {
  const summary = $("device-summary");
  const dot = $("device-dot");
  const connectBtn = $("connect");
  const liveScreenBtn = $("live-screen-btn");
  const disconnectBtn = $("disconnect");
  const apiWarning = $("api-warning");
  const apiWarningText = $("api-warning-text");
  const apiWarningLink = $("api-warning-link");

  if (!summary) return;
  summary.textContent = "";
  const sep = () => {
    const s = document.createElement("span");
    s.className = "sep";
    s.textContent = " · ";
    return s;
  };

  if (state.device && state.session) {
    const d = state.device;
    if (dot) dot.hidden = false;
    const label = document.createTextNode("Connected: ");
    const nameEl = document.createElement("strong");
    nameEl.textContent = d.name;
    const fwText = d.api ? `${d.firmware} (API ${d.api})` : d.firmware;
    const sdText = d.sdPresent ? `SD card ${formatBytes(d.sdFree)} free` : "No SD card";
    summary.append(label, nameEl, sep(), fwText, sep(), sdText);

    if (liveScreenBtn) {
      liveScreenBtn.hidden = false;
      liveScreenBtn.disabled = queue.busy || state.connecting || state.launching.size > 0;
    }
    if (disconnectBtn) {
      disconnectBtn.hidden = false;
      disconnectBtn.disabled = queue.busy;
    }
    transferFocus(connectBtn, disconnectBtn);
    if (connectBtn) connectBtn.hidden = true;
    if (remote) remote.syncDisabled();

    const compat = checkApiCompatibility(d.api, state.apiVersion);
    if (!d.sdPresent) {
      const msg = "No SD card detected. Insert a formatted SD card to install .fap apps.";
      if (apiWarningText) apiWarningText.textContent = msg;
      if (apiWarningLink) apiWarningLink.hidden = true;
      if (apiWarning) apiWarning.hidden = false;
      announceAssertive(msg);
    } else if (compat.level !== "ok") {
      if (apiWarningText) apiWarningText.textContent = compat.message;
      if (apiWarningLink) apiWarningLink.hidden = false;
      if (apiWarning) apiWarning.hidden = false;
      announceAssertive(compat.message);
    } else if (apiWarning) {
      apiWarning.hidden = true;
    }
    return;
  }

  if (dot) dot.hidden = true;
  if (apiWarning) apiWarning.hidden = true;

  if (!isWebSerialAvailable()) {
    summary.append(
      "Web Serial requires a Chromium desktop browser (Chrome, Edge, Opera)",
      sep(),
      "Download .fap files directly below and copy them to /ext/apps/ on your SD card",
    );
    if (connectBtn) connectBtn.hidden = true;
  } else if (state.reconnecting) {
    summary.append("Reconnecting to Flipper…");
    if (connectBtn) {
      connectBtn.hidden = false;
      connectBtn.disabled = false;
      connectBtn.setAttribute("aria-disabled", "true");
      connectBtn.textContent = "Reconnecting…";
    }
    transferFocus(disconnectBtn, connectBtn) ||
      (liveScreenBtn && transferFocus(liveScreenBtn, connectBtn));
  } else {
    summary.append(
      "No Flipper connected",
      sep(),
      "Plug in over USB to install apps straight to your SD card",
    );
    if (connectBtn) {
      connectBtn.hidden = false;
      connectBtn.disabled = false;
      if (state.connecting) connectBtn.setAttribute("aria-disabled", "true");
      else connectBtn.removeAttribute("aria-disabled");
      connectBtn.textContent = state.connecting ? "Connecting…" : "Connect";
    }
    transferFocus(disconnectBtn, connectBtn) ||
      (liveScreenBtn && transferFocus(liveScreenBtn, connectBtn));
  }
  if (liveScreenBtn) {
    liveScreenBtn.hidden = true;
    liveScreenBtn.disabled = true;
  }
  if (disconnectBtn) disconnectBtn.hidden = true;
  if (remote) remote.syncDisabled();
}

function clearSessionState() {
  state.transport = null;
  state.session = null;
  state.device = null;
  state.installed = new Map();
  state.unlisted = [];
  pruneUnlistedRowCache();
  state.statusFilter = "all";
  state.pendingStatusFilter = null;
  state.autoInstalledFilter = false;
  state.updatingAll = false;
  state.launching.clear();
  progressScheduler.cancelAll();
  state.progress.clear();
  if (remote) remote.detachSession();
  syncUrlFromState();
}

function syncCardConnectButtons() {
  const roots = [$("app-list"), $("app-detail-actions")].filter(Boolean);
  for (const root of roots) {
    for (const btn of root.querySelectorAll('button[data-action="connect"]')) {
      const appId = btn.closest(".app-row")?.dataset.appId || state.detailAppId;
      const appName =
        btn.dataset.appName || (appId ? state.apps.find((a) => a.id === appId)?.name || appId : "");
      const connectState = getCatalogConnectState({
        connecting: state.connecting,
        reconnecting: state.reconnecting,
        itemName: appName,
      });
      btn.disabled = false;
      if (connectState.ariaDisabled) btn.setAttribute("aria-disabled", "true");
      else btn.removeAttribute("aria-disabled");
      btn.textContent = connectState.text;
      if (connectState.ariaLabel) btn.setAttribute("aria-label", connectState.ariaLabel);
      else btn.removeAttribute("aria-label");
    }
  }
}

const connection = new FlipperConnection({
  log,
  canAutoReconnect: () => !queue.busy,
  onStateChange: (status) => {
    state.connecting = status === "connecting" || status === "reconnecting";
    state.reconnecting = status === "reconnecting";
    if (status === "reconnecting") {
      setStatus("connect-status", "Reconnecting to Flipper…");
    } else if (status === "connecting") {
      setStatus("connect-status", "Connecting…");
    }
    renderDeviceBar();
    renderStatusBar();
    syncCardConnectButtons();
  },
  onConnected: async ({ session, transport, auto }) => {
    const device = await inspectDevice(session, {
      protobuf: false,
      extStorage: true,
      intStorage: false,
      power: false,
      extFiles: false,
    });
    const scanResult = device.sdPresent
      ? await scanInstalledApps(session, state.apps, { includeUnlisted: true })
      : { installed: new Map(), unlisted: [] };

    state.transport = transport;
    state.session = session;
    state.device = device;
    if (remote) await remote.attachSession(session);
    state.installed = scanResult.installed;
    state.unlisted = scanResult.unlisted;
    pruneUnlistedRowCache();
    clearAllAppErrors();

    if (state.pendingStatusFilter && isDeviceConnected()) {
      state.statusFilter = state.pendingStatusFilter;
      state.pendingStatusFilter = null;
      state.autoInstalledFilter = false;
      syncUrlFromState();
    } else if (
      device.sdPresent &&
      (!state.catalogLoaded || !state.apps.length) &&
      scanResult.unlisted.length > 0 &&
      state.statusFilter === "all"
    ) {
      state.statusFilter = "installed";
      state.autoInstalledFilter = true;
      syncUrlFromState();
    }

    const outdatedCount = [...scanResult.installed.values()].filter(
      (e) => e.status === "outdated",
    ).length;
    log(
      "info",
      `Connected to ${device.name} (${device.firmware}, API ${device.api || "unknown"}, ${scanResult.installed.size} installed catalog apps, ${scanResult.unlisted.length} unlisted apps, ${outdatedCount} outdated)`,
    );
    setStatus("connect-status", auto ? "Auto-connected via USB." : "Connected.", "ok");
    track("apps_connect", { result: "ok", api: device.api || "unknown" });
    renderDeviceBar();
    renderApps({ patchMounted: true });
  },
  onBeforeDisconnect: async () => {
    queue.clearPending(new Error("The Flipper was disconnected."));
    if (remote) await remote.detachSession();
  },
  onDisconnected: ({ reason }) => {
    clearSessionState();
    if (reason === "manual") {
      setStatus("connect-status", "Disconnected.");
    } else if (reason === "unexpected") {
      setStatus("connect-status", "The Flipper was disconnected.", "warn");
    } else {
      setStatus("connect-status", "");
    }
    renderDeviceBar();
    renderApps({ patchMounted: true });
  },
});

async function disconnect({ manual = true } = {}) {
  await connection.disconnect({ manual, reason: manual ? "manual" : "teardown" });
}

async function tryAutoConnect() {
  const res = await connection.tryAutoReconnect();
  clearStaleReconnectStatus(res, connection, $("connect-status"), () =>
    setStatus("connect-status", ""),
  );
  renderDeviceBar();
  renderStatusBar();
  return res.ok;
}

async function refreshInstalled() {
  if (!canManageInstalledApps()) return;
  try {
    const scanResult = await scanInstalledApps(state.session, state.apps, {
      includeUnlisted: true,
    });
    state.installed = scanResult.installed;
    state.unlisted = scanResult.unlisted;
    pruneUnlistedRowCache();
  } catch (e) {
    log("warn", "Could not scan installed apps: " + e.message);
  }
  renderApps({ patchMounted: true });
}

async function connect() {
  if (state.connecting) return;
  const container = $("connect-status")?.closest(".device-bar") || $("connect-status");
  return preserveFocus(
    container,
    async () => {
      setStatus("connect-status", "");
      const res = await connection.connect();
      if (res.ok || res.cancelled) {
        renderDeviceBar();
        renderStatusBar();
        return;
      }
      if (res.stage !== "request" && res.stage !== "open") {
        clearSessionState();
      }
      const { reason } = renderConnectError("connect-status", res, { onRetry: connect });
      if (reason === "no_answer" || reason === "error") {
        track("apps_connect", { result: reason });
      }
      renderDeviceBar();
      renderApps({ patchMounted: true });
    },
    { fallback: () => [$("disconnect"), $("connect")] },
  );
}

// ---- Install / Update / Uninstall Actions --------------------------------

function reconcileRowAfterAction(appId) {
  const app = findAppById(appId);
  if (app) {
    const stillMatches =
      filterApps([app], {
        query: state.query,
        category: state.category,
        status: state.statusFilter,
        installedMap: state.installed,
      }).length > 0;

    if (stillMatches) {
      patchAppRow(appId);
      return;
    }
  }

  const row = findAppRow(appId);
  if (!row) return;
  const activeEl = document.activeElement;
  if (activeEl && row.contains(activeEl)) {
    const neighbor = row.nextElementSibling || row.previousElementSibling;
    const target =
      neighbor?.querySelector("button:not(:disabled), a.app-download") ||
      document.querySelector(".status-filter-btn.active") ||
      $("app-search");
    transferFocus(activeEl, target);
  }
  row.remove();
  if (!app) rowCache.delete(appId);

  const list = $("app-list");
  if (list && list.children.length === 0) {
    renderEmptyStatus();
  }
}

async function refreshStorageInfo() {
  if (!state.session || !state.device) return;
  try {
    const info = await state.session.storageInfo("/ext");
    if (!state.device) return;
    state.device.sdPresent = true;
    state.device.sdTotal = Number(info?.totalSpace || 0);
    state.device.sdFree = Number(info?.freeSpace || 0);
  } catch (e) {
    if (!state.device) return;
    if (e instanceof RpcError && e.status === "ERROR_STORAGE_NOT_READY") {
      state.device.sdPresent = false;
      state.device.sdTotal = 0;
      state.device.sdFree = 0;
    }
    log("warn", "Could not refresh SD storage info: " + (e?.message || String(e)));
  }
}

function formatAppStorageError(err) {
  if (err instanceof AppInstallError && err.code === "NO_FREE_SPACE") {
    const base = err.message || "Not enough free space on the SD card to install this app.";
    return {
      message: `${base} Delete unused files and try again.`,
      showFilesLink: true,
    };
  }
  if (err instanceof RpcError) {
    if (err.status === "ERROR_STORAGE_INTERNAL") {
      return {
        message:
          "The Flipper reported an internal storage error. Check that the SD card has free space and is seated properly.",
        showFilesLink: true,
      };
    }
    if (err.status === "ERROR_STORAGE_NOT_READY") {
      return {
        message:
          "Storage is not ready. Make sure an SD card is inserted and mounted, then try again.",
        showFilesLink: false,
      };
    }
  }
  return {
    message: err && err.message ? err.message : String(err),
    showFilesLink: false,
  };
}

function normalizeAppError(err) {
  if (!err) return null;
  if (typeof err === "string")
    return { message: err, showFilesLink: false, locked: false, action: null };
  return {
    message: err.message || "",
    showFilesLink: Boolean(err.showFilesLink),
    locked: Boolean(err.locked),
    action: err.action || null,
  };
}

function canRetryAppAction(app, action) {
  if (!app || !action) return false;
  if (action === "uninstall" || action === "launch") {
    return canManageInstalledApps();
  }
  if (action === "update" || action === "install") {
    return canInstallFromCatalog() && !app.unlisted;
  }
  return false;
}

function retryAppError(app, action) {
  if (!canRetryAppAction(app, action)) return;
  if (queue.has(app.id) || state.launching.has(app.id)) return;
  if (action === "uninstall") {
    enqueueUninstall(app);
  } else if (action === "launch") {
    launchApp(app);
  } else if (action === "update" || action === "install") {
    enqueueInstall(app, { action });
  }
}

function dismissAppError(appId) {
  if (!state.errors.has(appId)) return;
  clearAppError(appId, { resetModalAlert: true });
  patchAppRow(appId);
  renderDetailModalIfOpen(appId);
}

function buildErrorRecoveryControls(
  normalized,
  app,
  { context = "row", focusKeyPrefix = "" } = {},
) {
  const appId = app?.id || "app";
  const appName = app?.name || app?.file || app?.id || "";
  const prefix = focusKeyPrefix || `${context}:${appId}`;
  const controls = [];
  if (normalized.showFilesLink) {
    const link = document.createElement("a");
    link.href = "/files/";
    link.className = "app-error-link";
    link.dataset.focusKey = `${prefix}:error-files`;
    link.textContent = "Open Files to free space";
    controls.push(link);
  }
  if (normalized.locked && state.session) {
    const btn = document.createElement("button");
    btn.type = "button";
    btn.className = "btn btn-sm app-error-live-screen";
    btn.dataset.focusKey = `${prefix}:error-live-screen`;
    btn.textContent = "Open Live Screen";
    btn.disabled = queue.busy || state.connecting || state.launching.size > 0;
    btn.addEventListener("click", () => {
      if (remote) remote.openModal(btn);
    });
    controls.push(btn);
  }
  if (canRetryAppAction(app, normalized.action)) {
    const retryBtn = document.createElement("button");
    retryBtn.type = "button";
    retryBtn.className = "btn btn-sm";
    retryBtn.dataset.focusKey = `${prefix}:error:retry`;
    retryBtn.textContent = "Retry";
    retryBtn.setAttribute(
      "aria-label",
      appName ? `Retry ${normalized.action} for ${appName}` : "Retry",
    );
    retryBtn.disabled = queue.has(app.id) || state.launching.has(app.id);
    retryBtn.addEventListener("click", () => retryAppError(app, normalized.action));
    controls.push(retryBtn);
  }
  if (app?.id) {
    const dismissBtn = document.createElement("button");
    dismissBtn.type = "button";
    dismissBtn.className = "btn btn-sm";
    dismissBtn.dataset.focusKey = `${prefix}:error:dismiss`;
    dismissBtn.textContent = "Dismiss";
    dismissBtn.setAttribute(
      "aria-label",
      appName ? `Dismiss error for ${appName}` : "Dismiss error",
    );
    dismissBtn.addEventListener("click", () => dismissAppError(appId));
    controls.push(dismissBtn);
  }
  return controls;
}

function renderErrorContent(
  el,
  err,
  app,
  { actionsEl = null, context = "row", focusKeyPrefix = "", updateAlertText = true } = {},
) {
  const normalized = normalizeAppError(err);
  if (!normalized || !normalized.message) {
    if (el && updateAlertText) el.textContent = "";
    if (actionsEl) {
      actionsEl.textContent = "";
      actionsEl.hidden = true;
    }
    return false;
  }

  const controls = buildErrorRecoveryControls(normalized, app, { context, focusKeyPrefix });
  if (actionsEl) {
    if (el && updateAlertText) {
      el.textContent = normalized.message;
    }
    actionsEl.textContent = "";
    actionsEl.append(...controls);
    actionsEl.hidden = controls.length === 0;
    return true;
  }

  el.textContent = "";
  el.append(document.createTextNode(normalized.message));
  for (const control of controls) {
    el.append(document.createTextNode(" "), control);
  }
  return true;
}

function cancelAppJob(app) {
  if (!app || !queue.has(app.id)) return;
  const wasQueued = queue.isQueued(app.id);
  const label = app.name || app.file || app.id;
  if (queue.cancel(app.id) && !wasQueued) {
    announcePolite(`Cancelling ${label}…`, { force: true });
  }
}

function cancelAllAppJobs() {
  if (!queue.busy && queue.pending.length === 0) return;
  const hadActive = Boolean(queue.active);
  const count = queue.cancelAll();
  if (count > 0 && hadActive) {
    announcePolite("Cancelling queued app operations…", { force: true });
  }
}

function confirmUninstall(app, trigger = null) {
  if (!app || !canManageInstalledApps()) return;
  if (queue.has(app.id)) return;
  try {
    appSdPath(app);
  } catch (e) {
    setAppError(app.id, { message: e.message || String(e), showFilesLink: false, action: null });
    patchAppRow(app.id);
    return;
  }
  const appName = app.name || app.file || app.id;
  const inDetail = isDetailModalOpenFor(app.id);
  const container = inDetail ? $("app-detail-actions") : $("app-list");
  confirmAction({
    title: `Uninstall ${appName}?`,
    message: `Remove "${appName}" (${app.file}) from your Flipper's SD card? User data in /ext/apps_data/ will not be deleted.`,
    confirmText: "Uninstall",
    danger: true,
    trigger,
    focusKey: trigger?.dataset?.focusKey || `app:${app.id}:uninstall`,
    container,
    fallback: () => (inDetail ? [$("app-detail-close")] : appToolbarFallbacks()),
  }).then((ok) => {
    if (ok) enqueueUninstall(app);
  });
}

function enqueueInstall(app, { action = "install", announce = true } = {}) {
  if (!state.session || !state.device?.sdPresent || state.catalogFallback) {
    return Promise.resolve({ ok: false, skipped: true });
  }
  if (queue.has(app.id)) {
    return Promise.resolve({ ok: false, skipped: true });
  }
  clearAppError(app.id);
  const label = app.name || app.file || app.id;
  if (queue.busy && announce) {
    announcePolite(`${label} queued for ${action === "update" ? "update" : "install"}`);
  }
  let ok = false;
  return queue
    .enqueue(app.id, action, async (signal) => {
      throwIfAborted(signal);
      if (remote && (remote.streaming || remote.modalOpen || remote.input.isHolding())) {
        await remote.pauseForBusy("Paused during transfer…");
      }
      throwIfAborted(signal);
      renderDeviceBar();
      try {
        const result = await installApp(state.session, app, {
          sdFree: state.device?.sdFree,
          signal,
          fetchBinary: async (item, fetchSignal) => {
            const res = await fetch(
              downloadUrlFor(item),
              fetchSignal ? { signal: fetchSignal } : undefined,
            );
            if (!res.ok) {
              const why = (await res.json().catch(() => ({}))).error;
              throw new Error(why || `Download failed (HTTP ${res.status})`);
            }
            const buf = new Uint8Array(await res.arrayBuffer());
            throwIfAborted(fetchSignal);
            return buf;
          },
          onProgress: (p) => {
            if (queue.isCancelling(app.id)) return;
            state.progress.set(app.id, p);
            progressScheduler.schedule(app.id, p);
            if (p?.stage) {
              announcePolite(app.name ? `${app.name}: ${p.stage}` : p.stage, { throttleMs: 1000 });
            }
          },
          log,
        });
        state.installed.set(app.id, { path: result.path, md5: result.md5, status: "installed" });
        clearAppError(app.id, { resetModalAlert: true });
        ok = true;
        if (announce) {
          const verb = action === "update" ? "updated" : "installed";
          announcePolite(`${label} ${verb}`, { force: true });
        }
        track(action === "update" ? "apps_update" : "apps_install", {
          app: app.id,
          category: app.category,
          result: "ok",
        });
      } finally {
        progressScheduler.cancel(app.id);
        await refreshStorageInfo();
      }
    })
    .then(() => ({ ok }))
    .catch((e) => {
      if (isAbortError(e)) {
        log("info", `Cancelled ${action} for ${app.file || app.id}`);
        if (announce) {
          announcePolite(`${label} cancelled.`, { force: true });
        }
        return { ok: false, cancelled: true };
      }
      const formatted = formatAppStorageError(e);
      log(
        "error",
        `${action === "update" ? "Update" : "Install"} ${app.file}: ${formatted.message}`,
      );
      setAppError(app.id, { ...formatted, action });
      if (!isDetailModalOpenFor(app.id)) {
        announceAssertive(app.name ? `${app.name}: ${formatted.message}` : formatted.message);
      }
      track(action === "update" ? "apps_update" : "apps_install", {
        app: app.id,
        category: app.category,
        result: "error",
      });
      return { ok: false, error: e };
    })
    .finally(() => {
      progressScheduler.cancel(app.id);
      state.progress.delete(app.id);
      renderDeviceBar();
      renderStatusBar();
      reconcileRowAfterAction(app.id);
    });
}

function enqueueUninstall(app) {
  if (!canManageInstalledApps()) {
    return Promise.resolve({ ok: false, skipped: true });
  }
  if (queue.has(app.id)) {
    return Promise.resolve({ ok: false, skipped: true });
  }
  clearAppError(app.id);
  const label = app.name || app.file || app.id;
  if (queue.busy) {
    announcePolite(`${label} queued for uninstall`);
  }
  let ok = false;
  return queue
    .enqueue(app.id, "uninstall", async (signal) => {
      throwIfAborted(signal);
      if (remote && (remote.streaming || remote.modalOpen || remote.input.isHolding())) {
        await remote.pauseForBusy("Paused during transfer…");
      }
      throwIfAborted(signal);
      renderDeviceBar();
      try {
        await uninstallApp(state.session, app, {
          signal,
          onProgress: (p) => {
            if (queue.isCancelling(app.id)) return;
            state.progress.set(app.id, p);
            progressScheduler.schedule(app.id, p);
            if (p?.stage) {
              announcePolite(app.name ? `${app.name}: ${p.stage}` : p.stage, { throttleMs: 1000 });
            }
          },
          log,
        });
        if (app.unlisted) {
          state.unlisted = state.unlisted.filter((u) => u.id !== app.id);
        } else {
          state.installed.delete(app.id);
        }
        clearAppError(app.id, { resetModalAlert: true });
        ok = true;
        announcePolite(`${app.name || app.file} uninstalled.`, { force: true });
        track("apps_uninstall", { app: app.id, category: app.category, result: "ok" });
      } finally {
        progressScheduler.cancel(app.id);
        await refreshStorageInfo();
      }
    })
    .then(() => ({ ok }))
    .catch((e) => {
      if (isAbortError(e)) {
        log("info", `Cancelled uninstall for ${app.file || app.id}`);
        announcePolite(`${label} cancelled.`, { force: true });
        return { ok: false, cancelled: true };
      }
      const formatted = formatAppStorageError(e);
      log("error", `Uninstall ${app.file}: ${formatted.message}`);
      setAppError(app.id, { ...formatted, action: "uninstall" });
      if (!isDetailModalOpenFor(app.id)) {
        announceAssertive(app.name ? `${app.name}: ${formatted.message}` : formatted.message);
      }
      track("apps_uninstall", { app: app.id, category: app.category, result: "error" });
      return { ok: false, error: e };
    })
    .finally(() => {
      progressScheduler.cancel(app.id);
      state.progress.delete(app.id);
      renderDeviceBar();
      renderStatusBar();
      renderCategoryFilters();
      reconcileRowAfterAction(app.id);
    });
}

async function enqueueUpdateAll() {
  if (state.updatingAll || !state.session || !state.device?.sdPresent || state.catalogFallback)
    return;
  const targets = state.apps.filter(
    (app) => getAppStatus(app, state.installed) === "outdated" && !queue.has(app.id),
  );
  if (!targets.length) return;

  state.updatingAll = true;
  renderStatusBar();

  const jobs = targets.map((app) => enqueueInstall(app, { action: "update", announce: false }));
  const results = await Promise.all(jobs);

  state.updatingAll = false;
  renderDeviceBar();
  renderStatusBar();

  const okCount = results.filter((r) => r?.ok).length;
  const cancelledCount = results.filter((r) => r?.cancelled).length;
  const failCount = targets.length - okCount - cancelledCount;
  if (failCount === 0 && cancelledCount === 0) {
    const noun = okCount === 1 ? "app" : "apps";
    announcePolite(`Updated ${okCount} ${noun}.`, { force: true });
  } else if (failCount === 0 && cancelledCount > 0) {
    const msg =
      okCount > 0
        ? `Updated ${okCount} of ${targets.length} apps; ${cancelledCount} cancelled.`
        : "Update queue cancelled.";
    announcePolite(msg, { force: true });
  } else {
    announceAssertive(`Updated ${okCount} of ${targets.length} apps; ${failCount} failed.`);
  }
}

async function launchApp(app) {
  if (!canManageInstalledApps()) return;
  if (state.launching.has(app.id)) return;
  clearAppError(app.id);
  state.launching.add(app.id);
  renderDeviceBar();
  patchAppRow(app.id);
  renderDetailModalIfOpen(app.id);

  const label = app.name || app.file || app.id;
  let launched = false;
  try {
    if (remote && (remote.streaming || remote.input.isHolding())) {
      await remote.pauseForBusy("Paused during launch…");
    }
    const path = appSdPath(app);
    await state.session.startApp(path, "");
    clearAppError(app.id, { resetModalAlert: true });
    launched = true;
    log("info", `${app.file}: launched on Flipper (${path})`);
    announcePolite(`Opened ${label} on Flipper.`, { force: true });
    track("apps_launch", { app: app.id, category: app.category, result: "ok" });
  } catch (e) {
    let msg = e.message;
    let locked = false;
    if (e instanceof RpcError && e.status === "ERROR_APP_SYSTEM_LOCKED") {
      msg = "Another app is already running on your Flipper. Close it and try again.";
      locked = true;
    } else if (e instanceof RpcError && e.status === "ERROR_APP_CANT_START") {
      msg = "Flipper couldn't start this app. Check that it is installed on the SD card.";
    }
    log("error", `Open ${app.file}: ${msg}`);
    setAppError(app.id, { message: msg, showFilesLink: false, locked, action: "launch" });
    if (!isDetailModalOpenFor(app.id)) {
      announceAssertive(app.name ? `${app.name}: ${msg}` : msg);
    }
    track("apps_launch", { app: app.id, category: app.category, result: "error" });
  } finally {
    state.launching.delete(app.id);
    renderDeviceBar();
    patchAppRow(app.id);
    renderDetailModalIfOpen(app.id);
  }

  if (launched && remote && state.session) {
    const opener =
      document.activeElement && document.activeElement !== document.body
        ? document.activeElement
        : $("live-screen-btn");
    await remote.openModal(opener);
  } else if (!queue.busy && state.launching.size === 0 && remote) {
    await remote.resumeAfterBusy();
  }
}

// ---- App List Rendering --------------------------------------------------

function syncAppRowError(info, app) {
  const err = state.errors.get(app.id);
  let errEl = info.querySelector(".app-error");
  const hadErrFocus = Boolean(
    errEl && document.activeElement && errEl.contains(document.activeElement),
  );
  const prevErrKey = hadErrFocus ? captureFocusKey(errEl) : null;
  if (err) {
    if (!errEl) {
      errEl = document.createElement("p");
      errEl.className = "status bad app-error";
      info.append(errEl);
    }
    if (!renderErrorContent(errEl, err, app, { context: "row" })) {
      errEl.remove();
      errEl = null;
    }
  } else if (errEl) {
    errEl.remove();
    errEl = null;
  }
  if (hadErrFocus && (!errEl || !errEl.contains(document.activeElement))) {
    const row = info.closest(".app-row");
    restoreFocusKey(errEl, prevErrKey, [
      errEl?.querySelector("button:not(:disabled), a[href]"),
      row?.querySelector(".app-action-btns button:not(:disabled)"),
      info.querySelector(".app-detail-trigger"),
      row?.querySelector(".app-download"),
      $("connect"),
    ]);
  }
}

function syncAppRowBadge(titleRow, app) {
  if (!titleRow) return;
  let badge = titleRow.querySelector(".app-badge-status");
  if (app?.unlisted) {
    if (!badge) {
      badge = document.createElement("span");
      titleRow.append(badge);
    }
    badge.className = "app-badge app-badge-status app-badge-unlisted";
    badge.textContent = "Unlisted";
    return;
  }

  const connected = isDeviceConnected();
  const status = connected ? getAppStatus(app, state.installed) : "available";
  const badgeInfo = getCatalogBadge({
    connected,
    queued: queue.isQueued(app.id),
    status,
    fallback: state.catalogFallback,
  });

  if (badgeInfo) {
    if (!badge) {
      badge = document.createElement("span");
      titleRow.append(badge);
    }
    const modifier =
      badgeInfo.state === "queued"
        ? "app-badge-queued"
        : badgeInfo.state === "update"
          ? "app-badge-update"
          : "app-badge-installed";
    badge.className = `app-badge app-badge-status ${modifier}`;
    badge.textContent = badgeInfo.text;
  } else if (badge) {
    badge.remove();
  }
}

function buildInstallButton(app) {
  const prog = state.progress.get(app.id);
  const status = getAppStatus(app, state.installed);
  const appName = app.name || app.id || app.file;
  const actionState = getCatalogCardActionState({
    connected: Boolean(state.session && state.device),
    webSerialAvailable: isWebSerialAvailable(),
    sdPresent: Boolean(state.device?.sdPresent),
    fallback: state.catalogFallback,
    queued: queue.isQueued(app.id),
    active: queue.isActive(app.id),
    status,
  });

  if (actionState.kind === "active") {
    const cancelling = queue.isCancelling(app.id);
    const stageText = cancelling
      ? "Cancelling…"
      : prog?.stage || (queue.active?.action === "uninstall" ? "Uninstalling…" : "Working…");
    const btn = document.createElement("button");
    btn.type = "button";
    const btnClass = queue.active?.action === "uninstall" ? "app-uninstall-btn" : "app-install-btn";
    btn.className = `btn btn-sm ${btnClass}`;
    btn.disabled = true;
    btn.setAttribute("aria-busy", "true");
    btn.textContent = stageText;
    btn.setAttribute("aria-label", appName ? `${appName}: ${stageText}` : stageText);

    const cancelBtn = document.createElement("button");
    cancelBtn.type = "button";
    cancelBtn.className = "btn btn-sm app-cancel-btn";
    cancelBtn.dataset.action = "cancel";
    cancelBtn.dataset.focusKey = `app:${app.id}:cancel`;
    cancelBtn.disabled = cancelling;
    cancelBtn.textContent = cancelling ? "Cancelling…" : "Cancel";
    cancelBtn.setAttribute("aria-label", appName ? `Cancel ${appName}` : "Cancel");
    cancelBtn.addEventListener("click", () => cancelAppJob(app));

    return [btn, cancelBtn];
  }

  if (actionState.kind === "queued") {
    const cancelState = getCatalogQueuedCancelState({ itemName: appName });
    const cancelBtn = document.createElement("button");
    cancelBtn.type = "button";
    cancelBtn.className = "btn btn-sm app-cancel-btn";
    cancelBtn.dataset.action = "cancel";
    cancelBtn.dataset.focusKey = `app:${app.id}:cancel`;
    cancelBtn.textContent = cancelState.text;
    cancelBtn.setAttribute("aria-label", cancelState.ariaLabel);
    cancelBtn.addEventListener("click", () => cancelAppJob(app));
    return [cancelBtn];
  }

  if (actionState.kind === "connect") {
    const connectState = getCatalogConnectState({
      connecting: state.connecting,
      reconnecting: state.reconnecting,
      itemName: appName,
    });
    const btn = document.createElement("button");
    btn.type = "button";
    btn.className = "btn primary btn-sm app-connect-btn";
    btn.dataset.action = "connect";
    btn.dataset.focusKey = `app:${app.id}:connect`;
    if (appName) btn.dataset.appName = appName;
    btn.disabled = false;
    if (connectState.ariaDisabled) btn.setAttribute("aria-disabled", "true");
    else btn.removeAttribute("aria-disabled");
    btn.textContent = connectState.text;
    if (connectState.ariaLabel) btn.setAttribute("aria-label", connectState.ariaLabel);
    btn.addEventListener("click", connect);
    return [btn];
  }

  if (actionState.kind === "fallback" || actionState.kind === "no-sd") {
    const hint = document.createElement("span");
    hint.className = "catalog-action-hint";
    hint.textContent = actionState.hint;

    const btn = document.createElement("button");
    btn.type = "button";
    btn.className = "btn primary btn-sm app-install-btn";
    btn.dataset.action = "install";
    btn.dataset.focusKey = `app:${app.id}:install`;
    btn.textContent = "Install to SD";
    if (appName) btn.setAttribute("aria-label", `Install to SD: ${appName}`);
    btn.disabled = true;
    return [hint, btn];
  }

  if (actionState.kind === "ready" && !app.unlisted && actionState.status === "outdated") {
    const uninstallBtn = document.createElement("button");
    uninstallBtn.type = "button";
    uninstallBtn.className = "btn btn-sm app-uninstall-btn";
    uninstallBtn.dataset.action = "uninstall";
    uninstallBtn.dataset.focusKey = `app:${app.id}:uninstall`;
    uninstallBtn.textContent = "Uninstall";
    if (appName) uninstallBtn.setAttribute("aria-label", `Uninstall ${appName}`);
    uninstallBtn.addEventListener("click", () => confirmUninstall(app, uninstallBtn));

    const updateBtn = document.createElement("button");
    updateBtn.type = "button";
    updateBtn.className = "btn primary btn-sm app-install-btn";
    updateBtn.dataset.action = "update";
    updateBtn.dataset.focusKey = `app:${app.id}:update`;
    updateBtn.textContent = "Update";
    if (appName) updateBtn.setAttribute("aria-label", `Update ${appName}`);
    updateBtn.addEventListener("click", () => enqueueInstall(app, { action: "update" }));

    return [uninstallBtn, updateBtn];
  }

  if (actionState.kind === "ready" && (app.unlisted || actionState.status === "installed")) {
    const isLaunching = state.launching.has(app.id);
    const uninstallBtn = document.createElement("button");
    uninstallBtn.type = "button";
    uninstallBtn.className = "btn btn-sm app-uninstall-btn";
    uninstallBtn.dataset.action = "uninstall";
    uninstallBtn.dataset.focusKey = `app:${app.id}:uninstall`;
    uninstallBtn.textContent = "Uninstall";
    if (appName) uninstallBtn.setAttribute("aria-label", `Uninstall ${appName}`);
    uninstallBtn.disabled = isLaunching;
    uninstallBtn.addEventListener("click", () => confirmUninstall(app, uninstallBtn));

    const openBtn = document.createElement("button");
    openBtn.type = "button";
    openBtn.className = "btn primary btn-sm app-open-btn";
    openBtn.dataset.action = "open";
    openBtn.dataset.focusKey = `app:${app.id}:open`;
    const label = isLaunching ? "Opening…" : "Open on Flipper";
    openBtn.textContent = label;
    if (appName) openBtn.setAttribute("aria-label", `${label}: ${appName}`);
    openBtn.disabled = isLaunching;
    openBtn.addEventListener("click", () => launchApp(app));

    return [uninstallBtn, openBtn];
  }

  if (app.unlisted) {
    return [];
  }

  const btn = document.createElement("button");
  btn.type = "button";
  btn.className = "btn primary btn-sm app-install-btn";
  btn.dataset.action = "install";
  btn.dataset.focusKey = `app:${app.id}:install`;
  btn.textContent = "Install to SD";
  if (appName) btn.setAttribute("aria-label", `Install to SD: ${appName}`);
  btn.disabled = actionState.kind !== "ready";
  btn.addEventListener("click", () => enqueueInstall(app, { action: "install" }));
  return [btn];
}

function findAppRow(appId) {
  const list = $("app-list");
  if (!list) return null;
  const cached = rowCache.get(appId);
  if (cached) return cached.parentNode === list ? cached : null;
  for (const el of list.children) {
    if (el.dataset?.appId === appId) return el;
  }
  return null;
}

function findAppDetailTrigger(appId) {
  const row = findAppRow(appId);
  return row ? row.querySelector(".app-detail-trigger") : null;
}

function updateAppProgress(appId, action = queue.active?.action) {
  const prog = state.progress.get(appId);
  if (!queue.isActive(appId) || !prog) return;
  const row = findAppRow(appId);
  if (!row) {
    renderDetailModalIfOpen(appId);
    return;
  }
  const isUninstall = action === "uninstall";
  const btnClass = isUninstall ? "app-uninstall-btn" : "app-install-btn";
  const btn = row.querySelector(`.${btnClass}`);
  if (!btn) return;
  const cancelling = queue.isCancelling(appId);
  const stageText = cancelling ? "Cancelling…" : prog.stage;
  const actions = row.querySelector(".app-actions");
  const dl = row.querySelector(".app-download");
  const cancelTarget = row.querySelector('[data-action="cancel"]:not(:disabled)');
  const fallbackTarget =
    dl || (!cancelling ? cancelTarget : null) || appToolbarFallbacks()[0] || $("app-search");
  const buttons = actions ? [...actions.querySelectorAll("button")] : [btn];
  for (const rowBtn of buttons) {
    if (rowBtn.dataset.action === "cancel") {
      if (cancelling) {
        transferFocus(rowBtn, dl || appToolbarFallbacks()[0] || $("app-search"));
        rowBtn.disabled = true;
        rowBtn.textContent = "Cancelling…";
      }
      continue;
    }
    transferFocus(rowBtn, fallbackTarget);
    rowBtn.disabled = true;
  }
  btn.className = `btn btn-sm ${btnClass}`;
  btn.setAttribute("aria-busy", "true");
  if (btn.dataset.action) delete btn.dataset.action;
  btn.textContent = stageText;
  const app = findAppById(appId);
  const appName = app?.name || app?.id || app?.file;
  btn.setAttribute("aria-label", appName ? `${appName}: ${stageText}` : stageText);
  renderDetailModalIfOpen(appId);
}

function renderAppRow(app) {
  const row = document.createElement("article");
  row.className = "app-row";
  row.dataset.category = app.category || "";
  row.dataset.appId = app.id || "";
  if (app.unlisted) {
    row.dataset.unlisted = "true";
  }

  const cardMain = document.createElement("div");
  cardMain.className = "app-card-main";

  const iconWrap = buildAppIcon(app);

  const info = document.createElement("div");
  info.className = "app-info";

  const head = document.createElement("div");
  head.className = "app-head";

  const titleRow = document.createElement("div");
  titleRow.className = "app-title-row";

  const title = document.createElement("h2");
  title.className = "app-title";

  let detailBtn = null;
  if (app.unlisted) {
    title.textContent = app.name || app.file || app.id;
  } else {
    detailBtn = document.createElement("button");
    detailBtn.type = "button";
    detailBtn.className = "app-detail-trigger";
    detailBtn.dataset.focusKey = `app:${app.id}:detail`;
    detailBtn.textContent = app.name;
    detailBtn.addEventListener("click", (e) => {
      e.stopPropagation();
      openAppDetail(app, detailBtn);
    });
    title.append(detailBtn);
  }

  titleRow.append(title);
  if (!app.unlisted && (app.curated || app.source === "flipware")) {
    const curatedBadge = document.createElement("span");
    curatedBadge.className = "app-badge app-badge-curated";
    curatedBadge.textContent = "Flipware curated";
    titleRow.append(curatedBadge);
  }
  syncAppRowBadge(titleRow, app);

  head.append(titleRow);

  const desc = document.createElement("p");
  desc.className = "app-desc";
  desc.textContent = app.unlisted
    ? `Installed on SD card at ${app.path || appSdPath(app)}`
    : app.description || "";

  const meta = document.createElement("span");
  meta.className = "app-meta";
  const parts = app.unlisted
    ? [app.sd_category || app.category, app.file, app.size ? formatBytes(app.size) : ""].filter(
        Boolean,
      )
    : [
        app.category,
        app.version ? `v${app.version}` : "",
        `API ${app.api_version || state.apiVersion || "88.3"}`,
        formatDownloads(app.downloads) || (app.size ? formatBytes(app.size) : ""),
      ].filter(Boolean);
  meta.textContent = parts.join(" · ");

  info.append(head, desc, meta);
  syncAppRowError(info, app);

  cardMain.append(iconWrap, info);
  if (!app.unlisted && detailBtn) {
    cardMain.addEventListener("click", (e) => {
      if (e.target.closest("button, a")) return;
      openAppDetail(app, detailBtn);
    });
  }

  const actions = document.createElement("div");
  actions.className = "app-actions";

  if (!app.unlisted) {
    const dl = document.createElement("a");
    dl.className = "app-download";
    dl.dataset.focusKey = `app:${app.id}:download`;
    dl.href = downloadUrlFor(app);
    dl.download = app.file || "";
    dl.textContent = "Download .fap";
    const appName = app.name || app.id || app.file;
    if (appName) dl.setAttribute("aria-label", `Download .fap for ${appName}`);
    dl.addEventListener("click", () =>
      track("apps_download", { app: app.id, category: app.category }),
    );
    actions.append(dl);
  }

  const actionBtns = document.createElement("div");
  actionBtns.className = "app-action-btns";
  if (isWebSerialAvailable()) {
    actionBtns.append(...buildInstallButton(app));
  }
  actions.append(actionBtns);

  row.append(cardMain, actions);
  return row;
}

function patchAppRow(appId, appObj = null) {
  const row = findAppRow(appId);
  const app = appObj || findAppById(appId);
  if (!row || !app) {
    renderDetailModalIfOpen(appId);
    return;
  }

  const info = row.querySelector(".app-info");
  if (info) {
    syncAppRowBadge(info.querySelector(".app-title-row"), app);
    syncAppRowError(info, app);
  }

  const actions = row.querySelector(".app-actions");
  if (!actions) return;
  const btnContainer = actions.querySelector(".app-action-btns") || actions;
  const dl = actions.querySelector(".app-download");
  const fallbackEl = dl || appToolbarFallbacks()[0] || $("app-search");
  const oldChildren = [...btnContainer.children];
  const focusedBtn =
    oldChildren.find((el) => el.tagName === "BUTTON" && el === document.activeElement) || null;

  if (!isWebSerialAvailable()) {
    if (focusedBtn) transferFocus(focusedBtn, fallbackEl);
    for (const el of oldChildren) el.remove();
    renderDetailModalIfOpen(appId);
    return;
  }

  const newNodes = buildInstallButton(app);
  const firstEnabled = newNodes.find((el) => el.tagName === "BUTTON" && !el.disabled) || null;

  if (focusedBtn && !firstEnabled) {
    transferFocus(focusedBtn, fallbackEl);
    for (const el of oldChildren) el.remove();
    btnContainer.append(...newNodes);
    renderDetailModalIfOpen(appId);
    return;
  }

  btnContainer.append(...newNodes);
  if (focusedBtn && firstEnabled) {
    transferFocus(focusedBtn, firstEnabled);
  }
  for (const el of oldChildren) el.remove();
  renderDetailModalIfOpen(appId);
}

// ---- App Detail Modal ----------------------------------------------------

const detailDialogFocus = createDialogFocus({
  container: () => $("app-list"),
  fallback: () => appToolbarFallbacks(),
});

const confirmDialogFocus = createDialogFocus({
  container: () => $("app-list"),
  fallback: () => appToolbarFallbacks(),
});

let confirmAction = () => Promise.resolve(false);

function isDialogOpen(dialog) {
  return Boolean(dialog && (dialog.open || dialog.hasAttribute("open")));
}

function isDetailModalOpenFor(appId) {
  return (
    state.detailAppId === appId &&
    isDialogOpen($("app-detail-dialog")) &&
    Boolean($("app-detail-error"))
  );
}

function renderDetailModalActions(app) {
  syncAppRowBadge(document.querySelector(".app-detail-title-row"), app);
  const actionsEl = $("app-detail-actions");
  const errEl = $("app-detail-error");
  const errActionsEl = $("app-detail-error-actions");
  if (errEl) {
    const hadErrActionFocus = Boolean(
      errActionsEl && document.activeElement && errActionsEl.contains(document.activeElement),
    );
    const prevErrActionKey = hadErrActionFocus ? captureFocusKey(errActionsEl) : null;
    const normalized = normalizeAppError(state.errors.get(app.id));
    const rev = state.errorRevisions.get(app.id) || 0;

    if (normalized && normalized.message) {
      const isSameActiveAlert =
        lastModalAlertAppId === app.id &&
        lastModalAlertMessage === normalized.message &&
        lastModalAlertRev === rev;
      const isRepeatedSameMessage =
        lastModalAlertAppId === app.id &&
        lastModalAlertMessage === normalized.message &&
        lastModalAlertRev !== rev;
      const pendingSameAlertRaf = isSameActiveAlert && detailAlertRaf !== null;

      renderErrorContent(errEl, normalized, app, {
        actionsEl: errActionsEl,
        context: "detail",
        focusKeyPrefix: `detail:${app.id}`,
        updateAlertText:
          !isRepeatedSameMessage &&
          !pendingSameAlertRaf &&
          !(isSameActiveAlert && errEl.textContent === normalized.message),
      });

      if (isRepeatedSameMessage) {
        errEl.textContent = "";
        const targetAppId = app.id;
        const targetMessage = normalized.message;
        const targetRev = rev;
        lastModalAlertAppId = targetAppId;
        lastModalAlertMessage = targetMessage;
        lastModalAlertRev = targetRev;
        scheduleDetailAlertFrame(() => {
          if (
            isDetailModalOpenFor(targetAppId) &&
            (state.errorRevisions.get(targetAppId) || 0) === targetRev
          ) {
            const current = normalizeAppError(state.errors.get(targetAppId));
            if (current && current.message === targetMessage) {
              errEl.textContent = targetMessage;
            }
          }
        });
      } else {
        if (
          lastModalAlertAppId !== app.id ||
          lastModalAlertMessage !== normalized.message ||
          lastModalAlertRev !== rev
        ) {
          cancelDetailAlertFrame();
        }
        lastModalAlertAppId = app.id;
        lastModalAlertMessage = normalized.message;
        lastModalAlertRev = rev;
      }
    } else {
      cancelDetailAlertFrame();
      errEl.textContent = "";
      if (errActionsEl) {
        errActionsEl.textContent = "";
        errActionsEl.hidden = true;
      }
      if (lastModalAlertAppId !== app.id) {
        lastModalAlertAppId = null;
        lastModalAlertMessage = "";
        lastModalAlertRev = 0;
      }
    }
    if (hadErrActionFocus && errActionsEl && !errActionsEl.contains(document.activeElement)) {
      restoreFocusKey(errActionsEl, prevErrActionKey, [
        errActionsEl.querySelector("button:not(:disabled), a[href]"),
        $("app-detail-close"),
      ]);
    }
  }
  if (!actionsEl) return;

  const active = document.activeElement;
  const hadActionFocus = Boolean(active && actionsEl.contains(active));
  const prevKey = hadActionFocus ? captureFocusKey(actionsEl) : null;

  const dl = document.createElement("a");
  dl.className = "btn btn-sm app-detail-download";
  dl.dataset.focusKey = `detail:${app.id}:download`;
  dl.href = downloadUrlFor(app);
  dl.download = app.file || "";
  dl.textContent = "Download .fap";
  const appName = app.name || app.id || app.file;
  if (appName) dl.setAttribute("aria-label", `Download .fap for ${appName}`);
  dl.addEventListener("click", () =>
    track("apps_download", { app: app.id, category: app.category }),
  );

  const copyBtn = document.createElement("button");
  copyBtn.type = "button";
  copyBtn.id = "app-detail-copy-link";
  copyBtn.className = "btn btn-sm app-detail-copy-link";
  copyBtn.dataset.focusKey = `detail:${app.id}:copy-link`;
  copyBtn.textContent = "Copy link";
  copyBtn.setAttribute("aria-label", appName ? `Copy link to ${appName}` : "Copy link");
  copyBtn.addEventListener("click", async () => {
    const live = $("app-detail-copy-status");
    const shareUrl = buildShareableAppUrl(app.id);
    if (!navigator.clipboard || typeof navigator.clipboard.writeText !== "function") {
      if (live) live.textContent = "Copy failed. Copy the link from your browser address bar.";
      return;
    }
    try {
      await navigator.clipboard.writeText(shareUrl);
      if (copyBtn.isConnected) copyBtn.textContent = "Copied";
      if (live) {
        live.textContent = appName
          ? `Link to ${appName} copied to clipboard`
          : "App link copied to clipboard";
      }
      track("apps_copy_link", { app: app.id, category: app.category });
      if (detailCopyTimer) clearTimeout(detailCopyTimer);
      detailCopyTimer = setTimeout(() => {
        detailCopyTimer = null;
        if (copyBtn.isConnected) copyBtn.textContent = "Copy link";
        if (live) live.textContent = "";
      }, 1500);
      if (detailCopyTimer && typeof detailCopyTimer.unref === "function") detailCopyTimer.unref();
    } catch {
      if (copyBtn.isConnected) copyBtn.textContent = "Copy link";
      if (live) live.textContent = "Copy failed. Copy the link from your browser address bar.";
    }
  });
  const right = document.createElement("div");
  right.className = "app-detail-actions-right";
  const newBtns = isWebSerialAvailable() ? buildInstallButton(app) : [];
  right.append(...newBtns);

  actionsEl.textContent = "";
  actionsEl.append(dl, copyBtn, right);

  if (hadActionFocus) {
    const firstEnabled = newBtns.find((b) => isFocusable(b)) || null;
    restoreFocusKey(actionsEl, prevKey, [firstEnabled, dl, $("app-detail-close")]);
  }
}

function renderDetailModalIfOpen(appId) {
  if (!state.detailAppId || state.detailAppId !== appId) return;
  const dialog = $("app-detail-dialog");
  if (!isDialogOpen(dialog)) return;
  const app = state.apps.find((a) => a.id === appId);
  if (app) renderDetailModalActions(app);
}

function renderDetailScreenshots(app, screenshots) {
  const shotsEl = $("app-detail-screenshots");
  if (!shotsEl) return;
  shotsEl.textContent = "";
  const shots = Array.isArray(screenshots)
    ? screenshots.map(safeHttpUrl).filter(Boolean).slice(0, 6)
    : [];
  if (shots.length) {
    shots.forEach((url, idx) => {
      const frame = document.createElement("div");
      frame.className = "lcd-screen";
      const img = document.createElement("img");
      img.className = "app-screenshot";
      img.src = url;
      img.alt = `${app.name || app.id} screenshot ${idx + 1}`;
      img.loading = "lazy";
      img.decoding = "async";
      frame.append(img);
      shotsEl.append(frame);
    });
    shotsEl.hidden = false;
  } else {
    shotsEl.hidden = true;
  }
}

function detailSizeBytes(app, detail = null) {
  const detailSize = Number(detail?.size);
  if (Number.isFinite(detailSize) && detailSize > 0) return detailSize;
  const appSize = Number(app?.size);
  if (Number.isFinite(appSize) && appSize > 0) return appSize;
  return 0;
}

function renderDetailMeta(app, detail = null) {
  const metaEl = $("app-detail-meta");
  if (!metaEl || !app) return;
  const sizeBytes = detailSizeBytes(app, detail);
  const metaParts = [
    app.author ? `by ${app.author}` : "",
    app.version ? `v${app.version}` : "",
    `API ${app.api_version || state.apiVersion || "88.3"}`,
    app.category || "",
    app.license || "",
    sizeBytes > 0 ? formatBytes(sizeBytes) : "",
    formatDownloads(app.downloads),
  ].filter(Boolean);
  metaEl.textContent = metaParts.join(" · ");
}

function renderDetailChangelog(changelog) {
  const sectionEl = $("app-detail-changelog");
  const bodyEl = $("app-detail-changelog-body");
  if (!sectionEl || !bodyEl) return;
  const text = typeof changelog === "string" ? changelog.trim() : "";
  if (text) {
    bodyEl.textContent = text;
    sectionEl.hidden = false;
  } else {
    bodyEl.textContent = "";
    sectionEl.hidden = true;
  }
}

function applyDetailEnrichment(app, detail) {
  if (!detail || state.detailAppId !== app.id) return;
  renderDetailMeta(app, detail);
  const descEl = $("app-detail-desc");
  if (descEl && detail.description) {
    descEl.textContent = detail.description;
  }
  const detailChangelog = typeof detail.changelog === "string" ? detail.changelog.trim() : "";
  renderDetailChangelog(detailChangelog || app.changelog);
  const detailShots = Array.isArray(detail.screenshots)
    ? detail.screenshots.map(safeHttpUrl).filter(Boolean)
    : [];
  if (detailShots.length) {
    renderDetailScreenshots(app, detailShots);
  }
  const linksEl = $("app-detail-links");
  const sourceUrl = safeHttpUrl(detail.source_url) || safeHttpUrl(app.source_url);
  if (linksEl && sourceUrl) {
    linksEl.textContent = "";
    const a = document.createElement("a");
    a.href = sourceUrl;
    a.target = "_blank";
    a.rel = "noopener noreferrer";
    a.textContent = "View source repository ↗";
    linksEl.append(a);
    linksEl.hidden = false;
  }
}

async function openAppDetail(app, triggerEl = null, { syncUrl = true, focusKey = null } = {}) {
  const dialog = $("app-detail-dialog");
  if (!dialog || !app) return;

  if (detailCopyTimer) {
    clearTimeout(detailCopyTimer);
    detailCopyTimer = null;
  }
  const copyLive = $("app-detail-copy-status");
  if (copyLive) copyLive.textContent = "";

  if (state.detailAppId !== app.id) {
    resetModalAlertTracking();
  }
  state.detailAppId = app.id;
  if (syncUrl) syncUrlFromState();

  const iconBox = $("app-detail-icon");
  if (iconBox) {
    iconBox.textContent = "";
    const built = buildAppIcon(app);
    iconBox.append(...built.childNodes);
  }

  const titleEl = $("app-detail-title");
  if (titleEl) titleEl.textContent = app.name || app.id;

  const curatedEl = $("app-detail-curated");
  if (curatedEl) curatedEl.hidden = !(app.curated || app.source === "flipware");

  renderDetailMeta(app);

  renderDetailScreenshots(app, app.screenshots);

  const descEl = $("app-detail-desc");
  if (descEl) {
    descEl.textContent = app.full_description || app.description || "No description provided.";
  }

  renderDetailChangelog(app.changelog);

  const linksEl = $("app-detail-links");
  if (linksEl) {
    const sourceUrl = safeHttpUrl(app.source_url);
    linksEl.textContent = "";
    if (sourceUrl) {
      const a = document.createElement("a");
      a.href = sourceUrl;
      a.target = "_blank";
      a.rel = "noopener noreferrer";
      a.textContent = "View source repository ↗";
      linksEl.append(a);
      linksEl.hidden = false;
    } else {
      linksEl.hidden = true;
    }
  }

  renderDetailModalActions(app);

  if (!isDialogOpen(dialog)) {
    dialog.hidden = false;
    detailDialogFocus.open(dialog, {
      trigger: triggerEl,
      focusKey: focusKey || `app:${app.id}:detail`,
    });
  }

  const closeBtn = $("app-detail-close");
  if (closeBtn) closeBtn.focus();

  if (app.uid && !state.catalogFallback) {
    const cached = state.detailCache.get(app.uid);
    if (cached) {
      applyDetailEnrichment(app, cached);
    } else {
      try {
        const res = await fetch(`/api/apps/detail/${encodeURIComponent(app.uid)}`);
        if (res.ok) {
          const detail = await res.json();
          state.detailCache.set(app.uid, detail);
          applyDetailEnrichment(app, detail);
        }
      } catch {
        // Keep short description on detail fetch error.
      }
    }
  }
}

function closeAppDetail({ syncUrl = true } = {}) {
  const dialog = $("app-detail-dialog");
  if (!dialog || !isDialogOpen(dialog)) return;
  if (detailCopyTimer) {
    clearTimeout(detailCopyTimer);
    detailCopyTimer = null;
  }
  const copyLive = $("app-detail-copy-status");
  if (copyLive) copyLive.textContent = "";
  resetModalAlertTracking();
  const errEl = $("app-detail-error");
  if (errEl) errEl.textContent = "";
  const errActionsEl = $("app-detail-error-actions");
  if (errActionsEl) {
    errActionsEl.textContent = "";
    errActionsEl.hidden = true;
  }
  state.detailAppId = null;
  if (syncUrl) syncUrlFromState();
  detailDialogFocus.close(dialog);
}

function setupDetailDialog() {
  const dialog = $("app-detail-dialog");
  const closeBtn = $("app-detail-close");
  if (!dialog) return;

  if (closeBtn) {
    closeBtn.addEventListener("click", () => closeAppDetail());
  }
  dialog.addEventListener("cancel", (e) => {
    e.preventDefault();
    closeAppDetail();
  });
  dialog.addEventListener("close", () => {
    state.detailAppId = null;
  });
  dialog.addEventListener("click", (e) => {
    if (e.target === dialog) closeAppDetail();
  });
  document.addEventListener("keydown", (e) => {
    if (e.defaultPrevented) return;
    if (e.key === "Escape" && isDialogOpen(dialog)) {
      if (remote?.modalOpen || isDialogOpen($("confirm-dialog"))) return;
      e.preventDefault();
      closeAppDetail();
    }
  });
}

function renderCatalogFailedStatus(message = "Couldn't load the app catalog.", level = "bad") {
  setStatus("catalog-status", message, level, {
    actions: [{ label: "Retry", onClick: () => loadCatalog() }],
  });
}

function renderEmptyStatus() {
  if (state.statusFilter === "updates") {
    if (state.catalogFailed) {
      renderCatalogFailedStatus(
        "App catalog is unavailable. Update checks require the online catalog.",
        "warn",
      );
      return;
    }
    setStatus("catalog-status", "All installed catalog apps are up to date.");
  } else if (state.statusFilter === "installed") {
    const counts = getStatusCounts();
    if (counts.installed > 0) {
      if (state.catalogFailed) {
        renderCatalogFailedStatus(
          "App catalog is unavailable. No installed apps match your search or selected category.",
          "warn",
        );
      } else {
        setStatus("catalog-status", "No installed apps match your search or selected category.");
      }
    } else if (state.catalogFailed) {
      renderCatalogFailedStatus(
        "App catalog is unavailable. No apps are installed on this Flipper's SD card yet.",
        "warn",
      );
    } else {
      setStatus("catalog-status", "No apps are installed on this Flipper's SD card yet.");
    }
  } else if (state.catalogFailed) {
    if (!$("catalog-status")?.querySelector('[data-focus-key="status:catalog-status:retry"]')) {
      renderCatalogFailedStatus();
    }
  } else {
    setStatus("catalog-status", "No apps match your search or selected category.");
  }
}

function nearestAppRowControl(list, rowIndex) {
  if (!list) return null;
  const rows = [...list.querySelectorAll(".app-row")];
  if (!rows.length) return null;
  const startIdx = rowIndex >= 0 ? Math.min(rowIndex, rows.length - 1) : 0;
  for (let offset = 0; offset < rows.length; offset++) {
    const indices = offset === 0 ? [startIdx] : [startIdx + offset, startIdx - offset];
    for (const idx of indices) {
      if (idx < 0 || idx >= rows.length) continue;
      for (const el of rows[idx].querySelectorAll("button, a[href]")) {
        if (isFocusable(el)) return el;
      }
    }
  }
  return null;
}

function appToolbarFallbacks() {
  return [document.querySelector(".status-filter-btn.active"), $("app-search")];
}

function renderApps({ patchMounted = false, updateChrome = true, announceDebounceMs = 300 } = {}) {
  cancelPendingSearchRender();
  const list = $("app-list");
  if (!list) return;
  const active = document.activeElement;
  const hadListFocus = Boolean(active && list.contains(active));
  const prevKey = hadListFocus ? captureFocusKey(list) : null;
  const prevRow = hadListFocus ? active.closest(".app-row") : null;
  const prevAppId = prevRow?.dataset?.appId || null;
  const prevRowIdx = prevRow ? [...list.querySelectorAll(".app-row")].indexOf(prevRow) : -1;

  const canRenderOfflineInstalled = canManageInstalledApps();
  if (!state.catalogLoaded && !canRenderOfflineInstalled) {
    if (list.children.length) list.replaceChildren();
    if (hadListFocus) restoreFocusKey(null, null, appToolbarFallbacks());
    return;
  }

  if (updateChrome) {
    renderStatusBar();
    renderCategoryFilters();
  }

  const pool = getActiveAppPool();
  if (!pool.length) {
    if (list.children.length) list.replaceChildren();
    announcePolite("");
    if (state.statusFilter === "installed" || state.statusFilter === "updates") {
      renderEmptyStatus();
    } else if (state.catalogFailed) {
      if (!$("catalog-status")?.querySelector('[data-focus-key="status:catalog-status:retry"]')) {
        renderCatalogFailedStatus();
      }
    } else if (!state.catalogLoaded) {
      // Keep loading banner while catalog fetch is still in flight.
    } else if (state.catalogFallback && state.catalogNotice) {
      setStatus("catalog-status", state.catalogNotice, "warn");
    } else if (state.upstreamDegraded && state.upstreamNotice) {
      setStatus("catalog-status", state.upstreamNotice, "warn");
    } else {
      setStatus(
        "catalog-status",
        "No release app catalog is published yet. Use the SDK rebuild panel below to compile any .fap for Flipware.",
      );
    }
    if (hadListFocus) restoreFocusKey(null, null, appToolbarFallbacks());
    return;
  }

  const filtered = filterApps(pool, {
    query: state.query,
    category: state.category,
    status: state.statusFilter,
    installedMap: state.installed,
  });
  const visible = sortApps(filtered, state.sortBy);
  if (!visible.length) {
    if (list.children.length) list.replaceChildren();
    announcePolite("");
    renderEmptyStatus();
    if (hadListFocus) restoreFocusKey(null, null, appToolbarFallbacks());
    return;
  }

  if (state.catalogFailed) {
    renderCatalogFailedStatus(
      "App catalog is unavailable. Showing installed apps from your Flipper's SD card.",
      "warn",
    );
  } else if (state.catalogFallback && state.catalogNotice) {
    setStatus("catalog-status", state.catalogNotice, "warn");
  } else if (state.upstreamDegraded && state.upstreamNotice) {
    setStatus("catalog-status", state.upstreamNotice, "warn");
  } else if (state.catalogLoaded) {
    setStatus("catalog-status", "");
  }

  const desiredNodes = [];
  const desiredSet = new Set();
  const needsPatch = [];

  for (const app of visible) {
    let row = rowCache.get(app.id);
    let isNew = false;
    if (!row) {
      row = renderAppRow(app);
      rowCache.set(app.id, row);
      isNew = true;
    }
    const wasMounted = row.parentNode === list;
    desiredNodes.push(row);
    desiredSet.add(row);
    if (!isNew && (patchMounted || !wasMounted)) {
      needsPatch.push(app);
    }
  }

  for (const child of [...list.children]) {
    if (!desiredSet.has(child)) {
      child.remove();
    }
  }

  if (list.children.length === 0) {
    const frag = document.createDocumentFragment();
    for (const row of desiredNodes) frag.append(row);
    list.append(frag);
  } else {
    let cursor = list.firstElementChild;
    for (const row of desiredNodes) {
      if (row === cursor) {
        cursor = cursor.nextElementSibling;
      } else {
        list.insertBefore(row, cursor);
      }
    }
  }

  for (const app of needsPatch) {
    patchAppRow(app.id, app);
  }

  if (hadListFocus) {
    const sameRow = prevAppId ? findAppRow(prevAppId) : null;
    restoreFocusKey(list, prevKey, [
      sameRow?.querySelector(".app-download") || null,
      nearestAppRowControl(list, prevRowIdx),
      ...appToolbarFallbacks(),
    ]);
  }

  const noun = visible.length === 1 ? "app" : "apps";
  const parts = [`Showing ${visible.length} ${noun}`];
  if (state.statusFilter === "installed") parts.push("installed");
  else if (state.statusFilter === "updates") parts.push("with updates available");
  if (state.category && state.category !== "All") parts.push(`in ${state.category}`);
  const q = state.query.trim();
  if (q) parts.push(`matching "${q}"`);
  announcePolite(parts.join(" "), { debounceMs: announceDebounceMs });
}

// ---- Catalog Loading -----------------------------------------------------

async function loadCatalogFromGitHub() {
  const res = await fetch(`https://api.github.com/repos/${REPO}/releases?per_page=30`, {
    headers: { accept: "application/vnd.github+json" },
  });
  if (!res.ok) throw new Error(`GitHub answered ${res.status}`);
  const releases = (await res.json()).filter((r) => r && !r.draft);
  const rel =
    releases.find(
      (r) => Array.isArray(r.assets) && r.assets.some((a) => isValidFapFile(a?.name)),
    ) ||
    releases.find(
      (r) => Array.isArray(r.assets) && r.assets.some((a) => a?.name === "catalog.json"),
    ) ||
    releases[0] ||
    null;

  const assets = Array.isArray(rel?.assets) ? rel.assets : [];
  const sdk =
    assets.find((a) => a && typeof a.name === "string" && SDK_ASSET_RE.test(a.name)) || null;
  const fapAssets = assets.filter((a) => a && isValidFapFile(a.name));
  const tag = rel?.tag_name || null;

  const apps = fapAssets.map((asset) => ({
    id: asset.name.replace(/\.fap$/i, ""),
    name: formatFallbackAppName(asset.name),
    category: inferFallbackCategory(asset.name),
    sd_category: "",
    version: "",
    api_version: "88.3",
    description: tag
      ? `Direct release asset from ${tag} (${asset.name}).`
      : `Direct release asset (${asset.name}).`,
    file: asset.name,
    size: Number(asset.size) || 0,
    download_url: safeHttpUrl(asset.browser_download_url),
    sha256: null,
    md5: null,
  }));

  return {
    tag,
    api_version: "88.3",
    sdk_asset: sdk ? sdk.name : null,
    sdk_url: safeHttpUrl(sdk?.browser_download_url),
    apps,
  };
}

async function loadCatalog() {
  if (state.catalogLoading) return;
  state.catalogLoading = true;
  const container = $("catalog-status")?.closest(".apps-panel") || $("catalog-status");
  return preserveFocus(
    container,
    async () => {
      setStatus("catalog-status", "Loading apps…");
      let siteError = null;
      try {
        const res = await fetch("/api/apps");
        if (!res.ok) {
          const why = (await res.json().catch(() => ({}))).error;
          throw new Error(why || `HTTP ${res.status}`);
        }
        const data = await res.json();
        state.tag = data.tag || null;
        state.apiVersion = data.api_version || "88.3";
        state.sdkAsset = data.sdk_asset || null;
        state.sdkUrl = data.sdk_url || null;
        rowCache.clear();
        state.apps = Array.isArray(data.apps) ? data.apps : [];
        state.catalogFailed = false;
        state.catalogFallback = false;
        state.catalogNotice = "";
        state.upstreamDegraded = Boolean(data.upstream_degraded);
        state.upstreamNotice = typeof data.upstream_notice === "string" ? data.upstream_notice : "";
        state.catalogLoaded = true;
        if (state.autoInstalledFilter && state.apps.length > 0) {
          state.statusFilter = "all";
          state.autoInstalledFilter = false;
          syncUrlFromState();
        }
        log(
          "info",
          `Loaded ${state.apps.length} catalog app(s) for ${state.tag || "untagged"} (API ${state.apiVersion})`,
        );
        renderSdkPanel();
        renderDeviceBar();
        renderApps();
        applyPendingAppFromUrl();
        if (state.session && state.device?.sdPresent) {
          await refreshInstalled();
        }
        return;
      } catch (e) {
        siteError = e;
        log("warn", "Loading /api/apps failed, falling back to GitHub Releases API: " + e.message);
      }

      try {
        const fallback = await loadCatalogFromGitHub();
        state.tag = fallback.tag;
        state.apiVersion = fallback.api_version || "88.3";
        state.sdkAsset = fallback.sdk_asset;
        state.sdkUrl = fallback.sdk_url;
        rowCache.clear();
        state.apps = fallback.apps;
        state.catalogFailed = false;
        state.catalogFallback = true;
        state.catalogNotice = fallback.tag
          ? `Loaded release ${fallback.tag} directly from GitHub. Direct USB install is temporarily unavailable — use Download .fap to install manually.`
          : "Loaded release info directly from GitHub. Direct USB install is temporarily unavailable — use Download .fap to install manually.";
        state.catalogLoaded = true;
        if (state.autoInstalledFilter && state.apps.length > 0) {
          state.statusFilter = "all";
          state.autoInstalledFilter = false;
          syncUrlFromState();
        }
        log(
          "info",
          `Loaded ${state.apps.length} fallback .fap asset(s) from GitHub release ${state.tag || "unknown"}`,
        );
        renderSdkPanel();
        renderDeviceBar();
        renderApps();
        applyPendingAppFromUrl();
        if (state.session && state.device?.sdPresent) {
          await refreshInstalled();
        }
      } catch (ghErr) {
        state.catalogFailed = true;
        log("error", `Loading catalog: ${siteError.message}; GitHub fallback: ${ghErr.message}`);
        if (canManageInstalledApps() && state.unlisted.length > 0 && state.statusFilter === "all") {
          state.statusFilter = "installed";
          state.autoInstalledFilter = true;
          syncUrlFromState();
          renderApps({ patchMounted: true });
        } else {
          renderCatalogFailedStatus();
          renderStatusBar();
          renderCategoryFilters();
        }
      }
    },
    { fallback: () => [$("app-search"), $("connect")] },
  ).finally(() => {
    state.catalogLoading = false;
  });
}

// ---- Copy SDK Command ----------------------------------------------------

function setupSdkCopy() {
  const btn = $("copy-sdk-btn");
  const cmd = $("sdk-command");
  const live = $("copy-sdk-status");
  if (!btn || !cmd) return;
  let timer = null;
  btn.addEventListener("click", async () => {
    const text = cmd.textContent.trim();
    if (!navigator.clipboard || typeof navigator.clipboard.writeText !== "function") {
      if (live) live.textContent = "Copy failed. Select and copy the command manually.";
      return;
    }
    try {
      await navigator.clipboard.writeText(text);
      btn.textContent = "Copied";
      if (live) live.textContent = "SDK rebuild command copied to clipboard";
      track("copy_command", { command: "sdk-rebuild" });
      if (timer) clearTimeout(timer);
      timer = setTimeout(() => {
        btn.textContent = "Copy";
        if (live) live.textContent = "";
      }, 1500);
    } catch {
      btn.textContent = "Copy";
      if (live) live.textContent = "Copy failed. Select and copy the command manually.";
    }
  });
}

// ---- Init ----------------------------------------------------------------

function init() {
  const connectBtn = $("connect");
  const disconnectBtn = $("disconnect");
  const liveScreenBtn = $("live-screen-btn");
  if (connectBtn) connectBtn.addEventListener("click", connect);
  if (disconnectBtn) disconnectBtn.addEventListener("click", () => disconnect({ manual: true }));
  remote = createLiveScreenController({
    autoStream: false,
    keyboardOnlyWhenModalOpen: true,
    triggerBtn: liveScreenBtn,
    fallbackFocusEl: () => [disconnectBtn, connectBtn],
    isBusy: () => queue.busy || state.connecting || state.launching.size > 0,
    log,
    onStateChange: renderDeviceBar,
  });
  if (liveScreenBtn) liveScreenBtn.addEventListener("click", () => remote.openModal(liveScreenBtn));

  const searchInput = $("app-search");
  if (searchInput) {
    searchInput.addEventListener("input", (e) => {
      state.query = e.target.value;
      syncUrlFromState();
      scheduleSearchRender();
    });
  }

  const sortSelect = $("app-sort");
  if (sortSelect) {
    sortSelect.addEventListener("change", (e) => {
      state.sortBy = VALID_SORTS.has(e.target.value) ? e.target.value : "popular";
      syncUrlFromState();
      renderApps({ updateChrome: false });
    });
  }

  const filterButtons = [...document.querySelectorAll(".category-btn")];
  for (const btn of filterButtons) {
    btn.addEventListener("click", () => {
      state.category = btn.dataset.category || "All";
      syncUrlFromState();
      renderApps();
    });
  }

  const statusButtons = [...document.querySelectorAll(".status-filter-btn")];
  for (const btn of statusButtons) {
    btn.addEventListener("click", () => {
      state.statusFilter = VALID_STATUSES.has(btn.dataset.status) ? btn.dataset.status : "all";
      state.pendingStatusFilter = null;
      state.autoInstalledFilter = false;
      syncUrlFromState();
      renderApps();
    });
  }

  const updateAllBtn = $("update-all-btn");
  if (updateAllBtn) {
    updateAllBtn.addEventListener("click", enqueueUpdateAll);
  }

  const cancelQueueBtn = $("cancel-queue-btn");
  if (cancelQueueBtn) {
    cancelQueueBtn.addEventListener("click", cancelAllAppJobs);
  }

  confirmAction = createConfirmModal({
    dialog: $("confirm-dialog"),
    titleEl: $("confirm-title"),
    messageEl: $("confirm-message"),
    cancelBtn: $("confirm-cancel"),
    okBtn: $("confirm-ok"),
    dialogFocus: confirmDialogFocus,
  });

  applyUrlStateFromLocation({ render: false });
  window.addEventListener("popstate", () => {
    applyUrlStateFromLocation({ render: true });
  });

  setupDetailDialog();
  setupSdkCopy();
  initLogToolbar({ filename: "flipware-apps-log.txt" });
  renderSdkPanel();
  renderDeviceBar();
  renderStatusBar();
  connection.bindLifecycle();
  loadCatalog();
  if (isWebSerialAvailable()) {
    tryAutoConnect();
  }

  window.addEventListener("beforeunload", (e) => {
    if (queue.busy) e.preventDefault();
  });
}

init();
