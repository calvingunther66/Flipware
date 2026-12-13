// The /update/ page: wires the installer (js/flipper/*) to the page.
// SPDX-License-Identifier: GPL-3.0-or-later

import { WebSerialTransport, RpcSession, NoCliError, RpcError, INPUT_TYPE } from "./flipper/rpc.js";
import { gunzip, untar, readPackage } from "./flipper/tar.js";
import { inspectDevice, checkFit, installPackage, InstallError } from "./flipper/installer.js";
import { renderScreenFrame, exportScaledPngDataUrl, clearScreen } from "./flipper/screen.js";
import { loadReleases as fetchReleases, loadPackageSha256, releaseHasSums } from "./releases-api.js";

const $ = (id) => document.getElementById(id);
const track = (name, params) => {
  if (window.gtag) window.gtag("event", name, params || {});
};

export const pollConfig = {
  intervalMs: 3000,
  timeoutMs: 180000,
};

const state = {
  releases: [],
  pkg: null, // { folder, files, manifest, label }
  downloaded: new Map(), // release tag -> unpacked package
  transport: null,
  session: null,
  device: null,
  unsubscribeScreen: null,
  busy: false,
  streaming: false,
  hasFrame: false,
  updating: false,
  inputQueue: Promise.resolve(),
  userDisconnected: false,
  polling: false,
  pollTimer: null,
  pollToken: 0,
};

const mb = (n) => (n / 1048576).toFixed(1) + " MB";

function log(level, msg) {
  const line = `[${new Date().toISOString().slice(11, 19)}] ${level}: ${msg}\n`;
  $("log").textContent += line;
}

function setStatus(id, text, kind = "") {
  const el = $(id);
  el.textContent = text;
  el.className = "status" + (kind ? " " + kind : "");
}

function remoteButtons() {
  return document.querySelectorAll(".remote-btn[data-key]");
}

function showScreenOverlay(text) {
  const overlay = $("screen-overlay");
  const label = $("screen-overlay-text");
  if (label) label.textContent = text;
  if (overlay) overlay.hidden = false;
}

function hideScreenOverlay() {
  const overlay = $("screen-overlay");
  if (overlay) overlay.hidden = true;
}

function refresh() {
  const problems = state.device && state.pkg ? checkFit(state.device, state.pkg) : [];
  if (state.device && state.pkg && problems.length) setStatus("install-status", problems.join(" "), "bad");
  else if (!state.busy && !state.polling && !$("install-status").dataset.sticky) setStatus("install-status", "");
  const ready = state.pkg || (fromRelease() && selectedRelease());
  const connected = !!state.session;
  $("install").disabled = state.busy || state.polling || !ready || !connected || problems.length > 0;
  $("connect").textContent = connected ? "Disconnect" : "Connect";
  $("connect").disabled = state.busy;
  const stopWait = $("stop-wait");
  if (stopWait) stopWait.hidden = !state.polling;
  $("release").disabled = state.busy;
  $("file").disabled = state.busy;
  const remoteDisabled = !state.session || state.busy || state.updating;
  for (const btn of remoteButtons()) btn.disabled = remoteDisabled;
  const saveBtn = $("save-png");
  if (saveBtn) saveBtn.disabled = !state.hasFrame || state.updating;
}

// ---- Step 1: the package -------------------------------------------------

function releaseLabel(r) {
  const date = r.date ? new Date(r.date).toLocaleDateString(undefined, { year: "numeric", month: "short", day: "numeric" }) : "";
  return `${r.name}${r.prerelease ? " (pre-release)" : ""}${date ? " · " + date : ""}`;
}

function fillReleases() {
  const pre = $("show-pre").checked;
  const sel = $("release");
  const list = state.releases.filter((r) => r.package && (pre || !r.prerelease));
  sel.innerHTML = "";
  if (!list.length) {
    const o = document.createElement("option");
    o.textContent = state.releases.length ? "No release with an update package yet" : "No releases found";
    sel.append(o);
    $("release-info").textContent = "";
    return;
  }
  for (const r of list) {
    const o = document.createElement("option");
    o.value = r.tag;
    o.textContent = releaseLabel(r);
    sel.append(o);
  }
  showReleaseInfo();
}

function fromRelease() {
  return document.querySelector('input[name="source"]:checked').value === "release";
}

function selectedRelease() {
  return state.releases.find((r) => r.tag === $("release").value) || null;
}

function showReleaseInfo() {
  const r = selectedRelease();
  const info = $("release-info");
  info.textContent = "";
  if (!r) return;
  info.append(`${r.package.name}, ${mb(r.package.size)}. `);
  const a = document.createElement("a");
  a.href = `/releases/#${encodeURIComponent(r.tag)}`;
  a.textContent = "What's new";
  info.append(a);
}

async function loadReleases() {
  try {
    const { releases, source } = await fetchReleases({ view: "installer" });
    if (source !== "site") log("info", "Release list came straight from GitHub; the site's copy wasn't available.");
    state.releases = releases;
    fillReleases();
  } catch (e) {
    log("error", "Loading releases: " + e.message);
    $("release").innerHTML = "<option>Couldn't load the releases</option>";
    setStatus("package-status", "Couldn't load the list of releases from GitHub. Try again later, or use a package on this computer.", "bad");
  }
}

async function sha256(bytes) {
  const d = await crypto.subtle.digest("SHA-256", bytes);
  return [...new Uint8Array(d)].map((b) => b.toString(16).padStart(2, "0")).join("");
}

async function fetchWithProgress(url, size, onProgress) {
  const res = await fetch(url);
  if (!res.ok) throw new Error((await res.json().catch(() => ({}))).error || `download failed (HTTP ${res.status})`);
  const total = Number(res.headers.get("content-length")) || size || 0;
  if (!res.body) return new Uint8Array(await res.arrayBuffer());
  const reader = res.body.getReader();
  const chunks = [];
  let got = 0;
  for (;;) {
    const { value, done } = await reader.read();
    if (done) break;
    chunks.push(value);
    got += value.length;
    onProgress(got, total);
  }
  const out = new Uint8Array(got);
  let off = 0;
  for (const c of chunks) {
    out.set(c, off);
    off += c.length;
  }
  return out;
}

async function unpack(bytes, label) {
  setStatus("package-status", `Unpacking ${label}…`);
  const pkg = readPackage(untar(await gunzip(bytes)));
  pkg.label = label;
  log("info", `Package ${label}: folder ${pkg.folder}, ${pkg.files.length} files, target ${pkg.manifest.Target || "?"}`);
  return pkg;
}

// Releases are downloaded when Install is pressed, not before.
async function prepareRelease() {
  const r = selectedRelease();
  if (!r) return null;
  if (state.downloaded.has(r.tag)) return state.downloaded.get(r.tag);
  const url = `/api/download/${encodeURIComponent(r.tag)}/${encodeURIComponent(r.package.name)}`;
  const [bytes, expectedSha] = await Promise.all([
    fetchWithProgress(url, r.package.size, (got, total) =>
      setStatus("package-status", `Downloading ${r.package.name}: ${total ? Math.floor((got / total) * 100) + "%" : mb(got)}`),
    ),
    r.package.sha256
      ? Promise.resolve(r.package.sha256)
      : loadPackageSha256(r).catch((e) => {
          throw new InstallError(`Couldn't fetch the release's checksum (${e.message}). Try again; nothing was flashed.`);
        }),
  ]);
  let checked = "";
  if (expectedSha) {
    const got = await sha256(bytes);
    if (got !== expectedSha) {
      throw new InstallError(`The download doesn't match the release's checksum (got ${got.slice(0, 12)}…, expected ${expectedSha.slice(0, 12)}…). Try again; if it keeps happening, tell us on GitHub.`);
    }
    checked = " Checksum matches the release.";
  } else if (releaseHasSums(r)) {
    checked = " The release's checksum file doesn't list this package, so the download couldn't be checked against it.";
  } else {
    checked = " This release has no checksum file, so the download couldn't be checked against it.";
  }
  const pkg = await unpack(bytes, r.name);
  setStatus("package-status", `${r.name} downloaded.${checked}`, expectedSha ? "ok" : "warn");
  track("installer_package", { source: "release", release: r.tag });
  state.downloaded.set(r.tag, pkg);
  return pkg;
}

async function prepareFile(file) {
  const bytes = new Uint8Array(await file.arrayBuffer());
  const pkg = await unpack(bytes, file.name);
  setStatus("package-status", `${file.name} is ready. Packages from your own computer aren't checked against a release.`, "warn");
  track("installer_package", { source: "file" });
  return pkg;
}

let packageJob = 0;
async function preparePackage() {
  const job = ++packageJob;
  state.pkg = null;
  refresh();
  setStatus("package-status", "");
  try {
    let pkg = null;
    if (!fromRelease()) {
      const f = $("file").files[0];
      if (!f) return;
      pkg = await prepareFile(f);
    } else {
      const r = selectedRelease();
      pkg = r ? state.downloaded.get(r.tag) || null : null;
      if (r && !pkg) setStatus("package-status", "It's downloaded and checked when you press Install.");
    }
    if (job !== packageJob) return; // the choice changed meanwhile
    state.pkg = pkg;
  } catch (e) {
    if (job !== packageJob) return;
    log("error", e.stack || e.message);
    setStatus("package-status", e.message, "bad");
  }
  refresh();
}

// ---- Step 2: the Flipper -------------------------------------------------

function hideDevice() {
  if (state.unsubscribeScreen) {
    state.unsubscribeScreen();
    state.unsubscribeScreen = null;
  }
  state.streaming = false;
  state.hasFrame = false;
  state.updating = false;
  hideScreenOverlay();
  clearScreen($("screen"));
  $("device").hidden = true;
  const ws = $("workspace");
  if (ws) ws.classList.remove("connected");
}

async function stopScreenStreamSafely(session) {
  const wasStreaming = state.streaming;
  state.streaming = false;
  if (!wasStreaming || !session || session.closed) return;
  try {
    await session.stopScreenStream();
  } catch (e) {
    log("warn", "Could not stop screen stream cleanly: " + e.message);
  }
}

function stopPolling() {
  state.pollToken++;
  state.polling = false;
  if (state.pollTimer) {
    clearTimeout(state.pollTimer);
    state.pollTimer = null;
  }
}

async function disconnect() {
  const s = state.session;
  const t = state.transport;
  state.transport = state.session = state.device = null;
  await stopScreenStreamSafely(s);
  hideDevice();
  if (s) {
    try {
      await s.stop();
    } catch (e) {}
  }
  if (t) await t.close();
}

function attachScreenListener(session) {
  if (state.unsubscribeScreen) state.unsubscribeScreen();
  state.unsubscribeScreen = session.onScreenFrame((frame) => {
    if (state.session !== session || state.updating) return;
    const canvas = $("screen");
    if (canvas) renderScreenFrame(canvas, frame);
    state.hasFrame = true;
    hideScreenOverlay();
    refresh();
  });
}

async function startLiveScreen(session) {
  try {
    await session.startScreenStream();
    if (state.session === session) state.streaming = true;
  } catch (e) {
    log("warn", "Live screen stream unavailable: " + e.message);
    if (state.session === session) showScreenOverlay("Live screen unavailable");
  }
}

function enqueueInput(key) {
  if (!state.session || state.busy || state.updating) return;
  const session = state.session;
  state.inputQueue = state.inputQueue
    .catch(() => {})
    .then(async () => {
      if (state.session !== session || state.busy || state.updating || session.closed) return;
      try {
        await session.sendInputEvent(key, INPUT_TYPE.PRESS);
        await session.sendInputEvent(key, INPUT_TYPE.SHORT);
        await session.sendInputEvent(key, INPUT_TYPE.RELEASE);
      } catch (e) {
        log("warn", `Remote input ${key} failed: ${e.message}`);
      }
    });
}

function saveScreenPng() {
  if (!state.hasFrame || state.updating) return;
  const canvas = $("screen");
  if (!canvas) return;
  const url = exportScaledPngDataUrl(canvas, 4);
  if (!url) return;
  const a = document.createElement("a");
  a.href = url;
  a.download = "flipper-screen.png";
  document.body.append(a);
  a.click();
  a.remove();
}

function isFormControl(el) {
  if (!el || !el.tagName) return false;
  const tag = el.tagName.toUpperCase();
  if (tag === "INPUT" || tag === "SELECT" || tag === "TEXTAREA") return true;
  if (el.isContentEditable) return true;
  return false;
}

const KEY_MAP = {
  ArrowUp: "UP",
  ArrowDown: "DOWN",
  ArrowLeft: "LEFT",
  ArrowRight: "RIGHT",
  Enter: "OK",
  Backspace: "BACK",
  Escape: "BACK",
};

function handleKeydown(e) {
  if (!state.session || state.busy || state.updating) return;
  if (e.metaKey || e.ctrlKey || e.altKey) return;
  const key = KEY_MAP[e.key];
  if (!key) return;
  if (isFormControl(e.target)) return;
  if (e.key === "Enter" && e.target && e.target.closest && e.target.closest("button, a, summary")) return;
  e.preventDefault();
  enqueueInput(key);
}

function bindTransportClose(transport) {
  transport.onClose(() => {
    if (state.transport !== transport) return;
    state.transport = state.session = state.device = null;
    hideDevice();
    if (!state.busy && !state.polling) setStatus("connect-status", "The Flipper was disconnected.", "warn");
    refresh();
  });
}

async function openTransport(transport, { silent = false, connectMessage = "Connected." } = {}) {
  await disconnect();
  state.busy = true;
  refresh();
  try {
    if (!silent) setStatus("connect-status", "Connecting…");
    await transport.open();
  } catch (e) {
    state.busy = false;
    refresh();
    log(silent ? "debug" : "error", `${e.name}: ${e.message}`);
    if (!silent) {
      setStatus("connect-status", "The Flipper's USB port is busy. Close qFlipper, lab.flipper.net and any other tab or app using it, then try again.", "bad");
    }
    return false;
  }
  state.transport = transport;
  bindTransportClose(transport);
  const session = new RpcSession(transport, { log });
  attachScreenListener(session);
  try {
    await session.start();
    const device = await inspectDevice(session);
    state.session = session;
    state.device = device;
    showDevice(device);
    await startLiveScreen(session);
    setStatus("connect-status", connectMessage, "ok");
    track("installer_connect", { result: "ok" });
    state.busy = false;
    refresh();
    return true;
  } catch (e) {
    log(silent ? "debug" : "error", e.stack || e.message);
    await disconnect();
    if (!silent) {
      if (e instanceof NoCliError) {
        setStatus("connect-status", "The Flipper didn't answer. If it has a PIN, unlock it, then connect again. If it's on a screen that uses USB (like Bad USB or U2F), go back to the desktop first.", "bad");
        track("installer_connect", { result: "no_answer" });
      } else {
        setStatus("connect-status", "Connecting failed: " + e.message, "bad");
        track("installer_connect", { result: "error" });
      }
    }
    state.busy = false;
    refresh();
    return false;
  }
}

async function tryAutoConnect() {
  if (state.userDisconnected || state.busy || state.session) return false;
  let known;
  try {
    known = await WebSerialTransport.findKnown();
  } catch (e) {
    log("debug", "Checking granted ports failed: " + e.message);
    return false;
  }
  if (!known.length || state.userDisconnected || state.busy || state.session) return false;
  return openTransport(known[0], { silent: true, connectMessage: "Auto-connected via USB." });
}

async function manualDisconnect() {
  state.userDisconnected = true;
  stopPolling();
  state.busy = true;
  refresh();
  await disconnect();
  setStatus("connect-status", "Disconnected.");
  state.busy = false;
  refresh();
}

async function connect() {
  stopPolling();
  state.userDisconnected = false;
  setStatus("connect-status", "");
  $("install-status").dataset.sticky = "";
  let transport;
  try {
    transport = await WebSerialTransport.request();
  } catch (e) {
    if (e.name === "NotFoundError") return; // closed the picker without choosing
    log("error", e.message);
    setStatus("connect-status", "Couldn't open the list of USB devices: " + e.message, "bad");
    return;
  }
  await openTransport(transport, { silent: false, connectMessage: "Connected." });
}

function onConnectClick() {
  if (state.session || state.transport) return manualDisconnect();
  return connect();
}

function showDevice(d) {
  $("d-name").textContent = d.name;
  $("d-firmware").textContent = d.firmware + (d.branch && !/^\d|^flpw/.test(d.branch) ? ` (${d.branch})` : "");
  $("d-target").textContent = d.target ? `Flipper Zero, target f${d.target}` : "unknown";
  $("d-sd").textContent = d.sdPresent ? `${mb(d.sdFree)} free` : "none found";
  $("device").hidden = false;
  const ws = $("workspace");
  if (ws) ws.classList.add("connected");
}

// ---- Step 3: install -----------------------------------------------------

function setProgress(percent) {
  const clamped = Number.isFinite(percent) ? Math.min(100, Math.max(0, percent)) : 0;
  const rounded = Math.round(clamped);
  $("bar").style.width = `${clamped === 0 || clamped === 100 ? clamped : clamped.toFixed(1)}%`;
  const progressBar = $("progress-bar");
  progressBar.setAttribute("aria-valuenow", String(rounded));
  progressBar.setAttribute("aria-valuetext", `${rounded}%`);
}

function startPostRebootPolling() {
  stopPolling();
  const { intervalMs, timeoutMs } = pollConfig;
  const token = ++state.pollToken;
  const startedAt = Date.now();
  state.polling = true;
  refresh();

  const schedule = () => {
    if (!state.polling || state.pollToken !== token) return;
    const timer = setTimeout(tick, intervalMs);
    if (timer && typeof timer.unref === "function") timer.unref();
    state.pollTimer = timer;
  };

  const tick = async () => {
    state.pollTimer = null;
    if (!state.polling || state.pollToken !== token || state.userDisconnected || state.session) {
      stopPolling();
      refresh();
      return;
    }
    if (Date.now() - startedAt >= timeoutMs) {
      stopPolling();
      $("stage").textContent = "Timed out waiting for the Flipper to reconnect.";
      $("install-status").dataset.sticky = "1";
      setStatus(
        "install-status",
        "The Flipper didn't reconnect within 3 minutes. Check the Flipper's screen and click Connect when it's back on the desktop.",
        "warn",
      );
      refresh();
      return;
    }

    let transport = null;
    try {
      const known = await WebSerialTransport.findKnown();
      if (!state.polling || state.pollToken !== token) return;
      if (known.length) {
        transport = known[0];
        await transport.open();
        if (!state.polling || state.pollToken !== token) {
          await transport.close();
          return;
        }
        const session = new RpcSession(transport, { log });
        attachScreenListener(session);
        await session.start();
        const device = await inspectDevice(session);
        if (!state.polling || state.pollToken !== token) {
          try {
            await session.stop();
          } catch (e) {}
          await transport.close();
          return;
        }
        stopPolling();
        state.transport = transport;
        state.session = session;
        state.device = device;
        bindTransportClose(transport);
        showDevice(device);
        await startLiveScreen(session);
        setStatus("connect-status", "Auto-connected via USB.", "ok");
        $("install-status").dataset.sticky = "1";
        $("stage").textContent = "Reconnected after reboot";
        setStatus("install-status", `Reconnected. ${device.name} now reports ${device.firmware}.`, "ok");
        refresh();
        return;
      }
    } catch (e) {
      log("debug", "Waiting for Flipper to return: " + e.message);
      if (transport) {
        try {
          await transport.close();
        } catch (err) {}
      }
    }

    if (!state.polling || state.pollToken !== token) return;
    if (Date.now() - startedAt >= timeoutMs) {
      stopPolling();
      $("stage").textContent = "Timed out waiting for the Flipper to reconnect.";
      $("install-status").dataset.sticky = "1";
      setStatus(
        "install-status",
        "The Flipper didn't reconnect within 3 minutes. Check the Flipper's screen and click Connect when it's back on the desktop.",
        "warn",
      );
      refresh();
      return;
    }
    schedule();
  };

  schedule();
}

function cancelPolling() {
  if (!state.polling) return;
  stopPolling();
  $("stage").textContent = "Stopped waiting for reconnection.";
  $("install-status").dataset.sticky = "1";
  setStatus(
    "install-status",
    "Stopped waiting for the Flipper to reconnect. When it finishes updating, click Connect to check its firmware.",
    "warn",
  );
  refresh();
}

async function install() {
  if (!state.session) return;
  stopPolling();
  state.busy = true;
  $("install-status").dataset.sticky = "";
  refresh();
  try {
    if (!state.pkg && fromRelease()) {
      setStatus("install-status", "Downloading the release…");
      state.pkg = await prepareRelease();
    }
    if (!state.pkg) throw new InstallError("Choose the firmware first.");
    const problems = checkFit(state.device, state.pkg);
    if (problems.length) throw new InstallError(problems.join(" "));
    $("progress").hidden = false;
    setProgress(0);
    state.updating = true;
    showScreenOverlay("Updating firmware…");
    refresh();
    await state.inputQueue.catch(() => {});
    await stopScreenStreamSafely(state.session);
    setStatus("install-status", "Installing. Keep the Flipper plugged in and this tab open.");
    track("installer_start", { source: fromRelease() ? "release" : "file" });
    await installPackage(state.session, state.pkg, {
      onStage: (s) => {
        $("stage").textContent = s;
        log("info", s);
      },
      onProgress: (sent, total) => {
        setProgress(total > 0 ? (sent / total) * 100 : 0);
      },
    });
    setProgress(100);
    $("stage").textContent = "Waiting for Flipper to reboot and reconnect…";
    $("install-status").dataset.sticky = "1";
    setStatus(
      "install-status",
      "The Flipper restarted into its updater. Waiting for it to finish updating and reconnect…",
      "ok",
    );
    track("installer_done", {});
    await disconnect();
    setStatus("connect-status", "");
    state.busy = false;
    startPostRebootPolling();
    return;
  } catch (e) {
    log("error", e.stack || e.message);
    state.updating = false;
    if (state.session && !state.session.closed && !state.streaming) {
      try {
        await state.session.startScreenStream();
        state.streaming = true;
        hideScreenOverlay();
      } catch (err) {
        log("warn", "Could not resume screen stream: " + err.message);
        showScreenOverlay("Live screen unavailable");
      }
    }
    let msg;
    if (e instanceof InstallError) msg = e.message;
    else if (e instanceof RpcError) msg = `The Flipper stopped the copy (${e.status}). Nothing was flashed. Check the SD card has room and works, then try again.`;
    else msg = `The install stopped: ${e.message} Nothing was flashed; the Flipper still runs what it had.`;
    $("install-status").dataset.sticky = "1";
    setStatus("install-status", msg, "bad");
    track("installer_error", { kind: e instanceof InstallError ? "install" : e instanceof RpcError ? e.status : "other" });
  }
  state.busy = false;
  refresh();
}

// ---- Page setup ----------------------------------------------------------

function init() {
  if (!WebSerialTransport.supported() || !window.isSecureContext) {
    $("unsupported").hidden = false;
    $("installer").hidden = true;
    track("installer_unsupported", {});
    return;
  }
  for (const r of document.querySelectorAll('input[name="source"]')) {
    r.addEventListener("change", () => {
      const file = r.value === "file" && r.checked;
      if (!r.checked) return;
      $("file-pick").hidden = !file;
      $("release-pick").hidden = file;
      preparePackage();
    });
  }
  $("show-pre").addEventListener("change", () => {
    fillReleases();
    preparePackage();
  });
  $("release").addEventListener("change", () => {
    showReleaseInfo();
    preparePackage();
  });
  $("file").addEventListener("change", preparePackage);
  $("connect").addEventListener("click", onConnectClick);
  $("install").addEventListener("click", install);
  for (const btn of remoteButtons()) {
    btn.addEventListener("click", () => enqueueInput(btn.dataset.key));
  }
  const saveBtn = $("save-png");
  if (saveBtn) saveBtn.addEventListener("click", saveScreenPng);
  window.addEventListener("keydown", handleKeydown);
  const stopWait = $("stop-wait");
  if (stopWait) stopWait.addEventListener("click", cancelPolling);
  window.addEventListener("beforeunload", (e) => {
    if (state.busy) e.preventDefault();
  });
  refresh();
  loadReleases().then(preparePackage);
  tryAutoConnect();
}

init();
