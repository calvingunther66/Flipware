// The /update/ page: wires the installer (js/flipper/*) to the page.
// SPDX-License-Identifier: GPL-3.0-or-later

import { WebSerialTransport, RpcSession, NoCliError, RpcError } from "./flipper/rpc.js";
import { gunzip, untar, readPackage } from "./flipper/tar.js";
import { inspectDevice, checkFit, installPackage, InstallError } from "./flipper/installer.js";
import { renderScreenFrame, clearScreen } from "./flipper/screen.js";
import { loadReleases as fetchReleases, loadPackageSha256 } from "./releases-api.js";

const $ = (id) => document.getElementById(id);
const track = (name, params) => {
  if (window.gtag) window.gtag("event", name, params || {});
};

const state = {
  releases: [],
  pkg: null, // { folder, files, manifest, label }
  downloaded: new Map(), // release tag -> unpacked package
  transport: null,
  session: null,
  device: null,
  streaming: false,
  unsubscribeScreen: null,
  busy: false,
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

function refresh() {
  const problems = state.device && state.pkg ? checkFit(state.device, state.pkg) : [];
  if (state.device && state.pkg && problems.length) setStatus("install-status", problems.join(" "), "bad");
  else if (!state.busy && !$("install-status").dataset.sticky) setStatus("install-status", "");
  const ready = state.pkg || (fromRelease() && selectedRelease());
  $("install").disabled = state.busy || !ready || !state.session || problems.length > 0;
  $("connect").disabled = state.busy;
  $("release").disabled = state.busy;
  $("file").disabled = state.busy;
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
    const { releases, source } = await fetchReleases();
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
  } else if (Array.isArray(r.assets) && r.assets.some((a) => a.name === "SHA256SUMS")) {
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

function setScreenUpdating(updating) {
  $("screen").hidden = updating;
  $("screen-updating").hidden = !updating;
}

function resetScreen() {
  if (state.unsubscribeScreen) {
    state.unsubscribeScreen();
    state.unsubscribeScreen = null;
  }
  state.streaming = false;
  setScreenUpdating(false);
  clearScreen($("screen"));
}

async function startScreenStream(session) {
  resetScreen();
  $("screen-wrap").hidden = false;
  state.streaming = true;
  state.unsubscribeScreen = session.onScreenFrame((frame) => {
    if (state.session !== session || !state.streaming) return;
    renderScreenFrame($("screen"), frame.data, frame.orientation);
  });
  try {
    await session.startScreenStream();
  } catch (e) {
    resetScreen();
    $("screen-wrap").hidden = true;
    log("warn", "Live screen preview unavailable: " + e.message);
  }
}

async function stopScreenStreamSafely(session) {
  const wasStreaming = state.streaming;
  if (state.unsubscribeScreen) {
    state.unsubscribeScreen();
    state.unsubscribeScreen = null;
  }
  state.streaming = false;
  if (!wasStreaming || !session || session.closed) return;
  try {
    await session.stopScreenStream();
  } catch (e) {
    log("warn", "Could not stop screen stream cleanly: " + e.message);
  }
}

async function disconnect() {
  resetScreen();
  $("device").hidden = true;
  const t = state.transport;
  state.transport = state.session = state.device = null;
  if (t) await t.close();
}

async function connect() {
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
  await disconnect();
  state.busy = true;
  refresh();
  try {
    setStatus("connect-status", "Connecting…");
    await transport.open();
  } catch (e) {
    state.busy = false;
    refresh();
    log("error", `${e.name}: ${e.message}`);
    setStatus("connect-status", "The Flipper's USB port is busy. Close qFlipper, lab.flipper.net and any other tab or app using it, then try again.", "bad");
    return;
  }
  state.transport = transport;
  transport.onClose(() => {
    if (state.transport !== transport) return;
    resetScreen();
    state.transport = state.session = state.device = null;
    $("device").hidden = true;
    if (!state.busy) setStatus("connect-status", "The Flipper was disconnected.", "warn");
    refresh();
  });
  const session = new RpcSession(transport, { log });
  try {
    await session.start();
    const device = await inspectDevice(session);
    state.session = session;
    state.device = device;
    showDevice(device);
    await startScreenStream(session);
    setStatus("connect-status", "Connected.", "ok");
    track("installer_connect", { result: "ok" });
  } catch (e) {
    log("error", e.stack || e.message);
    await disconnect();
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
}

function showDevice(d) {
  $("d-name").textContent = d.name;
  $("d-firmware").textContent = d.firmware + (d.branch && !/^\d|^flpw/.test(d.branch) ? ` (${d.branch})` : "");
  $("d-target").textContent = d.target ? `Flipper Zero, target f${d.target}` : "unknown";
  $("d-sd").textContent = d.sdPresent ? `${mb(d.sdFree)} free` : "none found";
  $("device").hidden = false;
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

async function install() {
  if (!state.session) return;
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
    setStatus("install-status", "Installing. Keep the Flipper plugged in and this tab open.");
    await stopScreenStreamSafely(state.session);
    if (!$("screen-wrap").hidden) setScreenUpdating(true);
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
    $("stage").textContent = "Done here. The Flipper is updating.";
    $("install-status").dataset.sticky = "1";
    setStatus(
      "install-status",
      "The Flipper restarted into its updater. Watch its screen: it flashes the firmware, unpacks the files and restarts again on its own. Leave it plugged in until it's back on the desktop. You can close this page.",
      "ok",
    );
    track("installer_done", {});
    const t = state.transport;
    resetScreen();
    state.transport = state.session = state.device = null;
    $("device").hidden = true;
    setStatus("connect-status", "");
    setTimeout(() => t && t.close(), 500);
  } catch (e) {
    log("error", e.stack || e.message);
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
  $("connect").addEventListener("click", connect);
  $("install").addEventListener("click", install);
  window.addEventListener("beforeunload", (e) => {
    if (state.busy) e.preventDefault();
  });
  refresh();
  loadReleases().then(preparePackage);
}

init();
