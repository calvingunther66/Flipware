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
            const res = customSolve
              ? customSolve(msg.params, msg.timeoutMs)
              : mfkey32v2({ ...msg.params, timeoutMs: msg.timeoutMs });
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
              fn({
                data: { id: msg.id, ok: false, key: null, timedOut: false, error: err.message },
              });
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

  const downloads = [];
  const { initNfcPage } = await import(`../public/js/nfc-page.js?${Math.random()}`);
  const mockWorker = createMockWorkerFactory(customSolve, { delayMs: workerDelayMs });
  const controller = initNfcPage({
    createWorker: mockWorker.factory,
    downloadBlob: (blob, filename) => downloads.push({ blob, filename }),
  });
  const $ = (id) => window.document.getElementById(id);

  return { window, $, flipper, controller, workerCalls: mockWorker.calls, downloads };
}

function spyRenderCount(window, tbody) {
  const desc = Object.getOwnPropertyDescriptor(window.Node.prototype, "textContent");
  let count = 0;
  Object.defineProperty(tbody, "textContent", {
    configurable: true,
    get() {
      return desc.get.call(this);
    },
    set(val) {
      if (val === "") count++;
      return desc.set.call(this, val);
    },
  });
  return () => count;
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
  const line1 = makeLogLine(
    0,
    "A",
    "FFFFFFFFFFFF",
    0x11223344,
    0x01020304,
    0x11111111,
    0x05060708,
    0x22222222,
  );
  const line3 = makeLogLine(
    2,
    "B",
    "B0B1B2B3B4B5",
    0x55667788,
    0x10203040,
    0x33333333,
    0x50607080,
    0x44444444,
  );
  const line4 = makeLogLine(
    3,
    "A",
    "123456789ABC",
    0x99aabbcc,
    0x11121314,
    0x55555555,
    0x15161718,
    0x66666666,
  );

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

  await until(
    () => $("paste-status").textContent.includes("Recovered 2 unique keys"),
    "paste batch completion",
  );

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
  const line1 = makeLogLine(
    0,
    "A",
    "A0A1A2A3A4A5",
    0x11111111,
    0x01020304,
    0x10101010,
    0x05060708,
    0x20202020,
  );
  const line2 = makeLogLine(
    1,
    "B",
    "D3F7D3F7D3F7",
    0x22222222,
    0x11121314,
    0x30303030,
    0x15161718,
    0x40404040,
  );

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
  await until(
    () => $("recover-status").textContent.includes("Added 1 new key"),
    "USB recovery complete",
  );

  // Dictionary preserves comments + existing key, appends only new unique key with trailing newline.
  const written = new TextDecoder().decode(
    flipper.files.get("/ext/nfc/assets/mf_classic_dict_user.nfc"),
  );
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
  await until(
    () => $("recover-status").textContent.includes("Detect Reader"),
    "missing log notice",
  );
  assert.equal($("clear-log-btn").hidden, true);
});

test("USB recovery creates /ext/nfc/assets and writes new user dictionary when missing", async () => {
  const line = makeLogLine(
    4,
    "A",
    "B0B1B2B3B4B5",
    0x33333333,
    0x01020304,
    0x10101010,
    0x05060708,
    0x20202020,
  );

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
  await until(
    () => $("recover-status").textContent.includes("Added 1 new key"),
    "new dictionary written",
  );

  assert.equal(flipper.dirs.has("/ext/nfc/assets"), true);
  const written = new TextDecoder().decode(
    flipper.files.get("/ext/nfc/assets/mf_classic_dict_user.nfc"),
  );
  assert.equal(written, "B0B1B2B3B4B5\n");
});

test("focus transfers to a visible enabled fallback when #cancel-btn, #clear-log-btn, #connect, or #disconnect hides", async () => {
  const line = makeLogLine(
    0,
    "A",
    "A0A1A2A3A4A5",
    0x11111111,
    0x01020304,
    0x10101010,
    0x05060708,
    0x20202020,
  );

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

  offline
    .$("manual-form")
    .dispatchEvent(new offline.window.Event("submit", { bubbles: true, cancelable: true }));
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
  await until(
    () => !usbClear.$("connected-bar").hidden && !usbClear.$("recover-btn").disabled,
    "connected for clear",
  );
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
  await until(
    () => usbClear.$("connected-bar").hidden && !usbClear.$("connect-bar").hidden,
    "disconnected",
  );
  assert.equal(usbClear.window.document.activeElement, usbClear.$("connect"));
});

test("#manual-form binds per-field errors, preserves aria-describedby tokens, focuses first invalid input, and clears errors on input, clear, or valid submit", async () => {
  const { window, $ } = await openNfcPage({
    serial: false,
    customSolve: () => ({ key: "A0A1A2A3A4A5", timedOut: false }),
  });
  const fields = [
    { name: "cuid", id: "m-cuid", errorId: "m-cuid-error" },
    { name: "nt0", id: "m-nt0", errorId: "m-nt0-error" },
    { name: "nr0", id: "m-nr0", errorId: "m-nr0-error" },
    { name: "ar0", id: "m-ar0", errorId: "m-ar0-error" },
    { name: "nt1", id: "m-nt1", errorId: "m-nt1-error" },
    { name: "nr1", id: "m-nr1", errorId: "m-nr1-error" },
    { name: "ar1", id: "m-ar1", errorId: "m-ar1-error" },
  ];

  // Pre-existing aria-describedby token should be preserved alongside per-field error ID
  $("m-cuid").setAttribute("aria-describedby", "custom-hint");

  // Empty submission flags all seven inputs with distinct per-field messages and focuses the first invalid input
  $("manual-form").dispatchEvent(new window.Event("submit", { bubbles: true, cancelable: true }));
  assert.match($("manual-status").textContent, /7 fields/);
  assert.match($("manual-status").textContent, /cuid, nt0, nr0, ar0, nt1, nr1, ar1/);
  assert.equal(window.document.activeElement, $("m-cuid"));
  for (const { name, id, errorId } of fields) {
    assert.equal($(id).getAttribute("aria-invalid"), "true", `${id} should be aria-invalid`);
    const expectedDescribedBy = id === "m-cuid" ? `custom-hint ${errorId}` : errorId;
    assert.equal(
      $(id).getAttribute("aria-describedby"),
      expectedDescribedBy,
      `${id} should reference ${expectedDescribedBy}`,
    );
    assert.equal($(errorId).hidden, false, `${errorId} should be visible`);
    assert.equal($(errorId).getAttribute("role"), null, `${errorId} should not have role="alert"`);
    assert.match(
      $(errorId).textContent,
      new RegExp(`^${name} must be 1 to 8 hexadecimal characters\\.$`),
      `${errorId} should contain its own field error`,
    );
  }

  // Submitting invalid data twice must not duplicate error ID tokens
  $("manual-form").dispatchEvent(new window.Event("submit", { bubbles: true, cancelable: true }));
  assert.equal($("m-cuid").getAttribute("aria-describedby"), "custom-hint m-cuid-error");
  assert.equal($("m-nt0").getAttribute("aria-describedby"), "m-nt0-error");

  // Typing into a single input clears only that input's error while preserving pre-existing tokens
  $("m-cuid").value = "1a2b3c4d";
  $("m-cuid").dispatchEvent(new window.Event("input", { bubbles: true }));
  assert.equal($("m-cuid").getAttribute("aria-invalid"), null);
  assert.equal($("m-cuid").getAttribute("aria-describedby"), "custom-hint");
  assert.equal($("m-cuid-error").hidden, true);
  assert.equal($("m-cuid-error").textContent, "");
  assert.equal($("m-nt0").getAttribute("aria-invalid"), "true");
  assert.equal($("m-nt0").getAttribute("aria-describedby"), "m-nt0-error");
  assert.equal($("m-nt0-error").hidden, false);

  // Remove the synthetic hint to verify complete attribute removal when no tokens remain
  $("m-cuid").removeAttribute("aria-describedby");

  // Partial invalid submission flags only invalid fields, updates summary, and focuses the first invalid field
  $("m-nr0").value = "11223344";
  $("m-ar0").value = "55667788";
  $("m-nt1").value = "99aabbcc";
  $("m-nr1").value = "ddeeff00";
  $("m-nt0").value = "zzzz";
  $("m-ar1").value = "";
  $("manual-form").dispatchEvent(new window.Event("submit", { bubbles: true, cancelable: true }));
  assert.equal(window.document.activeElement, $("m-nt0"));
  assert.match($("manual-status").textContent, /2 fields/);
  assert.match($("manual-status").textContent, /nt0, ar1/);
  for (const { name, id, errorId } of fields) {
    if (id === "m-nt0" || id === "m-ar1") {
      assert.equal($(id).getAttribute("aria-invalid"), "true");
      assert.equal($(id).getAttribute("aria-describedby"), errorId);
      assert.equal($(errorId).hidden, false);
      assert.match(
        $(errorId).textContent,
        new RegExp(`^${name} must be 1 to 8 hexadecimal characters\\.$`),
      );
    } else {
      assert.equal($(id).getAttribute("aria-invalid"), null);
      assert.equal($(id).getAttribute("aria-describedby"), null);
      assert.equal($(errorId).hidden, true);
      assert.equal($(errorId).textContent, "");
    }
  }

  // Single invalid field shows that field's exact error in both #manual-status and its error element
  $("m-nt0").value = "01020304";
  $("manual-form").dispatchEvent(new window.Event("submit", { bubbles: true, cancelable: true }));
  assert.equal(window.document.activeElement, $("m-ar1"));
  assert.equal($("manual-status").textContent, "ar1 must be 1 to 8 hexadecimal characters.");
  assert.equal($("m-ar1-error").textContent, "ar1 must be 1 to 8 hexadecimal characters.");
  assert.equal($("m-ar1-error").hidden, false);

  // Clicking Clear resets all seven inputs' error attributes and hides all error elements
  $("manual-clear-btn").click();
  for (const { id, errorId } of fields) {
    assert.equal($(id).getAttribute("aria-invalid"), null);
    assert.equal($(id).getAttribute("aria-describedby"), null);
    assert.equal($(errorId).hidden, true);
    assert.equal($(errorId).textContent, "");
  }
  assert.equal($("manual-status").textContent, "");

  // Valid submission clears any lingering error attributes and error elements
  $("manual-form").dispatchEvent(new window.Event("submit", { bubbles: true, cancelable: true }));
  assert.equal($("m-cuid").getAttribute("aria-invalid"), "true");
  assert.equal($("m-cuid-error").hidden, false);
  $("m-cuid").value = "1a2b3c4d";
  $("m-nt0").value = "01020304";
  $("m-nr0").value = "11223344";
  $("m-ar0").value = "55667788";
  $("m-nt1").value = "99aabbcc";
  $("m-nr1").value = "ddeeff00";
  $("m-ar1").value = "12345678";
  $("manual-form").dispatchEvent(new window.Event("submit", { bubbles: true, cancelable: true }));
  await until(() => $("manual-status").textContent.includes("A0A1A2A3A4A5"), "valid manual solve");
  for (const { id, errorId } of fields) {
    assert.equal($(id).getAttribute("aria-invalid"), null);
    assert.equal($(id).getAttribute("aria-describedby"), null);
    assert.equal($(errorId).hidden, true);
    assert.equal($(errorId).textContent, "");
  }

  // Fallback: if a per-field error element is missing in a partial DOM, fall back to manual-status
  $("m-cuid-error").remove();
  $("m-cuid").value = "";
  $("manual-form").dispatchEvent(new window.Event("submit", { bubbles: true, cancelable: true }));
  assert.equal($("m-cuid").getAttribute("aria-invalid"), "true");
  assert.equal($("m-cuid").getAttribute("aria-describedby"), "manual-status");
  $("m-cuid").value = "1a2b3c4d";
  $("m-cuid").dispatchEvent(new window.Event("input", { bubbles: true }));
  assert.equal($("m-cuid").getAttribute("aria-invalid"), null);
  assert.equal($("m-cuid").getAttribute("aria-describedby"), null);
});

test("#paste-form sets aria-invalid and aria-describedby, focuses textarea, and clears errors on input, clear, or valid submit", async () => {
  const validLine = makeLogLine(
    0,
    "A",
    "A0A1A2A3A4A5",
    0x11223344,
    0x01020304,
    0x11111111,
    0x05060708,
    0x22222222,
  );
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
  await until(
    () => $("paste-status").textContent.includes("Recovered 1 unique key"),
    "valid paste solve",
  );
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
  await until(
    () => $("a11y-announce-polite")?.textContent === "Copied to clipboard.",
    "clipboard announcement",
  );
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
    assert.equal(
      $("connect-status").textContent,
      "Couldn't open the list of USB devices: Picker blocked",
    );
  }

  {
    const { $ } = await openNfcPage({ flipperOpts: { locked: true } });
    $("connect").click();
    await until(() => $("connect-status").className.includes("bad"), "NoCliError status", 15000);
    assert.match($("connect-status").textContent, /If it has a PIN, unlock it/);
    assert.match($("connect-status").textContent, /Bad USB or U2F/);
  }
});

test("non-Chromium layout keeps #solver-panel separate from #usb-panel and positioned between #offline-panel and #results-panel", async () => {
  const { window, $ } = await openNfcPage({ serial: false });

  const usbPanel = $("usb-panel");
  const offlinePanel = $("offline-panel");
  const solverPanel = $("solver-panel");
  const resultsPanel = $("results-panel");

  assert.ok(solverPanel, "#solver-panel should exist");
  assert.equal(solverPanel.hidden, false);

  // Shared solver controls must live inside #solver-panel, not #usb-panel
  for (const id of [
    "cancel-btn",
    "timeout-sec",
    "progress",
    "progress-bar",
    "bar",
    "solver-status",
  ]) {
    assert.equal(usbPanel.contains($(id)), false, `#usb-panel must not contain #${id}`);
    assert.equal(solverPanel.contains($(id)), true, `#solver-panel must contain #${id}`);
  }

  // DOM order: #usb-panel -> #offline-panel -> #solver-panel -> #results-panel
  const { DOCUMENT_POSITION_FOLLOWING } = window.Node;
  assert.ok(offlinePanel.compareDocumentPosition(solverPanel) & DOCUMENT_POSITION_FOLLOWING);
  assert.ok(solverPanel.compareDocumentPosition(resultsPanel) & DOCUMENT_POSITION_FOLLOWING);

  // Non-Chromium hides #usb-controls while keeping #usb-unsupported and #solver-panel visible
  assert.equal($("usb-unsupported").hidden, false);
  assert.equal($("usb-controls").hidden, true);
  assert.equal($("timeout-sec").disabled, false);
});

test("offline .mfkey32.log file upload validates empty/oversized files, populates #paste-log, runs solveEntries, and supports cancellation", async () => {
  const line1 = makeLogLine(
    0,
    "A",
    "A0A1A2A3A4A5",
    0x11111111,
    0x01020304,
    0x10101010,
    0x05060708,
    0x20202020,
  );
  const line2 = makeLogLine(
    1,
    "B",
    "B0B1B2B3B4B5",
    0x22222222,
    0x11121314,
    0x30303030,
    0x15161718,
    0x40404040,
  );

  const { window, $, controller, workerCalls } = await openNfcPage({
    serial: false,
    workerDelayMs: 10,
    customSolve: (params) => {
      if (params.uid === 0x11111111) return { key: "A0A1A2A3A4A5", timedOut: false };
      if (params.uid === 0x22222222) return { key: "B0B1B2B3B4B5", timedOut: false };
      return { key: null, timedOut: false };
    },
  });

  // 1. Empty file rejected without invoking worker
  await controller.runLogFileRecovery({
    name: ".mfkey32.log",
    size: 0,
    text: async () => "",
  });
  assert.match($("file-status").textContent, /empty/i);
  assert.equal(workerCalls.length, 0);

  // 2. Oversized file (> 1 MiB) rejected before reading
  let oversizedRead = false;
  await controller.runLogFileRecovery({
    name: "huge.mfkey32.log",
    size: 2 * 1024 * 1024,
    text: async () => {
      oversizedRead = true;
      return line1;
    },
  });
  assert.equal(oversizedRead, false, "oversized file must not be read");
  assert.match($("file-status").textContent, /too large/i);
  assert.equal(workerCalls.length, 0);

  // 3. Valid file via drop event populates #paste-log and recovers keys with progress in #solver-panel
  const logContent = `${line1}\n${line2}\n`;
  const droppedFile = {
    name: ".mfkey32.log",
    size: logContent.length,
    text: async () => logContent,
  };
  const dropEvent = new window.Event("drop", { bubbles: true, cancelable: true });
  Object.defineProperty(dropEvent, "dataTransfer", { value: { files: [droppedFile] } });
  $("log-dropzone").dispatchEvent(dropEvent);

  await until(
    () => $("file-status").textContent.includes("Recovered 2 unique keys"),
    "file recovery complete",
  );
  assert.equal($("paste-log").value, logContent);
  assert.equal($("progress").hidden, false);
  assert.equal($("progress-bar").getAttribute("aria-valuenow"), "100");
  assert.match($("solver-status").textContent, /Recovered 2 unique keys/);
  assert.equal(workerCalls.length, 2);

  // 4. Cancellation during file recovery stops worker via #cancel-btn in #solver-panel
  const slow = await openNfcPage({
    serial: false,
    workerDelayMs: 400,
    customSolve: () => ({ key: "A0A1A2A3A4A5", timedOut: false }),
  });
  const slowDrop = new slow.window.Event("drop", { bubbles: true, cancelable: true });
  Object.defineProperty(slowDrop, "dataTransfer", {
    value: { files: [{ name: "slow.log", size: logContent.length, text: async () => logContent }] },
  });
  slow.$("log-dropzone").dispatchEvent(slowDrop);

  await until(() => !slow.$("cancel-btn").hidden, "cancel button visible during file recovery");
  slow.$("cancel-btn").click();
  await until(() => slow.$("cancel-btn").hidden, "cancel button hidden after cancel");
  assert.match(slow.$("file-status").textContent, /cancelled/i);
  assert.match(slow.$("solver-status").textContent, /cancelled/i);
});

test("Download mf_classic_dict_user.nfc exports deduplicated uppercase 12-hex keys with trailing newline", async () => {
  const line1 = makeLogLine(
    0,
    "A",
    "a0a1a2a3a4a5",
    0x11111111,
    0x01020304,
    0x10101010,
    0x05060708,
    0x20202020,
  );
  const line2 = makeLogLine(
    1,
    "B",
    "a0a1a2a3a4a5",
    0x22222222,
    0x11121314,
    0x30303030,
    0x15161718,
    0x40404040,
  );
  const line3 = makeLogLine(
    2,
    "A",
    "d3f7d3f7d3f7",
    0x33333333,
    0x21222324,
    0x50505050,
    0x25262728,
    0x60606060,
  );

  const { window, $, downloads } = await openNfcPage({
    serial: false,
    customSolve: (params) => {
      if (params.uid === 0x11111111) return { key: "a0a1a2a3a4a5", timedOut: false };
      if (params.uid === 0x22222222) return { key: "A0A1A2A3A4A5", timedOut: false };
      if (params.uid === 0x33333333) return { key: "d3f7d3f7d3f7", timedOut: false };
      return { key: null, timedOut: false };
    },
  });

  assert.equal($("download-dict-btn").hidden, true);

  $("paste-log").value = [line1, line2, line3].join("\n");
  $("paste-form").dispatchEvent(new window.Event("submit", { bubbles: true, cancelable: true }));
  await until(
    () => $("paste-status").textContent.includes("Recovered 2 unique keys"),
    "paste recovery done",
  );

  assert.equal($("download-dict-btn").hidden, false);
  $("download-dict-btn").click();

  assert.equal(downloads.length, 1);
  assert.equal(downloads[0].filename, "mf_classic_dict_user.nfc");
  const text = await downloads[0].blob.text();
  assert.equal(text, "A0A1A2A3A4A5\nD3F7D3F7D3F7\n");
});

test("results action bar adapts across disconnected, connected with SD, and disconnected again, merging keys on save", async () => {
  const line1 = makeLogLine(
    0,
    "A",
    "A0A1A2A3A4A5",
    0x11111111,
    0x01020304,
    0x10101010,
    0x05060708,
    0x20202020,
  );
  const line2 = makeLogLine(
    1,
    "B",
    "D3F7D3F7D3F7",
    0x22222222,
    0x11121314,
    0x30303030,
    0x15161718,
    0x40404040,
  );

  const { window, $, flipper } = await openNfcPage({
    serial: true,
    seed: (f) => {
      f.dirs.add("/ext/nfc");
      f.dirs.add("/ext/nfc/assets");
      f.files.set(
        "/ext/nfc/assets/mf_classic_dict_user.nfc",
        new TextEncoder().encode("# Existing user keys\na0a1a2a3a4a5\n"),
      );
    },
    customSolve: (params) => {
      if (params.uid === 0x11111111) return { key: "A0A1A2A3A4A5", timedOut: false };
      if (params.uid === 0x22222222) return { key: "D3F7D3F7D3F7", timedOut: false };
      return { key: null, timedOut: false };
    },
  });

  // Before recovery, Save to Flipper is hidden and disabled
  assert.equal($("download-dict-btn").textContent, "Download dictionary");
  assert.equal($("save-flipper-btn").hidden, true);
  assert.equal($("save-flipper-btn").disabled, true);

  // Offline recovery while disconnected promotes Download dictionary and shows enabled Connect Flipper to save
  $("paste-log").value = `${line1}\n${line2}\n`;
  $("paste-form").dispatchEvent(new window.Event("submit", { bubbles: true, cancelable: true }));
  await until(
    () => $("paste-status").textContent.includes("Recovered 2 unique keys"),
    "offline recovery done",
  );

  assert.equal($("download-dict-btn").hidden, false);
  assert.equal($("download-dict-btn").classList.contains("primary"), true);
  assert.equal($("save-flipper-btn").hidden, false);
  assert.equal($("save-flipper-btn").disabled, false);
  assert.equal($("save-flipper-btn").classList.contains("primary"), false);
  assert.equal($("save-flipper-btn").textContent, "Connect Flipper to save");
  assert.equal($("save-flipper-btn").getAttribute("title"), null);

  // Connecting with an SD card promotes Save to Flipper to primary and demotes Download dictionary
  $("connect").click();
  await until(
    () =>
      !$("connected-bar").hidden &&
      !$("save-flipper-btn").disabled &&
      $("save-flipper-btn").textContent === "Save to Flipper",
    "connected promotes Save to Flipper",
  );
  assert.equal($("save-flipper-btn").classList.contains("primary"), true);
  assert.equal($("save-flipper-btn").getAttribute("title"), null);
  assert.equal($("download-dict-btn").classList.contains("primary"), false);

  // Clicking Save to Flipper merges into /ext/nfc/assets/mf_classic_dict_user.nfc without overwriting comments/keys
  $("save-flipper-btn").click();
  await until(
    () => $("results-status").textContent.includes("Added 1 new key"),
    "results saved to Flipper",
  );

  const written = new TextDecoder().decode(
    flipper.files.get("/ext/nfc/assets/mf_classic_dict_user.nfc"),
  );
  assert.equal(written, "# Existing user keys\na0a1a2a3a4a5\nD3F7D3F7D3F7\n");

  // Disconnecting restores Download dictionary as primary and Connect Flipper to save as enabled secondary
  $("disconnect").click();
  await until(() => $("connected-bar").hidden, "disconnected");
  assert.equal($("download-dict-btn").classList.contains("primary"), true);
  assert.equal($("save-flipper-btn").hidden, false);
  assert.equal($("save-flipper-btn").disabled, false);
  assert.equal($("save-flipper-btn").classList.contains("primary"), false);
  assert.equal($("save-flipper-btn").textContent, "Connect Flipper to save");
  assert.equal($("save-flipper-btn").getAttribute("title"), null);
});

test("renderResults reuses row Copy button node to preserve focus across batch updates and transfers focus out when panel hides", async () => {
  let solveCall = 0;

  const { window, $ } = await openNfcPage({
    serial: false,
    workerDelayMs: 60,
    customSolve: () => {
      solveCall++;
      if (solveCall === 1) return { key: "A0A1A2A3A4A5", timedOut: false };
      if (solveCall === 2) return { key: "B0B1B2B3B4B5", timedOut: false };
      return { key: "C0C1C2C3C4C5", timedOut: false };
    },
  });
  const doc = window.document;

  const logText = [
    "Sec 0 key A cuid 1a2b3c4d nt0 01020304 nr0 11223344 ar0 55667788 nt1 99aabbcc nr1 ddeeff00 ar1 12345678",
    "Sec 1 key B cuid 1a2b3c4d nt0 01020304 nr0 11223344 ar0 55667788 nt1 99aabbcc nr1 ddeeff00 ar1 12345678",
  ].join("\n");

  $("paste-log").value = logText;
  $("paste-form").dispatchEvent(new window.Event("submit", { bubbles: true, cancelable: true }));

  // Wait for first row to have a Copy button while second row is still solving
  await until(
    () => $("results-body").querySelector("button.btn-inline"),
    "first row Copy button rendered",
  );
  const firstCopyBtn = $("results-body").querySelector("button.btn-inline");
  const expectedKey = firstCopyBtn.dataset.focusKey;
  assert.ok(expectedKey, "row Copy button has deterministic data-focus-key");

  // Focus the first row's Copy button while batch is still in progress
  firstCopyBtn.focus();
  assert.equal(doc.activeElement, firstCopyBtn);

  // Wait for second entry to finish -> first row Copy button node stays reused and keeps focus
  await until(
    () => $("results-body").querySelectorAll("button.btn-inline").length === 2,
    "second row Copy button rendered",
  );
  const reusedFirstCopyBtn = $("results-body").querySelector("button.btn-inline");
  assert.equal(reusedFirstCopyBtn, firstCopyBtn, "first row Copy button node was reused");
  assert.equal(reusedFirstCopyBtn.dataset.focusKey, expectedKey);
  assert.equal(
    doc.activeElement,
    firstCopyBtn,
    "focus stayed on reused first row Copy button across batch update",
  );

  // Starting a new batch clears results and hides #results-panel -> focus must transfer out (never drop to body)
  reusedFirstCopyBtn.focus();
  $("paste-log").value =
    "Sec 2 key A cuid 1a2b3c4d nt0 01020304 nr0 11223344 ar0 55667788 nt1 99aabbcc nr1 ddeeff00 ar1 12345678";
  $("paste-form").dispatchEvent(new window.Event("submit", { bubbles: true, cancelable: true }));
  assert.notEqual(
    doc.activeElement,
    doc.body,
    "focus must not drop to body when #results-panel hides",
  );
  await until(
    () => $("results-body").querySelectorAll("button.btn-inline").length === 1,
    "third batch completed",
  );
});

test("delegated #results-body Copy buttons and #copy-all-btn copy expected keys without per-row listeners", async () => {
  const copied = [];
  let solveCall = 0;

  const { window, $ } = await openNfcPage({
    serial: false,
    workerDelayMs: 5,
    customSolve: () => {
      solveCall++;
      if (solveCall === 1) return { key: "a0a1a2a3a4a5", timedOut: false };
      if (solveCall === 2) return { key: "A0A1A2A3A4A5", timedOut: false };
      return { key: "B0B1B2B3B4B5", timedOut: false };
    },
  });

  navigator.clipboard.writeText = async (text) => {
    copied.push(text);
  };

  $("paste-log").value = [
    "Sec 0 key A cuid 1a2b3c4d nt0 01020304 nr0 11223344 ar0 55667788 nt1 99aabbcc nr1 ddeeff00 ar1 12345678",
    "Sec 1 key A cuid 1a2b3c4d nt0 01020304 nr0 11223344 ar0 55667788 nt1 99aabbcc nr1 ddeeff00 ar1 12345678",
    "Sec 2 key B cuid 1a2b3c4d nt0 01020304 nr0 11223344 ar0 55667788 nt1 99aabbcc nr1 ddeeff00 ar1 12345678",
  ].join("\n");
  $("paste-form").dispatchEvent(new window.Event("submit", { bubbles: true, cancelable: true }));

  await until(
    () => $("paste-status").textContent.includes("Recovered 2 unique keys"),
    "batch completed",
  );

  const buttons = [...$("results-body").querySelectorAll("button.btn-inline")];
  assert.equal(buttons.length, 3);
  assert.equal(buttons[0].getAttribute("aria-label"), "Copy key a0a1a2a3a4a5");
  assert.equal(buttons[2].getAttribute("aria-label"), "Copy key B0B1B2B3B4B5");

  buttons[0].click();
  buttons[2].click();
  $("copy-all-btn").click();

  await until(() => copied.length === 3, "all three clipboard writes completed");
  assert.deepEqual(copied, ["a0a1a2a3a4a5", "B0B1B2B3B4B5", "A0A1A2A3A4A5\nB0B1B2B3B4B5"]);
  assert.equal(buttons[0].textContent, "Copied");
  assert.equal(buttons[2].textContent, "Copied");
});

test("500-entry mid-batch cancellation creates rows linearly and flushes remaining rows in one batch", async () => {
  let solveCall = 0;
  let cancelBtn;

  const { window, $ } = await openNfcPage({
    serial: false,
    workerDelayMs: 1,
    customSolve: () => {
      solveCall++;
      if (solveCall === 5) {
        setTimeout(() => cancelBtn.click(), 0);
      }
      return { key: `A0A1A2A3${String(solveCall).padStart(4, "0")}`, timedOut: false };
    },
  });
  cancelBtn = $("cancel-btn");

  let trCreations = 0;
  const origCreateElement = window.document.createElement.bind(window.document);
  window.document.createElement = (tagName, ...rest) => {
    if (String(tagName).toLowerCase() === "tr") trCreations++;
    return origCreateElement(tagName, ...rest);
  };

  const lines = Array.from(
    { length: 500 },
    (_, i) =>
      `Sec ${i % 16} key A cuid 1a2b3c4d nt0 01020304 nr0 11223344 ar0 55667788 nt1 99aabbcc nr1 ddeeff00 ar1 12345678`,
  );
  $("paste-log").value = lines.join("\n");
  $("paste-form").dispatchEvent(new window.Event("submit", { bubbles: true, cancelable: true }));

  await until(
    () => $("paste-status").textContent.includes("cancelled"),
    "500-entry batch cancelled",
  );

  const rows = [...$("results-body").querySelectorAll("tr")];
  assert.equal(rows.length, 500, "all 500 rows rendered after cancellation");
  assert.equal(trCreations, 500, "tr elements created linearly (once per entry)");
  assert.match(rows[0].textContent, /Recovered/);
  assert.match(rows[499].textContent, /Cancelled/);
  assert.match($("results-summary").textContent, /across 500 rows\./);
});

test("consecutive invalid lines batch cleanly and consecutive batches reset rows and unique keys", async () => {
  const copied = [];
  let solveCall = 0;

  const { window, $ } = await openNfcPage({
    serial: false,
    workerDelayMs: 5,
    customSolve: () => {
      solveCall++;
      if (solveCall === 1) return { key: "111111111111", timedOut: false };
      if (solveCall === 2) return { key: "222222222222", timedOut: false };
      return { key: "333333333333", timedOut: false };
    },
  });

  navigator.clipboard.writeText = async (text) => {
    copied.push(text);
  };

  let trCreations = 0;
  const origCreateElement = window.document.createElement.bind(window.document);
  window.document.createElement = (tagName, ...rest) => {
    if (String(tagName).toLowerCase() === "tr") trCreations++;
    return origCreateElement(tagName, ...rest);
  };

  // Batch 1: 3 consecutive invalid lines followed by 1 valid line
  $("paste-log").value = [
    "bad line 1",
    "bad line 2",
    "bad line 3",
    "Sec 0 key A cuid 1a2b3c4d nt0 01020304 nr0 11223344 ar0 55667788 nt1 99aabbcc nr1 ddeeff00 ar1 12345678",
  ].join("\n");
  $("paste-form").dispatchEvent(new window.Event("submit", { bubbles: true, cancelable: true }));

  await until(
    () => $("paste-status").textContent.includes("Recovered 1 unique key"),
    "batch 1 completed",
  );
  assert.equal($("results-body").querySelectorAll("tr").length, 4);
  assert.equal(trCreations, 4);
  assert.match($("results-summary").textContent, /1 unique key recovered across 4 rows\./);

  // Batch 2: Manual recovery replaces state.results directly without going through empty []
  $("m-cuid").value = "1a2b3c4d";
  $("m-nt0").value = "01020304";
  $("m-nr0").value = "11223344";
  $("m-ar0").value = "55667788";
  $("m-nt1").value = "99aabbcc";
  $("m-nr1").value = "ddeeff00";
  $("m-ar1").value = "12345678";
  $("manual-form").dispatchEvent(new window.Event("submit", { bubbles: true, cancelable: true }));

  await until(
    () => $("manual-status").textContent.includes("222222222222"),
    "manual recovery completed",
  );
  assert.equal($("results-body").querySelectorAll("tr").length, 1);
  assert.equal(trCreations, 5);
  assert.match($("results-summary").textContent, /1 unique key recovered across 1 row\./);
  assert.doesNotMatch($("results-body").textContent, /111111111111/);

  // Copy all should only contain the new batch's key (no stale keys from Batch 1)
  $("copy-all-btn").click();
  await until(() => copied.length === 1, "copy-all after manual batch");
  assert.equal(copied[0], "222222222222");

  // Batch 3: Second pasted batch replaces manual row cleanly
  $("paste-log").value =
    "Sec 4 key B cuid 1a2b3c4d nt0 01020304 nr0 11223344 ar0 55667788 nt1 99aabbcc nr1 ddeeff00 ar1 12345678";
  $("paste-form").dispatchEvent(new window.Event("submit", { bubbles: true, cancelable: true }));

  await until(
    () => $("paste-status").textContent.includes("Recovered 1 unique key"),
    "batch 3 completed",
  );
  assert.equal($("results-body").querySelectorAll("tr").length, 1);
  assert.equal(trCreations, 6);
  assert.match($("results-body").textContent, /333333333333/);
  assert.doesNotMatch($("results-body").textContent, /222222222222/);
  $("copy-all-btn").click();
  await until(() => copied.length === 2, "copy-all after batch 3");
  assert.equal(copied[1], "333333333333");
});

test("binary file uploads with NUL bytes are rejected via arrayBuffer, text(), and FileReader without modifying #paste-log, #paste-status, or results", async () => {
  const validLine = makeLogLine(
    0,
    "A",
    "A0A1A2A3A4A5",
    0x11111111,
    0x01020304,
    0x10101010,
    0x05060708,
    0x20202020,
  );
  const { window, $, controller, workerCalls } = await openNfcPage({
    serial: false,
    customSolve: () => ({ key: "A0A1A2A3A4A5", timedOut: false }),
  });

  // Seed existing paste log and recovered results to verify they remain untouched.
  $("paste-log").value = validLine;
  $("paste-form").dispatchEvent(new window.Event("submit", { bubbles: true, cancelable: true }));
  await until(
    () => $("paste-status").textContent.includes("Recovered 1 unique key"),
    "initial paste recovery",
  );
  const initialPasteStatus = $("paste-status").textContent;
  const initialResultsSnapshot = [...controller.state.results];
  assert.equal(workerCalls.length, 1);

  // 1. Binary file with arrayBuffer() (preferred over text()) containing NUL byte
  let textCalled = false;
  const binBytes = new Uint8Array([0x53, 0x65, 0x63, 0x00, 0x30]);
  await controller.runLogFileRecovery({
    name: "card-dump.nfc",
    size: binBytes.length,
    arrayBuffer: async () => binBytes.buffer,
    text: async () => {
      textCalled = true;
      return "should not be called";
    },
  });
  assert.equal(textCalled, false, "arrayBuffer() should be preferred over text()");
  assert.match($("file-status").textContent, /binary file/i);
  assert.match($("file-status").className, /\bbad\b/);
  assert.equal($("paste-log").value, validLine);
  assert.equal($("paste-status").textContent, initialPasteStatus);
  assert.deepEqual(controller.state.results, initialResultsSnapshot);
  assert.equal(workerCalls.length, 1);

  // 2. Fallback file with only text() containing NUL character
  await controller.runLogFileRecovery({
    name: "nul-text.log",
    size: 16,
    text: async () => `Sec 0\0key A`,
  });
  assert.match($("file-status").textContent, /binary file/i);
  assert.match($("file-status").className, /\bbad\b/);
  assert.equal($("paste-log").value, validLine);
  assert.equal($("paste-status").textContent, initialPasteStatus);
  assert.deepEqual(controller.state.results, initialResultsSnapshot);
  assert.equal(workerCalls.length, 1);

  // 3. Fallback FileReader path containing NUL character
  const origFileReader = globalThis.FileReader;
  globalThis.FileReader = class MockFileReader {
    readAsText() {
      this.result = "binary\0payload";
      if (this.onload) this.onload();
    }
  };
  try {
    await controller.runLogFileRecovery({
      name: "legacy.bin",
      size: 14,
    });
  } finally {
    globalThis.FileReader = origFileReader;
  }
  assert.match($("file-status").textContent, /binary file/i);
  assert.match($("file-status").className, /\bbad\b/);
  assert.equal($("paste-log").value, validLine);
  assert.equal($("paste-status").textContent, initialPasteStatus);
  assert.deepEqual(controller.state.results, initialResultsSnapshot);
  assert.equal(workerCalls.length, 1);
});

test("all-invalid text file upload shows format warning and preserves #paste-log, #paste-status, and prior results", async () => {
  const validLine = makeLogLine(
    0,
    "A",
    "A0A1A2A3A4A5",
    0x11111111,
    0x01020304,
    0x10101010,
    0x05060708,
    0x20202020,
  );
  const { window, $, controller, workerCalls } = await openNfcPage({
    serial: false,
    customSolve: () => ({ key: "A0A1A2A3A4A5", timedOut: false }),
  });

  // Seed existing paste log and recovered results
  $("paste-log").value = validLine;
  $("paste-form").dispatchEvent(new window.Event("submit", { bubbles: true, cancelable: true }));
  await until(
    () => $("paste-status").textContent.includes("Recovered 1 unique key"),
    "initial paste recovery",
  );
  const initialPasteStatus = $("paste-status").textContent;
  const initialResultsSnapshot = [...controller.state.results];
  assert.equal(workerCalls.length, 1);

  // Drop a 1,000-line plain-text file with zero valid mfkey32 entries
  const invalidText = Array.from({ length: 1000 }, (_, i) => `Not a log line ${i + 1}`).join("\n");
  const invalidBytes = new TextEncoder().encode(invalidText);
  await controller.runLogFileRecovery({
    name: "notes.txt",
    size: invalidBytes.length,
    arrayBuffer: async () => invalidBytes.buffer,
  });

  assert.match($("file-status").textContent, /No valid mfkey32/i);
  assert.match($("file-status").className, /\bwarn\b/);
  assert.equal($("paste-log").value, validLine);
  assert.equal($("paste-status").textContent, initialPasteStatus);
  assert.deepEqual(controller.state.results, initialResultsSnapshot);
  assert.equal(workerCalls.length, 1);
});

test("solveEntries batches consecutive invalid lines into a single table render", async () => {
  const validLine = makeLogLine(
    0,
    "A",
    "A0A1A2A3A4A5",
    0x11111111,
    0x01020304,
    0x10101010,
    0x05060708,
    0x20202020,
  );
  const { window, $, controller } = await openNfcPage({
    serial: false,
    customSolve: () => ({ key: "A0A1A2A3A4A5", timedOut: false }),
  });

  const getRenderCount = spyRenderCount(window, $("results-body"));

  // Upload a mixed file: 500 invalid lines followed by 1 valid line
  const mixedLines = [
    ...Array.from({ length: 500 }, (_, i) => `corrupt line ${i + 1}`),
    validLine,
  ].join("\n");
  const mixedBytes = new TextEncoder().encode(mixedLines);
  await controller.runLogFileRecovery({
    name: "mixed.mfkey32.log",
    size: mixedBytes.length,
    arrayBuffer: async () => mixedBytes.buffer,
  });

  assert.match($("file-status").textContent, /Recovered 1 unique key/);
  assert.equal($("results-body").querySelectorAll("tr").length, 501);
  // 1 initial clear + 1 batched render for 500 invalid rows + solving row + 1 post-solve render = 3
  assert.equal(getRenderCount(), 1, "500 invalid lines must not trigger 500 table rebuilds");
  assert.equal($("progress-bar").getAttribute("aria-valuenow"), "100");
});

test("cancelling a 200-entry batch renders the cancelled remainder in one pass", async () => {
  const validLine = makeLogLine(
    0,
    "A",
    "A0A1A2A3A4A5",
    0x11111111,
    0x01020304,
    0x10101010,
    0x05060708,
    0x20202020,
  );
  const { window, $, workerCalls } = await openNfcPage({
    serial: false,
    workerDelayMs: 400,
    customSolve: () => ({ key: "A0A1A2A3A4A5", timedOut: false }),
  });

  const getRenderCount = spyRenderCount(window, $("results-body"));

  $("paste-log").value = Array.from({ length: 200 }, () => validLine).join("\n");
  $("paste-form").dispatchEvent(new window.Event("submit", { bubbles: true, cancelable: true }));

  await until(() => !$("cancel-btn").hidden, "cancel button visible");
  $("cancel-btn").click();
  await until(() => $("cancel-btn").hidden, "cancel button hidden after cancel");

  assert.match($("paste-status").textContent, /cancelled/i);
  assert.equal(workerCalls.length, 1, "worker must stop after the active entry");
  const rows = [...$("results-body").querySelectorAll("tr")];
  assert.equal(rows.length, 200);
  assert.ok(
    rows.every((row) => row.textContent.includes("Cancelled")),
    "all 200 entries should be marked Cancelled",
  );
  // 1 initial clear + 1 start entry 0 + 1 single render for all 200 cancelled rows = 3
  assert.equal(getRenderCount(), 1, "cancelling 200 entries must render remainder once");
});

test("/nfc/ #confirm-dialog preserves static markup, focuses Cancel, traps Tab/Shift+Tab, and dismisses on Escape/backdrop", async () => {
  const line = makeLogLine(
    0,
    "A",
    "A0A1A2A3A4A5",
    0x11111111,
    0x01020304,
    0x10101010,
    0x05060708,
    0x20202020,
  );
  const { window, $, flipper } = await openNfcPage({
    serial: true,
    seed: (f) => {
      f.dirs.add("/ext/nfc");
      f.dirs.add("/ext/nfc/assets");
      f.files.set("/ext/nfc/.mfkey32.log", new TextEncoder().encode(`${line}\n`));
    },
    customSolve: () => ({ key: "A0A1A2A3A4A5", timedOut: false }),
  });
  const doc = window.document;

  $("connect").click();
  await until(() => !$("connected-bar").hidden && !$("recover-btn").disabled, "device connected");
  $("recover-btn").click();
  await until(() => !$("clear-log-btn").hidden, "clear-log button shown");

  // 1. Open dialog -> static heading, both <code> paths, and "Delete log" label preserved
  $("clear-log-btn").focus();
  $("clear-log-btn").click();
  assert.equal($("confirm-dialog").open, true);
  assert.equal($("confirm-title").textContent, "Clear .mfkey32.log?");
  const codePaths = [...$("confirm-message").querySelectorAll("code")].map((c) => c.textContent);
  assert.deepEqual(codePaths, [
    "/ext/nfc/.mfkey32.log",
    "/ext/nfc/assets/mf_classic_dict_user.nfc",
  ]);
  assert.equal($("confirm-ok").textContent, "Delete log");
  assert.equal(doc.activeElement, $("confirm-cancel"), "Cancel receives initial focus");

  // 2. Shift+Tab and Tab wrap inside dialog
  const shiftTab = new window.KeyboardEvent("keydown", {
    key: "Tab",
    shiftKey: true,
    bubbles: true,
    cancelable: true,
  });
  $("confirm-dialog").dispatchEvent(shiftTab);
  assert.equal(shiftTab.defaultPrevented, true);
  assert.equal(doc.activeElement, $("confirm-ok"));

  const fwdTab = new window.KeyboardEvent("keydown", {
    key: "Tab",
    bubbles: true,
    cancelable: true,
  });
  $("confirm-dialog").dispatchEvent(fwdTab);
  assert.equal(fwdTab.defaultPrevented, true);
  assert.equal(doc.activeElement, $("confirm-cancel"));

  // 3. Escape dismisses and restores focus to #clear-log-btn
  $("confirm-dialog").dispatchEvent(
    new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true, cancelable: true }),
  );
  await until(() => !$("confirm-dialog").open, "dialog closed on Escape");
  assert.equal(doc.activeElement, $("clear-log-btn"));
  assert.equal(flipper.files.has("/ext/nfc/.mfkey32.log"), true);

  // 4. Backdrop click dismisses and restores focus to #clear-log-btn
  $("clear-log-btn").focus();
  $("clear-log-btn").click();
  assert.equal($("confirm-dialog").open, true);
  $("confirm-dialog").dispatchEvent(new window.MouseEvent("click", { bubbles: true }));
  await until(() => !$("confirm-dialog").open, "dialog closed on backdrop click");
  assert.equal(doc.activeElement, $("clear-log-btn"));
  assert.equal(flipper.files.has("/ext/nfc/.mfkey32.log"), true);
});

test("starting recovery from #paste-solve-btn, #manual-solve-btn, or #recover-btn moves focus to #cancel-btn and restores it on completion or cancel", async () => {
  const validLine = makeLogLine(
    0,
    "A",
    "A0A1A2A3A4A5",
    0x11111111,
    0x01020304,
    0x10101010,
    0x05060708,
    0x20202020,
  );

  // 1. #paste-solve-btn: completion restores focus to #paste-solve-btn; cancel also restores focus to #paste-solve-btn
  {
    const { window, $ } = await openNfcPage({
      serial: false,
      workerDelayMs: 60,
      customSolve: () => ({ key: "A0A1A2A3A4A5", timedOut: false }),
    });
    const doc = window.document;

    $("paste-log").value = validLine;
    $("paste-solve-btn").focus();
    assert.equal(doc.activeElement, $("paste-solve-btn"));

    $("paste-form").dispatchEvent(new window.Event("submit", { bubbles: true, cancelable: true }));
    assert.equal($("cancel-btn").hidden, false);
    assert.equal($("paste-solve-btn").disabled, true);
    assert.equal(
      doc.activeElement,
      $("cancel-btn"),
      "focus moves from #paste-solve-btn to #cancel-btn when busy",
    );

    await until(() => $("cancel-btn").hidden, "paste solve completed");
    assert.equal($("paste-solve-btn").disabled, false);
    assert.equal(
      doc.activeElement,
      $("paste-solve-btn"),
      "focus returns to #paste-solve-btn after completion",
    );

    // Cancel flow from #paste-solve-btn
    $("paste-form").dispatchEvent(new window.Event("submit", { bubbles: true, cancelable: true }));
    assert.equal(doc.activeElement, $("cancel-btn"));
    $("cancel-btn").click();
    await until(() => $("cancel-btn").hidden, "paste solve cancelled");
    assert.equal(
      doc.activeElement,
      $("paste-solve-btn"),
      "focus returns to #paste-solve-btn after cancel",
    );
  }

  // 2. #manual-solve-btn: completion and cancel restore focus to #manual-solve-btn
  {
    const { window, $ } = await openNfcPage({
      serial: false,
      workerDelayMs: 60,
      customSolve: () => ({ key: "A0A1A2A3A4A5", timedOut: false }),
    });
    const doc = window.document;

    $("m-cuid").value = "1a2b3c4d";
    $("m-nt0").value = "01020304";
    $("m-nr0").value = "11223344";
    $("m-ar0").value = "55667788";
    $("m-nt1").value = "99aabbcc";
    $("m-nr1").value = "ddeeff00";
    $("m-ar1").value = "12345678";

    $("manual-solve-btn").focus();
    assert.equal(doc.activeElement, $("manual-solve-btn"));

    $("manual-form").dispatchEvent(new window.Event("submit", { bubbles: true, cancelable: true }));
    assert.equal($("cancel-btn").hidden, false);
    assert.equal($("manual-solve-btn").disabled, true);
    assert.equal(
      doc.activeElement,
      $("cancel-btn"),
      "focus moves from #manual-solve-btn to #cancel-btn when busy",
    );

    await until(() => $("cancel-btn").hidden, "manual solve completed");
    assert.equal($("manual-solve-btn").disabled, false);
    assert.equal(
      doc.activeElement,
      $("manual-solve-btn"),
      "focus returns to #manual-solve-btn after completion",
    );

    // Cancel flow from #manual-solve-btn
    $("manual-form").dispatchEvent(new window.Event("submit", { bubbles: true, cancelable: true }));
    assert.equal(doc.activeElement, $("cancel-btn"));
    $("cancel-btn").click();
    await until(() => $("cancel-btn").hidden, "manual solve cancelled");
    assert.equal(
      doc.activeElement,
      $("manual-solve-btn"),
      "focus returns to #manual-solve-btn after cancel",
    );
  }

  // 3. #recover-btn (USB): moves focus to #cancel-btn and restores to #recover-btn on completion and cancel
  {
    const { window, $ } = await openNfcPage({
      serial: true,
      workerDelayMs: 60,
      seed: (f) => {
        f.dirs.add("/ext/nfc");
        f.dirs.add("/ext/nfc/assets");
        f.files.set("/ext/nfc/.mfkey32.log", new TextEncoder().encode(`${validLine}\n`));
      },
      customSolve: () => ({ key: "A0A1A2A3A4A5", timedOut: false }),
    });
    const doc = window.document;

    $("connect").click();
    await until(() => !$("connected-bar").hidden && !$("recover-btn").disabled, "USB connected");

    $("recover-btn").focus();
    assert.equal(doc.activeElement, $("recover-btn"));
    $("recover-btn").click();
    assert.equal($("cancel-btn").hidden, false);
    assert.equal($("recover-btn").disabled, true);
    assert.equal(
      doc.activeElement,
      $("cancel-btn"),
      "focus moves from #recover-btn to #cancel-btn when busy",
    );

    await until(() => $("cancel-btn").hidden, "USB recovery completed");
    assert.equal($("recover-btn").disabled, false);
    assert.equal(
      doc.activeElement,
      $("recover-btn"),
      "focus returns to #recover-btn after completion",
    );

    // Cancel flow from #recover-btn
    $("recover-btn").click();
    assert.equal(doc.activeElement, $("cancel-btn"));
    $("cancel-btn").click();
    await until(() => $("cancel-btn").hidden, "USB recovery cancelled");
    assert.equal(doc.activeElement, $("recover-btn"), "focus returns to #recover-btn after cancel");
  }
});

test("submitting #manual-form from an input keeps focus in place, user focus moves are not stolen, and mid-solve USB disconnect falls back safely", async () => {
  const validLine = makeLogLine(
    0,
    "A",
    "A0A1A2A3A4A5",
    0x11111111,
    0x01020304,
    0x10101010,
    0x05060708,
    0x20202020,
  );

  // 1. Submitting #manual-form while focused on an input keeps focus on that input
  {
    const { window, $ } = await openNfcPage({
      serial: false,
      workerDelayMs: 60,
      customSolve: () => ({ key: "A0A1A2A3A4A5", timedOut: false }),
    });
    const doc = window.document;

    $("m-cuid").value = "1a2b3c4d";
    $("m-nt0").value = "01020304";
    $("m-nr0").value = "11223344";
    $("m-ar0").value = "55667788";
    $("m-nt1").value = "99aabbcc";
    $("m-nr1").value = "ddeeff00";
    $("m-ar1").value = "12345678";

    $("m-ar1").focus();
    assert.equal(doc.activeElement, $("m-ar1"));
    $("manual-form").dispatchEvent(new window.Event("submit", { bubbles: true, cancelable: true }));
    assert.equal($("cancel-btn").hidden, false);
    assert.equal(
      doc.activeElement,
      $("m-ar1"),
      "focus stays on #m-ar1 while busy instead of jumping to #cancel-btn",
    );

    await until(() => $("cancel-btn").hidden, "manual input submit completed");
    assert.equal(doc.activeElement, $("m-ar1"), "focus remains on #m-ar1 after completion");
  }

  // 2. If user moves focus to another enabled control mid-solve, completion does not steal it
  {
    const { window, $ } = await openNfcPage({
      serial: false,
      workerDelayMs: 60,
      customSolve: () => ({ key: "A0A1A2A3A4A5", timedOut: false }),
    });
    const doc = window.document;

    $("paste-log").value = validLine;
    $("paste-solve-btn").focus();
    $("paste-form").dispatchEvent(new window.Event("submit", { bubbles: true, cancelable: true }));
    assert.equal(doc.activeElement, $("cancel-btn"));

    $("timeout-sec").focus();
    assert.equal(doc.activeElement, $("timeout-sec"));

    await until(() => $("cancel-btn").hidden, "paste solve finished after focus move");
    assert.equal(
      doc.activeElement,
      $("timeout-sec"),
      "completion must not steal focus from #timeout-sec",
    );
  }

  // 3. Mid-solve USB disconnect while #cancel-btn is focused falls back safely when #recover-btn stays disabled
  {
    const { window, $, controller } = await openNfcPage({
      serial: true,
      workerDelayMs: 120,
      seed: (f) => {
        f.dirs.add("/ext/nfc");
        f.files.set("/ext/nfc/.mfkey32.log", new TextEncoder().encode(`${validLine}\n`));
      },
      customSolve: () => ({ key: "A0A1A2A3A4A5", timedOut: false }),
    });
    const doc = window.document;

    $("connect").click();
    await until(() => !$("connected-bar").hidden && !$("recover-btn").disabled, "USB connected");

    $("recover-btn").focus();
    $("recover-btn").click();
    assert.equal($("cancel-btn").hidden, false);
    assert.equal(doc.activeElement, $("cancel-btn"));

    // Simulate an unexpected USB disconnect mid-solve (without clicking #disconnect)
    await controller.conn.disconnect({ manual: false, reason: "unexpected" });
    await until(() => $("cancel-btn").hidden, "USB recovery finished after disconnect");

    assert.equal($("recover-btn").disabled, true);
    assert.notEqual(
      doc.activeElement,
      doc.body,
      "focus must not drop to document.body after mid-solve USB disconnect",
    );
    assert.equal(doc.activeElement, $("manual-solve-btn"));
    assert.equal(doc.activeElement.disabled, false);
    assert.equal(doc.activeElement.hidden, false);
  }
});

test("unsupported browsers hide #save-flipper-btn and promote #download-dict-btn as primary", async () => {
  const line = makeLogLine(
    0,
    "A",
    "A0A1A2A3A4A5",
    0x11111111,
    0x01020304,
    0x10101010,
    0x05060708,
    0x20202020,
  );
  const { window, $ } = await openNfcPage({
    serial: false,
    customSolve: () => ({ key: "A0A1A2A3A4A5", timedOut: false }),
  });

  $("paste-log").value = `${line}\n`;
  $("paste-form").dispatchEvent(new window.Event("submit", { bubbles: true, cancelable: true }));
  await until(
    () => $("paste-status").textContent.includes("Recovered 1 unique key"),
    "offline recovery on unsupported browser",
  );

  assert.equal($("copy-all-btn").hidden, false);
  assert.equal($("download-dict-btn").hidden, false);
  assert.equal($("download-dict-btn").textContent, "Download dictionary");
  assert.equal($("download-dict-btn").classList.contains("primary"), true);
  assert.equal($("save-flipper-btn").hidden, true);
  assert.equal($("save-flipper-btn").disabled, true);
  assert.equal($("save-flipper-btn").classList.contains("primary"), false);
});

test("clicking #save-flipper-btn while disconnected initiates USB connect and transitions to Save to Flipper", async () => {
  const line = makeLogLine(
    0,
    "A",
    "A0A1A2A3A4A5",
    0x11111111,
    0x01020304,
    0x10101010,
    0x05060708,
    0x20202020,
  );
  let requestPortCalls = 0;
  let flipperRef;

  const { window, $, flipper } = await openNfcPage({
    serial: true,
    customSolve: () => ({ key: "A0A1A2A3A4A5", timedOut: false }),
    requestPortImpl: async () => {
      requestPortCalls++;
      return fakePort(flipperRef);
    },
  });
  flipperRef = flipper;

  $("paste-log").value = `${line}\n`;
  $("paste-form").dispatchEvent(new window.Event("submit", { bubbles: true, cancelable: true }));
  await until(
    () => $("paste-status").textContent.includes("Recovered 1 unique key"),
    "offline recovery done",
  );

  assert.equal($("save-flipper-btn").textContent, "Connect Flipper to save");
  assert.equal($("save-flipper-btn").disabled, false);
  assert.equal($("save-flipper-btn").classList.contains("primary"), false);
  assert.equal($("download-dict-btn").classList.contains("primary"), true);

  // Clicking Connect Flipper to save triggers USB connect without immediately writing the dictionary
  $("save-flipper-btn").click();
  await until(
    () =>
      !$("connected-bar").hidden &&
      $("save-flipper-btn").textContent === "Save to Flipper" &&
      !$("save-flipper-btn").disabled,
    "connected from results action bar",
  );

  assert.equal(requestPortCalls, 1);
  assert.equal($("save-flipper-btn").classList.contains("primary"), true);
  assert.equal($("download-dict-btn").classList.contains("primary"), false);
  assert.equal(
    flipper.files.has("/ext/nfc/assets/mf_classic_dict_user.nfc"),
    false,
    "connecting from results bar must not write dictionary before user clicks Save to Flipper",
  );
});

test("connected Flipper without SD card keeps Download dictionary primary, disables Save to Flipper with tooltip, and guards saveResultsToFlipper()", async () => {
  const line = makeLogLine(
    0,
    "A",
    "A0A1A2A3A4A5",
    0x11111111,
    0x01020304,
    0x10101010,
    0x05060708,
    0x20202020,
  );
  const { window, $, flipper, controller } = await openNfcPage({
    serial: true,
    flipperOpts: { sd: false },
    customSolve: () => ({ key: "A0A1A2A3A4A5", timedOut: false }),
  });
  const doc = window.document;

  $("paste-log").value = `${line}\n`;
  $("paste-form").dispatchEvent(new window.Event("submit", { bubbles: true, cancelable: true }));
  await until(
    () => $("paste-status").textContent.includes("Recovered 1 unique key"),
    "offline recovery done",
  );

  // Focus Connect Flipper to save and click it to connect to a Flipper with no SD card
  $("save-flipper-btn").focus();
  $("save-flipper-btn").click();
  await until(() => !$("connected-bar").hidden, "connected without SD card");

  assert.equal(controller.state.device?.sdPresent, false);
  assert.equal($("download-dict-btn").classList.contains("primary"), true);
  assert.equal($("save-flipper-btn").hidden, false);
  assert.equal($("save-flipper-btn").disabled, true);
  assert.equal($("save-flipper-btn").classList.contains("primary"), false);
  assert.equal($("save-flipper-btn").textContent, "Save to Flipper");
  assert.match($("save-flipper-btn").title, /SD card/i);
  assert.notEqual(
    doc.activeElement,
    doc.body,
    "focus must transfer safely when #save-flipper-btn disables due to missing SD card",
  );
  assert.equal(doc.activeElement, $("download-dict-btn"));

  // Calling saveResultsToFlipper() directly must guard against missing SD card without RPC writes
  const receivedBefore = flipper.received.length;
  await controller.saveResultsToFlipper();
  assert.equal(
    flipper.received.length,
    receivedBefore,
    "no storage RPCs should be sent when SD card is absent",
  );
  assert.match($("results-status").textContent, /SD card/i);
});
