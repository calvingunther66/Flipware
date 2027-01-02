// The /update/ page: wires the installer (js/flipper/*) to the page.
// SPDX-License-Identifier: GPL-3.0-or-later

import { WebSerialTransport, RpcSession, RpcError } from "./flipper/rpc.js";
import { FlipperConnection } from "./flipper/connection.js";
import { gunzip, untar, readPackage } from "./flipper/tar.js";
import {
  inspectDevice,
  checkFit,
  installPackage,
  InstallError,
  MIN_BATTERY_LEVEL,
  describeStatus,
  removeUpdateFolder,
} from "./flipper/installer.js";
import { createLiveScreenController } from "./flipper/remote.js";
import {
  isFocusable,
  transferFocus,
  preserveFocus,
  createDialogFocus,
  setDisabledWithFocus,
  setHiddenWithFocus,
  setBusyButtonState,
} from "./flipper/focus.js";
import { createConfirmModal } from "./flipper/confirm-modal.js";
import {
  readRestoreArchive,
  triggerDownload,
  backupInternalStorage,
  restoreInternalStorage,
} from "./flipper/backup.js";
import {
  loadReleases as fetchReleases,
  loadReleaseNotes as fetchReleaseNotes,
  loadPackageSha256,
  loadDfuSha256,
  releaseHasSums,
  buildDownloadUrl,
  buildMobileInstallUrl,
  buildCustomMobileInstallUrl,
  DIRECTORY_URL,
  REPO,
} from "./releases-api.js";
import {
  DfuSeDevice,
  DfuError,
  isWebUsbSupported,
  isDfuUsbDevice,
  findKnownDfuDevices,
  requestDfuDevice,
  parseDfuFile,
  describeDfuError,
} from "./flipper/dfu.js";
import { render } from "./markdown.js";
import { announcePolite } from "./a11y-announce.js";
import { createProgressScheduler } from "./flipper/progress-scheduler.js";
import { initLogToolbar } from "./log-toolbar.js";
import { setStatus, renderConnectError } from "./status-banner.js";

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
const UNRELEASED_CHANGELOG_URL =
  "https://github.com/calvingunther66/flipware/blob/dev/CHANGELOG.md#unreleased";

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
  updating: false,
  busy: false,
  dfuActive: false,
  dfuPhase: "ready", // "reboot" | "ready" | "flashing" | "reconnect" | "retry"
  dfuDevices: [],
  dfuSelectedDevice: null,
  pendingDfuHandoff: false,
  pendingPostDfuFocus: false,
  requestedTag: "",
  requestedChannel: "",
  invalidChannel: "",
  missingTag: "",
  customUrl: "",
  customUrlError: "",
  rawCustomUrl: "",
  userDisconnected: false,
  polling: false,
  pollTimer: null,
  pollToken: 0,
  backupPrefTouched: false,
  pendingRestore: null,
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

function parseChannelParam(raw) {
  const trimmed = String(raw || "").trim();
  if (!trimmed) return { channel: "", invalid: "" };
  const normalized = trimmed.toLowerCase();
  if (normalized === "release" || normalized === "dev") {
    return { channel: normalized, invalid: "" };
  }
  return { channel: "", invalid: trimmed };
}

function validateCustomPackageUrl(raw, { usbSupported = state.usbSupported } = {}) {
  const trimmed = String(raw || "").trim();
  if (!trimmed) return { url: "", error: "" };
  let parsed;
  try {
    parsed = new URL(trimmed);
  } catch {
    return {
      url: "",
      error: usbSupported
        ? "The custom package URL is invalid. Use an HTTPS link to a .tgz update package, or upload a local .tgz file instead."
        : "The custom package URL is invalid. Use an HTTPS link to a .tgz update package, or switch to an official release instead.",
    };
  }
  const isHttps = parsed.protocol === "https:";
  const isLocalHttp =
    parsed.protocol === "http:" &&
    (parsed.hostname === "localhost" ||
      parsed.hostname === "127.0.0.1" ||
      parsed.hostname === "[::1]");
  if (!isHttps && !isLocalHttp) {
    return {
      url: "",
      error: usbSupported
        ? `Custom package URL must use HTTPS (got "${parsed.protocol}"). Choose a release or upload a local .tgz file instead.`
        : `Custom package URL must use HTTPS (got "${parsed.protocol}"). Use an HTTPS link or switch to an official release instead.`,
    };
  }
  return { url: parsed.href, error: "" };
}

function customPackageLabel(url) {
  try {
    const parsed = new URL(url);
    const segment = parsed.pathname.split("/").filter(Boolean).pop();
    if (segment) return decodeURIComponent(segment);
  } catch {
    // Fall back to a generic label if decoding fails.
  }
  return "custom package";
}

function updateUrlParams({ channel, tag, url } = {}) {
  try {
    const nextUrl = new URL(window.location.href);
    const entries = [
      ["channel", channel],
      ["tag", tag],
      ["url", url],
    ];
    for (const [key, value] of entries) {
      if (value === undefined) continue;
      if (value) nextUrl.searchParams.set(key, value);
      else nextUrl.searchParams.delete(key);
    }
    window.history.replaceState(null, "", nextUrl.pathname + nextUrl.search + nextUrl.hash);
  } catch {
    // Ignore history errors in restricted environments.
  }
}

function updateUrlTag(tag) {
  updateUrlParams({ channel: null, tag: tag || null, url: null });
}

function parseVersion(tag) {
  const clean = String(tag || "")
    .trim()
    .replace(/^(?:flpw-|v)/i, "");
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

function applyInstallProgress(percent) {
  const rounded = Math.round(percent);
  $("bar").style.width = `${percent === 0 || percent === 100 ? percent : percent.toFixed(1)}%`;
  const progressBar = $("progress-bar");
  progressBar.setAttribute("aria-valuenow", String(rounded));
  progressBar.setAttribute("aria-valuetext", `${rounded}%`);
}

function applyMaintProgress(percent, stage = "") {
  const clamped = Number.isFinite(percent) ? Math.min(100, Math.max(0, percent)) : 0;
  const rounded = Math.round(clamped);
  const progress = $("maint-progress");
  const bar = $("maint-bar");
  const progressBar = $("maint-progress-bar");
  if (progress) progress.hidden = false;
  if (bar) bar.style.width = `${clamped === 0 || clamped === 100 ? clamped : clamped.toFixed(1)}%`;
  if (progressBar) {
    progressBar.setAttribute("aria-valuenow", String(rounded));
    progressBar.setAttribute("aria-valuetext", `${rounded}%`);
  }
  if ($("maint-stage") && stage !== undefined) $("maint-stage").textContent = stage;
}

const dialogFocus = createDialogFocus({
  container: () => $("device"),
  fallback: () => [$("maintenance-toggle"), $("connect")],
});

const dfuDialogFocus = createDialogFocus({
  container: () => $("step-connect"),
  fallback: () => [$("repair-dfu"), $("connect")],
});

function dfuLog(level, msg) {
  log(level, msg);
  const el = $("dfu-log");
  if (!el) return;
  const line = `[${new Date().toISOString().slice(11, 19)}] ${level}: ${msg}\n`;
  el.textContent += line;
  el.scrollTop = el.scrollHeight;
}

function applyDfuProgress(percent, stage) {
  const clamped = Number.isFinite(percent) ? Math.min(100, Math.max(0, percent)) : 0;
  const rounded = Math.round(clamped);
  const progress = $("dfu-progress");
  const bar = $("dfu-bar");
  const progressBar = $("dfu-progress-bar");
  if (progress) progress.hidden = false;
  if (bar) bar.style.width = `${clamped === 0 || clamped === 100 ? clamped : clamped.toFixed(1)}%`;
  if (progressBar) {
    progressBar.setAttribute("aria-valuenow", String(rounded));
    progressBar.setAttribute("aria-valuetext", `${rounded}%`);
  }
  if ($("dfu-stage") && stage !== undefined) $("dfu-stage").textContent = stage;
}

let confirmMaintenanceAction = Object.assign(() => Promise.resolve(false), {
  cancel() {},
});

let deviceInfoCopyTimer = null;

function hasInfoValue(value) {
  return value !== undefined && value !== null && String(value).trim() !== "";
}

export function buildDeviceInfoSections(device) {
  const info = device?.info && typeof device.info === "object" ? device.info : {};
  const used = new Set();
  const read = (key) => {
    if (Object.hasOwn(info, key)) used.add(key);
    const val = info[key];
    return hasInfoValue(val) ? String(val).trim() : "";
  };
  const pushRow = (rows, label, value) => {
    if (hasInfoValue(value)) rows.push({ label, value: String(value).trim() });
  };

  // Hardware
  const hardwareRows = [];
  pushRow(hardwareRows, "Name", read("hardware_name"));
  pushRow(hardwareRows, "Model", read("hardware_model"));
  pushRow(hardwareRows, "UID", read("hardware_uid"));
  const hwVer = read("hardware_ver");
  const hwTarget = read("hardware_target");
  const hwBody = read("hardware_body");
  const hwConnect = read("hardware_connect");
  if (hwVer && hwTarget && hwBody && hwConnect) {
    pushRow(hardwareRows, "Hardware revision", `${hwVer}.${hwTarget}.${hwBody}.${hwConnect}`);
  } else {
    pushRow(hardwareRows, "Hardware version", hwVer);
    pushRow(hardwareRows, "Hardware target", hwTarget);
    pushRow(hardwareRows, "Hardware body", hwBody);
    pushRow(hardwareRows, "Hardware connect", hwConnect);
  }
  pushRow(hardwareRows, "Display", read("hardware_display"));
  pushRow(hardwareRows, "Color", read("hardware_color"));
  const hwRegion = read("hardware_region") || read("hardware_region_builtin");
  pushRow(hardwareRows, "Region", hwRegion);
  pushRow(hardwareRows, "Region provisioned", read("hardware_region_provisioned"));
  pushRow(hardwareRows, "OTP version", read("hardware_otp_ver"));
  pushRow(hardwareRows, "Hardware timestamp", read("hardware_timestamp"));

  // Firmware
  const firmwareRows = [];
  pushRow(firmwareRows, "Origin fork", read("firmware_origin_fork"));
  pushRow(firmwareRows, "Origin Git", read("firmware_origin_git"));
  pushRow(firmwareRows, "Version", read("firmware_version"));
  const fwBranch = read("firmware_branch") || read("firmware_branch_name");
  pushRow(firmwareRows, "Branch", fwBranch);
  pushRow(firmwareRows, "Branch num", read("firmware_branch_num"));
  const fwCommit = read("firmware_commit") || read("firmware_commit_hash");
  pushRow(firmwareRows, "Commit", fwCommit);
  pushRow(firmwareRows, "Commit dirty", read("firmware_commit_dirty"));
  pushRow(firmwareRows, "Build date", read("firmware_build_date"));
  pushRow(firmwareRows, "Firmware target", read("firmware_target"));
  const apiMajor = read("firmware_api_major");
  const apiMinor = read("firmware_api_minor");
  if (apiMajor) {
    pushRow(firmwareRows, "API version", `${apiMajor}.${apiMinor || "0"}`);
  } else if (apiMinor) {
    pushRow(firmwareRows, "API minor", apiMinor);
  }

  // Radio Stack
  const radioRows = [];
  pushRow(radioRows, "Alive", read("radio_alive"));
  pushRow(radioRows, "Mode", read("radio_mode"));
  const stackMajor = read("radio_stack_major");
  const stackMinor = read("radio_stack_minor");
  const stackSub = read("radio_stack_sub");
  if (stackMajor) {
    const stackParts = [stackMajor];
    if (stackMinor || stackSub) stackParts.push(stackMinor || "0");
    if (stackSub) stackParts.push(stackSub);
    pushRow(radioRows, "Stack version", stackParts.join("."));
  }
  const stackType = read("radio_stack_type");
  if (stackType) {
    const typeLabel = device?.radioStackType
      ? `${stackType} (${device.radioStackType})`
      : stackType;
    pushRow(radioRows, "Stack type", typeLabel);
  }
  pushRow(radioRows, "Stack branch", read("radio_stack_branch"));
  pushRow(radioRows, "Stack release", read("radio_stack_release"));
  pushRow(radioRows, "Stack SRAM1", read("radio_stack_sram1"));
  pushRow(radioRows, "Stack SRAM2A", read("radio_stack_sram2a"));
  pushRow(radioRows, "Stack SRAM2B", read("radio_stack_sram2b"));
  pushRow(radioRows, "Stack Flash", read("radio_stack_flash"));
  const fusMajor = read("radio_fus_major");
  const fusMinor = read("radio_fus_minor");
  const fusSub = read("radio_fus_sub");
  if (fusMajor) {
    const fusParts = [fusMajor];
    if (fusMinor || fusSub) fusParts.push(fusMinor || "0");
    if (fusSub) fusParts.push(fusSub);
    pushRow(radioRows, "FUS version", fusParts.join("."));
  }
  pushRow(radioRows, "FUS SRAM2A", read("radio_fus_sram2a"));
  pushRow(radioRows, "FUS SRAM2B", read("radio_fus_sram2b"));
  pushRow(radioRows, "FUS Flash", read("radio_fus_flash"));
  pushRow(radioRows, "BLE MAC", read("radio_ble_mac"));

  // System
  const systemRows = [];
  const infoProtoMajor = read("protobuf_version_major");
  const infoProtoMinor = read("protobuf_version_minor");
  let protoVersion = "Unavailable";
  if (typeof device?.protobufMajor === "number" && typeof device?.protobufMinor === "number") {
    protoVersion = `${device.protobufMajor}.${device.protobufMinor}`;
  } else if (infoProtoMajor) {
    protoVersion = `${infoProtoMajor}.${infoProtoMinor || "0"}`;
  }
  pushRow(systemRows, "Protobuf version", protoVersion);

  const infoMajor = read("device_info_major") || read("format_major");
  const infoMinor = read("device_info_minor") || read("format_minor");
  if (infoMajor) {
    pushRow(systemRows, "Device info version", `${infoMajor}.${infoMinor || "0"}`);
  }
  pushRow(systemRows, "Enclave valid", read("enclave_valid"));
  const enclaveKeys = read("enclave_valid_keys") || read("enclave_keys_valid");
  pushRow(systemRows, "Enclave valid keys", enclaveKeys);
  pushRow(systemRows, "Debug", read("system_debug"));
  pushRow(systemRows, "Lock", read("system_lock"));
  pushRow(systemRows, "Hand orientation", read("system_orient"));
  pushRow(systemRows, "Legacy sleep", read("system_sleep_legacy"));
  pushRow(systemRows, "Stealth mode", read("system_stealth"));
  pushRow(systemRows, "Heap track", read("system_heap_track"));
  pushRow(systemRows, "Boot mode", read("system_boot"));
  pushRow(systemRows, "Time format", read("system_locale_time"));
  pushRow(systemRows, "Date format", read("system_locale_date"));
  pushRow(systemRows, "Units", read("system_locale_unit"));
  pushRow(systemRows, "Log level", read("system_log_level"));

  // Other (any remaining keys from deviceInfo)
  const otherRows = Object.keys(info)
    .filter((key) => !used.has(key) && hasInfoValue(info[key]))
    .sort((a, b) => a.localeCompare(b))
    .map((key) => ({ label: key, value: String(info[key]).trim() }));

  return [
    { title: "Hardware", rows: hardwareRows },
    { title: "Firmware", rows: firmwareRows },
    { title: "Radio Stack", rows: radioRows },
    { title: "System", rows: systemRows },
    { title: "Other", rows: otherRows },
  ].filter((section) => section.rows.length > 0);
}

export function formatDeviceInfoText(sections) {
  return sections
    .map((section) => {
      const lines = section.rows.map((row) => `${row.label}: ${row.value}`);
      return `[${section.title}]\n${lines.join("\n")}`;
    })
    .join("\n\n");
}

function clearDeviceInfoCopyFeedback() {
  if (deviceInfoCopyTimer) {
    clearTimeout(deviceInfoCopyTimer);
    deviceInfoCopyTimer = null;
  }
  const btn = $("device-info-copy");
  if (btn) btn.textContent = "Copy all";
  const status = $("device-info-copy-status");
  if (status) status.textContent = "";
}

function renderDeviceInfoDialog(device) {
  const body = $("device-info-body");
  if (!body) return;
  body.textContent = "";
  const subtitle = $("device-info-subtitle");
  if (subtitle) {
    subtitle.textContent = device?.name
      ? `${device.name} · ${device.firmware || ""}`.replace(/ · $/, "")
      : "";
  }
  const sections = buildDeviceInfoSections(device);
  for (const section of sections) {
    const group = document.createElement("section");
    group.className = "device-info-section";
    const heading = document.createElement("h3");
    heading.className = "device-info-section-title";
    heading.textContent = section.title;
    const dl = document.createElement("dl");
    dl.className = "device-meta device-info-list";
    for (const row of section.rows) {
      const rowEl = document.createElement("div");
      rowEl.className = "meta-row";
      const dt = document.createElement("dt");
      dt.textContent = `${row.label}:`;
      const dd = document.createElement("dd");
      dd.textContent = row.value;
      rowEl.append(dt, dd);
      dl.append(rowEl);
    }
    group.append(heading, dl);
    body.append(group);
  }
}

function openDeviceInfoDialog() {
  const dialog = $("device-info-dialog");
  if (!dialog || !state.device) return;
  clearDeviceInfoCopyFeedback();
  renderDeviceInfoDialog(state.device);
  dialogFocus.open(dialog, { trigger: $("device-info-open") });
}

function closeDeviceInfoDialog() {
  const dialog = $("device-info-dialog");
  clearDeviceInfoCopyFeedback();
  if (dialog && (dialog.open || dialog.hasAttribute("open"))) {
    dialogFocus.close(dialog);
  }
}

async function copyDeviceInfo() {
  if (!state.device) return;
  const btn = $("device-info-copy");
  const status = $("device-info-copy-status");
  const text = formatDeviceInfoText(buildDeviceInfoSections(state.device));
  let copied = false;
  if (typeof navigator.clipboard?.writeText === "function") {
    try {
      await navigator.clipboard.writeText(text);
      copied = true;
    } catch {
      copied = false;
    }
  }
  if (copied && btn) {
    btn.textContent = "Copied";
    if (deviceInfoCopyTimer) clearTimeout(deviceInfoCopyTimer);
    deviceInfoCopyTimer = setTimeout(() => {
      btn.textContent = "Copy all";
      deviceInfoCopyTimer = null;
    }, 1500);
    if (typeof deviceInfoCopyTimer?.unref === "function") {
      deviceInfoCopyTimer.unref();
    }
  }
  if (status) {
    status.textContent = copied
      ? "Device info copied."
      : "Clipboard unavailable. Copy the details from this dialog manually.";
  }
}

const progressScheduler = createProgressScheduler((id, { stage, percent }) => {
  if (id === "download") {
    setStatus("package-status", stage);
  } else if (id === "install") {
    applyInstallProgress(percent);
  }
});

let remote = null;

function updateBusyFallbacks() {
  return [$("connect"), $("main")];
}

function isBusyControlBlocked(el) {
  return Boolean(
    state.busy ||
      state.dfuActive ||
      connection.connecting ||
      el?.getAttribute("aria-disabled") === "true",
  );
}

function syncBusyActionButton(btn, { available, busy, fallback = updateBusyFallbacks } = {}) {
  if (!btn) return;
  if (!available) {
    setBusyButtonState(btn, false);
    setDisabledWithFocus(btn, true, fallback);
    return;
  }
  setBusyButtonState(btn, busy);
}

function refresh() {
  const problems = state.device ? checkFit(state.device, state.pkg) : [];
  if (state.device && problems.length) setStatus("install-status", problems.join(" "), "bad");
  else if (!state.busy && !state.polling && !$("install-status").dataset.sticky)
    setStatus("install-status", "");
  const usingCustomUrl = fromCustomUrl() || hasCustomUrlMode();
  const ready = state.pkg || (fromRelease() && !usingCustomUrl && selectedRelease());
  const cmp =
    state.device && fromRelease() && !usingCustomUrl
      ? compareFirmware(state.device, selectedRelease())
      : null;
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
  const busy = state.busy || state.dfuActive || connection.connecting;
  const stopWait = $("stop-wait");
  if (stopWait) {
    setHiddenWithFocus(stopWait, !state.polling, [$("connect"), $("install"), $("main")]);
  }
  const installAvailable = !state.polling && Boolean(ready) && connected && problems.length === 0;
  $("install").textContent = cmp ? cmp.cta : "Install";
  syncBusyActionButton($("install"), {
    available: installAvailable,
    busy,
    fallback: () =>
      state.polling ? [$("stop-wait"), $("connect"), $("main")] : updateBusyFallbacks(),
  });
  $("connect").textContent = connected ? "Disconnect" : "Connect";
  setBusyButtonState($("connect"), busy);
  setDisabledWithFocus($("repair-dfu"), state.busy || state.dfuActive, updateBusyFallbacks);
  setDisabledWithFocus(
    $("dfu-detected-action"),
    state.busy || state.dfuActive,
    updateBusyFallbacks,
  );
  setDisabledWithFocus($("radio-hint-repair"), state.busy || state.dfuActive, updateBusyFallbacks);
  if (state.dfuPhase === "reboot" && !connected && !state.busy && !state.dfuActive) {
    setDfuPhase("ready");
  } else {
    syncDfuPrimaryButton();
  }
  setDisabledWithFocus($("release"), state.busy || state.dfuActive, updateBusyFallbacks);
  setDisabledWithFocus($("file"), state.busy || state.dfuActive, updateBusyFallbacks);
  setDisabledWithFocus($("custom-url-reset"), state.busy || state.dfuActive, updateBusyFallbacks);
  for (const btn of document.querySelectorAll(".channel-btn")) {
    setDisabledWithFocus(btn, state.busy || state.dfuActive, updateBusyFallbacks);
  }
  syncBusyActionButton($("recheck-sd"), { available: connected, busy });
  setDisabledWithFocus($("device-info-open"), !state.device, updateBusyFallbacks);
  const sdReady = !!(state.device && state.device.sdPresent);
  const maintAvailable = connected && !state.polling;
  const intStorageAvailable = maintAvailable && sdReady;
  const backupBox = $("backup-before-install");
  setDisabledWithFocus(
    backupBox,
    busy || state.polling || (connected && !sdReady),
    updateBusyFallbacks,
  );
  syncBusyActionButton($("maint-backup"), { available: intStorageAvailable, busy });
  syncBusyActionButton($("maint-restore"), { available: intStorageAvailable, busy });
  syncBusyActionButton($("maint-reboot-os"), { available: maintAvailable, busy });
  syncBusyActionButton($("maint-reboot-dfu"), { available: maintAvailable, busy });
  syncBusyActionButton($("maint-factory-reset"), { available: maintAvailable, busy });
  if ($("maint-sd-note")) $("maint-sd-note").hidden = !connected || sdReady;
  if (remote) remote.syncDisabled();
  updateBluetoothLinks();
}

// ---- Step 1: the package -------------------------------------------------

function isDevRelease(r) {
  return r?.channel === "dev" || r?.tag === "flpw-dev";
}

function formatDate(iso) {
  return iso
    ? new Date(iso).toLocaleDateString(undefined, {
        year: "numeric",
        month: "short",
        day: "numeric",
      })
    : "";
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

function selectedSource() {
  return document.querySelector('input[name="source"]:checked')?.value || "release";
}

function fromRelease() {
  return selectedSource() === "release";
}

function fromFile() {
  return selectedSource() === "file";
}

function fromCustomUrl() {
  return selectedSource() === "url";
}

function hasCustomUrlMode() {
  return !!(state.customUrl || state.customUrlError);
}

function setSourceRadio(value) {
  const target = document.querySelector(`input[name="source"][value="${value}"]`);
  if (target) target.checked = true;
}

function clearCustomUrlState({ updateUrl = true } = {}) {
  const hadCustomUrl = hasCustomUrlMode() || !!state.rawCustomUrl;
  state.customUrl = "";
  state.customUrlError = "";
  state.rawCustomUrl = "";
  if (updateUrl && hadCustomUrl) {
    updateUrlParams({ url: null });
  }
}

function ensureCustomUrlOption() {
  let option = $("source-url-option");
  if (option) return option;
  const container = $("source-choice")?.querySelector(".choice-options");
  if (!container) return null;
  option = document.createElement("label");
  option.id = "source-url-option";
  const radio = document.createElement("input");
  radio.type = "radio";
  radio.name = "source";
  radio.value = "url";
  radio.addEventListener("change", () => {
    if (!radio.checked) return;
    syncSourceUi();
    preparePackage();
  });
  option.append(radio, " Custom URL");
  container.append(option);
  return option;
}

function syncSourceUi() {
  const customActive = hasCustomUrlMode();
  const customPick = $("custom-url-pick");
  const releasePick = $("release-pick");
  const filePick = $("file-pick");

  if (customActive) {
    ensureCustomUrlOption();
    setSourceRadio("url");
    if (customPick) {
      customPick.hidden = false;
      const nameEl = $("custom-url-name");
      const valueEl = $("custom-url-value");
      const noticeEl = $("custom-url-notice");
      const displayUrl = state.customUrl || state.rawCustomUrl;
      if (nameEl) {
        nameEl.textContent = state.customUrl
          ? customPackageLabel(state.customUrl)
          : "Invalid custom URL";
      }
      if (valueEl) valueEl.textContent = displayUrl;
      if (noticeEl) noticeEl.hidden = !state.customUrl;
    }
    if (releasePick) releasePick.hidden = true;
    if (filePick) filePick.hidden = true;
    return;
  }

  $("source-url-option")?.remove();
  if (fromCustomUrl() || !document.querySelector('input[name="source"]:checked')) {
    setSourceRadio("release");
  }
  if (customPick) customPick.hidden = true;
  const fileMode = state.usbSupported && fromFile();
  if (releasePick) releasePick.hidden = fileMode;
  if (filePick) filePick.hidden = !fileMode;
}

function resetCustomUrl() {
  if (state.busy) return;
  const releaseFocusTarget = () =>
    (state.channel === "dev" ? $("channel-dev") : $("release")) || $("channel-release");
  clearCustomUrlState({ updateUrl: true });
  setSourceRadio("release");
  if ($("release-pick")) $("release-pick").hidden = false;
  const target = releaseFocusTarget();
  transferFocus($("custom-url-pick"), target) || transferFocus($("package-status"), target);
  syncSourceUi();
  refresh();
  announcePolite("Switched to official releases.");
  if (state.releasesError && !state.releasesLoaded) {
    loadReleases().then((ok) => ok && preparePackage());
  } else {
    preparePackage();
  }
}

function selectedRelease() {
  if (state.channel === "dev") return devRelease();
  return state.releases.find((r) => !isDevRelease(r) && r.tag === $("release").value) || null;
}

function disableFallbackLinks(installLink, downloadLinks) {
  if (installLink) {
    installLink.removeAttribute("href");
    installLink.setAttribute("aria-disabled", "true");
    installLink.setAttribute("tabindex", "-1");
  }
  for (const downloadLink of downloadLinks) {
    downloadLink.removeAttribute("href");
    downloadLink.removeAttribute("download");
    downloadLink.setAttribute("aria-disabled", "true");
    downloadLink.setAttribute("tabindex", "-1");
  }
}

function updateFallbackCopy(mode) {
  const bluetoothNote = $("bluetooth-note");
  if (bluetoothNote) {
    if (mode === "custom-url") {
      bluetoothNote.textContent =
        "Pair your Flipper Zero in the Flipper Mobile App first, then tap below to install the custom package.";
    } else if (mode === "custom-url-error") {
      bluetoothNote.textContent =
        "Fix the custom package URL above or switch to an official release to enable Bluetooth install and download links.";
    } else {
      bluetoothNote.textContent =
        "Pair your Flipper Zero in the Flipper Mobile App first, then tap below to start the update.";
    }
  }
  const desktopTarget = $("desktop-fallback-target");
  if (desktopTarget) {
    desktopTarget.textContent =
      mode === "custom-url" || mode === "custom-url-error"
        ? "the custom package"
        : "the selected release package";
  }
}

function updateBluetoothLinks() {
  const installLink = $("mobile-install-link");
  const downloadLinks = [$("mobile-download-link"), $("desktop-download-link")].filter(Boolean);
  if (state.customUrlError) {
    updateFallbackCopy("custom-url-error");
    disableFallbackLinks(installLink, downloadLinks);
    return;
  }
  if (state.customUrl) {
    updateFallbackCopy("custom-url");
    if (!installLink && !downloadLinks.length) return;
    const label = customPackageLabel(state.customUrl);
    if (installLink) {
      installLink.href = buildCustomMobileInstallUrl(state.customUrl, { version: label });
      installLink.removeAttribute("aria-disabled");
      installLink.removeAttribute("tabindex");
    }
    for (const downloadLink of downloadLinks) {
      downloadLink.href = state.customUrl;
      downloadLink.setAttribute("download", label);
      downloadLink.removeAttribute("aria-disabled");
      downloadLink.removeAttribute("tabindex");
    }
    return;
  }
  updateFallbackCopy("release");
  if (!installLink && !downloadLinks.length) return;
  const r = selectedRelease();
  const origin = window.location?.origin;
  if (r && r.package) {
    if (installLink) {
      installLink.href = buildMobileInstallUrl(r, origin);
      installLink.removeAttribute("aria-disabled");
      installLink.removeAttribute("tabindex");
    }
    const dlUrl = buildDownloadUrl(r.tag, r.package.name, origin);
    for (const downloadLink of downloadLinks) {
      downloadLink.href = dlUrl;
      downloadLink.setAttribute("download", r.package.name);
      downloadLink.removeAttribute("aria-disabled");
      downloadLink.removeAttribute("tabindex");
    }
  } else {
    disableFallbackLinks(installLink, downloadLinks);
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
  if (isDev) $("release-notes-body")?.removeAttribute("aria-busy");
  if ($("dev-summary")) $("dev-summary").hidden = !isDev;
  if ($("dev-warning")) $("dev-warning").hidden = !isDev;
  if (isDev) showDevSummary();
  else showReleaseInfo();
}

function setChannel(channel, { persist = true } = {}) {
  const next = channel === "dev" ? "dev" : "release";
  state.channel = next;
  if (persist) saveChannel(next);
  const backupBox = $("backup-before-install");
  if (backupBox && !state.backupPrefTouched) {
    backupBox.checked = next === "dev";
  }
  renderChannel();
}

const notesPromises = new Map();
function beginReleaseNotesLoad(release) {
  if (!release?.tag) return Promise.resolve();
  if (notesPromises.has(release.tag)) return notesPromises.get(release.tag);
  return preserveFocus(
    $("release-notes"),
    () => {
      const notesBody = $("release-notes-body");
      if (notesBody) {
        notesBody.setAttribute("aria-busy", "true");
        notesBody.innerHTML = "<p>Loading release notes…</p>";
      }
      announcePolite("Loading release notes…");
      return loadReleaseNotes(release);
    },
    { fallback: () => [$("release-notes")?.querySelector("summary"), $("release")] },
  );
}

async function loadReleaseNotes(release = selectedRelease()) {
  if (!release?.tag) return;
  const tag = release.tag;
  if (typeof release.notes === "string") {
    if (state.channel !== "dev" && selectedRelease()?.tag === tag) showReleaseInfo();
    return;
  }
  let p = notesPromises.get(tag);
  if (!p) {
    p = fetchReleaseNotes(release)
      .then((data) => {
        release.notes = typeof data?.notes === "string" ? data.notes : "";
        if (data?.url) release.url = data.url;
        if (state.channel !== "dev" && selectedRelease()?.tag === tag) {
          showReleaseInfo();
          if ($("release-notes")?.open) {
            announcePolite(
              release.notes.trim() ? "Release notes loaded." : "No release notes provided.",
            );
          }
        }
      })
      .catch((e) => {
        log("error", "Loading release notes: " + e.message);
        if (state.channel !== "dev" && selectedRelease()?.tag === tag) {
          const notesBody = $("release-notes-body");
          if (notesBody) {
            notesBody.removeAttribute("aria-busy");
            notesBody.textContent = "";
            const p = document.createElement("p");
            setStatus(p, "Couldn't load release notes.", "bad", {
              focusKeyPrefix: "status:release-notes",
              actions: [{ label: "Retry", onClick: () => beginReleaseNotesLoad(release) }],
            });
            notesBody.append(p);
          }
          if ($("release-notes")?.open) {
            announcePolite("Couldn't load release notes.");
          }
        }
      })
      .finally(() => {
        if (notesPromises.get(tag) === p) notesPromises.delete(tag);
      });
    notesPromises.set(tag, p);
  }
  return p;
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
    if (notesBody) {
      notesBody.removeAttribute("aria-busy");
      notesBody.textContent = "";
    }
    updateBluetoothLinks();
    return;
  }
  info.append(`${r.package.name}, ${mb(r.package.size)}`);
  const releaseUrl =
    r.url || (r.tag ? `https://github.com/${REPO}/releases/tag/${encodeURIComponent(r.tag)}` : "");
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
      notesBody.removeAttribute("aria-busy");
      notesBody.innerHTML = r.notes.trim()
        ? render(r.notes, { headingOffset: 1 })
        : "<p>No release notes provided.</p>";
    } else if (notesBox.open) {
      beginReleaseNotesLoad(r);
    } else {
      notesBody.removeAttribute("aria-busy");
      notesBody.textContent = "";
    }
  }
  updateBluetoothLinks();
}

let releasesPromise = null;
async function loadReleases() {
  if (releasesPromise) return releasesPromise;
  const run = preserveFocus(
    $("step-firmware"),
    async () => {
      state.releasesError = false;
      setStatus("package-status", "");
      try {
        const { releases, source } = await fetchReleases({ view: "installer" });
        if (source !== "site")
          log("info", "Release list came straight from GitHub; the site's copy wasn't available.");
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
        if (!hasCustomUrlMode()) {
          setStatus(
            "package-status",
            "Couldn't load the list of releases from GitHub. Try again or use a local package.",
            "bad",
            {
              actions: [
                {
                  label: "Retry",
                  onClick: () => loadReleases().then((ok) => ok && preparePackage()),
                },
              ],
            },
          );
        }
        return false;
      }
    },
    {
      fallback: () => [
        state.channel === "dev" ? $("channel-dev") : $("release"),
        $("channel-release"),
        $("file"),
      ],
    },
  ).finally(() => {
    if (releasesPromise === run) releasesPromise = null;
  });
  releasesPromise = run;
  return run;
}

async function sha256(bytes) {
  const d = await crypto.subtle.digest("SHA-256", bytes);
  return [...new Uint8Array(d)].map((b) => b.toString(16).padStart(2, "0")).join("");
}

async function fetchWithProgress(url, size, onProgress) {
  const res = await fetch(url);
  if (!res.ok)
    throw new Error(
      (await res.json().catch(() => ({}))).error || `download failed (HTTP ${res.status})`,
    );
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
  log(
    "info",
    `Package ${label}: folder ${pkg.folder}, ${pkg.files.length} files, target ${pkg.manifest.Target || "?"}`,
  );
  return pkg;
}

// Releases are downloaded when Install is pressed, not before.
async function prepareRelease() {
  const r = selectedRelease();
  if (!r) return null;
  const cacheKey = packageCacheKey(r);
  if (state.downloaded.has(cacheKey)) return state.downloaded.get(cacheKey);
  const url = `/api/download/${encodeURIComponent(r.tag)}/${encodeURIComponent(r.package.name)}`;
  let downloadActive = true;
  let bytes;
  let expectedSha;
  try {
    [bytes, expectedSha] = await Promise.all([
      fetchWithProgress(url, r.package.size, (got, total) => {
        if (!downloadActive) return;
        const pct = total ? Math.floor((got / total) * 100) : null;
        const text = `Downloading ${r.package.name}: ${total ? pct + "%" : mb(got)}`;
        progressScheduler.schedule("download", { stage: text, percent: pct });
      }),
      r.package.sha256
        ? Promise.resolve(r.package.sha256)
        : loadPackageSha256(r).catch((e) => {
            throw new InstallError(
              `Couldn't fetch the release's checksum (${e.message}). Try again; nothing was flashed.`,
            );
          }),
    ]);
  } finally {
    downloadActive = false;
    progressScheduler.cancel("download");
  }
  let checked = "";
  if (expectedSha) {
    const got = await sha256(bytes);
    if (got !== expectedSha) {
      throw new InstallError(
        `The download doesn't match the release's checksum (got ${got.slice(0, 12)}…, expected ${expectedSha.slice(0, 12)}…). Try again; if it keeps happening, tell us on GitHub.`,
      );
    }
    checked = " Checksum matches the release.";
  } else if (releaseHasSums(r)) {
    checked =
      " The release's checksum file doesn't list this package, so the download couldn't be checked against it.";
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

async function prepareCustomUrlPackage(url) {
  if (!state.usbSupported) return null;
  const label = customPackageLabel(url);
  const cacheKey = `url:${url}`;
  const readyMsg = `Custom package ${label} ready from ${url}. Unverified source: packages from custom URLs aren't checked against an official release checksum.`;
  if (state.downloaded.has(cacheKey)) {
    const cached = state.downloaded.get(cacheKey);
    setStatus("package-status", readyMsg, "warn");
    return cached;
  }
  let downloadActive = true;
  let bytes;
  try {
    bytes = await fetchWithProgress(url, 0, (got, total) => {
      if (!downloadActive) return;
      const pct = total ? Math.floor((got / total) * 100) : null;
      const text = `Downloading ${label}: ${total ? pct + "%" : mb(got)}`;
      progressScheduler.schedule("download", { stage: text, percent: pct });
    });
  } catch (err) {
    if (err instanceof TypeError) {
      throw new InstallError(
        state.usbSupported
          ? `Couldn't download custom package from ${url} (blocked by CORS or network error). Download the .tgz file and upload it as a local package instead.`
          : `Couldn't download custom package from ${url} (blocked by CORS or network error). Check the URL or switch to an official release instead.`,
      );
    }
    throw new InstallError(
      state.usbSupported
        ? `Couldn't download custom package from ${url} (${err.message}). Check the URL, or download the .tgz file and upload it as a local package instead.`
        : `Couldn't download custom package from ${url} (${err.message}). Check the URL or switch to an official release instead.`,
    );
  } finally {
    downloadActive = false;
    progressScheduler.cancel("download");
  }
  const pkg = await unpack(bytes, label);
  setStatus("package-status", readyMsg, "warn");
  track("installer_package", { source: "url" });
  state.downloaded.set(cacheKey, pkg);
  return pkg;
}

async function prepareFile(file) {
  const bytes = new Uint8Array(await file.arrayBuffer());
  const pkg = await unpack(bytes, file.name);
  setStatus(
    "package-status",
    `${file.name} is ready. Packages from your own computer aren't checked against a release.`,
    "warn",
  );
  track("installer_package", { source: "file" });
  return pkg;
}

let packageJob = 0;
async function preparePackage() {
  return preserveFocus(
    $("package-status"),
    async () => {
      const job = ++packageJob;
      state.pkg = null;
      refresh();
      setStatus("package-status", "");
      try {
        let pkg = null;
        if (fromFile()) {
          const f = $("file").files[0];
          if (!f) return;
          pkg = await prepareFile(f);
        } else if (state.customUrlError) {
          setStatus("package-status", state.customUrlError, "bad");
          return;
        } else if (state.customUrl) {
          if (!state.usbSupported) return;
          pkg = await prepareCustomUrlPackage(state.customUrl);
        } else {
          const r = selectedRelease();
          pkg = r ? state.downloaded.get(packageCacheKey(r)) || null : null;
          if (r && !pkg) {
            const warnings = [];
            if (state.invalidChannel) {
              warnings.push(
                `Unknown channel "${state.invalidChannel}" ignored; using ${state.channel} channel.`,
              );
            }
            if (state.missingTag && state.channel !== "dev") {
              warnings.push(
                `Release "${state.missingTag}" wasn't found; showing ${r.name} instead.`,
              );
            }
            if (warnings.length) {
              const suffix = state.usbSupported
                ? " It's downloaded and checked when you press Install."
                : "";
              setStatus("package-status", `${warnings.join(" ")}${suffix}`, "warn");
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
        const options =
          fromCustomUrl() && state.customUrl
            ? {
                actions: [
                  { label: "Retry", onClick: () => preparePackage() },
                  { label: "Use an official release", onClick: () => resetCustomUrl() },
                ],
              }
            : {};
        setStatus("package-status", e.message, "bad", options);
      }
      refresh();
    },
    {
      fallback: () => [
        $("install"),
        $("connect"),
        $("custom-url-reset"),
        state.channel === "dev" ? $("channel-dev") : $("release"),
        $("channel-release"),
        $("file"),
      ],
    },
  );
}

// ---- Step 2: the Flipper -------------------------------------------------

function hideDevice() {
  state.updating = false;
  state.pendingRestore = null;
  progressScheduler.cancel("install");
  if (remote) remote.detachSession();
  confirmMaintenanceAction.cancel();
  const restoreDlg = $("maint-restore-dialog");
  if (restoreDlg && (restoreDlg.open || restoreDlg.hasAttribute("open")))
    dialogFocus.close(restoreDlg);
  closeDeviceInfoDialog();
  if ($("maint-progress")) $("maint-progress").hidden = true;
  if ($("maint-stage")) $("maint-stage").textContent = "";
  if ($("maint-status")) setStatus("maint-status", "");
  setHiddenWithFocus($("device"), true, [$("connect"), $("install")]);
  const ws = $("workspace");
  if (ws) ws.classList.remove("connected");
}

function stopPolling() {
  state.pollToken++;
  state.polling = false;
  if (state.pollTimer) {
    clearTimeout(state.pollTimer);
    state.pollTimer = null;
  }
}

const connection = new FlipperConnection({
  log,
  canAutoReconnect: () => !state.userDisconnected && !state.busy && !state.polling,
  onStateChange: (status) => {
    if (status === "connecting") setStatus("connect-status", "Connecting…");
    refresh();
    if (status === "connected" && state.pendingPostDfuFocus) {
      state.pendingPostDfuFocus = false;
      focusPostDfuTarget();
    } else if (status === "disconnected") {
      state.pendingPostDfuFocus = false;
    }
  },
  onConnected: async ({ session, transport, auto }) => {
    const device = await inspectDevice(session);
    state.transport = transport;
    state.session = session;
    state.device = device;
    showDevice(device);
    if (remote) await remote.attachSession(session);
    setStatus("connect-status", auto ? "Auto-connected via USB." : "Connected.", "ok");
    if (state.pendingDfuHandoff) {
      state.pendingPostDfuFocus = completePostDfuHandoff(device);
    }
    track("installer_connect", { result: "ok" });
  },
  onBeforeDisconnect: async () => {
    state.transport = state.session = state.device = null;
    if (remote) await remote.detachSession();
    hideDevice();
  },
  onDisconnected: ({ reason }) => {
    state.transport = state.session = state.device = null;
    hideDevice();
    if (reason === "unexpected" && !state.busy && !state.polling) {
      setStatus("connect-status", "The Flipper was disconnected.", "warn");
    }
    refresh();
  },
});

async function disconnect() {
  await connection.disconnect({ manual: false, reason: "internal" });
}

async function tryAutoConnect() {
  if (state.userDisconnected || state.busy || state.session) return false;
  const res = await connection.tryAutoReconnect();
  refresh();
  return res.ok;
}

function isConnectButtonBusy() {
  return (
    state.busy || connection.connecting || $("connect")?.getAttribute("aria-disabled") === "true"
  );
}

async function manualDisconnect() {
  if (isConnectButtonBusy()) return;
  return preserveFocus(
    $("step-connect"),
    async () => {
      state.userDisconnected = true;
      stopPolling();
      state.busy = true;
      refresh();
      await connection.disconnect({ manual: true, reason: "manual" });
      $("device").hidden = true;
      setStatus("connect-status", "Disconnected.");
      state.busy = false;
      refresh();
    },
    { fallback: () => [$("connect")] },
  );
}

async function connect() {
  if (isConnectButtonBusy()) return { ok: false, cancelled: false, busy: true };
  return preserveFocus(
    $("step-connect"),
    async () => {
      stopPolling();
      state.userDisconnected = false;
      setStatus("connect-status", "");
      if (!state.pendingDfuHandoff) {
        $("install-status").dataset.sticky = "";
      }
      const res = await connection.connect();
      if (res.ok || res.cancelled) {
        refresh();
        return res;
      }
      const { reason } = renderConnectError("connect-status", res, { onRetry: connect });
      if (reason === "no_answer" || reason === "error") {
        track("installer_connect", { result: reason });
      }
      refresh();
      return res;
    },
    { fallback: () => [$("connect")] },
  );
}

function onConnectClick() {
  if (isConnectButtonBusy()) return;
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
    setDeviceField(
      "d-battery",
      `${d.batteryLevel}%${stateText}${low ? `, below ${MIN_BATTERY_LEVEL}% minimum` : ""}`,
      low ? "bad" : "",
    );
  } else {
    setDeviceField("d-battery", "Unavailable");
  }

  if (d.radioAlive === true) {
    const label = d.radioVersion
      ? `${d.radioVersion}${d.radioStackType ? ` (${d.radioStackType})` : ""}`
      : "Alive";
    setDeviceField("d-radio", label);
  } else if (d.radioAlive === false) {
    setDeviceField("d-radio", "Corrupt (radio stack not running)", "bad");
  } else {
    setDeviceField("d-radio", "Unavailable");
  }
  if ($("radio-hint")) $("radio-hint").hidden = d.radioAlive !== false;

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
  if ($("db-hint")) $("db-hint").hidden = d.databasesPresent !== false;
  $("device").hidden = false;
  const ws = $("workspace");
  if (ws) ws.classList.add("connected");
}

async function recheckSd() {
  if (!state.session || !state.device || isBusyControlBlocked($("recheck-sd"))) return;
  return preserveFocus(
    $("device"),
    async () => {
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
    },
    { fallback: () => [$("recheck-sd"), $("connect")] },
  );
}

// ---- Step 3: install -----------------------------------------------------

function setPostFlashNextStepsVisible(visible) {
  const el = $("post-flash-next-steps");
  if (el) el.hidden = !visible;
}

function setProgress(percent, { immediate = false } = {}) {
  const clamped = Number.isFinite(percent) ? Math.min(100, Math.max(0, percent)) : 0;
  const normalized = Math.round(clamped * 10) / 10;
  if (immediate) {
    progressScheduler.cancel("install");
    applyInstallProgress(normalized);
    return;
  }
  progressScheduler.schedule("install", { stage: "", percent: normalized });
}

function focusPostDfuTarget() {
  const nextFocus = [
    $("install-status")?.querySelector("button"),
    $("install"),
    $("repair-dfu"),
    $("connect"),
  ].find((el) => isFocusable(el));
  if (nextFocus) nextFocus.focus();
}

function completePostDfuHandoff(device) {
  state.pendingDfuHandoff = false;
  let movePostDfuFocus = false;
  const dfuDlg = $("dfu-repair-dialog");
  if (dfuDlg && (dfuDlg.open || dfuDlg.hasAttribute("open"))) {
    const active = document.activeElement;
    movePostDfuFocus =
      !active ||
      active === document.body ||
      active === document.documentElement ||
      dfuDlg.contains(active);
    dfuDialogFocus.close(dfuDlg, { restoreFocus: false });
  }
  $("install-status").dataset.sticky = "1";
  $("stage").textContent = "Reconnected after reboot";
  if (device.radioAlive === false) {
    log("warn", "DFU repair reconnected, but radio stack is stopped; prompting for .tgz update");
    setStatus(
      "install-status",
      `DFU firmware repair complete (${device.name} reports ${device.firmware}), but the wireless radio stack is stopped. Run a normal .tgz update to restore the radio stack safely, or use qFlipper if Core2 FUS recovery is needed.`,
      "warn",
      {
        actions: [{ label: "Run .tgz update", onClick: install }],
        link: {
          href: "https://flipperzero.one/update",
          text: "qFlipper fallback",
          target: "_blank",
          rel: "noopener",
        },
        blockActions: true,
      },
    );
  } else if (device.databasesPresent === false) {
    log(
      "warn",
      "DFU repair reconnected, but SD card databases are missing; prompting for .tgz update",
    );
    setStatus(
      "install-status",
      `DFU firmware repair complete (${device.name} reports ${device.firmware}), but SD card databases are missing. Run a normal .tgz update to restore them.`,
      "warn",
      {
        actions: [{ label: "Run .tgz update", onClick: install }],
        blockActions: true,
      },
    );
  } else {
    setStatus(
      "install-status",
      `DFU repair complete. ${device.name} now reports ${device.firmware}.`,
      "ok",
    );
    setPostFlashNextStepsVisible(true);
  }
  return movePostDfuFocus;
}

function startPostRebootPolling({ reason = "install" } = {}) {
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

  const handleTimeout = () => {
    stopPolling();
    $("stage").textContent = "Timed out waiting for the Flipper to reconnect.";
    $("install-status").dataset.sticky = "1";
    if (reason === "dfu-repair") {
      setStatus(
        "install-status",
        "Automatic reconnection timed out after DFU flashing. If your Flipper is back on its desktop, click Connect Flipper to grant USB serial access. If it failed to boot or needs STM32WB55 option-byte / Core2 FUS repair, recover with qFlipper.",
        "warn",
        {
          actions: [{ label: "Connect Flipper", onClick: connect }],
          link: {
            href: "https://flipperzero.one/update",
            text: "Recover with qFlipper",
            target: "_blank",
            rel: "noopener",
          },
          blockActions: true,
        },
      );
      if ($("dfu-stage")) $("dfu-stage").textContent = "Automatic reconnection timed out.";
      if ($("dfu-status")) {
        setStatus(
          "dfu-status",
          "Firmware was flashed, but automatic USB serial reconnection timed out. If your Flipper is on its desktop, click Connect Flipper below to grant USB serial access. If it failed to boot or needs STM32WB55 option-byte / Core2 FUS repair, recover with qFlipper.",
          "warn",
        );
      }
      if ($("dfu-fallback-help")) $("dfu-fallback-help").hidden = false;
      setDfuPhase("reconnect");
    } else {
      setStatus(
        "install-status",
        "The Flipper didn't reconnect within 3 minutes. Check the Flipper's screen and click Connect when it's back on the desktop.",
        "warn",
        { link: { href: "/faq/#stuck", text: "Recovery FAQ" } },
      );
    }
    refresh();
  };

  const tick = async () => {
    state.pollTimer = null;
    if (!state.polling || state.pollToken !== token || state.userDisconnected || state.session) {
      stopPolling();
      refresh();
      return;
    }
    if (Date.now() - startedAt >= timeoutMs) {
      handleTimeout();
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
        connection.adopt(transport, session);
        showDevice(device);
        if (remote) await remote.attachSession(session);
        setStatus("connect-status", "Auto-connected via USB.", "ok");
        $("install-status").dataset.sticky = "1";
        $("stage").textContent = "Reconnected after reboot";
        let movePostDfuFocus = false;
        if (reason === "dfu-repair" || state.pendingDfuHandoff) {
          movePostDfuFocus = completePostDfuHandoff(device);
        } else {
          const msg =
            reason === "factory-reset"
              ? `Reconnected after factory reset. ${device.name} now reports ${device.firmware}.`
              : reason === "reboot"
                ? `Reconnected after reboot. ${device.name} now reports ${device.firmware}.`
                : `Reconnected. ${device.name} now reports ${device.firmware}.`;
          setStatus("install-status", msg, "ok");
          if (reason === "install") setPostFlashNextStepsVisible(true);
        }
        refresh();
        if (movePostDfuFocus) {
          focusPostDfuTarget();
        }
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
      handleTimeout();
      return;
    }
    schedule();
  };

  schedule();
}

function cancelPolling() {
  if (!state.polling) return;
  const stopWait = $("stop-wait");
  stopPolling();
  $("stage").textContent = "Stopped waiting for reconnection.";
  $("install-status").dataset.sticky = "1";
  setStatus(
    "install-status",
    "Stopped waiting for the Flipper to reconnect. When it finishes updating, click Connect to check its firmware.",
    "warn",
  );
  if (stopWait) {
    transferFocus(stopWait, $("connect")) || transferFocus(stopWait, $("install"));
  }
  refresh();
}

async function install() {
  if (!state.session || isBusyControlBlocked($("install")) || state.polling) return;
  const shouldBackup = !!(
    $("backup-before-install")?.checked && !$("backup-before-install")?.disabled
  );
  return preserveFocus(
    $("step-install"),
    async () => {
      stopPolling();
      state.pendingDfuHandoff = false;
      state.busy = true;
      $("install-status").dataset.sticky = "";
      setPostFlashNextStepsVisible(false);
      refresh();
      try {
        if (!state.pkg) {
          if (state.customUrl) {
            setStatus("install-status", "Downloading the custom package…");
            state.pkg = await prepareCustomUrlPackage(state.customUrl);
          } else if (fromRelease()) {
            setStatus("install-status", "Downloading the release…");
            state.pkg = await prepareRelease();
          }
        }
        if (!state.pkg) throw new InstallError("Choose the firmware first.");
        const problems = checkFit(state.device, state.pkg);
        if (problems.length) throw new InstallError(problems.join(" "));
        $("progress").hidden = false;
        progressScheduler.cancel("install");
        setProgress(0);
        state.updating = true;
        refresh();
        if (remote) {
          remote.closeModal({ restoreFocus: false });
          await remote.pauseForBusy("Updating firmware…");
        }
        if (shouldBackup) {
          if (!state.device?.sdPresent) {
            throw new InstallError(
              "Pre-flash internal storage backup requires an SD card. Insert an SD card or uncheck pre-flash backup. Nothing was flashed.",
            );
          }
          setStatus("install-status", "Backing up internal storage (/int) before installing…");
          try {
            const { tgz, filename } = await backupInternalStorage(state.session, {
              deviceName: state.device?.name || "flipper",
              onProgress: (pct, stage) => {
                $("stage").textContent = stage;
                setProgress(pct);
              },
              onLog: log,
            });
            triggerDownload(tgz, filename, "application/gzip");
            log(
              "info",
              `Saved pre-flash internal storage backup as ${filename} (${formatBytes(tgz.length)}).`,
            );
            track("installer_preflash_backup", { bytes: tgz.length });
          } catch (backupErr) {
            const detail =
              backupErr instanceof RpcError ? describeStatus(backupErr.status) : backupErr.message;
            throw new InstallError(
              `Pre-flash internal storage backup failed (${detail}). Nothing was flashed. Check your SD card and try again, or uncheck pre-flash backup to continue without backing up.`,
            );
          }
          setProgress(0, { immediate: true });
        }
        setStatus("install-status", "Installing. Keep the Flipper plugged in and this tab open.");
        track("installer_start", {
          source: fromFile() ? "file" : state.customUrl ? "url" : "release",
        });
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
        setProgress(100, { immediate: true });
        $("stage").textContent = "Waiting for Flipper to reboot and reconnect…";
        $("install-status").dataset.sticky = "1";
        setStatus(
          "install-status",
          "The Flipper restarted into its updater. Waiting for it to finish updating and reconnect…",
          "ok",
        );
        track("installer_done", {});
        const hadInstallFocus = Boolean(
          document.activeElement &&
            (document.activeElement === $("step-install") ||
              $("step-install")?.contains(document.activeElement)),
        );
        await disconnect();
        $("device").hidden = true;
        setStatus("connect-status", "");
        state.busy = false;
        startPostRebootPolling();
        if (hadInstallFocus && document.activeElement === $("connect")) {
          transferFocus($("connect"), $("stop-wait"));
        }
        return;
      } catch (e) {
        progressScheduler.cancelAll();
        log("error", e.stack || e.message);
        state.updating = false;
        state.busy = false;
        if (remote && state.session && !state.session.closed) {
          await remote.resumeAfterBusy();
        }
        let msg;
        if (e instanceof InstallError) msg = e.message;
        else if (e instanceof RpcError)
          msg = `The Flipper stopped the copy (${describeStatus(e.status)}). Nothing was flashed. Check the SD card has room and works, then try again.`;
        else
          msg = `The install stopped: ${e.message} Nothing was flashed; the Flipper still runs what it had.`;
        msg +=
          " If the Flipper stops responding, hold LEFT + BACK for 5 seconds to enter DFU mode.";
        const actions = [{ label: "Retry", onClick: install }];
        if (e instanceof InstallError && e.staleFolder) {
          const folder = e.staleFolder;
          actions.push({
            label: "Clean stale update",
            onClick: (ev) => cleanStaleUpdate(folder, ev.currentTarget),
          });
        }
        $("install-status").dataset.sticky = "1";
        setStatus("install-status", msg, "bad", {
          actions,
          link: { href: "/faq/#stuck", text: "Recovery FAQ" },
          blockActions: true,
        });
        track("installer_error", {
          kind: e instanceof InstallError ? "install" : e instanceof RpcError ? e.status : "other",
        });
      }
      state.busy = false;
      refresh();
    },
    {
      fallback: () => [
        $("stop-wait"),
        $("install"),
        $("install-status")?.querySelector("button"),
        $("connect"),
      ],
    },
  );
}

async function cleanStaleUpdate(folder, btn) {
  if (state.busy) return;
  return preserveFocus(
    $("step-install"),
    async () => {
      if (!state.session) {
        $("install-status").dataset.sticky = "1";
        setStatus(
          "install-status",
          "Connect your Flipper first to clean the stale update folder.",
          "warn",
        );
        return;
      }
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
            actions: [
              {
                label: "Clean stale update",
                onClick: (ev) => cleanStaleUpdate(folder, ev.currentTarget),
              },
            ],
            link: { href: "/faq/#stuck", text: "Recovery FAQ" },
            blockActions: true,
          },
        );
      }
      state.busy = false;
      refresh();
    },
    { fallback: () => [$("install"), $("connect")] },
  );
}

// ---- Device maintenance --------------------------------------------------

async function runMaintenanceBackup() {
  if (!state.session || !state.device || isBusyControlBlocked($("maint-backup")) || state.polling)
    return;
  if (!state.device.sdPresent) {
    setStatus("maint-status", "Internal storage backup requires an SD card.", "bad");
    return;
  }
  return preserveFocus(
    $("device"),
    async () => {
      state.busy = true;
      setStatus("maint-status", "");
      applyMaintProgress(0, "Starting internal storage backup…");
      refresh();
      try {
        if (remote) {
          remote.closeModal({ restoreFocus: false });
          await remote.pauseForBusy("Backing up internal storage…");
        }
        const { tgz, filename } = await backupInternalStorage(state.session, {
          deviceName: state.device?.name || "flipper",
          onProgress: (pct, stage) => applyMaintProgress(pct, stage),
          onLog: log,
        });
        triggerDownload(tgz, filename, "application/gzip");
        applyMaintProgress(100, "Backup complete");
        const msg = `Saved internal storage backup as ${filename} (${formatBytes(tgz.length)}).`;
        setStatus("maint-status", msg, "ok");
        log("info", msg);
        track("updater_maint_backup", { bytes: tgz.length });
      } catch (e) {
        log("error", e.stack || e.message);
        const detail = e instanceof RpcError ? describeStatus(e.status) : e.message;
        setStatus("maint-status", `Internal storage backup failed: ${detail}`, "bad");
      } finally {
        state.busy = false;
        if (remote && state.session && !state.session.closed) {
          await remote.resumeAfterBusy();
        }
        refresh();
      }
    },
    { fallback: () => [$("maint-backup"), $("maintenance-toggle"), $("connect")] },
  );
}

function openMaintenanceRestoreDialog() {
  if (
    !state.session ||
    !state.device ||
    isBusyControlBlocked($("maint-restore")) ||
    state.polling ||
    !state.device.sdPresent
  )
    return;
  state.pendingRestore = null;
  const input = $("maint-restore-input");
  input.value = "";
  input.removeAttribute("aria-invalid");
  $("maint-restore-start").disabled = true;
  setStatus("maint-restore-error", "");
  $("maint-restore-summary").textContent = "";
  dialogFocus.open($("maint-restore-dialog"));
}

async function onMaintenanceRestoreFileChange() {
  state.pendingRestore = null;
  const input = $("maint-restore-input");
  input.removeAttribute("aria-invalid");
  $("maint-restore-start").disabled = true;
  setStatus("maint-restore-error", "");
  $("maint-restore-summary").textContent = "";
  const file = input.files && input.files[0];
  if (!file) return;
  try {
    const rawBytes = new Uint8Array(await file.arrayBuffer());
    const parsed = await readRestoreArchive(rawBytes);
    state.pendingRestore = { fileName: file.name, ...parsed };
    const summary = `Ready: ${parsed.files.length} file${parsed.files.length === 1 ? "" : "s"}, ${parsed.dirs.length} folder${parsed.dirs.length === 1 ? "" : "s"} (${formatBytes(parsed.totalBytes)}).`;
    $("maint-restore-summary").textContent = summary;
    announcePolite(summary);
    $("maint-restore-start").disabled = false;
  } catch (e) {
    input.setAttribute("aria-invalid", "true");
    setStatus("maint-restore-error", "Couldn't read archive: " + e.message, "bad");
  }
}

async function submitMaintenanceRestore(e) {
  e.preventDefault();
  const pending = state.pendingRestore;
  if (!pending) return;
  dialogFocus.close($("maint-restore-dialog"));

  const ok = await confirmMaintenanceAction({
    title: "Restore internal storage (/int)?",
    message: `Restore "${pending.fileName}" (${pending.files.length} file${pending.files.length === 1 ? "" : "s"}) to /int? Existing internal settings, Bluetooth pairings, and keys will be overwritten.`,
    confirmText: "Restore /int",
    danger: true,
  });
  if (!ok || !state.session || !state.device || state.busy || state.polling) return;

  return preserveFocus(
    $("device"),
    async () => {
      state.busy = true;
      setStatus("maint-status", "");
      applyMaintProgress(0, "Starting internal storage restore…");
      refresh();
      try {
        if (remote) {
          remote.closeModal({ restoreFocus: false });
          await remote.pauseForBusy("Restoring internal storage…");
        }
        await restoreInternalStorage(state.session, pending.tarBytes, {
          onProgress: (pct, stage) => applyMaintProgress(pct, stage),
          onLog: log,
        });
        applyMaintProgress(100, "Restore complete");
        const msg = `Restored internal storage from ${pending.fileName}.`;
        setStatus("maint-status", msg, "ok");
        log("info", msg);
        track("updater_maint_restore", { files: pending.files.length });
      } catch (e) {
        log("error", e.stack || e.message);
        const detail = e instanceof RpcError ? describeStatus(e.status) : e.message;
        setStatus("maint-status", `Internal storage restore failed: ${detail}`, "bad");
      } finally {
        state.pendingRestore = null;
        state.busy = false;
        if (remote && state.session && !state.session.closed) {
          await remote.resumeAfterBusy();
        }
        refresh();
      }
    },
    { fallback: () => [$("maint-restore"), $("maintenance-toggle"), $("connect")] },
  );
}

async function runMaintenanceRebootOs() {
  if (!state.session || isBusyControlBlocked($("maint-reboot-os")) || state.polling) return;
  return preserveFocus(
    $("device"),
    async () => {
      state.busy = true;
      setStatus("maint-status", "");
      refresh();
      try {
        if (remote) {
          remote.closeModal({ restoreFocus: false });
          await remote.pauseForBusy("Rebooting Flipper…");
        }
        await state.session.rebootToOs();
        log("info", "Sent OS reboot request");
        track("updater_maint_reboot", { mode: "os" });
        await disconnect();
        $("device").hidden = true;
        setStatus("connect-status", "");
        $("stage").textContent = "Waiting for Flipper to reboot and reconnect…";
        $("install-status").dataset.sticky = "1";
        setStatus(
          "install-status",
          "The Flipper is rebooting into OS. Waiting for it to reconnect…",
          "ok",
        );
        state.busy = false;
        startPostRebootPolling({ reason: "reboot" });
        return;
      } catch (e) {
        log("error", e.stack || e.message);
        const detail = e instanceof RpcError ? describeStatus(e.status) : e.message;
        setStatus("maint-status", `Reboot failed: ${detail}`, "bad");
        state.busy = false;
        if (remote && state.session && !state.session.closed) {
          await remote.resumeAfterBusy();
        }
        refresh();
      }
    },
    { fallback: () => [$("stop-wait"), $("connect"), $("maint-reboot-os")] },
  );
}

async function rebootSessionToDfu() {
  if (remote) {
    remote.closeModal({ restoreFocus: false });
    await remote.pauseForBusy("Rebooting into DFU…");
  }
  await state.session.rebootToDfu();
  log("info", "Sent DFU reboot request");
  track("updater_maint_reboot", { mode: "dfu" });
  await disconnect();
  $("device").hidden = true;
}

async function runMaintenanceRebootDfu() {
  if (!state.session || isBusyControlBlocked($("maint-reboot-dfu")) || state.polling) return;
  const ok = await confirmMaintenanceAction({
    title: "Reboot into DFU mode?",
    message:
      "The Flipper will restart into DFU bootloader mode and disconnect from USB serial. You can flash firmware directly in this browser with Connect DFU, or hold LEFT + BACK for 5 seconds to exit DFU.",
    confirmText: "Reboot DFU",
    danger: true,
  });
  if (!ok || !state.session || state.busy || state.polling) return;

  return preserveFocus(
    $("device"),
    async () => {
      state.busy = true;
      setStatus("maint-status", "");
      refresh();
      try {
        await rebootSessionToDfu();
        setStatus(
          "connect-status",
          "The Flipper rebooted into DFU mode and disconnected. Click Connect DFU to flash firmware in your browser, or hold LEFT + BACK for 5 seconds to return to normal mode.",
          "warn",
          {
            actions: [
              {
                label: "Connect DFU",
                onClick: () => openDfuRepairDialog({ autoStart: true }),
              },
            ],
            link: { href: "/faq/#stuck", text: "Recovery FAQ" },
          },
        );
        state.busy = false;
        refresh();
        refreshKnownDfuDevices();
      } catch (e) {
        log("error", e.stack || e.message);
        const detail = e instanceof RpcError ? describeStatus(e.status) : e.message;
        setStatus("maint-status", `DFU reboot failed: ${detail}`, "bad");
        state.busy = false;
        if (remote && state.session && !state.session.closed) {
          await remote.resumeAfterBusy();
        }
        refresh();
      }
    },
    { fallback: () => [$("connect"), $("maint-reboot-dfu")] },
  );
}

async function runMaintenanceFactoryReset() {
  if (!state.session || isBusyControlBlocked($("maint-factory-reset")) || state.polling) return;
  const ok = await confirmMaintenanceAction({
    title: "Factory reset Flipper Zero?",
    message:
      "This permanently erases internal storage (/int) — including Bluetooth pairings, settings, and dolphin state — and reboots the Flipper. Files on your SD card are not erased. Consider backing up /int first.",
    confirmText: "Factory reset",
    danger: true,
  });
  if (!ok || !state.session || state.busy || state.polling) return;

  return preserveFocus(
    $("device"),
    async () => {
      state.busy = true;
      setStatus("maint-status", "");
      refresh();
      try {
        if (remote) {
          remote.closeModal({ restoreFocus: false });
          await remote.pauseForBusy("Factory resetting Flipper…");
        }
        await state.session.factoryReset();
        log("info", "Sent factory reset request");
        track("updater_maint_factory_reset", {});
        await disconnect();
        $("device").hidden = true;
        setStatus("connect-status", "");
        $("stage").textContent = "Waiting for Flipper to finish factory reset and reconnect…";
        $("install-status").dataset.sticky = "1";
        setStatus(
          "install-status",
          "Factory reset started. Waiting for the Flipper to reboot and reconnect…",
          "warn",
        );
        state.busy = false;
        startPostRebootPolling({ reason: "factory-reset" });
        return;
      } catch (e) {
        log("error", e.stack || e.message);
        const detail = e instanceof RpcError ? describeStatus(e.status) : e.message;
        setStatus("maint-status", `Factory reset failed: ${detail}`, "bad");
        state.busy = false;
        if (remote && state.session && !state.session.closed) {
          await remote.resumeAfterBusy();
        }
        refresh();
      }
    },
    { fallback: () => [$("stop-wait"), $("connect"), $("maint-factory-reset")] },
  );
}

export function isMobileClient(nav = navigator) {
  if (!nav) return false;
  if (typeof nav.userAgentData?.mobile === "boolean") {
    return nav.userAgentData.mobile;
  }
  const ua = String(nav.userAgent || "");
  if (/Android|iPhone|iPad|iPod/i.test(ua)) return true;
  const platform = String(nav.platform || "");
  const maxTouchPoints = Number(nav.maxTouchPoints || 0);
  if (maxTouchPoints > 1 && (/MacIntel/i.test(platform) || /Macintosh/i.test(ua))) {
    return true;
  }
  return false;
}

const copyChannelTimers = new Map();
async function copyChannelUrl({
  inputId = "channel-url",
  buttonId = "copy-channel-url",
  statusId = "channel-copy-status",
} = {}) {
  const input = $(inputId);
  const btn = $(buttonId);
  const status = $(statusId);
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
  }
  if (copied && btn) {
    btn.textContent = "Copied";
    const prevTimer = copyChannelTimers.get(buttonId);
    if (prevTimer) clearTimeout(prevTimer);
    const timer = setTimeout(() => {
      btn.textContent = "Copy";
      copyChannelTimers.delete(buttonId);
    }, 1500);
    if (timer && typeof timer.unref === "function") timer.unref();
    copyChannelTimers.set(buttonId, timer);
  }
  if (status)
    status.textContent = copied
      ? "Update channel URL copied."
      : "Select the update channel URL to copy.";
}

// ---- WebUSB DFU firmware repair -----------------------------------------

function selectedDfuRelease() {
  const current = selectedRelease();
  if (current?.dfu?.name) return current;
  const preferred = state.releases.filter((r) =>
    state.channel === "dev" ? isDevRelease(r) : !isDevRelease(r),
  );
  const match = preferred.find((r) => r?.dfu?.name) || state.releases.find((r) => r?.dfu?.name);
  return match || null;
}

function updateDfuReleaseSummary() {
  const el = $("dfu-release-summary");
  if (!el) return;
  const r = selectedDfuRelease();
  if (!state.releasesLoaded) {
    el.textContent = state.releasesError
      ? "Couldn't load the release list for DFU firmware."
      : "Loading release DFU firmware metadata…";
    return;
  }
  if (!r || !r.dfu) {
    el.textContent = "No release with a full .dfu firmware image is available.";
    return;
  }
  const sizeText = Number.isFinite(r.dfu.size) ? ` (${mb(r.dfu.size)})` : "";
  el.textContent = `Target image: ${r.dfu.name}${sizeText} from ${r.name || r.tag}.`;
}

function syncDfuDetectedBanner({ announce = false } = {}) {
  const banner = $("dfu-detected-banner");
  const textEl = $("dfu-detected-text");
  if (!banner) return;
  const count = state.dfuDevices.length;
  const wasHidden = banner.hidden;
  if (count > 0) {
    const label =
      count === 1
        ? "Flipper Zero detected in DFU mode."
        : `${count} Flipper Zero devices detected in DFU mode.`;
    if (textEl) textEl.textContent = label;
    banner.hidden = false;
    if (announce && wasHidden) announcePolite(label);
  } else {
    if (!wasHidden) {
      transferFocus(banner, $("repair-dfu")) || transferFocus(banner, $("connect"));
    }
    banner.hidden = true;
  }
}

async function refreshKnownDfuDevices({ announce = false } = {}) {
  if (!isWebUsbSupported() || !window.isSecureContext) return [];
  try {
    state.dfuDevices = await findKnownDfuDevices();
  } catch {
    state.dfuDevices = [];
  }
  syncDfuDetectedBanner({ announce });
  return state.dfuDevices;
}

function bindWebUsbEvents() {
  if (!isWebUsbSupported() || !window.isSecureContext) return;
  const usb = navigator.usb;
  if (!usb || typeof usb.addEventListener !== "function") return;
  usb.addEventListener("connect", (ev) => {
    const dev = ev?.device;
    if (!isDfuUsbDevice(dev)) return;
    if (!state.dfuDevices.includes(dev)) state.dfuDevices.push(dev);
    log("info", "Detected Flipper Zero in DFU mode via WebUSB");
    syncDfuDetectedBanner({ announce: true });
  });
  usb.addEventListener("disconnect", (ev) => {
    const dev = ev?.device;
    if (!isDfuUsbDevice(dev)) return;
    state.dfuDevices = state.dfuDevices.filter((d) => d !== dev);
    if (state.dfuSelectedDevice === dev) state.dfuSelectedDevice = null;
    syncDfuDetectedBanner();
  });
}

const DFU_PHASE_LABELS = {
  reboot: "Reboot into DFU mode",
  ready: "Connect DFU & Repair",
  flashing: "Flashing…",
  reconnect: "Connect Flipper",
  retry: "Retry DFU Repair",
};

const DFU_PRIMARY_FALLBACKS = () => [$("dfu-close"), $("dfu-download-log"), $("dfu-log")];
const DFU_CLOSE_FALLBACKS = () => [$("dfu-start"), $("dfu-download-log"), $("dfu-log")];

function syncDfuPrimaryButton() {
  const btn = $("dfu-start");
  if (!btn) return;
  const phase = state.dfuPhase || "ready";
  btn.textContent = DFU_PHASE_LABELS[phase] || DFU_PHASE_LABELS.ready;
  const webUsbReady = isWebUsbSupported() && window.isSecureContext;
  if (phase === "flashing") {
    setBusyButtonState(btn, true);
  } else if (phase === "reconnect") {
    setBusyButtonState(btn, state.busy || state.dfuActive || connection.connecting);
  } else if (phase === "reboot") {
    if (!webUsbReady) {
      setBusyButtonState(btn, false);
      setDisabledWithFocus(btn, true, DFU_PRIMARY_FALLBACKS);
    } else if (state.busy || state.dfuActive) {
      setBusyButtonState(btn, true);
    } else if (!state.session) {
      setBusyButtonState(btn, false);
      setDisabledWithFocus(btn, true, DFU_PRIMARY_FALLBACKS);
    } else {
      setBusyButtonState(btn, false);
    }
  } else if (!webUsbReady) {
    setBusyButtonState(btn, false);
    setDisabledWithFocus(btn, true, DFU_PRIMARY_FALLBACKS);
  } else {
    setBusyButtonState(btn, state.busy || state.dfuActive);
  }
}

function setDfuPhase(phase) {
  state.dfuPhase = phase;
  syncDfuPrimaryButton();
}

async function runDfuModalRebootToDfu() {
  if (!state.session || state.busy || state.dfuActive) return;
  state.busy = true;
  syncDfuPrimaryButton();
  setDisabledWithFocus($("dfu-close"), true, DFU_CLOSE_FALLBACKS);
  setStatus("dfu-status", "Rebooting Flipper into DFU mode…");
  refresh();
  try {
    await rebootSessionToDfu();
    dfuLog("info", "DFU: Flipper rebooted into DFU mode");
    state.busy = false;
    setDisabledWithFocus($("dfu-close"), false);
    setDfuPhase("ready");
    setStatus(
      "dfu-status",
      "Flipper rebooted into DFU mode. Click Connect DFU & Repair to select the DFU device and flash firmware.",
      "ok",
    );
    refresh();
    refreshKnownDfuDevices();
    if ($("dfu-start") && document.activeElement === document.body) {
      $("dfu-start").focus();
    }
  } catch (e) {
    log("error", e.stack || e.message);
    const detail = e instanceof RpcError ? describeStatus(e.status) : e.message;
    dfuLog("error", `DFU reboot failed: ${detail}`);
    setStatus(
      "dfu-status",
      `DFU reboot failed: ${detail}. Hold LEFT + BACK for 5 seconds to enter DFU mode manually.`,
      "bad",
    );
    state.busy = false;
    setDisabledWithFocus($("dfu-close"), false);
    if (remote && state.session && !state.session.closed) {
      await remote.resumeAfterBusy();
    }
    setDfuPhase(state.session ? "reboot" : "ready");
    refresh();
  }
}

async function connectFromDfuModal() {
  const res = await connect();
  const dialog = $("dfu-repair-dialog");
  const isOpen = !!(dialog && (dialog.open || dialog.hasAttribute("open")));
  if (isOpen && res && !res.ok && !res.cancelled && !res.busy) {
    renderConnectError("dfu-status", res);
    setDfuPhase("reconnect");
  }
}

function onDfuPrimaryActionClick() {
  if (state.busy || state.dfuActive) return;
  if (state.dfuPhase === "reboot") return runDfuModalRebootToDfu();
  if (state.dfuPhase === "reconnect") return connectFromDfuModal();
  if (state.dfuPhase === "retry") return runDfuRepair({ forceChooser: true });
  return runDfuRepair();
}

function openDfuRepairDialog({ device = null, autoStart = false } = {}) {
  const dialog = $("dfu-repair-dialog");
  if (!dialog) return;
  if (device) state.dfuSelectedDevice = device;
  if ($("dfu-log-status")) $("dfu-log-status").textContent = "";
  updateDfuReleaseSummary();

  if (!state.dfuActive) {
    setDisabledWithFocus($("dfu-close"), false);
    const preserveReconnect =
      !autoStart && !device && state.pendingDfuHandoff && state.polling && !state.session;

    if (!preserveReconnect) {
      if ($("dfu-progress")) $("dfu-progress").hidden = true;
      if ($("dfu-stage")) $("dfu-stage").textContent = "";
      if ($("dfu-fallback-help")) $("dfu-fallback-help").hidden = true;

      const webUsbReady = isWebUsbSupported() && window.isSecureContext;
      if (!webUsbReady) {
        setDfuPhase("ready");
        if ($("dfu-fallback-help")) $("dfu-fallback-help").hidden = false;
        setStatus(
          "dfu-status",
          "This browser does not support WebUSB, which is required for in-browser DFU repair. Use Chrome, Edge, or Opera over HTTPS, or recover with qFlipper.",
          "warn",
        );
      } else if (state.session) {
        setDfuPhase("reboot");
        setStatus(
          "dfu-status",
          "Your Flipper is currently connected in normal OS mode. Click Reboot into DFU mode below (or hold LEFT + BACK for 5 seconds), then click Connect DFU & Repair.",
          "warn",
        );
      } else {
        setDfuPhase("ready");
        setStatus("dfu-status", "");
      }
    } else {
      setDfuPhase("reconnect");
    }
  }

  dfuDialogFocus.open(dialog);
  if (
    autoStart &&
    isWebUsbSupported() &&
    window.isSecureContext &&
    !state.dfuActive &&
    !state.busy
  ) {
    runDfuRepair({ device });
  }
}

function closeDfuRepairDialog() {
  if (state.dfuActive) return;
  if ($("dfu-log-status")) $("dfu-log-status").textContent = "";
  state.dfuSelectedDevice = null;
  const dialog = $("dfu-repair-dialog");
  if (dialog) dfuDialogFocus.close(dialog);
}

async function runDfuRepair({ device = null, forceChooser = false } = {}) {
  if (state.busy || state.dfuActive) return;
  if (!isWebUsbSupported() || !window.isSecureContext) {
    if ($("dfu-fallback-help")) $("dfu-fallback-help").hidden = false;
    setStatus(
      "dfu-status",
      "This browser does not support WebUSB, which is required for in-browser DFU repair. Use Chrome, Edge, or Opera over HTTPS, or recover with qFlipper.",
      "warn",
    );
    return;
  }

  const r = selectedDfuRelease();
  if (!r || !r.dfu) {
    setStatus(
      "dfu-status",
      "No release with a full .dfu firmware image is selected. Wait for releases to load or pick a release with a .dfu asset.",
      "bad",
    );
    return;
  }

  // Acquire WebUSB device on the user gesture before downloading/erasing.
  let usbDevice = forceChooser
    ? null
    : device || state.dfuSelectedDevice || state.dfuDevices[0] || null;
  if (!usbDevice) {
    try {
      usbDevice = await requestDfuDevice();
    } catch (err) {
      state.dfuSelectedDevice = null;
      const info = describeDfuError(err);
      dfuLog(info.cancelled ? "info" : "error", `DFU select: ${info.message}`);
      setStatus("dfu-status", info.message, info.cancelled ? "warn" : "bad");
      setDfuPhase(info.cancelled ? "ready" : "retry");
      if ($("dfu-fallback-help")) {
        $("dfu-fallback-help").hidden = !(info.showDriverHelp || info.showFusHelp);
      }
      return;
    }
  }
  state.dfuSelectedDevice = usbDevice;

  // Disconnect any open Web Serial session before starting DFU.
  if (state.session || state.transport) {
    await disconnect();
  }

  stopPolling();
  state.pendingDfuHandoff = false;
  state.userDisconnected = false;
  state.busy = true;
  state.dfuActive = true;
  if ($("dfu-fallback-help")) $("dfu-fallback-help").hidden = true;
  setDfuPhase("flashing");
  setDisabledWithFocus($("dfu-close"), true, DFU_CLOSE_FALLBACKS);
  setStatus("dfu-status", "Keep the Flipper plugged in and this tab open during DFU repair.");
  applyDfuProgress(0, `Downloading ${r.dfu.name}…`);
  refresh();

  let dfuDev = null;
  try {
    const dfuUrl = `/api/download/${encodeURIComponent(r.tag)}/${encodeURIComponent(r.dfu.name)}`;
    dfuLog("info", `DFU: downloading ${r.dfu.name} (${r.tag})`);
    const [bytes, expectedSha] = await Promise.all([
      fetchWithProgress(dfuUrl, r.dfu.size, (got, total) => {
        const pct = total ? Math.min(15, (got / total) * 15) : 5;
        applyDfuProgress(pct, `Downloading ${r.dfu.name}…`);
      }),
      r.dfu.sha256
        ? Promise.resolve(r.dfu.sha256)
        : loadDfuSha256(r).catch((e) => {
            throw new DfuError(
              `Couldn't fetch SHA256SUMS to verify ${r.dfu.name} (${e.message}). Aborted before erasing flash.`,
              { code: "invalid_file", cause: e },
            );
          }),
    ]);

    if (expectedSha) {
      applyDfuProgress(15, "Verifying .dfu SHA-256 checksum…");
      const got = await sha256(bytes);
      if (got !== expectedSha) {
        throw new DfuError(
          `DFU image checksum mismatch (got ${got.slice(0, 12)}…, expected ${expectedSha.slice(0, 12)}…). Aborted before erasing flash.`,
          { code: "invalid_file" },
        );
      }
      dfuLog("info", `DFU: SHA-256 verified (${got.slice(0, 16)}…)`);
    } else {
      dfuLog("warn", "DFU: SHA256SUMS unavailable for this .dfu image; proceeding with CRC check");
    }

    const parsed = parseDfuFile(bytes);
    dfuLog(
      "info",
      `DFU: parsed ${parsed.targets.length} target(s), ${parsed.targets[0].elements.length} element(s)`,
    );

    dfuDev = new DfuSeDevice(usbDevice);
    applyDfuProgress(16, "Opening Flipper Zero DFU interface…");
    await dfuDev.open();
    dfuLog("info", `DFU: opened interface ${dfuDev.interfaceNumber} (${dfuDev.memory.name})`);

    track("dfu_repair_start", { release: r.tag });
    await dfuDev.flash(parsed, {
      verify: true,
      onStage: (stage) => {
        if ($("dfu-stage")) $("dfu-stage").textContent = stage;
      },
      onProgress: (pct) => {
        applyDfuProgress(15 + pct * 0.8, undefined);
      },
      onLog: dfuLog,
    });

    applyDfuProgress(97, "Exiting DFU mode and rebooting Flipper…");
    await dfuDev.leave(undefined, {
      onStage: (stage) => {
        if ($("dfu-stage")) $("dfu-stage").textContent = stage;
      },
      onLog: dfuLog,
    });
    await dfuDev.close();
    dfuDev = null;

    applyDfuProgress(100, "DFU flash complete. Flipper is rebooting into OS.");
    setStatus(
      "dfu-status",
      "Firmware flashed and verified. First-time browser users must grant USB serial access once the Flipper desktop appears. Returning devices reconnect automatically.",
      "ok",
    );
    dfuLog("info", "DFU: flash complete; waiting for Web Serial reconnection");
    track("dfu_repair_done", { release: r.tag });

    state.dfuSelectedDevice = null;
    state.pendingDfuHandoff = true;
    state.dfuActive = false;
    state.busy = false;
    setDisabledWithFocus($("dfu-close"), false);
    setDfuPhase("reconnect");
    $("stage").textContent = "Waiting for Flipper to boot into OS and reconnect…";
    $("install-status").dataset.sticky = "1";
    setStatus(
      "install-status",
      "DFU firmware flashed. Waiting for Flipper to reboot into OS and reconnect… First-time browser users can click Connect Flipper once the Flipper desktop appears.",
      "ok",
      {
        actions: [{ label: "Connect Flipper", onClick: connect }],
      },
    );
    refresh();
    startPostRebootPolling({ reason: "dfu-repair" });
  } catch (err) {
    if (dfuDev) {
      await dfuDev.close();
      dfuDev = null;
    }
    state.dfuSelectedDevice = null;
    state.dfuActive = false;
    state.busy = false;
    setDisabledWithFocus($("dfu-close"), false);
    const info = describeDfuError(err);
    dfuLog("error", `DFU repair failed: ${info.message}`);
    setStatus("dfu-status", info.message, info.cancelled ? "warn" : "bad");
    setDfuPhase(info.cancelled ? "ready" : "retry");
    if ($("dfu-fallback-help")) {
      $("dfu-fallback-help").hidden = !(info.showDriverHelp || info.showFusHelp);
    }
    track("dfu_repair_error", { code: err?.code || err?.name || "error" });
    refresh();
  }
}

// ---- Page setup ----------------------------------------------------------

function init() {
  for (const id of [
    "connect",
    "repair-dfu",
    "dfu-detected-action",
    "radio-hint-repair",
    "install",
    "stop-wait",
    "recheck-sd",
    "custom-url-reset",
    "device-info-open",
    "backup-before-install",
    "maintenance-toggle",
    "maint-backup",
    "maint-restore",
    "maint-reboot-os",
    "maint-reboot-dfu",
    "maint-factory-reset",
  ]) {
    const el = $(id);
    if (el) el.dataset.focusKey = `update:${id}`;
  }
  state.usbSupported = WebSerialTransport.supported() && window.isSecureContext;
  if (!state.usbSupported) {
    const mobile = isMobileClient(navigator);
    if (mobile) {
      const title = $("page-title");
      const lede = $("page-lede");
      if (title) title.textContent = "Install on your phone";
      if (lede) {
        lede.textContent =
          "Your phone browser cannot use USB, so install Flipware over Bluetooth with the Flipper Mobile App or subscribe to the update channel.";
      }
      if ($("unsupported-desktop")) $("unsupported-desktop").hidden = true;
      if ($("step-bluetooth")) $("step-bluetooth").hidden = false;
      if ($("step-desktop-fallback")) $("step-desktop-fallback").hidden = true;
    } else {
      if ($("unsupported-desktop")) $("unsupported-desktop").hidden = false;
      if ($("step-bluetooth")) $("step-bluetooth").hidden = true;
      if ($("step-desktop-fallback")) $("step-desktop-fallback").hidden = false;
    }
    if ($("source-choice")) $("source-choice").hidden = true;
    if ($("file-pick")) $("file-pick").hidden = true;
    if ($("step-connect")) $("step-connect").hidden = true;
    if ($("step-install")) $("step-install").hidden = true;
    track("installer_unsupported", { client: mobile ? "mobile" : "desktop" });
  }
  const params = new URLSearchParams(window.location.search);
  state.requestedTag = params.get("tag") || "";
  const parsedChannel = parseChannelParam(params.get("channel"));
  state.requestedChannel = parsedChannel.channel;
  state.invalidChannel = parsedChannel.invalid;
  const rawUrl = String(params.get("url") || "").trim();
  const parsedUrl = validateCustomPackageUrl(rawUrl, { usbSupported: state.usbSupported });
  state.rawCustomUrl = rawUrl;
  state.customUrl = parsedUrl.url;
  state.customUrlError = parsedUrl.error;
  for (const r of document.querySelectorAll('input[name="source"]')) {
    r.addEventListener("change", () => {
      if (!r.checked) return;
      if (r.value !== "url") {
        clearCustomUrlState({ updateUrl: true });
      }
      syncSourceUi();
      preparePackage();
    });
  }
  if ($("custom-url-reset")) {
    $("custom-url-reset").addEventListener("click", resetCustomUrl);
  }
  for (const btn of document.querySelectorAll(".channel-btn")) {
    btn.addEventListener("click", () => {
      const targetChannel = btn.dataset.channel === "dev" ? "dev" : "release";
      const hadCustomUrl = hasCustomUrlMode();
      if (state.busy || (targetChannel === state.channel && !hadCustomUrl)) return;
      state.missingTag = "";
      state.invalidChannel = "";
      clearCustomUrlState({ updateUrl: false });
      setSourceRadio("release");
      syncSourceUi();
      setChannel(targetChannel, { persist: true });
      if (targetChannel === "dev") {
        updateUrlParams({ channel: "dev", tag: null, url: null });
      } else {
        const r = selectedRelease();
        updateUrlParams({ channel: "release", tag: r?.tag || null, url: null });
      }
      preparePackage();
    });
  }
  setChannel(state.requestedChannel || readSavedChannel(), { persist: false });
  $("show-pre").addEventListener("change", () => {
    const before = $("release").value;
    state.missingTag = "";
    state.invalidChannel = "";
    clearCustomUrlState({ updateUrl: false });
    setSourceRadio("release");
    syncSourceUi();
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
    state.invalidChannel = "";
    clearCustomUrlState({ updateUrl: false });
    setSourceRadio("release");
    syncSourceUi();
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
      if (!notesBox.open) {
        $("release-notes-body")?.removeAttribute("aria-busy");
        return;
      }
      if (state.channel === "dev") return;
      const r = selectedRelease();
      if (r && typeof r.notes !== "string") {
        beginReleaseNotesLoad(r);
      }
    });
  }
  if ($("copy-channel-url"))
    $("copy-channel-url").addEventListener("click", () => copyChannelUrl());
  if ($("copy-desktop-channel-url")) {
    $("copy-desktop-channel-url").addEventListener("click", () =>
      copyChannelUrl({
        inputId: "desktop-channel-url",
        buttonId: "copy-desktop-channel-url",
        statusId: "desktop-channel-copy-status",
      }),
    );
  }
  $("file").addEventListener("change", preparePackage);
  $("connect").addEventListener("click", onConnectClick);
  $("install").addEventListener("click", install);
  if ($("backup-before-install")) {
    $("backup-before-install").addEventListener("change", () => {
      state.backupPrefTouched = true;
    });
  }
  if ($("maint-backup")) $("maint-backup").addEventListener("click", runMaintenanceBackup);
  if ($("maint-restore"))
    $("maint-restore").addEventListener("click", openMaintenanceRestoreDialog);
  if ($("maint-restore-input"))
    $("maint-restore-input").addEventListener("change", onMaintenanceRestoreFileChange);
  if ($("maint-restore-form"))
    $("maint-restore-form").addEventListener("submit", submitMaintenanceRestore);
  if ($("maint-restore-cancel")) {
    $("maint-restore-cancel").addEventListener("click", () =>
      dialogFocus.close($("maint-restore-dialog")),
    );
  }
  if ($("maint-restore-dialog")) {
    $("maint-restore-dialog").addEventListener("cancel", (e) => {
      e.preventDefault();
      dialogFocus.close($("maint-restore-dialog"));
    });
  }
  if ($("maint-reboot-os")) $("maint-reboot-os").addEventListener("click", runMaintenanceRebootOs);
  if ($("maint-reboot-dfu"))
    $("maint-reboot-dfu").addEventListener("click", runMaintenanceRebootDfu);
  if ($("maint-factory-reset"))
    $("maint-factory-reset").addEventListener("click", runMaintenanceFactoryReset);
  confirmMaintenanceAction = createConfirmModal({
    dialog: $("maint-confirm-dialog"),
    titleEl: $("maint-confirm-title"),
    messageEl: $("maint-confirm-message"),
    cancelBtn: $("maint-confirm-cancel"),
    okBtn: $("maint-confirm-ok"),
    dialogFocus,
    preservePrimaryOnDanger: true,
  });
  remote = createLiveScreenController({
    autoStream: true,
    keyboardOnlyWhenModalOpen: false,
    inlineCanvas: $("screen"),
    inlineOverlay: $("screen-overlay"),
    inlineOverlayText: $("screen-overlay-text"),
    inlineButtons: [...document.querySelectorAll(".remote-btn")],
    inlineCopyBtn: $("copy-png"),
    inlineSaveBtn: $("save-png"),
    inlineThemeSelect: $("lcd-theme"),
    inlineKeyboardTarget: $("screen-wrap"),
    triggerBtn: $("expand-screen"),
    fallbackFocusEl: () => [$("disconnect"), $("connect")],
    isBusy: () => state.busy,
    isUpdating: () => state.updating,
    log,
    onStateChange: refresh,
  });
  const expandBtn = $("expand-screen");
  if (expandBtn) expandBtn.addEventListener("click", () => remote.openModal(expandBtn));
  if ($("recheck-sd")) $("recheck-sd").addEventListener("click", recheckSd);
  if ($("device-info-open")) $("device-info-open").addEventListener("click", openDeviceInfoDialog);
  if ($("device-info-copy")) $("device-info-copy").addEventListener("click", copyDeviceInfo);
  if ($("device-info-close"))
    $("device-info-close").addEventListener("click", closeDeviceInfoDialog);
  if ($("device-info-dialog")) {
    $("device-info-dialog").addEventListener("cancel", (e) => {
      e.preventDefault();
      closeDeviceInfoDialog();
    });
  }
  const logToolbar = initLogToolbar({ filename: "flipware-installer-log.txt" });
  if ($("repair-dfu")) $("repair-dfu").addEventListener("click", () => openDfuRepairDialog());
  if ($("dfu-detected-action")) {
    $("dfu-detected-action").addEventListener("click", () =>
      openDfuRepairDialog({ device: state.dfuDevices[0] || null, autoStart: true }),
    );
  }
  if ($("radio-hint-repair")) {
    $("radio-hint-repair").addEventListener("click", () => openDfuRepairDialog());
  }
  if ($("dfu-start")) $("dfu-start").addEventListener("click", onDfuPrimaryActionClick);
  if ($("dfu-close")) $("dfu-close").addEventListener("click", closeDfuRepairDialog);
  if ($("dfu-download-log")) {
    $("dfu-download-log").addEventListener("click", () => {
      if (logToolbar) {
        logToolbar.downloadLog();
        if ($("dfu-log-status")) $("dfu-log-status").textContent = "Downloaded.";
      }
    });
  }
  if ($("dfu-repair-dialog")) {
    $("dfu-repair-dialog").addEventListener("cancel", (e) => {
      e.preventDefault();
      if (!state.dfuActive) closeDfuRepairDialog();
    });
  }
  const stopWait = $("stop-wait");
  if (stopWait) stopWait.addEventListener("click", cancelPolling);
  window.addEventListener("beforeunload", (e) => {
    if (state.busy || state.dfuActive) e.preventDefault();
  });
  syncSourceUi();
  connection.bindLifecycle();
  bindWebUsbEvents();
  refresh();
  loadReleases().then((ok) => {
    updateDfuReleaseSummary();
    if (ok || state.customUrlError || (state.customUrl && state.usbSupported)) preparePackage();
  });
  if (state.usbSupported) tryAutoConnect();
  refreshKnownDfuDevices();
}

init();
