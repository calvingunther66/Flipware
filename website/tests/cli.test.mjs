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
      const bytes = typeof data === "string" ? new TextEncoder().encode(data) : new Uint8Array(data);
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

  const ansi = "\x1b[32m>:\x1b[0m device_info\r\n\x1b[1;34mhardware_model\x1b[0m : Flipper Zero\r\n";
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

async function openCliPage({ serial = true, knownPorts = [], requestPortFn = null, initialHistory = null } = {}) {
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

  Object.defineProperty(window, "isSecureContext", { value: true });
  const nav = serial
    ? {
        serial: {
          requestPort: requestPortFn || (async () => createFakeSerialPort()),
          getPorts: async () => knownPorts,
          addEventListener() {},
        },
      }
    : {};

  window.__FLIPWARE_CLI_NO_AUTO_INIT__ = true;
  window.gtag = () => {};

  Object.assign(globalThis, {
    window,
    document: window.document,
    HTMLElement: window.HTMLElement,
    URL: window.URL,
    localStorage: window.localStorage,
  });
  Object.defineProperty(globalThis, "navigator", { value: nav, configurable: true });

  const mod = await import(`../public/js/cli-page.js?page=${Math.random()}`);
  const ctrl = mod.initCliPage({
    Terminal: fakeDeps.FakeTerminal,
    FitAddon: fakeDeps.FakeFitAddon,
    SerializeAddon: fakeDeps.FakeSerializeAddon,
  });

  const $ = (id) => window.document.getElementById(id);
  return { window, $, ctrl, fakeDeps, downloads };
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
});

test("/cli/ keeps Tab/Shift+Tab/Escape unblocked before capture, toggles capture via Enter/Space/click/button, releases on Alt+Shift+E/blur/disconnect, and announces changes", async () => {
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
  const hint = $("cli-input-hint");

  // Initial ARIA attributes and hint copy
  assert.equal(typeof term.customKeyEventHandler, "function");
  assert.equal(btnCapture.getAttribute("aria-pressed"), "false");
  assert.equal(btnCapture.classList.contains("is-active"), false);
  assert.equal(mount.getAttribute("aria-describedby"), "cli-input-hint");
  assert.equal(term.textarea.getAttribute("aria-describedby"), "cli-input-hint");
  assert.equal(mount.classList.contains("is-captured"), false);
  assert.match(hint.textContent, /Alt\+Shift\+E/);
  assert.equal(ctrl.state.keyboardCaptured, false);

  // Before capture: Tab, Shift+Tab, Escape return false so browser focus moves freely
  const tabEvt = new window.KeyboardEvent("keydown", { key: "Tab", cancelable: true });
  assert.equal(term.customKeyEventHandler(tabEvt), false);
  assert.equal(tabEvt.defaultPrevented, false);

  const shiftTabEvt = new window.KeyboardEvent("keydown", { key: "Tab", shiftKey: true, cancelable: true });
  assert.equal(term.customKeyEventHandler(shiftTabEvt), false);
  assert.equal(shiftTabEvt.defaultPrevented, false);

  const escEvt = new window.KeyboardEvent("keydown", { key: "Escape", cancelable: true });
  assert.equal(term.customKeyEventHandler(escEvt), false);
  assert.equal(escEvt.defaultPrevented, false);

  // Non-keydown events (keyup) never toggle capture
  const enterKeyup = new window.KeyboardEvent("keyup", { key: "Enter", cancelable: true });
  assert.equal(term.customKeyEventHandler(enterKeyup), false);
  assert.equal(ctrl.state.keyboardCaptured, false);

  // Unmodified Enter activates capture and announces politely
  const enterEnable = new window.KeyboardEvent("keydown", { key: "Enter", cancelable: true });
  assert.equal(term.customKeyEventHandler(enterEnable), false);
  assert.equal(enterEnable.defaultPrevented, true);
  assert.equal(ctrl.state.keyboardCaptured, true);
  assert.equal(btnCapture.getAttribute("aria-pressed"), "true");
  assert.equal(btnCapture.classList.contains("is-active"), true);
  assert.equal(mount.classList.contains("is-captured"), true);
  assert.match(hint.textContent, /Keyboard captured/i);
  assert.match($("a11y-announce-polite").textContent, /Keyboard captured/i);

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
  assert.match($("a11y-announce-polite").textContent, /Keyboard not captured/i);

  // Subsequent keyup of Alt+Shift+E does not re-toggle
  const releaseKeyup = new window.KeyboardEvent("keyup", {
    key: "E",
    code: "KeyE",
    altKey: true,
    shiftKey: true,
  });
  assert.equal(term.customKeyEventHandler(releaseKeyup), false);
  assert.equal(ctrl.state.keyboardCaptured, false);

  // Unmodified Space enables capture, and Alt+Shift+E with key === "e" releases it
  const spaceEnable = new window.KeyboardEvent("keydown", { key: " ", code: "Space", cancelable: true });
  assert.equal(term.customKeyEventHandler(spaceEnable), false);
  assert.equal(spaceEnable.defaultPrevented, true);
  assert.equal(ctrl.state.keyboardCaptured, true);

  const releaseKeyE = new window.KeyboardEvent("keydown", {
    key: "e",
    altKey: true,
    shiftKey: true,
    cancelable: true,
  });
  assert.equal(term.customKeyEventHandler(releaseKeyE), false);
  assert.equal(ctrl.state.keyboardCaptured, false);

  // Clicking #terminal-mount enables capture and focuses terminal
  term.focused = false;
  mount.click();
  assert.equal(ctrl.state.keyboardCaptured, true);
  assert.equal(term.focused, true);

  // Blur on term.textarea to an unrelated element releases capture
  term.textarea.dispatchEvent(new window.FocusEvent("blur"));
  assert.equal(ctrl.state.keyboardCaptured, false);
  assert.equal(btnCapture.getAttribute("aria-pressed"), "false");

  // Clicking #btn-capture-keys toggles capture on, and blurring directly to #btn-capture-keys does not prevent toggling off
  term.focused = false;
  btnCapture.click();
  assert.equal(ctrl.state.keyboardCaptured, true);
  assert.equal(term.focused, true);
  term.textarea.dispatchEvent(new window.FocusEvent("blur", { relatedTarget: btnCapture }));
  assert.equal(ctrl.state.keyboardCaptured, true);
  btnCapture.click();
  assert.equal(ctrl.state.keyboardCaptured, false);

  // Connect, enable capture, then disconnect: capture resets to false
  $("connect").click();
  await until(() => !$("connected-bar").hidden, "connected");
  btnCapture.click();
  assert.equal(ctrl.state.keyboardCaptured, true);
  $("disconnect").click();
  await until(() => $("connected-bar").hidden, "disconnected");
  assert.equal(ctrl.state.keyboardCaptured, false);
  assert.equal(btnCapture.getAttribute("aria-pressed"), "false");
  assert.equal(mount.classList.contains("is-captured"), false);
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
  assert.match(css, /\.cli-terminal-mount\.is-captured\s*\{/);
  assert.match(css, /\.cli-tool-btn\.is-active/);
  assert.match(css, /\.cli-footer-bar\s*\{[^}]*border-top:\s*1px solid var\(--line\);/s);
  assert.match(css, /\.cli-hint\s*\{/);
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
  assert.equal(doc.querySelector('header.top nav a[href="/cli/"]').getAttribute("aria-current"), "page");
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
  const { $ } = await openCliPage({ initialHistory: ["device_info", "uptime"] });

  const historyBtn = $("btn-history");
  const historyMenu = $("history-menu");
  assert.equal(historyBtn.getAttribute("aria-expanded"), "false");
  assert.equal(historyBtn.getAttribute("aria-controls"), "history-menu");
  assert.equal(historyBtn.getAttribute("aria-haspopup"), null);
  assert.equal(historyMenu.getAttribute("role"), "region");
  assert.equal(historyMenu.getAttribute("aria-label"), "Recent commands");

  historyBtn.click();
  assert.equal(historyBtn.getAttribute("aria-expanded"), "true");
  assert.equal(historyMenu.hidden, false);

  const items = [...$("history-list").querySelectorAll(".cli-history-item")];
  assert.equal(items.length, 2);
  for (const item of items) {
    assert.equal(item.tagName, "BUTTON");
    assert.equal(item.getAttribute("role"), null);
  }
  assert.equal(historyMenu.querySelector('[role="menu"], [role="menuitem"]'), null);

  const css = fs.readFileSync(path.join(publicDir, "style.css"), "utf8");
  const focusRule = css.match(/\.cli-history-item:focus-visible\s*\{([^}]*)\}/);
  assert.ok(focusRule, "expected .cli-history-item:focus-visible rule in style.css");
  assert.match(focusRule[1], /outline:\s*2px\s+solid\s+var\(--accent\)/);
  assert.match(focusRule[1], /outline-offset:\s*-2px/);
  assert.doesNotMatch(focusRule[1], /outline:\s*none/);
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
  await until(() => $("connected-bar").hidden && !$("connect-bar").hidden, "disconnected via button");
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
