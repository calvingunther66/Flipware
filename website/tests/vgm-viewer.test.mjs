// Tests for /vgm/ WebSerial USB Display Viewer and its wire protocol codec.
import { test } from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { JSDOM } from "jsdom";

import {
  MAGIC0,
  MAGIC1,
  MSG_HELLO,
  MSG_ROW,
  MSG_FRAME,
  MSG_REFRESH,
  MSG_KEY,
  MSG_CLICK,
  MSG_WHEEL,
  MSG_TEXT,
  TEXT_MAX,
  CAP_TEXT,
  CAP_BUTTONS,
  USB_DISPLAY_KEY,
  VgmStreamParser,
  encodeRefresh,
  encodeKey,
  encodeClick,
  encodeWheel,
  encodeText,
  mapKeyboardEvent,
  mapTextEvent,
  mapPointerToFramebuffer,
} from "../public/js/vgm-protocol.js";

const here = path.dirname(fileURLToPath(import.meta.url));
const vgmHtml = fs.readFileSync(path.join(here, "../public/vgm/index.html"), "utf8");

function makeDeviceFrame(type, payload) {
  const out = new Uint8Array(5 + payload.length);
  out[0] = MAGIC0;
  out[1] = MAGIC1;
  out[2] = type;
  out[3] = payload.length & 0xff;
  out[4] = (payload.length >> 8) & 0xff;
  out.set(payload, 5);
  return out;
}

function makeHelloFrame(w, h, paletteRgb, trailer = []) {
  const count = paletteRgb.length / 3;
  const payload = new Uint8Array(6 + paletteRgb.length + trailer.length);
  payload.set(trailer, 6 + paletteRgb.length);
  payload[0] = w & 0xff;
  payload[1] = (w >> 8) & 0xff;
  payload[2] = h & 0xff;
  payload[3] = (h >> 8) & 0xff;
  payload[4] = count & 0xff;
  payload[5] = (count >> 8) & 0xff;
  payload.set(paletteRgb, 6);
  return makeDeviceFrame(MSG_HELLO, payload);
}

function makeRowFrame(y, rlePairs) {
  const payload = new Uint8Array(2 + rlePairs.length);
  payload[0] = y & 0xff;
  payload[1] = (y >> 8) & 0xff;
  payload.set(rlePairs, 2);
  return makeDeviceFrame(MSG_ROW, payload);
}

function makeFrameMarker(seq) {
  return makeDeviceFrame(MSG_FRAME, new Uint8Array([seq & 0xff, (seq >> 8) & 0xff]));
}

test("vgm-protocol: encodes REFRESH, KEY, CLICK, and WHEEL packets accurately", () => {
  assert.deepEqual([...encodeRefresh()], [0xa5, 0x5a, MSG_REFRESH, 0x00, 0x00]);
  assert.deepEqual(
    [...encodeKey(USB_DISPLAY_KEY.ENTER, false)],
    [0xa5, 0x5a, MSG_KEY, 0x02, 0x00, 5, 0],
  );
  assert.deepEqual(
    [...encodeKey(USB_DISPLAY_KEY.ENTER, true)],
    [0xa5, 0x5a, MSG_KEY, 0x02, 0x00, 5, 1],
  );
  assert.deepEqual(
    [...encodeClick(300, 200, 0)],
    [0xa5, 0x5a, MSG_CLICK, 0x05, 0x00, 0x2c, 0x01, 0xc8, 0x00, 0x00],
  );
  assert.deepEqual([...encodeWheel(1)], [0xa5, 0x5a, MSG_WHEEL, 0x01, 0x00, 0x01]);
  assert.deepEqual([...encodeWheel(-1)], [0xa5, 0x5a, MSG_WHEEL, 0x01, 0x00, 0xff]);
});

test("vgm-protocol: parses HELLO, RLE ROW, and FRAME across split chunks and resyncs after garbage", () => {
  const events = [];
  const parser = new VgmStreamParser({
    onHello: (info) => events.push(["hello", info.width, info.height, info.paletteCount]),
    onFrame: (info) => events.push(["frame", info.seq, info.width, info.height]),
  });

  // 4x2 framebuffer, 2 palette colors: #ff8c24 (index 0) and #1c1c1a (index 1)
  const hello = makeHelloFrame(4, 2, [0xff, 0x8c, 0x24, 0x1c, 0x1c, 0x1a]);
  const row0 = makeRowFrame(0, [2, 0, 2, 1]);
  const row1 = makeRowFrame(1, [4, 1]);
  const frame = makeFrameMarker(7);

  const garbage = new Uint8Array([0x00, 0xa5, 0x01, 0x99]);
  const stream = new Uint8Array(
    garbage.length + hello.length + row0.length + row1.length + frame.length,
  );
  let off = 0;
  for (const part of [garbage, hello, row0, row1, frame]) {
    stream.set(part, off);
    off += part.length;
  }

  // Feed 3 bytes at a time to verify arbitrary chunk boundary reassembly.
  for (let i = 0; i < stream.length; i += 3) {
    parser.feed(stream.subarray(i, Math.min(stream.length, i + 3)));
  }

  assert.deepEqual(events, [
    ["hello", 4, 2, 2],
    ["frame", 7, 4, 2],
  ]);

  // Row 0: pixels 0,1 = #ff8c24, pixels 2,3 = #1c1c1a
  assert.deepEqual(
    [...parser.rgba.slice(0, 16)],
    [
      0xff, 0x8c, 0x24, 0xff, 0xff, 0x8c, 0x24, 0xff, 0x1c, 0x1c, 0x1a, 0xff, 0x1c, 0x1c, 0x1a,
      0xff,
    ],
  );
  // Row 1: all 4 pixels = #1c1c1a
  assert.deepEqual([...parser.rgba.slice(16, 20)], [0x1c, 0x1c, 0x1a, 0xff]);
});

test("vgm-protocol: maps keyboard events and pointer coordinates cleanly", () => {
  assert.deepEqual(mapKeyboardEvent({ key: "ArrowUp" }), {
    key: USB_DISPLAY_KEY.UP,
    longPress: false,
  });
  assert.deepEqual(mapKeyboardEvent({ key: "Tab", shiftKey: false }), {
    key: USB_DISPLAY_KEY.TAB,
    longPress: false,
  });
  assert.deepEqual(mapKeyboardEvent({ key: "Tab", shiftKey: true }), {
    key: USB_DISPLAY_KEY.SHIFT_TAB,
    longPress: false,
  });
  assert.deepEqual(mapKeyboardEvent({ key: "Escape" }), {
    key: USB_DISPLAY_KEY.ESC,
    longPress: false,
  });
  assert.deepEqual(mapKeyboardEvent({ key: "Backspace" }), {
    key: USB_DISPLAY_KEY.BACKSPACE,
    longPress: false,
  });
  assert.equal(mapKeyboardEvent({ key: "ArrowUp", ctrlKey: true }), null);
  assert.equal(mapKeyboardEvent({ key: "a" }), null);

  const rect = { left: 100, top: 50, width: 640, height: 480 };
  assert.deepEqual(mapPointerToFramebuffer(100, 50, rect, 320, 240), { x: 0, y: 0 });
  assert.deepEqual(mapPointerToFramebuffer(420, 290, rect, 320, 240), { x: 160, y: 120 });
  assert.deepEqual(mapPointerToFramebuffer(900, 900, rect, 320, 240), { x: 319, y: 239 });
});

test("vgm-protocol: encodes typed text and maps it from key presses", () => {
  assert.deepEqual([...encodeText("a~")], [0xa5, 0x5a, MSG_TEXT, 0x02, 0x00, 0x61, 0x7e]);
  assert.equal(encodeText("é\n"), null);
  // The firmware's receive buffer is 64 bytes, header included.
  assert.equal(encodeText("x".repeat(200)).length, 5 + TEXT_MAX);
  assert.equal(5 + TEXT_MAX, 64);

  assert.equal(mapTextEvent({ key: "a" }), "a");
  assert.equal(mapTextEvent({ key: " " }), " ");
  assert.equal(mapTextEvent({ key: "Q", shiftKey: true }), "Q");
  assert.equal(mapTextEvent({ key: "c", ctrlKey: true }), null);
  assert.equal(mapTextEvent({ key: "c", metaKey: true }), null);
  assert.equal(mapTextEvent({ key: "a", isComposing: true }), null);
  for (const key of ["Shift", "F5", "ArrowUp", "é", "Dead"])
    assert.equal(mapTextEvent({ key }), null);
  const altGr = {
    key: "@",
    ctrlKey: true,
    altKey: true,
    getModifierState: (m) => m === "AltGraph",
  };
  assert.equal(mapTextEvent(altGr), "@");
  assert.equal(mapTextEvent({ ...altGr, getModifierState: () => false }), null);

  // Shift holds a key, except for Tab, where it goes back.
  assert.deepEqual(mapKeyboardEvent({ key: "Escape", shiftKey: true }), {
    key: USB_DISPLAY_KEY.ESC,
    longPress: true,
  });
});

test("vgm-protocol: reads HELLO's optional version and caps", () => {
  const parser = new VgmStreamParser();
  parser.feed(makeHelloFrame(4, 2, [1, 2, 3], [1, CAP_TEXT | CAP_BUTTONS, 0]));
  assert.deepEqual([parser.version, parser.caps, parser.paletteCount], [1, 3, 1]);
  parser.feed(makeHelloFrame(4, 2, [1, 2, 3]));
  assert.deepEqual([parser.version, parser.caps], [0, 0]);
});

test("/vgm/ sends typed text and the other mouse buttons only to firmware that takes them", async () => {
  const written = [];
  let push;
  const mockPort = {
    async open() {},
    async setSignals() {},
    async close() {},
    readable: {
      getReader: () => ({
        read: () => new Promise((resolve) => (push = (value) => resolve({ value, done: false }))),
        async cancel() {},
        releaseLock() {},
      }),
    },
    writable: {
      getWriter: () => ({ write: async (bytes) => written.push([...bytes]), releaseLock() {} }),
    },
  };
  const { window, $ } = await openVgmPage({
    serial: { requestPort: async () => mockPort, addEventListener() {} },
  });
  $("btn-connect").click();
  await new Promise((r) => setTimeout(r, 20));
  const canvas = $("vgm-canvas");
  const act = () => {
    written.length = 0;
    const key = new window.KeyboardEvent("keydown", { key: "h", cancelable: true });
    canvas.dispatchEvent(key);
    const at = { clientX: 320, clientY: 240, button: 2, cancelable: true };
    canvas.dispatchEvent(new window.MouseEvent("auxclick", at));
    const menu = new window.MouseEvent("contextmenu", at);
    canvas.dispatchEvent(menu);
    return [key.defaultPrevented, menu.defaultPrevented];
  };

  push(makeHelloFrame(320, 240, [0, 0, 0]));
  await new Promise((r) => setTimeout(r, 5));
  $("btn-capture-keys").click();
  assert.deepEqual(act(), [false, false]);
  assert.deepEqual(written, []);

  push(makeHelloFrame(320, 240, [0, 0, 0], [1, CAP_TEXT | CAP_BUTTONS, 0]));
  await new Promise((r) => setTimeout(r, 5));
  assert.deepEqual(act(), [true, true]);
  assert.deepEqual(written, [[...encodeText("h")], [...encodeClick(160, 120, 2)]]);
});

async function openVgmPage({ serial, releases = [], fetchImpl } = {}) {
  const dom = new JSDOM(vgmHtml, { url: "https://flipware-fw.dev/vgm/" });
  const { window } = dom;
  const putImageCalls = [];
  const imageDataCopySizes = [];
  const canvasEl = window.document.getElementById("vgm-canvas");
  canvasEl.getContext = () => ({
    createImageData: (w, h) => {
      const data = new Uint8ClampedArray(w * h * 4);
      const origSet = data.set.bind(data);
      data.set = (arr, offset = 0) => {
        imageDataCopySizes.push({ length: arr.length, offset });
        return origSet(arr, offset);
      };
      return { width: w, height: h, data };
    },
    putImageData: (img, x, y, dirtyX, dirtyY, dirtyWidth, dirtyHeight) =>
      putImageCalls.push({
        width: img.width,
        height: img.height,
        x,
        y,
        dirtyX,
        dirtyY,
        dirtyWidth,
        dirtyHeight,
      }),
  });
  canvasEl.getBoundingClientRect = () => ({ left: 0, top: 0, width: 640, height: 480 });

  if (serial !== undefined) {
    Object.defineProperty(window.navigator, "serial", { value: serial, configurable: true });
  } else {
    delete window.navigator.serial;
  }

  Object.defineProperty(globalThis, "navigator", {
    value: window.navigator,
    configurable: true,
    writable: true,
  });
  const fetchCalls = [];
  Object.assign(globalThis, {
    window,
    document: window.document,
    location: window.location,
    fetch:
      fetchImpl ||
      (async (url) => {
        fetchCalls.push(String(url));
        if (url === "/api/releases?view=vgm") return Response.json({ releases });
        return new Response("{}", { status: 404 });
      }),
  });

  await import(`../public/js/vgm-page.js?${Math.random()}`);
  const $ = (id) => window.document.getElementById(id);
  return { window, $, putImageCalls, imageDataCopySizes, fetchCalls };
}

test("/vgm/ shows compatibility warning without throwing in browsers lacking Web Serial", async () => {
  const { $ } = await openVgmPage({ serial: undefined });
  assert.equal($("unsupported").hidden, false);
  assert.equal($("btn-connect").disabled, true);
  assert.equal($("btn-refresh").disabled, true);
  assert.match($("connection-status").textContent, /Web Serial unavailable/);
});

test("/vgm/ connects via Web Serial, renders frames, and forwards CLICK, WHEEL, KEY, and REFRESH", async () => {
  const written = [];
  const signals = [];
  let pushChunk;
  let closeStream;

  const mockPort = {
    async open() {},
    async setSignals(s) {
      signals.push(s);
    },
    async close() {},
    readable: {
      getReader() {
        return {
          read() {
            return new Promise((resolve) => {
              pushChunk = (value) => resolve({ value, done: false });
              closeStream = () => resolve({ value: undefined, done: true });
            });
          },
          async cancel() {
            closeStream?.();
          },
          releaseLock() {},
        };
      },
    },
    writable: {
      getWriter() {
        return {
          async write(bytes) {
            written.push([...bytes]);
          },
          releaseLock() {},
        };
      },
    },
  };

  const mockSerial = {
    async requestPort() {
      return mockPort;
    },
    addEventListener() {},
  };

  const { window, $, putImageCalls, fetchCalls } = await openVgmPage({
    serial: mockSerial,
    releases: [
      {
        tag: "flpw-003",
        assets: [
          {
            name: "flipware-vgm-flpw-003.uf2",
            url: "https://github.com/calvingunther66/Flipware/releases/download/flpw-003/flipware-vgm-flpw-003.uf2",
          },
        ],
      },
    ],
  });

  assert.equal($("unsupported").hidden, true);
  $("btn-connect").click();
  await new Promise((r) => setTimeout(r, 20));

  // Asserted DTR and sent initial REFRESH
  assert.deepEqual(signals, [{ dataTerminalReady: true, requestToSend: true }]);
  assert.deepEqual(written[0], [...encodeRefresh()]);

  // Feed HELLO + ROW + FRAME
  const hello = makeHelloFrame(320, 240, [0xd8, 0xdc, 0xc8, 0x1c, 0x1c, 0x1a]);
  const row = makeRowFrame(0, [200, 0, 120, 1]);
  const frame = makeFrameMarker(1);
  const packet = new Uint8Array(hello.length + row.length + frame.length);
  packet.set(hello, 0);
  packet.set(row, hello.length);
  packet.set(frame, hello.length + row.length);
  pushChunk(packet);
  await new Promise((r) => setTimeout(r, 20));

  assert.equal(putImageCalls.length, 1);
  assert.equal(putImageCalls[0].width, 320);
  assert.equal(putImageCalls[0].height, 240);
  assert.equal($("vgm-overlay").hidden, true);
  assert.match($("connection-status").textContent, /Connected: Flipware VGM \(320×240/);

  // Subsequent frames after >=500ms update non-live #vgm-fps without mutating #connection-status
  const statusBeforeFrames = $("connection-status").textContent;
  assert.equal($("vgm-fps").getAttribute("aria-live"), null, "#vgm-fps must not be a live region");
  assert.equal($("vgm-fps").getAttribute("role"), null, "#vgm-fps must not have a live role");
  let statusMutated = false;
  const statusObserver = new window.MutationObserver(() => {
    statusMutated = true;
  });
  statusObserver.observe($("connection-status"), {
    childList: true,
    characterData: true,
    subtree: true,
  });

  await new Promise((r) => setTimeout(r, 520));
  pushChunk(makeFrameMarker(2));
  await new Promise((r) => setTimeout(r, 20));
  statusObserver.disconnect();
  assert.equal(statusMutated, false, "onFrame must not mutate #connection-status");
  assert.equal($("connection-status").textContent, statusBeforeFrames);
  assert.match($("vgm-fps").textContent, /\d+ FPS/);

  // Send CLICK, WHEEL, KEY, and REFRESH
  const canvas = $("vgm-canvas");
  canvas.dispatchEvent(new window.MouseEvent("click", { clientX: 320, clientY: 240, button: 0 }));
  assert.equal($("input-hint").getAttribute("aria-live"), null);
  await new Promise((r) => setTimeout(r, 70));
  assert.equal($("a11y-announce-polite")?.textContent, $("input-hint").textContent);
  canvas.dispatchEvent(new window.WheelEvent("wheel", { deltaY: 120 }));
  canvas.dispatchEvent(new window.KeyboardEvent("keydown", { key: "ArrowDown" }));
  $("btn-refresh").click();
  await new Promise((r) => setTimeout(r, 20));

  assert.deepEqual(written[1], [...encodeClick(160, 120, 0)]);
  assert.deepEqual(written[2], [...encodeWheel(1)]);
  assert.deepEqual(written[3], [...encodeKey(USB_DISPLAY_KEY.DOWN, false)]);
  assert.deepEqual(written[4], [...encodeRefresh()]);

  // Scale button toggles to 3x
  const btn3x = window.document.querySelector('.scale-btn[data-scale="3"]');
  btn3x.click();
  assert.equal(btn3x.getAttribute("aria-pressed"), "true");
  assert.equal(canvas.style.width, "960px");
  assert.equal(canvas.style.aspectRatio, "320 / 240");

  // UF2 download link resolved to latest release asset via ?view=vgm
  assert.deepEqual(fetchCalls, ["/api/releases?view=vgm"]);
  assert.equal(
    $("vgm-download-uf2").getAttribute("href"),
    "https://github.com/calvingunther66/Flipware/releases/download/flpw-003/flipware-vgm-flpw-003.uf2",
  );

  // Disconnect cleans up cleanly
  $("btn-disconnect").click();
  await new Promise((r) => setTimeout(r, 20));
  assert.equal($("btn-connect").hidden, false);
  assert.equal($("btn-disconnect").hidden, true);
  assert.equal($("btn-capture-keys").disabled, true);
  assert.equal($("btn-capture-keys").getAttribute("aria-pressed"), "false");
});

test("/vgm/ keeps Tab unblocked before capture, toggles capture via Enter/Space/click/button, releases on Alt+Shift+E/blur/disconnect, and syncs fullscreen aria-pressed", async () => {
  const written = [];
  let closeStream;

  const mockPort = {
    async open() {},
    async setSignals() {},
    async close() {},
    readable: {
      getReader() {
        return {
          read() {
            return new Promise((resolve) => {
              closeStream = () => resolve({ value: undefined, done: true });
            });
          },
          async cancel() {
            closeStream?.();
          },
          releaseLock() {},
        };
      },
    },
    writable: {
      getWriter() {
        return {
          async write(bytes) {
            written.push([...bytes]);
          },
          releaseLock() {},
        };
      },
    },
  };

  const mockSerial = {
    async requestPort() {
      return mockPort;
    },
    addEventListener() {},
  };

  const { window, $ } = await openVgmPage({ serial: mockSerial });
  const canvas = $("vgm-canvas");
  const btnCapture = $("btn-capture-keys");
  const btnFullscreen = $("btn-fullscreen");
  const inputHint = $("input-hint");

  // Initial ARIA attributes
  assert.equal(canvas.getAttribute("aria-describedby"), "input-hint");
  assert.equal(btnCapture.disabled, true);
  assert.equal(btnCapture.getAttribute("aria-pressed"), "false");
  assert.equal(btnFullscreen.getAttribute("aria-pressed"), "false");
  assert.equal(btnFullscreen.textContent.trim(), "Fullscreen");

  // Connect
  $("btn-connect").click();
  await new Promise((r) => setTimeout(r, 20));
  assert.equal(written.length, 1); // initial REFRESH
  assert.equal(btnCapture.disabled, false);
  assert.equal(btnCapture.getAttribute("aria-pressed"), "false");
  assert.match(inputHint.textContent, /Alt\+Shift\+E/);

  // Before capture: Tab, Shift+Tab, and Escape are not prevented and not forwarded
  const tabBefore = new window.KeyboardEvent("keydown", { key: "Tab", cancelable: true });
  canvas.dispatchEvent(tabBefore);
  assert.equal(tabBefore.defaultPrevented, false);

  const shiftTabBefore = new window.KeyboardEvent("keydown", {
    key: "Tab",
    shiftKey: true,
    cancelable: true,
  });
  canvas.dispatchEvent(shiftTabBefore);
  assert.equal(shiftTabBefore.defaultPrevented, false);

  const escBefore = new window.KeyboardEvent("keydown", { key: "Escape", cancelable: true });
  canvas.dispatchEvent(escBefore);
  assert.equal(escBefore.defaultPrevented, false);
  assert.equal(written.length, 1);

  // Enter enables capture without forwarding Enter itself
  const enterEnable = new window.KeyboardEvent("keydown", { key: "Enter", cancelable: true });
  canvas.dispatchEvent(enterEnable);
  assert.equal(enterEnable.defaultPrevented, true);
  assert.equal(btnCapture.getAttribute("aria-pressed"), "true");
  assert.equal(btnCapture.classList.contains("is-active"), true);
  assert.match(inputHint.textContent, /Alt\+Shift\+E/);
  assert.equal(written.length, 1);

  // While captured: Tab is prevented and forwarded as USB_DISPLAY_KEY.TAB
  const tabCaptured = new window.KeyboardEvent("keydown", { key: "Tab", cancelable: true });
  canvas.dispatchEvent(tabCaptured);
  assert.equal(tabCaptured.defaultPrevented, true);
  assert.deepEqual(written[1], [...encodeKey(USB_DISPLAY_KEY.TAB, false)]);

  // Alt+Shift+E releases capture
  const releaseEvt = new window.KeyboardEvent("keydown", {
    key: "E",
    code: "KeyE",
    altKey: true,
    shiftKey: true,
    cancelable: true,
  });
  canvas.dispatchEvent(releaseEvt);
  assert.equal(releaseEvt.defaultPrevented, true);
  assert.equal(btnCapture.getAttribute("aria-pressed"), "false");
  assert.equal(btnCapture.classList.contains("is-active"), false);
  assert.match(inputHint.textContent, /Alt\+Shift\+E/);

  // Tab is free again after release
  const tabAfterRelease = new window.KeyboardEvent("keydown", { key: "Tab", cancelable: true });
  canvas.dispatchEvent(tabAfterRelease);
  assert.equal(tabAfterRelease.defaultPrevented, false);
  assert.equal(written.length, 2);

  // Space enables capture, and canvas blur releases capture
  const spaceEnable = new window.KeyboardEvent("keydown", {
    key: " ",
    code: "Space",
    cancelable: true,
  });
  canvas.dispatchEvent(spaceEnable);
  assert.equal(spaceEnable.defaultPrevented, true);
  assert.equal(btnCapture.getAttribute("aria-pressed"), "true");

  canvas.dispatchEvent(new window.FocusEvent("blur"));
  assert.equal(btnCapture.getAttribute("aria-pressed"), "false");

  // Capture button toggles capture on and off
  btnCapture.click();
  assert.equal(btnCapture.getAttribute("aria-pressed"), "true");
  // Blurring directly to #btn-capture-keys should not prevent clicking it to turn off
  canvas.dispatchEvent(new window.FocusEvent("blur", { relatedTarget: btnCapture }));
  btnCapture.click();
  assert.equal(btnCapture.getAttribute("aria-pressed"), "false");

  // Fullscreenchange syncs #btn-fullscreen aria-pressed and .is-active while keeping label stable
  let fakeFsEl = $("vgm-bezel");
  Object.defineProperty(window.document, "fullscreenElement", {
    get: () => fakeFsEl,
    configurable: true,
  });
  window.document.dispatchEvent(new window.Event("fullscreenchange"));
  assert.equal(btnFullscreen.getAttribute("aria-pressed"), "true");
  assert.equal(btnFullscreen.classList.contains("is-active"), true);
  assert.equal(btnFullscreen.textContent.trim(), "Fullscreen");

  fakeFsEl = null;
  window.document.dispatchEvent(new window.Event("fullscreenchange"));
  assert.equal(btnFullscreen.getAttribute("aria-pressed"), "false");
  assert.equal(btnFullscreen.classList.contains("is-active"), false);
  assert.equal(btnFullscreen.textContent.trim(), "Fullscreen");

  // Re-enable capture then disconnect: resets capture and disables toggle
  btnCapture.click();
  assert.equal(btnCapture.getAttribute("aria-pressed"), "true");
  $("btn-disconnect").click();
  await new Promise((r) => setTimeout(r, 20));
  assert.equal(btnCapture.disabled, true);
  assert.equal(btnCapture.getAttribute("aria-pressed"), "false");
});

test("/vgm/ transfers focus between #btn-connect, #btn-disconnect, and #btn-refresh without stealing unrelated focus", async () => {
  let closeStream;
  const mockPort = {
    async open() {},
    async setSignals() {},
    async close() {},
    readable: {
      getReader() {
        return {
          read() {
            return new Promise((resolve) => {
              closeStream = () => resolve({ value: undefined, done: true });
            });
          },
          async cancel() {
            closeStream?.();
          },
          releaseLock() {},
        };
      },
    },
    writable: {
      getWriter() {
        return {
          async write() {},
          releaseLock() {},
        };
      },
    },
  };

  let onSerialDisconnect;
  const mockSerial = {
    async requestPort() {
      return mockPort;
    },
    addEventListener(type, fn) {
      if (type === "disconnect") onSerialDisconnect = fn;
    },
  };

  const { window, $ } = await openVgmPage({ serial: mockSerial });
  const doc = window.document;

  // Connect transfers focus from #btn-connect to #btn-disconnect
  $("btn-connect").focus();
  $("btn-connect").click();
  await new Promise((r) => setTimeout(r, 20));
  assert.equal(
    doc.activeElement,
    $("btn-disconnect"),
    "focus transfers from #btn-connect to #btn-disconnect",
  );

  // Disconnect transfers focus from #btn-disconnect back to #btn-connect
  $("btn-disconnect").focus();
  $("btn-disconnect").click();
  await new Promise((r) => setTimeout(r, 20));
  assert.equal(
    doc.activeElement,
    $("btn-connect"),
    "focus transfers from #btn-disconnect to #btn-connect",
  );

  // Reconnect and focus #btn-refresh, then disconnect over USB -> focus moves to #btn-connect
  $("btn-connect").focus();
  $("btn-connect").click();
  await new Promise((r) => setTimeout(r, 20));
  $("btn-refresh").focus();
  onSerialDisconnect({ target: mockPort });
  await new Promise((r) => setTimeout(r, 20));
  assert.equal(
    doc.activeElement,
    $("btn-connect"),
    "focus transfers from #btn-refresh to #btn-connect on disconnect",
  );

  // Reconnect and focus #btn-capture-keys, then disconnect over USB -> focus moves to #btn-connect
  $("btn-connect").focus();
  $("btn-connect").click();
  await new Promise((r) => setTimeout(r, 20));
  $("btn-capture-keys").focus();
  onSerialDisconnect({ target: mockPort });
  await new Promise((r) => setTimeout(r, 20));
  assert.equal(
    doc.activeElement,
    $("btn-connect"),
    "focus transfers from #btn-capture-keys to #btn-connect on disconnect",
  );

  // Does not steal focus when another control is focused
  $("btn-fullscreen").focus();
  $("btn-connect").click();
  await new Promise((r) => setTimeout(r, 20));
  assert.equal(
    doc.activeElement,
    $("btn-fullscreen"),
    "focus is not stolen from unrelated control",
  );
  onSerialDisconnect({ target: mockPort });
  await new Promise((r) => setTimeout(r, 20));
  assert.equal(doc.activeElement, $("btn-fullscreen"), "focus is not stolen on disconnect either");
});

test("/vgm/ links to Flipware BOOTSEL flashing docs and shows explicit notice when no .uf2 asset is published or API fails", async () => {
  // 1. Releases exist, but none contain a .uf2 asset
  const noUf2 = await openVgmPage({
    serial: undefined,
    releases: [
      {
        tag: "flpw-002",
        assets: [
          {
            name: "flipper-z-f7-update-flpw-002.tgz",
            url: "https://github.com/calvingunther66/Flipware/releases/download/flpw-002/flipper-z-f7-update-flpw-002.tgz",
          },
        ],
      },
    ],
  });
  await new Promise((r) => setTimeout(r, 70));

  assert.equal(
    noUf2.$("vgm-update-guide").getAttribute("href"),
    "/docs/install/#install-video-game-module-firmware",
  );
  assert.equal(noUf2.$("vgm-download-uf2").getAttribute("href"), "/releases/");
  assert.equal(noUf2.$("vgm-download-uf2").textContent, "Browse releases (no .uf2 yet)");
  assert.equal(noUf2.$("vgm-uf2-status").getAttribute("role"), null);
  assert.equal(noUf2.$("vgm-uf2-status").getAttribute("aria-live"), null);
  assert.equal(noUf2.$("vgm-uf2-status").hidden, false);
  assert.match(noUf2.$("vgm-uf2-status").textContent, /No prebuilt VGM \.uf2/i);
  assert.equal(noUf2.$("a11y-announce-polite")?.textContent, noUf2.$("vgm-uf2-status").textContent);

  // 2. Release lookup fails completely (both /api/releases and GitHub API fallback fail)
  const apiFail = await openVgmPage({
    serial: undefined,
    fetchImpl: async () => new Response("error", { status: 500 }),
  });
  await new Promise((r) => setTimeout(r, 70));

  assert.equal(apiFail.$("vgm-download-uf2").getAttribute("href"), "/releases/");
  assert.equal(apiFail.$("vgm-download-uf2").textContent, "Check Releases for VGM .uf2");
  assert.equal(apiFail.$("vgm-uf2-status").getAttribute("role"), null);
  assert.equal(apiFail.$("vgm-uf2-status").getAttribute("aria-live"), null);
  assert.equal(apiFail.$("vgm-uf2-status").hidden, false);
  assert.match(apiFail.$("vgm-uf2-status").textContent, /Could not load release metadata/i);
  assert.equal(
    apiFail.$("a11y-announce-polite")?.textContent,
    apiFail.$("vgm-uf2-status").textContent,
  );
});

test("vgm-protocol: reuses scratch buffer and tracks dirty row bounds across HELLO, ROW, and FRAME", () => {
  const frames = [];
  const dispatchedPayloads = [];
  const parser = new VgmStreamParser({
    onFrame: (info) =>
      frames.push({
        seq: info.seq,
        dirtyMinY: info.dirtyMinY,
        dirtyMaxY: info.dirtyMaxY,
      }),
  });

  const initialScratch = parser._scratch;
  const initialHdr = parser._hdr;
  assert.equal(initialScratch.length, 4096);

  const origDispatch = parser._dispatch.bind(parser);
  parser._dispatch = (type, payload, len) => {
    dispatchedPayloads.push({ type, payload, len });
    return origDispatch(type, payload, len);
  };

  // HELLO with size change marks full height (0..7) dirty
  parser.feed(makeHelloFrame(4, 8, [0xaa, 0xbb, 0xcc, 0x10, 0x20, 0x30]));
  assert.equal(parser.dirtyMinY, 0);
  assert.equal(parser.dirtyMaxY, 7);

  // Frame 1 gets full dirty bounds and resets parser bounds to -1..-1
  parser.feed(makeFrameMarker(1));
  assert.deepEqual(frames[0], { seq: 1, dirtyMinY: 0, dirtyMaxY: 7 });
  assert.equal(parser.dirtyMinY, -1);
  assert.equal(parser.dirtyMaxY, -1);

  // Partial rows out of order (row 6 then row 2), plus an out-of-range row 99 (ignored)
  parser.feed(makeRowFrame(6, [4, 0]));
  parser.feed(makeRowFrame(2, [2, 1, 2, 9])); // index 9 is out-of-range -> opaque black
  parser.feed(makeRowFrame(99, [4, 0]));
  parser.feed(makeFrameMarker(2));
  assert.deepEqual(frames[1], { seq: 2, dirtyMinY: 2, dirtyMaxY: 6 });

  // Verify 32-bit RLE output matches exact RGBA bytes (including out-of-range palette index -> opaque black)
  const row2Off = 2 * 4 * 4;
  assert.deepEqual(
    [...parser.rgba.slice(row2Off, row2Off + 16)],
    [
      0x10, 0x20, 0x30, 0xff, 0x10, 0x20, 0x30, 0xff, 0x00, 0x00, 0x00, 0xff, 0x00, 0x00, 0x00,
      0xff,
    ],
  );

  // Empty frame (no rows since last frame) reports -1..-1
  parser.feed(makeFrameMarker(3));
  assert.deepEqual(frames[2], { seq: 3, dirtyMinY: -1, dirtyMaxY: -1 });

  // Zero-length packet uses shared empty Uint8Array(0)
  parser.feed(makeDeviceFrame(0x7f, new Uint8Array(0)));
  parser.feed(makeDeviceFrame(0x7f, new Uint8Array(0)));
  const zeroPayloads = dispatchedPayloads.filter((p) => p.type === 0x7f);
  assert.equal(zeroPayloads.length, 2);
  assert.equal(zeroPayloads[0].payload.length, 0);
  assert.equal(
    zeroPayloads[0].payload,
    zeroPayloads[1].payload,
    "zero-length packets must share one empty Uint8Array",
  );

  // All non-empty packets reused the exact same pre-allocated scratch buffer
  const nonEmptyPayloads = dispatchedPayloads.filter((p) => p.len > 0);
  assert.ok(nonEmptyPayloads.length >= 6);
  for (const item of nonEmptyPayloads) {
    assert.equal(
      item.payload,
      initialScratch,
      "parser must reuse its pre-allocated scratch buffer",
    );
  }

  // resetBuffer preserves pre-allocated buffers and clears dirty bounds
  parser.feed(makeRowFrame(4, [4, 0]));
  assert.equal(parser.dirtyMinY, 4);
  parser.resetBuffer();
  assert.equal(parser._scratch, initialScratch);
  assert.equal(parser._hdr, initialHdr);
  assert.equal(parser.dirtyMinY, -1);
  assert.equal(parser.dirtyMaxY, -1);
});

test("/vgm/ opens Web Serial with 64 KiB bufferSize, coalesces dirty rows via rAF, cancels on disconnect, and throttles metaStream", async () => {
  const openOpts = [];
  let pushChunk;
  let closeStream;

  const mockPort = {
    async open(opts) {
      openOpts.push(opts);
    },
    async setSignals() {},
    async close() {},
    readable: {
      getReader() {
        return {
          read() {
            return new Promise((resolve) => {
              pushChunk = (value) => resolve({ value, done: false });
              closeStream = () => resolve({ value: undefined, done: true });
            });
          },
          async cancel() {
            closeStream?.();
          },
          releaseLock() {},
        };
      },
    },
    writable: {
      getWriter() {
        return {
          async write() {},
          releaseLock() {},
        };
      },
    },
  };

  const mockSerial = {
    async requestPort() {
      return mockPort;
    },
    addEventListener() {},
  };

  // Controlled rAF queue for testing coalescing and cancellation
  const prevRaf = globalThis.requestAnimationFrame;
  const prevCaf = globalThis.cancelAnimationFrame;
  let nextRafId = 1;
  const rafQueue = new Map();
  const cancelledRafIds = [];
  globalThis.requestAnimationFrame = (cb) => {
    const id = nextRafId++;
    rafQueue.set(id, cb);
    return id;
  };
  globalThis.cancelAnimationFrame = (id) => {
    cancelledRafIds.push(id);
    rafQueue.delete(id);
  };

  try {
    const { window, $, putImageCalls, imageDataCopySizes } = await openVgmPage({
      serial: mockSerial,
    });

    $("btn-connect").click();
    await new Promise((r) => setTimeout(r, 20));

    // Verify 64 KiB serial bufferSize
    assert.deepEqual(openOpts, [{ baudRate: 115200, bufferSize: 65536 }]);

    // Helper to concatenate packets into a single chunk
    const concat = (...parts) => {
      const total = parts.reduce((acc, p) => acc + p.length, 0);
      const out = new Uint8Array(total);
      let off = 0;
      for (const p of parts) {
        out.set(p, off);
        off += p.length;
      }
      return out;
    };

    const hello = makeHelloFrame(320, 240, [0xff, 0x8c, 0x24, 0x1c, 0x1c, 0x1a]);
    pushChunk(concat(hello, makeRowFrame(0, [200, 0, 120, 1]), makeFrameMarker(1)));
    await new Promise((r) => setTimeout(r, 20));

    // First frame updates metaStream immediately and schedules one rAF
    assert.equal($("vgm-meta-stream").textContent, "Streaming (frame #1)");
    assert.equal(putImageCalls.length, 0, "paint should wait for requestAnimationFrame");
    assert.equal(rafQueue.size, 1);

    // Flush rAF #1 -> full 320x240 upload
    const [raf1Id, raf1Cb] = [...rafQueue.entries()][0];
    rafQueue.delete(raf1Id);
    raf1Cb();
    assert.equal(putImageCalls.length, 1);
    assert.equal(putImageCalls[0].dirtyY, 0);
    assert.equal(putImageCalls[0].dirtyHeight, 240);
    assert.equal(imageDataCopySizes[0].length, 320 * 240 * 4);

    // Observe metaStream mutations during burst within 500ms window
    let metaMutations = 0;
    const metaObserver = new window.MutationObserver(() => {
      metaMutations++;
    });
    metaObserver.observe($("vgm-meta-stream"), {
      childList: true,
      characterData: true,
      subtree: true,
    });

    // Send two partial frames before the next rAF: row 10 (frame #2) and row 25 (frame #3)
    pushChunk(concat(makeRowFrame(10, [160, 0, 160, 1]), makeFrameMarker(2)));
    await new Promise((r) => setTimeout(r, 10));
    pushChunk(concat(makeRowFrame(25, [160, 1, 160, 0]), makeFrameMarker(3)));
    await new Promise((r) => setTimeout(r, 10));

    // Coalesced into a single rAF; metaStream not mutated within 500ms window
    assert.equal(rafQueue.size, 1, "multiple frames before rAF must coalesce into one callback");
    assert.equal(putImageCalls.length, 1);
    assert.equal(metaMutations, 0, "metaStream must not update on every frame within 500ms");
    assert.equal($("vgm-meta-stream").textContent, "Streaming (frame #1)");

    // Flush coalesced rAF -> single putImageData for unioned rows 10..25 (height 16)
    const [raf2Id, raf2Cb] = [...rafQueue.entries()][0];
    rafQueue.delete(raf2Id);
    raf2Cb();
    assert.equal(putImageCalls.length, 2);
    assert.equal(putImageCalls[1].dirtyX, 0);
    assert.equal(putImageCalls[1].dirtyY, 10);
    assert.equal(putImageCalls[1].dirtyWidth, 320);
    assert.equal(putImageCalls[1].dirtyHeight, 16);
    assert.equal(imageDataCopySizes[1].offset, 10 * 320 * 4);
    assert.equal(imageDataCopySizes[1].length, 16 * 320 * 4);

    // Unchanged frame (no dirty rows) schedules no rAF
    pushChunk(makeFrameMarker(4));
    await new Promise((r) => setTimeout(r, 10));
    assert.equal(rafQueue.size, 0, "frame with no dirty rows should not schedule a paint");

    // Wait > 500ms -> next frame updates metaStream and schedules a rAF
    await new Promise((r) => setTimeout(r, 520));
    pushChunk(concat(makeRowFrame(50, [200, 0, 120, 1]), makeFrameMarker(5)));
    await new Promise((r) => setTimeout(r, 20));
    metaObserver.disconnect();
    assert.equal(metaMutations, 1, "metaStream should update once after 500ms window");
    assert.equal($("vgm-meta-stream").textContent, "Streaming (frame #5)");
    assert.equal(rafQueue.size, 1);

    // Disconnect while rAF is pending -> cancels rAF and resets metaStream to idle
    const pendingId = [...rafQueue.keys()][0];
    $("btn-disconnect").click();
    await new Promise((r) => setTimeout(r, 20));
    assert.ok(
      cancelledRafIds.includes(pendingId),
      "disconnect must cancel pending requestAnimationFrame",
    );
    assert.equal(rafQueue.size, 0);
    assert.equal(putImageCalls.length, 2, "cancelled rAF must not paint after disconnect");
    assert.equal($("vgm-meta-stream").textContent, "Idle");
  } finally {
    if (prevRaf === undefined) delete globalThis.requestAnimationFrame;
    else globalThis.requestAnimationFrame = prevRaf;
    if (prevCaf === undefined) delete globalThis.cancelAnimationFrame;
    else globalThis.cancelAnimationFrame = prevCaf;
  }
});

test("/vgm/ triggers 5s handshake timeout on silent port and recovers via Switch port", async () => {
  let closedPorts = 0;
  let requestPortCalls = 0;
  let pushSecondPortChunk;

  function makeMockPort({ onPush } = {}) {
    let closeStream;
    return {
      async open() {},
      async setSignals() {},
      async close() {
        closedPorts++;
      },
      readable: {
        getReader() {
          return {
            read() {
              return new Promise((resolve) => {
                if (onPush) {
                  onPush((value) => resolve({ value, done: false }));
                }
                closeStream = () => resolve({ value: undefined, done: true });
              });
            },
            async cancel() {
              closeStream?.();
            },
            releaseLock() {},
          };
        },
      },
      writable: {
        getWriter() {
          return {
            async write() {},
            releaseLock() {},
          };
        },
      },
    };
  }

  const silentPort = makeMockPort();
  const displayPort = makeMockPort({
    onPush: (fn) => {
      pushSecondPortChunk = fn;
    },
  });

  const mockSerial = {
    async requestPort() {
      requestPortCalls++;
      return requestPortCalls === 1 ? silentPort : displayPort;
    },
    addEventListener() {},
  };

  // Intercept 5000ms handshake timers without stalling test execution
  const realSetTimeout = globalThis.setTimeout;
  const realClearTimeout = globalThis.clearTimeout;
  const scheduledHandshakeTimers = new Map();
  let nextFakeTimerId = 900000;
  globalThis.setTimeout = (fn, ms, ...args) => {
    if (ms === 5000) {
      const id = nextFakeTimerId++;
      scheduledHandshakeTimers.set(id, () => fn(...args));
      return id;
    }
    return realSetTimeout(fn, ms, ...args);
  };
  globalThis.clearTimeout = (id) => {
    if (scheduledHandshakeTimers.has(id)) {
      scheduledHandshakeTimers.delete(id);
      return;
    }
    return realClearTimeout(id);
  };

  try {
    const { $ } = await openVgmPage({ serial: mockSerial });

    // Idle labels use plain language without raw protocol jargon
    assert.equal($("vgm-meta-resolution").textContent, "Waiting for device");
    assert.equal($("vgm-meta-link").textContent, "Not connected");
    assert.equal($("vgm-meta-stream").textContent, "Idle");
    assert.equal($("btn-switch-port").hidden, true);
    assert.equal($("vgm-overlay-actions").hidden, true);

    // Connect to silent port (wrong USB-C interface)
    $("btn-connect").click();
    await new Promise((r) => realSetTimeout(r, 20));

    assert.equal($("vgm-overlay-text").textContent, "Waiting for VGM display…");
    assert.equal($("vgm-meta-link").textContent, "USB-C connected");
    assert.equal(scheduledHandshakeTimers.size, 1, "5s handshake timer should be scheduled");
    assert.equal($("connection-status").classList.contains("bad"), false);

    // Fire the 5s handshake timeout
    const [[timerId, fireTimeout]] = [...scheduledHandshakeTimers.entries()];
    scheduledHandshakeTimers.delete(timerId);
    fireTimeout();

    assert.equal($("connection-status").classList.contains("bad"), true);
    assert.match($("connection-status").textContent, /No display signal/);
    assert.equal($("vgm-overlay").hidden, false);
    assert.match($("vgm-overlay-text").textContent, /two USB-C ports/i);
    assert.equal($("vgm-overlay-actions").hidden, false);
    assert.equal($("btn-switch-port").hidden, false);
    assert.equal(
      $("vgm-overlay-firmware-link").getAttribute("href"),
      "/docs/install/#install-video-game-module-firmware",
    );
    assert.equal($("btn-refresh").disabled, true);
    assert.equal($("btn-capture-keys").disabled, true);

    // Click Switch port inside the overlay -> closes silent port and reopens port picker
    $("btn-overlay-switch-port").click();
    await new Promise((r) => realSetTimeout(r, 30));

    assert.equal(closedPorts, 1, "unresponsive port must be closed before switching");
    assert.equal(requestPortCalls, 2, "Switch port must reopen Web Serial port picker");
    assert.equal($("btn-switch-port").hidden, true);
    assert.equal($("vgm-overlay-actions").hidden, true);
    assert.equal($("connection-status").classList.contains("bad"), false);
    assert.equal(
      scheduledHandshakeTimers.size,
      1,
      "fresh 5s handshake timer scheduled for new port",
    );

    // Second port responds with HELLO + ROW + FRAME -> timer cancelled and stream starts
    const hello = makeHelloFrame(320, 240, [0xd8, 0xdc, 0xc8, 0x1c, 0x1c, 0x1a]);
    const row = makeRowFrame(0, [200, 0, 120, 1]);
    const frame = makeFrameMarker(1);
    const packet = new Uint8Array(hello.length + row.length + frame.length);
    packet.set(hello, 0);
    packet.set(row, hello.length);
    packet.set(frame, hello.length + row.length);
    pushSecondPortChunk(packet);
    await new Promise((r) => realSetTimeout(r, 20));

    assert.equal(
      scheduledHandshakeTimers.size,
      0,
      "handshake timer must be cancelled on HELLO/FRAME",
    );
    assert.equal($("vgm-overlay").hidden, true);
    assert.equal($("connection-status").textContent, "Connected: Flipware VGM (320×240)");
    assert.equal($("vgm-meta-resolution").textContent, "320×240 (2 colors)");
    assert.equal($("vgm-meta-link").textContent, "USB-C connected");
    assert.equal($("vgm-meta-stream").textContent, "Streaming (frame #1)");

    // No raw protocol jargon in primary status or Connection & Firmware rows
    const primaryTexts = [
      $("connection-status").textContent,
      $("vgm-overlay-text").textContent,
      $("vgm-meta-resolution").textContent,
      $("vgm-meta-link").textContent,
      $("vgm-meta-stream").textContent,
      $("vgm-meta-input").textContent,
    ].join(" | ");
    assert.doesNotMatch(primaryTexts, /\b(HELLO|RLE|CDC)\b/);

    $("btn-disconnect").click();
    await new Promise((r) => realSetTimeout(r, 20));
  } finally {
    globalThis.setTimeout = realSetTimeout;
    globalThis.clearTimeout = realClearTimeout;
  }
});

test("/vgm/ restores connected status after Refresh and preserves error styling + resets metadata on USB read error", async () => {
  let pushChunk;
  let failRead;

  const mockPort = {
    async open() {},
    async setSignals() {},
    async close() {},
    readable: {
      getReader() {
        return {
          read() {
            return new Promise((resolve, reject) => {
              pushChunk = (value) => resolve({ value, done: false });
              failRead = (err) => reject(err);
            });
          },
          async cancel() {},
          releaseLock() {},
        };
      },
    },
    writable: {
      getWriter() {
        return {
          async write() {},
          releaseLock() {},
        };
      },
    },
  };

  const mockSerial = {
    async requestPort() {
      return mockPort;
    },
    addEventListener() {},
  };

  const { $ } = await openVgmPage({ serial: mockSerial });

  $("btn-connect").click();
  await new Promise((r) => setTimeout(r, 20));

  const hello = makeHelloFrame(320, 240, [0xd8, 0xdc, 0xc8, 0x1c, 0x1c, 0x1a]);
  const row = makeRowFrame(0, [200, 0, 120, 1]);
  const frame1 = makeFrameMarker(1);
  const packet = new Uint8Array(hello.length + row.length + frame1.length);
  packet.set(hello, 0);
  packet.set(row, hello.length);
  packet.set(frame1, hello.length + row.length);
  pushChunk(packet);
  await new Promise((r) => setTimeout(r, 20));

  assert.equal($("connection-status").textContent, "Connected: Flipware VGM (320×240)");
  assert.equal($("vgm-meta-resolution").textContent, "320×240 (2 colors)");

  // Clicking Refresh sets "Refreshing screen…" and next frame restores connected status
  $("btn-refresh").click();
  await new Promise((r) => setTimeout(r, 10));
  assert.equal($("connection-status").textContent, "Refreshing screen…");
  assert.equal($("connection-status").classList.contains("bad"), false);

  pushChunk(makeFrameMarker(2));
  await new Promise((r) => setTimeout(r, 20));
  assert.equal($("connection-status").textContent, "Connected: Flipware VGM (320×240)");
  assert.equal($("connection-status").classList.contains("bad"), false);

  // Trigger a USB read error in runReadLoop -> disconnect preserves .bad and resets metadata
  failRead(new Error("The device has been lost."));
  await new Promise((r) => setTimeout(r, 20));

  assert.equal($("connection-status").classList.contains("bad"), true);
  assert.match($("connection-status").textContent, /Disconnected: The device has been lost\./);
  assert.equal($("vgm-meta-resolution").textContent, "Waiting for device");
  assert.equal($("vgm-meta-link").textContent, "Not connected");
  assert.equal($("vgm-meta-stream").textContent, "Idle");
  assert.equal($("btn-connect").hidden, false);
  assert.equal($("btn-disconnect").hidden, true);
  assert.equal($("vgm-overlay").hidden, false);
});
