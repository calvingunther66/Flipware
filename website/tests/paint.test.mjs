// Tests for /paint/ pixel editor: XBM/BM encoding, dithering algorithms,
// drawing tools & history, Virtual Display protobuf + RpcSession against
// MockFlipper (verified with assets/protobuf), and /paint/ page DOM flows.
import { test } from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { JSDOM } from "jsdom";

import {
  SCREEN_WIDTH,
  SCREEN_HEIGHT,
  FRAME_BYTES,
  encodePixelsToXbm,
  encodeImageDataToXbm,
  formatXbmFile,
  encodeXbmToBm,
  decodeXbmToPixels,
  parseXbmFile,
  decodeBmToPixels,
} from "../public/js/flipper/screen.js";
import {
  DITHER_MODES,
  createPixelBuffer,
  setPixel,
  getPixel,
  drawLine,
  drawRect,
  floodFill,
  createHistory,
  renderPixelsToCanvas,
  rgbaToGrayscale,
  ditherThreshold,
  ditherFloydSteinberg,
  ditherAtkinson,
  ditherJJN,
  ditherStucki,
  ditherBayer,
  applyDither,
  createFrameThrottler,
} from "../public/js/flipper/paint.js";
import { RpcSession, RpcError } from "../public/js/flipper/rpc.js";
import { initPaintPage, PAINT_DRAFT_STORAGE_KEY } from "../public/js/paint-page.js";
import { loadProto, MockFlipper } from "./mock-flipper.mjs";

const here = path.dirname(fileURLToPath(import.meta.url));
const paintHtml = fs.readFileSync(path.join(here, "../public/paint/index.html"), "utf8");

// ---- 1. XBM & BM encoding -----------------------------------------------

test("encodePixelsToXbm packs 128x64 pixels in horizontal LSB-first 1024-byte layout", () => {
  const pixels = createPixelBuffer();
  // Row 0: x=0 (bit 0 -> 0x01), x=7 (bit 7 -> 0x80), x=8 (byte 1, bit 0 -> 0x01)
  setPixel(pixels, 0, 0, 1);
  setPixel(pixels, 7, 0, 1);
  setPixel(pixels, 8, 0, 1);
  // Row 1: x=15 (byte 16 + 1 = 17, bit 7 -> 0x80)
  setPixel(pixels, 15, 1, 1);
  // Bottom-right corner: x=127, y=63 -> byte 63*16 + 15 = 1023, bit 7 -> 0x80
  setPixel(pixels, 127, 63, 1);

  const xbm = encodePixelsToXbm(pixels);
  assert.equal(xbm.length, FRAME_BYTES);
  assert.equal(xbm[0], 0x81);
  assert.equal(xbm[1], 0x01);
  assert.equal(xbm[17], 0x80);
  assert.equal(xbm[1023], 0x80);

  // formatXbmFile produces valid C header with 1024 hex bytes
  const text = formatXbmFile(xbm, "test_art");
  assert.match(text, /^#define test_art_width 128\n#define test_art_height 64\n/);
  assert.match(text, /static unsigned char test_art_bits\[\] = \{/);
  const hexMatches = text.match(/0x[0-9a-f]{2}/g);
  assert.equal(hexMatches.length, 1024);
  assert.equal(hexMatches[0], "0x81");
  assert.equal(hexMatches[1023], "0x80");

  // encodeXbmToBm prepends 0x00 uncompressed marker byte -> 1025 bytes
  const bm = encodeXbmToBm(xbm);
  assert.equal(bm.length, 1025);
  assert.equal(bm[0], 0x00);
  assert.deepEqual(bm.subarray(1), xbm);
});

test("encodeImageDataToXbm converts opaque dark RGBA pixels to bit 1 and ignores transparent", () => {
  const rgba = new Uint8ClampedArray(SCREEN_WIDTH * SCREEN_HEIGHT * 4);
  // Pixel (0, 0): opaque black -> ink (1)
  rgba[0] = 0;
  rgba[1] = 0;
  rgba[2] = 0;
  rgba[3] = 255;
  // Pixel (1, 0): transparent black -> off (0)
  rgba[4] = 0;
  rgba[5] = 0;
  rgba[6] = 0;
  rgba[7] = 0;
  // Pixel (2, 0): opaque white -> off (0)
  rgba[8] = 255;
  rgba[9] = 255;
  rgba[10] = 255;
  rgba[11] = 255;

  const xbm = encodeImageDataToXbm({ data: rgba, width: SCREEN_WIDTH, height: SCREEN_HEIGHT });
  assert.equal(xbm.length, 1024);
  assert.equal(xbm[0], 0x01);
});

// ---- 2. Dithering algorithms --------------------------------------------

test("dithering modes produce 128x64 monochrome bitmaps and respond to threshold & invert", () => {
  // Horizontal gradient from black (0) on left to white (255) on right
  const rgba = new Uint8ClampedArray(SCREEN_WIDTH * SCREEN_HEIGHT * 4);
  for (let y = 0; y < SCREEN_HEIGHT; y++) {
    for (let x = 0; x < SCREEN_WIDTH; x++) {
      const v = Math.round((x / (SCREEN_WIDTH - 1)) * 255);
      const off = (y * SCREEN_WIDTH + x) * 4;
      rgba[off] = v;
      rgba[off + 1] = v;
      rgba[off + 2] = v;
      rgba[off + 3] = 255;
    }
  }

  const gray = rgbaToGrayscale(rgba);
  assert.equal(gray.length, SCREEN_WIDTH * SCREEN_HEIGHT);

  const countInk = (buf) => buf.reduce((s, v) => s + v, 0);

  const thLow = ditherThreshold(gray, SCREEN_WIDTH, SCREEN_HEIGHT, 64);
  const thHigh = ditherThreshold(gray, SCREEN_WIDTH, SCREEN_HEIGHT, 192);
  assert.ok(countInk(thHigh) > countInk(thLow), "higher threshold produces more dark ink pixels");

  const thInv = ditherThreshold(gray, SCREEN_WIDTH, SCREEN_HEIGHT, 128, { invert: true });
  const thNorm = ditherThreshold(gray, SCREEN_WIDTH, SCREEN_HEIGHT, 128, { invert: false });
  assert.equal(countInk(thInv) + countInk(thNorm), SCREEN_WIDTH * SCREEN_HEIGHT);

  const fsMid = ditherFloydSteinberg(gray, SCREEN_WIDTH, SCREEN_HEIGHT, 128);
  const atkMid = ditherAtkinson(gray, SCREEN_WIDTH, SCREEN_HEIGHT, 128);
  assert.equal(fsMid.length, SCREEN_WIDTH * SCREEN_HEIGHT);
  assert.equal(atkMid.length, SCREEN_WIDTH * SCREEN_HEIGHT);

  // Mid-gray region in error-diffusion dithers should contain mixed 0/1 pixels,
  // unlike hard threshold which has a strict vertical edge.
  let fsTransitions = 0;
  let atkTransitions = 0;
  for (let x = 40; x < 88; x++) {
    if (fsMid[32 * SCREEN_WIDTH + x] !== fsMid[32 * SCREEN_WIDTH + x - 1]) fsTransitions++;
    if (atkMid[32 * SCREEN_WIDTH + x] !== atkMid[32 * SCREEN_WIDTH + x - 1]) atkTransitions++;
  }
  assert.ok(
    fsTransitions > 10,
    `expected Floyd-Steinberg error diffusion transitions, got ${fsTransitions}`,
  );
  assert.ok(
    atkTransitions > 10,
    `expected Atkinson error diffusion transitions, got ${atkTransitions}`,
  );
});

test("applyDither covers all DITHER_MODES on solid black, solid white, mid-gray, gradients, threshold extremes, and invert", () => {
  assert.deepEqual(DITHER_MODES, [
    "floyd-steinberg",
    "atkinson",
    "jjn",
    "stucki",
    "bayer-2x2",
    "bayer-4x4",
    "bayer-8x8",
    "threshold",
  ]);

  const len = SCREEN_WIDTH * SCREEN_HEIGHT;
  const solidBlack = new Float32Array(len).fill(0);
  const solidWhite = new Float32Array(len).fill(255);
  const midGray = new Float32Array(len).fill(128);
  const gradient = new Float32Array(len);
  for (let y = 0; y < SCREEN_HEIGHT; y++) {
    for (let x = 0; x < SCREEN_WIDTH; x++) {
      gradient[y * SCREEN_WIDTH + x] = (x / (SCREEN_WIDTH - 1)) * 255;
    }
  }
  const countInk = (buf) => buf.reduce((s, v) => s + v, 0);

  for (const mode of DITHER_MODES) {
    // Solid black -> all 1s, solid white -> all 0s at default threshold 128
    const blackOut = applyDither(mode, solidBlack, SCREEN_WIDTH, SCREEN_HEIGHT, 128);
    const whiteOut = applyDither(mode, solidWhite, SCREEN_WIDTH, SCREEN_HEIGHT, 128);
    assert.equal(blackOut.length, len, `${mode} output length matches 128x64`);
    assert.equal(countInk(blackOut), len, `${mode} solid black at threshold 128 is all ink`);
    assert.equal(countInk(whiteOut), 0, `${mode} solid white at threshold 128 is all blank`);

    // Threshold shift: higher threshold produces strictly more dark ink on gradient
    const low = applyDither(mode, gradient, SCREEN_WIDTH, SCREEN_HEIGHT, 64);
    const high = applyDither(mode, gradient, SCREEN_WIDTH, SCREEN_HEIGHT, 192);
    assert.ok(
      countInk(high) > countInk(low),
      `${mode} threshold 192 has more ink than threshold 64`,
    );

    // Invert toggles every single pixel cleanly
    const normal = applyDither(mode, gradient, SCREEN_WIDTH, SCREEN_HEIGHT, 128, { invert: false });
    const inverted = applyDither(mode, gradient, SCREEN_WIDTH, SCREEN_HEIGHT, 128, {
      invert: true,
    });
    for (let i = 0; i < len; i++) {
      assert.ok(normal[i] === 0 || normal[i] === 1, `${mode} pixel is binary`);
      assert.equal(normal[i] + inverted[i], 1, `${mode} invert flips pixel ${i}`);
    }
  }

  // Ordered Bayer and threshold modes match ditherThreshold at extremes (0 -> all-white, 255 -> all-black)
  for (const mode of ["bayer-2x2", "bayer-4x4", "bayer-8x8", "threshold"]) {
    assert.equal(
      countInk(applyDither(mode, midGray, SCREEN_WIDTH, SCREEN_HEIGHT, 0)),
      0,
      `${mode} midGray@0 is all-white`,
    );
    assert.equal(
      countInk(applyDither(mode, midGray, SCREEN_WIDTH, SCREEN_HEIGHT, 255)),
      len,
      `${mode} midGray@255 is all-black`,
    );
    assert.equal(
      countInk(applyDither(mode, solidBlack, SCREEN_WIDTH, SCREEN_HEIGHT, 0)),
      0,
      `${mode} black@0 is all-white`,
    );
    assert.equal(
      countInk(applyDither(mode, solidWhite, SCREEN_WIDTH, SCREEN_HEIGHT, 255)),
      0,
      `${mode} white@255 matches ditherThreshold`,
    );
  }

  // Ordered Bayer patterns are deterministic and periodic with exact 50% density on mid-gray (128)
  for (const [mode, size] of [
    ["bayer-2x2", 2],
    ["bayer-4x4", 4],
    ["bayer-8x8", 8],
  ]) {
    const out = applyDither(mode, midGray, SCREEN_WIDTH, SCREEN_HEIGHT, 128);
    assert.equal(countInk(out), len / 2, `${mode} produces 50% ink on mid-gray`);
    for (let y = 0; y < SCREEN_HEIGHT; y++) {
      for (let x = 0; x < SCREEN_WIDTH; x++) {
        const expected = out[(y % size) * SCREEN_WIDTH + (x % size)];
        assert.equal(
          out[y * SCREEN_WIDTH + x],
          expected,
          `${mode} repeats cleanly every ${size}x${size}`,
        );
      }
    }
  }

  // Bayer 2x2 at mid-gray produces exact [[0, 1], [1, 0]] checkerboard
  const b2 = ditherBayer(midGray, 4, 4, 128, { size: 2 });
  assert.deepEqual(Array.from(b2.subarray(0, 8)), [0, 1, 0, 1, 1, 0, 1, 0]);

  // JJN and Stucki produce rich error-diffusion transitions on mid-gray gradients
  const jjnMid = ditherJJN(gradient, SCREEN_WIDTH, SCREEN_HEIGHT, 128);
  const stuckiMid = ditherStucki(gradient, SCREEN_WIDTH, SCREEN_HEIGHT, 128);
  let jjnTransitions = 0;
  let stuckiTransitions = 0;
  for (let x = 40; x < 88; x++) {
    if (jjnMid[32 * SCREEN_WIDTH + x] !== jjnMid[32 * SCREEN_WIDTH + x - 1]) jjnTransitions++;
    if (stuckiMid[32 * SCREEN_WIDTH + x] !== stuckiMid[32 * SCREEN_WIDTH + x - 1])
      stuckiTransitions++;
  }
  assert.ok(jjnTransitions > 10, `expected JJN error diffusion transitions, got ${jjnTransitions}`);
  assert.ok(
    stuckiTransitions > 10,
    `expected Stucki error diffusion transitions, got ${stuckiTransitions}`,
  );

  // Unknown dither mode and unsupported Bayer size throw
  assert.throws(() => applyDither("unknown-mode", midGray), /Unknown dither mode/);
  assert.throws(
    () => ditherBayer(midGray, 4, 4, 128, { size: 3 }),
    /Unsupported Bayer matrix size/,
  );
});

test("/paint/ dither modal renders a card and preview canvas for every mode in DITHER_MODES and applies newly added modes", () => {
  const { document, ctrl, cleanup } = setupPaintDom({ serialSupported: false });
  try {
    for (const mode of DITHER_MODES) {
      const card = document.querySelector(`.paint-dither-card[data-dither="${mode}"]`);
      const preview = document.querySelector(`canvas[data-dither-canvas="${mode}"]`);
      assert.ok(card, `missing .paint-dither-card for ${mode}`);
      assert.ok(preview, `missing preview canvas for ${mode}`);
      assert.equal(preview.width, SCREEN_WIDTH);
      assert.equal(preview.height, SCREEN_HEIGHT);
    }

    // Open modal with mid-gray RGBA, select bayer-2x2, and apply
    const midRgba = new Uint8ClampedArray(SCREEN_WIDTH * SCREEN_HEIGHT * 4);
    for (let i = 0; i < midRgba.length; i += 4) {
      midRgba[i] = 128;
      midRgba[i + 1] = 128;
      midRgba[i + 2] = 128;
      midRgba[i + 3] = 255;
    }
    ctrl.openDitherWithRgba(midRgba);
    const bayerCard = document.querySelector('.paint-dither-card[data-dither="bayer-2x2"]');
    bayerCard.click();
    assert.equal(bayerCard.getAttribute("aria-pressed"), "true");
    document.getElementById("dither-apply").click();

    const loaded = ctrl.getPixels();
    assert.equal(getPixel(loaded, 0, 0), 0);
    assert.equal(getPixel(loaded, 1, 0), 1);
    assert.equal(getPixel(loaded, 0, 1), 1);
    assert.equal(getPixel(loaded, 1, 1), 0);
  } finally {
    cleanup();
  }
});

// ---- 3. Drawing tools, history & throttler ------------------------------

test("drawing primitives (line, rect, floodFill, checkerboard) and undo/redo history work accurately", () => {
  const buf = createPixelBuffer();
  const hist = createHistory(buf, { limit: 10 });

  drawLine(buf, 0, 0, 4, 0, 1);
  for (let x = 0; x <= 4; x++) assert.equal(getPixel(buf, x, 0), 1);
  hist.push(buf);

  drawRect(buf, 10, 10, 14, 14, 1);
  assert.equal(getPixel(buf, 10, 10), 1);
  assert.equal(getPixel(buf, 14, 14), 1);
  assert.equal(getPixel(buf, 12, 12), 0, "outline rect leaves interior empty");
  hist.push(buf);

  // Flood fill interior of the 5x5 rectangle with checkerboard enabled
  const filled = floodFill(buf, 12, 12, 1, { checkerboard: true });
  assert.equal(filled, true);
  assert.equal(getPixel(buf, 12, 12), 1); // (12+12)%2 === 0
  assert.equal(getPixel(buf, 11, 12), 0); // (11+12)%2 === 1
  assert.equal(getPixel(buf, 0, 12), 0, "flood fill stays inside rectangle");
  hist.push(buf);

  assert.equal(hist.canUndo(), true);
  const back1 = hist.undo();
  assert.equal(getPixel(back1, 12, 12), 0);
  const back2 = hist.undo();
  assert.equal(getPixel(back2, 10, 10), 0);
  assert.equal(getPixel(back2, 0, 0), 1);

  assert.equal(hist.canRedo(), true);
  const fwd = hist.redo();
  assert.equal(getPixel(fwd, 10, 10), 1);
});

test("createFrameThrottler coalesces rapid drags and guarantees final frame delivery", async () => {
  let now = 1000;
  const timers = new Map();
  let nextId = 1;
  const sent = [];

  const throttler = createFrameThrottler(
    async (frame) => {
      sent.push(frame);
    },
    50,
    {
      now: () => now,
      setTimer: (fn, ms) => {
        const id = nextId++;
        timers.set(id, { fn, due: now + ms });
        return id;
      },
      clearTimer: (id) => timers.delete(id),
    },
  );

  throttler.schedule("f1");
  await Promise.resolve();
  assert.deepEqual(sent, ["f1"]);

  now += 10;
  throttler.schedule("f2");
  now += 10;
  throttler.schedule("f3");
  now += 10;
  throttler.schedule("f4");
  assert.deepEqual(sent, ["f1"], "intermediate frames are coalesced during interval");

  // Advance past throttle window and fire trailing timer
  now += 30;
  for (const [id, t] of [...timers]) {
    if (t.due <= now) {
      timers.delete(id);
      t.fn();
    }
  }
  await Promise.resolve();
  assert.deepEqual(sent, ["f1", "f4"], "trailing frame f4 is delivered");
});

// ---- 4. Virtual Display RPC against MockFlipper (.proto verified) -------

test("RpcSession Virtual Display lifecycle encodes valid protobufs and sends frames without waiting for reply", async () => {
  const root = await loadProto();
  const mock = new MockFlipper(root);
  const session = new RpcSession(mock, { timeout: 2000 });
  await session.start();

  const frame1 = new Uint8Array(1024).fill(0xaa);
  const frame2 = new Uint8Array(1024).fill(0x55);

  await session.startVirtualDisplay({ firstFrame: frame1 });
  assert.equal(mock.virtualDisplayActive, true);
  assert.equal(mock.virtualDisplayFrames.length, 1);
  assert.deepEqual(mock.virtualDisplayFrames[0], frame1);

  // Starting twice surfaces ERROR_VIRTUAL_DISPLAY_ALREADY_STARTED without wedging session
  await assert.rejects(
    () => session.startVirtualDisplay(),
    (err) => err instanceof RpcError && err.status === "ERROR_VIRTUAL_DISPLAY_ALREADY_STARTED",
  );

  // Invalid frame length is rejected client-side before writing
  await assert.rejects(() => session.sendVirtualDisplayFrame(new Uint8Array(512)), /1024 bytes/);

  // Outbound guiScreenFrame does not wait for a reply (MockFlipper sends none)
  await session.sendVirtualDisplayFrame(frame2);
  assert.equal(
    session.pending.size,
    0,
    "sendVirtualDisplayFrame must not leave pending RPC entries",
  );
  assert.equal(mock.virtualDisplayFrames.length, 2);
  assert.deepEqual(mock.virtualDisplayFrames[1], frame2);

  // Clean stop
  await session.stopVirtualDisplay();
  assert.equal(mock.virtualDisplayActive, false);

  // Stopping when not started handles ERROR_VIRTUAL_DISPLAY_NOT_STARTED gracefully
  await session.stopVirtualDisplay();
  assert.equal(mock.virtualDisplayActive, false);

  await session.stop();
});

// ---- 5. /paint/ page DOM interactions & offline/live flows --------------

function setupPaintDom({
  serialSupported = false,
  mockFlipper = null,
  stageWidth = null,
  requestImpl = null,
  draftStorage = undefined,
  autosaveDebounceMs = undefined,
  loadImageToRgba = undefined,
  initialDraft = undefined,
} = {}) {
  const dom = new JSDOM(paintHtml, { url: "https://flipware-fw.dev/paint/" });
  const { window } = dom;
  window.HTMLCanvasElement.prototype.getContext = () => null;
  if (initialDraft !== undefined) {
    window.localStorage.setItem(PAINT_DRAFT_STORAGE_KEY, initialDraft);
  }
  if (stageWidth !== null) {
    const stage = window.document.querySelector(".paint-stage");
    if (stage) {
      Object.defineProperty(stage, "clientWidth", {
        value: stageWidth,
        configurable: true,
      });
    }
  }
  const downloads = [];

  class FakeTransport {
    static supported() {
      return serialSupported;
    }
    static async request() {
      if (requestImpl) return requestImpl();
      return new FakeTransport();
    }
    static async findKnown() {
      return [];
    }
    async open() {}
    onData(cb) {
      mockFlipper?.onData(cb);
    }
    onClose() {}
    async write(data) {
      return mockFlipper?.write(data);
    }
    async close() {}
  }

  const prev = {
    window: globalThis.window,
    document: globalThis.document,
    HTMLElement: globalThis.HTMLElement,
  };
  Object.assign(globalThis, { window, document: window.document, HTMLElement: window.HTMLElement });

  const ctrl = initPaintPage(window.document, {
    win: window,
    nav: window.navigator,
    transportClass: FakeTransport,
    throttleMs: 0,
    draftStorage,
    autosaveDebounceMs,
    loadImageToRgba,
    downloadDataUrl: (dataUrl, filename) => downloads.push({ type: "dataUrl", dataUrl, filename }),
    downloadBlob: (blob, filename) => downloads.push({ type: "blob", blob, filename }),
  });

  const cleanup = () => {
    ctrl?.destroy();
    window.close();
    globalThis.window = prev.window;
    globalThis.document = prev.document;
    globalThis.HTMLElement = prev.HTMLElement;
  };

  return { window, document: window.document, ctrl, downloads, cleanup };
}

test("/paint/ works offline when Web Serial is unsupported: tools, zoom, keyboard, dither, and exports", async () => {
  const { window, document, ctrl, downloads, cleanup } = setupPaintDom({ serialSupported: false });
  try {
    // Offline notice is visible; Connect & Live Preview disabled
    assert.equal(document.getElementById("paint-serial-note").hidden, false);
    assert.equal(document.getElementById("paint-connect").disabled, true);
    assert.equal(document.getElementById("paint-live-toggle").disabled, true);

    // Zoom 1x..8x
    assert.equal(ctrl.getZoom(), 4);
    document.getElementById("paint-zoom-in").click();
    assert.equal(ctrl.getZoom(), 5);
    assert.equal(document.getElementById("paint-zoom-label").textContent, "5×");
    for (let i = 0; i < 10; i++) document.getElementById("paint-zoom-out").click();
    assert.equal(ctrl.getZoom(), 1);
    assert.equal(document.getElementById("paint-zoom-out").disabled, true);

    // Keyboard drawing on focused canvas
    const canvas = document.getElementById("paint-canvas");
    canvas.focus();
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "ArrowRight", bubbles: true, cancelable: true }),
    );
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "ArrowDown", bubbles: true, cancelable: true }),
    );
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: " ", bubbles: true, cancelable: true }),
    );
    assert.equal(getPixel(ctrl.getPixels(), 1, 1), 1, "Space drew pixel at (1, 1)");
    assert.equal(document.getElementById("paint-undo").disabled, false);

    // Undo & Redo
    document.getElementById("paint-undo").click();
    assert.equal(getPixel(ctrl.getPixels(), 1, 1), 0);
    assert.equal(document.getElementById("paint-redo").disabled, false);
    document.getElementById("paint-redo").click();
    assert.equal(getPixel(ctrl.getPixels(), 1, 1), 1);

    // Dither dialog flow: open with dark RGBA image, choose threshold, apply
    const darkRgba = new Uint8ClampedArray(SCREEN_WIDTH * SCREEN_HEIGHT * 4);
    for (let i = 0; i < darkRgba.length; i += 4) {
      darkRgba[i] = 20;
      darkRgba[i + 1] = 20;
      darkRgba[i + 2] = 20;
      darkRgba[i + 3] = 255;
    }
    ctrl.openDitherWithRgba(darkRgba);
    const dialog = document.getElementById("dither-dialog");
    assert.ok(dialog.hasAttribute("open"), "dither dialog opens");

    const thresholdCard = document.querySelector('.paint-dither-card[data-dither="threshold"]');
    thresholdCard.click();
    assert.equal(thresholdCard.getAttribute("aria-pressed"), "true");

    document.getElementById("dither-apply").click();
    assert.equal(dialog.hasAttribute("open"), false, "dither dialog closes after apply");
    assert.equal(getPixel(ctrl.getPixels(), 64, 32), 1, "dithered image loaded onto canvas");

    // Exports: XBM and BM
    const xbmText = ctrl.exportXbm();
    assert.match(xbmText, /#define flipware_paint_width 128/);
    const bmBytes = ctrl.exportBm();
    assert.equal(bmBytes.length, 1025);
    assert.equal(bmBytes[0], 0x00);
    assert.equal(bmBytes[1], 0xff);
    assert.ok(downloads.some((d) => d.filename.endsWith(".xbm")));
    assert.ok(downloads.some((d) => d.filename.endsWith(".bm")));

    // Clear canvas
    document.getElementById("paint-clear").click();
    assert.equal(getPixel(ctrl.getPixels(), 64, 32), 0);
  } finally {
    cleanup();
  }
});

test("/paint/ connects to MockFlipper, starts Virtual Display, streams edits, and stops cleanly on disconnect", async () => {
  const root = await loadProto();
  const mock = new MockFlipper(root);
  const { window, document, ctrl, cleanup } = setupPaintDom({
    serialSupported: true,
    mockFlipper: mock,
  });

  try {
    document.getElementById("paint-connect").click();
    // Wait for async connect + startVirtualDisplay
    for (let i = 0; i < 30 && !ctrl.isVirtualDisplayActive(); i++) {
      await new Promise((r) => setTimeout(r, 10));
    }

    assert.equal(ctrl.isVirtualDisplayActive(), true);
    assert.equal(mock.virtualDisplayActive, true);
    assert.equal(mock.virtualDisplayFrames.length, 1);

    // Draw a pixel via keyboard and confirm live frame is pushed
    const canvas = document.getElementById("paint-canvas");
    canvas.focus();
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "Enter", bubbles: true, cancelable: true }),
    );
    await new Promise((r) => setTimeout(r, 20));

    assert.ok(mock.virtualDisplayFrames.length >= 2, "edit streamed to Virtual Display");
    const lastFrame = mock.virtualDisplayFrames.at(-1);
    assert.equal(lastFrame[0] & 1, 1, "pixel (0, 0) reflected in streamed XBM frame");

    // Toggle live preview off
    document.getElementById("paint-live-toggle").click();
    for (let i = 0; i < 20 && mock.virtualDisplayActive; i++) {
      await new Promise((r) => setTimeout(r, 10));
    }
    assert.equal(ctrl.isVirtualDisplayActive(), false);
    assert.equal(mock.virtualDisplayActive, false);

    // Toggle live preview back on, then disconnect -> stops Virtual Display cleanly
    document.getElementById("paint-live-toggle").click();
    for (let i = 0; i < 30 && !ctrl.isVirtualDisplayActive(); i++) {
      await new Promise((r) => setTimeout(r, 10));
    }
    assert.equal(mock.virtualDisplayActive, true);
    assert.equal(ctrl.isVirtualDisplayActive(), true);

    document.getElementById("paint-disconnect").click();
    for (let i = 0; i < 20 && mock.virtualDisplayActive; i++) {
      await new Promise((r) => setTimeout(r, 10));
    }
    assert.equal(mock.virtualDisplayActive, false);
    assert.equal(ctrl.isVirtualDisplayActive(), false);
  } finally {
    cleanup();
  }
});

test("/paint/ selects responsive initial zoom for narrow stages while keeping 4x on wide or unmeasured stages and allowing 1x..8x manual zoom", () => {
  // Narrow 320px viewport stage (244px clientWidth): fits 1x (128px + 48px padding <= 244px)
  {
    const { document, ctrl, cleanup } = setupPaintDom({ stageWidth: 244 });
    try {
      const canvas = document.getElementById("paint-canvas");
      assert.equal(ctrl.getZoom(), 1);
      assert.equal(canvas.style.width, "128px");
      assert.equal(canvas.style.height, "64px");
      assert.equal(document.getElementById("paint-zoom-label").textContent, "1×");
      assert.equal(document.getElementById("paint-zoom-out").disabled, true);
      assert.equal(document.getElementById("paint-zoom-in").disabled, false);

      // Manual zoom from 1x up to 8x and back to 1x still works
      for (let expected = 2; expected <= 8; expected++) {
        document.getElementById("paint-zoom-in").click();
        assert.equal(ctrl.getZoom(), expected);
        assert.equal(canvas.style.width, `${128 * expected}px`);
      }
      assert.equal(document.getElementById("paint-zoom-in").disabled, true);

      for (let expected = 7; expected >= 1; expected--) {
        document.getElementById("paint-zoom-out").click();
        assert.equal(ctrl.getZoom(), expected);
      }
      assert.equal(document.getElementById("paint-zoom-out").disabled, true);
    } finally {
      cleanup();
    }
  }

  // Intermediate stage widths select largest fitting integer zoom below DEFAULT_ZOOM
  for (const [stageWidth, expectedZoom] of [
    [320, 2],
    [450, 3],
    [560, 4],
  ]) {
    const { ctrl, cleanup } = setupPaintDom({ stageWidth });
    try {
      assert.equal(
        ctrl.getZoom(),
        expectedZoom,
        `stageWidth ${stageWidth}px should initialize at ${expectedZoom}x`,
      );
    } finally {
      cleanup();
    }
  }

  // Wide desktop stage keeps DEFAULT_ZOOM (4x)
  {
    const { ctrl, cleanup } = setupPaintDom({ stageWidth: 960 });
    try {
      assert.equal(ctrl.getZoom(), 4);
    } finally {
      cleanup();
    }
  }

  // Unmeasured stage (JSDOM default clientWidth === 0) falls back to DEFAULT_ZOOM (4x)
  {
    const { ctrl, cleanup } = setupPaintDom();
    try {
      assert.equal(ctrl.getZoom(), 4);
    } finally {
      cleanup();
    }
  }
});

test("/paint/ routes dither import confirmation to #a11y-announce-polite after closing #dither-dialog", async () => {
  const { document, ctrl, cleanup } = setupPaintDom({ serialSupported: false });
  try {
    // Seed #a11y-announce-polite with prior text to catch stale-region regressions.
    document.getElementById("paint-clear").click();
    const politeEl = document.getElementById("a11y-announce-polite");
    assert.ok(politeEl, "polite live region exists on document.body");
    await new Promise((r) => setTimeout(r, 70));
    assert.equal(politeEl.textContent, "Canvas cleared");

    // Clicking apply when no dither preview exists closes without emitting a false import notice.
    const dialog = document.getElementById("dither-dialog");
    dialog.setAttribute("open", "");
    document.getElementById("dither-apply").click();
    assert.equal(
      dialog.hasAttribute("open"),
      false,
      "dialog closes even when no preview is loaded",
    );
    assert.equal(politeEl.textContent, "Canvas cleared", "no false import confirmation emitted");

    // Open dither dialog with an image, choose threshold, and apply.
    const darkRgba = new Uint8ClampedArray(SCREEN_WIDTH * SCREEN_HEIGHT * 4);
    for (let i = 0; i < darkRgba.length; i += 4) {
      darkRgba[i] = 16;
      darkRgba[i + 1] = 16;
      darkRgba[i + 2] = 16;
      darkRgba[i + 3] = 255;
    }
    ctrl.openDitherWithRgba(darkRgba);
    assert.ok(dialog.hasAttribute("open"), "dither dialog opens");

    document.querySelector('.paint-dither-card[data-dither="threshold"]').click();
    document.getElementById("dither-apply").click();
    assert.equal(dialog.hasAttribute("open"), false, "dither dialog closes on apply");
    assert.equal(
      politeEl.textContent,
      "Loaded threshold image onto canvas",
      "import confirmation writes to document #a11y-announce-polite after modal host pops",
    );
  } finally {
    cleanup();
  }
});

test("/paint/ announces keyboard canvas navigation, edits, and tool shortcuts without pointer-hover or button-click chatter", async () => {
  const { window, document, ctrl, cleanup } = setupPaintDom({ serialSupported: false });
  try {
    const canvas = document.getElementById("paint-canvas");
    const coords = document.getElementById("paint-coords");
    assert.equal(coords.getAttribute("aria-live"), "off", "#paint-coords stays aria-live=off");

    // Rapid arrow moves debounce into a single polite cursor announcement.
    canvas.focus();
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "ArrowRight", bubbles: true, cancelable: true }),
    );
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "ArrowRight", bubbles: true, cancelable: true }),
    );
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "ArrowDown", bubbles: true, cancelable: true }),
    );

    const politeEl = document.getElementById("a11y-announce-polite");
    assert.ok(politeEl, "polite live region mounted before debounce fires");
    assert.equal(politeEl.textContent, "", "rapid arrow moves are debounced before firing");

    await new Promise((r) => setTimeout(r, 160));
    assert.equal(politeEl.textContent, "Cursor 2, 1, blank");

    // Space draws and Enter erases immediately.
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: " ", bubbles: true, cancelable: true }),
    );
    assert.equal(getPixel(ctrl.getPixels(), 2, 1), 1);
    assert.equal(politeEl.textContent, "Pixel 2, 1 drawn");

    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "Enter", bubbles: true, cancelable: true }),
    );
    assert.equal(getPixel(ctrl.getPixels(), 2, 1), 0);
    assert.equal(politeEl.textContent, "Pixel 2, 1 erased");

    // Keyboard tool shortcuts (while canvas is focused) announce politely, while toolbar clicks rely on aria-pressed.
    const shortcutCases = [
      ["e", "Eraser tool selected"],
      ["l", "Line tool selected"],
      ["r", "Rectangle tool selected"],
      ["f", "Fill tool selected"],
      ["p", "Pencil tool selected"],
      ["c", "Checkerboard pattern on"],
      ["c", "Checkerboard pattern off"],
    ];
    for (const [key, expected] of shortcutCases) {
      canvas.dispatchEvent(
        new window.KeyboardEvent("keydown", { key, bubbles: true, cancelable: true }),
      );
      assert.equal(politeEl.textContent, expected);
    }

    // Repeated identical edit with eraser still re-announces via force: true.
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "e", bubbles: true, cancelable: true }),
    );
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: " ", bubbles: true, cancelable: true }),
    );
    assert.equal(politeEl.textContent, "Pixel 2, 1 erased");
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: " ", bubbles: true, cancelable: true }),
    );
    assert.equal(
      politeEl.textContent,
      "",
      "force: true clears identical text synchronously before re-writing",
    );
    await Promise.resolve();
    assert.equal(
      politeEl.textContent,
      "Pixel 2, 1 erased",
      "force: true re-emits repeated identical edit",
    );

    // Flood fill commit via keyboard announces politely.
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "f", bubbles: true, cancelable: true }),
    );
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: " ", bubbles: true, cancelable: true }),
    );
    assert.equal(politeEl.textContent, "Filled area at 2, 1");

    // Toolbar button clicks update aria-pressed without emitting duplicate live announcements.
    const eraserBtn = document.querySelector('.paint-tool[data-tool="eraser"]');
    const checkerBtn = document.getElementById("paint-checkerboard");
    eraserBtn.click();
    assert.equal(eraserBtn.getAttribute("aria-pressed"), "true");
    assert.equal(
      politeEl.textContent,
      "Filled area at 2, 1",
      "toolbar tool click does not duplicate speech",
    );

    checkerBtn.click();
    assert.equal(checkerBtn.getAttribute("aria-pressed"), "true");
    assert.equal(
      politeEl.textContent,
      "Filled area at 2, 1",
      "checkerboard click does not duplicate speech",
    );

    // Pointer hover updates #paint-coords visually without writing to #a11y-announce-polite.
    canvas.getBoundingClientRect = () => ({ left: 0, top: 0, width: 512, height: 256 });
    canvas.dispatchEvent(
      new window.MouseEvent("pointermove", { clientX: 40, clientY: 20, bubbles: true }),
    );
    assert.equal(coords.textContent, "10, 5 · 128×64");
    await new Promise((r) => setTimeout(r, 160));
    assert.equal(
      politeEl.textContent,
      "Filled area at 2, 1",
      "pointer hover emits no live announcement",
    );
  } finally {
    cleanup();
  }
});

function attachMockCanvas2d(canvas) {
  let lastImageData = null;
  canvas.getBoundingClientRect = () => ({
    left: 0,
    top: 0,
    width: SCREEN_WIDTH,
    height: SCREEN_HEIGHT,
  });
  canvas.getContext = () => ({
    createImageData: (width, height) => ({
      width,
      height,
      data: new Uint8ClampedArray(width * height * 4),
    }),
    putImageData: (img) => {
      lastImageData = img;
    },
    fillRect: () => {},
  });
  return {
    getRenderedPixel: (x, y) => {
      if (!lastImageData) return 0;
      const idx = (y * lastImageData.width + x) * 4;
      return lastImageData.data[idx + 3] > 0 ? 1 : 0;
    },
  };
}

function dispatchPointer(window, target, type, x, y, pointerId = 1) {
  const ev = new window.MouseEvent(type, {
    bubbles: true,
    cancelable: true,
    button: 0,
    clientX: x,
    clientY: y,
  });
  Object.defineProperty(ev, "pointerId", { value: pointerId });
  target.dispatchEvent(ev);
}

test("/paint/ scopes single-character shortcuts to #paint-canvas focus and announces changes", async () => {
  const { window, document, ctrl, cleanup } = setupPaintDom({ serialSupported: false });
  try {
    const canvas = document.getElementById("paint-canvas");
    const docsLink = document.querySelector('header nav a[href="/docs/"]');
    const checkerBtn = document.getElementById("paint-checkerboard");

    // Focus on header navigation link: unmodified single-key shortcuts must not switch tools or checkerboard
    docsLink.focus();
    for (const key of ["e", "l", "r", "f", "c"]) {
      docsLink.dispatchEvent(
        new window.KeyboardEvent("keydown", { key, bubbles: true, cancelable: true }),
      );
    }
    assert.equal(
      ctrl.getTool(),
      "pencil",
      "header link focus must ignore single-character tool shortcuts",
    );
    assert.equal(
      checkerBtn.getAttribute("aria-pressed"),
      "false",
      "header link focus must ignore C shortcut",
    );

    // Focus on toolbar button: unmodified single-key shortcuts must not activate
    checkerBtn.focus();
    checkerBtn.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "l", bubbles: true, cancelable: true }),
    );
    checkerBtn.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "c", bubbles: true, cancelable: true }),
    );
    assert.equal(
      ctrl.getTool(),
      "pencil",
      "toolbar button focus must ignore single-character tool shortcuts",
    );
    assert.equal(
      checkerBtn.getAttribute("aria-pressed"),
      "false",
      "toolbar button focus must ignore C shortcut",
    );

    // Focus on #paint-canvas: single-key shortcuts work and announce via polite live region
    canvas.focus();
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "l", bubbles: true, cancelable: true }),
    );
    assert.equal(ctrl.getTool(), "line");
    await new Promise((r) => setTimeout(r, 70));
    assert.equal(
      document.getElementById("a11y-announce-polite")?.textContent,
      "Line tool selected",
    );

    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "r", bubbles: true, cancelable: true }),
    );
    assert.equal(ctrl.getTool(), "rect");
    assert.equal(
      document.getElementById("a11y-announce-polite")?.textContent,
      "Rectangle tool selected",
    );

    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "e", bubbles: true, cancelable: true }),
    );
    assert.equal(ctrl.getTool(), "eraser");
    assert.equal(
      document.getElementById("a11y-announce-polite")?.textContent,
      "Eraser tool selected",
    );

    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "f", bubbles: true, cancelable: true }),
    );
    assert.equal(ctrl.getTool(), "fill");
    assert.equal(
      document.getElementById("a11y-announce-polite")?.textContent,
      "Fill tool selected",
    );

    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "p", bubbles: true, cancelable: true }),
    );
    assert.equal(ctrl.getTool(), "pencil");
    assert.equal(
      document.getElementById("a11y-announce-polite")?.textContent,
      "Pencil tool selected",
    );

    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "c", bubbles: true, cancelable: true }),
    );
    assert.equal(checkerBtn.getAttribute("aria-pressed"), "true");
    assert.equal(
      document.getElementById("a11y-announce-polite")?.textContent,
      "Checkerboard pattern on",
    );

    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "c", bubbles: true, cancelable: true }),
    );
    assert.equal(checkerBtn.getAttribute("aria-pressed"), "false");
    assert.equal(
      document.getElementById("a11y-announce-polite")?.textContent,
      "Checkerboard pattern off",
    );

    // Draw a pixel, blur to header link, and verify global Ctrl+Z / Ctrl+Y still work
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: " ", bubbles: true, cancelable: true }),
    );
    assert.equal(getPixel(ctrl.getPixels(), 0, 0), 1);

    docsLink.focus();
    docsLink.dispatchEvent(
      new window.KeyboardEvent("keydown", {
        key: "z",
        ctrlKey: true,
        bubbles: true,
        cancelable: true,
      }),
    );
    assert.equal(getPixel(ctrl.getPixels(), 0, 0), 0, "Ctrl+Z undo remains active globally");

    docsLink.dispatchEvent(
      new window.KeyboardEvent("keydown", {
        key: "y",
        ctrlKey: true,
        bubbles: true,
        cancelable: true,
      }),
    );
    assert.equal(getPixel(ctrl.getPixels(), 0, 0), 1, "Ctrl+Y redo remains active globally");
  } finally {
    cleanup();
  }
});

test("/paint/ supports keyboard two-point line & rect drawing with live preview and cancellation", () => {
  const { window, document, ctrl, cleanup } = setupPaintDom({ serialSupported: false });
  try {
    const canvas = document.getElementById("paint-canvas");
    const mock2d = attachMockCanvas2d(canvas);
    canvas.focus();

    // Line tool via keyboard: (0,0) -> (5,0)
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "l", bubbles: true, cancelable: true }),
    );
    assert.equal(ctrl.getTool(), "line");
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: " ", bubbles: true, cancelable: true }),
    );
    assert.equal(
      getPixel(ctrl.getPixels(), 0, 0),
      0,
      "first Space sets anchor without committing yet",
    );
    assert.equal(mock2d.getRenderedPixel(0, 0), 1, "anchor preview is rendered");

    for (let i = 0; i < 5; i++) {
      canvas.dispatchEvent(
        new window.KeyboardEvent("keydown", { key: "ArrowRight", bubbles: true, cancelable: true }),
      );
    }
    assert.equal(mock2d.getRenderedPixel(3, 0), 1, "live line preview updates as arrow keys move");
    assert.equal(
      getPixel(ctrl.getPixels(), 3, 0),
      0,
      "preview is not committed before second Space",
    );

    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: " ", bubbles: true, cancelable: true }),
    );
    for (let x = 0; x <= 5; x++) {
      assert.equal(getPixel(ctrl.getPixels(), x, 0), 1, `committed line pixel (${x}, 0)`);
    }

    // Rectangle tool via keyboard: (5,2) -> (8,5)
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "r", bubbles: true, cancelable: true }),
    );
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "ArrowDown", bubbles: true, cancelable: true }),
    );
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "ArrowDown", bubbles: true, cancelable: true }),
    );
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "Enter", bubbles: true, cancelable: true }),
    );
    for (let i = 0; i < 3; i++) {
      canvas.dispatchEvent(
        new window.KeyboardEvent("keydown", { key: "ArrowRight", bubbles: true, cancelable: true }),
      );
      canvas.dispatchEvent(
        new window.KeyboardEvent("keydown", { key: "ArrowDown", bubbles: true, cancelable: true }),
      );
    }
    assert.equal(
      mock2d.getRenderedPixel(8, 5),
      1,
      "live rectangle preview updates as arrow keys move",
    );
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "Enter", bubbles: true, cancelable: true }),
    );
    assert.equal(getPixel(ctrl.getPixels(), 5, 2), 1);
    assert.equal(getPixel(ctrl.getPixels(), 8, 5), 1);
    assert.equal(getPixel(ctrl.getPixels(), 6, 3), 0, "rectangle interior remains empty");

    // Escape cancels active anchor and clears preview
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "l", bubbles: true, cancelable: true }),
    );
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "ArrowDown", bubbles: true, cancelable: true }),
    );
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: " ", bubbles: true, cancelable: true }),
    ); // anchor at (8, 6)
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "ArrowRight", bubbles: true, cancelable: true }),
    );
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "ArrowRight", bubbles: true, cancelable: true }),
    ); // (10, 6)
    assert.equal(mock2d.getRenderedPixel(10, 6), 1, "preview visible before Escape");
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true, cancelable: true }),
    );
    assert.equal(mock2d.getRenderedPixel(10, 6), 0, "Escape clears preview");
    assert.equal(getPixel(ctrl.getPixels(), 10, 6), 0, "Escape does not commit pixels");

    // Blur cancels active anchor
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: " ", bubbles: true, cancelable: true }),
    ); // anchor at (10, 6)
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "ArrowRight", bubbles: true, cancelable: true }),
    ); // (11, 6)
    assert.equal(mock2d.getRenderedPixel(11, 6), 1);
    canvas.blur();
    assert.equal(mock2d.getRenderedPixel(11, 6), 0, "blur clears active anchor preview");

    // Opening dither dialog cancels active anchor
    canvas.focus();
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: " ", bubbles: true, cancelable: true }),
    ); // anchor at (11, 6)
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "ArrowRight", bubbles: true, cancelable: true }),
    ); // (12, 6)
    assert.equal(mock2d.getRenderedPixel(12, 6), 1);
    ctrl.openDitherWithRgba(new Uint8ClampedArray(SCREEN_WIDTH * SCREEN_HEIGHT * 4));
    assert.equal(
      mock2d.getRenderedPixel(12, 6),
      0,
      "opening dither dialog clears active anchor preview",
    );
    document.getElementById("dither-cancel").click();
  } finally {
    cleanup();
  }
});

test("/paint/ supports single-pointer two-point line & rect drawing while preserving drag drawing", () => {
  const { window, document, ctrl, cleanup } = setupPaintDom({ serialSupported: false });
  try {
    const canvas = document.getElementById("paint-canvas");
    const mock2d = attachMockCanvas2d(canvas);

    // Select Line tool
    document.querySelector('.paint-tool[data-tool="line"]').click();

    // Two-point click line: click (2, 2), hover (6, 2), click (6, 2)
    dispatchPointer(window, canvas, "pointerdown", 2, 2);
    dispatchPointer(window, canvas, "pointerup", 2, 2);
    assert.equal(getPixel(ctrl.getPixels(), 2, 2), 0, "first click sets anchor without committing");
    assert.equal(mock2d.getRenderedPixel(2, 2), 1, "first click renders anchor preview");

    dispatchPointer(window, canvas, "pointermove", 6, 2);
    assert.equal(mock2d.getRenderedPixel(4, 2), 1, "hover updates line preview");
    assert.equal(getPixel(ctrl.getPixels(), 4, 2), 0, "hover does not commit");

    dispatchPointer(window, canvas, "pointerdown", 6, 2);
    dispatchPointer(window, canvas, "pointerup", 6, 2);
    for (let x = 2; x <= 6; x++) {
      assert.equal(
        getPixel(ctrl.getPixels(), x, 2),
        1,
        `two-point click committed line pixel (${x}, 2)`,
      );
    }

    // Same-pixel double-click commits a 1-pixel point and clears anchorPt
    dispatchPointer(window, canvas, "pointerdown", 20, 20);
    dispatchPointer(window, canvas, "pointerup", 20, 20);
    dispatchPointer(window, canvas, "pointerdown", 20, 20);
    dispatchPointer(window, canvas, "pointerup", 20, 20);
    assert.equal(
      getPixel(ctrl.getPixels(), 20, 20),
      1,
      "same-pixel double-click commits 1-pixel point",
    );

    // Next click at (25, 20) starts a fresh anchor (does not draw from (20, 20)), and Escape cancels it
    dispatchPointer(window, canvas, "pointerdown", 25, 20);
    dispatchPointer(window, canvas, "pointerup", 25, 20);
    assert.equal(
      getPixel(ctrl.getPixels(), 22, 20),
      0,
      "previous anchor was cleared after double-click",
    );
    dispatchPointer(window, canvas, "pointermove", 28, 20);
    assert.equal(mock2d.getRenderedPixel(27, 20), 1, "new anchor preview active");
    document.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true, cancelable: true }),
    );
    assert.equal(
      mock2d.getRenderedPixel(27, 20),
      0,
      "Escape cancels pointer anchor preview even without canvas focus",
    );

    // Preserved press-drag-release drawing for Rectangle
    document.querySelector('.paint-tool[data-tool="rect"]').click();
    dispatchPointer(window, canvas, "pointerdown", 30, 10);
    dispatchPointer(window, canvas, "pointermove", 34, 14);
    dispatchPointer(window, canvas, "pointerup", 34, 14);
    assert.equal(getPixel(ctrl.getPixels(), 30, 10), 1, "drag rect top-left committed");
    assert.equal(getPixel(ctrl.getPixels(), 34, 14), 1, "drag rect bottom-right committed");
    assert.equal(getPixel(ctrl.getPixels(), 32, 12), 0, "drag rect interior empty");

    // Two-point click Rectangle: click (40, 10), hover (43, 13), click (43, 13)
    dispatchPointer(window, canvas, "pointerdown", 40, 10);
    dispatchPointer(window, canvas, "pointerup", 40, 10);
    dispatchPointer(window, canvas, "pointermove", 43, 13);
    assert.equal(mock2d.getRenderedPixel(43, 13), 1, "hover updates rect preview");
    dispatchPointer(window, canvas, "pointerdown", 43, 13);
    dispatchPointer(window, canvas, "pointerup", 43, 13);
    assert.equal(getPixel(ctrl.getPixels(), 40, 10), 1);
    assert.equal(getPixel(ctrl.getPixels(), 43, 13), 1);
    assert.equal(getPixel(ctrl.getPixels(), 41, 11), 0);
  } finally {
    cleanup();
  }
});

test("/paint/ honors checkerboard in keyboard pencil and line drawing without pushing empty history", () => {
  const { window, document, ctrl, cleanup } = setupPaintDom({ serialSupported: false });
  try {
    const canvas = document.getElementById("paint-canvas");
    const undoBtn = document.getElementById("paint-undo");
    canvas.focus();

    // Enable checkerboard via canvas-focused C shortcut
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "c", bubbles: true, cancelable: true }),
    );
    assert.equal(
      document.getElementById("paint-checkerboard").getAttribute("aria-pressed"),
      "true",
    );

    // Move to odd-parity pixel (7, 0) and press Space -> skipped, no history pushed
    for (let i = 0; i < 7; i++) {
      canvas.dispatchEvent(
        new window.KeyboardEvent("keydown", { key: "ArrowRight", bubbles: true, cancelable: true }),
      );
    }
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: " ", bubbles: true, cancelable: true }),
    );
    assert.equal(
      getPixel(ctrl.getPixels(), 7, 0),
      0,
      "odd-parity pixel skipped when checkerboard is enabled",
    );
    assert.equal(undoBtn.disabled, true, "skipped pixel does not push empty snapshot to history");

    // Move to even-parity pixel (6, 0) and press Space -> drawn, history pushed
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "ArrowLeft", bubbles: true, cancelable: true }),
    );
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: " ", bubbles: true, cancelable: true }),
    );
    assert.equal(
      getPixel(ctrl.getPixels(), 6, 0),
      1,
      "even-parity pixel drawn when checkerboard is enabled",
    );
    assert.equal(undoBtn.disabled, false, "drawn pixel pushes snapshot to history");

    // Keyboard line with checkerboard enabled draws only even-parity pixels along (6, 2)..(10, 2)
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "l", bubbles: true, cancelable: true }),
    );
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "ArrowDown", bubbles: true, cancelable: true }),
    );
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "ArrowDown", bubbles: true, cancelable: true }),
    );
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: " ", bubbles: true, cancelable: true }),
    );
    for (let i = 0; i < 4; i++) {
      canvas.dispatchEvent(
        new window.KeyboardEvent("keydown", { key: "ArrowRight", bubbles: true, cancelable: true }),
      );
    }
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: " ", bubbles: true, cancelable: true }),
    );
    assert.equal(getPixel(ctrl.getPixels(), 6, 2), 1);
    assert.equal(getPixel(ctrl.getPixels(), 7, 2), 0);
    assert.equal(getPixel(ctrl.getPixels(), 8, 2), 1);
    assert.equal(getPixel(ctrl.getPixels(), 9, 2), 0);
    assert.equal(getPixel(ctrl.getPixels(), 10, 2), 1);
  } finally {
    cleanup();
  }
});

test("/paint/ reports USB picker failure and full PIN/Bad USB/U2F guidance on NoCliError", async () => {
  {
    const { document, cleanup } = setupPaintDom({
      serialSupported: true,
      requestImpl: async () => {
        throw new Error("Picker blocked");
      },
    });
    try {
      document.getElementById("paint-connect").click();
      for (
        let i = 0;
        i < 30 &&
        !document.getElementById("paint-device-status").textContent.includes("USB devices");
        i++
      ) {
        await new Promise((r) => setTimeout(r, 10));
      }
      assert.equal(
        document.getElementById("paint-device-status").textContent,
        "Couldn't open the list of USB devices: Picker blocked",
      );
    } finally {
      cleanup();
    }
  }

  {
    const root = await loadProto();
    const lockedMock = new MockFlipper(root, { locked: true });
    const { document, cleanup } = setupPaintDom({
      serialSupported: true,
      mockFlipper: lockedMock,
    });
    try {
      document.getElementById("paint-connect").click();
      const deadline = Date.now() + 15000;
      while (
        Date.now() < deadline &&
        !document.getElementById("paint-device-status").textContent.includes("PIN")
      ) {
        await new Promise((r) => setTimeout(r, 20));
      }
      const statusText = document.getElementById("paint-device-status").textContent;
      assert.match(statusText, /If it has a PIN, unlock it/);
      assert.match(statusText, /Bad USB or U2F/);
    } finally {
      cleanup();
    }
  }
});

// ---- 6. Native XBM & BM decoding ----------------------------------------

test("decodeXbmToPixels, parseXbmFile, and decodeBmToPixels roundtrip 128x64 bitmaps losslessly and reject invalid inputs", () => {
  const pixels = createPixelBuffer();
  drawLine(pixels, 0, 0, 127, 63, 1);
  drawRect(pixels, 12, 8, 50, 30, 1);
  setPixel(pixels, 127, 0, 1);
  setPixel(pixels, 0, 63, 1);

  const xbmBytes = encodePixelsToXbm(pixels);
  assert.deepEqual(
    decodeXbmToPixels(xbmBytes),
    pixels,
    "decodeXbmToPixels is exact inverse of encodePixelsToXbm",
  );

  // XBM C-header roundtrip (with comments and trailing comma)
  const xbmText = `/* Flipper bitmap */\n${formatXbmFile(xbmBytes, "icon_test")}`;
  const parsedXbm = parseXbmFile(xbmText);
  assert.equal(parsedXbm.width, 128);
  assert.equal(parsedXbm.height, 64);
  assert.deepEqual(parsedXbm.xbmBytes, xbmBytes);
  assert.deepEqual(parsedXbm.pixels, pixels);

  // Uncompressed .bm binary roundtrip
  const bmBytes = encodeXbmToBm(xbmBytes);
  const parsedBm = decodeBmToPixels(bmBytes);
  assert.equal(parsedBm.width, 128);
  assert.equal(parsedBm.height, 64);
  assert.deepEqual(parsedBm.xbmBytes, xbmBytes);
  assert.deepEqual(parsedBm.pixels, pixels);

  // Malformed XBM errors
  assert.throws(() => parseXbmFile(""), /empty/i);
  assert.throws(() => parseXbmFile("static unsigned char a_bits[] = { 0x00 };"), /_width|_height/i);
  assert.throws(
    () =>
      parseXbmFile(
        "#define a_width 64\n#define a_height 32\nstatic unsigned char a_bits[] = { 0x00 };",
      ),
    /Unsupported XBM dimensions \(64×32\)/,
  );
  assert.throws(
    () =>
      parseXbmFile(
        "#define a_width 128\n#define a_height 64\nstatic unsigned char a_bits[] = { 0x01, 0x02 };",
      ),
    /expected 1024 bytes, got 2/i,
  );
  assert.throws(
    () => parseXbmFile("#define a_width 128\n#define a_height 64\nno braces here"),
    /missing bitmap byte array/i,
  );

  // Invalid / compressed BM errors
  assert.throws(() => decodeBmToPixels(new Uint8Array(0)), /empty/i);
  const compressedBm = new Uint8Array(1025);
  compressedBm[0] = 0x01;
  assert.throws(() => decodeBmToPixels(compressedBm), /Heatshrink|Compressed/i);
  const unknownHeaderBm = new Uint8Array(1025);
  unknownHeaderBm[0] = 0x02;
  assert.throws(() => decodeBmToPixels(unknownHeaderBm), /0x02/);
  assert.throws(() => decodeBmToPixels(new Uint8Array(500)), /Invalid BM file size \(500 bytes\)/);
  assert.throws(
    () => decodeBmToPixels(new Uint8Array(1026)),
    /Invalid BM file size \(1026 bytes\)/,
  );
});

// ---- 7. Draft autosave, recovery banner, and unload guard ---------------

test("/paint/ autosaves drafts after debounce, flushes on pagehide/visibilitychange, and survives storage errors", async () => {
  // 1. Debounced autosave & compact schema (< 2 KB)
  {
    const { window, document, ctrl, cleanup } = setupPaintDom({ autosaveDebounceMs: 30 });
    try {
      const canvas = document.getElementById("paint-canvas");
      canvas.focus();
      canvas.dispatchEvent(
        new window.KeyboardEvent("keydown", { key: " ", bubbles: true, cancelable: true }),
      );
      assert.equal(
        window.localStorage.getItem(PAINT_DRAFT_STORAGE_KEY),
        null,
        "not saved synchronously before debounce",
      );

      await new Promise((r) => setTimeout(r, 60));
      const raw = window.localStorage.getItem(PAINT_DRAFT_STORAGE_KEY);
      assert.ok(raw, "draft saved to localStorage after debounce");
      assert.ok(raw.length < 2048, `serialized draft stays under 2 KB (got ${raw.length} bytes)`);
      const parsed = JSON.parse(raw);
      assert.equal(parsed.v, 1);
      assert.equal(parsed.width, 128);
      assert.equal(parsed.height, 64);
      assert.equal(typeof parsed.savedAt, "number");
      assert.equal(typeof parsed.xbm, "string");

      // Undo back to empty clears draft after debounce
      document.getElementById("paint-undo").click();
      await new Promise((r) => setTimeout(r, 60));
      assert.equal(
        window.localStorage.getItem(PAINT_DRAFT_STORAGE_KEY),
        null,
        "empty canvas clears stored draft",
      );

      // Redo re-saves draft
      document.getElementById("paint-redo").click();
      await new Promise((r) => setTimeout(r, 60));
      assert.ok(window.localStorage.getItem(PAINT_DRAFT_STORAGE_KEY), "redo persists draft again");
      assert.equal(getPixel(ctrl.getPixels(), 0, 0), 1);
    } finally {
      cleanup();
    }
  }

  // 2. Immediate flush on pagehide and hidden visibilitychange
  {
    const { window, document, cleanup } = setupPaintDom({ autosaveDebounceMs: 5000 });
    try {
      const canvas = document.getElementById("paint-canvas");
      canvas.focus();
      canvas.dispatchEvent(
        new window.KeyboardEvent("keydown", { key: " ", bubbles: true, cancelable: true }),
      );
      assert.equal(window.localStorage.getItem(PAINT_DRAFT_STORAGE_KEY), null);

      window.dispatchEvent(new window.Event("pagehide"));
      const afterPageHide = window.localStorage.getItem(PAINT_DRAFT_STORAGE_KEY);
      assert.ok(afterPageHide, "pagehide flushes draft immediately");

      // Draw another pixel and flush via hidden visibilitychange
      canvas.dispatchEvent(
        new window.KeyboardEvent("keydown", { key: "ArrowRight", bubbles: true, cancelable: true }),
      );
      canvas.dispatchEvent(
        new window.KeyboardEvent("keydown", { key: " ", bubbles: true, cancelable: true }),
      );
      Object.defineProperty(document, "visibilityState", { value: "hidden", configurable: true });
      document.dispatchEvent(new window.Event("visibilitychange"));
      const afterVis = window.localStorage.getItem(PAINT_DRAFT_STORAGE_KEY);
      assert.notEqual(
        afterVis,
        afterPageHide,
        "hidden visibilitychange flushes latest draft immediately",
      );
    } finally {
      cleanup();
    }
  }

  // 3. Throwing localStorage never breaks drawing or exporting
  {
    const brokenStorage = {
      getItem() {
        throw new Error("SecurityError");
      },
      setItem() {
        throw new Error("QuotaExceededError");
      },
      removeItem() {
        throw new Error("SecurityError");
      },
    };
    const { window, document, ctrl, downloads, cleanup } = setupPaintDom({
      draftStorage: brokenStorage,
      autosaveDebounceMs: 0,
    });
    try {
      const canvas = document.getElementById("paint-canvas");
      canvas.focus();
      canvas.dispatchEvent(
        new window.KeyboardEvent("keydown", { key: " ", bubbles: true, cancelable: true }),
      );
      assert.equal(getPixel(ctrl.getPixels(), 0, 0), 1);
      ctrl.exportXbm();
      assert.ok(downloads.some((d) => d.filename.endsWith(".xbm")));
    } finally {
      cleanup();
    }
  }
});

test("/paint/ shows draft recovery banner on reload, restores with undo history, and discards cleanly", async () => {
  // Produce a real saved draft from session 1
  let savedRaw = null;
  const expectedPixels = createPixelBuffer();
  drawRect(expectedPixels, 4, 4, 20, 12, 1);
  {
    const { window, ctrl, cleanup } = setupPaintDom({ autosaveDebounceMs: 0 });
    try {
      ctrl.setPixels(expectedPixels);
      savedRaw = window.localStorage.getItem(PAINT_DRAFT_STORAGE_KEY);
      assert.ok(savedRaw);
    } finally {
      cleanup();
    }
  }

  // Session 2: banner appears without auto-overwriting blank canvas; pagehide before restore preserves draft
  {
    const { window, document, ctrl, cleanup } = setupPaintDom({
      initialDraft: savedRaw,
      autosaveDebounceMs: 0,
    });
    try {
      const banner = document.getElementById("paint-draft-banner");
      assert.equal(banner.hidden, false, "recovery banner is visible when a valid draft exists");
      assert.equal(getPixel(ctrl.getPixels(), 4, 4), 0, "canvas stays blank until user restores");
      assert.equal(ctrl.isDirty(), false, "fresh canvas is not dirty before restore");

      window.dispatchEvent(new window.Event("pagehide"));
      assert.equal(
        window.localStorage.getItem(PAINT_DRAFT_STORAGE_KEY),
        savedRaw,
        "pagehide before user edits does not clobber stored draft",
      );

      ctrl.exportXbm();
      assert.equal(
        window.localStorage.getItem(PAINT_DRAFT_STORAGE_KEY),
        savedRaw,
        "exporting while the recovery banner is unanswered keeps the stored draft",
      );

      // Click Restore draft
      const restoreBtn = document.getElementById("paint-draft-restore");
      restoreBtn.focus();
      restoreBtn.click();
      assert.equal(banner.hidden, true, "banner hides after restoring");
      assert.deepEqual(ctrl.getPixels(), expectedPixels, "exact 128x64 pixels restored");
      assert.equal(
        document.getElementById("paint-undo").disabled,
        false,
        "restore pushes an undoable history entry",
      );
      await new Promise((r) => setTimeout(r, 70));
      assert.equal(
        document.getElementById("a11y-announce-polite")?.textContent,
        "Draft restored onto canvas",
      );

      // Undo reverts the restore cleanly
      document.getElementById("paint-undo").click();
      assert.equal(getPixel(ctrl.getPixels(), 4, 4), 0, "undo reverts restored draft");
    } finally {
      cleanup();
    }
  }

  // Session 3: Discard clears stored draft and hides banner
  {
    const { window, document, ctrl, cleanup } = setupPaintDom({
      initialDraft: savedRaw,
      autosaveDebounceMs: 0,
    });
    try {
      const banner = document.getElementById("paint-draft-banner");
      assert.equal(banner.hidden, false);
      document.getElementById("paint-draft-discard").click();
      assert.equal(banner.hidden, true, "banner hides after discard");
      assert.equal(
        window.localStorage.getItem(PAINT_DRAFT_STORAGE_KEY),
        null,
        "stored draft removed",
      );
      assert.equal(ctrl.isDirty(), false);
      await new Promise((r) => setTimeout(r, 70));
      assert.equal(
        document.getElementById("a11y-announce-polite")?.textContent,
        "Saved draft discarded",
      );
    } finally {
      cleanup();
    }
  }

  // Corrupt draft is ignored without showing banner
  {
    const { document, cleanup } = setupPaintDom({
      initialDraft: "{not-valid-json",
      autosaveDebounceMs: 0,
    });
    try {
      assert.equal(document.getElementById("paint-draft-banner").hidden, true);
    } finally {
      cleanup();
    }
  }
});

test("/paint/ guards navigation with beforeunload when dirty and clears on export, clear, or destroy", () => {
  const { window, document, ctrl, cleanup } = setupPaintDom({ autosaveDebounceMs: 5000 });
  try {
    // Stub toDataURL so exportPng(1) and exportPng(4) succeed in JSDOM
    window.HTMLCanvasElement.prototype.toDataURL = () => "data:image/png;base64,AA==";

    const fireBeforeUnload = () => {
      const ev = new window.Event("beforeunload", { cancelable: true });
      window.dispatchEvent(ev);
      return ev.defaultPrevented;
    };

    assert.equal(ctrl.isDirty(), false);
    assert.equal(fireBeforeUnload(), false, "unmodified canvas does not trigger beforeunload");

    // Draw a pixel -> dirty
    const canvas = document.getElementById("paint-canvas");
    canvas.focus();
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: " ", bubbles: true, cancelable: true }),
    );
    assert.equal(ctrl.isDirty(), true);
    assert.equal(fireBeforeUnload(), true, "dirty canvas triggers beforeunload warning");

    // Exporting XBM clears dirty flag
    ctrl.exportXbm();
    assert.equal(ctrl.isDirty(), false);
    assert.equal(fireBeforeUnload(), false, "no beforeunload after XBM export");

    // Draw again -> export BM clears dirty flag
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "ArrowRight", bubbles: true, cancelable: true }),
    );
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: " ", bubbles: true, cancelable: true }),
    );
    assert.equal(ctrl.isDirty(), true);
    ctrl.exportBm();
    assert.equal(ctrl.isDirty(), false);
    assert.equal(fireBeforeUnload(), false, "no beforeunload after BM export");

    // Draw again -> export PNG 1x and 4x clear dirty flag
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "ArrowRight", bubbles: true, cancelable: true }),
    );
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: " ", bubbles: true, cancelable: true }),
    );
    assert.equal(ctrl.isDirty(), true);
    ctrl.exportPng(1);
    assert.equal(ctrl.isDirty(), false);

    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "ArrowRight", bubbles: true, cancelable: true }),
    );
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: " ", bubbles: true, cancelable: true }),
    );
    assert.equal(ctrl.isDirty(), true);
    ctrl.exportPng(4);
    assert.equal(ctrl.isDirty(), false);

    // Draw again -> Clear clears dirty flag; Undo restores dirty flag
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "ArrowRight", bubbles: true, cancelable: true }),
    );
    canvas.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: " ", bubbles: true, cancelable: true }),
    );
    assert.equal(ctrl.isDirty(), true);
    document.getElementById("paint-clear").click();
    assert.equal(ctrl.isDirty(), false);
    assert.equal(fireBeforeUnload(), false, "clearing canvas resets dirty flag");

    document.getElementById("paint-undo").click();
    assert.equal(ctrl.isDirty(), true, "undoing clear restores dirty state");
    assert.equal(fireBeforeUnload(), true);

    // destroy() removes beforeunload listener and cancels timers cleanly
    ctrl.destroy();
    assert.equal(fireBeforeUnload(), false, "destroy removes beforeunload listener");
  } finally {
    cleanup();
  }
});

test("/paint/ clears saved draft on export, prevents lifecycle re-save, and resumes autosave on new edits", async () => {
  const exporters = [
    { name: "exportPng(1)", run: (ctrl) => ctrl.exportPng(1) },
    { name: "exportPng(4)", run: (ctrl) => ctrl.exportPng(4) },
    { name: "exportXbm", run: (ctrl) => ctrl.exportXbm() },
    { name: "exportBm", run: (ctrl) => ctrl.exportBm() },
  ];

  for (const exporter of exporters) {
    let persistedAfterLeave = null;
    {
      const { window, document, ctrl, cleanup } = setupPaintDom({ autosaveDebounceMs: 25 });
      try {
        window.HTMLCanvasElement.prototype.toDataURL = () => "data:image/png;base64,AA==";

        const buf = createPixelBuffer();
        drawRect(buf, 2, 2, 10, 10, 1);
        ctrl.setPixels(buf);
        ctrl.flushAutosave();
        assert.ok(
          window.localStorage.getItem(PAINT_DRAFT_STORAGE_KEY),
          `${exporter.name}: draft exists in localStorage before export`,
        );

        // Make one more edit with a pending debounce timer to verify timer cancellation
        const canvas = document.getElementById("paint-canvas");
        canvas.focus();
        canvas.dispatchEvent(
          new window.KeyboardEvent("keydown", { key: " ", bubbles: true, cancelable: true }),
        );
        assert.equal(ctrl.isDirty(), true);

        exporter.run(ctrl);
        assert.equal(ctrl.isDirty(), false, `${exporter.name}: clears dirty flag`);
        assert.equal(
          window.localStorage.getItem(PAINT_DRAFT_STORAGE_KEY),
          null,
          `${exporter.name}: clears saved draft from localStorage`,
        );

        // Wait past debounce window to ensure cancelled timer does not re-write draft
        await new Promise((r) => setTimeout(r, 40));
        assert.equal(
          window.localStorage.getItem(PAINT_DRAFT_STORAGE_KEY),
          null,
          `${exporter.name}: cancelled autosave timer does not re-save draft`,
        );

        // Lifecycle flushes after export must not re-save the exported canvas
        Object.defineProperty(document, "visibilityState", {
          value: "hidden",
          configurable: true,
        });
        document.dispatchEvent(new window.Event("visibilitychange"));
        window.dispatchEvent(new window.Event("pagehide"));
        persistedAfterLeave = window.localStorage.getItem(PAINT_DRAFT_STORAGE_KEY);
        assert.equal(
          persistedAfterLeave,
          null,
          `${exporter.name}: pagehide and hidden visibilitychange do not re-save draft`,
        );
      } finally {
        cleanup();
      }
    }

    // Simulated reload: no draft banner should appear
    {
      const { window, document, cleanup } = setupPaintDom({
        initialDraft: persistedAfterLeave ?? undefined,
        autosaveDebounceMs: 0,
      });
      try {
        assert.equal(
          window.localStorage.getItem(PAINT_DRAFT_STORAGE_KEY),
          null,
          `${exporter.name}: localStorage remains empty on reload`,
        );
        assert.equal(
          document.getElementById("paint-draft-banner").hidden,
          true,
          `${exporter.name}: draft recovery banner stays hidden on reload`,
        );
      } finally {
        cleanup();
      }
    }
  }

  // Subsequent edit after export sets isDirty and hasLocalEdits again so autosave persists new work,
  // and a failed PNG export (empty dataUrl) preserves the draft state.
  {
    const { window, document, ctrl, cleanup } = setupPaintDom({ autosaveDebounceMs: 0 });
    try {
      window.HTMLCanvasElement.prototype.toDataURL = () => "data:image/png;base64,AA==";

      const canvas = document.getElementById("paint-canvas");
      canvas.focus();
      canvas.dispatchEvent(
        new window.KeyboardEvent("keydown", { key: " ", bubbles: true, cancelable: true }),
      );
      assert.ok(window.localStorage.getItem(PAINT_DRAFT_STORAGE_KEY));

      ctrl.exportXbm();
      assert.equal(ctrl.isDirty(), false);
      assert.equal(window.localStorage.getItem(PAINT_DRAFT_STORAGE_KEY), null);

      // Make a new edit after export
      canvas.dispatchEvent(
        new window.KeyboardEvent("keydown", { key: "ArrowRight", bubbles: true, cancelable: true }),
      );
      canvas.dispatchEvent(
        new window.KeyboardEvent("keydown", { key: " ", bubbles: true, cancelable: true }),
      );
      assert.equal(ctrl.isDirty(), true, "new edit after export marks canvas dirty again");
      const savedAfterNewEdit = window.localStorage.getItem(PAINT_DRAFT_STORAGE_KEY);
      assert.ok(savedAfterNewEdit, "new edit after export persists a fresh draft");

      // Failed PNG export (empty dataUrl) must preserve dirty state and stored draft
      window.HTMLCanvasElement.prototype.toDataURL = () => "";
      assert.equal(ctrl.exportPng(1), "");
      assert.equal(ctrl.isDirty(), true, "failed PNG export keeps dirty flag");
      assert.equal(
        window.localStorage.getItem(PAINT_DRAFT_STORAGE_KEY),
        savedAfterNewEdit,
        "failed PNG export preserves saved draft",
      );

      // Clear canvas and undo-to-blank still remove stored draft even when isDirty becomes false
      document.getElementById("paint-clear").click();
      assert.equal(ctrl.isDirty(), false);
      assert.equal(
        window.localStorage.getItem(PAINT_DRAFT_STORAGE_KEY),
        null,
        "clearing canvas removes saved draft",
      );
    } finally {
      cleanup();
    }
  }
});

// ---- 8. Native .xbm and .bm file upload routing -------------------------

function triggerFileUpload(window, input, file) {
  Object.defineProperty(input, "files", { value: [file], configurable: true });
  input.dispatchEvent(new window.Event("change", { bubbles: true }));
}

test("/paint/ imports exported .xbm and .bm files 1:1 without dither dialog, routes rasters to dither, and reports errors safely", async () => {
  const root = await loadProto();
  const mock = new MockFlipper(root);
  let rasterLoaded = false;
  const { window, document, ctrl, cleanup } = setupPaintDom({
    serialSupported: true,
    mockFlipper: mock,
    autosaveDebounceMs: 0,
    loadImageToRgba: async () => {
      rasterLoaded = true;
      return new Uint8ClampedArray(SCREEN_WIDTH * SCREEN_HEIGHT * 4);
    },
  });

  try {
    const uploadInput = document.getElementById("paint-upload-input");
    const uploadBtn = document.getElementById("paint-upload-btn");
    const ditherDialog = document.getElementById("dither-dialog");
    const statusEl = document.getElementById("paint-device-status");

    assert.ok(uploadInput.accept.includes(".xbm"), "file input accepts .xbm");
    assert.ok(uploadInput.accept.includes(".bm"), "file input accepts .bm");
    assert.match(uploadBtn.textContent, /XBM|BM/i, "upload button label reflects bitmap import");

    // Connect MockFlipper to verify Live Preview sync on import
    document.getElementById("paint-connect").click();
    for (let i = 0; i < 30 && !ctrl.isVirtualDisplayActive(); i++) {
      await new Promise((r) => setTimeout(r, 10));
    }
    assert.equal(ctrl.isVirtualDisplayActive(), true);

    // Draw a pattern and export XBM + BM
    const pattern = createPixelBuffer();
    drawLine(pattern, 2, 2, 120, 60, 1);
    drawRect(pattern, 10, 10, 30, 25, 1);
    ctrl.setPixels(pattern);
    const xbmText = ctrl.exportXbm();
    const bmBytes = ctrl.exportBm();

    // Clear canvas, then re-import .xbm
    document.getElementById("paint-clear").click();
    assert.equal(getPixel(ctrl.getPixels(), 10, 10), 0);

    const framesBeforeXbm = mock.virtualDisplayFrames.length;
    const xbmFile = { name: "icon.xbm", text: async () => xbmText };
    triggerFileUpload(window, uploadInput, xbmFile);
    await new Promise((r) => setTimeout(r, 20));

    assert.equal(ditherDialog.hasAttribute("open"), false, ".xbm import bypasses dither dialog");
    assert.deepEqual(ctrl.getPixels(), pattern, ".xbm import restores exact 128x64 pixels");
    assert.equal(
      document.getElementById("paint-undo").disabled,
      false,
      ".xbm import pushes undo step",
    );
    assert.ok(
      mock.virtualDisplayFrames.length > framesBeforeXbm,
      ".xbm import updates Live Preview",
    );

    // Clear canvas, then re-import .bm
    document.getElementById("paint-clear").click();
    assert.equal(getPixel(ctrl.getPixels(), 10, 10), 0);

    const bmFile = {
      name: "frame.bm",
      arrayBuffer: async () =>
        bmBytes.buffer.slice(bmBytes.byteOffset, bmBytes.byteOffset + bmBytes.byteLength),
    };
    triggerFileUpload(window, uploadInput, bmFile);
    await new Promise((r) => setTimeout(r, 20));

    assert.equal(ditherDialog.hasAttribute("open"), false, ".bm import bypasses dither dialog");
    assert.deepEqual(ctrl.getPixels(), pattern, ".bm import restores exact 128x64 pixels");

    // Error cases preserve existing canvas and display actionable error in #paint-device-status
    const malformedXbm = {
      name: "broken.xbm",
      text: async () => "#define bad_width 128\nnot valid",
    };
    triggerFileUpload(window, uploadInput, malformedXbm);
    await new Promise((r) => setTimeout(r, 20));
    assert.deepEqual(ctrl.getPixels(), pattern, "malformed .xbm preserves existing canvas");
    assert.match(statusEl.textContent, /Import failed:.*Invalid XBM/i);

    const truncatedBm = { name: "short.bm", arrayBuffer: async () => new Uint8Array(100).buffer };
    triggerFileUpload(window, uploadInput, truncatedBm);
    await new Promise((r) => setTimeout(r, 20));
    assert.deepEqual(ctrl.getPixels(), pattern, "truncated .bm preserves existing canvas");
    assert.match(statusEl.textContent, /Import failed:.*100 bytes/i);

    const compressedBytes = new Uint8Array(1025);
    compressedBytes[0] = 0x01;
    const compressedBm = { name: "compressed.bm", arrayBuffer: async () => compressedBytes.buffer };
    triggerFileUpload(window, uploadInput, compressedBm);
    await new Promise((r) => setTimeout(r, 20));
    assert.deepEqual(ctrl.getPixels(), pattern, "compressed 0x01 .bm preserves existing canvas");
    assert.match(statusEl.textContent, /Import failed:.*Heatshrink|Compressed/i);

    // Raster PNG still opens the dither dialog
    const pngFile = { name: "photo.png", type: "image/png" };
    triggerFileUpload(window, uploadInput, pngFile);
    await new Promise((r) => setTimeout(r, 20));
    assert.equal(rasterLoaded, true, "raster PNG routes to loadImageToRgba");
    assert.equal(ditherDialog.hasAttribute("open"), true, "raster PNG opens dither dialog");
    document.getElementById("dither-cancel").click();
  } finally {
    cleanup();
  }
});

test("/paint/ preserves keyboard focus across zoom limits, undo/redo limits, disconnect, and dither dialog Escape", async () => {
  const root = await loadProto();
  const mock = new MockFlipper(root);
  const { window, document, ctrl, cleanup } = setupPaintDom({
    serialSupported: true,
    mockFlipper: mock,
  });
  try {
    const zoomInBtn = document.getElementById("paint-zoom-in");
    const zoomOutBtn = document.getElementById("paint-zoom-out");
    const undoBtn = document.getElementById("paint-undo");
    const redoBtn = document.getElementById("paint-redo");
    const connectBtn = document.getElementById("paint-connect");
    const disconnectBtn = document.getElementById("paint-disconnect");
    const uploadBtn = document.getElementById("paint-upload-btn");
    const ditherDialog = document.getElementById("dither-dialog");
    const ditherCancelBtn = document.getElementById("dither-cancel");

    // 1. Zoom in to max -> disables zoomInBtn and transfers focus to zoomOutBtn
    zoomInBtn.focus();
    for (let i = 0; i < 8; i++) {
      if (!zoomInBtn.disabled) zoomInBtn.click();
    }
    assert.equal(zoomInBtn.disabled, true);
    assert.equal(document.activeElement, zoomOutBtn, "focus moves to zoom-out at max zoom");

    // 2. Zoom out to min -> disables zoomOutBtn and transfers focus to zoomInBtn
    zoomOutBtn.focus();
    for (let i = 0; i < 8; i++) {
      if (!zoomOutBtn.disabled) zoomOutBtn.click();
    }
    assert.equal(zoomOutBtn.disabled, true);
    assert.equal(document.activeElement, zoomInBtn, "focus moves to zoom-in at min zoom");

    // 3. Undo to empty history -> disables undoBtn and transfers focus to redoBtn
    const nextBuf = createPixelBuffer();
    setPixel(nextBuf, 1, 1, 1);
    ctrl.setPixels(nextBuf);
    assert.equal(undoBtn.disabled, false);
    undoBtn.focus();
    undoBtn.click();
    assert.equal(undoBtn.disabled, true);
    assert.equal(document.activeElement, redoBtn, "focus moves to redo when undo disables");

    // 4. Redo to tip -> disables redoBtn and transfers focus to undoBtn
    redoBtn.focus();
    redoBtn.click();
    assert.equal(redoBtn.disabled, true);
    assert.equal(document.activeElement, undoBtn, "focus moves to undo when redo disables");

    // 5. Connect (disables connectBtn while connecting -> moves to canvas), then Disconnect while focused on disconnectBtn -> focus moves to connectBtn
    const canvas = document.getElementById("paint-canvas");
    connectBtn.focus();
    connectBtn.click();
    await new Promise((r) => setTimeout(r, 30));
    assert.equal(disconnectBtn.hidden, false);
    assert.equal(
      document.activeElement,
      canvas,
      "focus moves to canvas instead of body while connecting",
    );
    disconnectBtn.focus();
    disconnectBtn.click();
    for (let i = 0; i < 100 && document.activeElement !== connectBtn; i++) {
      await new Promise((r) => setTimeout(r, 10));
    }
    assert.equal(disconnectBtn.hidden, true);
    assert.equal(document.activeElement, connectBtn, "focus moves to connect on disconnect");

    // 6. Native cancel event (Escape) on #dither-dialog closes dialog and restores focus to #paint-upload-btn
    const rgba = new Uint8ClampedArray(128 * 64 * 4).fill(200);
    ctrl.openDitherWithRgba(rgba);
    assert.equal(ditherDialog.hasAttribute("open"), true);
    ditherCancelBtn.focus();
    const cancelEv = new window.Event("cancel", { cancelable: true });
    ditherDialog.dispatchEvent(cancelEv);
    assert.equal(cancelEv.defaultPrevented, true);
    assert.equal(ditherDialog.hasAttribute("open"), false);
    assert.equal(
      document.activeElement,
      uploadBtn,
      "focus returns to upload trigger on dither dialog cancel",
    );
  } finally {
    cleanup();
  }
});

test("renderPixelsToCanvas reuses ImageData per context and clears previously dark pixels when redrawn blank", () => {
  let createImageDataCalls = 0;
  let putImageDataCalls = 0;
  let lastImg = null;
  const ctx = {
    createImageData(w, h) {
      createImageDataCalls++;
      return { width: w, height: h, data: new Uint8ClampedArray(w * h * 4) };
    },
    putImageData(img) {
      putImageDataCalls++;
      lastImg = img;
    },
  };
  const canvas = {
    width: 0,
    height: 0,
    getContext(type) {
      return type === "2d" ? ctx : null;
    },
  };

  const darkPixels = createPixelBuffer();
  setPixel(darkPixels, 0, 0, 1);
  setPixel(darkPixels, SCREEN_WIDTH - 1, SCREEN_HEIGHT - 1, 1);

  assert.equal(renderPixelsToCanvas(canvas, darkPixels), true);
  assert.equal(createImageDataCalls, 1);
  assert.equal(putImageDataCalls, 1);
  assert.deepEqual(Array.from(lastImg.data.subarray(0, 4)), [0x11, 0x11, 0x11, 0xff]);
  const lastOff = (SCREEN_WIDTH * SCREEN_HEIGHT - 1) * 4;
  assert.deepEqual(
    Array.from(lastImg.data.subarray(lastOff, lastOff + 4)),
    [0x11, 0x11, 0x11, 0xff],
  );

  // Redraw with all-blank pixels and bg=null: reuses ImageData and zeroes previously dark pixels
  const blankPixels = createPixelBuffer();
  assert.equal(renderPixelsToCanvas(canvas, blankPixels), true);
  assert.equal(createImageDataCalls, 1, "ImageData is reused when dimensions match");
  assert.equal(putImageDataCalls, 2);
  assert.deepEqual(
    Array.from(lastImg.data.subarray(0, 4)),
    [0, 0, 0, 0],
    "top-left dark pixel is cleared to transparent",
  );
  assert.deepEqual(
    Array.from(lastImg.data.subarray(lastOff, lastOff + 4)),
    [0, 0, 0, 0],
    "bottom-right dark pixel is cleared to transparent",
  );

  // Dimension change allocates a new ImageData matching the new size
  const smallPixels = createPixelBuffer(16, 8);
  assert.equal(renderPixelsToCanvas(canvas, smallPixels, { width: 16, height: 8 }), true);
  assert.equal(createImageDataCalls, 2, "new ImageData is allocated when dimensions change");
  assert.equal(lastImg.width, 16);
  assert.equal(lastImg.height, 8);
});

test("applyDither with reusable work and out buffers produces bit-identical output across all DITHER_MODES", () => {
  const len = SCREEN_WIDTH * SCREEN_HEIGHT;
  const gradient = new Float32Array(len);
  for (let y = 0; y < SCREEN_HEIGHT; y++) {
    for (let x = 0; x < SCREEN_WIDTH; x++) {
      gradient[y * SCREEN_WIDTH + x] = (x + y * 2) % 256;
    }
  }

  const work = new Float32Array(len);
  const out = new Uint8Array(len);

  for (const mode of DITHER_MODES) {
    for (const threshold of [64, 128, 192]) {
      for (const invert of [false, true]) {
        work.fill(999);
        out.fill(0xff);
        const reused = applyDither(mode, gradient, SCREEN_WIDTH, SCREEN_HEIGHT, threshold, {
          invert,
          work,
          out,
        });
        const fresh = applyDither(mode, gradient, SCREEN_WIDTH, SCREEN_HEIGHT, threshold, {
          invert,
        });
        assert.equal(reused, out, `${mode} returns the provided out buffer`);
        assert.deepEqual(
          reused,
          fresh,
          `${mode} (t=${threshold}, invert=${invert}) matches fresh allocation bit-for-bit`,
        );
      }
    }
  }
});

test("/paint/ coalesces burst dither threshold input to one animation frame, flushes on apply, and cancels on invert/close", () => {
  const dom = new JSDOM(paintHtml, { url: "https://flipware-fw.dev/paint/" });
  const { window } = dom;
  const { document } = window;

  let previewCreateImageDataCalls = 0;
  let previewPutImageDataCalls = 0;
  const ctxMap = new WeakMap();

  window.HTMLCanvasElement.prototype.getContext = function getContext(type) {
    if (type !== "2d") return null;
    let ctx = ctxMap.get(this);
    if (!ctx) {
      const isPreview = Boolean(this.dataset?.ditherCanvas);
      ctx = {
        createImageData(w, h) {
          if (isPreview) previewCreateImageDataCalls++;
          return { width: w, height: h, data: new Uint8ClampedArray(w * h * 4) };
        },
        putImageData() {
          if (isPreview) previewPutImageDataCalls++;
        },
      };
      ctxMap.set(this, ctx);
    }
    return ctx;
  };

  let nextRafId = 1;
  const rafQueue = new Map();
  window.requestAnimationFrame = (cb) => {
    const id = nextRafId++;
    rafQueue.set(id, cb);
    return id;
  };
  window.cancelAnimationFrame = (id) => {
    rafQueue.delete(id);
  };
  const flushRaf = () => {
    const entries = [...rafQueue.entries()];
    rafQueue.clear();
    for (const [, cb] of entries) cb(0);
  };

  // Newly mounted live regions also use two animation frames, so run those out and check that no
  // preview was drawn, instead of expecting an empty queue.
  const assertNoPreviewFrame = (message) => {
    const before = previewPutImageDataCalls;
    flushRaf();
    flushRaf();
    assert.equal(previewPutImageDataCalls, before, message);
    assert.equal(rafQueue.size, 0, message);
  };

  const prev = {
    window: globalThis.window,
    document: globalThis.document,
    HTMLElement: globalThis.HTMLElement,
  };
  Object.assign(globalThis, { window, document, HTMLElement: window.HTMLElement });

  const ctrl = initPaintPage(document, {
    win: window,
    nav: window.navigator,
    throttleMs: 0,
  });

  try {
    const rgba = new Uint8ClampedArray(SCREEN_WIDTH * SCREEN_HEIGHT * 4);
    for (let y = 0; y < SCREEN_HEIGHT; y++) {
      for (let x = 0; x < SCREEN_WIDTH; x++) {
        const v = Math.round((x / (SCREEN_WIDTH - 1)) * 255);
        const off = (y * SCREEN_WIDTH + x) * 4;
        rgba[off] = v;
        rgba[off + 1] = v;
        rgba[off + 2] = v;
        rgba[off + 3] = 255;
      }
    }
    const gray = rgbaToGrayscale(rgba, SCREEN_WIDTH, SCREEN_HEIGHT);

    // Opening the dialog renders all 8 previews synchronously
    ctrl.openDitherWithRgba(rgba);
    assert.equal(previewCreateImageDataCalls, DITHER_MODES.length);
    assert.equal(previewPutImageDataCalls, DITHER_MODES.length);
    assertNoPreviewFrame("opening leaves no preview frame pending");

    previewCreateImageDataCalls = 0;
    previewPutImageDataCalls = 0;

    // Burst slider input events update readout immediately and coalesce into 1 rAF
    const slider = document.getElementById("dither-threshold");
    const sliderVal = document.getElementById("dither-threshold-val");
    for (const val of ["40", "80", "120", "160", "200"]) {
      slider.value = val;
      slider.dispatchEvent(new window.Event("input", { bubbles: true }));
      assert.equal(sliderVal.textContent, val, "threshold readout updates immediately");
    }
    assert.equal(rafQueue.size, 1, "burst input events schedule only one animation frame");
    assert.equal(previewPutImageDataCalls, 0, "preview canvases do not redraw before rAF fires");

    flushRaf();
    assert.equal(
      previewPutImageDataCalls,
      DITHER_MODES.length,
      "single animation frame renders each preview once",
    );
    assert.equal(
      previewCreateImageDataCalls,
      0,
      "ImageData buffers are reused with zero allocations after warm-up",
    );

    // Clicking apply while a frame is pending flushes synchronously before copying pixels
    previewPutImageDataCalls = 0;
    document.querySelector('.paint-dither-card[data-dither="threshold"]').click();
    slider.value = "240";
    slider.dispatchEvent(new window.Event("input", { bubbles: true }));
    assert.equal(rafQueue.size, 1);
    assert.equal(previewPutImageDataCalls, 0);

    document.getElementById("dither-apply").click();
    assertNoPreviewFrame("apply cancels/flushes pending animation frame");
    assert.equal(previewPutImageDataCalls, DITHER_MODES.length, "apply flushes pending render");
    assert.deepEqual(
      ctrl.getPixels(),
      applyDither("threshold", gray, SCREEN_WIDTH, SCREEN_HEIGHT, 240),
      "applied pixels reflect the flushed threshold value",
    );

    // Changing invert cancels any pending frame and renders immediately
    ctrl.openDitherWithRgba(rgba);
    assertNoPreviewFrame("reopening leaves no preview frame pending");
    previewPutImageDataCalls = 0;
    slider.value = "64";
    slider.dispatchEvent(new window.Event("input", { bubbles: true }));
    assert.equal(rafQueue.size, 1);

    const invertInput = document.getElementById("dither-invert");
    invertInput.checked = true;
    invertInput.dispatchEvent(new window.Event("change", { bubbles: true }));
    assertNoPreviewFrame("invert change cancels pending animation frame");
    assert.equal(
      previewPutImageDataCalls,
      DITHER_MODES.length,
      "invert change renders immediately",
    );

    // Closing the dialog cancels any pending frame without rendering
    previewPutImageDataCalls = 0;
    slider.value = "96";
    slider.dispatchEvent(new window.Event("input", { bubbles: true }));
    assert.equal(rafQueue.size, 1);
    document.getElementById("dither-cancel").click();
    assertNoPreviewFrame("closing dialog cancels pending animation frame");
    assert.equal(previewPutImageDataCalls, 0, "closing dialog does not render pending frame");
  } finally {
    ctrl?.destroy();
    window.close();
    globalThis.window = prev.window;
    globalThis.document = prev.document;
    globalThis.HTMLElement = prev.HTMLElement;
  }
});

test("/paint/ reverts canceled pencil and eraser strokes on canvas and Virtual Display without mutating undo or dirty state", async () => {
  const root = await loadProto();
  const mock = new MockFlipper(root);
  const { window, document, ctrl, cleanup } = setupPaintDom({
    serialSupported: true,
    mockFlipper: mock,
  });

  try {
    const canvas = document.getElementById("paint-canvas");
    const mock2d = attachMockCanvas2d(canvas);
    const undoBtn = document.getElementById("paint-undo");
    const redoBtn = document.getElementById("paint-redo");

    document.getElementById("paint-connect").click();
    for (let i = 0; i < 30 && !ctrl.isVirtualDisplayActive(); i++) {
      await new Promise((r) => setTimeout(r, 10));
    }
    assert.equal(ctrl.isVirtualDisplayActive(), true);
    assert.equal(mock.virtualDisplayFrames.length, 1);
    assert.equal(undoBtn.disabled, true);
    assert.equal(ctrl.isDirty(), false);

    // Start a pencil stroke and cancel it via pointercancel
    dispatchPointer(window, canvas, "pointerdown", 2, 1, 10);
    dispatchPointer(window, canvas, "pointermove", 5, 1, 10);
    await new Promise((r) => setTimeout(r, 20));
    assert.equal(mock2d.getRenderedPixel(2, 1), 1, "in-progress pencil stroke renders on canvas");
    assert.equal(mock2d.getRenderedPixel(5, 1), 1, "in-progress pencil drag renders on canvas");
    assert.equal(
      getPixel(decodeXbmToPixels(mock.virtualDisplayFrames.at(-1)), 2, 1),
      1,
      "in-progress pencil stroke streams to Virtual Display",
    );

    const framesBeforePencilCancel = mock.virtualDisplayFrames.length;
    dispatchPointer(window, canvas, "pointercancel", 5, 1, 10);
    await new Promise((r) => setTimeout(r, 20));

    assert.equal(getPixel(ctrl.getPixels(), 2, 1), 0, "canceled pencil start pixel reverted");
    assert.equal(getPixel(ctrl.getPixels(), 5, 1), 0, "canceled pencil end pixel reverted");
    assert.equal(mock2d.getRenderedPixel(2, 1), 0, "canvas re-rendered blank after pencil cancel");
    assert.equal(mock2d.getRenderedPixel(5, 1), 0, "canvas drag pixels cleared after cancel");
    assert.ok(
      mock.virtualDisplayFrames.length > framesBeforePencilCancel,
      "revert frame pushed to Virtual Display on pencil cancel",
    );
    const revertedPencilFrame = decodeXbmToPixels(mock.virtualDisplayFrames.at(-1));
    assert.equal(getPixel(revertedPencilFrame, 2, 1), 0, "Virtual Display reverted pencil start");
    assert.equal(getPixel(revertedPencilFrame, 5, 1), 0, "Virtual Display reverted pencil end");
    assert.equal(undoBtn.disabled, true, "canceled pencil stroke does not push undo history");
    assert.equal(redoBtn.disabled, true);
    assert.equal(ctrl.isDirty(), false, "canceled pencil stroke does not mark canvas dirty");

    // Commit a real pencil stroke so we have ink to test eraser cancellation
    dispatchPointer(window, canvas, "pointerdown", 10, 4, 11);
    dispatchPointer(window, canvas, "pointermove", 14, 4, 11);
    dispatchPointer(window, canvas, "pointerup", 14, 4, 11);
    await new Promise((r) => setTimeout(r, 20));

    for (let x = 10; x <= 14; x++) {
      assert.equal(getPixel(ctrl.getPixels(), x, 4), 1, `committed ink at (${x}, 4)`);
    }
    assert.equal(undoBtn.disabled, false);
    assert.equal(ctrl.isDirty(), true);

    // Start an eraser stroke over the committed ink, then cancel it
    document.querySelector('.paint-tool[data-tool="eraser"]').click();
    dispatchPointer(window, canvas, "pointerdown", 10, 4, 12);
    dispatchPointer(window, canvas, "pointermove", 14, 4, 12);
    await new Promise((r) => setTimeout(r, 20));
    assert.equal(mock2d.getRenderedPixel(12, 4), 0, "in-progress eraser clears rendered pixel");
    assert.equal(
      getPixel(decodeXbmToPixels(mock.virtualDisplayFrames.at(-1)), 12, 4),
      0,
      "in-progress eraser streams to Virtual Display",
    );

    const framesBeforeEraserCancel = mock.virtualDisplayFrames.length;
    dispatchPointer(window, canvas, "pointercancel", 14, 4, 12);
    await new Promise((r) => setTimeout(r, 20));

    for (let x = 10; x <= 14; x++) {
      assert.equal(
        getPixel(ctrl.getPixels(), x, 4),
        1,
        `canceled eraser restores ink at (${x}, 4)`,
      );
      assert.equal(mock2d.getRenderedPixel(x, 4), 1, `canvas re-renders restored ink at (${x}, 4)`);
    }
    assert.ok(
      mock.virtualDisplayFrames.length > framesBeforeEraserCancel,
      "revert frame pushed to Virtual Display on eraser cancel",
    );
    const revertedEraserFrame = decodeXbmToPixels(mock.virtualDisplayFrames.at(-1));
    assert.equal(
      getPixel(revertedEraserFrame, 12, 4),
      1,
      "Virtual Display restores erased ink after cancel",
    );
    assert.equal(undoBtn.disabled, false);
    assert.equal(redoBtn.disabled, true);
    assert.equal(ctrl.isDirty(), true);

    // A single undo reverts the committed pencil stroke cleanly, proving history was not polluted
    undoBtn.click();
    assert.equal(getPixel(ctrl.getPixels(), 12, 4), 0, "single undo reverts committed ink");
    assert.equal(undoBtn.disabled, true, "no extra history entry from canceled strokes");
  } finally {
    cleanup();
  }
});

test("/paint/ ignores secondary pointer IDs during active strokes and supports synthetic events without pointerId", () => {
  const { window, document, ctrl, cleanup } = setupPaintDom({ serialSupported: false });
  try {
    const canvas = document.getElementById("paint-canvas");
    const mock2d = attachMockCanvas2d(canvas);
    const undoBtn = document.getElementById("paint-undo");

    // Primary pencil stroke with pointerId=1; secondary pointerId=2 down/move/up/cancel are ignored
    dispatchPointer(window, canvas, "pointerdown", 2, 2, 1);
    dispatchPointer(window, canvas, "pointerdown", 40, 20, 2);
    dispatchPointer(window, canvas, "pointermove", 50, 20, 2);
    dispatchPointer(window, canvas, "pointerup", 50, 20, 2);
    dispatchPointer(window, canvas, "pointercancel", 50, 20, 2);

    assert.equal(getPixel(ctrl.getPixels(), 40, 20), 0, "secondary pointerdown ignored");
    assert.equal(getPixel(ctrl.getPixels(), 50, 20), 0, "secondary pointermove ignored");
    assert.equal(
      undoBtn.disabled,
      true,
      "secondary pointerup/cancel does not commit or end stroke",
    );
    assert.equal(ctrl.isDirty(), false);

    // Primary stroke continues and commits normally
    dispatchPointer(window, canvas, "pointermove", 6, 2, 1);
    dispatchPointer(window, canvas, "pointerup", 6, 2, 1);
    for (let x = 2; x <= 6; x++) {
      assert.equal(getPixel(ctrl.getPixels(), x, 2), 1, `primary stroke pixel (${x}, 2) committed`);
    }
    assert.equal(getPixel(ctrl.getPixels(), 40, 20), 0, "no stray pixel from secondary pointer");
    assert.equal(undoBtn.disabled, false);
    assert.equal(ctrl.isDirty(), true);

    // Line drag stroke ignores secondary pointer events and preserves startPt
    document.querySelector('.paint-tool[data-tool="line"]').click();
    dispatchPointer(window, canvas, "pointerdown", 10, 10, 3);
    dispatchPointer(window, canvas, "pointerdown", 60, 30, 4);
    dispatchPointer(window, canvas, "pointermove", 70, 30, 4);
    dispatchPointer(window, canvas, "pointerup", 70, 30, 4);
    dispatchPointer(window, canvas, "pointercancel", 70, 30, 4);
    assert.equal(mock2d.getRenderedPixel(70, 30), 0, "secondary move did not update line preview");

    dispatchPointer(window, canvas, "pointermove", 14, 10, 3);
    dispatchPointer(window, canvas, "pointerup", 14, 10, 3);
    for (let x = 10; x <= 14; x++) {
      assert.equal(getPixel(ctrl.getPixels(), x, 10), 1, `primary line pixel (${x}, 10) committed`);
    }
    assert.equal(getPixel(ctrl.getPixels(), 60, 30), 0);

    // Synthetic pointer events omitting pointerId (activePointerId === null) still work
    document.querySelector('.paint-tool[data-tool="pencil"]').click();
    const dispatchNoPointerId = (type, x, y) => {
      const ev = new window.MouseEvent(type, {
        bubbles: true,
        cancelable: true,
        button: 0,
        clientX: x,
        clientY: y,
      });
      canvas.dispatchEvent(ev);
    };
    dispatchNoPointerId("pointerdown", 20, 15);
    dispatchNoPointerId("pointermove", 23, 15);
    dispatchNoPointerId("pointercancel", 23, 15);
    assert.equal(
      getPixel(ctrl.getPixels(), 20, 15),
      0,
      "synthetic cancel without pointerId reverts stroke",
    );

    dispatchNoPointerId("pointerdown", 20, 15);
    dispatchNoPointerId("pointermove", 23, 15);
    dispatchNoPointerId("pointerup", 23, 15);
    assert.equal(
      getPixel(ctrl.getPixels(), 23, 15),
      1,
      "synthetic draw without pointerId commits stroke",
    );
  } finally {
    cleanup();
  }
});

test("paint stage auto-scrolls when Arrow keys move kbdCursor beyond clipped edges", () => {
  const env = setupPaintDom();
  try {
    const { window } = env;
    const { document } = window;
    const stage = document.querySelector(".paint-stage");
    const canvas = document.getElementById("paint-canvas");

    // Default zoom is 4x -> 512x256 canvas. Simulate a clipped 100x80 stage viewport.
    Object.defineProperty(stage, "clientWidth", { value: 100, configurable: true });
    Object.defineProperty(stage, "clientHeight", { value: 80, configurable: true });
    Object.defineProperty(stage, "scrollWidth", { value: 512, configurable: true });
    Object.defineProperty(stage, "scrollHeight", { value: 256, configurable: true });
    stage.scrollLeft = 0;
    stage.scrollTop = 0;

    canvas.dispatchEvent(new window.FocusEvent("focus"));
    assert.equal(stage.scrollLeft, 0);
    assert.equal(stage.scrollTop, 0);

    // Move right 30 pixels (x=30 -> pixelRight = 31 * 4 = 124 > 100)
    for (let i = 0; i < 30; i++) {
      canvas.dispatchEvent(
        new window.KeyboardEvent("keydown", { key: "ArrowRight", bubbles: true, cancelable: true }),
      );
    }
    assert.equal(stage.scrollLeft, 24, "stage scrolls right to keep kbdCursor visible");
    assert.equal(stage.scrollTop, 0, "stage.scrollTop unchanged on horizontal move");

    // Move down 25 pixels (y=25 -> pixelBottom = 26 * 4 = 104 > 80)
    for (let i = 0; i < 25; i++) {
      canvas.dispatchEvent(
        new window.KeyboardEvent("keydown", { key: "ArrowDown", bubbles: true, cancelable: true }),
      );
    }
    assert.equal(stage.scrollTop, 24, "stage scrolls down to keep kbdCursor visible");

    // Move back left to x=0 -> pixelLeft = 0 < scrollLeft (24)
    for (let i = 0; i < 30; i++) {
      canvas.dispatchEvent(
        new window.KeyboardEvent("keydown", { key: "ArrowLeft", bubbles: true, cancelable: true }),
      );
    }
    assert.equal(stage.scrollLeft, 0, "stage scrolls back left to x=0");

    // Move back up to y=0 -> pixelTop = 0 < scrollTop (24)
    for (let i = 0; i < 25; i++) {
      canvas.dispatchEvent(
        new window.KeyboardEvent("keydown", { key: "ArrowUp", bubbles: true, cancelable: true }),
      );
    }
    assert.equal(stage.scrollTop, 0, "stage scrolls back up to y=0");

    // If stage is manually scrolled away from cursor, refocusing canvas reveals cursor
    stage.scrollLeft = 200;
    stage.scrollTop = 100;
    canvas.dispatchEvent(new window.FocusEvent("focus"));
    assert.equal(stage.scrollLeft, 0, "focusing canvas scrolls horizontally to reveal kbdCursor");
    assert.equal(stage.scrollTop, 0, "focusing canvas scrolls vertically to reveal kbdCursor");
  } finally {
    env.cleanup();
  }
});

test("paint stage does not change scroll offsets when there is no overflow", () => {
  const env = setupPaintDom();
  try {
    const { window } = env;
    const { document } = window;
    const stage = document.querySelector(".paint-stage");
    const canvas = document.getElementById("paint-canvas");

    Object.defineProperty(stage, "clientWidth", { value: 600, configurable: true });
    Object.defineProperty(stage, "clientHeight", { value: 400, configurable: true });
    Object.defineProperty(stage, "scrollWidth", { value: 600, configurable: true });
    Object.defineProperty(stage, "scrollHeight", { value: 400, configurable: true });
    stage.scrollLeft = 0;
    stage.scrollTop = 0;

    canvas.dispatchEvent(new window.FocusEvent("focus"));
    for (let i = 0; i < 40; i++) {
      canvas.dispatchEvent(
        new window.KeyboardEvent("keydown", { key: "ArrowRight", bubbles: true, cancelable: true }),
      );
      canvas.dispatchEvent(
        new window.KeyboardEvent("keydown", { key: "ArrowDown", bubbles: true, cancelable: true }),
      );
    }
    assert.equal(stage.scrollLeft, 0, "scrollLeft stays 0 without horizontal overflow");
    assert.equal(stage.scrollTop, 0, "scrollTop stays 0 without vertical overflow");
  } finally {
    env.cleanup();
  }
});
