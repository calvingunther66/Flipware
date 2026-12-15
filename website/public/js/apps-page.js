// The /apps/ page: ABI-matched API 88.3 .fap catalog browser and Web Serial
// one-click SD card installer.
// SPDX-License-Identifier: GPL-3.0-or-later

import { WebSerialTransport, RpcSession, NoCliError } from "./flipper/rpc.js";
import { inspectDevice } from "./flipper/installer.js";
import { PackQueue } from "./flipper/packs.js";
import { safeHttpUrl } from "./url.js";
import {
  checkApiCompatibility,
  filterApps,
  scanInstalledApps,
  installApp,
} from "./flipper/apps.js";
import { transferFocus } from "./flipper/focus.js";
import { announcePolite, announceAssertive } from "./a11y-announce.js";
import { createProgressScheduler } from "./flipper/progress-scheduler.js";

const $ = (id) => document.getElementById(id);
const track = (name, params) => {
  if (window.gtag) window.gtag("event", name, params || {});
};

const REPO_RELEASES_BASE = "https://github.com/calvingunther66/Flipware/releases";

const state = {
  tag: null,
  apiVersion: "88.3",
  sdkAsset: null,
  sdkUrl: null,
  apps: [],
  catalogLoaded: false,
  query: "",
  category: "All",
  transport: null,
  session: null,
  device: null,
  connecting: false,
  installed: new Map(), // app.id -> { path, md5 }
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
  if (!state.tag || !app?.file) return "#";
  return `/api/apps/download/${encodeURIComponent(state.tag)}/${encodeURIComponent(app.file)}`;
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

async function disconnect(message = "") {
  queue.clearPending(new Error("The Flipper was disconnected."));
  const t = state.transport;
  const s = state.session;
  state.transport = null;
  state.session = null;
  state.device = null;
  state.installed = new Map();
  progressScheduler.cancelAll();
  state.progress.clear();
  if (s) {
    try {
      await s.stop();
    } catch {
      /* ignore */
    }
  }
  if (t) await t.close();
  if (message) setStatus("connect-status", message, "warn");
  else setStatus("connect-status", "");
  renderDeviceBar();
  renderApps();
}

async function refreshInstalled() {
  if (!state.session || !state.device?.sdPresent || !state.apps.length) return;
  try {
    state.installed = await scanInstalledApps(state.session, state.apps);
  } catch (e) {
    log("warn", "Could not scan installed apps: " + e.message);
  }
  renderApps();
}

async function connect() {
  if (state.connecting) return;
  setStatus("connect-status", "");
  let transport;
  try {
    transport = await WebSerialTransport.request();
  } catch (e) {
    if (e.name === "NotFoundError") return;
    log("error", e.message);
    setStatus("connect-status", "Couldn't open the list of USB devices: " + e.message, "bad");
    return;
  }
  await disconnect();
  state.connecting = true;
  renderDeviceBar();
  try {
    setStatus("connect-status", "Connecting…");
    await transport.open();
  } catch (e) {
    state.connecting = false;
    renderDeviceBar();
    log("error", `${e.name}: ${e.message}`);
    setStatus(
      "connect-status",
      "The Flipper's USB port is busy. Close qFlipper, lab.flipper.net and any other tab or app using it, then try again.",
      "bad",
    );
    return;
  }
  state.transport = transport;
  transport.onClose(() => {
    if (state.transport !== transport) return;
    queue.clearPending(new Error("The Flipper was disconnected."));
    state.transport = null;
    state.session = null;
    state.device = null;
    state.installed = new Map();
    progressScheduler.cancelAll();
    state.progress.clear();
    setStatus("connect-status", "The Flipper was disconnected.", "warn");
    renderDeviceBar();
    renderApps();
  });

  const session = new RpcSession(transport, { log });
  try {
    await session.start();
    const device = await inspectDevice(session, {
      protobuf: false,
      extStorage: true,
      intStorage: false,
      power: false,
      extFiles: false,
    });
    const installed = device.sdPresent && state.apps.length ? await scanInstalledApps(session, state.apps) : new Map();

    state.session = session;
    state.device = device;
    state.installed = installed;
    state.errors.clear();
    log("info", `Connected to ${device.name} (${device.firmware}, API ${device.api || "unknown"}, ${installed.size} installed catalog apps)`);
    setStatus("connect-status", "Connected.", "ok");
    track("apps_connect", { result: "ok", api: device.api || "unknown" });
  } catch (e) {
    log("error", e.stack || e.message);
    await disconnect();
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
  } finally {
    state.connecting = false;
    renderDeviceBar();
    renderApps();
  }
}

// ---- Install Action ------------------------------------------------------

function enqueueInstall(app) {
  if (!state.session || !state.device?.sdPresent) return;
  if (queue.has(app.id)) return;
  state.errors.delete(app.id);
  const label = app.name || app.id;
  if (queue.busy) {
    announcePolite(`${label} queued for install`);
  }
  queue
    .enqueue(app.id, "install", async () => {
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
        state.installed.set(app.id, { path: result.path, md5: result.md5 });
        announcePolite(`${label} installed`, { force: true });
        track("apps_install", { app: app.id, category: app.category, result: "ok" });
      } finally {
        progressScheduler.cancel(app.id);
      }
    })
    .catch((e) => {
      log("error", `Install ${app.file}: ${e.message}`);
      state.errors.set(app.id, e.message);
      announceAssertive(app.name ? `${app.name}: ${e.message}` : e.message);
      track("apps_install", { app: app.id, category: app.category, result: "error" });
    })
    .finally(() => {
      progressScheduler.cancel(app.id);
      state.progress.delete(app.id);
      renderDeviceBar();
      patchAppRow(app.id);
    });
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

function buildInstallButton(app) {
  const prog = state.progress.get(app.id);
  const isInstalled = state.installed.has(app.id);
  const btn = document.createElement("button");
  btn.type = "button";

  if (queue.isActive(app.id) && prog) {
    btn.className = "btn btn-sm app-install-btn";
    btn.disabled = true;
    btn.textContent = prog.stage;
  } else if (queue.isQueued(app.id)) {
    btn.className = "btn btn-sm app-install-btn";
    btn.disabled = true;
    btn.textContent = "Queued…";
  } else if (state.session && state.device && isInstalled) {
    btn.className = "btn btn-sm app-installed-btn";
    btn.disabled = true;
    btn.textContent = "Installed ✓";
  } else {
    btn.className = "btn primary btn-sm app-install-btn";
    btn.dataset.action = "install";
    btn.textContent = "Install to SD";
    const ready = Boolean(state.session && state.device?.sdPresent);
    btn.disabled = !ready;
    if (!state.session) {
      btn.title = "Connect your Flipper Zero over USB to install directly to SD";
    } else if (!state.device?.sdPresent) {
      btn.title = "Insert an SD card to install";
    }
    btn.addEventListener("click", () => enqueueInstall(app));
  }
  return btn;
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

  const title = document.createElement("h2");
  title.className = "app-title";
  title.textContent = app.name;

  const meta = document.createElement("span");
  meta.className = "app-meta";
  const parts = [
    app.category,
    app.version ? `v${app.version}` : "",
    `API ${app.api_version || state.apiVersion || "88.3"}`,
    app.size ? formatBytes(app.size) : "",
  ].filter(Boolean);
  meta.textContent = parts.join(" · ");

  head.append(title, meta);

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
    actions.append(buildInstallButton(app));
  }

  row.append(info, actions);
  return row;
}

function patchAppRow(appId) {
  const list = $("app-list");
  if (!list) return;
  const row = [...list.querySelectorAll("article[data-app-id]")].find((el) => el.dataset.appId === appId);
  const app = state.apps.find((a) => a.id === appId);
  if (!row || !app) return;

  const info = row.querySelector(".app-info");
  if (info) syncAppRowError(info, app);

  const actions = row.querySelector(".app-actions");
  if (!actions) return;
  const dl = actions.querySelector(".app-download");
  const oldBtn = actions.querySelector("button");

  if (!isWebSerialAvailable()) {
    if (oldBtn) {
      transferFocus(oldBtn, dl);
      oldBtn.remove();
    }
    return;
  }

  const newBtn = buildInstallButton(app);
  if (oldBtn) {
    if (newBtn.disabled) {
      transferFocus(oldBtn, dl);
      oldBtn.replaceWith(newBtn);
    } else {
      actions.append(newBtn);
      transferFocus(oldBtn, newBtn);
      oldBtn.remove();
    }
  } else {
    actions.append(newBtn);
  }
}

function renderApps() {
  const list = $("app-list");
  if (!list) return;
  list.textContent = "";
  if (!state.catalogLoaded) return;

  if (!state.apps.length) {
    announcePolite("");
    setStatus(
      "catalog-status",
      "No release app catalog is published yet. Use the SDK rebuild panel below to compile any .fap for Flipware.",
    );
    return;
  }

  const visible = filterApps(state.apps, { query: state.query, category: state.category });
  if (!visible.length) {
    announcePolite("");
    setStatus("catalog-status", "No apps match your search or selected category.");
    return;
  }

  setStatus("catalog-status", "");
  const frag = document.createDocumentFragment();
  for (const app of visible) frag.append(renderAppRow(app));
  list.append(frag);

  const noun = visible.length === 1 ? "app" : "apps";
  const parts = [`Showing ${visible.length} ${noun}`];
  if (state.category && state.category !== "All") parts.push(`in ${state.category}`);
  const q = state.query.trim();
  if (q) parts.push(`matching "${q}"`);
  announcePolite(parts.join(" "), { debounceMs: 300 });
}

// ---- Catalog Loading -----------------------------------------------------

async function loadCatalog() {
  setStatus("catalog-status", "Loading apps…");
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
    state.catalogLoaded = true;
    log("info", `Loaded ${state.apps.length} catalog app(s) for ${state.tag || "untagged"} (API ${state.apiVersion})`);
    renderSdkPanel();
    renderDeviceBar();
    renderApps();
    if (state.session && state.device?.sdPresent) {
      await refreshInstalled();
    }
  } catch (e) {
    log("error", "Loading catalog: " + e.message);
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
  if (disconnectBtn) disconnectBtn.addEventListener("click", () => disconnect());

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

  setupSdkCopy();
  renderSdkPanel();
  renderDeviceBar();
  loadCatalog();

  window.addEventListener("beforeunload", (e) => {
    if (queue.busy) e.preventDefault();
  });
}

init();
