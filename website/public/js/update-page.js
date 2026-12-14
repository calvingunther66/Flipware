// The /update/ page: wires the installer (js/flipper/*) to the page.
// SPDX-License-Identifier: GPL-3.0-or-later

import { WebSerialTransport, RpcSession, NoCliError, RpcError, INPUT_TYPE } from "./flipper/rpc.js";
import { gunzip, untar, readPackage } from "./flipper/tar.js";
import { inspectDevice, checkFit, installPackage, InstallError, MIN_BATTERY_LEVEL, describeStatus, removeUpdateFolder } from "./flipper/installer.js";
import { renderScreenFrame, clearScreen, exportScaledPngDataUrl } from "./flipper/screen.js";
import {
  loadReleases as fetchReleases,
  loadPackageSha256,
  releaseHasSums,
  buildDownloadUrl,
  buildMobileInstallUrl,
  DIRECTORY_URL,
  REPO,
} from "./releases-api.js";
import { render } from "./markdown.js";
import { announcePolite } from "./a11y-announce.js";

const STORAGE_KEY = "flipware_selected_release";

const $ = (id) => document.getElementById(id);
const track = (name, params) => {
  if (window.gtag) window.gtag("event", name, params || {});
};

export const pollConfig = {
  intervalMs: 3000,
  timeoutMs: 180000,
};

const CHANNEL_STORAGE_KEY = "flipware-channel";
const UNRELEASED_CHANGELOG_URL = "https://github.com/calvingunther66/flipware/blob/dev/CHANGELOG.md#unreleased";

function readSavedChannel() {
  try {
    const saved = window.localStorage?.getItem(CHANNEL_STORAGE_KEY);
    return saved === "dev" ? "dev" : "release";
  } catch (e) {
    return "release";
  }
}

function saveChannel(channel) {
  try {
    window.localStorage?.setItem(CHANNEL_STORAGE_KEY, channel);
  } catch (e) {
    // Ignore storage errors (e.g., private browsing).
  }
}

const state = {
  releases: [],
  releasesLoaded: false,
  releasesError: false,
  usbSupported: true,
  channel: "release",
  pkg: null, // { folder, files, manifest, label }
  downloaded: new Map(), // `${tag}:${pkgName}` -> unpacked package
  transport: null,
  session: null,
  device: null,
  streaming: false,
  hasFrame: false,
  updating: false,
  unsubscribeScreen: null,
  inputQueue: Promise.resolve(),
  busy: false,
  requestedTag: "",
  missingTag: "",
  userDisconnected: false,
  polling: false,
  pollTimer: null,
  pollToken: 0,
};

const mb = (n) => (n / 1048576).toFixed(1) + " MB";

function readSavedRelease() {
  try {
    return window.localStorage.getItem(STORAGE_KEY) || "";
  } catch {
    return "";
  }
}

function saveSelectedRelease(tag) {
  try {
    if (tag) window.localStorage.setItem(STORAGE_KEY, tag);
  } catch {
    // Ignore storage errors in restricted browser modes.
  }
}

function updateUrlTag(tag) {
  try {
    const url = new URL(window.location.href);
    if (tag) url.searchParams.set("tag", tag);
    else url.searchParams.delete("tag");
    window.history.replaceState(null, "", url.pathname + url.search + url.hash);
  } catch {
    // Ignore history errors in restricted environments.
  }
}

function parseVersion(tag) {
  const clean = String(tag || "").trim().replace(/^(?:flpw-|v)/i, "");
  const m = /^(\d+(?:\.\d+)*)(?:[-.](.+))?$/.exec(clean);
  if (!m) return null;
  return {
    nums: m[1].split(".").map((n) => parseInt(n, 10)),
    pre: m[2] ? m[2].toLowerCase() : "",
  };
}

function compareVersions(installed, target) {
  const a = parseVersion(installed);
  const b = parseVersion(target);
  if (a && b) {
    const len = Math.max(a.nums.length, b.nums.length);
    for (let i = 0; i < len; i++) {
      const diff = (b.nums[i] || 0) - (a.nums[i] || 0);
      if (diff !== 0) return diff;
    }
    if (!a.pre && !b.pre) return 0;
    if (a.pre && !b.pre) return 1;
    if (!a.pre && b.pre) return -1;
    return b.pre.localeCompare(a.pre, undefined, { numeric: true });
  }
  const ai = state.releases.findIndex((r) => r.tag.toLowerCase() === installed.toLowerCase());
  const bi = state.releases.findIndex((r) => r.tag.toLowerCase() === target.toLowerCase());
  if (ai >= 0 && bi >= 0) return ai - bi;
  return null;
}

function compareFirmware(device, release) {
  if (!device || !release) return null;
  const fork = (device.info?.firmware_origin_fork || "").trim();
  const ver = (device.info?.firmware_version || "").trim();
  const target = (release.tag || "").trim();
  if (!target) return null;
  const isFlipware = /^flipware$/i.test(fork) || /^flpw-/i.test(ver);
  if (!isFlipware) {
    return { text: `Switching from ${device.firmware}`, cta: "Install", kind: "" };
  }
  if (!ver) {
    return { text: `Update available: ${target}`, cta: "Update", kind: "ok" };
  }
  if (ver.toLowerCase() === target.toLowerCase()) {
    return { text: `Up to date (${ver})`, cta: "Reinstall", kind: "ok" };
  }
  const cmp = compareVersions(ver, target);
  if (cmp === null) {
    return { text: `Installed: ${ver} · Selected: ${target}`, cta: "Install", kind: "" };
  }
  if (cmp > 0) {
    return { text: `Update available: ${ver} → ${target}`, cta: "Update", kind: "ok" };
  }
  if (cmp < 0) {
    return { text: `Older release selected (${ver} → ${target})`, cta: "Install", kind: "warn" };
  }
  return { text: `Up to date (${ver})`, cta: "Reinstall", kind: "ok" };
}

function formatBytes(n) {
  if (n < 1024) return `${n} B`;
  if (n < 1048576) return `${Math.round(n / 1024)} KB`;
  if (n < 1073741824) return `${(n / 1048576).toFixed(1)} MB`;
  return `${(n / 1073741824).toFixed(1)} GB`;
}

function log(level, msg) {
  const line = `[${new Date().toISOString().slice(11, 19)}] ${level}: ${msg}\n`;
  $("log").textContent += line;
}

function setStatus(id, text, kind = "", options = {}) {
  const el = $(id);
  el.textContent = "";
  el.className = "status" + (kind ? " " + kind : "");
  const actions = options.actions || [];
  const link = options.link || null;
  if (!text && !actions.length && !link) return;
  if (text) el.append(document.createTextNode(text));
  if (actions.length || link) {
    const wrap = document.createElement("span");
    wrap.className = "status-actions" + (options.blockActions ? " status-actions-row" : "");
    for (const act of actions) {
      const btn = document.createElement("button");
      btn.type = "button";
      btn.className = "btn-inline";
      btn.textContent = act.label;
      if (act.disabled) btn.disabled = true;
      btn.addEventListener("click", act.onClick);
      wrap.append(btn);
    }
    if (link) {
      const a = document.createElement("a");
      a.className = "status-link";
      a.href = link.href;
      a.textContent = link.text;
      wrap.append(a);
    }
    el.append(wrap);
  }
}

function remoteButtons() {
  return document.querySelectorAll(".remote-btn");
}

function showScreenOverlay(text) {
  const overlay = $("screen-overlay");
  const label = $("screen-overlay-text");
  if (label) label.textContent = text;
  if (overlay) overlay.hidden = false;
  if (text) announcePolite(text);
}

function hideScreenOverlay() {
  const overlay = $("screen-overlay");
  const label = $("screen-overlay-text");
  if (overlay) overlay.hidden = true;
  if (label) label.textContent = "";
}

function refresh() {
  const problems = state.device ? checkFit(state.device, state.pkg) : [];
  if (state.device && problems.length) setStatus("install-status", problems.join(" "), "bad");
  else if (!state.busy && !state.polling && !$("install-status").dataset.sticky) setStatus("install-status", "");
  const ready = state.pkg || (fromRelease() && selectedRelease());
  const cmp = state.device && fromRelease() ? compareFirmware(state.device, selectedRelease()) : null;
  const vs = $("version-status");
  if (vs) {
    if (cmp) {
      const changed = vs.hidden || vs.textContent !== cmp.text;
      vs.textContent = cmp.text;
      vs.className = "version-status" + (cmp.kind ? " " + cmp.kind : "");
      vs.hidden = false;
      if (changed) announcePolite(cmp.text);
    } else {
      vs.textContent = "";
      vs.className = "version-status";
      vs.hidden = true;
    }
  }
  const connected = !!state.session;
  $("install").textContent = cmp ? cmp.cta : "Install";
  $("install").disabled = state.busy || state.polling || !ready || !connected || problems.length > 0;
  $("connect").textContent = connected ? "Disconnect" : "Connect";
  $("connect").disabled = state.busy;
  const stopWait = $("stop-wait");
  if (stopWait) stopWait.hidden = !state.polling;
  $("release").disabled = state.busy;
  $("file").disabled = state.busy;
  for (const btn of document.querySelectorAll(".channel-btn")) btn.disabled = state.busy;
  if ($("recheck-sd")) $("recheck-sd").disabled = state.busy || !state.session;
  const remoteDisabled = !connected || state.busy || state.updating;
  for (const btn of remoteButtons()) btn.disabled = remoteDisabled;
  const screenWrap = $("screen-wrap");
  if (screenWrap) {
    if (remoteDisabled) screenWrap.setAttribute("aria-disabled", "true");
    else screenWrap.removeAttribute("aria-disabled");
  }
  const saveBtn = $("save-png");
  if (saveBtn) saveBtn.disabled = !connected || !state.hasFrame || state.updating;
  updateBluetoothLinks();
}

// ---- Step 1: the package -------------------------------------------------

function isDevRelease(r) {
  return r?.channel === "dev" || r?.tag === "flpw-dev";
}

function formatDate(iso) {
  return iso ? new Date(iso).toLocaleDateString(undefined, { year: "numeric", month: "short", day: "numeric" }) : "";
}

function releaseLabel(r) {
  const date = formatDate(r.date);
  return `${r.name}${r.prerelease ? " (pre-release)" : ""}${date ? " · " + date : ""}`;
}

function devBuildName(r) {
  if (r?.package?.name) {
    const m = /^flipper-z-f7-update-(.+)\.tgz$/.exec(r.package.name);
    if (m) return m[1];
  }
  return r?.name || r?.tag || "flpw-dev";
}

function devRelease() {
  return state.releases.find((r) => isDevRelease(r) && r.package) || null;
}

function packageCacheKey(r) {
  return r?.package ? `${r.tag}:${r.package.name}` : r?.tag || "";
}

function fillReleases({ initial = false } = {}) {
  const sel = $("release");
  const prev = sel.value;
  const tagged = state.releases.filter((r) => !isDevRelease(r));
  let desiredTag = prev;
  if (initial) {
    state.missingTag = "";
    const urlTag = state.requestedTag;
    if (urlTag) {
      const match = tagged.find((r) => r.package && r.tag === urlTag);
      if (match) {
        if (match.prerelease) $("show-pre").checked = true;
        desiredTag = match.tag;
        if (state.channel !== "release") setChannel("release", { persist: false });
      } else if (urlTag === "flpw-dev" && devRelease()) {
        setChannel("dev", { persist: false });
      } else {
        state.missingTag = urlTag;
        desiredTag = "";
        if (state.channel !== "release") setChannel("release", { persist: false });
      }
    } else {
      const savedTag = readSavedRelease();
      if (savedTag) {
        const match = tagged.find((r) => r.package && r.tag === savedTag);
        if (match) {
          if (match.prerelease) $("show-pre").checked = true;
          desiredTag = match.tag;
        }
      }
    }
  }
  const pre = $("show-pre").checked;
  const list = tagged.filter((r) => r.package && (pre || !r.prerelease));
  sel.innerHTML = "";
  if (!list.length) {
    const o = document.createElement("option");
    o.textContent = tagged.length ? "No release with an update package yet" : "No releases found";
    sel.append(o);
    showReleaseInfo();
    return;
  }
  for (const r of list) {
    const o = document.createElement("option");
    o.value = r.tag;
    o.textContent = releaseLabel(r);
    sel.append(o);
  }
  if (desiredTag && list.some((r) => r.tag === desiredTag)) {
    sel.value = desiredTag;
  }
  showReleaseInfo();
}

function fromRelease() {
  return document.querySelector('input[name="source"]:checked').value === "release";
}

function selectedRelease() {
  if (state.channel === "dev") return devRelease();
  return state.releases.find((r) => !isDevRelease(r) && r.tag === $("release").value) || null;
}

function updateBluetoothLinks() {
  const installLink = $("mobile-install-link");
  const downloadLink = $("mobile-download-link");
  if (!installLink && !downloadLink) return;
  const r = selectedRelease();
  const origin = window.location?.origin;
  if (r && r.package) {
    if (installLink) {
      installLink.href = buildMobileInstallUrl(r, origin);
      installLink.removeAttribute("aria-disabled");
      installLink.removeAttribute("tabindex");
    }
    if (downloadLink) {
      downloadLink.href = buildDownloadUrl(r.tag, r.package.name, origin);
      downloadLink.setAttribute("download", r.package.name);
      downloadLink.removeAttribute("aria-disabled");
      downloadLink.removeAttribute("tabindex");
    }
  } else {
    if (installLink) {
      installLink.removeAttribute("href");
      installLink.setAttribute("aria-disabled", "true");
      installLink.setAttribute("tabindex", "-1");
    }
    if (downloadLink) {
      downloadLink.removeAttribute("href");
      downloadLink.setAttribute("aria-disabled", "true");
      downloadLink.setAttribute("tabindex", "-1");
    }
  }
}

function showDevSummary() {
  const title = $("dev-build-title");
  const meta = $("dev-build-meta");
  if (!title || !meta) return;
  title.textContent = "";
  meta.textContent = "";
  if (!state.releasesLoaded) {
    title.textContent = state.releasesError ? "Couldn't load the dev build" : "Loading dev build…";
    updateBluetoothLinks();
    return;
  }
  const r = devRelease();
  if (!r) {
    title.textContent = "No dev build available yet";
    meta.append("Check back after the next passing dev build, or see ");
    const a = document.createElement("a");
    a.href = UNRELEASED_CHANGELOG_URL;
    a.textContent = "Unreleased changelog";
    meta.append(a);
    updateBluetoothLinks();
    return;
  }
  const date = formatDate(r.date);
  title.textContent = `${devBuildName(r)}${date ? " · " + date : ""}`;
  meta.append(`${r.package.name}, ${mb(r.package.size)}. `);
  const a = document.createElement("a");
  a.href = UNRELEASED_CHANGELOG_URL;
  a.textContent = "Unreleased changelog";
  meta.append(a);
  updateBluetoothLinks();
}

function renderChannel() {
  const isDev = state.channel === "dev";
  const relBtn = $("channel-release");
  const devBtn = $("channel-dev");
  if (relBtn) relBtn.setAttribute("aria-pressed", String(!isDev));
  if (devBtn) devBtn.setAttribute("aria-pressed", String(isDev));
  if ($("release-controls")) $("release-controls").hidden = isDev;
  if ($("release-info")) $("release-info").hidden = isDev;
  if ($("release-notes") && isDev) $("release-notes").hidden = true;
  if ($("dev-summary")) $("dev-summary").hidden = !isDev;
  if ($("dev-warning")) $("dev-warning").hidden = !isDev;
  if (isDev) showDevSummary();
  else showReleaseInfo();
}

function setChannel(channel, { persist = true } = {}) {
  const next = channel === "dev" ? "dev" : "release";
  state.channel = next;
  if (persist) saveChannel(next);
  renderChannel();
}

let fullNotesPromise = null;
async function loadReleaseNotes() {
  if (fullNotesPromise) return fullNotesPromise;
  fullNotesPromise = fetchReleases()
    .then(({ releases }) => {
      const byTag = new Map(releases.map((r) => [r.tag, r]));
      for (const rel of state.releases) {
        const full = byTag.get(rel.tag);
        if (full) {
          rel.notes = full.notes ?? "";
          if (full.url) rel.url = full.url;
        } else if (rel.notes === undefined) {
          rel.notes = "";
        }
      }
      showReleaseInfo();
    })
    .catch((e) => {
      fullNotesPromise = null;
      log("error", "Loading release notes: " + e.message);
      const notesBody = $("release-notes-body");
      if (notesBody) notesBody.innerHTML = "<p>Couldn't load release notes.</p>";
    });
  return fullNotesPromise;
}

function showReleaseInfo() {
  if (state.channel === "dev") return;
  const r = selectedRelease();
  const info = $("release-info");
  const notesBox = $("release-notes");
  const notesBody = $("release-notes-body");
  info.textContent = "";
  if (!r) {
    if (notesBox) notesBox.hidden = true;
    if (notesBody) notesBody.textContent = "";
    updateBluetoothLinks();
    return;
  }
  info.append(`${r.package.name}, ${mb(r.package.size)}`);
  const releaseUrl = r.url || (r.tag ? `https://github.com/${REPO}/releases/tag/${encodeURIComponent(r.tag)}` : "");
  if (releaseUrl) {
    info.append(" · ");
    const a = document.createElement("a");
    a.href = releaseUrl;
    a.target = "_blank";
    a.rel = "noopener";
    a.textContent = "View on GitHub";
    info.append(a);
  }
  if (notesBox && notesBody) {
    notesBox.hidden = false;
    if (typeof r.notes === "string") {
      notesBody.innerHTML = r.notes.trim() ? render(r.notes, { headingOffset: 2 }) : "<p>No release notes provided.</p>";
    } else if (notesBox.open) {
      notesBody.innerHTML = "<p>Loading release notes…</p>";
      loadReleaseNotes();
    } else {
      notesBody.textContent = "";
    }
  }
  updateBluetoothLinks();
}

async function loadReleases() {
  state.releasesError = false;
  setStatus("package-status", "");
  try {
    const { releases, source } = await fetchReleases({ view: "installer" });
    if (source !== "site") log("info", "Release list came straight from GitHub; the site's copy wasn't available.");
    state.releases = releases;
    state.releasesLoaded = true;
    fillReleases({ initial: true });
    renderChannel();
    return true;
  } catch (e) {
    state.releasesError = true;
    log("error", "Loading releases: " + e.message);
    $("release").innerHTML = "<option>Couldn't load the releases</option>";
    renderChannel();
    setStatus("package-status", "Couldn't load the list of releases from GitHub. Try again or use a local package.", "bad", {
      actions: [{ label: "Retry", onClick: () => loadReleases().then((ok) => ok && preparePackage()) }],
    });
    return false;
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
  const cacheKey = packageCacheKey(r);
  if (state.downloaded.has(cacheKey)) return state.downloaded.get(cacheKey);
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
  const label = isDevRelease(r) ? devBuildName(r) : r.name;
  const pkg = await unpack(bytes, label);
  setStatus("package-status", `${label} downloaded.${checked}`, expectedSha ? "ok" : "warn");
  track("installer_package", { source: "release", release: r.tag, channel: state.channel });
  state.downloaded.set(cacheKey, pkg);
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
      pkg = r ? state.downloaded.get(packageCacheKey(r)) || null : null;
      if (r && !pkg) {
        if (state.missingTag && state.channel !== "dev") {
          const suffix = state.usbSupported ? " It's downloaded and checked when you press Install." : "";
          setStatus("package-status", `Release "${state.missingTag}" wasn't found; showing ${r.name} instead.${suffix}`, "warn");
        } else if (state.usbSupported) {
          setStatus("package-status", "It's downloaded and checked when you press Install.");
        }
      }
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

function resetScreen() {
  if (state.unsubscribeScreen) {
    state.unsubscribeScreen();
    state.unsubscribeScreen = null;
  }
  state.streaming = false;
  state.hasFrame = false;
  state.updating = false;
  hideScreenOverlay();
  clearScreen($("screen"));
}

function hideDevice() {
  resetScreen();
  $("device").hidden = true;
  const ws = $("workspace");
  if (ws) ws.classList.remove("connected");
}

async function startScreenStream(session) {
  resetScreen();
  state.streaming = true;
  state.unsubscribeScreen = session.onScreenFrame((frame) => {
    if (state.session !== session || !state.streaming || state.updating) return;
    if (!renderScreenFrame($("screen"), frame.data, frame.orientation)) return;
    if (!state.hasFrame) {
      state.hasFrame = true;
      hideScreenOverlay();
      refresh();
    }
  });
  try {
    await session.startScreenStream();
  } catch (e) {
    resetScreen();
    if (state.session === session) showScreenOverlay("Live screen unavailable");
    log("warn", "Live screen preview unavailable: " + e.message);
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
  if ((e.target && e.target.closest && e.target.closest("dialog")) || document.querySelector("dialog[open]")) return;
  if (e.key === "Enter" && e.target && e.target.closest && e.target.closest("button, a, summary")) return;
  e.preventDefault();
  enqueueInput(key);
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

function describePortOpenError(e) {
  switch (e && e.name) {
    case "NetworkError":
      return "Couldn't open the Flipper's USB port (it may be busy or disconnected). Close qFlipper, lab.flipper.net and any other tab or app using it, then try again.";
    case "InvalidStateError":
      return "The Flipper's USB port is already open in this browser. Close any other tab using it, or unplug and replug the Flipper.";
    case "SecurityError":
    case "NotAllowedError":
      return "The browser blocked access to the Flipper's USB port. Check your OS USB permissions (on Linux, check the dialout/uucp group) and try again.";
    default:
      return `Couldn't open the Flipper's USB port (${(e && e.name) || "error"}: ${(e && e.message) || "unknown error"}). Unplug and replug the Flipper, then try again.`;
  }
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
      setStatus("connect-status", describePortOpenError(e), "bad", {
        actions: [{ label: "Retry", onClick: connect }],
        link: { href: "/faq/#no-answer", text: "Troubleshooting FAQ" },
      });
    }
    return false;
  }
  state.transport = transport;
  bindTransportClose(transport);
  const session = new RpcSession(transport, { log });
  try {
    await session.start();
    const device = await inspectDevice(session);
    state.session = session;
    state.device = device;
    showDevice(device);
    await startScreenStream(session);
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
        setStatus(
          "connect-status",
          "The Flipper didn't answer. If it has a PIN, unlock it, then connect again. If it's on a screen that uses USB (like Bad USB or U2F), go back to the desktop first.",
          "bad",
          {
            actions: [{ label: "Retry", onClick: connect }],
            link: { href: "/faq/#no-answer", text: "Troubleshooting FAQ" },
          },
        );
        track("installer_connect", { result: "no_answer" });
      } else {
        setStatus("connect-status", "Connecting failed: " + e.message, "bad", {
          actions: [{ label: "Retry", onClick: connect }],
          link: { href: "/faq/#no-answer", text: "Troubleshooting FAQ" },
        });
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
  $("device").hidden = true;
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
    setStatus("connect-status", "Couldn't open the list of USB devices: " + e.message, "bad", {
      actions: [{ label: "Retry", onClick: connect }],
      link: { href: "/faq/#no-answer", text: "Troubleshooting FAQ" },
    });
    return;
  }
  await openTransport(transport, { silent: false, connectMessage: "Connected." });
}

function onConnectClick() {
  if (state.session || state.transport) return manualDisconnect();
  return connect();
}

function setDeviceField(id, text, kind = "") {
  const el = $(id);
  el.textContent = text;
  el.className = kind;
}

function showDevice(d) {
  $("d-name").textContent = d.name;
  const fwMeta = [];
  if (d.branch && !/^\d|^flpw/.test(d.branch)) fwMeta.push(d.branch);
  if (d.firmwareBuildDate) fwMeta.push(d.firmwareBuildDate);
  $("d-firmware").textContent = d.firmware + (fwMeta.length ? ` (${fwMeta.join(", ")})` : "");
  $("d-target").textContent = d.target ? `Flipper Zero, target f${d.target}` : "unknown";
  if (Number.isFinite(d.batteryLevel)) {
    const stateText = d.chargeState ? ` (${d.chargeState})` : "";
    const low = d.batteryLevel < MIN_BATTERY_LEVEL;
    setDeviceField("d-battery", `${d.batteryLevel}%${stateText}${low ? `, below ${MIN_BATTERY_LEVEL}% minimum` : ""}`, low ? "bad" : "");
  } else {
    setDeviceField("d-battery", "Unavailable");
  }

  if (d.radioAlive === true) {
    const label = d.radioVersion ? `${d.radioVersion}${d.radioStackType ? ` (${d.radioStackType})` : ""}` : "Alive";
    setDeviceField("d-radio", label);
  } else if (d.radioAlive === false) {
    setDeviceField("d-radio", "Corrupt (radio stack not running)", "bad");
  } else {
    setDeviceField("d-radio", "Unavailable");
  }

  if (d.sdPresent) {
    const sdText =
      d.sdTotal > 0
        ? `${formatBytes(Math.max(0, d.sdTotal - d.sdFree))} / ${formatBytes(d.sdTotal)} (${formatBytes(d.sdFree)} free)`
        : `${formatBytes(d.sdFree)} free`;
    setDeviceField("d-sd", sdText);
  } else {
    setDeviceField("d-sd", "none found", "bad");
  }
  if ($("sd-hint")) $("sd-hint").hidden = d.sdPresent;

  if (d.intPresent) {
    const intUsed = Math.max(0, d.intTotal - d.intFree);
    setDeviceField("d-int", `${formatBytes(intUsed)} / ${formatBytes(d.intTotal)}`);
  } else {
    setDeviceField("d-int", "Unavailable");
  }

  if (d.databasesPresent === true) {
    setDeviceField("d-db", "Present");
  } else if (d.databasesPresent === false) {
    setDeviceField("d-db", "Missing", "warn");
  } else {
    setDeviceField("d-db", "Unavailable");
  }
  $("device").hidden = false;
  const ws = $("workspace");
  if (ws) ws.classList.add("connected");
}

async function recheckSd() {
  if (!state.session || !state.device || state.busy) return;
  state.busy = true;
  refresh();
  try {
    const sd = await state.session.storageInfo("/ext");
    state.device.sdPresent = true;
    state.device.sdTotal = sd.totalSpace;
    state.device.sdFree = sd.freeSpace;
    try {
      const extFiles = await state.session.listOrEmpty("/ext");
      state.device.databasesPresent = extFiles.some((f) => f.name === "Manifest");
    } catch (e) {
      state.device.databasesPresent = null;
    }
    log("info", `SD card re-check: ${mb(sd.freeSpace)} free`);
  } catch (e) {
    state.device.sdPresent = false;
    state.device.sdTotal = 0;
    state.device.sdFree = 0;
    state.device.databasesPresent = null;
    log("info", "SD card re-check: none found");
  }
  showDevice(state.device);
  state.busy = false;
  refresh();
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
        { link: { href: "/faq/#stuck", text: "Recovery FAQ" } },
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
        await startScreenStream(session);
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
        { link: { href: "/faq/#stuck", text: "Recovery FAQ" } },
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
      hardwareRegion: state.device.region,
      onStage: (s) => {
        $("stage").textContent = s;
        log("info", s);
      },
      onLog: (level, msg) => log(level, msg),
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
    $("device").hidden = true;
    setStatus("connect-status", "");
    state.busy = false;
    startPostRebootPolling();
    return;
  } catch (e) {
    log("error", e.stack || e.message);
    state.updating = false;
    if (state.session && !state.session.closed && !state.streaming) {
      await startScreenStream(state.session);
    }
    let msg;
    if (e instanceof InstallError) msg = e.message;
    else if (e instanceof RpcError) msg = `The Flipper stopped the copy (${describeStatus(e.status)}). Nothing was flashed. Check the SD card has room and works, then try again.`;
    else msg = `The install stopped: ${e.message} Nothing was flashed; the Flipper still runs what it had.`;
    msg += " If the Flipper stops responding, hold LEFT + BACK for 5 seconds to enter DFU mode.";
    const actions = [{ label: "Retry", onClick: install }];
    if (e instanceof InstallError && e.staleFolder) {
      const folder = e.staleFolder;
      actions.push({ label: "Clean stale update", onClick: (ev) => cleanStaleUpdate(folder, ev.currentTarget) });
    }
    $("install-status").dataset.sticky = "1";
    setStatus("install-status", msg, "bad", {
      actions,
      link: { href: "/faq/#stuck", text: "Recovery FAQ" },
      blockActions: true,
    });
    track("installer_error", { kind: e instanceof InstallError ? "install" : e instanceof RpcError ? e.status : "other" });
  }
  state.busy = false;
  refresh();
}

async function cleanStaleUpdate(folder, btn) {
  if (!state.session) {
    $("install-status").dataset.sticky = "1";
    setStatus("install-status", "Connect your Flipper first to clean the stale update folder.", "warn");
    return;
  }
  if (state.busy) return;
  state.busy = true;
  if (btn) btn.disabled = true;
  refresh();
  setStatus("install-status", `Removing SD/update/${folder}…`);
  try {
    await removeUpdateFolder(state.session, folder);
    log("info", `Removed stale update folder /ext/update/${folder}`);
    try {
      const sd = await state.session.storageInfo("/ext");
      if (state.device) {
        state.device.sdPresent = true;
        state.device.sdTotal = sd.totalSpace;
        state.device.sdFree = sd.freeSpace;
        showDevice(state.device);
      }
    } catch (e) {
      // Ignore refresh error; folder deletion already succeeded.
    }
    $("install-status").dataset.sticky = "1";
    setStatus("install-status", `Removed stale update folder SD/update/${folder}.`, "ok");
  } catch (e) {
    log("error", e.stack || e.message);
    $("install-status").dataset.sticky = "1";
    setStatus(
      "install-status",
      `Couldn't remove SD/update/${folder}: ${e instanceof RpcError ? describeStatus(e.status) : e.message}. If the Flipper stops responding, hold LEFT + BACK for 5 seconds to enter DFU mode.`,
      "bad",
      {
        actions: [{ label: "Clean stale update", onClick: (ev) => cleanStaleUpdate(folder, ev.currentTarget) }],
        link: { href: "/faq/#stuck", text: "Recovery FAQ" },
        blockActions: true,
      },
    );
  }
  state.busy = false;
  refresh();
}

// ---- Log export ----------------------------------------------------------

async function copyLog() {
  const text = $("log").textContent;
  const status = $("log-status");
  if (navigator.clipboard && typeof navigator.clipboard.writeText === "function") {
    try {
      await navigator.clipboard.writeText(text);
      if (status) status.textContent = "Copied.";
      return;
    } catch (e) {
      // Fall through to fallback below.
    }
  }
  let copied = false;
  if (typeof document.execCommand === "function") {
    const ta = document.createElement("textarea");
    ta.value = text;
    ta.setAttribute("readonly", "");
    ta.style.position = "fixed";
    ta.style.opacity = "0";
    document.body.append(ta);
    ta.select();
    try {
      copied = document.execCommand("copy");
    } catch (e) {
      copied = false;
    }
    ta.remove();
  }
  if (status) status.textContent = copied ? "Copied." : "Copy unavailable — use Download log.";
}

function downloadLog() {
  const text = $("log").textContent;
  const blob = new Blob([text], { type: "text/plain;charset=utf-8" });
  const url = URL.createObjectURL(blob);
  const a = document.createElement("a");
  a.href = url;
  a.download = "flipware-installer-log.txt";
  document.body.append(a);
  a.click();
  a.remove();
  URL.revokeObjectURL(url);
  if ($("log-status")) $("log-status").textContent = "Downloaded.";
}

let copyChannelTimer = null;
async function copyChannelUrl() {
  const input = $("channel-url");
  const btn = $("copy-channel-url");
  const status = $("channel-copy-status");
  const text = input?.value || DIRECTORY_URL;
  let copied = false;
  if (navigator.clipboard && typeof navigator.clipboard.writeText === "function") {
    try {
      await navigator.clipboard.writeText(text);
      copied = true;
    } catch {
      copied = false;
    }
  }
  if (!copied && input) {
    input.focus();
    input.select();
    if (typeof document.execCommand === "function") {
      try {
        copied = document.execCommand("copy");
      } catch {
        copied = false;
      }
    }
  }
  if (copied && btn) {
    btn.textContent = "Copied";
    if (copyChannelTimer) clearTimeout(copyChannelTimer);
    copyChannelTimer = setTimeout(() => {
      btn.textContent = "Copy";
      copyChannelTimer = null;
    }, 1500);
    if (copyChannelTimer && typeof copyChannelTimer.unref === "function") copyChannelTimer.unref();
  }
  if (status) status.textContent = copied ? "Update channel URL copied." : "Select the update channel URL to copy.";
}

// ---- Page setup ----------------------------------------------------------

function init() {
  state.usbSupported = WebSerialTransport.supported() && window.isSecureContext;
  if (!state.usbSupported) {
    const title = $("page-title");
    const lede = $("page-lede");
    if (title) title.textContent = "Install on your phone";
    if (lede) {
      lede.textContent =
        "Your phone browser cannot use USB, so install Flipware over Bluetooth with the Flipper Mobile App or subscribe to the update channel.";
    }
    if ($("source-choice")) $("source-choice").hidden = true;
    if ($("file-pick")) $("file-pick").hidden = true;
    if ($("step-connect")) $("step-connect").hidden = true;
    if ($("step-install")) $("step-install").hidden = true;
    if ($("step-bluetooth")) $("step-bluetooth").hidden = false;
    track("installer_unsupported", {});
  }
  state.requestedTag = new URLSearchParams(window.location.search).get("tag") || "";
  for (const r of document.querySelectorAll('input[name="source"]')) {
    r.addEventListener("change", () => {
      const file = r.value === "file" && r.checked;
      if (!r.checked) return;
      $("file-pick").hidden = !file;
      $("release-pick").hidden = file;
      preparePackage();
    });
  }
  for (const btn of document.querySelectorAll(".channel-btn")) {
    btn.addEventListener("click", () => {
      if (state.busy || btn.dataset.channel === state.channel) return;
      state.missingTag = "";
      setChannel(btn.dataset.channel, { persist: true });
      preparePackage();
    });
  }
  setChannel(readSavedChannel(), { persist: false });
  $("show-pre").addEventListener("change", () => {
    const before = $("release").value;
    state.missingTag = "";
    fillReleases();
    const after = selectedRelease()?.tag || "";
    if (after && after !== before) {
      saveSelectedRelease(after);
      updateUrlTag(after);
    }
    preparePackage();
  });
  $("release").addEventListener("change", () => {
    state.missingTag = "";
    const r = selectedRelease();
    if (r) {
      saveSelectedRelease(r.tag);
      updateUrlTag(r.tag);
    }
    showReleaseInfo();
    preparePackage();
  });
  const notesBox = $("release-notes");
  if (notesBox) {
    notesBox.addEventListener("toggle", () => {
      if (!notesBox.open) return;
      const r = selectedRelease();
      if (r && typeof r.notes !== "string") {
        $("release-notes-body").innerHTML = "<p>Loading release notes…</p>";
        loadReleaseNotes();
      }
    });
  }
  if ($("copy-channel-url")) $("copy-channel-url").addEventListener("click", copyChannelUrl);
  $("file").addEventListener("change", preparePackage);
  $("connect").addEventListener("click", onConnectClick);
  $("install").addEventListener("click", install);
  for (const btn of remoteButtons()) {
    btn.addEventListener("click", () => enqueueInput(btn.dataset.key));
  }
  const saveBtn = $("save-png");
  if (saveBtn) saveBtn.addEventListener("click", saveScreenPng);
  const screenWrap = $("screen-wrap");
  if (screenWrap) screenWrap.addEventListener("keydown", handleKeydown);
  if ($("recheck-sd")) $("recheck-sd").addEventListener("click", recheckSd);
  if ($("copy-log")) $("copy-log").addEventListener("click", copyLog);
  if ($("download-log")) $("download-log").addEventListener("click", downloadLog);
  const stopWait = $("stop-wait");
  if (stopWait) stopWait.addEventListener("click", cancelPolling);
  window.addEventListener("beforeunload", (e) => {
    if (state.busy) e.preventDefault();
  });
  refresh();
  loadReleases().then((ok) => ok && preparePackage());
  if (state.usbSupported) tryAutoConnect();
}

init();
