// Tests for /cli/ page, CliSession raw serial handshake, RPC stopSession
// fallback, localStorage command history, ANSI stripping, WCAG AA terminal
// theme contrast, and primary navigation links.
import { test } from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { JSDOM } from "jsdom";

import { CliSession } from "../public/js/flipper/cli.js";
import { NoCliError } from "../public/js/flipper/rpc.js";
import { decodeMain } from "../public/js/flipper/protobuf.js";

const here = path.dirname(fileURLToPath(import.meta.url));
const publicDir = path.join(here, "../public");
const cliHtml = fs.readFileSync(path.join(publicDir, "cli/index.html"), "utf8");

const until = async (check, what, ms = 5000) => {
  const end = Date.now() + ms;
  while (!check()) {
    if (Date.now() > end) throw new Error("timed out waiting for " + what);
    await new Promise((r) => setTimeout(r, 10));
  }
};

function createMockTransport() {
  const dataListeners = [];
  const closeListeners = [];
  const written = [];
  let closed = false;
  return {
    written,
    get closed() {
      return closed;
    },
    onData(cb) {
      dataListeners.push(cb);
    },
    onClose(cb) {
      closeListeners.push(cb);
    },
    async write(bytes) {
      written.push(new Uint8Array(bytes));
      if (this.onWrite) this.onWrite(new Uint8Array(bytes));
    },
    emitData(data) {
      const bytes =
        typeof data === "string" ? new TextEncoder().encode(data) : new Uint8Array(data);
      for (const cb of dataListeners) cb(bytes);
    },
    emitClose() {
      if (closed) return;
      closed = true;
      for (const cb of closeListeners) cb();
    },
    async close() {
      closed = true;
    },
  };
}

// ---- CliSession unit tests -----------------------------------------------

test("CliSession wakes >: prompt with 0x01 and streams UTF-8 bidirectionally", async () => {
  const transport = createMockTransport();
  transport.onWrite = (bytes) => {
    if (bytes.length === 1 && bytes[0] === 0x01) {
      setTimeout(() => transport.emitData("\r\nWelcome to Flipper Zero\r\n>: "), 5);
    }
  };

  const received = [];
  const session = new CliSession(transport);
  session.onData((text) => received.push(text));

  await session.start({ promptTimeoutMs: 200, stopTimeoutMs: 200 });
  assert.equal(transport.written.length, 1);
  assert.deepEqual([...transport.written[0]], [0x01]);
  assert.match(received.join(""), />: /);

  // Split a multi-byte UTF-8 character ("✓" = E2 9C 93) across two USB packets
  transport.emitData(new Uint8Array([0xe2, 0x9c]));
  transport.emitData(new Uint8Array([0x93, 0x0a]));
  assert.match(received.join(""), /✓\n/);

  await session.write("device_info\r");
  assert.equal(new TextDecoder().decode(transport.written[1]), "device_info\r");

  await session.sendCtrlC();
  assert.deepEqual([...transport.written[2]], [0x03]);

  await session.stop();
  assert.deepEqual([...transport.written[3]], [0x03]);
  assert.equal(session.closed, true);
});

test("CliSession falls back to protobuf stopSession when port is in RPC mode", async () => {
  const transport = createMockTransport();
  let inRpcMode = true;
  let sawStopSession = false;

  transport.onWrite = (bytes) => {
    if (inRpcMode) {
      try {
        const decoded = decodeMain(bytes);
        if (decoded && decoded.message.type === "stopSession") {
          sawStopSession = true;
          inRpcMode = false;
          setTimeout(() => transport.emitData("\r\n>: "), 5);
        }
      } catch (e) {
        // Ignore non-protobuf bytes (e.g. 0x01) while in RPC mode
      }
      return;
    }
    if (bytes.length === 1 && bytes[0] === 0x01) {
      setTimeout(() => transport.emitData(">: "), 5);
    }
  };

  const session = new CliSession(transport);
  await session.start({ promptTimeoutMs: 40, stopTimeoutMs: 200 });
  assert.equal(sawStopSession, true, "expected protobuf stopSession frame to exit RPC mode");
  await session.stop();
});

test("CliSession throws NoCliError when device never answers with >:", async () => {
  const transport = createMockTransport();
  const session = new CliSession(transport);
  await assert.rejects(
    () => session.start({ promptTimeoutMs: 30, stopTimeoutMs: 30 }),
    (err) => err instanceof NoCliError,
  );
});

test("CliSession notifies onClose listeners when transport disconnects", () => {
  const transport = createMockTransport();
  const session = new CliSession(transport);
  let closedCount = 0;
  session.onClose(() => closedCount++);
  transport.emitClose();
  assert.equal(closedCount, 1);
  assert.equal(session.closed, true);
});

// ---- Pure helper tests ---------------------------------------------------

function contrastRatio(hex1, hex2) {
  const parse = (hex) => {
    const m = /^#([0-9a-f]{6})$/i.exec(hex);
    assert.ok(m, `Expected 6-digit hex color, got ${hex}`);
    return [0, 2, 4].map((i) => parseInt(m[1].slice(i, i + 2), 16));
  };
  const lum = (rgb) => {
    const [r, g, b] = rgb.map((c) => {
      const s = c / 255;
      return s <= 0.03928 ? s / 12.92 : Math.pow((s + 0.055) / 1.055, 2.4);
    });
    return 0.2126 * r + 0.7152 * g + 0.0722 * b;
  };
  const l1 = lum(parse(hex1));
  const l2 = lum(parse(hex2));
  const [bright, dark] = l1 >= l2 ? [l1, l2] : [l2, l1];
  return (bright + 0.05) / (dark + 0.05);
}

test("terminal themes meet WCAG AA (>= 4.5:1) contrast in light and dark modes", async () => {
  const dom = new JSDOM(cliHtml, { url: "https://flipware-fw.dev/cli/" });
  dom.window.__FLIPWARE_CLI_NO_AUTO_INIT__ = true;
  Object.assign(globalThis, { window: dom.window, document: dom.window.document });
  const mod = await import(`../public/js/cli-page.js?theme=${Math.random()}`);

  for (const isDark of [false, true]) {
    const theme = mod.getTerminalTheme(isDark);
    const bg = theme.background;
    const fgKeys = [
      "foreground",
      "black",
      "red",
      "green",
      "yellow",
      "blue",
      "magenta",
      "cyan",
      "white",
      "brightBlack",
      "brightRed",
      "brightGreen",
      "brightYellow",
      "brightBlue",
      "brightMagenta",
      "brightCyan",
      "brightWhite",
    ];
    for (const key of fgKeys) {
      const ratio = contrastRatio(theme[key], bg);
      assert.ok(
        ratio >= 4.5,
        `${isDark ? "dark" : "light"} theme ${key} (${theme[key]}) on ${bg} has contrast ${ratio.toFixed(2)} < 4.5`,
      );
    }
  }
});

test("stripAnsi removes ANSI CSI/OSC sequences and pushHistory deduplicates and caps", async () => {
  const dom = new JSDOM(cliHtml, { url: "https://flipware-fw.dev/cli/" });
  dom.window.__FLIPWARE_CLI_NO_AUTO_INIT__ = true;
  Object.assign(globalThis, { window: dom.window, document: dom.window.document });
  const mod = await import(`../public/js/cli-page.js?helpers=${Math.random()}`);

  const ansi =
    "\x1b[32m>:\x1b[0m device_info\r\n\x1b[1;34mhardware_model\x1b[0m : Flipper Zero\r\n";
  assert.equal(mod.stripAnsi(ansi), ">: device_info\nhardware_model : Flipper Zero\n");

  let hist = [];
  hist = mod.pushHistory(hist, "  device_info  ");
  hist = mod.pushHistory(hist, "top");
  hist = mod.pushHistory(hist, "device_info");
  hist = mod.pushHistory(hist, "   ");
  assert.deepEqual(hist, ["device_info", "top"]);

  let many = [];
  for (let i = 0; i < 120; i++) many = mod.pushHistory(many, `cmd_${i}`);
  assert.equal(many.length, mod.MAX_HISTORY);
  assert.equal(many[0], "cmd_119");
});

// ---- /cli/ page JSDOM integration tests ----------------------------------

function createFakeTerminalDeps() {
  const instances = [];

  class FakeTerminal {
    constructor(opts) {
      this.options = { ...opts };
      this.buffer = [];
      this.focused = false;
      this.dataHandlers = [];
      this.addons = [];
      this.customKeyEventHandler = null;
      this.textarea = null;
      instances.push(this);
    }
    loadAddon(addon) {
      this.addons.push(addon);
      if (addon.activate) addon.activate(this);
    }
    open(el) {
      this.element = el;
      const doc = el?.ownerDocument || globalThis.document;
      if (doc) {
        const ta = doc.createElement("textarea");
        ta.className = "xterm-helper-textarea";
        el?.appendChild(ta);
        this.textarea = ta;
      }
    }
    attachCustomKeyEventHandler(fn) {
      this.customKeyEventHandler = fn;
    }
    write(text) {
      this.buffer.push(String(text));
    }
    writeln(text) {
      this.buffer.push(String(text) + "\r\n");
    }
    clear() {
      this.buffer = [];
    }
    reset() {
      this.buffer = [];
    }
    focus() {
      this.focused = true;
      this.textarea?.focus?.();
    }
    onData(cb) {
      this.dataHandlers.push(cb);
      return { dispose() {} };
    }
    simulateInput(str) {
      for (const cb of this.dataHandlers) cb(str);
    }
  }

  class FakeFitAddon {
    constructor() {
      this.fitCount = 0;
    }
    activate(term) {
      this.term = term;
    }
    fit() {
      this.fitCount++;
    }
  }

  class FakeSerializeAddon {
    activate(term) {
      this.term = term;
    }
    serialize() {
      return this.term ? this.term.buffer.join("") : "";
    }
  }

  return { FakeTerminal, FakeFitAddon, FakeSerializeAddon, instances };
}

function createFakeSerialPort(onWrite) {
  let controller;
  const writes = [];
  const port = {
    writes,
    closed: false,
    getInfo() {
      return { usbVendorId: 0x0483, usbProductId: 0x5740 };
    },
    async open() {
      this.readable = new ReadableStream({
        start(c) {
          controller = c;
        },
        cancel() {
          controller = null; // a closed port can't deliver a delayed reply
        },
      });
      this.writable = new WritableStream({
        write(chunk) {
          const copy = new Uint8Array(chunk);
          writes.push(copy);
          if (onWrite) onWrite(copy, port);
        },
      });
    },
    async setSignals() {},
    emit(text) {
      if (controller) controller.enqueue(new TextEncoder().encode(text));
    },
    async close() {
      this.closed = true;
      this.readable = null;
    },
  };
  return port;
}

let previousCtrl = null;

async function openCliPage({
  serial = true,
  knownPorts = [],
  requestPortFn = null,
  initialHistory = null,
  initialFontSize = null,
  initialDump = null,
  cachedDeviceName = null,
  manualDisconnect = false,
  retryDelaysMs = undefined,
} = {}) {
  const dom = new JSDOM(cliHtml, { url: "https://flipware-fw.dev/cli/" });
  const { window } = dom;
  const fakeDeps = createFakeTerminalDeps();

  const downloads = [];
  const blobMap = new Map();
  let blobSeq = 0;
  window.URL.createObjectURL = (blob) => {
    const u = `blob:cli-${++blobSeq}`;
    blobMap.set(u, blob);
    return u;
  };
  window.URL.revokeObjectURL = () => {};
  const origClick = window.HTMLAnchorElement.prototype.click;
  window.HTMLAnchorElement.prototype.click = function () {
    if (this.download && blobMap.has(this.href)) {
      downloads.push({ filename: this.download, blob: blobMap.get(this.href) });
      return;
    }
    return origClick.call(this);
  };

  if (initialHistory) {
    window.localStorage.setItem("flipware-cli-history", JSON.stringify(initialHistory));
  }
  if (initialFontSize !== null) {
    window.localStorage.setItem("cli-fontSize", String(initialFontSize));
  }
  if (initialDump !== null) {
    window.localStorage.setItem("cli-dump", initialDump);
  }
  if (cachedDeviceName !== null) {
    window.sessionStorage.setItem("flipware_device_name", cachedDeviceName);
  }
  if (manualDisconnect) {
    window.sessionStorage.setItem("flipware_manual_disconnect", "1");
  }

  Object.defineProperty(window, "isSecureContext", { value: true });
  const serialListeners = new Map();
  const nav = serial
    ? {
        serial: {
          requestPort: requestPortFn || (async () => createFakeSerialPort()),
          getPorts: async () => (typeof knownPorts === "function" ? knownPorts() : knownPorts),
          addEventListener(type, fn) {
            if (!serialListeners.has(type)) serialListeners.set(type, new Set());
            serialListeners.get(type).add(fn);
          },
          removeEventListener(type, fn) {
            serialListeners.get(type)?.delete(fn);
          },
          dispatch(type, evt = {}) {
            for (const fn of serialListeners.get(type) || []) fn(evt);
          },
        },
      }
    : {};

  window.__FLIPWARE_CLI_NO_AUTO_INIT__ = true;
  window.gtag = () => {};

  // A page left connected by an earlier test would keep updating whatever `document` is current
  await previousCtrl?.disconnect?.({ quiet: true });

  Object.assign(globalThis, {
    window,
    document: window.document,
    HTMLElement: window.HTMLElement,
    URL: window.URL,
    localStorage: window.localStorage,
    sessionStorage: window.sessionStorage,
  });
  Object.defineProperty(globalThis, "navigator", { value: nav, configurable: true });

  const mod = await import(`../public/js/cli-page.js?page=${Math.random()}`);
  const ctrl = mod.initCliPage({
    Terminal: fakeDeps.FakeTerminal,
    FitAddon: fakeDeps.FakeFitAddon,
    SerializeAddon: fakeDeps.FakeSerializeAddon,
    ...(retryDelaysMs !== undefined ? { retryDelaysMs } : {}),
  });

  previousCtrl = ctrl;

  const $ = (id) => window.document.getElementById(id);
  return { window, nav, $, ctrl, fakeDeps, downloads, mod };
}

test("/cli/ shows unsupported browser warning when Web Serial is unavailable", async () => {
  const { $ } = await openCliPage({ serial: false });
  assert.equal($("unsupported").hidden, false);
  assert.equal($("unsupported").getAttribute("role"), "alert");
  assert.equal($("cli-workspace").hidden, true);
});

test("/cli/ connects, streams commands, persists history, sends Ctrl+C, refits on font change, and exports cli-dump.txt", async () => {
  const port = createFakeSerialPort((bytes, p) => {
    if (bytes.length === 1 && bytes[0] === 0x01) {
      setTimeout(() => p.emit("Flipper Zero\r\n\x1b[32m>:\x1b[0m "), 5);
      return;
    }
    const str = new TextDecoder().decode(bytes);
    if (str.includes("\r")) {
      setTimeout(() => p.emit("hardware_model : Flipper Zero\r\n>: "), 5);
    }
  });

  const { window, $, fakeDeps, downloads } = await openCliPage({
    requestPortFn: async () => port,
  });

  const term = fakeDeps.instances[0];
  const fitAddon = term.addons[0];
  assert.equal(term.options.scrollback, 10000);
  assert.equal(term.options.screenReaderMode, true);
  assert.equal($("btn-ctrl-c").disabled, true);

  // Connect
  $("connect").click();
  await until(() => !$("connected-bar").hidden, "connected bar visible");
  assert.equal($("connect-bar").hidden, true);
  assert.equal($("btn-ctrl-c").disabled, false);
  assert.equal(term.focused, true);

  // Type a command and submit
  term.simulateInput("device_info\r");
  await until(() => term.buffer.join("").includes("hardware_model"), "device_info output");

  // Command persisted in localStorage and shown in History menu
  const saved = JSON.parse(window.localStorage.getItem("flipware-cli-history"));
  assert.deepEqual(saved, ["device_info"]);
  $("btn-history").click();
  assert.equal($("history-menu").hidden, false);
  const histItem = $("history-list").querySelector(".cli-history-item");
  assert.equal(histItem.textContent, "device_info");

  // Send Ctrl+C
  $("btn-ctrl-c").click();
  await until(
    () => port.writes.some((w) => w.length === 1 && w[0] === 0x03),
    "Ctrl+C byte written",
  );

  // Font size controls update options and call fit()
  const fitsBefore = fitAddon.fitCount;
  const sizeBefore = term.options.fontSize;
  $("btn-font-inc").click();
  assert.equal(term.options.fontSize, sizeBefore + 1);
  assert.ok(fitAddon.fitCount > fitsBefore, "fit() called on Font +");
  $("btn-font-dec").click();
  assert.equal(term.options.fontSize, sizeBefore);

  // Download log exports plain-text cli-dump.txt without raw ANSI codes
  $("btn-download").click();
  assert.equal(downloads.length, 1);
  assert.equal(downloads[0].filename, "cli-dump.txt");
  const dumpText = await downloads[0].blob.text();
  assert.match(dumpText, /hardware_model : Flipper Zero/);
  // biome-ignore lint/suspicious/noControlCharactersInRegex: verify ANSI ESC sequences were stripped
  assert.doesNotMatch(dumpText, /\x1b\[/);

  // Clear terminal
  $("btn-clear").click();
  assert.equal(term.buffer.length, 0);

  // Disconnect sends Ctrl+C and closes port
  $("disconnect").click();
  await until(() => $("connected-bar").hidden && !$("connect-bar").hidden, "disconnected");
  assert.equal(port.closed, true);
});

test("/cli/ auto-connects to previously granted Flipper port via WebSerialTransport.findKnown()", async () => {
  const knownPort = createFakeSerialPort((bytes, p) => {
    if (bytes.length === 1 && bytes[0] === 0x01) {
      setTimeout(() => p.emit(">: "), 5);
    }
  });

  const { $, ctrl } = await openCliPage({ knownPorts: [knownPort] });
  await until(() => !$("connected-bar").hidden, "auto-connected via findKnown");
  assert.match($("connect-status").textContent, /Auto-connected/);
  assert.equal(ctrl.state.keyboardCaptured, false, "auto-connect must not trap keyboard focus");
  assert.equal($("btn-capture-keys").getAttribute("aria-pressed"), "false");
  assert.equal($("cli-capture-badge").dataset.state, "uncaptured");
  assert.equal($("cli-capture-badge").classList.contains("is-captured"), false);
});

test("/cli/ gates keyboard capture on active session, keeps Tab/Shift+Tab/Escape unblocked, toggles capture when connected, releases on Alt+Shift+E/blur/disconnect, and announces changes", async () => {
  const port = createFakeSerialPort((bytes, p) => {
    if (bytes.length === 1 && bytes[0] === 0x01) {
      setTimeout(() => p.emit(">: "), 5);
    }
  });

  const { window, $, ctrl, fakeDeps } = await openCliPage({
    requestPortFn: async () => port,
  });

  const term = fakeDeps.instances[0];
  const mount = $("terminal-mount");
  const btnCapture = $("btn-capture-keys");
  const badge = $("cli-capture-badge");
  const hint = $("cli-input-hint");

  // Initial disconnected state: Capture keys disabled, distinct badge/hint copy, ARIA attributes intact
  assert.equal(typeof term.customKeyEventHandler, "function");
  assert.equal(btnCapture.disabled, true);
  assert.equal(btnCapture.getAttribute("aria-pressed"), "false");
  assert.equal(btnCapture.classList.contains("is-active"), false);
  assert.equal(badge.dataset.state, "disconnected");
  assert.equal(badge.classList.contains("is-captured"), false);
  assert.match(badge.textContent, /Disconnected/i);
  assert.equal(mount.getAttribute("aria-describedby"), "cli-input-hint");
  assert.equal(term.textarea.getAttribute("aria-describedby"), "cli-input-hint");
  assert.equal(mount.classList.contains("is-captured"), false);
  assert.match(hint.textContent, /Connect a Flipper/i);
  assert.equal(ctrl.state.keyboardCaptured, false);

  // While disconnected: Tab, Shift+Tab, Escape, Enter, Space, click, button, and Clear never trap focus
  const tabEvt = new window.KeyboardEvent("keydown", { key: "Tab", cancelable: true });
  assert.equal(term.customKeyEventHandler(tabEvt), false);
  assert.equal(tabEvt.defaultPrevented, false);

  const shiftTabEvt = new window.KeyboardEvent("keydown", {
    key: "Tab",
    shiftKey: true,
    cancelable: true,
  });
  assert.equal(term.customKeyEventHandler(shiftTabEvt), false);
  assert.equal(shiftTabEvt.defaultPrevented, false);

  const escEvt = new window.KeyboardEvent("keydown", { key: "Escape", cancelable: true });
  assert.equal(term.customKeyEventHandler(escEvt), false);
  assert.equal(escEvt.defaultPrevented, false);

  const disconnectedEnter = new window.KeyboardEvent("keydown", { key: "Enter", cancelable: true });
  assert.equal(term.customKeyEventHandler(disconnectedEnter), false);
  assert.equal(disconnectedEnter.defaultPrevented, false);
  assert.equal(ctrl.state.keyboardCaptured, false);

  const disconnectedSpace = new window.KeyboardEvent("keydown", {
    key: " ",
    code: "Space",
    cancelable: true,
  });
  assert.equal(term.customKeyEventHandler(disconnectedSpace), false);
  assert.equal(disconnectedSpace.defaultPrevented, false);
  assert.equal(ctrl.state.keyboardCaptured, false);

  mount.click();
  assert.equal(ctrl.state.keyboardCaptured, false);
  btnCapture.click();
  assert.equal(ctrl.state.keyboardCaptured, false);
  $("btn-clear").click();
  assert.equal(ctrl.state.keyboardCaptured, false);

  // Connect manually: enables Capture keys and activates capture automatically
  $("connect").click();
  await until(() => !$("connected-bar").hidden, "connected");
  assert.equal(btnCapture.disabled, false);
  assert.equal(ctrl.state.keyboardCaptured, true);
  assert.equal(btnCapture.getAttribute("aria-pressed"), "true");
  assert.equal(btnCapture.classList.contains("is-active"), true);
  assert.equal(mount.classList.contains("is-captured"), true);
  assert.equal(badge.dataset.state, "captured");
  assert.equal(badge.classList.contains("is-captured"), true);
  assert.match(hint.textContent, /Keyboard captured/i);

  // While captured: Tab and typing keys return true so xterm handles them (e.g. CLI Tab completion)
  const tabCaptured = new window.KeyboardEvent("keydown", { key: "Tab", cancelable: true });
  assert.equal(term.customKeyEventHandler(tabCaptured), true);
  const keyA = new window.KeyboardEvent("keydown", { key: "a", cancelable: true });
  assert.equal(term.customKeyEventHandler(keyA), true);

  // Alt+Shift+E releases capture (checking code === "KeyE" for macOS/dead-key compatibility)
  const releaseMac = new window.KeyboardEvent("keydown", {
    key: "´",
    code: "KeyE",
    altKey: true,
    shiftKey: true,
    cancelable: true,
  });
  assert.equal(term.customKeyEventHandler(releaseMac), false);
  assert.equal(releaseMac.defaultPrevented, true);
  assert.equal(ctrl.state.keyboardCaptured, false);
  assert.equal(btnCapture.getAttribute("aria-pressed"), "false");
  assert.equal(btnCapture.classList.contains("is-active"), false);
  assert.equal(mount.classList.contains("is-captured"), false);
  assert.equal(badge.dataset.state, "uncaptured");
  assert.match(hint.textContent, /Alt\+Shift\+E/);
  await new Promise((r) => setTimeout(r, 70)); // the first announcement waits for the live region to register
  await until(
    () => /Keyboard not captured/i.test($("a11y-announce-polite").textContent),
    "announcement",
  );
  assert.match($("a11y-announce-polite").textContent, /Keyboard not captured/i);

  // Subsequent keyup of Alt+Shift+E or Enter does not re-toggle
  const releaseKeyup = new window.KeyboardEvent("keyup", {
    key: "E",
    code: "KeyE",
    altKey: true,
    shiftKey: true,
  });
  assert.equal(term.customKeyEventHandler(releaseKeyup), false);
  const enterKeyup = new window.KeyboardEvent("keyup", { key: "Enter", cancelable: true });
  assert.equal(term.customKeyEventHandler(enterKeyup), false);
  assert.equal(ctrl.state.keyboardCaptured, false);

  // While connected and uncaptured: Tab returns false so browser focus moves freely
  const tabUncaptured = new window.KeyboardEvent("keydown", { key: "Tab", cancelable: true });
  assert.equal(term.customKeyEventHandler(tabUncaptured), false);
  assert.equal(tabUncaptured.defaultPrevented, false);

  // Unmodified Enter activates capture and announces politely
  const enterEnable = new window.KeyboardEvent("keydown", { key: "Enter", cancelable: true });
  assert.equal(term.customKeyEventHandler(enterEnable), false);
  assert.equal(enterEnable.defaultPrevented, true);
  assert.equal(ctrl.state.keyboardCaptured, true);
  await until(
    () => /Keyboard captured/i.test($("a11y-announce-polite").textContent),
    "announcement",
  );
  assert.match($("a11y-announce-polite").textContent, /Keyboard captured/i);

  // Alt+Shift+E with key === "e" releases it
  const releaseKeyE = new window.KeyboardEvent("keydown", {
    key: "e",
    altKey: true,
    shiftKey: true,
    cancelable: true,
  });
  assert.equal(term.customKeyEventHandler(releaseKeyE), false);
  assert.equal(ctrl.state.keyboardCaptured, false);

  // Unmodified Space enables capture while connected
  const spaceEnable = new window.KeyboardEvent("keydown", {
    key: " ",
    code: "Space",
    cancelable: true,
  });
  assert.equal(term.customKeyEventHandler(spaceEnable), false);
  assert.equal(spaceEnable.defaultPrevented, true);
  assert.equal(ctrl.state.keyboardCaptured, true);

  // Blur on term.textarea to an unrelated element releases capture
  term.textarea.dispatchEvent(new window.FocusEvent("blur"));
  assert.equal(ctrl.state.keyboardCaptured, false);
  assert.equal(btnCapture.getAttribute("aria-pressed"), "false");

  // Clicking #terminal-mount enables capture and focuses terminal while connected
  term.focused = false;
  mount.click();
  assert.equal(ctrl.state.keyboardCaptured, true);
  assert.equal(term.focused, true);

  // Blurring directly to #btn-capture-keys does not prevent toggling off
  term.textarea.dispatchEvent(new window.FocusEvent("blur", { relatedTarget: btnCapture }));
  assert.equal(ctrl.state.keyboardCaptured, true);
  btnCapture.click();
  assert.equal(ctrl.state.keyboardCaptured, false);

  // Clicking #btn-capture-keys toggles capture back on
  term.focused = false;
  btnCapture.click();
  assert.equal(ctrl.state.keyboardCaptured, true);
  assert.equal(term.focused, true);

  // Disconnect resets capture to false, disables Capture keys, and restores disconnected badge
  $("disconnect").click();
  await until(() => $("connected-bar").hidden, "disconnected");
  assert.equal(ctrl.state.keyboardCaptured, false);
  assert.equal(btnCapture.disabled, true);
  assert.equal(btnCapture.getAttribute("aria-pressed"), "false");
  assert.equal(mount.classList.contains("is-captured"), false);
  assert.equal(badge.dataset.state, "disconnected");
  assert.equal(badge.classList.contains("is-captured"), false);
});

test("/cli/ enables keyboard capture and focuses terminal after manual Connect, Clear, Send Ctrl+C, and History click", async () => {
  const port = createFakeSerialPort((bytes, p) => {
    if (bytes.length === 1 && bytes[0] === 0x01) {
      setTimeout(() => p.emit(">: "), 5);
      return;
    }
    const str = new TextDecoder().decode(bytes);
    if (str.includes("\r")) {
      setTimeout(() => p.emit("ok\r\n>: "), 5);
    }
  });

  const { window, $, ctrl, fakeDeps } = await openCliPage({
    requestPortFn: async () => port,
    initialHistory: ["uptime"],
  });

  const term = fakeDeps.instances[0];
  const mount = $("terminal-mount");
  const badge = $("cli-capture-badge");
  const btnCapture = $("btn-capture-keys");

  const assertCaptured = (actionLabel) => {
    assert.equal(
      ctrl.state.keyboardCaptured,
      true,
      `${actionLabel}: keyboardCaptured should be true`,
    );
    assert.equal(term.focused, true, `${actionLabel}: terminal should be focused`);
    assert.equal(
      btnCapture.getAttribute("aria-pressed"),
      "true",
      `${actionLabel}: aria-pressed should be true`,
    );
    assert.equal(
      mount.classList.contains("is-captured"),
      true,
      `${actionLabel}: mount should have .is-captured`,
    );
    assert.equal(
      badge.dataset.state,
      "captured",
      `${actionLabel}: badge data-state should be captured`,
    );
    assert.equal(
      badge.classList.contains("is-captured"),
      true,
      `${actionLabel}: badge should have .is-captured`,
    );
    const keyEvt = new window.KeyboardEvent("keydown", { key: "a", cancelable: true });
    assert.equal(
      term.customKeyEventHandler(keyEvt),
      true,
      `${actionLabel}: printable keys must pass through to xterm`,
    );
  };

  // 1. Manual Connect activates capture so typing works immediately
  $("connect").click();
  await until(() => !$("connected-bar").hidden, "manual connect completed");
  assertCaptured("manual Connect");

  // Simulate blur when clicking toolbar buttons
  const blurTerminal = () => {
    term.focused = false;
    term.textarea.dispatchEvent(new window.FocusEvent("blur"));
    assert.equal(ctrl.state.keyboardCaptured, false);
  };

  // 2. Clear activates capture and focuses terminal
  blurTerminal();
  $("btn-clear").click();
  assertCaptured("Clear");

  // 3. Send Ctrl+C activates capture and focuses terminal
  blurTerminal();
  $("btn-ctrl-c").click();
  await until(() => port.writes.some((w) => w.length === 1 && w[0] === 0x03), "Ctrl+C sent");
  assertCaptured("Send Ctrl+C");

  // 4. Selecting a History item activates capture and focuses terminal
  blurTerminal();
  $("btn-history").click();
  const histItem = $("history-list").querySelector(".cli-history-item");
  assert.ok(histItem, "history item rendered");
  histItem.click();
  await until(
    () => port.writes.some((w) => new TextDecoder().decode(w).includes("uptime\r")),
    "history command written",
  );
  assertCaptured("History click");
});

test("/cli/ distinguishes #btn-download label from #download-log and gates availability on session output", async () => {
  const { $, downloads } = await openCliPage({
    initialDump: "sample output\r\n",
  });
  const terminalDownloadBtn = $("btn-download");
  const bugLogDownloadBtn = $("download-log");

  assert.equal(terminalDownloadBtn.textContent.trim(), "Download terminal output");
  assert.equal(bugLogDownloadBtn.textContent.trim(), "Download log");
  assert.notEqual(terminalDownloadBtn.textContent.trim(), bugLogDownloadBtn.textContent.trim());
  assert.equal(
    terminalDownloadBtn.disabled,
    true,
    "#btn-download starts disabled before output arrives or session is restored",
  );

  $("btn-restore-session").click();
  assert.equal(terminalDownloadBtn.disabled, false, "restoring a session enables #btn-download");

  terminalDownloadBtn.click();
  assert.equal(downloads.length, 1);
  assert.equal(downloads[0].filename, "cli-dump.txt");
  assert.equal($("cli-action-status").textContent, "Downloaded cli-dump.txt.");
});

test("/cli/ Clear wipes persisted cli-dump, hides restore button, disables download, preserves history, and prevents pagehide/visibilitychange restore", async () => {
  const port = createFakeSerialPort((bytes, p) => {
    if (bytes.length === 1 && bytes[0] === 0x01) {
      setTimeout(() => p.emit("Welcome to Flipper Zero\r\n>: "), 5);
    }
  });

  const { window, $, ctrl, fakeDeps } = await openCliPage({
    requestPortFn: async () => port,
    initialDump: "stale previous output\r\n",
    initialHistory: ["device_info", "uptime"],
  });

  const term = fakeDeps.instances[0];
  assert.equal($("btn-restore-session").hidden, false);
  assert.equal($("btn-download").disabled, true);
  assert.equal(window.localStorage.getItem("cli-dump"), "stale previous output\r\n");

  // Restore while disconnected transfers focus from #btn-restore-session to an enabled control (#btn-download)
  $("btn-restore-session").focus();
  $("btn-restore-session").click();
  assert.equal($("btn-restore-session").hidden, true);
  assert.equal($("btn-download").disabled, false);
  assert.equal(window.document.activeElement, $("btn-download"));

  // Clicking Clear while disconnected wipes buffer and localStorage["cli-dump"], disables Download,
  // keeps keyboardCaptured false, and preserves command history
  $("btn-clear").click();
  assert.equal(term.buffer.length, 0);
  assert.equal(window.localStorage.getItem("cli-dump"), null);
  assert.equal($("btn-restore-session").hidden, true);
  assert.equal($("btn-download").disabled, true);
  assert.equal(ctrl.state.hasSessionOutput, false);
  assert.equal(ctrl.state.restoredSession, false);
  assert.equal(ctrl.state.pendingRestoreDump, "");
  assert.equal(ctrl.state.keyboardCaptured, false);
  assert.deepEqual(JSON.parse(window.localStorage.getItem("flipware-cli-history")), [
    "device_info",
    "uptime",
  ]);
  assert.equal($("cli-action-status").textContent, "Terminal cleared.");
  await new Promise((r) => setTimeout(r, 70)); // the first announcement waits for the live region to register
  await until(() => $("a11y-announce-polite").textContent === "Terminal cleared.", "announcement");
  assert.equal($("a11y-announce-polite").textContent, "Terminal cleared.");

  // pagehide and visibilitychange after Clear must NOT re-save cleared output
  Object.defineProperty(window.document, "visibilityState", {
    value: "hidden",
    configurable: true,
  });
  window.document.dispatchEvent(new window.Event("visibilitychange"));
  window.dispatchEvent(new window.Event("pagehide"));
  assert.equal(window.localStorage.getItem("cli-dump"), null);

  // Connect -> output arrives -> Download enables -> Clear disables Download -> new output re-enables Download
  $("connect").click();
  await until(() => !$("connected-bar").hidden, "connected after clear");
  await until(() => !$("btn-download").disabled, "download enabled by the welcome output");

  $("btn-clear").click();
  assert.equal($("btn-download").disabled, true);
  assert.equal(ctrl.state.keyboardCaptured, true);

  port.emit("fresh output\r\n>: ");
  await until(() => !$("btn-download").disabled, "download re-enabled on new device output");
  assert.equal($("btn-download").disabled, false);

  // Disconnecting while #btn-capture-keys is focused transfers focus to #connect
  $("btn-capture-keys").focus();
  assert.equal(window.document.activeElement, $("btn-capture-keys"));
  await ctrl.disconnect();
  assert.equal($("btn-capture-keys").disabled, true);
  assert.equal(window.document.activeElement, $("connect"));
});

test("/cli/ CSS defines :focus-within ring, forced-colors fallback, active button, and footer hint styles", () => {
  const css = fs.readFileSync(path.join(publicDir, "style.css"), "utf8");
  assert.match(
    css,
    /\.cli-terminal-mount:focus-within\s*\{[^}]*outline:\s*2px solid var\(--accent\);[^}]*outline-offset:\s*2px;/s,
  );
  assert.match(
    css,
    /@media\s*\(forced-colors:\s*active\)\s*\{[^}]*\.cli-terminal-mount:focus-within\s*\{[^}]*outline:\s*2px solid Highlight;/s,
  );
  assert.match(css, /\.cli-terminal-mount:focus-within:not\(\.is-captured\)\s*\{/);
  assert.match(css, /\.cli-terminal-mount\.is-captured\s*\{/);
  assert.match(css, /\.cli-capture-badge\s*\{/);
  assert.match(css, /\.cli-capture-badge\.is-captured\s*\{/);
  assert.match(css, /\.cli-tool-btn\.is-active/);
  assert.match(css, /\.cli-footer-bar\s*\{[^}]*border-top:\s*1px solid var\(--line\);/s);
  assert.match(css, /\.cli-hint\s*\{/);
  assert.match(css, /\.cli-action-status\s*\{/);
});

// ---- Static site & vendored xterm checks ---------------------------------

test("primary navigation includes /cli/ on /, /update/, /files/, and /asset-packs/", () => {
  const requiredPages = [
    "index.html",
    "update/index.html",
    "files/index.html",
    "asset-packs/index.html",
    "cli/index.html",
  ];
  for (const rel of requiredPages) {
    const html = fs.readFileSync(path.join(publicDir, rel), "utf8");
    const doc = new JSDOM(html, { url: "https://flipware-fw.dev/" + rel }).window.document;
    const navLink = doc.querySelector('header.top nav a[href="/cli/"]');
    assert.ok(navLink, `${rel}: primary nav includes link to /cli/`);
    assert.equal(navLink.textContent.trim(), "CLI", `${rel}: /cli/ nav link text is 'CLI'`);
  }
});

test("/cli/index.html satisfies Flipware accessibility and consent dialog structure", () => {
  const doc = new JSDOM(cliHtml, { url: "https://flipware-fw.dev/cli/" }).window.document;
  const firstEl = doc.body.firstElementChild;
  assert.equal(firstEl.tagName, "A");
  assert.equal(firstEl.className, "skip-link");
  assert.equal(firstEl.getAttribute("href"), "#main");
  assert.equal(doc.querySelector("header.top nav").getAttribute("aria-label"), "Primary");
  assert.equal(
    doc.querySelector('header.top nav a[href="/cli/"]').getAttribute("aria-current"),
    "page",
  );
  assert.equal(doc.querySelector("main").getAttribute("id"), "main");
  assert.equal(doc.querySelector("main").getAttribute("tabindex"), "-1");
  assert.equal(doc.querySelectorAll("h1").length, 1);
  const terminalMount = doc.querySelector("#terminal-mount");
  assert.ok(terminalMount);
  assert.equal(terminalMount.getAttribute("role"), "region");
  assert.equal(terminalMount.getAttribute("aria-label"), "Flipper Zero Serial Terminal");
  assert.ok(doc.querySelector("footer"));
  assert.ok(doc.querySelector("dialog#consent.consent"));
});

test("/cli/ history disclosure uses region role without menu/menuitem and defines high-contrast focus-visible outline", async () => {
  const { window, $ } = await openCliPage({ initialHistory: ["device_info", "uptime"] });

  const historyBtn = $("btn-history");
  const historyMenu = $("history-menu");
  const historyList = $("history-list");
  const historyNote = $("history-disconnected-note");
  assert.equal(historyBtn.getAttribute("aria-expanded"), "false");
  assert.equal(historyBtn.getAttribute("aria-controls"), "history-menu");
  assert.equal(historyBtn.getAttribute("aria-haspopup"), null);
  assert.equal(historyMenu.getAttribute("role"), "region");
  assert.equal(historyMenu.getAttribute("aria-label"), "Recent commands");
  assert.equal(historyList.getAttribute("tabindex"), "0");
  assert.equal(historyList.getAttribute("role"), "region");
  assert.equal(historyList.getAttribute("aria-label"), "Saved commands");
  assert.ok(historyNote, "expected #history-disconnected-note inside #history-menu");
  assert.equal(historyNote.hidden, true);

  historyBtn.click();
  assert.equal(historyBtn.getAttribute("aria-expanded"), "true");
  assert.equal(historyMenu.hidden, false);
  assert.equal(historyNote.hidden, false);
  assert.equal(historyList.getAttribute("aria-describedby"), "history-disconnected-note");

  const items = [...historyList.querySelectorAll(".cli-history-item")];
  assert.equal(items.length, 2);
  for (const item of items) {
    assert.equal(item.tagName, "BUTTON");
    assert.equal(item.getAttribute("role"), null);
    assert.equal(item.disabled, true);
    assert.equal(item.title, "");
  }
  assert.equal(historyMenu.querySelector('[role="menu"], [role="menuitem"]'), null);

  // Focusing #history-list and closing transfers focus safely to #btn-history.
  historyList.focus();
  assert.equal(window.document.activeElement, historyList);
  window.document.body.click();
  assert.equal(historyMenu.hidden, true);
  assert.equal(window.document.activeElement, historyBtn);

  // Focusing #history-list and clearing history hides the disconnect notice and transfers focus to #btn-history.
  historyBtn.click();
  historyList.focus();
  assert.equal(window.document.activeElement, historyList);
  $("btn-history-clear").click();
  assert.equal(historyNote.hidden, true);
  assert.equal(historyList.getAttribute("aria-describedby"), null);
  assert.equal(window.document.activeElement, historyBtn);

  const css = fs.readFileSync(path.join(publicDir, "style.css"), "utf8");
  const focusRule = css.match(/\.cli-history-item:focus-visible\s*\{([^}]*)\}/);
  assert.ok(focusRule, "expected .cli-history-item:focus-visible rule in style.css");
  assert.match(focusRule[1], /outline:\s*2px\s+solid\s+var\(--accent\)/);
  assert.match(focusRule[1], /outline-offset:\s*-2px/);
  assert.doesNotMatch(focusRule[1], /outline:\s*none/);

  const listFocusRule = css.match(/\.cli-history-list:focus-visible\s*\{([^}]*)\}/);
  assert.ok(listFocusRule, "expected .cli-history-list:focus-visible rule in style.css");
  assert.match(listFocusRule[1], /outline:\s*2px\s+solid\s+var\(--accent\)/);
  assert.match(listFocusRule[1], /outline-offset:\s*-2px/);
  assert.doesNotMatch(listFocusRule[1], /outline:\s*none/);
});

test("/cli/ anchors history menu to .cli-toolbar on narrow viewports to prevent reflow clipping", () => {
  const css = fs.readFileSync(path.join(publicDir, "style.css"), "utf8");

  const toolbarRule = css.match(/\.cli-toolbar\s*\{([^}]*)\}/);
  assert.ok(toolbarRule, "expected .cli-toolbar rule in style.css");
  assert.match(toolbarRule[1], /position:\s*relative\b/);

  const mediaBlocks = [
    ...css.matchAll(/@media\s*\(max-width:\s*720px\)\s*\{((?:[^{}]|\{[^}]*\})*)\}/g),
  ];
  const cliMedia = mediaBlocks.find(
    (m) => m[1].includes(".cli-history-wrap") && m[1].includes(".cli-history-menu"),
  );
  assert.ok(
    cliMedia,
    "expected @media (max-width: 720px) block for .cli-history-wrap and .cli-history-menu",
  );

  const wrapRule = cliMedia[1].match(/\.cli-history-wrap\s*\{([^}]*)\}/);
  const menuRule = cliMedia[1].match(/\.cli-history-menu\s*\{([^}]*)\}/);
  assert.ok(wrapRule, "expected .cli-history-wrap rule inside @media (max-width: 720px)");
  assert.ok(menuRule, "expected .cli-history-menu rule inside @media (max-width: 720px)");
  assert.match(wrapRule[1], /position:\s*static\b/);
  assert.match(menuRule[1], /left:\s*12px\b/);
  assert.match(menuRule[1], /right:\s*12px\b/);
  assert.match(menuRule[1], /top:\s*calc\(100%\s*\+\s*6px\)/);
  assert.match(menuRule[1], /min-width:\s*0\b/);
  assert.match(menuRule[1], /max-width:\s*none\b/);
});

test("/cli/ allows .cli-toolbar-heading and .cli-capture-badge to shrink and wrap on narrow viewports", () => {
  const css = fs.readFileSync(path.join(publicDir, "style.css"), "utf8");

  const headingRule = css.match(/\.cli-toolbar-heading\s*\{([^}]*)\}/);
  assert.ok(headingRule, "expected .cli-toolbar-heading rule in style.css");
  assert.match(headingRule[1], /min-width:\s*0\b/);
  assert.match(headingRule[1], /max-width:\s*100%/);

  const badgeRule = css.match(/\.cli-capture-badge\s*\{([^}]*)\}/);
  assert.ok(badgeRule, "expected .cli-capture-badge rule in style.css");
  assert.doesNotMatch(badgeRule[1], /white-space:\s*nowrap\b/);
  assert.match(badgeRule[1], /white-space:\s*normal\b/);
  assert.match(badgeRule[1], /min-width:\s*0\b/);
  assert.match(badgeRule[1], /max-width:\s*100%/);
  assert.match(badgeRule[1], /overflow-wrap:\s*anywhere\b/);
});

test("/cli/ transfers focus on history clear, history close, disconnect, and Ctrl+C disable without stealing unrelated focus", async () => {
  const port = createFakeSerialPort((bytes, p) => {
    if (bytes.length === 1 && bytes[0] === 0x01) {
      setTimeout(() => p.emit(">: "), 5);
    }
  });

  const { window, $, ctrl } = await openCliPage({
    requestPortFn: async () => port,
    initialHistory: ["device_info", "uptime"],
  });

  // 1. Closing history disclosure while a control inside it is focused restores focus to #btn-history.
  $("btn-history").click();
  assert.equal($("history-menu").hidden, false);
  $("btn-history-clear").focus();
  assert.equal(window.document.activeElement, $("btn-history-clear"));
  window.document.body.click();
  assert.equal($("history-menu").hidden, true);
  assert.equal(window.document.activeElement, $("btn-history"));

  // 2. Clearing history while #btn-history-clear is focused transfers focus to #btn-history before disabling.
  $("btn-history").click();
  $("btn-history-clear").focus();
  assert.equal(window.document.activeElement, $("btn-history-clear"));
  $("btn-history-clear").click();
  assert.equal($("btn-history-clear").disabled, true);
  assert.equal(window.document.activeElement, $("btn-history"));

  // 3. Clicking #disconnect while focused transfers focus to #connect.
  $("connect").click();
  await until(() => !$("connected-bar").hidden, "connected for disconnect focus test");
  $("disconnect").focus();
  assert.equal(window.document.activeElement, $("disconnect"));
  $("disconnect").click();
  await until(
    () => $("connected-bar").hidden && !$("connect-bar").hidden,
    "disconnected via button",
  );
  assert.equal(window.document.activeElement, $("connect"));

  // 4. Disconnecting while #btn-ctrl-c is focused transfers focus to #connect.
  $("connect").click();
  await until(() => !$("connected-bar").hidden, "reconnected for ctrl-c focus test");
  $("btn-ctrl-c").focus();
  assert.equal(window.document.activeElement, $("btn-ctrl-c"));
  await ctrl.disconnect();
  assert.equal($("btn-ctrl-c").disabled, true);
  assert.equal(window.document.activeElement, $("connect"));

  // 5. Disconnecting while an unrelated control is focused does not steal focus.
  $("connect").click();
  await until(() => !$("connected-bar").hidden, "reconnected for unrelated focus test");
  $("btn-download").focus();
  assert.equal(window.document.activeElement, $("btn-download"));
  await ctrl.disconnect();
  assert.equal(window.document.activeElement, $("btn-download"));
});

test("vendored xterm browser ESM assets exist and export expected symbols", async () => {
  const vendorDir = path.join(publicDir, "vendor/xterm");
  for (const f of ["xterm.mjs", "addon-fit.mjs", "addon-serialize.mjs", "xterm.css"]) {
    assert.ok(fs.existsSync(path.join(vendorDir, f)), `vendored file exists: ${f}`);
  }
  const xtermMod = await import("../public/vendor/xterm/xterm.mjs");
  const fitMod = await import("../public/vendor/xterm/addon-fit.mjs");
  const serMod = await import("../public/vendor/xterm/addon-serialize.mjs");
  assert.equal(typeof xtermMod.Terminal, "function");
  assert.equal(typeof fitMod.FitAddon, "function");
  assert.equal(typeof serMod.SerializeAddon, "function");
});

// ---- FlipperConnection migration & session persistence tests -------------

test("/cli/ retries port-busy errors during auto-reconnect and connects when port frees up", async () => {
  let openAttempts = 0;
  const flakyPort = createFakeSerialPort((bytes, p) => {
    if (bytes.length === 1 && bytes[0] === 0x01) {
      setTimeout(() => p.emit("Welcome to Flipper Zero\r\n>: "), 5);
    }
  });
  const origOpen = flakyPort.open.bind(flakyPort);
  flakyPort.open = async () => {
    openAttempts++;
    if (openAttempts === 1) throw Object.assign(new Error("Port busy"), { name: "NetworkError" });
    if (openAttempts === 2)
      throw Object.assign(new Error("Port open"), { name: "InvalidStateError" });
    return origOpen();
  };

  const { $, fakeDeps } = await openCliPage({
    knownPorts: [flakyPort],
    retryDelaysMs: [10, 15],
  });

  await until(() => !$("connected-bar").hidden, "auto-connected after port-busy retries");
  assert.equal(openAttempts, 3);
  assert.match($("connect-status").textContent, /Auto-connected via USB/);
  assert.match(fakeDeps.instances[0].buffer.join(""), /Welcome to Flipper Zero/);
});

test("/cli/ honors flipware_manual_disconnect in sessionStorage and clears it on serial connect event", async () => {
  const knownPort = createFakeSerialPort((bytes, p) => {
    if (bytes.length === 1 && bytes[0] === 0x01) {
      setTimeout(() => p.emit(">: "), 5);
    }
  });

  // 1. Auto-connects when flag is unset; clicking Disconnect sets sessionStorage opt-out.
  const first = await openCliPage({ knownPorts: [knownPort] });
  await until(() => !first.$("connected-bar").hidden, "initial auto-connect");
  first.$("disconnect").click();
  await until(() => first.$("connected-bar").hidden, "manual disconnect");
  assert.equal(first.window.sessionStorage.getItem("flipware_manual_disconnect"), "1");

  // 2. Reload with flipware_manual_disconnect=1 skips auto-reconnect.
  let getPortsCalls = 0;
  const secondPort = createFakeSerialPort((bytes, p) => {
    if (bytes.length === 1 && bytes[0] === 0x01) {
      setTimeout(() => p.emit(">: "), 5);
    }
  });
  const second = await openCliPage({
    knownPorts: () => {
      getPortsCalls++;
      return [secondPort];
    },
    manualDisconnect: true,
  });
  await new Promise((r) => setTimeout(r, 30));
  assert.equal(second.$("connected-bar").hidden, true);
  assert.equal(getPortsCalls, 0);

  // 3. Web Serial connect event clears opt-out and reconnects.
  second.nav.serial.dispatch("connect");
  await until(() => !second.$("connected-bar").hidden, "reconnected after serial connect event");
  assert.equal(second.window.sessionStorage.getItem("flipware_manual_disconnect"), null);
});

test("/cli/ tears down on pagehide without setting manual disconnect and saves cli-dump", async () => {
  const port = createFakeSerialPort((bytes, p) => {
    if (bytes.length === 1 && bytes[0] === 0x01) {
      setTimeout(() => p.emit("Welcome to Flipper Zero\r\n>: "), 5);
    }
  });

  const { window, $, ctrl } = await openCliPage({ knownPorts: [port] });
  await until(() => !$("connected-bar").hidden, "connected before pagehide");

  window.dispatchEvent(new window.Event("pagehide"));
  await until(() => port.closed && !ctrl.state.session, "port closed on pagehide");

  assert.equal(window.sessionStorage.getItem("flipware_manual_disconnect"), null);
  assert.match(window.localStorage.getItem("cli-dump") || "", /Welcome to Flipper Zero/);
});

test("/cli/ uses describePortOpenError() on manual connect open failures", async () => {
  const deniedPort = createFakeSerialPort();
  deniedPort.open = async () => {
    throw Object.assign(new Error("Permission denied"), { name: "SecurityError" });
  };

  const { $ } = await openCliPage({ requestPortFn: async () => deniedPort });
  $("connect").click();
  await until(() => $("connect-status").classList.contains("bad"), "bad status shown");
  assert.match($("connect-status").textContent, /blocked access|USB permissions/i);
});

test("/cli/ displays cached device name and updates #cli-device-name from hardware_name output", async () => {
  const port = createFakeSerialPort((bytes, p) => {
    if (bytes.length === 1 && bytes[0] === 0x01) {
      setTimeout(() => p.emit(">: "), 5);
      return;
    }
    const str = new TextDecoder().decode(bytes);
    if (str.includes("\r")) {
      // Split hardware_name line across two chunks with ANSI coloring
      setTimeout(() => p.emit("\r\n\x1b[32mhardware_name\x1b[0m        : "), 5);
      setTimeout(() => p.emit("Mochi\r\n>: "), 12);
    }
  });

  const { window, $, fakeDeps } = await openCliPage({
    knownPorts: [port],
    cachedDeviceName: "Flippy",
  });
  await until(() => !$("connected-bar").hidden, "connected with cached name");
  assert.equal($("cli-device-name").textContent, "Flippy");

  fakeDeps.instances[0].simulateInput("device_info\r");
  await until(
    () => $("cli-device-name").textContent === "Mochi",
    "device name updated from output",
  );
  assert.equal(window.sessionStorage.getItem("flipware_device_name"), "Mochi");
});

test("/cli/ persists cli-fontSize in localStorage and clamps out-of-range values", async () => {
  const { window, $, fakeDeps } = await openCliPage({ initialFontSize: 99 });
  const term = fakeDeps.instances[0];
  assert.equal(term.options.fontSize, 24, "clamped to MAX_FONT_SIZE");
  assert.equal($("btn-font-inc").disabled, true);

  $("btn-font-dec").click();
  assert.equal(term.options.fontSize, 23);
  assert.equal(window.localStorage.getItem("cli-fontSize"), "23");

  const low = await openCliPage({ initialFontSize: 2 });
  assert.equal(low.fakeDeps.instances[0].options.fontSize, 10, "clamped to MIN_FONT_SIZE");
  assert.equal(low.$("btn-font-dec").disabled, true);
});

test("/cli/ restores previous session from cli-dump, announces politely, preserves it across auto-connect, and caps tail at 256 KB", async () => {
  // Delay auto-connect so user clicks Restore previous session before connection finishes.
  let openAttempts = 0;
  const delayedPort = createFakeSerialPort((bytes, p) => {
    if (bytes.length === 1 && bytes[0] === 0x01) {
      setTimeout(() => p.emit("Welcome back\r\n>: "), 5);
    }
  });
  const origOpen = delayedPort.open.bind(delayedPort);
  delayedPort.open = async () => {
    openAttempts++;
    if (openAttempts === 1) throw Object.assign(new Error("Port busy"), { name: "NetworkError" });
    return origOpen();
  };

  const { window, $, fakeDeps, mod } = await openCliPage({
    knownPorts: [delayedPort],
    initialDump: "previous-line-1\r\n>: uptime\r\n",
    retryDelaysMs: [40],
  });

  const term = fakeDeps.instances[0];
  const restoreBtn = $("btn-restore-session");
  assert.equal(
    restoreBtn.hidden,
    false,
    "Restore previous session button visible when cli-dump is non-empty",
  );

  restoreBtn.focus();
  restoreBtn.click();
  assert.equal(restoreBtn.hidden, true, "Restore button hides after click");
  assert.match(term.buffer.join(""), /previous-line-1/);
  await until(
    () => /restored/i.test($("a11y-announce-polite")?.textContent || ""),
    "session restored announced",
  );

  // Wait for auto-connect to complete — restored scrollback must still be present!
  await until(() => !$("connected-bar").hidden, "auto-connected after restore");
  const fullBuffer = term.buffer.join("");
  assert.match(fullBuffer, /previous-line-1/, "restored scrollback preserved across auto-connect");
  assert.match(fullBuffer, /Welcome back/, "new session output appended after restored scrollback");

  // Tail-capping helper keeps trailing 256 KB and storage quota errors do not throw
  const huge = "A".repeat(300 * 1024) + "TAIL_MARKER";
  const capped = mod.capDumpTail(huge);
  assert.ok(new TextEncoder().encode(capped).byteLength <= mod.MAX_DUMP_BYTES);
  assert.ok(capped.endsWith("TAIL_MARKER"));

  const quotaStorage = {
    getItem() {
      throw new Error("SecurityError");
    },
    setItem() {
      throw Object.assign(new Error("Quota exceeded"), { name: "QuotaExceededError" });
    },
    removeItem() {
      throw new Error("SecurityError");
    },
  };
  assert.doesNotThrow(() => mod.saveSessionDump("hello", quotaStorage));
  assert.equal(mod.loadSessionDump(quotaStorage), "");
  assert.doesNotThrow(() => mod.saveFontSize(16, quotaStorage));
  assert.equal(mod.loadFontSize(quotaStorage), mod.DEFAULT_FONT_SIZE);
});

test("/cli/ transfers focus between #btn-font-dec and #btn-font-inc at font limits and announces politely", async () => {
  // Start one step above MIN_FONT_SIZE (11 -> 10)
  const { window, $ } = await openCliPage({ initialFontSize: 11 });
  const decBtn = $("btn-font-dec");
  const incBtn = $("btn-font-inc");
  const clearBtn = $("btn-clear");

  decBtn.focus();
  assert.equal(window.document.activeElement, decBtn);

  decBtn.click();
  assert.equal(decBtn.disabled, true, "#btn-font-dec disabled at MIN_FONT_SIZE");
  assert.equal(incBtn.disabled, false, "#btn-font-inc remains enabled");
  assert.equal(
    window.document.activeElement,
    incBtn,
    "hitting MIN_FONT_SIZE while focused on #btn-font-dec transfers focus to #btn-font-inc",
  );
  await until(
    () => /10 pixels.*minimum/i.test($("a11y-announce-polite")?.textContent || ""),
    "minimum font size announced",
  );

  // Start one step below MAX_FONT_SIZE (23 -> 24)
  const high = await openCliPage({ initialFontSize: 23 });
  const highDec = high.$("btn-font-dec");
  const highInc = high.$("btn-font-inc");

  highInc.focus();
  assert.equal(high.window.document.activeElement, highInc);

  highInc.click();
  assert.equal(highInc.disabled, true, "#btn-font-inc disabled at MAX_FONT_SIZE");
  assert.equal(highDec.disabled, false, "#btn-font-dec remains enabled");
  assert.equal(
    high.window.document.activeElement,
    highDec,
    "hitting MAX_FONT_SIZE while focused on #btn-font-inc transfers focus to #btn-font-dec",
  );
  await until(
    () => /24 pixels.*maximum/i.test(high.$("a11y-announce-polite")?.textContent || ""),
    "maximum font size announced",
  );

  // External focus is not stolen when font button hits a boundary
  const other = await openCliPage({ initialFontSize: 11 });
  const otherClear = other.$("btn-clear");
  otherClear.focus();
  other.$("btn-font-dec").click();
  assert.equal(other.$("btn-font-dec").disabled, true);
  assert.equal(
    other.window.document.activeElement,
    otherClear,
    "disabling #btn-font-dec must not steal focus from unrelated toolbar controls",
  );
  assert.notEqual(clearBtn, null);
});

test("/cli/ announces history clear, terminal clear, and log download outcomes via polite live region and inline status", async () => {
  const port = createFakeSerialPort((bytes, p) => {
    if (bytes.length === 1 && bytes[0] === 0x01) {
      setTimeout(() => p.emit("   \r\n>: "), 5);
    }
  });
  const { $, fakeDeps, downloads } = await openCliPage({
    requestPortFn: async () => port,
    initialHistory: ["device_info", "uptime"],
    initialDump: "hardware_model : Flipper Zero\r\n",
  });
  // Allow tryAutoConnect() microtasks to settle so the welcome banner is not written mid-test.
  await new Promise((r) => setTimeout(r, 10));

  const term = fakeDeps.instances[0];
  const polite = () => $("a11y-announce-polite");
  const actionStatus = () => $("cli-action-status");

  // 1. Clear command history
  $("btn-history").click();
  $("btn-history-clear").click();
  await new Promise((r) => setTimeout(r, 70)); // the first announcement waits for the live region to register
  await until(() => polite().textContent === "Command history cleared.", "announcement");
  assert.equal(polite().textContent, "Command history cleared.");

  // 2. Restore session to enable Download, export non-empty transcript, and verify repeat re-announce
  assert.equal($("btn-download").disabled, true);
  $("btn-restore-session").click();
  assert.equal($("btn-download").disabled, false);

  $("btn-download").click();
  assert.equal(downloads.length, 1);
  assert.equal(downloads[0].filename, "cli-dump.txt");
  await until(() => polite().textContent === "Downloaded cli-dump.txt.", "announcement");
  assert.equal(polite().textContent, "Downloaded cli-dump.txt.");
  assert.equal(actionStatus().textContent, "Downloaded cli-dump.txt.");

  $("btn-download").click();
  assert.equal(downloads.length, 2);
  assert.equal(
    polite().textContent,
    "",
    "repeat click clears live region before microtask re-insert",
  );
  await Promise.resolve();
  await until(() => polite().textContent === "Downloaded cli-dump.txt.", "announcement");
  assert.equal(polite().textContent, "Downloaded cli-dump.txt.");
  assert.equal(actionStatus().textContent, "Downloaded cli-dump.txt.");

  // 3. Clear terminal disables Download and updates both live region and visible inline status
  $("btn-clear").click();
  assert.equal(term.buffer.length, 0);
  assert.equal($("btn-download").disabled, true);
  await until(() => polite().textContent === "Terminal cleared.", "announcement");
  assert.equal(polite().textContent, "Terminal cleared.");
  assert.equal(actionStatus().textContent, "Terminal cleared.");

  $("btn-clear").click();
  assert.equal(
    polite().textContent,
    "",
    "repeat clear resets live region before microtask re-insert",
  );
  await Promise.resolve();
  await until(() => polite().textContent === "Terminal cleared.", "announcement");
  assert.equal(polite().textContent, "Terminal cleared.");
  assert.equal(actionStatus().textContent, "Terminal cleared.");

  // 4. Whitespace-only session output skips file creation and reports empty state in both regions
  $("connect").click();
  await until(() => !$("connected-bar").hidden, "connected for whitespace download test");
  term.clear();
  port.emit("   \r\n\t  ");
  await until(() => term.buffer.join("").includes("\t"), "whitespace chunk received");
  assert.equal($("btn-download").disabled, false);

  $("btn-download").click();
  assert.equal(downloads.length, 2, "whitespace-only transcript must not trigger a download");
  await until(() => polite().textContent === "No terminal output to download.", "announcement");
  assert.equal(polite().textContent, "No terminal output to download.");
  assert.equal(actionStatus().textContent, "No terminal output to download.");

  $("btn-download").click();
  assert.equal(downloads.length, 2, "repeat whitespace-only download still skips file creation");
  assert.equal(
    polite().textContent,
    "",
    "whitespace-only download resets live region before microtask re-insert",
  );
  await Promise.resolve();
  await until(() => polite().textContent === "No terminal output to download.", "announcement");
  assert.equal(polite().textContent, "No terminal output to download.");
  assert.equal(actionStatus().textContent, "No terminal output to download.");
});

test("/cli/ defers history DOM rendering while hidden and updates open menu immediately on connection change", async () => {
  const port = createFakeSerialPort((bytes, p) => {
    if (bytes.length === 1 && bytes[0] === 0x01) {
      setTimeout(() => p.emit(">: "), 5);
      return;
    }
    const str = new TextDecoder().decode(bytes);
    if (str.includes("\r")) {
      setTimeout(() => p.emit("ok\r\n>: "), 5);
    }
  });

  const { $, ctrl, fakeDeps } = await openCliPage({
    requestPortFn: async () => port,
    initialHistory: ["uptime", "free"],
  });

  const term = fakeDeps.instances[0];
  const historyList = $("history-list");

  // Initial load keeps #history-menu hidden and skips creating history buttons.
  assert.equal($("history-menu").hidden, true);
  assert.equal(ctrl.state.historyDirty, true);
  assert.equal(historyList.querySelectorAll(".cli-history-item").length, 0);

  // Connecting, recording commands, and changing font size while hidden still skip DOM rebuilds.
  $("connect").click();
  await until(() => !$("connected-bar").hidden, "connected while history hidden");
  term.simulateInput("device_info\r");
  await until(() => term.buffer.join("").includes("ok"), "command output received");
  $("btn-font-inc").click();
  assert.equal(ctrl.state.historyDirty, true);
  assert.equal(historyList.querySelectorAll(".cli-history-item").length, 0);

  // Opening #btn-history renders all items once and clears historyDirty.
  $("btn-history").click();
  assert.equal($("history-menu").hidden, false);
  assert.equal($("btn-history").getAttribute("aria-expanded"), "true");
  assert.equal(ctrl.state.historyDirty, false);
  const renderedItems = [...historyList.querySelectorAll(".cli-history-item")];
  assert.deepEqual(
    renderedItems.map((el) => el.textContent),
    ["device_info", "uptime", "free"],
  );
  for (const item of renderedItems) {
    assert.equal(item.disabled, false);
    assert.equal(item.title, "");
  }
  assert.equal($("history-disconnected-note").hidden, true);
  assert.equal(historyList.getAttribute("aria-describedby"), null);

  // Closing and reopening without history or connection changes reuses existing DOM nodes.
  const firstNode = renderedItems[0];
  $("btn-history").click();
  assert.equal($("history-menu").hidden, true);
  $("btn-history").click();
  assert.equal($("history-menu").hidden, false);
  assert.equal(historyList.querySelector(".cli-history-item"), firstNode);

  // Disconnecting while #history-menu is open disables items, reveals the notice, and transfers focus from #history-list.
  historyList.focus();
  assert.equal(document.activeElement, historyList);
  await ctrl.disconnect({ manual: true });
  const disconnectedItems = [...historyList.querySelectorAll(".cli-history-item")];
  assert.equal(disconnectedItems.length, 3);
  for (const item of disconnectedItems) {
    assert.equal(item.disabled, true);
    assert.equal(item.title, "");
  }
  assert.equal($("history-disconnected-note").hidden, false);
  assert.equal(historyList.getAttribute("aria-describedby"), "history-disconnected-note");
  assert.equal(document.activeElement, $("btn-history"));

  // Clearing history while open renders the empty state, hides the disconnect notice, and transfers focus to #btn-history.
  $("btn-history-clear").focus();
  $("btn-history-clear").click();
  assert.equal($("btn-history-clear").disabled, true);
  assert.equal($("history-disconnected-note").hidden, true);
  assert.equal(historyList.getAttribute("aria-describedby"), null);
  assert.equal(historyList.querySelector(".cli-history-empty")?.textContent, "No commands yet.");
  assert.equal(document.activeElement, $("btn-history"));
});

test("capDumpTail handles ASCII, multi-byte UTF-8, surrogate pairs, lone surrogates, and maxBytes <= 0 without TextEncoder passes", async () => {
  const dom = new JSDOM(cliHtml, { url: "https://flipware-fw.dev/cli/" });
  dom.window.__FLIPWARE_CLI_NO_AUTO_INIT__ = true;
  Object.assign(globalThis, { window: dom.window, document: dom.window.document });
  const { capDumpTail, MAX_DUMP_BYTES } = await import(
    `../public/js/cli-page.js?cap=${Math.random()}`
  );

  const encoder = new TextEncoder();
  const origEncode = TextEncoder.prototype.encode;
  let encodeCalls = 0;
  TextEncoder.prototype.encode = function (...args) {
    encodeCalls++;
    return origEncode.apply(this, args);
  };

  try {
    // Empty and non-positive maxBytes return "".
    assert.equal(capDumpTail("", 10), "");
    assert.equal(capDumpTail("hello", 0), "");
    assert.equal(capDumpTail("hello", -5), "");
    assert.equal(capDumpTail("hello", Number.NaN), "");

    // ASCII exact boundary.
    assert.equal(capDumpTail("abcdef", 4), "cdef");
    assert.equal(capDumpTail("abc", 10), "abc");

    // 2-byte UTF-8 ("é" = 2 bytes).
    assert.equal(capDumpTail("aéé", 4), "éé");
    assert.equal(capDumpTail("aéé", 3), "é");

    // 3-byte box-drawing text at 256 KiB.
    const boxDrawing = "─".repeat(100000);
    const cappedBox = capDumpTail(boxDrawing, MAX_DUMP_BYTES);
    assert.equal(cappedBox.length, Math.floor(MAX_DUMP_BYTES / 3));

    // 4-byte emoji surrogate pairs ("😀" = \ud83d\ude00) are atomic and never split.
    assert.equal(capDumpTail("a😀b", 4), "b");
    assert.equal(capDumpTail("a😀b", 5), "😀b");
    assert.equal(capDumpTail("a😀b", 6), "a😀b");
    assert.equal(capDumpTail("😀🚀", 4), "🚀");
    assert.equal(capDumpTail("😀🚀", 7), "🚀");
    assert.equal(capDumpTail("😀🚀", 8), "😀🚀");

    // Lone surrogates count as 3-byte U+FFFD matching TextEncoder, and leading low surrogate is guarded.
    const loneHigh = capDumpTail("x\ud800y", 4);
    assert.equal(loneHigh, "\ud800y");
    const loneLowMiddle = capDumpTail("x\udc00y", 5);
    assert.equal(loneLowMiddle, "x\udc00y");
    const leadingLoneLow = capDumpTail("\udc00abc", 10);
    assert.equal(leadingLoneLow, "abc");

    // Zero TextEncoder.encode() calls during all capDumpTail() executions above.
    assert.equal(encodeCalls, 0);
  } finally {
    TextEncoder.prototype.encode = origEncode;
  }

  // Verify exact UTF-8 byte lengths with TextEncoder.
  assert.equal(encoder.encode(capDumpTail("─".repeat(100000), MAX_DUMP_BYTES)).byteLength, 262143);
  assert.equal(encoder.encode(capDumpTail("x\ud800y", 4)).byteLength, 4);
  assert.equal(encoder.encode(capDumpTail("x\udc00y", 5)).byteLength, 5);
  assert.equal(encoder.encode(capDumpTail("a😀b", 5)).byteLength, 5);
});

test("/cli/ skips redundant serialize() on repeated visibilitychange/pagehide when scrollback is clean and retries after serialize() errors", async () => {
  const port = createFakeSerialPort((bytes, p) => {
    if (bytes.length === 1 && bytes[0] === 0x01) {
      setTimeout(() => p.emit("initial output\r\n>: "), 5);
    }
  });

  const { window, $, ctrl } = await openCliPage({
    requestPortFn: async () => port,
  });

  let serializeCalls = 0;
  let shouldThrow = false;
  const origSerialize = ctrl.state.serializeAddon.serialize.bind(ctrl.state.serializeAddon);
  ctrl.state.serializeAddon.serialize = (...args) => {
    serializeCalls++;
    if (shouldThrow) throw new Error("Simulated serialize failure");
    return origSerialize(...args);
  };

  Object.defineProperty(window.document, "visibilityState", {
    value: "hidden",
    configurable: true,
  });

  $("connect").click();
  await until(() => !$("connected-bar").hidden, "connected for scrollback dirty test");
  await until(() => ctrl.state.hasSessionOutput, "initial output received");
  assert.equal(ctrl.state.scrollbackDirty, true);

  // First visibilitychange persists and clears scrollbackDirty.
  window.document.dispatchEvent(new window.Event("visibilitychange"));
  assert.equal(serializeCalls, 1);
  assert.equal(ctrl.state.scrollbackDirty, false);
  assert.match(window.localStorage.getItem("cli-dump") || "", /initial output/);

  // Repeated visibilitychange events while clean skip serialize().
  window.document.dispatchEvent(new window.Event("visibilitychange"));
  window.document.dispatchEvent(new window.Event("visibilitychange"));
  assert.equal(serializeCalls, 1);

  // New device output marks scrollbackDirty true again; a serialize() error keeps it dirty for retry.
  port.emit("second line\r\n");
  await until(() => ctrl.state.scrollbackDirty, "scrollback marked dirty on new data");
  shouldThrow = true;
  window.document.dispatchEvent(new window.Event("visibilitychange"));
  assert.equal(serializeCalls, 2);
  assert.equal(ctrl.state.scrollbackDirty, true);

  // Next visibilitychange retries and succeeds, clearing scrollbackDirty.
  shouldThrow = false;
  window.document.dispatchEvent(new window.Event("visibilitychange"));
  assert.equal(serializeCalls, 3);
  assert.equal(ctrl.state.scrollbackDirty, false);
  assert.match(window.localStorage.getItem("cli-dump") || "", /second line/);

  // pagehide after clean persist does not trigger another serialize().
  window.dispatchEvent(new window.Event("pagehide"));
  await until(() => port.closed && !ctrl.state.session, "disconnected on pagehide");
  assert.equal(serializeCalls, 3);
});

test("/cli/ #connect and #disconnect stay focusable with aria-disabled and aria-busy across reconnecting, cancel, connecting, error, and disconnect teardown", async () => {
  let requestPortCalls = 0;
  let reconnectOpenRelease = null;
  let connectOpenRelease = null;
  let closeRelease = null;
  let closeCalls = 0;
  let connectMode = "cancel";

  const reconnectPort = createFakeSerialPort();
  reconnectPort.open = async () => {
    await new Promise((resolve) => {
      reconnectOpenRelease = resolve;
    });
    throw Object.assign(new Error("Port busy"), { name: "NetworkError" });
  };

  function makeManualPort() {
    const base = createFakeSerialPort((bytes, p) => {
      if (bytes.length === 1 && bytes[0] === 0x01) {
        setTimeout(() => p.emit("Flipper Zero\r\n>: "), 5);
      }
    });
    const origOpen = base.open.bind(base);
    const origClose = base.close.bind(base);
    base.open = async (...args) => {
      if (connectMode === "open-error") {
        await new Promise((resolve) => {
          connectOpenRelease = resolve;
        });
        throw Object.assign(new Error("Port busy"), { name: "NetworkError" });
      }
      return origOpen(...args);
    };
    base.close = async (...args) => {
      closeCalls++;
      if (connectMode === "defer-close") {
        await new Promise((resolve) => {
          closeRelease = resolve;
        });
      }
      return origClose(...args);
    };
    return base;
  }

  const { window, $ } = await openCliPage({
    knownPorts: () => [reconnectPort],
    retryDelaysMs: [],
    requestPortFn: async () => {
      requestPortCalls++;
      if (connectMode === "cancel") {
        throw Object.assign(new Error("User cancelled"), { name: "NotFoundError" });
      }
      return makeManualPort();
    },
  });
  const doc = window.document;
  const connectBtn = $("connect");
  const disconnectBtn = $("disconnect");

  // 1. During auto-reconnect (reconnecting): #connect is focusable with aria-disabled + aria-busy and ignores clicks.
  await until(() => connectBtn.getAttribute("aria-busy") === "true", "reconnecting busy state");
  connectBtn.focus();
  assert.equal(doc.activeElement, connectBtn);
  assert.equal(connectBtn.disabled, false);
  assert.equal(connectBtn.getAttribute("aria-disabled"), "true");
  assert.equal(connectBtn.getAttribute("aria-busy"), "true");
  assert.equal($("connect-status").textContent, "Reconnecting to Flipper…");

  connectBtn.click();
  assert.equal(requestPortCalls, 0, "re-entrant click during reconnecting must be ignored");

  reconnectOpenRelease();
  await until(() => connectBtn.getAttribute("aria-busy") === null, "reconnecting finished");
  assert.equal(doc.activeElement, connectBtn);
  assert.equal(connectBtn.disabled, false);
  assert.equal(connectBtn.getAttribute("aria-disabled"), null);
  assert.equal(connectBtn.getAttribute("aria-busy"), null);

  // 2. Canceling the Web Serial picker leaves focus on #connect.
  connectMode = "cancel";
  connectBtn.focus();
  connectBtn.click();
  await until(() => requestPortCalls === 1, "picker cancel requested");
  await new Promise((r) => setTimeout(r, 20));
  assert.equal(doc.activeElement, connectBtn, "canceling picker must leave focus on #connect");
  assert.equal(connectBtn.disabled, false);
  assert.equal(connectBtn.getAttribute("aria-disabled"), null);
  assert.equal(connectBtn.getAttribute("aria-busy"), null);

  // 3. During manual connecting: #connect keeps focus, exposes aria-disabled + aria-busy, ignores duplicate clicks, and preserves focus on error.
  connectMode = "open-error";
  connectBtn.focus();
  connectBtn.click();
  await until(() => connectBtn.getAttribute("aria-busy") === "true", "connecting busy state");
  assert.equal(
    doc.activeElement,
    connectBtn,
    "focus must not drop to document.body while connecting",
  );
  assert.equal(connectBtn.disabled, false);
  assert.equal(connectBtn.getAttribute("aria-disabled"), "true");
  assert.equal(connectBtn.getAttribute("aria-busy"), "true");
  assert.equal($("connect-status").textContent, "Connecting…");

  connectBtn.click();
  assert.equal(requestPortCalls, 2, "re-entrant click during connecting must be ignored");

  connectOpenRelease();
  await until(() => connectBtn.getAttribute("aria-busy") === null, "connecting error settled");
  assert.equal(doc.activeElement, connectBtn, "focus stays on #connect after connect failure");
  assert.equal(connectBtn.disabled, false);
  assert.equal(connectBtn.getAttribute("aria-disabled"), null);
  assert.equal(connectBtn.getAttribute("aria-busy"), null);
  assert.match($("connect-status").textContent, /busy or disconnected/i);

  // 4. Connect, then disconnect teardown keeps focus off document.body with aria-disabled + aria-busy, ignores duplicate clicks, and moves focus to #connect.
  connectMode = "defer-close";
  connectBtn.focus();
  connectBtn.click();
  await until(() => !$("connected-bar").hidden, "connected");

  disconnectBtn.focus();
  assert.equal(doc.activeElement, disconnectBtn);
  disconnectBtn.click();
  await until(() => disconnectBtn.getAttribute("aria-busy") === "true", "disconnect busy state");
  assert.equal(
    doc.activeElement,
    disconnectBtn,
    "focus must stay on #disconnect (not document.body) during teardown",
  );
  assert.equal(disconnectBtn.disabled, false);
  assert.equal(disconnectBtn.getAttribute("aria-disabled"), "true");
  assert.equal(disconnectBtn.getAttribute("aria-busy"), "true");

  disconnectBtn.click();
  await new Promise((r) => setTimeout(r, 10));
  assert.equal(closeCalls, 1, "re-entrant click during disconnect teardown must be ignored");

  closeRelease();
  await until(() => $("connected-bar").hidden && !$("connect-bar").hidden, "disconnected");
  assert.equal(
    doc.activeElement,
    connectBtn,
    "focus transfers cleanly to #connect after disconnect",
  );
  assert.equal(connectBtn.disabled, false);
  assert.equal(connectBtn.getAttribute("aria-disabled"), null);
  assert.equal(connectBtn.getAttribute("aria-busy"), null);
  assert.equal(disconnectBtn.getAttribute("aria-disabled"), null);
  assert.equal(disconnectBtn.getAttribute("aria-busy"), null);
});
