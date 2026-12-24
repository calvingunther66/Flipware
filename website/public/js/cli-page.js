// The /cli/ page: interactive Flipper Zero serial terminal in the browser
// using vendored @xterm/xterm, FitAddon, SerializeAddon, and WebSerialTransport.
// All serial traffic and exported cli-dump.txt files stay local to the tab.
//
// SPDX-License-Identifier: GPL-3.0-or-later

import { WebSerialTransport, NoCliError } from "./flipper/rpc.js";
import { CliSession } from "./flipper/cli.js";
import {
  FlipperConnection,
  describeConnectError,
  clearStaleReconnectStatus,
  getCachedDeviceName,
  setCachedDeviceName,
} from "./flipper/connection.js";
import { transferFocus, setBusyButtonState } from "./flipper/focus.js";
import { announcePolite } from "./a11y-announce.js";
import { initLogToolbar } from "./log-toolbar.js";
import { Terminal } from "../vendor/xterm/xterm.mjs";
import { FitAddon } from "../vendor/xterm/addon-fit.mjs";
import { SerializeAddon } from "../vendor/xterm/addon-serialize.mjs";

export const HISTORY_STORAGE_KEY = "flipware-cli-history";
export const FONT_SIZE_STORAGE_KEY = "cli-fontSize";
export const DUMP_STORAGE_KEY = "cli-dump";
export const MAX_DUMP_BYTES = 256 * 1024;
export const MAX_HISTORY = 100;
export const SCROLLBACK_LINES = 10000;
export const DEFAULT_FONT_SIZE = 13;
export const MIN_FONT_SIZE = 10;
export const MAX_FONT_SIZE = 24;

const MONO_FONT = 'ui-monospace, "SF Mono", Menlo, Consolas, monospace';

// ANSI escape sequence stripper for plain-text cli-dump.txt export.
// Matches CSI, OSC, and 2-byte ESC sequences.
const ANSI_RE =
  // biome-ignore lint/suspicious/noControlCharactersInRegex: intentional ANSI escape sequence matching
  /\x1b\][^\x07\x1b]*(?:\x07|\x1b\\)|\x1b\[[0-?]*[ -/]*[@-~]|\x1b[@-Z\\-_]/g;

export function stripAnsi(text) {
  if (!text) return "";
  return String(text).replace(ANSI_RE, "").replace(/\r\n/g, "\n").replace(/\r/g, "\n");
}

// WCAG AA (>= 4.5:1) terminal color themes derived from Flipware tokens.
export function getTerminalTheme(isDark = false) {
  const background = isDark ? "#0e0f10" : "#1c1d1b";
  return {
    background,
    foreground: "#f2f1ed",
    cursor: "#f2f1ed",
    cursorAccent: background,
    selectionBackground: isDark ? "#35518a" : "#3a568e",
    selectionForeground: "#ffffff",
    black: "#8f918b",
    red: "#ff8a80",
    green: "#7ad696",
    yellow: "#ffd180",
    blue: "#7db3ff",
    magenta: "#e0a3ff",
    cyan: "#7ce0e0",
    white: "#f2f1ed",
    brightBlack: "#a3a39b",
    brightRed: "#ffaba3",
    brightGreen: "#9ee6b4",
    brightYellow: "#ffe0a3",
    brightBlue: "#a3c9ff",
    brightMagenta: "#ecc2ff",
    brightCyan: "#a3eded",
    brightWhite: "#ffffff",
  };
}

export function loadHistory(storage = globalThis.localStorage) {
  try {
    if (!storage) return [];
    const raw = storage.getItem(HISTORY_STORAGE_KEY);
    if (!raw) return [];
    const parsed = JSON.parse(raw);
    if (!Array.isArray(parsed)) return [];
    return parsed
      .filter((item) => typeof item === "string" && item.trim().length > 0)
      .slice(0, MAX_HISTORY);
  } catch (e) {
    return [];
  }
}

export function saveHistory(list, storage = globalThis.localStorage) {
  try {
    if (!storage) return;
    storage.setItem(HISTORY_STORAGE_KEY, JSON.stringify(list.slice(0, MAX_HISTORY)));
  } catch (e) {
    // Ignore quota or private-browsing storage errors.
  }
}

export function pushHistory(list, command) {
  const trimmed = typeof command === "string" ? command.trim() : "";
  if (!trimmed) return list;
  const next = [trimmed, ...list.filter((item) => item !== trimmed)];
  return next.slice(0, MAX_HISTORY);
}

export function clampFontSize(size) {
  const n = Number(size);
  if (!Number.isFinite(n)) return DEFAULT_FONT_SIZE;
  return Math.min(MAX_FONT_SIZE, Math.max(MIN_FONT_SIZE, Math.round(n)));
}

export function loadFontSize(storage = globalThis.localStorage) {
  try {
    if (!storage) return DEFAULT_FONT_SIZE;
    const raw = storage.getItem(FONT_SIZE_STORAGE_KEY);
    if (raw === null || raw === "") return DEFAULT_FONT_SIZE;
    return clampFontSize(raw);
  } catch {
    return DEFAULT_FONT_SIZE;
  }
}

export function saveFontSize(size, storage = globalThis.localStorage) {
  try {
    if (!storage) return;
    storage.setItem(FONT_SIZE_STORAGE_KEY, String(clampFontSize(size)));
  } catch {
    // Ignore quota or private-browsing storage errors.
  }
}

export function capDumpTail(text, maxBytes = MAX_DUMP_BYTES) {
  if (!text || !(maxBytes > 0)) return "";
  const str = String(text);
  let bytes = 0;
  let start = str.length;
  for (let i = str.length - 1; i >= 0; i--) {
    const code = str.charCodeAt(i);
    let charBytes = 1;
    let unitStart = i;
    if (code <= 0x7f) {
      charBytes = 1;
    } else if (code <= 0x7ff) {
      charBytes = 2;
    } else if (code >= 0xdc00 && code <= 0xdfff && i > 0) {
      const prev = str.charCodeAt(i - 1);
      if (prev >= 0xd800 && prev <= 0xdbff) {
        charBytes = 4;
        unitStart = i - 1;
        i--;
      } else {
        charBytes = 3;
      }
    } else {
      charBytes = 3;
    }
    if (bytes + charBytes > maxBytes) break;
    bytes += charBytes;
    start = unitStart;
  }
  let tail = start === 0 ? str : str.slice(start);
  if (tail.length > 0 && tail.charCodeAt(0) >= 0xdc00 && tail.charCodeAt(0) <= 0xdfff) {
    tail = tail.slice(1);
  }
  return tail;
}

export function loadSessionDump(storage = globalThis.localStorage) {
  try {
    if (!storage) return "";
    const raw = storage.getItem(DUMP_STORAGE_KEY);
    return typeof raw === "string" ? raw : "";
  } catch {
    return "";
  }
}

export function saveSessionDump(dump, storage = globalThis.localStorage) {
  try {
    if (!storage) return;
    const capped = capDumpTail(dump);
    if (capped) storage.setItem(DUMP_STORAGE_KEY, capped);
    else storage.removeItem(DUMP_STORAGE_KEY);
  } catch {
    // Ignore quota or private-browsing storage errors.
  }
}

export function extractHardwareName(line) {
  if (!line) return null;
  const clean = stripAnsi(line);
  const match = /^\s*hardware_name\s*:\s*([^\r\n]+?)\s*$/.exec(clean);
  return match ? match[1].trim() || null : null;
}

const $ = (id) => document.getElementById(id);
const track = (name, params) => {
  if (window.gtag) window.gtag("event", name, params || {});
};

function prefersDarkMode() {
  return (
    typeof window.matchMedia === "function" &&
    window.matchMedia("(prefers-color-scheme: dark)").matches
  );
}

function triggerTextDownload(text, filename) {
  const blob = new Blob([text], { type: "text/plain;charset=utf-8" });
  const url = URL.createObjectURL(blob);
  const a = document.createElement("a");
  a.href = url;
  a.download = filename;
  document.body.append(a);
  a.click();
  a.remove();
  setTimeout(() => URL.revokeObjectURL(url), 1000);
}

export function initCliPage(overrides = {}) {
  const deps = {
    Terminal,
    FitAddon,
    SerializeAddon,
    WebSerialTransport,
    CliSession,
    FlipperConnection,
    ...(window.__FLIPWARE_CLI_DEPS__ || {}),
    ...overrides,
  };

  const state = {
    transport: null,
    session: null,
    term: null,
    fitAddon: null,
    serializeAddon: null,
    fontSize: loadFontSize(),
    deviceName: getCachedDeviceName() || "Flipper",
    busy: false,
    history: loadHistory(),
    lineBuffer: "",
    outputLineBuf: "",
    pendingRestoreDump: loadSessionDump(),
    restoredSession: false,
    hasSessionOutput: false,
    scrollbackDirty: false,
    historyOpen: false,
    historyDirty: true,
    historyRenderedConnected: null,
    keyboardCaptured: false,
    logLines: [],
  };

  function renderDiagnosticLog() {
    const el = $("log");
    if (!el) return;
    const supported = deps.WebSerialTransport.supported() && Boolean(window.isSecureContext);
    const portState = state.session ? "open (VID:0x0483 PID:0x5740)" : "closed";
    const header = [
      `webserial_supported: ${supported}`,
      `port_state: ${portState}`,
      `baud_rate: 230400`,
      `scrollback_limit: ${SCROLLBACK_LINES} lines`,
    ];
    el.textContent =
      header.join("\n") +
      (state.logLines.length ? "\n\n" + state.logLines.join("\n") + "\n" : "\n");
  }

  function log(level, msg) {
    state.logLines.push(`[${new Date().toISOString().slice(11, 19)}] ${level}: ${msg}`);
    if (state.logLines.length > 200) state.logLines.shift();
    renderDiagnosticLog();
  }

  function setStatus(text, kind = "") {
    const el = $("connect-status");
    if (!el) return;
    el.textContent = text;
    el.className = "status" + (kind ? " " + kind : "");
  }

  function setDeviceName(name, { cache = true } = {}) {
    const trimmed = typeof name === "string" ? name.trim() : "";
    const resolved = trimmed || "Flipper";
    state.deviceName = resolved;
    const el = $("cli-device-name");
    if (el) el.textContent = resolved;
    if (cache && trimmed) {
      setCachedDeviceName(trimmed);
    }
  }

  function scanOutputForDeviceName(text) {
    if (!text) return;
    const combined = state.outputLineBuf + text;
    const parts = combined.split(/\r\n|\n|\r/);
    const trailing = parts.pop() || "";
    state.outputLineBuf = trailing.length > 512 ? trailing.slice(-512) : trailing;
    for (const line of parts) {
      const detected = extractHardwareName(line);
      if (detected) setDeviceName(detected, { cache: true });
    }
  }

  function persistScrollback() {
    if (!state.hasSessionOutput || !state.scrollbackDirty || !state.serializeAddon) return;
    try {
      const serialized = state.serializeAddon.serialize({
        excludeModes: true,
        excludeAltBuffer: true,
      });
      if (serialized && serialized.trim().length > 0) {
        saveSessionDump(serialized);
      }
      state.scrollbackDirty = false;
    } catch (e) {
      log("warn", "Saving session scrollback failed: " + (e?.message || String(e)));
    }
  }

  let actionStatusTimer = null;

  function setActionStatus(text) {
    const el = $("cli-action-status");
    if (!el) return;
    if (actionStatusTimer !== null) {
      clearTimeout(actionStatusTimer);
      actionStatusTimer = null;
    }
    el.textContent = text || "";
    if (text) {
      actionStatusTimer = setTimeout(() => {
        actionStatusTimer = null;
        if (el.textContent === text) el.textContent = "";
      }, 5000);
      if (typeof actionStatusTimer?.unref === "function") {
        actionStatusTimer.unref();
      }
    }
  }

  function updateInputHint({ announce = false } = {}) {
    const hintEl = $("cli-input-hint");
    const badgeEl = $("cli-capture-badge");
    const connected = Boolean(state.session);
    const captured = connected && state.keyboardCaptured;
    if (badgeEl) {
      if (!connected) {
        badgeEl.textContent = "Disconnected · Connect to type";
        badgeEl.classList.toggle("is-captured", false);
        badgeEl.dataset.state = "disconnected";
      } else {
        badgeEl.textContent = captured
          ? "Capturing keys · Alt+Shift+E to release"
          : "Not capturing · Click or Enter to type";
        badgeEl.classList.toggle("is-captured", captured);
        badgeEl.dataset.state = captured ? "captured" : "uncaptured";
      }
    }
    if (!hintEl) return;
    const hintText = !connected
      ? "Connect a Flipper to type in the terminal (Tab navigates the page)."
      : captured
        ? "Keyboard captured: keys including Tab and Esc go to the Flipper CLI. Press Alt+Shift+E to release keyboard capture."
        : "Keyboard not captured (Tab navigates the page). Click the terminal, press Enter or Space, or use Capture keys to type (Alt+Shift+E to release).";
    hintEl.textContent = hintText;
    if (announce) announcePolite(hintText);
  }

  function setKeyboardCaptured(captured, { announce = false } = {}) {
    const next = Boolean(captured) && Boolean(state.session);
    const changed = next !== state.keyboardCaptured;
    state.keyboardCaptured = next;
    const btnCapture = $("btn-capture-keys");
    if (btnCapture) {
      btnCapture.setAttribute("aria-pressed", state.keyboardCaptured ? "true" : "false");
      btnCapture.classList.toggle("is-active", state.keyboardCaptured);
    }
    const mount = $("terminal-mount");
    if (mount) {
      mount.classList.toggle("is-captured", state.keyboardCaptured);
    }
    updateInputHint({ announce: announce && changed });
  }

  function focusTerminal({ capture = false, announce = false } = {}) {
    setKeyboardCaptured(Boolean(capture) && Boolean(state.session), { announce });
    if (state.term) state.term.focus();
  }

  function fitTerminal() {
    if (!state.fitAddon) return;
    try {
      state.fitAddon.fit();
    } catch (e) {
      // Container may not be laid out yet.
    }
  }

  function refreshControls() {
    const connected = Boolean(state.session);
    const connectBar = $("connect-bar");
    const connectedBar = $("connected-bar");
    const connectBtn = $("connect");
    const disconnectBtn = $("disconnect");
    const ctrlCBtn = $("btn-ctrl-c");
    const captureBtn = $("btn-capture-keys");
    const downloadBtn = $("btn-download");
    const clearBtn = $("btn-clear");

    setBusyButtonState(connectBtn, state.busy);
    setBusyButtonState(disconnectBtn, state.busy);

    if (connected) {
      connectedBar.hidden = false;
      transferFocus(connectBar, disconnectBtn);
      connectBar.hidden = true;
    } else {
      connectBar.hidden = false;
      transferFocus(connectedBar, connectBtn);
      transferFocus(ctrlCBtn, connectBtn);
      transferFocus(captureBtn, connectBtn);
      connectedBar.hidden = true;
    }

    const canSend = connected && !state.busy;
    if (!canSend) {
      if (!transferFocus(ctrlCBtn, connected ? disconnectBtn : connectBtn)) {
        transferFocus(ctrlCBtn, clearBtn);
      }
      if (!transferFocus(captureBtn, connected ? disconnectBtn : connectBtn)) {
        transferFocus(captureBtn, clearBtn);
      }
    }
    ctrlCBtn.disabled = !canSend;
    if (captureBtn) captureBtn.disabled = !canSend;

    const canDownload = Boolean(state.hasSessionOutput);
    if (!canDownload) {
      transferFocus(downloadBtn, clearBtn);
    }
    if (downloadBtn) downloadBtn.disabled = !canDownload;

    const decBtn = $("btn-font-dec");
    const incBtn = $("btn-font-inc");
    const atMinFont = state.fontSize <= MIN_FONT_SIZE;
    const atMaxFont = state.fontSize >= MAX_FONT_SIZE;
    if (atMinFont) {
      if (incBtn) incBtn.disabled = false;
      transferFocus(decBtn, incBtn);
    }
    if (atMaxFont) {
      if (decBtn) decBtn.disabled = false;
      transferFocus(incBtn, decBtn);
    }
    if (decBtn) decBtn.disabled = atMinFont;
    if (incBtn) incBtn.disabled = atMaxFont;
    updateInputHint();
    if (state.historyRenderedConnected !== connected) {
      state.historyDirty = true;
    }
    if (state.historyOpen && state.historyDirty) {
      renderHistoryMenu();
    }
    renderDiagnosticLog();
  }

  function setHistoryOpen(open) {
    state.historyOpen = Boolean(open);
    const menu = $("history-menu");
    const btn = $("btn-history");
    if (state.historyOpen && state.historyDirty) {
      renderHistoryMenu();
    }
    if (!state.historyOpen && menu) transferFocus(menu, btn);
    if (menu) menu.hidden = !state.historyOpen;
    if (btn) btn.setAttribute("aria-expanded", String(state.historyOpen));
  }

  function renderHistoryMenu() {
    const listEl = $("history-list");
    const noteEl = $("history-disconnected-note");
    const clearBtn = $("btn-history-clear");
    const historyBtn = $("btn-history");
    if (!listEl) return;
    const connected = Boolean(state.session);
    const showDisconnectedNote = !connected && state.history.length > 0;
    state.historyDirty = false;
    state.historyRenderedConnected = connected;
    if (noteEl) noteEl.hidden = !showDisconnectedNote;
    if (showDisconnectedNote && noteEl) {
      listEl.setAttribute("aria-describedby", "history-disconnected-note");
    } else {
      listEl.removeAttribute("aria-describedby");
    }
    if (!state.history.length) {
      transferFocus(clearBtn, historyBtn);
      transferFocus(listEl, historyBtn);
      listEl.innerHTML = "";
      const empty = document.createElement("p");
      empty.className = "cli-history-empty";
      empty.textContent = "No commands yet.";
      listEl.append(empty);
      if (clearBtn) clearBtn.disabled = true;
      return;
    }
    transferFocus(listEl, historyBtn);
    listEl.innerHTML = "";
    if (clearBtn) clearBtn.disabled = false;
    for (const cmd of state.history) {
      const item = document.createElement("button");
      item.type = "button";
      item.className = "cli-history-item";
      item.textContent = cmd;
      item.disabled = !connected;
      item.addEventListener("click", () => {
        if (!state.session) return;
        setHistoryOpen(false);
        state.lineBuffer = "";
        recordCommand(cmd);
        state.session.write(cmd + "\r").catch((e) => log("error", e.message));
        focusTerminal({ capture: true, announce: true });
      });
      listEl.append(item);
    }
  }

  function recordCommand(cmd) {
    const next = pushHistory(state.history, cmd);
    if (next !== state.history) {
      state.history = next;
      saveHistory(state.history);
      if (state.historyOpen) {
        renderHistoryMenu();
      } else {
        state.historyDirty = true;
      }
    }
  }

  function trackLineInput(data) {
    if (!data) return;
    // Ignore escape sequences (arrows, home/end, function keys) so they don't
    // pollute locally tracked command history.
    if (data.startsWith("\x1b")) {
      state.lineBuffer = "";
      return;
    }
    for (let i = 0; i < data.length; i++) {
      const ch = data[i];
      if (ch === "\r" || ch === "\n") {
        recordCommand(state.lineBuffer);
        state.lineBuffer = "";
      } else if (ch === "\x7f" || ch === "\b") {
        state.lineBuffer = state.lineBuffer.slice(0, -1);
      } else if (ch === "\x03" || ch === "\x15") {
        state.lineBuffer = "";
      } else if (ch >= " ") {
        state.lineBuffer += ch;
      }
    }
  }

  initLogToolbar({ filename: "flipware-cli-log.txt" });

  if (!deps.WebSerialTransport.supported() || !window.isSecureContext) {
    $("unsupported").hidden = false;
    $("cli-workspace").hidden = true;
    renderDiagnosticLog();
    track("cli_unsupported", {});
    return { state };
  }

  // Initialize xterm.js terminal with 10,000-line scrollback, FitAddon, and SerializeAddon.
  const term = new deps.Terminal({
    scrollback: SCROLLBACK_LINES,
    cursorBlink: true,
    convertEol: false,
    screenReaderMode: true,
    fontFamily: MONO_FONT,
    fontSize: state.fontSize,
    theme: getTerminalTheme(prefersDarkMode()),
  });
  const fitAddon = new deps.FitAddon();
  const serializeAddon = new deps.SerializeAddon();
  term.loadAddon(fitAddon);
  term.loadAddon(serializeAddon);
  const terminalMount = $("terminal-mount");
  term.open(terminalMount);
  if (term.textarea) {
    term.textarea.setAttribute("aria-describedby", "cli-input-hint");
  }
  if (typeof term.attachCustomKeyEventHandler === "function") {
    term.attachCustomKeyEventHandler((event) => {
      if (event.type !== "keydown") {
        return state.keyboardCaptured;
      }
      const isReleaseChord =
        event.altKey &&
        event.shiftKey &&
        !event.ctrlKey &&
        !event.metaKey &&
        (event.code === "KeyE" || event.key?.toLowerCase() === "e");
      if (state.keyboardCaptured && isReleaseChord) {
        event.preventDefault?.();
        setKeyboardCaptured(false, { announce: true });
        return false;
      }
      if (!state.keyboardCaptured) {
        if (!state.session) return false;
        const isCaptureTrigger =
          !event.altKey &&
          !event.ctrlKey &&
          !event.metaKey &&
          !event.shiftKey &&
          (event.key === "Enter" ||
            event.key === " " ||
            event.key === "Spacebar" ||
            event.code === "Space");
        if (isCaptureTrigger) {
          event.preventDefault?.();
          setKeyboardCaptured(true, { announce: true });
          return false;
        }
        return false;
      }
      return true;
    });
  }
  terminalMount?.addEventListener("click", () => {
    if (!state.session) return;
    focusTerminal({ capture: true, announce: true });
  });
  term.textarea?.addEventListener("blur", (event) => {
    if (event.relatedTarget === $("btn-capture-keys")) return;
    if (state.keyboardCaptured) {
      setKeyboardCaptured(false, { announce: true });
    }
  });
  state.term = term;
  state.fitAddon = fitAddon;
  state.serializeAddon = serializeAddon;
  fitTerminal();

  term.onData((data) => {
    if (!state.session) return;
    trackLineInput(data);
    state.session.write(data).catch((e) => log("error", "Write failed: " + e.message));
  });

  // Keep terminal theme synced with OS color scheme changes.
  if (typeof window.matchMedia === "function") {
    const mq = window.matchMedia("(prefers-color-scheme: dark)");
    const onThemeChange = (e) => {
      term.options.theme = getTerminalTheme(e.matches);
    };
    if (typeof mq.addEventListener === "function") mq.addEventListener("change", onThemeChange);
  }

  // Refit terminal automatically on container or viewport resize.
  if (typeof window.ResizeObserver === "function") {
    const ro = new window.ResizeObserver(() => fitTerminal());
    ro.observe($("terminal-mount"));
  }
  window.addEventListener("resize", fitTerminal);

  const connection = new deps.FlipperConnection({
    log,
    transportClass: deps.WebSerialTransport,
    sessionClass: deps.CliSession,
    ...(overrides.retryDelaysMs !== undefined ? { retryDelaysMs: overrides.retryDelaysMs } : {}),
    ...(overrides.maxRetryMs !== undefined ? { maxRetryMs: overrides.maxRetryMs } : {}),
    onStateChange: (status) => {
      state.busy = status === "connecting" || status === "reconnecting";
      if (status === "connecting") {
        setStatus("Connecting…");
      } else if (status === "reconnecting") {
        setStatus("Reconnecting to Flipper…");
      }
      refreshControls();
    },
    onSessionCreated: ({ session, transport }) => {
      state.transport = transport;
      state.outputLineBuf = "";
      if (!state.restoredSession) {
        term.reset();
        state.scrollbackDirty = false;
      }
      session.onData((text) => {
        const wasEmpty = !state.hasSessionOutput;
        state.hasSessionOutput = true;
        state.scrollbackDirty = true;
        scanOutputForDeviceName(text);
        term.write(text);
        if (wasEmpty) refreshControls();
      });
    },
    onConnected: ({ session, transport, auto }) => {
      state.transport = transport;
      state.session = session;
      state.restoredSession = false;
      setDeviceName(getCachedDeviceName() || "Flipper", { cache: false });
      const connectMessage = auto ? "Auto-connected via USB." : "";
      setStatus(connectMessage, connectMessage ? "ok" : "");
      track("cli_connect", { result: "ok" });
      state.busy = false;
      refreshControls();
      fitTerminal();
      focusTerminal({ capture: !auto, announce: !auto });
    },
    onBeforeDisconnect: () => {
      persistScrollback();
    },
    onDisconnected: ({ reason }) => {
      if (reason === "unexpected") {
        persistScrollback();
      }
      state.transport = null;
      state.session = null;
      state.lineBuffer = "";
      state.outputLineBuf = "";
      state.busy = false;
      setKeyboardCaptured(false);
      if (reason === "manual") {
        setStatus("Disconnected.");
      } else if (reason === "unexpected") {
        setStatus("The Flipper was disconnected.", "warn");
      } else if (reason !== "replace") {
        setStatus("");
      }
      refreshControls();
    },
  });

  async function disconnect({ quiet = false, userInitiated = false, manual = userInitiated } = {}) {
    if (state.busy || $("disconnect")?.getAttribute("aria-disabled") === "true") return;
    state.busy = true;
    refreshControls();
    try {
      await connection.disconnect({
        manual,
        reason: manual ? "manual" : quiet ? "teardown" : "teardown",
      });
      if (!quiet && !manual) setStatus("Disconnected.");
    } finally {
      state.busy = false;
      refreshControls();
    }
  }

  async function connect() {
    if (
      state.busy ||
      connection.connecting ||
      $("connect")?.getAttribute("aria-disabled") === "true"
    ) {
      return false;
    }
    setStatus("");
    const res = await connection.connect();
    if (res.ok || res.cancelled) return res.ok;
    setStatus(describeConnectError(res), "bad");
    if (res.stage !== "request" && res.stage !== "open") {
      track("cli_connect", { result: res.error instanceof NoCliError ? "no_answer" : "error" });
    }
    refreshControls();
    return false;
  }

  async function tryAutoConnect() {
    const res = await connection.tryAutoReconnect();
    clearStaleReconnectStatus(res, connection, $("connect-status"), () => setStatus(""));
    return res.ok;
  }

  function changeFontSize(delta) {
    const next = clampFontSize(state.fontSize + delta);
    if (next === state.fontSize) return;
    state.fontSize = next;
    saveFontSize(next);
    term.options.fontSize = next;
    fitTerminal();
    refreshControls();
    if (next <= MIN_FONT_SIZE) {
      announcePolite(`Terminal font size ${next} pixels, minimum reached.`);
    } else if (next >= MAX_FONT_SIZE) {
      announcePolite(`Terminal font size ${next} pixels, maximum reached.`);
    } else {
      announcePolite(`Terminal font size ${next} pixels.`);
    }
  }

  function restorePreviousSession() {
    const dump = state.pendingRestoreDump;
    if (!dump) return;
    const btn = $("btn-restore-session");
    term.write(dump);
    state.pendingRestoreDump = "";
    state.restoredSession = true;
    state.hasSessionOutput = true;
    refreshControls();
    if (btn) {
      const captureBtn = $("btn-capture-keys");
      const fallback =
        (captureBtn && !captureBtn.disabled ? captureBtn : null) ||
        $("btn-download") ||
        $("connect") ||
        $("btn-clear") ||
        $("terminal-mount");
      transferFocus(btn, fallback);
      btn.hidden = true;
    }
    announcePolite("Previous terminal session restored.");
  }

  const restoreBtn = $("btn-restore-session");
  if (restoreBtn) {
    restoreBtn.hidden = !(state.pendingRestoreDump && state.pendingRestoreDump.trim().length > 0);
    restoreBtn.addEventListener("click", restorePreviousSession);
  }

  $("connect").addEventListener("click", connect);
  $("disconnect").addEventListener("click", () => disconnect({ manual: true }));
  $("btn-capture-keys")?.addEventListener("click", () => {
    if (!state.session) return;
    const next = !state.keyboardCaptured;
    if (next) {
      focusTerminal({ capture: true, announce: true });
    } else {
      setKeyboardCaptured(false, { announce: true });
    }
  });
  $("btn-font-dec").addEventListener("click", () => changeFontSize(-1));
  $("btn-font-inc").addEventListener("click", () => changeFontSize(1));

  $("btn-history").addEventListener("click", (e) => {
    e.stopPropagation();
    setHistoryOpen(!state.historyOpen);
  });
  $("btn-history-clear").addEventListener("click", () => {
    state.history = [];
    saveHistory(state.history);
    if (state.historyOpen) {
      renderHistoryMenu();
    } else {
      state.historyDirty = true;
    }
    announcePolite("Command history cleared.", { force: true });
  });
  document.addEventListener("click", (e) => {
    if (!state.historyOpen) return;
    const wrap = $("btn-history").closest(".cli-history-wrap");
    if (wrap && !wrap.contains(e.target)) setHistoryOpen(false);
  });
  document.addEventListener("keydown", (e) => {
    if (e.key === "Escape" && state.historyOpen) {
      setHistoryOpen(false);
      $("btn-history").focus();
    }
  });

  $("btn-ctrl-c").addEventListener("click", () => {
    if (!state.session) return;
    state.lineBuffer = "";
    state.session.sendCtrlC().catch((e) => log("error", "Send Ctrl+C failed: " + e.message));
    focusTerminal({ capture: true, announce: true });
  });

  $("btn-clear").addEventListener("click", () => {
    term.clear();
    saveSessionDump("");
    state.hasSessionOutput = false;
    state.restoredSession = false;
    state.pendingRestoreDump = "";
    state.scrollbackDirty = false;
    const restoreBtnEl = $("btn-restore-session");
    if (restoreBtnEl) {
      transferFocus(restoreBtnEl, $("btn-clear"));
      restoreBtnEl.hidden = true;
    }
    refreshControls();
    if (state.session) {
      focusTerminal({ capture: true, announce: true });
    }
    setActionStatus("Terminal cleared.");
    announcePolite("Terminal cleared.", { force: true });
  });

  $("btn-download").addEventListener("click", () => {
    const serialized = serializeAddon.serialize({ excludeModes: true, excludeAltBuffer: true });
    const plain = stripAnsi(serialized);
    if (plain.trim().length === 0) {
      setActionStatus("No terminal output to download.");
      announcePolite("No terminal output to download.", { force: true });
      return;
    }
    triggerTextDownload(plain, "cli-dump.txt");
    track("cli_download_log", { bytes: plain.length });
    setActionStatus("Downloaded cli-dump.txt.");
    announcePolite("Downloaded cli-dump.txt.", { force: true });
  });

  const unbindLifecycle = connection.bindLifecycle(window, navigator);
  const onPageHide = () => {
    persistScrollback();
  };
  const onVisibilityChange = () => {
    if (document.visibilityState === "hidden") {
      persistScrollback();
    }
  };
  window.addEventListener("pagehide", onPageHide);
  document.addEventListener("visibilitychange", onVisibilityChange);

  setDeviceName(state.deviceName, { cache: false });
  updateInputHint();
  refreshControls();
  tryAutoConnect().then((connected) => {
    if (!connected && !state.session && !state.busy && !state.hasSessionOutput) {
      term.writeln("Flipware Serial CLI — click Connect to open a USB serial session.");
    }
  });

  return {
    state,
    connection,
    connect,
    disconnect,
    tryAutoConnect,
    changeFontSize,
    fitTerminal,
    focusTerminal,
    setKeyboardCaptured,
    restorePreviousSession,
    persistScrollback,
    unbindLifecycle,
  };
}

if (!window.__FLIPWARE_CLI_NO_AUTO_INIT__) {
  initCliPage();
}
