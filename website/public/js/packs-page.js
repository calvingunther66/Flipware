// The /asset-packs/ page: catalog browser, preview carousels, and Web Serial
// asset pack installer/updater/remover.
// SPDX-License-Identifier: GPL-3.0-or-later

import { WebSerialTransport, RpcError } from "./flipper/rpc.js";
import { FlipperConnection, clearStaleReconnectStatus } from "./flipper/connection.js";
import { inspectDevice } from "./flipper/installer.js";
import { createLiveScreenController } from "./flipper/remote.js";
import { safeHttpUrl } from "./url.js";
import {
  supportsTarExtract,
  readInstalledManifests,
  getPackStatus,
  getPackTarFile,
  getPackZipFile,
  installPack,
  removePack,
  PackQueue,
  PackError,
  createAbortError,
  isAbortError,
  throwIfAborted,
  sortPacks,
  filterPacks,
} from "./flipper/packs.js";
import {
  transferFocus,
  captureFocusKey,
  restoreFocusKey,
  isFocusable,
  preserveFocus,
  createDialogFocus,
  setBusyButtonState,
  setHiddenWithFocus,
} from "./flipper/focus.js";
import { createConfirmModal } from "./flipper/confirm-modal.js";
import { announcePolite, announceAssertive } from "./a11y-announce.js";
import { createProgressScheduler } from "./flipper/progress-scheduler.js";
import { initLogToolbar } from "./log-toolbar.js";
import { setStatus, renderConnectError } from "./status-banner.js";
import {
  getCatalogBadge,
  getCatalogCardActionState,
  getCatalogConnectState,
  getCatalogQueuedCancelState,
} from "./flipper/catalog-actions.js";

const pageDocument = typeof document !== "undefined" ? document : null;
const $ = (id) => document.getElementById(id);
const track = (name, params) => {
  if (window.gtag) window.gtag("event", name, params || {});
};

const state = {
  packs: [],
  catalogLoaded: false,
  catalogLoading: false,
  query: "",
  sort: "new-updates",
  filter: "all",
  transport: null,
  session: null,
  device: null,
  protoVersion: null,
  supportsTar: false,
  installed: new Map(), // packId -> { sha256, folders }
  connecting: false,
  reconnecting: false,
  slideIndex: new Map(), // packId -> number
  progress: new Map(), // packId -> { stage, percent }
  errors: new Map(), // packId -> string | { message, action }
};

let remote = null;
const cardCache = new Map(); // packId -> article.pack-card
const packById = new Map(); // packId -> pack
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
    if (typeof document === "undefined" || (pageDocument && document !== pageDocument)) return;
    renderCards({ announceDebounceMs: SEARCH_ANNOUNCE_DEBOUNCE_MS });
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
      patchPackCard(id);
    }
  }
  prevQueueState.clear();
  for (const [k, v] of next) prevQueueState.set(k, v);
  renderDeviceBar();
  renderQueueControls();
  if (!queue.busy && remote) remote.resumeAfterBusy();
}

const confirmDialogFocus = createDialogFocus({
  container: () => $("packs-grid"),
  fallback: () => packToolbarFallbacks(),
});

let confirmAction = () => Promise.resolve(false);
let queueCancelling = false;

function renderQueueControls() {
  const cancelQueueBtn = $("cancel-queue-btn");
  if (!cancelQueueBtn) return;
  if (!queue.active?.cancelling) {
    queueCancelling = false;
  }
  const allCancelling = Boolean(queue.active?.cancelling && queue.pending.length === 0);
  const show = queue.totalCount > 1 || (queueCancelling && allCancelling);
  if (!show) {
    setHiddenWithFocus(cancelQueueBtn, true, packToolbarFallbacks);
    setBusyButtonState(cancelQueueBtn, false);
    cancelQueueBtn.textContent = "Cancel queue";
    return;
  }
  cancelQueueBtn.hidden = false;
  setBusyButtonState(cancelQueueBtn, allCancelling);
  cancelQueueBtn.textContent = allCancelling ? "Cancelling…" : "Cancel queue";
}

const queue = new PackQueue({
  onChange: onQueueChange,
});

const progressScheduler = createProgressScheduler((packId) => {
  updatePackProgress(packId);
});

function log(level, msg) {
  const el = $("log");
  if (!el) return;
  const line = `[${new Date().toISOString().slice(11, 19)}] ${level}: ${msg}\n`;
  el.textContent += line;
}

function formatBytes(n) {
  if (!Number.isFinite(n) || n <= 0) return "0 MB";
  if (n >= 1073741824) return (n / 1073741824).toFixed(1) + " GB";
  return (n / 1048576).toFixed(1) + " MB";
}

function formatDate(unixSec) {
  if (!unixSec) return "";
  const d = new Date(unixSec * 1000);
  if (Number.isNaN(d.getTime())) return "";
  return d.toLocaleDateString(undefined, { year: "numeric", month: "short", day: "numeric" });
}

function formatCounts(stats) {
  if (!stats) return "";
  const parts = [];
  if (stats.anims > 0) parts.push(`${stats.anims} animation${stats.anims === 1 ? "" : "s"}`);
  if (stats.icons > 0) parts.push(`${stats.icons} icon${stats.icons === 1 ? "" : "s"}`);
  const fontCount = Array.isArray(stats.fonts) ? stats.fonts.length : Number(stats.fonts) || 0;
  if (fontCount > 0) parts.push(`${fontCount} font${fontCount === 1 ? "" : "s"}`);
  const passportCount = Array.isArray(stats.passport)
    ? stats.passport.length
    : Number(stats.passport) || 0;
  if (passportCount > 0) parts.push(`${passportCount} passport${passportCount === 1 ? "" : "s"}`);
  if (!parts.length && stats.packs > 0)
    parts.push(`${stats.packs} pack${stats.packs === 1 ? "" : "s"}`);
  return parts.join(" · ");
}

function isWebSerialAvailable() {
  return WebSerialTransport.supported() && window.isSecureContext;
}

// ---- Device Bar ----------------------------------------------------------

function renderDeviceBar() {
  const summary = $("device-summary");
  const connectBtn = $("connect");
  const liveScreenBtn = $("live-screen-btn");
  const disconnectBtn = $("disconnect");
  const protoWarning = $("proto-warning");
  const protoWarningText = $("proto-warning-text");

  summary.textContent = "";
  const sep = () => {
    const s = document.createElement("span");
    s.className = "sep";
    s.textContent = " · ";
    return s;
  };

  if (state.device && state.session) {
    const d = state.device;
    const count = state.installed.size;
    summary.append(
      d.name,
      sep(),
      d.firmware,
      sep(),
      d.sdPresent ? `${formatBytes(d.sdFree)} free` : "No SD card",
      sep(),
      `${count} pack${count === 1 ? "" : "s"} installed`,
    );
    if (liveScreenBtn) {
      liveScreenBtn.hidden = false;
      liveScreenBtn.disabled = queue.busy || state.connecting;
    }
    disconnectBtn.hidden = false;
    disconnectBtn.disabled = queue.busy;
    transferFocus(connectBtn, disconnectBtn);
    connectBtn.hidden = true;
    if (remote) remote.syncDisabled();

    if (!state.supportsTar && state.protoVersion) {
      const msg = `This Flipper reports RPC protobuf v${state.protoVersion.major}.${state.protoVersion.minor}. Installing packs over USB requires protobuf v0.23 or newer.`;
      protoWarningText.textContent = msg;
      protoWarning.hidden = false;
      announceAssertive(msg);
    } else if (!d.sdPresent) {
      const msg =
        "No SD card detected. Insert a formatted SD card to install or remove asset packs.";
      protoWarningText.textContent = msg;
      protoWarning.hidden = false;
      announceAssertive(msg);
    } else {
      protoWarning.hidden = true;
    }
    return;
  }

  protoWarning.hidden = true;

  if (!isWebSerialAvailable()) {
    summary.append(
      "Web Serial requires a Chromium desktop browser",
      sep(),
      "Browse previews and download ZIPs below",
    );
    connectBtn.hidden = true;
  } else if (state.reconnecting) {
    summary.append("Reconnecting to Flipper…");
    connectBtn.hidden = false;
    connectBtn.disabled = false;
    connectBtn.setAttribute("aria-disabled", "true");
    connectBtn.textContent = "Reconnecting…";
    transferFocus(disconnectBtn, connectBtn) ||
      (liveScreenBtn && transferFocus(liveScreenBtn, connectBtn));
  } else {
    summary.append(
      "No Flipper connected",
      sep(),
      "Plug in over USB to install, update, or remove packs",
    );
    connectBtn.hidden = false;
    connectBtn.disabled = false;
    if (state.connecting) connectBtn.setAttribute("aria-disabled", "true");
    else connectBtn.removeAttribute("aria-disabled");
    connectBtn.textContent = state.connecting ? "Connecting…" : "Connect";
    transferFocus(disconnectBtn, connectBtn) ||
      (liveScreenBtn && transferFocus(liveScreenBtn, connectBtn));
  }
  if (liveScreenBtn) {
    liveScreenBtn.hidden = true;
    liveScreenBtn.disabled = true;
  }
  disconnectBtn.hidden = true;
  if (remote) remote.syncDisabled();
}

function clearSessionState() {
  state.transport = null;
  state.session = null;
  state.device = null;
  state.protoVersion = null;
  state.supportsTar = false;
  state.installed = new Map();
  progressScheduler.cancelAll();
  state.progress.clear();
  if (remote) remote.detachSession();
}

function syncCardConnectButtons() {
  const grid = $("packs-grid");
  if (!grid) return;
  for (const btn of grid.querySelectorAll('button[data-action="connect"]')) {
    const card = btn.closest(".pack-card");
    const packId = card?.dataset.packId;
    const pack = packId ? packById.get(packId) : null;
    const packName = btn.dataset.packName || (packId ? pack?.name || packId : "");
    const connectState = getCatalogConnectState({
      connecting: state.connecting,
      reconnecting: state.reconnecting,
      itemName: packName,
    });
    btn.disabled = false;
    if (connectState.ariaDisabled) btn.setAttribute("aria-disabled", "true");
    else btn.removeAttribute("aria-disabled");
    btn.textContent = connectState.text;
    btn.setAttribute("aria-label", connectState.ariaLabel || connectState.text);
    const footer = card?.querySelector(".pack-footer");
    if (footer && pack && !state.session && !state.device) {
      footer.dataset.footerKey = buildPackFooterKey(pack, "available");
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
    syncCardConnectButtons();
  },
  onConnected: async ({ session, transport, auto }) => {
    const device = await inspectDevice(session, {
      protobuf: true,
      extStorage: true,
      intStorage: false,
      power: false,
      extFiles: false,
    });
    const protoVersion =
      device.protobufMajor !== null && device.protobufMinor !== null
        ? { major: device.protobufMajor, minor: device.protobufMinor }
        : null;
    const canTar = supportsTarExtract(protoVersion);
    const installed = device.sdPresent ? await readInstalledManifests(session) : new Map();

    state.transport = transport;
    state.session = session;
    state.device = device;
    if (remote) await remote.attachSession(session);
    state.protoVersion = protoVersion;
    state.supportsTar = canTar;
    state.installed = installed;
    state.errors.clear();
    const protoLabel = protoVersion ? `${protoVersion.major}.${protoVersion.minor}` : "unknown";
    log(
      "info",
      `Connected to ${device.name} (${device.firmware}, protobuf ${protoLabel}, ${installed.size} installed packs)`,
    );
    setStatus("connect-status", auto ? "Auto-connected via USB." : "Connected.", "ok");
    track("packs_connect", { result: "ok", installed: installed.size });
    renderDeviceBar();
    renderCards({ patchMounted: true });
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
    renderCards({ patchMounted: true });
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
  return res.ok;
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
        return;
      }
      if (res.stage !== "request" && res.stage !== "open") {
        clearSessionState();
      }
      const { reason } = renderConnectError("connect-status", res, { onRetry: connect });
      if (reason === "no_answer" || reason === "error") {
        track("packs_connect", { result: reason });
      }
      renderDeviceBar();
      renderCards({ patchMounted: true });
    },
    { fallback: () => [$("disconnect"), $("connect")] },
  );
}

// ---- Archive Fetcher & Pack Actions --------------------------------------

async function fetchArchive(archiveUrl, onProgress, signal = null) {
  throwIfAborted(signal);
  const proxyUrl = `/api/asset-packs/download?url=${encodeURIComponent(archiveUrl)}`;
  const res = await fetch(proxyUrl, signal ? { signal } : undefined);
  throwIfAborted(signal);
  if (!res.ok) {
    const err = (await res.json().catch(() => ({}))).error;
    throw new PackError(err || `Download failed (HTTP ${res.status})`);
  }
  const total = Number(res.headers.get("content-length")) || 0;
  if (!res.body) {
    const bytes = new Uint8Array(await res.arrayBuffer());
    throwIfAborted(signal);
    onProgress(bytes.length, bytes.length);
    return bytes;
  }
  const reader = res.body.getReader();
  const onAbort = () => {
    reader.cancel().catch(() => {});
  };
  if (signal) {
    if (signal.aborted) {
      onAbort();
      throw createAbortError();
    }
    signal.addEventListener("abort", onAbort, { once: true });
  }
  const chunks = [];
  let got = 0;
  try {
    for (;;) {
      throwIfAborted(signal);
      const { value, done } = await reader.read();
      throwIfAborted(signal);
      if (done) break;
      chunks.push(value);
      got += value.length;
      onProgress(got, total);
    }
  } finally {
    if (signal) signal.removeEventListener("abort", onAbort);
  }
  const out = new Uint8Array(got);
  let off = 0;
  for (const c of chunks) {
    out.set(c, off);
    off += c.length;
  }
  return out;
}

async function refreshSdFree() {
  if (!state.session || !state.device) return;
  try {
    const sd = await state.session.storageInfo("/ext");
    state.device.sdPresent = true;
    state.device.sdFree = sd.freeSpace;
  } catch {
    /* keep existing value */
  }
}

const PACK_ACTION_PAST = {
  install: "installed",
  update: "updated",
  reflash: "reflashed",
  remove: "removed",
};

function cancelPackJob(pack) {
  if (!pack || !queue.has(pack.id)) return;
  const wasQueued = queue.isQueued(pack.id);
  const label = pack.name || pack.id;
  if (queue.cancel(pack.id) && !wasQueued) {
    announcePolite(`Cancelling ${label}…`, { force: true });
  }
}

function cancelAllPackJobs() {
  if ($("cancel-queue-btn")?.getAttribute("aria-disabled") === "true") return;
  if (!queue.busy && queue.pending.length === 0) return;
  if (queue.active?.cancelling && queue.pending.length === 0) return;
  const hadActive = Boolean(queue.active);
  if (hadActive) queueCancelling = true;
  const count = queue.cancelAll();
  if (count > 0 && hadActive) {
    announcePolite("Cancelling queued asset pack operations…", { force: true });
  } else if (!queue.active?.cancelling) {
    queueCancelling = false;
  }
}

function confirmRemovePack(pack, trigger = null) {
  if (!pack || !state.session || !state.device || queue.has(pack.id)) return;
  const packName = pack.name || pack.id;
  confirmAction({
    title: `Remove ${packName}?`,
    message: `Delete "${packName}" and its folders from /ext/asset_packs/ on your Flipper's SD card?`,
    confirmText: "Remove",
    danger: true,
    trigger,
    focusKey: trigger?.dataset?.focusKey || `pack:${pack.id}:remove`,
    container: $("packs-grid"),
    fallback: () => packToolbarFallbacks(),
  }).then((ok) => {
    if (ok) enqueuePackAction(pack, "remove");
  });
}

function enqueuePackAction(pack, action) {
  if (!state.session || !state.device) return;
  if (queue.has(pack.id)) return;
  state.errors.delete(pack.id);
  const label = pack.name || pack.id;
  if (queue.busy) {
    announcePolite(`${label} queued`);
  }
  queue
    .enqueue(pack.id, action, async (signal) => {
      throwIfAborted(signal);
      if (!state.session) throw new PackError("The Flipper was disconnected.");
      if (remote) await remote.pauseForBusy("Paused during transfer…");
      throwIfAborted(signal);
      renderDeviceBar();
      const installedManifest = state.installed.get(pack.id) || null;
      const updateProgress = (stage, percent) => {
        if (queue.isCancelling(pack.id)) return;
        state.progress.set(pack.id, { stage, percent });
        progressScheduler.schedule(pack.id, { stage, percent });
        if (stage) {
          announcePolite(pack.name ? `${pack.name}: ${stage}` : stage, { throttleMs: 1000 });
        }
      };
      try {
        if (action === "remove") {
          await removePack(state.session, pack, {
            installedManifest,
            signal,
            onStage: (stage) => updateProgress(stage, 50),
          });
          state.installed.delete(pack.id);
          announcePolite(`${label} removed`, { force: true });
          log("info", `Removed pack ${pack.id}`);
          track("packs_remove", { pack: pack.id });
        } else {
          const manifest = await installPack(state.session, pack, {
            fetchArchive,
            installedManifest,
            signal,
            onStage: (stage, pct) => updateProgress(stage, pct),
            onProgress: (phase, done, total, pct) => {
              const stageLabel =
                phase === "download" ? `Downloading… ${pct}%` : `Uploading to Flipper… ${pct}%`;
              updateProgress(stageLabel, pct);
            },
          });
          state.installed.set(pack.id, manifest);
          announcePolite(`${label} ${PACK_ACTION_PAST[action] || "updated"}`, { force: true });
          log("info", `${action} completed for pack ${pack.id}`);
          track("packs_install", { pack: pack.id, action });
        }
        await refreshSdFree();
      } catch (e) {
        if (isAbortError(e)) {
          log("info", `Cancelled ${action} for pack ${pack.id}`);
          announcePolite(`${label} cancelled.`, { force: true });
          return;
        }
        log("error", `${action} ${pack.id}: ${e.stack || e.message}`);
        const msg =
          e instanceof PackError
            ? e.message
            : e instanceof RpcError
              ? `Flipper storage error (${e.status}). Check your SD card and try again.`
              : e.message;
        state.errors.set(pack.id, { message: msg, action });
        announceAssertive(pack.name ? `${pack.name}: ${msg}` : msg);
      } finally {
        progressScheduler.cancel(pack.id);
        state.progress.delete(pack.id);
        renderDeviceBar();
        renderQueueControls();
        reconcilePackCardAfterAction(pack.id);
      }
    })
    .catch((e) => {
      if (isAbortError(e)) {
        log("info", `Cancelled queued ${action} for pack ${pack.id}`);
        announcePolite(`${label} cancelled.`, { force: true });
      }
      // Queue cleared on disconnect or cancelled while pending.
    });
}

// ---- Catalog Rendering ---------------------------------------------------

function renderPreviewCarousel(pack) {
  const packName = pack.name || pack.id;
  const wrap = document.createElement("div");
  wrap.className = "pack-preview";

  const stage = document.createElement("div");
  stage.className = "pack-stage";

  const urls = Array.isArray(pack.preview_urls)
    ? pack.preview_urls.map(safeHttpUrl).filter(Boolean)
    : [];
  let idx = state.slideIndex.get(pack.id) || 0;
  if (idx >= urls.length) idx = 0;

  if (urls.length) {
    const img = document.createElement("img");
    img.className = "pack-img";
    img.src = urls[idx];
    img.alt = `${packName} preview ${idx + 1} of ${urls.length}`;
    img.loading = "lazy";
    stage.append(img);

    if (urls.length > 1) {
      const prev = document.createElement("button");
      prev.type = "button";
      prev.className = "carousel-btn carousel-prev";
      prev.dataset.focusKey = `pack:${pack.id}:preview-prev`;
      prev.setAttribute("aria-label", `Previous preview for ${packName}`);
      prev.textContent = "‹";

      const next = document.createElement("button");
      next.type = "button";
      next.className = "carousel-btn carousel-next";
      next.dataset.focusKey = `pack:${pack.id}:preview-next`;
      next.setAttribute("aria-label", `Next preview for ${packName}`);
      next.textContent = "›";

      const dotsWrap = document.createElement("div");
      dotsWrap.className = "pack-dots";
      const dots = urls.map((_, i) => {
        const dot = document.createElement("button");
        dot.type = "button";
        const isCurrent = i === idx;
        dot.className = "pack-dot" + (isCurrent ? " active" : "");
        dot.dataset.focusKey = `pack:${pack.id}:preview-dot:${i}`;
        dot.setAttribute("aria-label", `Preview ${i + 1} of ${urls.length} for ${packName}`);
        if (isCurrent) dot.setAttribute("aria-current", "true");
        dot.addEventListener("click", () => setSlide(i));
        dotsWrap.append(dot);
        return dot;
      });

      const setSlide = (nextIdx) => {
        const resolvedIdx = (nextIdx + urls.length) % urls.length;
        if (resolvedIdx === idx) return;
        idx = resolvedIdx;
        state.slideIndex.set(pack.id, idx);
        const slideSummary = `${packName} preview ${idx + 1} of ${urls.length}`;
        img.src = urls[idx];
        img.alt = slideSummary;
        dots.forEach((d, i) => {
          const isCurrent = i === idx;
          d.classList.toggle("active", isCurrent);
          if (isCurrent) d.setAttribute("aria-current", "true");
          else d.removeAttribute("aria-current");
        });
        announcePolite(slideSummary);
      };

      prev.addEventListener("click", () => setSlide(idx - 1));
      next.addEventListener("click", () => setSlide(idx + 1));

      stage.append(prev, next);
      wrap.append(stage, dotsWrap);
      return wrap;
    }
  } else {
    const empty = document.createElement("div");
    empty.className = "pack-no-preview";
    empty.textContent = "No preview available";
    stage.append(empty);
  }

  wrap.append(stage);
  return wrap;
}

function clampProgressPercent(percent) {
  return Math.max(4, Math.min(100, percent || 0));
}

function normalizeProgressPercent(percent) {
  return Number.isFinite(percent) ? Math.round(Math.max(0, Math.min(100, percent))) : 0;
}

function createPackProgressEl(activeProgress, pack) {
  const packName = pack?.name || pack?.id || "";
  const cancelling = Boolean(pack && queue.isCancelling(pack.id));
  const stageText = cancelling ? "Cancelling…" : activeProgress.stage;
  const prog = document.createElement("div");
  prog.className = "pack-progress";

  const head = document.createElement("div");
  head.className = "pack-progress-head";
  const label = document.createElement("p");
  label.className = "pack-progress-label";
  label.textContent = stageText;

  const cancelBtn = document.createElement("button");
  cancelBtn.type = "button";
  cancelBtn.className = "btn btn-sm pack-cancel-btn";
  cancelBtn.dataset.action = "cancel";
  if (pack?.id) cancelBtn.dataset.focusKey = `pack:${pack.id}:cancel`;
  cancelBtn.disabled = cancelling;
  cancelBtn.textContent = cancelling ? "Cancelling…" : "Cancel";
  cancelBtn.setAttribute("aria-label", packName ? `Cancel ${packName}` : "Cancel");
  if (pack) cancelBtn.addEventListener("click", () => cancelPackJob(pack));

  head.append(label, cancelBtn);

  const pct = normalizeProgressPercent(activeProgress.percent);
  const bar = document.createElement("div");
  bar.className = "bar";
  bar.setAttribute("role", "progressbar");
  bar.setAttribute("aria-label", `${packName} progress`);
  bar.setAttribute("aria-valuemin", "0");
  bar.setAttribute("aria-valuemax", "100");
  bar.setAttribute("aria-valuenow", String(pct));
  bar.setAttribute("aria-valuetext", stageText || `${pct}%`);
  const fill = document.createElement("span");
  fill.style.width = `${clampProgressPercent(activeProgress.percent)}%`;
  bar.append(fill);
  prog.append(head, bar);
  return prog;
}

function findPackCard(packId) {
  const grid = $("packs-grid");
  if (!grid) return null;
  const cached = cardCache.get(packId);
  if (cached) return cached.parentNode === grid ? cached : null;
  for (const el of grid.children) {
    if (el.dataset?.packId === packId) return el;
  }
  return null;
}

function updatePackProgress(packId) {
  const activeProgress = state.progress.get(packId);
  if (!queue.isActive(packId) || !activeProgress) return;
  const card = findPackCard(packId);
  if (!card) return;
  const footer = card.querySelector(".pack-footer");
  if (!footer) return;
  delete footer.dataset.footerKey;

  const pack = packById.get(packId) || { id: packId, name: packId };
  const cancelling = queue.isCancelling(packId);
  const stageText = cancelling ? "Cancelling…" : activeProgress.stage;

  let prog = footer.querySelector(".pack-progress");
  if (!prog) {
    const hadFooterFocus = Boolean(
      document.activeElement && footer.contains(document.activeElement),
    );
    prog = createPackProgressEl(activeProgress, pack);
    const actions = footer.querySelector(".pack-actions");
    if (actions) {
      actions.replaceWith(prog);
    } else {
      const errEl = footer.querySelector(".pack-error");
      if (errEl) footer.insertBefore(prog, errEl);
      else footer.append(prog);
    }
    if (hadFooterFocus) {
      const cancelBtn = prog.querySelector('[data-action="cancel"]');
      if (cancelBtn && isFocusable(cancelBtn)) {
        cancelBtn.focus();
      } else {
        transferFocus(
          footer,
          cardFallbackControl(card, footer) ||
            document.querySelector(".filter-btn.active") ||
            $("pack-search"),
        );
      }
    }
    return;
  }

  const label = prog.querySelector(".pack-progress-label");
  if (label) label.textContent = stageText;
  const cancelBtn = prog.querySelector('[data-action="cancel"]');
  if (cancelBtn) {
    if (cancelling && document.activeElement === cancelBtn) {
      transferFocus(
        cancelBtn,
        cardFallbackControl(card, footer) ||
          document.querySelector(".filter-btn.active") ||
          $("pack-search"),
      );
    }
    cancelBtn.disabled = cancelling;
    cancelBtn.textContent = cancelling ? "Cancelling…" : "Cancel";
  }
  const pct = normalizeProgressPercent(activeProgress.percent);
  const bar = prog.querySelector(".bar");
  if (bar) {
    bar.setAttribute("aria-valuenow", String(pct));
    bar.setAttribute("aria-valuetext", stageText || `${pct}%`);
  }
  const fill = prog.querySelector(".bar span");
  if (fill) fill.style.width = `${clampProgressPercent(activeProgress.percent)}%`;
}

function buildPackHeadStatus(pack, status) {
  const packName = pack.name || pack.id;
  const sourceUrl = safeHttpUrl(pack.source_url);
  const badgeInfo = getCatalogBadge({
    connected: Boolean(state.session && state.device),
    queued: queue.isQueued(pack.id),
    status,
  });
  if (badgeInfo) {
    const badge = document.createElement("span");
    const extra =
      badgeInfo.state === "queued"
        ? " pack-badge-queued"
        : badgeInfo.state === "update"
          ? " pack-badge-update"
          : "";
    badge.className = `pack-badge${extra}`;
    badge.textContent = badgeInfo.text;
    return badge;
  }
  if (sourceUrl) {
    const src = document.createElement("a");
    src.className = "pack-source";
    src.dataset.focusKey = `pack:${pack.id}:source`;
    src.href = sourceUrl;
    src.target = "_blank";
    src.rel = "noopener noreferrer";
    src.textContent = "Source";
    src.setAttribute("aria-label", `Source for ${packName}`);
    return src;
  }
  return null;
}

function buildPackFooterKey(pack, status) {
  const err = normalizePackError(state.errors.get(pack.id));
  return JSON.stringify([
    status,
    Boolean(state.session && state.device),
    Boolean(state.supportsTar),
    Boolean(state.device?.sdPresent),
    Boolean(isWebSerialAvailable()),
    Boolean(state.connecting),
    Boolean(state.reconnecting),
    queue.isQueued(pack.id),
    queue.has(pack.id),
    err?.message || "",
    err?.action || "",
  ]);
}

function buildPackFooterContent(pack, status) {
  const packName = pack.name || pack.id;
  const frag = document.createDocumentFragment();
  const activeProgress = state.progress.get(pack.id);
  if (queue.isActive(pack.id) && activeProgress) {
    frag.append(createPackProgressEl(activeProgress, pack));
  } else {
    const actions = document.createElement("div");
    actions.className = "pack-actions";

    const zip = getPackZipFile(pack);
    const zipUrl = safeHttpUrl(zip?.url);
    if (zipUrl) {
      const a = document.createElement("a");
      a.className = "btn btn-sm";
      a.dataset.focusKey = `pack:${pack.id}:download`;
      a.href = zipUrl;
      a.rel = "noopener noreferrer";
      a.textContent = "Download ZIP";
      a.setAttribute("aria-label", `Download ZIP for ${packName}`);
      actions.append(a);
    }

    const tar = getPackTarFile(pack);
    const actionState = getCatalogCardActionState({
      connected: Boolean(state.session && state.device),
      webSerialAvailable: isWebSerialAvailable(),
      sdPresent: Boolean(state.device?.sdPresent),
      supportsTar: state.supportsTar,
      hasTar: Boolean(tar),
      queued: queue.isQueued(pack.id),
      active: queue.isActive(pack.id),
      status,
    });

    if (actionState.kind === "update-firmware") {
      const up = document.createElement("a");
      up.className = "btn btn-sm primary";
      up.dataset.focusKey = `pack:${pack.id}:update-firmware`;
      up.href = "/update/";
      up.textContent = "Update firmware";
      up.setAttribute("aria-label", `Update firmware for ${packName}`);
      actions.append(up);
    } else if (actionState.kind === "queued") {
      const cancelState = getCatalogQueuedCancelState({ itemName: packName });
      const cancelBtn = document.createElement("button");
      cancelBtn.type = "button";
      cancelBtn.className = "btn btn-sm pack-cancel-btn";
      cancelBtn.dataset.action = "cancel";
      cancelBtn.dataset.focusKey = `pack:${pack.id}:cancel`;
      cancelBtn.textContent = cancelState.text;
      cancelBtn.setAttribute("aria-label", cancelState.ariaLabel);
      cancelBtn.addEventListener("click", () => cancelPackJob(pack));
      actions.append(cancelBtn);
    } else if (actionState.kind === "no-sd") {
      const hint = document.createElement("span");
      hint.className = "catalog-action-hint";
      hint.textContent = actionState.hint;

      const btn = document.createElement("button");
      btn.type = "button";
      btn.className = "btn btn-sm primary";
      btn.dataset.action = "install";
      btn.dataset.focusKey = `pack:${pack.id}:install`;
      btn.disabled = true;
      btn.textContent = "Install";
      btn.setAttribute("aria-label", `Install ${packName}`);
      actions.append(hint, btn);
    } else if (actionState.kind === "ready") {
      if (status === "available") {
        const btn = document.createElement("button");
        btn.type = "button";
        btn.className = "btn btn-sm primary";
        btn.dataset.action = "install";
        btn.dataset.focusKey = `pack:${pack.id}:install`;
        btn.textContent = "Install";
        btn.setAttribute("aria-label", `Install ${packName}`);
        btn.addEventListener("click", () => enqueuePackAction(pack, "install"));
        actions.append(btn);
      } else if (status === "update") {
        const upBtn = document.createElement("button");
        upBtn.type = "button";
        upBtn.className = "btn btn-sm primary";
        upBtn.dataset.action = "update";
        upBtn.dataset.focusKey = `pack:${pack.id}:update`;
        upBtn.textContent = "Update";
        upBtn.setAttribute("aria-label", `Update ${packName}`);
        upBtn.addEventListener("click", () => enqueuePackAction(pack, "update"));

        const rmBtn = document.createElement("button");
        rmBtn.type = "button";
        rmBtn.className = "btn btn-sm pack-remove";
        rmBtn.dataset.action = "remove";
        rmBtn.dataset.focusKey = `pack:${pack.id}:remove`;
        rmBtn.textContent = "Remove";
        rmBtn.setAttribute("aria-label", `Remove ${packName}`);
        rmBtn.addEventListener("click", () => confirmRemovePack(pack, rmBtn));
        actions.append(upBtn, rmBtn);
      } else {
        const reBtn = document.createElement("button");
        reBtn.type = "button";
        reBtn.className = "btn btn-sm";
        reBtn.dataset.action = "reflash";
        reBtn.dataset.focusKey = `pack:${pack.id}:reflash`;
        reBtn.textContent = "Reflash";
        reBtn.setAttribute("aria-label", `Reflash ${packName}`);
        reBtn.addEventListener("click", () => enqueuePackAction(pack, "reflash"));

        const rmBtn = document.createElement("button");
        rmBtn.type = "button";
        rmBtn.className = "btn btn-sm pack-remove";
        rmBtn.dataset.action = "remove";
        rmBtn.dataset.focusKey = `pack:${pack.id}:remove`;
        rmBtn.textContent = "Remove";
        rmBtn.setAttribute("aria-label", `Remove ${packName}`);
        rmBtn.addEventListener("click", () => confirmRemovePack(pack, rmBtn));
        actions.append(reBtn, rmBtn);
      }
    } else if (actionState.kind === "connect") {
      const connectState = getCatalogConnectState({
        connecting: state.connecting,
        reconnecting: state.reconnecting,
        itemName: packName,
      });
      const btn = document.createElement("button");
      btn.type = "button";
      btn.className = "btn btn-sm primary";
      btn.dataset.action = "connect";
      btn.dataset.focusKey = `pack:${pack.id}:connect`;
      btn.dataset.packName = packName;
      btn.disabled = false;
      if (connectState.ariaDisabled) btn.setAttribute("aria-disabled", "true");
      else btn.removeAttribute("aria-disabled");
      btn.textContent = connectState.text;
      btn.setAttribute("aria-label", connectState.ariaLabel || connectState.text);
      btn.addEventListener("click", connect);
      actions.append(btn);
    }

    frag.append(actions);
  }

  const err = state.errors.get(pack.id);
  if (err) {
    const errEl = document.createElement("p");
    if (renderPackError(errEl, pack, err)) {
      frag.append(errEl);
    }
  }
  return frag;
}

function normalizePackError(err) {
  if (!err) return null;
  if (typeof err === "string") return { message: err, action: null };
  return {
    message: err.message || "",
    action: err.action || null,
  };
}

function retryPackError(pack, action) {
  if (!pack || !action) return;
  if (!state.session || !state.device?.sdPresent) return;
  if (action !== "remove" && !state.supportsTar) return;
  if (queue.has(pack.id)) return;
  enqueuePackAction(pack, action);
}

function dismissPackError(packId) {
  if (!state.errors.has(packId)) return;
  state.errors.delete(packId);
  patchPackCard(packId);
}

function renderPackError(errEl, pack, err) {
  const normalized = normalizePackError(err);
  if (!normalized || !normalized.message) {
    errEl.textContent = "";
    return false;
  }
  const packName = pack.name || pack.id;
  const actions = [];
  const canRetry = Boolean(
    normalized.action &&
      state.session &&
      state.device?.sdPresent &&
      (normalized.action === "remove" || state.supportsTar),
  );
  if (canRetry) {
    actions.push({
      label: "Retry",
      focusKey: `pack:${pack.id}:error:retry`,
      ariaLabel: `Retry ${normalized.action} for ${packName}`,
      disabled: queue.has(pack.id),
      onClick: () => retryPackError(pack, normalized.action),
    });
  }
  actions.push({
    label: "Dismiss",
    focusKey: `pack:${pack.id}:error:dismiss`,
    ariaLabel: `Dismiss error for ${packName}`,
    onClick: () => dismissPackError(pack.id),
  });
  setStatus(errEl, normalized.message, "bad", {
    extraClass: "pack-error",
    focusKeyPrefix: `pack:${pack.id}:error`,
    actions,
  });
  return true;
}

function firstFocusableControl(container) {
  if (!container) return null;
  for (const el of container.querySelectorAll("button, a[href], input, select")) {
    if (isFocusable(el)) return el;
  }
  return null;
}

function packToolbarFallbacks() {
  return [document.querySelector(".filter-btn.active"), $("pack-search")];
}

function nearestPackCardControl(grid, cardIndex, excludeCard = null) {
  if (!grid) return null;
  const cards = [...grid.querySelectorAll(".pack-card")];
  if (!cards.length) return null;
  const startIdx = cardIndex >= 0 ? Math.min(cardIndex, cards.length - 1) : 0;
  for (let offset = 0; offset < cards.length; offset++) {
    const indices = offset === 0 ? [startIdx] : [startIdx + offset, startIdx - offset];
    for (const idx of indices) {
      if (idx < 0 || idx >= cards.length) continue;
      if (excludeCard && cards[idx] === excludeCard) continue;
      const ctrl = firstFocusableControl(cards[idx]);
      if (ctrl) return ctrl;
    }
  }
  return null;
}

function cardFallbackControl(card, excludeEl) {
  const selectors = [
    ".carousel-next",
    ".carousel-prev",
    ".pack-dot",
    ".pack-source",
    "a[href], button",
  ];
  for (const sel of selectors) {
    for (const el of card.querySelectorAll(sel)) {
      if (excludeEl && (el === excludeEl || excludeEl.contains(el))) continue;
      if (isFocusable(el)) return el;
    }
  }
  const grid = card.parentElement || $("packs-grid");
  if (grid) {
    const cards = [...grid.querySelectorAll(".pack-card")];
    const cardIdx = cards.indexOf(card);
    const neighborCtrl = nearestPackCardControl(grid, cardIdx, card);
    if (neighborCtrl) return neighborCtrl;
  }
  for (const fallback of packToolbarFallbacks()) {
    if (isFocusable(fallback)) return fallback;
  }
  return null;
}

function renderCard(pack) {
  const card = document.createElement("article");
  card.className = "pack-card";
  card.dataset.packId = pack.id;

  const top = document.createElement("div");

  // Header
  const head = document.createElement("div");
  head.className = "pack-head";
  const titleWrap = document.createElement("div");
  const h2 = document.createElement("h2");
  h2.className = "pack-title";
  h2.textContent = pack.name || pack.id;
  const author = document.createElement("p");
  author.className = "pack-author";
  author.textContent = pack.author ? `by ${pack.author}` : "";
  titleWrap.append(h2, author);
  head.append(titleWrap);

  const status = state.session ? getPackStatus(pack, state.installed) : "available";
  const headStatus = buildPackHeadStatus(pack, status);
  if (headStatus) head.append(headStatus);

  top.append(head, renderPreviewCarousel(pack));

  // Metadata
  const meta = document.createElement("div");
  meta.className = "pack-meta";
  if (pack.description) {
    const desc = document.createElement("p");
    desc.className = "pack-desc";
    desc.textContent = pack.description;
    meta.append(desc);
  }
  const counts = formatCounts(pack.stats);
  if (counts) {
    const countsEl = document.createElement("p");
    countsEl.className = "pack-counts";
    countsEl.textContent = counts;
    meta.append(countsEl);
  }
  const updated = formatDate(pack.stats?.updated);
  if (updated) {
    const dateEl = document.createElement("p");
    dateEl.className = "pack-updated";
    dateEl.textContent = `Updated ${updated}`;
    meta.append(dateEl);
  }
  top.append(meta);
  card.append(top);

  // Footer: progress bar OR action buttons
  const footer = document.createElement("div");
  footer.className = "pack-footer";
  const showingProgress = Boolean(queue.isActive(pack.id) && state.progress.get(pack.id));
  if (showingProgress) {
    delete footer.dataset.footerKey;
  } else {
    footer.dataset.footerKey = buildPackFooterKey(pack, status);
  }
  footer.append(buildPackFooterContent(pack, status));

  card.append(footer);
  return card;
}

function patchPackCard(packId, packArg = null) {
  if (typeof document === "undefined" || (pageDocument && document !== pageDocument)) return;
  const card = findPackCard(packId);
  const pack = packArg || packById.get(packId);
  if (!card || !pack) return;

  const status = state.session ? getPackStatus(pack, state.installed) : "available";

  // Patch header badge / source link only if changed
  const head = card.querySelector(".pack-head");
  if (head) {
    const oldStatus = head.querySelector(".pack-badge, .pack-source");
    const newStatus = buildPackHeadStatus(pack, status);
    const unchanged =
      oldStatus &&
      newStatus &&
      oldStatus.tagName === newStatus.tagName &&
      oldStatus.className === newStatus.className &&
      oldStatus.textContent === newStatus.textContent &&
      oldStatus.getAttribute("href") === newStatus.getAttribute("href");
    if (!unchanged) {
      if (oldStatus) {
        if (!newStatus || !isFocusable(newStatus)) {
          transferFocus(oldStatus, cardFallbackControl(card, oldStatus));
        }
        oldStatus.remove();
      }
      if (newStatus) head.append(newStatus);
    }
  }

  // Patch footer in place (never touch .pack-preview)
  const footer = card.querySelector(".pack-footer");
  if (!footer) return;

  const activeProgress = state.progress.get(pack.id);
  const showingProgress = Boolean(queue.isActive(pack.id) && activeProgress);
  const existingProg = footer.querySelector(".pack-progress");

  if (showingProgress && existingProg) {
    delete footer.dataset.footerKey;
    const cancelling = queue.isCancelling(pack.id);
    const stageText = cancelling ? "Cancelling…" : activeProgress.stage;
    const label = existingProg.querySelector(".pack-progress-label");
    if (label) label.textContent = stageText;
    const cancelBtn = existingProg.querySelector('[data-action="cancel"]');
    if (cancelBtn) {
      if (cancelling && document.activeElement === cancelBtn) {
        transferFocus(
          cancelBtn,
          cardFallbackControl(card, footer) ||
            document.querySelector(".filter-btn.active") ||
            $("pack-search"),
        );
      }
      cancelBtn.disabled = cancelling;
      cancelBtn.textContent = cancelling ? "Cancelling…" : "Cancel";
    }
    const pct = normalizeProgressPercent(activeProgress.percent);
    const bar = existingProg.querySelector(".bar");
    if (bar) {
      bar.setAttribute("aria-valuenow", String(pct));
      bar.setAttribute("aria-valuetext", stageText || `${pct}%`);
    }
    const fill = existingProg.querySelector(".bar > span");
    if (fill) fill.style.width = `${clampProgressPercent(activeProgress.percent)}%`;
    const err = state.errors.get(pack.id);
    let errEl = footer.querySelector(".pack-error");
    const hadErrFocus = Boolean(
      errEl && document.activeElement && errEl.contains(document.activeElement),
    );
    const prevErrKey = hadErrFocus ? captureFocusKey(errEl) : null;
    if (err) {
      if (!errEl) {
        errEl = document.createElement("p");
        footer.append(errEl);
      }
      if (!renderPackError(errEl, pack, err)) {
        errEl.remove();
        errEl = null;
      }
    } else if (errEl) {
      errEl.remove();
      errEl = null;
    }
    if (hadErrFocus && (!errEl || !errEl.contains(document.activeElement))) {
      restoreFocusKey(errEl, prevErrKey, [
        errEl?.querySelector("button:not(:disabled)"),
        cardFallbackControl(card, footer),
      ]);
    }
    return;
  }

  const nextFooterKey = showingProgress ? null : buildPackFooterKey(pack, status);
  if (!showingProgress && !existingProg && footer.dataset.footerKey === nextFooterKey) {
    return;
  }

  const active = document.activeElement;
  const hadFooterFocus = Boolean(active && (active === footer || footer.contains(active)));
  const prevKey = hadFooterFocus ? captureFocusKey(footer) : null;
  const activeAction = hadFooterFocus ? active.dataset?.action || null : null;

  if (showingProgress) {
    delete footer.dataset.footerKey;
    footer.textContent = "";
    footer.append(buildPackFooterContent(pack, status));
    if (hadFooterFocus) {
      const cancelBtn = footer.querySelector('[data-action="cancel"]');
      if (cancelBtn && isFocusable(cancelBtn)) {
        cancelBtn.focus();
      } else {
        const fallback =
          cardFallbackControl(card, footer) ||
          document.querySelector(".filter-btn.active") ||
          $("pack-search");
        if (fallback && isFocusable(fallback)) fallback.focus();
      }
    }
    return;
  }

  footer.dataset.footerKey = nextFooterKey;
  footer.textContent = "";
  footer.append(buildPackFooterContent(pack, status));

  if (hadFooterFocus) {
    const candidates = [];
    if (activeAction) {
      const same = footer.querySelector(`[data-action="${activeAction}"]`);
      if (same) candidates.push(same);
    }
    const primaryAction = footer.querySelector("button[data-action]");
    if (primaryAction) candidates.push(primaryAction);
    const zipLink = footer.querySelector("a.btn");
    if (zipLink) candidates.push(zipLink);
    const fallback = cardFallbackControl(card, footer);
    if (fallback) candidates.push(fallback);
    restoreFocusKey(footer, prevKey, candidates);
  }
}

function renderEmptyStatus() {
  announcePolite("");
  const msg =
    (state.filter === "installed" || state.filter === "updates") && !state.session
      ? "Connect your Flipper Zero over USB to view installed packs and available updates."
      : state.filter === "updates"
        ? "All installed asset packs are up to date."
        : state.filter === "installed"
          ? "No asset packs from this catalog are installed on your Flipper yet."
          : "No asset packs match your search.";
  setStatus("catalog-status", msg);
}

function reconcilePackCardAfterAction(packId) {
  if (typeof document === "undefined" || (pageDocument && document !== pageDocument)) return;
  const pack = packById.get(packId);
  if (!pack) return;

  const stillMatches =
    filterPacks([pack], {
      query: state.query,
      filter: state.filter,
      installedMap: state.installed,
    }).length > 0;

  if (stillMatches) {
    if (findPackCard(packId)) patchPackCard(packId, pack);
    else renderCards();
    return;
  }

  const card = findPackCard(packId);
  if (!card) return;
  const activeEl = document.activeElement;
  if (activeEl && card.contains(activeEl)) {
    const neighbor = card.nextElementSibling || card.previousElementSibling;
    const neighborControl = neighbor?.querySelector("button[data-action]:not(:disabled), a.btn");
    const target =
      (isFocusable(neighborControl) ? neighborControl : null) ||
      (neighbor && cardFallbackControl(neighbor)) ||
      document.querySelector(".filter-btn.active") ||
      $("pack-search");
    transferFocus(activeEl, target);
  }
  card.remove();

  const grid = $("packs-grid");
  if (grid && grid.children.length === 0) {
    renderEmptyStatus();
  }
}

function renderCards({ patchMounted = false, announceDebounceMs = 300 } = {}) {
  cancelPendingSearchRender();
  if (typeof document === "undefined" || (pageDocument && document !== pageDocument)) return;
  const grid = $("packs-grid");
  if (!grid) return;
  const active = document.activeElement;
  const hadGridFocus = Boolean(active && grid.contains(active));
  const prevKey = hadGridFocus ? captureFocusKey(grid) : null;
  const prevCard = hadGridFocus ? active.closest(".pack-card") : null;
  const prevPackId = prevCard?.dataset?.packId || null;
  const prevCardIdx = prevCard ? [...grid.querySelectorAll(".pack-card")].indexOf(prevCard) : -1;

  if (!state.catalogLoaded) {
    if (grid.children.length) grid.replaceChildren();
    if (hadGridFocus) restoreFocusKey(null, null, packToolbarFallbacks());
    return;
  }

  const filtered = filterPacks(state.packs, {
    query: state.query,
    filter: state.filter,
    installedMap: state.installed,
  });
  const sorted = sortPacks(filtered, state.sort);

  if (!sorted.length) {
    if (grid.children.length) grid.replaceChildren();
    renderEmptyStatus();
    if (hadGridFocus) restoreFocusKey(null, null, packToolbarFallbacks());
    return;
  }

  setStatus("catalog-status", "");
  const desiredNodes = [];
  const desiredSet = new Set();
  const needsPatch = [];

  for (const pack of sorted) {
    let card = cardCache.get(pack.id);
    let isNew = false;
    if (!card) {
      card = renderCard(pack);
      cardCache.set(pack.id, card);
      isNew = true;
    }
    const wasMounted = card.parentNode === grid;
    desiredNodes.push(card);
    desiredSet.add(card);
    if (!isNew && (patchMounted || !wasMounted)) {
      needsPatch.push(pack);
    }
  }

  for (const child of [...grid.children]) {
    if (!desiredSet.has(child)) {
      child.remove();
    }
  }

  if (grid.children.length === 0) {
    const frag = document.createDocumentFragment();
    for (const card of desiredNodes) frag.append(card);
    grid.append(frag);
  } else {
    let cursor = grid.firstElementChild;
    for (const card of desiredNodes) {
      if (card === cursor) {
        cursor = cursor.nextElementSibling;
      } else {
        grid.insertBefore(card, cursor);
      }
    }
  }

  for (const pack of needsPatch) {
    patchPackCard(pack.id, pack);
  }

  if (hadGridFocus) {
    const sameCard = prevPackId ? findPackCard(prevPackId) : null;
    restoreFocusKey(grid, prevKey, [
      firstFocusableControl(sameCard),
      nearestPackCardControl(grid, prevCardIdx),
      ...packToolbarFallbacks(),
    ]);
  }

  const noun = sorted.length === 1 ? "asset pack" : "asset packs";
  const parts = [`Showing ${sorted.length} ${noun}`];
  if (state.filter === "installed") parts.push("(installed)");
  else if (state.filter === "updates") parts.push("(updates available)");
  const q = state.query.trim();
  if (q) parts.push(`matching "${q}"`);
  announcePolite(parts.join(" "), { debounceMs: announceDebounceMs });
}

async function loadCatalog() {
  if (state.catalogLoading) return;
  state.catalogLoading = true;
  const container = $("catalog-status")?.parentElement || document.body;
  return preserveFocus(
    container,
    async () => {
      setStatus("catalog-status", "Loading asset packs…");
      try {
        const res = await fetch("/api/asset-packs");
        if (!res.ok) {
          const why = (await res.json().catch(() => ({}))).error;
          throw new Error(why || `HTTP ${res.status}`);
        }
        const data = await res.json();
        state.packs = Array.isArray(data.packs) ? data.packs : [];
        packById.clear();
        for (const pack of state.packs) {
          if (pack?.id) packById.set(pack.id, pack);
        }
        cardCache.clear();
        state.catalogLoaded = true;
        log("info", `Loaded ${state.packs.length} asset packs`);
        renderCards();
      } catch (e) {
        log("error", "Loading catalog: " + e.message);
        setStatus("catalog-status", "Couldn't load the asset packs catalog.", "bad", {
          actions: [{ label: "Retry", onClick: () => loadCatalog() }],
        });
      }
    },
    { fallback: () => [$("pack-search"), $("connect")] },
  ).finally(() => {
    state.catalogLoading = false;
  });
}

// ---- Page Setup ----------------------------------------------------------

function init() {
  $("connect").addEventListener("click", connect);
  $("disconnect").addEventListener("click", () => disconnect());
  const liveScreenBtn = $("live-screen-btn");
  remote = createLiveScreenController({
    autoStream: false,
    keyboardOnlyWhenModalOpen: true,
    triggerBtn: liveScreenBtn,
    fallbackFocusEl: () => [$("disconnect"), $("connect")],
    isBusy: () => queue.busy || state.connecting,
    // Keep legacy filename on /asset-packs/ until PR #354 lands so
    // website/tests/packs-page.test.mjs stays untouched.
    getScreenshotFilename: () => "flipper-screen.png",
    log,
    onStateChange: renderDeviceBar,
  });
  if (liveScreenBtn) liveScreenBtn.addEventListener("click", () => remote.openModal(liveScreenBtn));

  $("pack-search").addEventListener("input", (e) => {
    state.query = e.target.value;
    scheduleSearchRender();
  });

  $("pack-sort").addEventListener("change", (e) => {
    state.sort = e.target.value;
    renderCards();
  });

  const filterButtons = [...document.querySelectorAll(".filter-btn")];
  for (const btn of filterButtons) {
    btn.addEventListener("click", () => {
      state.filter = btn.dataset.filter || "all";
      for (const b of filterButtons) {
        const active = b === btn;
        b.classList.toggle("active", active);
        b.setAttribute("aria-pressed", String(active));
      }
      renderCards();
    });
  }

  const cancelQueueBtn = $("cancel-queue-btn");
  if (cancelQueueBtn) {
    cancelQueueBtn.addEventListener("click", cancelAllPackJobs);
  }

  confirmAction = createConfirmModal({
    dialog: $("confirm-dialog"),
    titleEl: $("confirm-title"),
    messageEl: $("confirm-message"),
    cancelBtn: $("confirm-cancel"),
    okBtn: $("confirm-ok"),
    dialogFocus: confirmDialogFocus,
  });

  window.addEventListener("beforeunload", (e) => {
    if (queue.busy) e.preventDefault();
  });

  connection.bindLifecycle();
  initLogToolbar({ filename: "flipware-asset-packs-log.txt" });
  renderDeviceBar();
  renderQueueControls();
  loadCatalog();
  tryAutoConnect();
}

init();
