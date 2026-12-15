// The /apps/ page: ABI-matched API 88.3 .fap catalog browser and Web Serial
// one-click SD card installer, updater, and uninstaller.
// SPDX-License-Identifier: GPL-3.0-or-later

import { WebSerialTransport, NoCliError } from "./flipper/rpc.js";
import { FlipperConnection, describePortOpenError } from "./flipper/connection.js";
import { inspectDevice } from "./flipper/installer.js";
import { PackQueue } from "./flipper/packs.js";
import { safeHttpUrl } from "./url.js";
import { REPO } from "./releases-api.js";
import {
  checkApiCompatibility,
  filterApps,
  getAppStatus,
  isValidFapFile,
  scanInstalledApps,
  installApp,
  uninstallApp,
} from "./flipper/apps.js";
import { transferFocus } from "./flipper/focus.js";
import { announcePolite, announceAssertive } from "./a11y-announce.js";
import { createProgressScheduler } from "./flipper/progress-scheduler.js";

const $ = (id) => document.getElementById(id);
const track = (name, params) => {
  if (window.gtag) window.gtag("event", name, params || {});
};

const REPO_RELEASES_BASE = "https://github.com/calvingunther66/Flipware/releases";
const SDK_ASSET_RE = /^flipper-z-f7-sdk-[A-Za-z0-9._-]+\.zip$/;

const state = {
  tag: null,
  apiVersion: "88.3",
  sdkAsset: null,
  sdkUrl: null,
  apps: [],
  catalogLoaded: false,
  catalogFallback: false,
  catalogNotice: "",
  query: "",
  category: "All",
  statusFilter: "all", // "all" | "installed" | "updates"
  transport: null,
  session: null,
  device: null,
  connecting: false,
  reconnecting: false,
  updatingAll: false,
  installed: new Map(), // app.id -> { path, md5, status }
  progress: new Map(), // app.id -> { stage, percent }
  errors: new Map(), // app.id -> string
};

const prevQueueState = new Map();
function onQueueChange() {
  const next = new Map();
  if (queue.active?.packId) next.set(queue.active.packId, "active");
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

function setStatus(id, text, kind = "") {
  const el = $(id);
  if (!el) return;
  el.textContent = text;
  el.className = "status" + (kind ? " " + kind : "");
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
  if (!state.tag || !app?.file) return "#";
  return `/api/apps/download/${encodeURIComponent(state.tag)}/${encodeURIComponent(app.file)}`;
}

function inferFallbackCategory(fileName) {
  const lower = String(fileName || "").toLowerCase();
  if (lower.includes("subghz") || lower.includes("sub_ghz")) return "Sub-GHz";
  if (lower.includes("nfc") || lower.includes("rfid")) return "NFC";
  if (lower.includes("ir_") || lower.includes("infrared") || lower.includes("remote")) return "Infrared";
  if (lower.includes("uart") || lower.includes("gpio") || lower.includes("esp") || lower.includes("i2c")) return "GPIO";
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
  for (const app of state.apps) {
    const st = getAppStatus(app, state.installed);
    if (st !== "available") installed++;
    if (st === "outdated") updates++;
  }
  return { total: state.apps.length, installed, updates };
}

function syncStatusFilterButtons() {
  const buttons = [...document.querySelectorAll(".status-filter-btn")];
  const counts = getStatusCounts();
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
  if (!bar) return;

  const connected = Boolean(state.session && state.device && state.catalogLoaded && !state.catalogFallback);
  if (!connected) {
    if (!bar.hidden) {
      const activeEl = document.activeElement;
      if (activeEl && bar.contains(activeEl)) {
        const fallback = !$("connect")?.hidden ? $("connect") : $("app-search");
        transferFocus(activeEl, fallback);
      }
      bar.hidden = true;
    }
    if (updateAllBtn) updateAllBtn.hidden = true;
    return;
  }

  bar.hidden = false;
  syncStatusFilterButtons();

  if (!updateAllBtn) return;
  const counts = getStatusCounts();
  const outdatedApps = state.apps.filter((app) => getAppStatus(app, state.installed) === "outdated");
  const hasUnqueuedOutdated = outdatedApps.some((app) => !queue.has(app.id));
  const shouldShow = Boolean(state.device?.sdPresent) && (counts.updates > 0 || state.updatingAll);

  if (!shouldShow) {
    if (!updateAllBtn.hidden) {
      const activeFilter = document.querySelector(".status-filter-btn.active") || $("app-search");
      transferFocus(updateAllBtn, activeFilter);
      updateAllBtn.hidden = true;
    }
    return;
  }

  updateAllBtn.hidden = false;
  const shouldDisable = state.updatingAll || !state.device?.sdPresent || counts.updates === 0 || !hasUnqueuedOutdated;
  if (shouldDisable && document.activeElement === updateAllBtn) {
    const activeFilter = document.querySelector(".status-filter-btn.active") || $("app-search");
    transferFocus(updateAllBtn, activeFilter);
  }
  updateAllBtn.disabled = shouldDisable;
  updateAllBtn.textContent = state.updatingAll ? "Updating…" : `Update all (${counts.updates})`;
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

    if (disconnectBtn) {
      disconnectBtn.hidden = false;
      disconnectBtn.disabled = queue.busy;
    }
    transferFocus(connectBtn, disconnectBtn);
    if (connectBtn) connectBtn.hidden = true;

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
    transferFocus(disconnectBtn, connectBtn);
  } else {
    summary.append("No Flipper connected", sep(), "Plug in over USB to install apps straight to your SD card");
    if (connectBtn) {
      connectBtn.hidden = false;
      connectBtn.disabled = false;
      if (state.connecting) connectBtn.setAttribute("aria-disabled", "true");
      else connectBtn.removeAttribute("aria-disabled");
      connectBtn.textContent = state.connecting ? "Connecting…" : "Connect";
    }
    transferFocus(disconnectBtn, connectBtn);
  }
  if (disconnectBtn) disconnectBtn.hidden = true;
}

function clearSessionState() {
  state.transport = null;
  state.session = null;
  state.device = null;
  state.installed = new Map();
  state.statusFilter = "all";
  state.updatingAll = false;
  progressScheduler.cancelAll();
  state.progress.clear();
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
  },
  onConnected: async ({ session, transport, auto }) => {
    const device = await inspectDevice(session, {
      protobuf: false,
      extStorage: true,
      intStorage: false,
      power: false,
      extFiles: false,
    });
    const installed =
      device.sdPresent && state.apps.length && !state.catalogFallback
        ? await scanInstalledApps(session, state.apps)
        : new Map();

    state.transport = transport;
    state.session = session;
    state.device = device;
    state.installed = installed;
    state.errors.clear();

    const outdatedCount = [...installed.values()].filter((e) => e.status === "outdated").length;
    log(
      "info",
      `Connected to ${device.name} (${device.firmware}, API ${device.api || "unknown"}, ${installed.size} installed catalog apps, ${outdatedCount} outdated)`,
    );
    setStatus("connect-status", auto ? "Auto-connected via USB." : "Connected.", "ok");
    track("apps_connect", { result: "ok", api: device.api || "unknown" });
    renderDeviceBar();
    renderStatusBar();
    renderApps();
  },
  onBeforeDisconnect: async () => {
    queue.clearPending(new Error("The Flipper was disconnected."));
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
    renderStatusBar();
    renderApps();
  },
});

async function disconnect({ manual = true } = {}) {
  await connection.disconnect({ manual, reason: manual ? "manual" : "teardown" });
}

async function tryAutoConnect() {
  const res = await connection.tryAutoReconnect();
  if (!res.ok && !connection.connected && $("connect-status")?.textContent === "Reconnecting to Flipper…") {
    setStatus("connect-status", "");
  }
  renderDeviceBar();
  renderStatusBar();
  return res.ok;
}

async function refreshInstalled() {
  if (!state.session || !state.device?.sdPresent || !state.apps.length || state.catalogFallback) return;
  try {
    state.installed = await scanInstalledApps(state.session, state.apps);
  } catch (e) {
    log("warn", "Could not scan installed apps: " + e.message);
  }
  renderStatusBar();
  renderApps();
}

async function connect() {
  if (state.connecting) return;
  setStatus("connect-status", "");
  const res = await connection.connect();
  if (res.ok || res.cancelled) {
    renderDeviceBar();
    renderStatusBar();
    return;
  }
  const e = res.error;
  if (res.stage === "request") {
    setStatus("connect-status", "Couldn't open the list of USB devices: " + e.message, "bad");
  } else if (res.stage === "open") {
    setStatus("connect-status", describePortOpenError(e), "bad");
  } else {
    clearSessionState();
    if (e instanceof NoCliError) {
      setStatus(
        "connect-status",
        "The Flipper didn't answer. If it has a PIN, unlock it, then connect again. If it's on a screen that uses USB (like Bad USB or U2F), go back to the desktop first.",
        "bad",
      );
      track("apps_connect", { result: "no_answer" });
    } else {
      setStatus("connect-status", "Connecting failed: " + e.message, "bad");
      track("apps_connect", { result: "error" });
    }
  }
  renderDeviceBar();
  renderStatusBar();
  renderApps();
}

// ---- Install / Update / Uninstall Actions --------------------------------

function reconcileRowAfterAction(appId) {
  const app = state.apps.find((a) => a.id === appId);
  if (!app) return;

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

  const list = $("app-list");
  if (list && list.children.length === 0) {
    renderEmptyStatus();
  }
}

function enqueueInstall(app, { action = "install", announce = true } = {}) {
  if (!state.session || !state.device?.sdPresent || state.catalogFallback) {
    return Promise.resolve({ ok: false, skipped: true });
  }
  if (queue.has(app.id)) {
    return Promise.resolve({ ok: false, skipped: true });
  }
  state.errors.delete(app.id);
  const label = app.name || app.file || app.id;
  if (queue.busy && announce) {
    announcePolite(`${label} queued for ${action === "update" ? "update" : "install"}`);
  }
  let ok = false;
  return queue
    .enqueue(app.id, action, async () => {
      renderDeviceBar();
      try {
        const result = await installApp(state.session, app, {
          fetchBinary: async (item) => {
            const res = await fetch(downloadUrlFor(item));
            if (!res.ok) {
              const why = (await res.json().catch(() => ({}))).error;
              throw new Error(why || `Download failed (HTTP ${res.status})`);
            }
            return new Uint8Array(await res.arrayBuffer());
          },
          onProgress: (p) => {
            state.progress.set(app.id, p);
            progressScheduler.schedule(app.id, p);
            if (p?.stage) {
              announcePolite(app.name ? `${app.name}: ${p.stage}` : p.stage, { throttleMs: 1000 });
            }
          },
          log,
        });
        state.installed.set(app.id, { path: result.path, md5: result.md5, status: "installed" });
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
      }
    })
    .then(() => ({ ok }))
    .catch((e) => {
      log("error", `${action === "update" ? "Update" : "Install"} ${app.file}: ${e.message}`);
      state.errors.set(app.id, e.message);
      announceAssertive(app.name ? `${app.name}: ${e.message}` : e.message);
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
  if (!state.session || !state.device?.sdPresent || state.catalogFallback) {
    return Promise.resolve({ ok: false, skipped: true });
  }
  state.errors.delete(app.id);
  let ok = false;
  return queue
    .enqueue(app.id, "uninstall", async () => {
      renderDeviceBar();
      try {
        await uninstallApp(state.session, app, {
          onProgress: (p) => {
            state.progress.set(app.id, p);
            progressScheduler.schedule(app.id, p);
          },
          log,
        });
        state.installed.delete(app.id);
        ok = true;
        announcePolite(`${app.name || app.file} uninstalled.`, { force: true });
        track("apps_uninstall", { app: app.id, category: app.category, result: "ok" });
      } finally {
        progressScheduler.cancel(app.id);
      }
    })
    .then(() => ({ ok }))
    .catch((e) => {
      log("error", `Uninstall ${app.file}: ${e.message}`);
      state.errors.set(app.id, e.message);
      announceAssertive(app.name ? `${app.name}: ${e.message}` : e.message);
      track("apps_uninstall", { app: app.id, category: app.category, result: "error" });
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

async function enqueueUpdateAll() {
  if (state.updatingAll || !state.session || !state.device?.sdPresent || state.catalogFallback) return;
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
  const failCount = targets.length - okCount;
  if (failCount === 0) {
    const noun = okCount === 1 ? "app" : "apps";
    announcePolite(`Updated ${okCount} ${noun}.`, { force: true });
  } else {
    announceAssertive(`Updated ${okCount} of ${targets.length} apps; ${failCount} failed.`);
  }
}

// ---- App List Rendering --------------------------------------------------

function syncAppRowError(info, app) {
  const errMsg = state.errors.get(app.id);
  let errEl = info.querySelector(".app-error");
  if (errMsg) {
    if (!errEl) {
      errEl = document.createElement("p");
      errEl.className = "status bad app-error";
      info.append(errEl);
    }
    errEl.textContent = errMsg;
  } else if (errEl) {
    errEl.remove();
  }
}

function syncAppRowBadge(titleRow, app) {
  if (!titleRow) return;
  let badge = titleRow.querySelector(".app-badge");
  const connected = Boolean(state.session && state.device && !state.catalogFallback);
  const status = connected ? getAppStatus(app, state.installed) : "available";

  if (status === "outdated") {
    if (!badge) {
      badge = document.createElement("span");
      titleRow.append(badge);
    }
    badge.className = "app-badge app-badge-update";
    badge.textContent = "Update available";
  } else if (status === "installed") {
    if (!badge) {
      badge = document.createElement("span");
      titleRow.append(badge);
    }
    badge.className = "app-badge app-badge-installed";
    badge.textContent = "Installed";
  } else if (badge) {
    badge.remove();
  }
}

function buildInstallButton(app) {
  const prog = state.progress.get(app.id);
  const status = getAppStatus(app, state.installed);
  const appName = app.name || app.id || app.file;

  if (queue.isActive(app.id) && prog) {
    const btn = document.createElement("button");
    btn.type = "button";
    btn.className = "btn btn-sm app-install-btn";
    btn.disabled = true;
    btn.textContent = prog.stage;
    return [btn];
  }

  if (queue.isQueued(app.id)) {
    const btn = document.createElement("button");
    btn.type = "button";
    btn.className = "btn btn-sm app-install-btn";
    btn.disabled = true;
    btn.textContent = "Queued…";
    return [btn];
  }

  if (state.session && state.device && !state.catalogFallback && status === "outdated") {
    const uninstallBtn = document.createElement("button");
    uninstallBtn.type = "button";
    uninstallBtn.className = "btn btn-sm app-uninstall-btn";
    uninstallBtn.dataset.action = "uninstall";
    uninstallBtn.textContent = "Uninstall";
    if (appName) uninstallBtn.setAttribute("aria-label", `Uninstall ${appName}`);
    uninstallBtn.disabled = !state.device?.sdPresent;
    uninstallBtn.addEventListener("click", () => enqueueUninstall(app));

    const updateBtn = document.createElement("button");
    updateBtn.type = "button";
    updateBtn.className = "btn primary btn-sm app-install-btn";
    updateBtn.dataset.action = "update";
    updateBtn.textContent = "Update";
    if (appName) updateBtn.setAttribute("aria-label", `Update ${appName}`);
    updateBtn.disabled = !state.device?.sdPresent;
    updateBtn.addEventListener("click", () => enqueueInstall(app, { action: "update" }));

    return [uninstallBtn, updateBtn];
  }

  if (state.session && state.device && !state.catalogFallback && status === "installed") {
    const uninstallBtn = document.createElement("button");
    uninstallBtn.type = "button";
    uninstallBtn.className = "btn btn-sm app-uninstall-btn";
    uninstallBtn.dataset.action = "uninstall";
    uninstallBtn.textContent = "Uninstall";
    if (appName) uninstallBtn.setAttribute("aria-label", `Uninstall ${appName}`);
    uninstallBtn.disabled = !state.device?.sdPresent;
    uninstallBtn.addEventListener("click", () => enqueueUninstall(app));
    return [uninstallBtn];
  }

  const btn = document.createElement("button");
  btn.type = "button";
  btn.className = "btn primary btn-sm app-install-btn";
  btn.dataset.action = "install";
  btn.textContent = "Install to SD";
  const ready = Boolean(state.session && state.device?.sdPresent && !state.catalogFallback);
  btn.disabled = !ready;
  if (state.catalogFallback) {
    btn.title = "USB install requires the /api/apps Worker proxy";
  } else if (!state.session) {
    btn.title = "Connect your Flipper Zero over USB to install directly to SD";
  } else if (!state.device?.sdPresent) {
    btn.title = "Insert an SD card to install";
  }
  btn.addEventListener("click", () => enqueueInstall(app, { action: "install" }));
  return [btn];
}

function findAppRow(appId) {
  const list = $("app-list");
  if (!list) return null;
  for (const el of list.children) {
    if (el.dataset?.appId === appId) return el;
  }
  return null;
}

function updateAppProgress(appId) {
  const prog = state.progress.get(appId);
  if (!queue.isActive(appId) || !prog) return;
  const row = findAppRow(appId);
  if (!row) return;
  const btn = row.querySelector(".app-install-btn");
  if (!btn) return;
  const dl = row.querySelector(".app-download");
  transferFocus(btn, dl);
  btn.disabled = true;
  btn.className = "btn btn-sm app-install-btn";
  if (btn.dataset.action) delete btn.dataset.action;
  btn.textContent = prog.stage;
}

function renderAppRow(app) {
  const row = document.createElement("article");
  row.className = "app-row";
  row.dataset.category = app.category || "";
  row.dataset.appId = app.id || "";

  const info = document.createElement("div");
  info.className = "app-info";

  const head = document.createElement("div");
  head.className = "app-head";

  const titleRow = document.createElement("div");
  titleRow.className = "app-title-row";

  const title = document.createElement("h2");
  title.className = "app-title";
  title.textContent = app.name;

  titleRow.append(title);
  syncAppRowBadge(titleRow, app);

  const meta = document.createElement("span");
  meta.className = "app-meta";
  const parts = [
    app.category,
    app.version ? `v${app.version}` : "",
    `API ${app.api_version || state.apiVersion || "88.3"}`,
    app.size ? formatBytes(app.size) : "",
  ].filter(Boolean);
  meta.textContent = parts.join(" · ");

  head.append(titleRow, meta);

  const desc = document.createElement("p");
  desc.className = "app-desc";
  desc.textContent = app.description || "";

  info.append(head, desc);
  syncAppRowError(info, app);

  const actions = document.createElement("div");
  actions.className = "app-actions";

  const dl = document.createElement("a");
  dl.className = "app-download";
  dl.href = downloadUrlFor(app);
  dl.download = app.file || "";
  dl.textContent = "Download .fap";
  const appName = app.name || app.id || app.file;
  if (appName) dl.setAttribute("aria-label", `Download .fap for ${appName}`);
  dl.addEventListener("click", () => track("apps_download", { app: app.id, category: app.category }));
  actions.append(dl);

  if (isWebSerialAvailable()) {
    actions.append(...buildInstallButton(app));
  }

  row.append(info, actions);
  return row;
}

function patchAppRow(appId) {
  const row = findAppRow(appId);
  const app = state.apps.find((a) => a.id === appId);
  if (!row || !app) return;

  const info = row.querySelector(".app-info");
  if (info) {
    syncAppRowBadge(info.querySelector(".app-title-row"), app);
    syncAppRowError(info, app);
  }

  const actions = row.querySelector(".app-actions");
  if (!actions) return;
  const dl = actions.querySelector(".app-download");
  const oldBtns = [...actions.querySelectorAll("button")];
  const focusedBtn = oldBtns.find((b) => b === document.activeElement) || null;

  if (!isWebSerialAvailable()) {
    if (focusedBtn) transferFocus(focusedBtn, dl);
    for (const b of oldBtns) b.remove();
    return;
  }

  const newBtns = buildInstallButton(app);
  const firstEnabled = newBtns.find((b) => !b.disabled) || null;

  if (focusedBtn && !firstEnabled) {
    transferFocus(focusedBtn, dl);
    for (const b of oldBtns) b.remove();
    actions.append(...newBtns);
    return;
  }

  actions.append(...newBtns);
  if (focusedBtn && firstEnabled) {
    transferFocus(focusedBtn, firstEnabled);
  }
  for (const b of oldBtns) b.remove();
}

function renderEmptyStatus() {
  if (state.statusFilter === "updates") {
    setStatus("catalog-status", "All installed catalog apps are up to date.");
  } else if (state.statusFilter === "installed") {
    setStatus("catalog-status", "No catalog apps are installed on this Flipper yet.");
  } else {
    setStatus("catalog-status", "No apps match your search or selected category.");
  }
}

function renderApps() {
  const list = $("app-list");
  if (!list) return;
  list.textContent = "";
  if (!state.catalogLoaded) return;

  renderStatusBar();

  if (!state.apps.length) {
    announcePolite("");
    if (state.catalogFallback && state.catalogNotice) {
      setStatus("catalog-status", state.catalogNotice, "warn");
    } else {
      setStatus(
        "catalog-status",
        "No release app catalog is published yet. Use the SDK rebuild panel below to compile any .fap for Flipware.",
      );
    }
    return;
  }

  const visible = filterApps(state.apps, {
    query: state.query,
    category: state.category,
    status: state.statusFilter,
    installedMap: state.installed,
  });
  if (!visible.length) {
    announcePolite("");
    renderEmptyStatus();
    return;
  }

  if (state.catalogFallback && state.catalogNotice) {
    setStatus("catalog-status", state.catalogNotice, "warn");
  } else {
    setStatus("catalog-status", "");
  }

  const frag = document.createDocumentFragment();
  for (const app of visible) frag.append(renderAppRow(app));
  list.append(frag);

  const noun = visible.length === 1 ? "app" : "apps";
  const parts = [`Showing ${visible.length} ${noun}`];
  if (state.statusFilter === "installed") parts.push("installed");
  else if (state.statusFilter === "updates") parts.push("with updates available");
  if (state.category && state.category !== "All") parts.push(`in ${state.category}`);
  const q = state.query.trim();
  if (q) parts.push(`matching "${q}"`);
  announcePolite(parts.join(" "), { debounceMs: 300 });
}

// ---- Catalog Loading -----------------------------------------------------

async function loadCatalogFromGitHub() {
  const res = await fetch(`https://api.github.com/repos/${REPO}/releases?per_page=30`, {
    headers: { accept: "application/vnd.github+json" },
  });
  if (!res.ok) throw new Error(`GitHub answered ${res.status}`);
  const releases = (await res.json()).filter((r) => r && !r.draft);
  const rel =
    releases.find((r) => Array.isArray(r.assets) && r.assets.some((a) => isValidFapFile(a?.name))) ||
    releases.find((r) => Array.isArray(r.assets) && r.assets.some((a) => a?.name === "catalog.json")) ||
    releases[0] ||
    null;

  const assets = Array.isArray(rel?.assets) ? rel.assets : [];
  const sdk = assets.find((a) => a && typeof a.name === "string" && SDK_ASSET_RE.test(a.name)) || null;
  const fapAssets = assets.filter((a) => a && isValidFapFile(a.name));
  const tag = rel?.tag_name || null;

  const apps = fapAssets.map((asset) => ({
    id: asset.name.replace(/\.fap$/i, ""),
    name: formatFallbackAppName(asset.name),
    category: inferFallbackCategory(asset.name),
    sd_category: "",
    version: "",
    api_version: "88.3",
    description: tag ? `Direct release asset from ${tag} (${asset.name}).` : `Direct release asset (${asset.name}).`,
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
    state.apps = Array.isArray(data.apps) ? data.apps : [];
    state.catalogFallback = false;
    state.catalogNotice = "";
    state.catalogLoaded = true;
    log("info", `Loaded ${state.apps.length} catalog app(s) for ${state.tag || "untagged"} (API ${state.apiVersion})`);
    renderSdkPanel();
    renderDeviceBar();
    renderStatusBar();
    renderApps();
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
    state.apps = fallback.apps;
    state.catalogFallback = true;
    state.catalogNotice = fallback.tag
      ? `Loaded release ${fallback.tag} directly from GitHub because /api/apps is unavailable. Direct .fap downloads work; USB install requires the /api/apps Worker proxy.`
      : "Loaded release info directly from GitHub because /api/apps is unavailable. USB install requires the /api/apps Worker proxy.";
    state.catalogLoaded = true;
    log("info", `Loaded ${state.apps.length} fallback .fap asset(s) from GitHub release ${state.tag || "unknown"}`);
    renderSdkPanel();
    renderDeviceBar();
    renderStatusBar();
    renderApps();
  } catch (ghErr) {
    log("error", `Loading catalog: ${siteError.message}; GitHub fallback: ${ghErr.message}`);
    setStatus("catalog-status", "Couldn't load the app catalog. Try reloading in a moment.", "bad");
  }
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
  if (connectBtn) connectBtn.addEventListener("click", connect);
  if (disconnectBtn) disconnectBtn.addEventListener("click", () => disconnect({ manual: true }));

  const searchInput = $("app-search");
  if (searchInput) {
    searchInput.addEventListener("input", (e) => {
      state.query = e.target.value;
      renderApps();
    });
  }

  const filterButtons = [...document.querySelectorAll(".category-btn")];
  for (const btn of filterButtons) {
    btn.addEventListener("click", () => {
      state.category = btn.dataset.category || "All";
      for (const b of filterButtons) {
        const active = b === btn;
        b.classList.toggle("active", active);
        b.setAttribute("aria-pressed", String(active));
      }
      renderApps();
    });
  }

  const statusButtons = [...document.querySelectorAll(".status-filter-btn")];
  for (const btn of statusButtons) {
    btn.addEventListener("click", () => {
      state.statusFilter = btn.dataset.status || "all";
      syncStatusFilterButtons();
      renderApps();
    });
  }

  const updateAllBtn = $("update-all-btn");
  if (updateAllBtn) {
    updateAllBtn.addEventListener("click", enqueueUpdateAll);
  }

  setupSdkCopy();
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
