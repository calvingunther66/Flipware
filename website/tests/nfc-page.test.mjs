// End-to-end JSDOM tests for /nfc/: offline mode without Web Serial,
// manual nonce recovery, pasted .mfkey32.log batch recovery with malformed
// and timed-out rows, and automatic USB recovery against MockFlipper.
import { test } from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { JSDOM } from "jsdom";

import { MockFlipper, loadProto } from "./mock-flipper.mjs";
import { USB_FILTER } from "../public/js/flipper/rpc.js";
import {
  crypto1Init,
  crypto1Word,
  prngSuccessor,
  mfkey32v2,
  formatHex32,
} from "../public/js/flipper/mfkey32.js";

const here = path.dirname(fileURLToPath(import.meta.url));
const html = fs.readFileSync(path.join(here, "../public/nfc/index.html"), "utf8");

function simulateAuth(keyHex, uid, nt, nrPlain) {
  const state = crypto1Init(BigInt("0x" + keyHex));
  crypto1Word(state, (uid ^ nt) >>> 0, 0);
  const ks1 = crypto1Word(state, nrPlain >>> 0, 0);
  const nrEnc = (nrPlain ^ ks1) >>> 0;
  const p64 = prngSuccessor(nt, 64);
  const ks2 = crypto1Word(state, 0, 0);
  const arEnc = (p64 ^ ks2) >>> 0;
  return { nt: nt >>> 0, nr: nrEnc, ar: arEnc };
}

function makeLogLine(sector, keyType, keyHex, uid, nt0, nr0Plain, nt1, nr1Plain) {
  const a0 = simulateAuth(keyHex, uid, nt0, nr0Plain);
  const a1 = simulateAuth(keyHex, uid, nt1, nr1Plain);
  return (
    `Sec ${sector} key ${keyType} cuid ${formatHex32(uid)} ` +
    `nt0 ${formatHex32(a0.nt)} nr0 ${formatHex32(a0.nr)} ar0 ${formatHex32(a0.ar)} ` +
    `nt1 ${formatHex32(a1.nt)} nr1 ${formatHex32(a1.nr)} ar1 ${formatHex32(a1.ar)}`
  );
}

function fakePort(flipper, info = USB_FILTER) {
  let controller;
  return {
    closed: false,
    getInfo() {
      return info;
    },
    async open() {
      this.closed = false;
      this.readable = new ReadableStream({ start: (c) => (controller = c) });
      this.writable = new WritableStream({ write: (chunk) => flipper.write(chunk) });
      flipper.onData((d) => {
        if (this.closed) return;
        try {
          controller.enqueue(d);
        } catch {
          /* port already closed */
        }
      });
    },
    async setSignals() {},
    async close() {
      this.closed = true;
      this.readable = null;
    },
  };
}

// In-process mock Web Worker that runs mfkey32v2 (or custom handler) asynchronously.
function createMockWorkerFactory(customSolve = null, { delayMs = 5 } = {}) {
  const calls = [];
  const factory = () => {
    const listeners = { message: [], error: [] };
    let terminated = false;
    return {
      addEventListener(type, fn) {
        if (listeners[type]) listeners[type].push(fn);
      },
      postMessage(msg) {
        calls.push(msg);
        setTimeout(() => {
          if (terminated) return;
          try {
            const res = customSolve ? customSolve(msg.params, msg.timeoutMs) : mfkey32v2({ ...msg.params, timeoutMs: msg.timeoutMs });
            const payload = {
              id: msg.id,
              ok: true,
              key: res.key,
              timedOut: Boolean(res.timedOut),
              durationMs: 5,
            };
            for (const fn of listeners.message) fn({ data: payload });
          } catch (err) {
            for (const fn of listeners.message) {
              fn({ data: { id: msg.id, ok: false, key: null, timedOut: false, error: err.message } });
            }
          }
        }, delayMs);
      },
      terminate() {
        terminated = true;
      },
    };
  };
  return { factory, calls };
}

const until = async (check, what, ms = 10000) => {
  const end = Date.now() + ms;
  while (!check()) {
    if (Date.now() > end) throw new Error("timed out waiting for " + what);
    await new Promise((r) => setTimeout(r, 10));
  }
};

async function openNfcPage({
  serial = true,
  seed = null,
  customSolve = null,
  workerDelayMs = 5,
  flipperOpts = {},
  requestPortImpl = null,
} = {}) {
  const dom = new JSDOM(html, { url: "https://flipware-fw.dev/nfc/" });
  const { window } = dom;
  const flipper = new MockFlipper(await loadProto(), { extFiles: null, ...flipperOpts });
  if (seed) seed(flipper);

  // Polyfill dialog.showModal / close in JSDOM
  for (const dialog of window.document.querySelectorAll("dialog")) {
    dialog.showModal = function () {
      this.open = true;
      this.setAttribute("open", "");
    };
    dialog.close = function () {
      this.open = false;
      this.removeAttribute("open");
    };
  }

  Object.defineProperty(window, "isSecureContext", { value: true });
  const nav = serial
    ? {
        serial: {
          requestPort: requestPortImpl || (async () => fakePort(flipper)),
          getPorts: async () => [],
        },
        clipboard: {
          writeText: async () => {},
        },
      }
    : {
        clipboard: {
          writeText: async () => {},
        },
      };

  globalThis.__FLIPWARE_NFC_MANUAL_INIT__ = true;
  Object.assign(globalThis, {
    window,
    document: window.document,
    HTMLElement: window.HTMLElement,
    URL: window.URL,
  });
  Object.defineProperty(globalThis, "navigator", { value: nav, configurable: true });
  window.gtag = () => {};

  const { initNfcPage } = await import(`../public/js/nfc-page.js?${Math.random()}`);
  const mockWorker = createMockWorkerFactory(customSolve, { delayMs: workerDelayMs });
  const controller = initNfcPage({ createWorker: mockWorker.factory });
  const $ = (id) => window.document.getElementById(id);

  return { window, $, flipper, controller, workerCalls: mockWorker.calls };
}

test("/nfc/ renders both USB panel and offline manual form without Web Serial", async () => {
  const { $ } = await openNfcPage({ serial: false });

  assert.equal($("usb-unsupported").hidden, false);
  assert.match($("usb-unsupported").textContent, /Chromium/i);
  assert.equal($("usb-controls").hidden, true);
  assert.equal($("offline-panel").hidden, false);
  assert.equal($("manual-solve-btn").disabled, false);
  assert.equal($("paste-solve-btn").disabled, false);
  assert.equal($("timeout-sec").value, "15");
});

test("manual entry form cracks valid mfkey32v2 test vector in worker without Flipper", async () => {
  const { window, $, workerCalls } = await openNfcPage({ serial: false });

  const uid = 0x1a2b3c4d;
  const a0 = simulateAuth("A0A1A2A3A4A5", uid, 0x01020304, 0x11223344);
  const a1 = simulateAuth("A0A1A2A3A4A5", uid, 0x55667788, 0x99aabbcc);

  $("m-cuid").value = formatHex32(uid);
  $("m-nt0").value = formatHex32(a0.nt);
  $("m-nr0").value = formatHex32(a0.nr);
  $("m-ar0").value = formatHex32(a0.ar);
  $("m-nt1").value = formatHex32(a1.nt);
  $("m-nr1").value = formatHex32(a1.nr);
  $("m-ar1").value = formatHex32(a1.ar);

  $("manual-form").dispatchEvent(new window.Event("submit", { bubbles: true, cancelable: true }));

  await until(() => $("manual-status").textContent.includes("A0A1A2A3A4A5"), "manual key recovery");

  assert.equal(workerCalls.length, 1);
  assert.equal($("results-panel").hidden, false);
  assert.match($("results-body").textContent, /A0A1A2A3A4A5/);
  assert.equal($("copy-all-btn").hidden, false);
});

test("pasted log reports malformed and timed-out lines per row without aborting valid lines", async () => {
  const line1 = makeLogLine(0, "A", "FFFFFFFFFFFF", 0x11223344, 0x01020304, 0x11111111, 0x05060708, 0x22222222);
  const line3 = makeLogLine(2, "B", "B0B1B2B3B4B5", 0x55667788, 0x10203040, 0x33333333, 0x50607080, 0x44444444);
  const line4 = makeLogLine(3, "A", "123456789ABC", 0x99aabbcc, 0x11121314, 0x55555555, 0x15161718, 0x66666666);

  const { window, $ } = await openNfcPage({
    serial: false,
    customSolve: (params) => {
      if (params.uid === 0x55667788) return { key: null, timedOut: true };
      if (params.uid === 0x11223344) return { key: "FFFFFFFFFFFF", timedOut: false };
      if (params.uid === 0x99aabbcc) return { key: "123456789ABC", timedOut: false };
      return { key: null, timedOut: false };
    },
  });

  $("paste-log").value = [line1, "not a valid log line", line3, line4].join("\n");
  $("paste-form").dispatchEvent(new window.Event("submit", { bubbles: true, cancelable: true }));

  await until(() => $("paste-status").textContent.includes("Recovered 2 unique keys"), "paste batch completion");

  const rows = [...$("results-body").querySelectorAll("tr")];
  assert.equal(rows.length, 4);
  assert.match(rows[0].textContent, /Recovered/);
  assert.match(rows[0].textContent, /FFFFFFFFFFFF/);
  assert.match(rows[1].textContent, /Invalid line/);
  assert.match(rows[2].textContent, /Timed out/);
  assert.match(rows[3].textContent, /Recovered/);
  assert.match(rows[3].textContent, /123456789ABC/);
});

test("USB recovery reads .mfkey32.log, merges unique keys preserving comments, writes dictionary, and requires confirmation to delete log", async () => {
  const line1 = makeLogLine(0, "A", "A0A1A2A3A4A5", 0x11111111, 0x01020304, 0x10101010, 0x05060708, 0x20202020);
  const line2 = makeLogLine(1, "B", "D3F7D3F7D3F7", 0x22222222, 0x11121314, 0x30303030, 0x15161718, 0x40404040);

  const { $, flipper } = await openNfcPage({
    serial: true,
    seed: (f) => {
      f.dirs.add("/ext/nfc");
      f.dirs.add("/ext/nfc/assets");
      f.files.set("/ext/nfc/.mfkey32.log", new TextEncoder().encode(`${line1}\n${line2}\n`));
      f.files.set(
        "/ext/nfc/assets/mf_classic_dict_user.nfc",
        new TextEncoder().encode("# My saved keys\na0a1a2a3a4a5\n"),
      );
    },
    customSolve: (params) => {
      if (params.uid === 0x11111111) return { key: "A0A1A2A3A4A5", timedOut: false };
      if (params.uid === 0x22222222) return { key: "D3F7D3F7D3F7", timedOut: false };
      return { key: null, timedOut: false };
    },
  });

  $("connect").click();
  await until(() => !$("connected-bar").hidden && !$("recover-btn").disabled, "device connected");

  $("recover-btn").click();
  await until(() => $("recover-status").textContent.includes("Added 1 new key"), "USB recovery complete");

  // Dictionary preserves comments + existing key, appends only new unique key with trailing newline.
  const written = new TextDecoder().decode(flipper.files.get("/ext/nfc/assets/mf_classic_dict_user.nfc"));
  assert.equal(written, "# My saved keys\na0a1a2a3a4a5\nD3F7D3F7D3F7\n");

  // storageWriteRequest was used.
  assert.ok(flipper.received.some((m) => m.content === "storageWriteRequest"));

  // .mfkey32.log must NOT be deleted automatically.
  assert.equal(flipper.files.has("/ext/nfc/.mfkey32.log"), true);
  assert.equal($("clear-log-btn").hidden, false);

  // Clicking Clear opens confirmation dialog; cancelling keeps the log.
  $("clear-log-btn").click();
  assert.equal($("confirm-dialog").open, true);
  $("confirm-cancel").click();
  await until(() => !$("confirm-dialog").open, "dialog closed on cancel");
  assert.equal(flipper.files.has("/ext/nfc/.mfkey32.log"), true);

  // Confirming deletes /ext/nfc/.mfkey32.log.
  $("clear-log-btn").click();
  assert.equal($("confirm-dialog").open, true);
  $("confirm-ok").click();
  await until(() => !flipper.files.has("/ext/nfc/.mfkey32.log"), "log deleted after confirmation");
  assert.equal($("clear-log-btn").hidden, true);
  assert.match($("recover-status").textContent, /Cleared \/ext\/nfc\/\.mfkey32\.log/);
});

test("USB recovery handles missing .mfkey32.log with clear instructions", async () => {
  const { $ } = await openNfcPage({ serial: true });

  $("connect").click();
  await until(() => !$("connected-bar").hidden && !$("recover-btn").disabled, "device connected");

  $("recover-btn").click();
  await until(() => $("recover-status").textContent.includes("Detect Reader"), "missing log notice");
  assert.equal($("clear-log-btn").hidden, true);
});

test("USB recovery creates /ext/nfc/assets and writes new user dictionary when missing", async () => {
  const line = makeLogLine(4, "A", "B0B1B2B3B4B5", 0x33333333, 0x01020304, 0x10101010, 0x05060708, 0x20202020);

  const { $, flipper } = await openNfcPage({
    serial: true,
    seed: (f) => {
      f.dirs.add("/ext/nfc");
      f.files.set("/ext/nfc/.mfkey32.log", new TextEncoder().encode(`${line}\n`));
    },
    customSolve: () => ({ key: "B0B1B2B3B4B5", timedOut: false }),
  });

  $("connect").click();
  await until(() => !$("connected-bar").hidden && !$("recover-btn").disabled, "device connected");

  $("recover-btn").click();
  await until(() => $("recover-status").textContent.includes("Added 1 new key"), "new dictionary written");

  assert.equal(flipper.dirs.has("/ext/nfc/assets"), true);
  const written = new TextDecoder().decode(flipper.files.get("/ext/nfc/assets/mf_classic_dict_user.nfc"));
  assert.equal(written, "B0B1B2B3B4B5\n");
});

test("focus transfers to a visible enabled fallback when #cancel-btn, #clear-log-btn, #connect, or #disconnect hides", async () => {
  const line = makeLogLine(0, "A", "A0A1A2A3A4A5", 0x11111111, 0x01020304, 0x10101010, 0x05060708, 0x20202020);

  // 1. Offline cancel moves focus from #cancel-btn to #manual-solve-btn
  const offline = await openNfcPage({
    serial: false,
    workerDelayMs: 500,
    customSolve: () => ({ key: "A0A1A2A3A4A5", timedOut: false }),
  });
  offline.$("m-cuid").value = "1a2b3c4d";
  offline.$("m-nt0").value = "01020304";
  offline.$("m-nr0").value = "11223344";
  offline.$("m-ar0").value = "55667788";
  offline.$("m-nt1").value = "99aabbcc";
  offline.$("m-nr1").value = "ddeeff00";
  offline.$("m-ar1").value = "12345678";

  offline.$("manual-form").dispatchEvent(new offline.window.Event("submit", { bubbles: true, cancelable: true }));
  await until(() => !offline.$("cancel-btn").hidden, "cancel button visible offline");
  offline.$("cancel-btn").focus();
  assert.equal(offline.window.document.activeElement, offline.$("cancel-btn"));

  offline.$("cancel-btn").click();
  await until(() => offline.$("cancel-btn").hidden, "cancel button hidden offline");
  assert.equal(offline.window.document.activeElement, offline.$("manual-solve-btn"));
  assert.equal(offline.$("manual-solve-btn").disabled, false);

  // 2. USB connect -> disconnect, connected cancel -> #recover-btn, and clear-log-btn hiding
  const usb = await openNfcPage({
    serial: true,
    workerDelayMs: 500,
    seed: (f) => {
      f.dirs.add("/ext/nfc");
      f.files.set("/ext/nfc/.mfkey32.log", new TextEncoder().encode(`${line}\n`));
    },
    customSolve: () => ({ key: "A0A1A2A3A4A5", timedOut: false }),
  });

  usb.$("connect").focus();
  assert.equal(usb.window.document.activeElement, usb.$("connect"));
  usb.$("connect").click();
  await until(() => !usb.$("connected-bar").hidden && !usb.$("recover-btn").disabled, "connected");
  assert.equal(usb.window.document.activeElement, usb.$("disconnect"));

  // Cancel while connected moves focus from #cancel-btn to #recover-btn
  usb.$("recover-btn").click();
  await until(() => !usb.$("cancel-btn").hidden, "cancel button visible during USB recovery");
  usb.$("cancel-btn").focus();
  assert.equal(usb.window.document.activeElement, usb.$("cancel-btn"));
  usb.$("cancel-btn").click();
  await until(() => usb.$("cancel-btn").hidden, "cancel button hidden after USB cancel");
  assert.equal(usb.window.document.activeElement, usb.$("recover-btn"));
  assert.equal(usb.$("recover-btn").disabled, false);

  // Complete a fast recovery so #clear-log-btn is shown, then clear the log while #clear-log-btn is focused
  const usbClear = await openNfcPage({
    serial: true,
    workerDelayMs: 5,
    seed: (f) => {
      f.dirs.add("/ext/nfc");
      f.files.set("/ext/nfc/.mfkey32.log", new TextEncoder().encode(`${line}\n`));
    },
    customSolve: () => ({ key: "A0A1A2A3A4A5", timedOut: false }),
  });
  usbClear.$("connect").click();
  await until(() => !usbClear.$("connected-bar").hidden && !usbClear.$("recover-btn").disabled, "connected for clear");
  usbClear.$("recover-btn").click();
  await until(() => !usbClear.$("clear-log-btn").hidden, "clear-log-btn visible");

  usbClear.$("clear-log-btn").focus();
  assert.equal(usbClear.window.document.activeElement, usbClear.$("clear-log-btn"));
  usbClear.$("clear-log-btn").click();
  assert.equal(usbClear.$("confirm-dialog").open, true);
  usbClear.$("confirm-ok").click();
  await until(() => usbClear.$("clear-log-btn").hidden, "clear-log-btn hidden after confirm");
  assert.notEqual(usbClear.window.document.activeElement, usbClear.window.document.body);
  assert.equal(usbClear.window.document.activeElement.hidden, false);
  assert.equal(usbClear.window.document.activeElement.disabled, false);

  // Disconnect moves focus from #disconnect to #connect
  usbClear.$("disconnect").focus();
  assert.equal(usbClear.window.document.activeElement, usbClear.$("disconnect"));
  usbClear.$("disconnect").click();
  await until(() => usbClear.$("connected-bar").hidden && !usbClear.$("connect-bar").hidden, "disconnected");
  assert.equal(usbClear.window.document.activeElement, usbClear.$("connect"));
});

test("#manual-form sets aria-invalid and aria-describedby, focuses first invalid input, and clears errors on input, clear, or valid submit", async () => {
  const { window, $ } = await openNfcPage({
    serial: false,
    customSolve: () => ({ key: "A0A1A2A3A4A5", timedOut: false }),
  });
  const ids = ["m-cuid", "m-nt0", "m-nr0", "m-ar0", "m-nt1", "m-nr1", "m-ar1"];

  // Empty submission flags all seven inputs and focuses the first invalid input
  $("manual-form").dispatchEvent(new window.Event("submit", { bubbles: true, cancelable: true }));
  assert.match($("manual-status").textContent, /cuid/);
  assert.equal(window.document.activeElement, $("m-cuid"));
  for (const id of ids) {
    assert.equal($(id).getAttribute("aria-invalid"), "true", `${id} should be aria-invalid`);
    assert.equal($(id).getAttribute("aria-describedby"), "manual-status", `${id} should reference manual-status`);
  }

  // Typing into a single input clears only that input's error attributes
  $("m-cuid").value = "1a2b3c4d";
  $("m-cuid").dispatchEvent(new window.Event("input", { bubbles: true }));
  assert.equal($("m-cuid").getAttribute("aria-invalid"), null);
  assert.equal($("m-cuid").getAttribute("aria-describedby"), null);
  assert.equal($("m-nt0").getAttribute("aria-invalid"), "true");
  assert.equal($("m-nt0").getAttribute("aria-describedby"), "manual-status");

  // Partial invalid submission flags only invalid fields and focuses the first invalid field
  $("m-nr0").value = "11223344";
  $("m-ar0").value = "55667788";
  $("m-nt1").value = "99aabbcc";
  $("m-nr1").value = "ddeeff00";
  $("m-nt0").value = "zzzz";
  $("m-ar1").value = "";
  $("manual-form").dispatchEvent(new window.Event("submit", { bubbles: true, cancelable: true }));
  assert.equal(window.document.activeElement, $("m-nt0"));
  for (const id of ["m-nt0", "m-ar1"]) {
    assert.equal($(id).getAttribute("aria-invalid"), "true");
    assert.equal($(id).getAttribute("aria-describedby"), "manual-status");
  }
  for (const id of ["m-cuid", "m-nr0", "m-ar0", "m-nt1", "m-nr1"]) {
    assert.equal($(id).getAttribute("aria-invalid"), null);
    assert.equal($(id).getAttribute("aria-describedby"), null);
  }

  // Clicking Clear resets all seven inputs' error attributes
  $("manual-clear-btn").click();
  for (const id of ids) {
    assert.equal($(id).getAttribute("aria-invalid"), null);
    assert.equal($(id).getAttribute("aria-describedby"), null);
  }
  assert.equal($("manual-status").textContent, "");

  // Valid submission clears any lingering error attributes
  $("manual-form").dispatchEvent(new window.Event("submit", { bubbles: true, cancelable: true }));
  assert.equal($("m-cuid").getAttribute("aria-invalid"), "true");
  $("m-cuid").value = "1a2b3c4d";
  $("m-nt0").value = "01020304";
  $("m-nr0").value = "11223344";
  $("m-ar0").value = "55667788";
  $("m-nt1").value = "99aabbcc";
  $("m-nr1").value = "ddeeff00";
  $("m-ar1").value = "12345678";
  $("manual-form").dispatchEvent(new window.Event("submit", { bubbles: true, cancelable: true }));
  await until(() => $("manual-status").textContent.includes("A0A1A2A3A4A5"), "valid manual solve");
  for (const id of ids) {
    assert.equal($(id).getAttribute("aria-invalid"), null);
    assert.equal($(id).getAttribute("aria-describedby"), null);
  }
});

test("#paste-form sets aria-invalid and aria-describedby, focuses textarea, and clears errors on input, clear, or valid submit", async () => {
  const validLine = makeLogLine(0, "A", "A0A1A2A3A4A5", 0x11223344, 0x01020304, 0x11111111, 0x05060708, 0x22222222);
  const { window, $ } = await openNfcPage({
    serial: false,
    customSolve: () => ({ key: "A0A1A2A3A4A5", timedOut: false }),
  });

  // Empty submission flags #paste-log, links #paste-status, and moves focus to #paste-log
  $("paste-solve-btn").focus();
  $("paste-form").dispatchEvent(new window.Event("submit", { bubbles: true, cancelable: true }));
  assert.match($("paste-status").textContent, /Paste at least one line/);
  assert.equal($("paste-log").getAttribute("aria-invalid"), "true");
  assert.equal($("paste-log").getAttribute("aria-describedby"), "paste-status");
  assert.equal(window.document.activeElement, $("paste-log"));

  // Typing into #paste-log clears its error attributes
  $("paste-log").value = "Sec 0";
  $("paste-log").dispatchEvent(new window.Event("input", { bubbles: true }));
  assert.equal($("paste-log").getAttribute("aria-invalid"), null);
  assert.equal($("paste-log").getAttribute("aria-describedby"), null);

  // Whitespace-only submission also flags #paste-log and moves focus back to #paste-log
  $("paste-log").value = "   \n\t  ";
  $("paste-solve-btn").focus();
  $("paste-form").dispatchEvent(new window.Event("submit", { bubbles: true, cancelable: true }));
  assert.match($("paste-status").textContent, /Paste at least one line/);
  assert.equal($("paste-log").getAttribute("aria-invalid"), "true");
  assert.equal($("paste-log").getAttribute("aria-describedby"), "paste-status");
  assert.equal(window.document.activeElement, $("paste-log"));

  // Clicking Clear resets textarea value, status text, and error attributes
  $("paste-clear-btn").click();
  assert.equal($("paste-log").value, "");
  assert.equal($("paste-status").textContent, "");
  assert.equal($("paste-log").getAttribute("aria-invalid"), null);
  assert.equal($("paste-log").getAttribute("aria-describedby"), null);

  // Valid submission clears lingering error attributes and recovers keys
  $("paste-form").dispatchEvent(new window.Event("submit", { bubbles: true, cancelable: true }));
  assert.equal($("paste-log").getAttribute("aria-invalid"), "true");
  assert.equal($("paste-log").getAttribute("aria-describedby"), "paste-status");
  $("paste-log").value = validLine;
  $("paste-form").dispatchEvent(new window.Event("submit", { bubbles: true, cancelable: true }));
  await until(() => $("paste-status").textContent.includes("Recovered 1 unique key"), "valid paste solve");
  assert.equal($("paste-log").getAttribute("aria-invalid"), null);
  assert.equal($("paste-log").getAttribute("aria-describedby"), null);
});

test("setStatus() does not duplicate role=status updates into #a11y-announce-polite, while clipboard copy still announces", async () => {
  const { window, $ } = await openNfcPage({
    serial: false,
    customSolve: () => ({ key: "A0A1A2A3A4A5", timedOut: false }),
  });

  // Trigger status updates on role="status" elements
  $("manual-form").dispatchEvent(new window.Event("submit", { bubbles: true, cancelable: true }));
  assert.match($("manual-status").textContent, /cuid/);
  assert.equal($("a11y-announce-polite")?.textContent || "", "");

  $("paste-form").dispatchEvent(new window.Event("submit", { bubbles: true, cancelable: true }));
  assert.match($("paste-status").textContent, /Paste at least one line/);
  assert.equal($("a11y-announce-polite")?.textContent || "", "");

  // Solve a key and click Copy -> non-live-region feedback should announce politely
  $("m-cuid").value = "1a2b3c4d";
  $("m-nt0").value = "01020304";
  $("m-nr0").value = "11223344";
  $("m-ar0").value = "55667788";
  $("m-nt1").value = "99aabbcc";
  $("m-nr1").value = "ddeeff00";
  $("m-ar1").value = "12345678";
  $("manual-form").dispatchEvent(new window.Event("submit", { bubbles: true, cancelable: true }));
  await until(() => $("manual-status").textContent.includes("A0A1A2A3A4A5"), "key recovered");
  assert.equal($("a11y-announce-polite")?.textContent || "", "");

  $("copy-all-btn").click();
  await until(() => $("a11y-announce-polite")?.textContent === "Copied to clipboard.", "clipboard announcement");
});

test("/nfc/ reports USB picker failure and full PIN/Bad USB/U2F guidance on NoCliError", async () => {
  {
    const { $ } = await openNfcPage({
      requestPortImpl: async () => {
        throw new Error("Picker blocked");
      },
    });
    $("connect").click();
    await until(() => $("connect-status").className.includes("bad"), "request error status");
    assert.equal($("connect-status").textContent, "Couldn't open the list of USB devices: Picker blocked");
  }

  {
    const { $ } = await openNfcPage({ flipperOpts: { locked: true } });
    $("connect").click();
    await until(() => $("connect-status").className.includes("bad"), "NoCliError status", 15000);
    assert.match($("connect-status").textContent, /If it has a PIN, unlock it/);
    assert.match($("connect-status").textContent, /Bad USB or U2F/);
  }
});
