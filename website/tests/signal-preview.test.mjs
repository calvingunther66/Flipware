// Unit tests for raw .sub/.ir/.ask.raw/.psk.raw signal waveform parsing
// and zero-build syntax tokenization for .sub, .ir, .nfc, .rfid, .ibtn files.
import { test } from "node:test";
import assert from "node:assert/strict";
import { JSDOM } from "jsdom";

import {
  isInspectableSignalFile,
  isRiflBinary,
  parseSignalFile,
  buildPulseIndex,
  findPulseAtTime,
  formatFrequency,
  formatPreset,
  formatPulseDuration,
  createWaveformViewer,
} from "../public/js/flipper/signal-preview.js";
import {
  isSyntaxHighlightedFile,
  tokenizeFlipperLine,
  tokenizeFlipperText,
  renderHighlightedHtml,
} from "../public/js/flipper/syntax-highlight.js";

test("isInspectableSignalFile matches .sub, .ir, .ask.raw, .psk.raw case-insensitively", () => {
  assert.equal(isInspectableSignalFile("garage_door.sub"), true);
  assert.equal(isInspectableSignalFile("TV_REMOTE.IR"), true);
  assert.equal(isInspectableSignalFile("capture.ask.raw"), true);
  assert.equal(isInspectableSignalFile("capture.PSK.RAW"), true);
  assert.equal(isInspectableSignalFile("app.fap"), false);
  assert.equal(isInspectableSignalFile("card.nfc"), false);
  assert.equal(isInspectableSignalFile(".sub"), false);
});

test("parseSignalFile parses multi-line RAW .sub captures with frequency, preset, and pulse timings", () => {
  const sub = [
    "# Flipper SubGhz RAW capture",
    "Filetype: Flipper SubGhz RAW File",
    "Version: 1",
    "Frequency: 433920000",
    "Preset: FuriHalSubGhzPresetOok650Async",
    "Protocol: RAW",
    "RAW_Data: 512 -504 1024 -512",
    "RAW_Data: 512 -1016 508 -512",
  ].join("\n");

  const parsed = parseSignalFile(sub, "garage_door.sub");
  assert.equal(parsed.kind, "sub");
  assert.equal(parsed.hasWaveform, true);
  assert.equal(parsed.protocol, "RAW");
  assert.equal(parsed.frequencyHz, 433920000);
  assert.equal(parsed.frequencyLabel, "433.92 MHz");
  assert.equal(parsed.presetLabel, "OOK 650");
  assert.deepEqual(parsed.pulses, [512, -504, 1024, -512, 512, -1016, 508, -512]);
  assert.equal(parsed.totalDurationUs, 512 + 504 + 1024 + 512 + 512 + 1016 + 508 + 512);
  assert.equal(parsed.metadataText, "RAW · 433.92 MHz · OOK 650 · 8 pulses");

  const idx = buildPulseIndex(parsed.pulses);
  assert.equal(findPulseAtTime(idx, 0), 0);
  assert.equal(findPulseAtTime(idx, 500), 0);
  assert.equal(findPulseAtTime(idx, 600), 1);
  assert.equal(formatPulseDuration(parsed.pulses[0]), "+512 µs");
  assert.equal(formatPulseDuration(parsed.pulses[1]), "-504 µs");
});

test("parseSignalFile handles non-raw .sub files without throwing", () => {
  const sub = [
    "Filetype: Flipper SubGhz Key File",
    "Version: 1",
    "Frequency: 315000000",
    "Preset: FuriHalSubGhzPresetOok270Async",
    "Protocol: Princeton",
    "Bit: 24",
    "Key: 00 00 00 00 00 12 34 56",
  ].join("\n");

  const parsed = parseSignalFile(sub, "key.sub");
  assert.equal(parsed.hasWaveform, false);
  assert.deepEqual(parsed.pulses, []);
  assert.equal(parsed.protocol, "Princeton");
  assert.equal(parsed.frequencyLabel, "315 MHz");
  assert.equal(parsed.presetLabel, "OOK 270");
});

test("parseSignalFile parses raw .ir files with alternating mark/space polarity and multiple signals", () => {
  const ir = [
    "Filetype: IR signals file",
    "Version: 1",
    "#",
    "name: Power",
    "type: raw",
    "frequency: 38000",
    "duty_cycle: 0.330000",
    "data: 9000 4500 560 560 560 1690",
    "#",
    "name: Mute",
    "type: parsed",
    "protocol: NEC",
    "address: 04 00 00 00",
    "command: 08 00 00 00",
    "#",
    "name: Vol_Up",
    "type: raw",
    "frequency: 36000",
    "duty_cycle: 0.500000",
    "data: 2400 600 1200 600",
  ].join("\n");

  const parsed = parseSignalFile(ir, "tv.ir");
  assert.equal(parsed.kind, "ir");
  assert.equal(parsed.hasWaveform, true);
  assert.equal(parsed.signals.length, 2);
  assert.equal(parsed.signalName, "Power");
  assert.equal(parsed.frequencyLabel, "38 kHz");
  assert.deepEqual(parsed.pulses, [9000, -4500, 560, -560, 560, -1690]);
  assert.match(parsed.metadataText, /Power · IR RAW · 38 kHz · 33% duty · 6 pulses/);
  assert.equal(parsed.signals[1].name, "Vol_Up");
  assert.deepEqual(parsed.signals[1].pulses, [2400, -600, 1200, -600]);
});

test("parseSignalFile parses .ask.raw and .psk.raw numeric pulse sequences", () => {
  const ask = parseSignalFile("500 -500 1000 -500", "demo.ask.raw");
  assert.equal(ask.hasWaveform, true);
  assert.equal(ask.protocol, "ASK RAW");
  assert.deepEqual(ask.pulses, [500, -500, 1000, -500]);

  const psk = parseSignalFile("400 800 400 1200", "demo.psk.raw");
  assert.equal(psk.hasWaveform, true);
  assert.equal(psk.protocol, "PSK RAW");
  assert.deepEqual(psk.pulses, [400, -800, 400, -1200]);
});

test("formatFrequency and formatPreset format standard Flipper values", () => {
  assert.equal(formatFrequency(433920000, "sub"), "433.92 MHz");
  assert.equal(formatFrequency(868350000, "sub"), "868.35 MHz");
  assert.equal(formatFrequency(38000, "ir"), "38 kHz");
  assert.equal(formatPreset("FuriHalSubGhzPreset2FSKDev238Async"), "2FSK 238");
});

test("isSyntaxHighlightedFile covers .sub, .ir, .nfc, .rfid, .ibtn only", () => {
  for (const name of ["a.sub", "b.ir", "c.nfc", "d.rfid", "e.ibtn", "UPPER.SUB"]) {
    assert.equal(isSyntaxHighlightedFile(name), true, `expected highlighted: ${name}`);
  }
  for (const name of ["readme.txt", "notes.md", "config.cfg", "app.fap"]) {
    assert.equal(isSyntaxHighlightedFile(name), false, `expected plain: ${name}`);
  }
});

test("tokenizeFlipperText preserves exact character-for-character text across all Flipper formats", () => {
  const samples = [
    [
      ".sub",
      "# comment\nFiletype: Flipper SubGhz RAW File\nFrequency: 433920000\nPreset: FuriHalSubGhzPresetOok650Async\nProtocol: RAW\nRAW_Data: 512 -504 1024\n",
    ],
    [
      ".ir",
      "Filetype: IR signals file\nname: Power\ntype: raw\nfrequency: 38000\ndata: 9000 4500 560\naddress: 04 00 00 00\n",
    ],
    [
      ".nfc",
      "Filetype: Flipper NFC device\nDevice type: Mifare Classic\nUID: 04 1A 2B 3C\nBlock 0: FF FF FF FF ?? ??\n",
    ],
    [".rfid", "Filetype: Flipper RFID key\nKey type: EM4100\nData: 01 02 03 04 05\n"],
    [".ibtn", "Filetype: Flipper iButton key\nKey type: Dallas\nData: 01 1A 2B 3C 4D 5E 6F 70\n"],
  ];

  for (const [ext, text] of samples) {
    const lines = tokenizeFlipperText(text, ext);
    const rebuilt = lines.map((tokens) => tokens.map((t) => t.text).join("")).join("\n");
    assert.equal(rebuilt, text, `exact round-trip failed for ${ext}`);
  }

  // Verify specific token classifications
  assert.equal(tokenizeFlipperLine("# header", ".sub")[0].type, "comment");
  const rawTokens = tokenizeFlipperLine("RAW_Data: 512 -504", ".sub");
  assert.equal(rawTokens.find((t) => t.text === "RAW_Data:").type, "key");
  assert.equal(rawTokens.find((t) => t.text === "512 -504").type, "number");

  const nfcBlock = tokenizeFlipperLine("Block 0: 04 1A ?? FF", ".nfc");
  assert.equal(nfcBlock.find((t) => t.text === "Block 0:").type, "key");
  assert.equal(nfcBlock.find((t) => t.text === "04 1A ?? FF").type, "hex");

  const presetLine = tokenizeFlipperLine("Preset: FuriHalSubGhzPresetOok650Async", ".sub");
  assert.equal(presetLine.find((t) => t.text === "FuriHalSubGhzPresetOok650Async").type, "keyword");

  // Verify HTML escaping prevents XSS
  const html = renderHighlightedHtml("# <script>alert(1)</script>\nKey: 0A 0B", "test.sub");
  assert.equal(html.toLowerCase().includes("<script"), false);
  assert.equal(html.includes("&lt;script&gt;"), true);
  assert.match(html, /<span class="syn-comment">/);
  assert.match(html, /<span class="syn-key">Key:<\/span>/);
  assert.match(html, /<span class="syn-hex">0A 0B<\/span>/);
});

test("createWaveformViewer preserves zoom and clamps panUs and activeIndex when preserveView is true", () => {
  const makeEl = () => ({
    hidden: false,
    disabled: false,
    textContent: "",
    innerHTML: "",
    value: "0",
    children: [],
    style: {},
    classList: { toggle() {} },
    addEventListener(type, fn) {
      this._listeners = this._listeners || {};
      this._listeners[type] = fn;
    },
    append(child) {
      this.children.push(child);
    },
    setAttribute() {},
    getContext() {
      return null;
    },
  });

  const prevDoc = globalThis.document;
  globalThis.document = {
    createElement() {
      return { value: "", textContent: "" };
    },
  };

  try {
    const stage = makeEl();
    const emptyEl = makeEl();
    const metaEl = makeEl();
    const signalSelect = makeEl();
    const viewer = createWaveformViewer({
      stage,
      canvas: makeEl(),
      tooltip: makeEl(),
      tooltipDot: makeEl(),
      tooltipText: makeEl(),
      metaEl,
      emptyEl,
      signalSelect,
      zoomInBtn: makeEl(),
      zoomOutBtn: makeEl(),
      resetBtn: makeEl(),
    });

    const twoSignals = parseSignalFile(
      [
        "Filetype: IR signals file",
        "Version: 1",
        "name: First",
        "type: raw",
        "frequency: 38000",
        "duty_cycle: 0.33",
        "data: 1000 1000 1000 1000",
        "#",
        "name: Second",
        "type: raw",
        "frequency: 38000",
        "duty_cycle: 0.33",
        "data: 2000 2000 2000 2000",
      ].join("\n"),
      "remote.ir",
    );

    viewer.setParsed(twoSignals);
    // Select second signal and zoom in near the right edge
    signalSelect.value = "1";
    signalSelect._listeners.change();
    viewer.setZoom(4, 1);
    const before = viewer.getState();
    assert.equal(before.activeIndex, 1);
    assert.equal(before.zoom, 4);
    assert.equal(before.panUs, 6000);

    // Live edit shrinks second signal -> preserveView keeps zoom=4, activeIndex=1, clamps panUs to new maxPan (1500)
    const shorterSecond = parseSignalFile(
      [
        "Filetype: IR signals file",
        "Version: 1",
        "name: First",
        "type: raw",
        "frequency: 38000",
        "duty_cycle: 0.33",
        "data: 1000 1000 1000 1000",
        "#",
        "name: Second",
        "type: raw",
        "frequency: 38000",
        "duty_cycle: 0.33",
        "data: 500 500 500 500",
      ].join("\n"),
      "remote.ir",
    );
    viewer.setParsed(shorterSecond, { preserveView: true });
    const afterShrink = viewer.getState();
    assert.equal(afterShrink.activeIndex, 1);
    assert.equal(signalSelect.value, "1");
    assert.equal(afterShrink.zoom, 4);
    assert.equal(afterShrink.panUs, 1500);

    // Removing second signal clamps activeIndex to 0 while keeping zoom
    const oneSignal = parseSignalFile(
      [
        "Filetype: IR signals file",
        "Version: 1",
        "name: First",
        "type: raw",
        "frequency: 38000",
        "duty_cycle: 0.33",
        "data: 1000 1000 1000 1000",
      ].join("\n"),
      "remote.ir",
    );
    viewer.setParsed(oneSignal, { preserveView: true });
    assert.equal(viewer.getState().activeIndex, 0);
    assert.equal(viewer.getState().zoom, 4);

    // Default preserveView=false resets zoom and panUs
    viewer.setParsed(twoSignals);
    assert.equal(viewer.getState().zoom, 1);
    assert.equal(viewer.getState().panUs, 0);
    assert.equal(viewer.getState().activeIndex, 0);

    // Empty parsed result hides stage and shows emptyEl even when preserveView is true
    viewer.setZoom(2);
    viewer.setParsed(parseSignalFile("Filetype: IR signals file\nVersion: 1\n", "remote.ir"), {
      preserveView: true,
    });
    assert.equal(stage.hidden, true);
    assert.equal(emptyEl.hidden, false);
    assert.equal(viewer.getState().zoom, 1);
    assert.equal(viewer.getState().pulseCount, 0);
  } finally {
    globalThis.document = prevDoc;
  }
});

function createViewerHarness({
  rect = { left: 0, top: 0, width: 600, height: 108 },
  supportOffscreen = true,
  supportDrawImage = true,
  supportRaf = true,
  minimalCtx = false,
  onSignalChange = null,
  themeVars = {
    "--wave-stroke": "#2f6f4e",
    "--wave-grid": "rgba(47, 111, 78, 0.14)",
    "--wave-marker": "rgba(20, 20, 19, 0.35)",
  },
} = {}) {
  let currentRect = { ...rect };
  let currentTheme = { ...themeVars };
  const stats = {
    mainRenders: 0,
    mainLineTo: 0,
    baseLineTo: 0,
    mainFillRect: 0,
    baseFillRect: 0,
    mainFillText: 0,
    baseFillText: 0,
    mainStroke: 0,
    baseStroke: 0,
    drawImage: 0,
    getRect: 0,
    getStyle: 0,
    rafScheduled: 0,
    rafCancelled: 0,
    mainStrokeStyles: [],
    baseStrokeStyles: [],
    baseFillStyles: [],
    baseFillTexts: [],
    baseRects: [],
    baseMovesAndLines: [],
    lastMainMoveX: null,
  };

  const listeners = new Map();
  const makeCtx = (isBase) => {
    let strokeStyle = "";
    let fillStyle = "";
    const ctx = {
      get strokeStyle() {
        return strokeStyle;
      },
      set strokeStyle(v) {
        strokeStyle = v;
        if (isBase) stats.baseStrokeStyles.push(v);
        else stats.mainStrokeStyles.push(v);
      },
      get fillStyle() {
        return fillStyle;
      },
      set fillStyle(v) {
        fillStyle = v;
        if (isBase) stats.baseFillStyles.push(v);
      },
      lineWidth: 1,
      lineJoin: "miter",
      font: "",
      textAlign: "",
      textBaseline: "",
      setTransform() {},
      clearRect() {
        if (!isBase) stats.mainRenders++;
      },
      beginPath() {},
      moveTo(x, y) {
        if (isBase) stats.baseMovesAndLines.push({ op: "M", x, y });
        else stats.lastMainMoveX = x;
      },
      lineTo(x, y) {
        if (isBase) {
          stats.baseLineTo++;
          stats.baseMovesAndLines.push({ op: "L", x, y });
        } else {
          stats.mainLineTo++;
        }
      },
      stroke() {
        if (isBase) stats.baseStroke++;
        else stats.mainStroke++;
      },
    };
    if (!minimalCtx) {
      ctx.setLineDash = () => {};
      ctx.fillRect = (x, y, w, h) => {
        if (isBase) {
          stats.baseFillRect++;
          stats.baseRects.push({ x, y, w, h, fillStyle });
        } else {
          stats.mainFillRect++;
        }
      };
      ctx.fillText = (text, x, y) => {
        if (isBase) {
          stats.baseFillText++;
          stats.baseFillTexts.push({ text, x, y, fillStyle });
        } else {
          stats.mainFillText++;
        }
      };
    }
    if (!isBase && supportDrawImage) {
      ctx.drawImage = () => {
        stats.drawImage++;
      };
    }
    return ctx;
  };

  const mainCtx = makeCtx(false);
  const offscreenDoc = {
    createElement(tag) {
      if (tag === "canvas" && supportOffscreen) {
        const baseCtx = makeCtx(true);
        return { width: 0, height: 0, getContext: (kind) => (kind === "2d" ? baseCtx : null) };
      }
      return { value: "", textContent: "" };
    },
  };

  const stageClasses = new Set();
  const stage = {
    hidden: false,
    classList: {
      toggle(cls, force) {
        if (force) stageClasses.add(cls);
        else stageClasses.delete(cls);
      },
      has(cls) {
        return stageClasses.has(cls);
      },
    },
  };

  const canvas = {
    width: 0,
    height: 0,
    attrs: {},
    ownerDocument: supportOffscreen ? offscreenDoc : null,
    getContext: (kind) => (kind === "2d" ? mainCtx : null),
    getBoundingClientRect() {
      stats.getRect++;
      return { ...currentRect };
    },
    addEventListener(ev, fn) {
      if (!listeners.has(ev)) listeners.set(ev, []);
      listeners.get(ev).push(fn);
    },
    setAttribute(k, v) {
      this.attrs[k] = v;
    },
  };

  const tooltip = { hidden: true, style: {} };
  const tooltipDot = { className: "" };
  const tooltipText = { textContent: "" };
  const metaEl = { textContent: "" };
  const emptyEl = { hidden: true, textContent: "" };
  const zoomInBtn = {
    disabled: false,
    listeners: {},
    addEventListener(e, fn) {
      this.listeners[e] = fn;
    },
  };
  const zoomOutBtn = {
    disabled: false,
    listeners: {},
    addEventListener(e, fn) {
      this.listeners[e] = fn;
    },
  };
  const resetBtn = {
    disabled: false,
    listeners: {},
    addEventListener(e, fn) {
      this.listeners[e] = fn;
    },
  };

  const rafQueue = [];
  let nextRafId = 1;
  const resizeCallbacks = [];
  const mediaListenersByQuery = new Map();

  const origGetComputedStyle = globalThis.getComputedStyle;
  const origRaf = globalThis.requestAnimationFrame;
  const origCancelRaf = globalThis.cancelAnimationFrame;
  const origResizeObserver = globalThis.ResizeObserver;
  const origMatchMedia = globalThis.matchMedia;

  globalThis.getComputedStyle = () => {
    stats.getStyle++;
    return { getPropertyValue: (prop) => currentTheme[prop] || "" };
  };
  if (supportRaf) {
    globalThis.requestAnimationFrame = (cb) => {
      stats.rafScheduled++;
      const id = nextRafId++;
      rafQueue.push({ id, cb });
      return id;
    };
    globalThis.cancelAnimationFrame = (id) => {
      const idx = rafQueue.findIndex((item) => item.id === id);
      if (idx >= 0) {
        rafQueue.splice(idx, 1);
        stats.rafCancelled++;
      }
    };
  } else {
    globalThis.requestAnimationFrame = undefined;
    globalThis.cancelAnimationFrame = undefined;
  }
  globalThis.ResizeObserver = class {
    constructor(cb) {
      resizeCallbacks.push(cb);
    }
    observe() {}
  };
  globalThis.matchMedia = (query) => ({
    matches: false,
    addEventListener(ev, fn) {
      if (ev === "change") {
        if (!mediaListenersByQuery.has(query)) mediaListenersByQuery.set(query, []);
        mediaListenersByQuery.get(query).push(fn);
      }
    },
  });

  const viewer = createWaveformViewer({
    stage,
    canvas,
    tooltip,
    tooltipDot,
    tooltipText,
    metaEl,
    emptyEl,
    zoomInBtn,
    zoomOutBtn,
    resetBtn,
    onSignalChange,
  });

  function resetStats() {
    stats.mainRenders = 0;
    stats.mainLineTo = 0;
    stats.baseLineTo = 0;
    stats.mainFillRect = 0;
    stats.baseFillRect = 0;
    stats.mainFillText = 0;
    stats.baseFillText = 0;
    stats.mainStroke = 0;
    stats.baseStroke = 0;
    stats.drawImage = 0;
    stats.getRect = 0;
    stats.getStyle = 0;
    stats.rafScheduled = 0;
    stats.rafCancelled = 0;
    stats.mainStrokeStyles.length = 0;
    stats.baseStrokeStyles.length = 0;
    stats.baseFillStyles.length = 0;
    stats.baseFillTexts.length = 0;
    stats.baseRects.length = 0;
    stats.baseMovesAndLines.length = 0;
    stats.lastMainMoveX = null;
  }

  function dispatch(ev, payload = {}) {
    for (const fn of listeners.get(ev) || []) fn(payload);
  }

  function flushRaf() {
    const batch = rafQueue.splice(0);
    for (const item of batch) item.cb();
  }

  function cleanup() {
    globalThis.getComputedStyle = origGetComputedStyle;
    globalThis.requestAnimationFrame = origRaf;
    globalThis.cancelAnimationFrame = origCancelRaf;
    globalThis.ResizeObserver = origResizeObserver;
    globalThis.matchMedia = origMatchMedia;
  }

  return {
    viewer,
    stats,
    tooltip,
    tooltipDot,
    tooltipText,
    canvas,
    stage,
    zoomInBtn,
    zoomOutBtn,
    resetBtn,
    rafQueue,
    resetStats,
    dispatch,
    flushRaf,
    setRect(next) {
      currentRect = { ...next };
    },
    setTheme(next) {
      currentTheme = { ...next };
    },
    triggerResize() {
      for (const cb of resizeCallbacks) cb();
    },
    triggerThemeChange(query = "(prefers-color-scheme: dark)") {
      for (const fn of mediaListenersByQuery.get(query) || []) fn({ matches: true });
    },
    cleanup,
  };
}

function makeLargeParsedSub(pulseCount = 50000) {
  const pulses = new Array(pulseCount);
  for (let i = 0; i < pulseCount; i++) pulses[i] = i % 2 === 0 ? 500 : -500;
  return {
    kind: "sub",
    hasWaveform: true,
    metadataText: `RAW · 433.92 MHz · ${pulseCount} pulses`,
    signals: [
      {
        name: "RAW",
        protocol: "RAW",
        pulses,
        totalDurationUs: pulseCount * 500,
        metadataText: `RAW · 433.92 MHz · ${pulseCount} pulses`,
      },
    ],
  };
}

test("createWaveformViewer caches base layer, decimates 50,000 pulses to O(plotW), and does 1 marker lineTo + 0 layout/style reads per cached hover frame", () => {
  const h = createViewerHarness();
  try {
    h.viewer.setParsed(makeLargeParsedSub(50000));
    const plotW = 600 - 24; // PAD_X = 12 on both sides
    assert.ok(h.stats.baseLineTo > 0, "base layer should render decimated waveform");
    assert.ok(
      h.stats.baseLineTo <= plotW * 3 + 3,
      `expected O(plotW) lineTo calls, got ${h.stats.baseLineTo}`,
    );
    assert.equal(h.stats.drawImage, 1);
    assert.equal(h.stats.getRect, 1);
    assert.equal(h.stats.getStyle, 1);

    // Cached hover frame: 1 marker lineTo, 0 base redraws, 0 getBoundingClientRect, 0 getComputedStyle
    h.resetStats();
    h.dispatch("pointermove", { clientX: 300 });
    assert.equal(h.stats.mainLineTo, 0, "pointermove should defer rendering to rAF");
    h.flushRaf();

    assert.equal(h.stats.mainLineTo, 1, "hover frame should draw only the 1 vertical marker line");
    assert.equal(h.stats.baseLineTo, 0, "hover frame should reuse cached offscreen base layer");
    assert.equal(h.stats.drawImage, 1, "hover frame should composite cached base layer");
    assert.equal(h.stats.getRect, 0, "hover frame should reuse cached bounds");
    assert.equal(h.stats.getStyle, 0, "hover frame should reuse cached theme colors");
    assert.equal(h.tooltip.hidden, false);
    assert.match(h.tooltipText.textContent, /^Pulse \d+ of 50000 · (High \+500|Low -500) µs$/);
    assert.equal(h.stats.lastMainMoveX, 300);

    // Wheel zoom redraw on 50,000 pulses: decimated to O(plotW), 0 layout/style reads
    h.resetStats();
    let prevented = false;
    h.dispatch("wheel", {
      clientX: 300,
      deltaY: -100,
      preventDefault() {
        prevented = true;
      },
    });
    assert.equal(prevented, true, "wheel must call preventDefault() synchronously");
    h.flushRaf();
    assert.ok(
      h.stats.baseLineTo <= plotW * 3 + 3,
      `expected O(plotW) wheel lineTo calls, got ${h.stats.baseLineTo}`,
    );
    assert.equal(h.stats.getRect, 0);
    assert.equal(h.stats.getStyle, 0);
    assert.equal(h.viewer.getState().zoom, 1.5);
  } finally {
    h.cleanup();
  }
});

test("createWaveformViewer keeps exact step drawing for sparse pulses and falls back when offscreen canvas is unavailable", () => {
  const sparse = parseSignalFile("RAW_Data: 512 -504 1024 -512 512 -1016 508 -512\n", "sparse.sub");
  const h = createViewerHarness({
    supportOffscreen: false,
    supportDrawImage: false,
    supportRaf: false,
  });
  try {
    h.viewer.setParsed(sparse);
    // 3 horizontal grid lines + (2 * 8 - 1) = 15 exact waveform lineTo calls = 18
    assert.equal(h.stats.mainLineTo, 18);
    assert.equal(h.stats.drawImage, 0);

    // Without rAF, pointermove updates synchronously and tooltip shows exact pulse polarity
    h.resetStats();
    h.dispatch("pointermove", { clientX: 20 });
    assert.equal(h.tooltip.hidden, false);
    assert.equal(h.tooltipText.textContent, "Pulse 1 of 8 · High +512 µs");
    assert.equal(h.tooltipDot.className, "waveform-tooltip-dot is-high");
  } finally {
    h.cleanup();
  }
});

test("createWaveformViewer coalesces rapid pointermove and wheel events and cancels pending frames on pointerleave, resetView, and setParsed", () => {
  const h = createViewerHarness();
  try {
    const parsed = makeLargeParsedSub(2000);
    h.viewer.setParsed(parsed);
    h.resetStats();

    // 10 rapid pointermove events schedule only 1 rAF and render only the latest coordinate
    for (let i = 0; i < 10; i++) {
      h.dispatch("pointermove", { clientX: 100 + i * 20 });
    }
    assert.equal(h.stats.rafScheduled, 1);
    h.flushRaf();
    assert.equal(h.stats.drawImage, 1);
    assert.equal(h.stats.lastMainMoveX, 280);

    // 3 rapid wheel events accumulate zoom factor (1.5^3 = 3.375) into 1 frame
    h.resetStats();
    let preventCount = 0;
    for (let i = 0; i < 3; i++) {
      h.dispatch("wheel", {
        clientX: 300,
        deltaY: -100,
        preventDefault() {
          preventCount++;
        },
      });
    }
    assert.equal(preventCount, 3);
    assert.equal(h.stats.rafScheduled, 1);
    h.flushRaf();
    assert.ok(Math.abs(h.viewer.getState().zoom - 1.5 ** 3) < 1e-9);
    assert.equal(h.stats.drawImage, 1);

    // pointerleave cancels pending pointermove so stale callback cannot restore tooltip
    h.resetStats();
    h.dispatch("pointermove", { clientX: 200 });
    assert.equal(h.rafQueue.length, 1);
    h.dispatch("pointerleave");
    assert.equal(h.stats.rafCancelled, 1);
    assert.equal(h.tooltip.hidden, true);
    h.flushRaf();
    assert.equal(h.tooltip.hidden, true);

    // resetView cancels pending frame and resets zoom/pan
    h.resetStats();
    h.dispatch("pointermove", { clientX: 250 });
    h.viewer.resetView();
    assert.equal(h.stats.rafCancelled, 1);
    assert.equal(h.viewer.getState().zoom, 1);
    assert.equal(h.viewer.getState().panUs, 0);
    h.flushRaf();
    assert.equal(h.tooltip.hidden, true);

    // setParsed cancels pending frame
    h.resetStats();
    h.dispatch("pointermove", { clientX: 250 });
    h.viewer.setParsed(parsed);
    assert.equal(h.stats.rafCancelled, 1);
    h.flushRaf();
    assert.equal(h.tooltip.hidden, true);
  } finally {
    h.cleanup();
  }
});

test("createWaveformViewer clamps zoom and pan and handles drag panning and keyboard shortcuts", () => {
  const h = createViewerHarness({ supportRaf: false });
  try {
    h.viewer.setParsed(parseSignalFile("RAW_Data: 1000 -1000 1000 -1000\n", "test.sub"));

    // Zoom clamping [1, 64]
    h.viewer.setZoom(128, 0.5);
    assert.equal(h.viewer.getState().zoom, 64);
    assert.equal(h.zoomInBtn.disabled, true);
    h.viewer.setZoom(0.25, 0.5);
    assert.equal(h.viewer.getState().zoom, 1);
    assert.equal(h.viewer.getState().panUs, 0);
    assert.equal(h.zoomOutBtn.disabled, true);

    // Keyboard shortcuts: +, ArrowRight, ArrowLeft, 0
    h.dispatch("keydown", { key: "+", preventDefault() {} });
    assert.equal(h.viewer.getState().zoom, 2);
    const panBefore = h.viewer.getState().panUs;
    h.dispatch("keydown", { key: "ArrowRight", preventDefault() {} });
    assert.ok(h.viewer.getState().panUs > panBefore);
    h.dispatch("keydown", { key: "ArrowLeft", preventDefault() {} });
    assert.ok(Math.abs(h.viewer.getState().panUs - panBefore) < 1e-6);

    // Drag panning invalidates bounds on pointerdown and clamps pan within [0, total - span]
    h.resetStats();
    h.dispatch("pointerdown", { clientX: 300, pointerId: 1 });
    h.dispatch("pointermove", { clientX: -1000 });
    assert.equal(h.stats.getRect, 1, "pointerdown should invalidate bounds once for the drag");
    assert.equal(h.viewer.getState().panUs, 2000, "pan should clamp at maxPan (totalUs - span)");
    h.dispatch("pointerup");

    h.dispatch("keydown", { key: "0", preventDefault() {} });
    assert.equal(h.viewer.getState().zoom, 1);
    assert.equal(h.viewer.getState().panUs, 0);
  } finally {
    h.cleanup();
  }
});

test("createWaveformViewer does not lock zero-sized bounds while modal is hidden and invalidates caches on draw, ResizeObserver, and dark mode change", () => {
  const h = createViewerHarness({ rect: { left: 0, top: 0, width: 0, height: 0 } });
  try {
    h.viewer.setParsed(makeLargeParsedSub(1000));
    // Modal opens and canvas gets real non-zero size
    h.setRect({ left: 10, top: 20, width: 800, height: 120 });
    h.resetStats();
    h.viewer.draw();
    assert.equal(h.stats.getRect, 1);
    assert.equal(h.stats.getStyle, 1);
    assert.equal(h.canvas.width, 800);
    assert.equal(h.canvas.height, 120);

    // ResizeObserver invalidates bounds and re-renders at new width
    h.setRect({ left: 10, top: 20, width: 500, height: 120 });
    h.resetStats();
    h.triggerResize();
    assert.equal(h.stats.getRect, 1);
    assert.equal(h.canvas.width, 500);

    // Dark mode media query change invalidates color cache and offscreen base layer immediately
    h.setTheme({
      "--wave-stroke": "#63c08c",
      "--wave-grid": "rgba(99, 192, 140, 0.2)",
      "--wave-marker": "rgba(255, 255, 255, 0.5)",
    });
    h.resetStats();
    h.triggerThemeChange();
    assert.equal(h.stats.getStyle, 1);
    assert.ok(
      h.stats.baseStrokeStyles.includes("#63c08c"),
      "base layer should re-render with dark-mode stroke",
    );
    assert.equal(h.stats.drawImage, 1);

    // Forced-colors media query change invalidates color cache and redraws with system colors
    h.setTheme({
      "--wave-stroke": "#63c08c",
      "--wave-grid": "rgba(99, 192, 140, 0.2)",
      "--wave-marker": "CanvasText",
      "--wave-overlay-divider": "Highlight",
    });
    h.resetStats();
    h.triggerThemeChange("(forced-colors: active)");
    assert.equal(h.stats.getStyle, 1);
    assert.equal(h.stats.drawImage, 1);
  } finally {
    h.cleanup();
  }
});

function setupWaveformDom() {
  const dom = new JSDOM(`<!doctype html>
    <div id="parent">
      <div class="waveform-controls">
        <select id="signal-select" hidden></select>
        <button id="pan-left" type="button">Pan left</button>
        <button id="pan-right" type="button">Pan right</button>
        <button id="zoom-out" type="button">Zoom -</button>
        <button id="zoom-in" type="button">Zoom +</button>
        <button id="reset" type="button">Reset</button>
      </div>
      <div id="stage">
        <canvas id="canvas" tabindex="0"></canvas>
      </div>
      <div id="tooltip" hidden>
        <span id="tooltip-dot" class="waveform-tooltip-dot is-high"></span>
        <span id="tooltip-text"></span>
      </div>
      <span id="meta"></span>
      <p id="status" role="status" aria-live="polite" aria-atomic="true"></p>
      <p id="empty" hidden></p>
    </div>`);
  const { window } = dom;
  const prevDoc = globalThis.document;
  globalThis.document = window.document;
  const $ = (id) => window.document.getElementById(id);
  const announcements = [];
  const viewer = createWaveformViewer({
    stage: $("stage"),
    canvas: $("canvas"),
    tooltip: $("tooltip"),
    tooltipDot: $("tooltip-dot"),
    tooltipText: $("tooltip-text"),
    metaEl: $("meta"),
    emptyEl: $("empty"),
    signalSelect: $("signal-select"),
    panLeftBtn: $("pan-left"),
    panRightBtn: $("pan-right"),
    zoomInBtn: $("zoom-in"),
    zoomOutBtn: $("zoom-out"),
    resetBtn: $("reset"),
    statusEl: $("status"),
    onAnnounce: (msg) => announcements.push(msg),
  });
  return {
    window,
    $,
    viewer,
    announcements,
    cleanup: () => {
      globalThis.document = prevDoc;
      dom.window.close();
    },
  };
}

test("createWaveformViewer supports pan button states, keyboard pulse stepping, Escape dismissal, and announcements", () => {
  const { window, $, viewer, announcements, cleanup } = setupWaveformDom();
  try {
    const parsed = parseSignalFile(
      "500 -500 1000 -500 250 -750 600 -400 800 -200 300 -700 400 -600",
      "demo.ask.raw",
    );
    viewer.setParsed(parsed);

    // At 1x zoom, pan buttons are disabled
    assert.equal($("pan-left").disabled, true);
    assert.equal($("pan-right").disabled, true);
    assert.equal(announcements.length, 0);

    // Zoom in -> both pan buttons enabled, status announced
    $("zoom-in").click();
    assert.equal(viewer.getState().zoom, 2);
    assert.equal($("pan-left").disabled, false);
    assert.equal($("pan-right").disabled, false);
    assert.equal($("status").textContent, "Zoom 2x");
    assert.equal(announcements.at(-1), "Zoom 2x");

    // Pan all the way left disables pan-left; pan all the way right disables pan-right
    for (let i = 0; i < 6; i++) $("pan-left").click();
    assert.equal(viewer.getState().panUs, 0);
    assert.equal($("pan-left").disabled, true);
    assert.equal($("pan-right").disabled, false);
    assert.equal($("status").textContent, "Panned to 0%");

    for (let i = 0; i < 10; i++) $("pan-right").click();
    assert.equal($("pan-right").disabled, true);
    assert.equal($("pan-left").disabled, false);
    assert.equal($("status").textContent, "Panned to 100%");

    // Keyboard pulse stepping with ], [, PageDown, PageUp, Home, End and auto-panning
    const canvas = $("canvas");
    const fireKey = (key) => {
      const ev = new window.KeyboardEvent("keydown", { key, bubbles: true, cancelable: true });
      canvas.dispatchEvent(ev);
      return ev;
    };

    fireKey("]");
    assert.equal(viewer.getState().selectedPulseIdx, 0);
    assert.equal($("tooltip").hidden, false);
    assert.equal($("tooltip-text").textContent, "Pulse 1 of 14 · High +500 µs");
    assert.equal($("tooltip-dot").classList.contains("is-high"), true);
    assert.equal(viewer.getState().panUs, 0, "auto-panned back to bring pulse 0 into view");
    assert.equal($("status").textContent, "Pulse 1 of 14, high, +500 µs");

    fireKey("PageDown");
    assert.equal(viewer.getState().selectedPulseIdx, 10);
    assert.ok(viewer.getState().panUs > 0, "auto-panned forward to keep pulse 11 visible");

    fireKey("PageUp");
    assert.equal(viewer.getState().selectedPulseIdx, 0);

    fireKey("End");
    assert.equal(viewer.getState().selectedPulseIdx, 13);
    assert.equal($("tooltip-text").textContent, "Pulse 14 of 14 · Low -600 µs");
    assert.equal($("tooltip-dot").classList.contains("is-low"), true);

    fireKey("[");
    assert.equal(viewer.getState().selectedPulseIdx, 12);

    fireKey("Home");
    assert.equal(viewer.getState().selectedPulseIdx, 0);

    // Pointer hover + leave while keyboard pulse is active does not spam announcements or trap Escape
    const countBeforeHover = announcements.length;
    canvas.dispatchEvent(new window.MouseEvent("pointermove", { clientX: 300, bubbles: true }));
    assert.equal(
      announcements.length,
      countBeforeHover,
      "pointer hover must not trigger live announcements",
    );
    canvas.dispatchEvent(new window.MouseEvent("pointerleave", { bubbles: true }));
    assert.equal(
      $("tooltip").hidden,
      false,
      "keyboard pulse readout remains visible after pointer leaves",
    );

    // First Escape consumes event and stops propagation; second Escape bubbles
    let parentEscCount = 0;
    $("parent").addEventListener("keydown", (e) => {
      if (e.key === "Escape") parentEscCount++;
    });
    const esc1 = fireKey("Escape");
    assert.equal(esc1.defaultPrevented, true);
    assert.equal(parentEscCount, 0, "first Escape stops propagation");
    assert.equal($("tooltip").hidden, true);
    assert.equal(viewer.getState().selectedPulseIdx, -1);

    const esc2 = fireKey("Escape");
    assert.equal(esc2.defaultPrevented, false);
    assert.equal(parentEscCount, 1, "second Escape bubbles to parent");

    // Reset announces politely
    $("reset").click();
    assert.equal($("status").textContent, "View reset to 1x");
  } finally {
    cleanup();
  }
});

test("createWaveformViewer handles zero-pulse files and multi-signal IR selection announcements", () => {
  const { window, $, viewer, announcements, cleanup } = setupWaveformDom();
  try {
    // Zero-pulse file keeps pan buttons disabled and ignores pulse-stepping keys
    const nonRaw = parseSignalFile("Protocol: Princeton\nFrequency: 315000000\n", "key.sub");
    viewer.setParsed(nonRaw);
    assert.equal($("pan-left").disabled, true);
    assert.equal($("pan-right").disabled, true);
    assert.equal($("zoom-in").disabled, true);
    $("canvas").dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "]", bubbles: true, cancelable: true }),
    );
    assert.equal($("tooltip").hidden, true);
    assert.equal(announcements.length, 0);

    // Multi-signal IR file announces signal selection change
    const ir = parseSignalFile(
      [
        "Filetype: IR signals file",
        "Version: 1",
        "name: Power",
        "type: raw",
        "frequency: 38000",
        "duty_cycle: 0.330000",
        "data: 9000 4500 560 560",
        "#",
        "name: Vol_Up",
        "type: raw",
        "frequency: 36000",
        "duty_cycle: 0.500000",
        "data: 2400 600 1200 600",
      ].join("\n"),
      "tv.ir",
    );
    viewer.setParsed(ir);
    assert.equal($("signal-select").hidden, false);
    $("signal-select").value = "1";
    $("signal-select").dispatchEvent(new window.Event("change"));
    assert.match($("status").textContent, /Selected signal Vol_Up/);
    assert.match(announcements.at(-1), /Selected signal Vol_Up/);
  } finally {
    cleanup();
  }
});

test("createWaveformViewer caches sliceOverlay in baseCanvas with zero main-canvas overlay draws on hover and invalidates on overlay and theme changes", () => {
  const h = createViewerHarness({
    themeVars: {
      "--wave-stroke": "#2f6f4e",
      "--wave-grid": "rgba(47, 111, 78, 0.14)",
      "--wave-marker": "rgba(20, 20, 19, 0.35)",
      "--wave-overlay-gap": "rgba(180, 83, 9, 0.12)",
      "--wave-overlay-divider": "rgba(29, 78, 216, 0.35)",
      "--wave-overlay-bit": "#1d4ed8",
      "--wave-overlay-bit-bg": "rgba(29, 78, 216, 0.08)",
    },
  });
  try {
    const parsed = parseSignalFile(
      "RAW_Data: 500 -500 500 -500 500 -500 500 -500\n",
      "overlay.sub",
    );
    h.viewer.setParsed(parsed);

    const overlayA = {
      gapSpans: [{ startUs: 1500, endUs: 2000, pulseIdx: 3 }],
      packetBoundariesUs: [2000],
      bitSpans: [
        { startUs: 0, endUs: 1000, bit: "0" },
        { startUs: 1000, endUs: 1500, bit: "1" },
        { startUs: 2000, endUs: 3000, bit: "0" },
        { startUs: 3000, endUs: 4000, bit: "1" },
      ],
    };

    h.resetStats();
    h.viewer.setSliceOverlay(overlayA);
    assert.equal(h.stats.drawImage, 1, "setting overlay should rebuild and composite baseCanvas");
    assert.ok(
      h.stats.baseFillRect > 0,
      "overlay gaps/bit backgrounds should render into baseCanvas",
    );
    assert.equal(h.stats.baseFillText, 4, "overlay bit labels should render into baseCanvas");
    assert.equal(h.stats.mainFillRect, 0, "overlay rects should not draw on main canvas");
    assert.equal(h.stats.mainFillText, 0, "overlay bit labels should not draw on main canvas");

    // Hover frame: zero overlay draws on main or base canvas, only 1 marker line + 1 drawImage
    h.resetStats();
    h.dispatch("pointermove", { clientX: 250 });
    h.flushRaf();
    assert.equal(h.stats.drawImage, 1);
    assert.equal(h.stats.mainLineTo, 1, "hover frame should draw only the active marker line");
    assert.equal(h.stats.mainFillRect, 0, "hover frame must not draw overlay rects on main canvas");
    assert.equal(h.stats.mainFillText, 0, "hover frame must not draw overlay text on main canvas");
    assert.equal(h.stats.baseLineTo, 0, "hover frame must reuse cached baseCanvas");
    assert.equal(h.stats.baseFillRect, 0, "hover frame must not redraw overlay into baseCanvas");
    assert.equal(
      h.stats.baseFillText,
      0,
      "hover frame must not redraw overlay text into baseCanvas",
    );

    // Same overlay reference is a no-op
    h.resetStats();
    h.viewer.setSliceOverlay(overlayA);
    assert.equal(h.stats.mainRenders, 0);
    assert.equal(h.stats.drawImage, 0);
    assert.equal(h.stats.baseFillRect, 0);

    // Changing only overlay theme colors invalidates baseCacheKey on theme change
    h.setTheme({
      "--wave-stroke": "#2f6f4e",
      "--wave-grid": "rgba(47, 111, 78, 0.14)",
      "--wave-marker": "rgba(20, 20, 19, 0.35)",
      "--wave-overlay-gap": "rgba(251, 191, 36, 0.25)",
      "--wave-overlay-divider": "rgba(96, 165, 250, 0.6)",
      "--wave-overlay-bit": "#93c5fd",
      "--wave-overlay-bit-bg": "rgba(96, 165, 250, 0.18)",
    });
    h.resetStats();
    h.triggerThemeChange();
    assert.equal(h.stats.drawImage, 1);
    assert.ok(h.stats.baseFillStyles.includes("rgba(251, 191, 36, 0.25)"));
    assert.ok(h.stats.baseStrokeStyles.includes("rgba(96, 165, 250, 0.6)"));
    assert.ok(h.stats.baseFillStyles.includes("#93c5fd"));
    assert.ok(h.stats.baseFillStyles.includes("rgba(96, 165, 250, 0.18)"));

    // Clearing overlay to null invalidates cache and removes overlay draws; repeating null is a no-op
    h.resetStats();
    h.viewer.setSliceOverlay(null);
    assert.equal(h.stats.drawImage, 1);
    assert.equal(h.stats.baseFillRect, 0);
    assert.equal(h.stats.baseFillText, 0);

    h.resetStats();
    h.viewer.setSliceOverlay(null);
    assert.equal(h.stats.mainRenders, 0);
    assert.equal(h.stats.drawImage, 0);
  } finally {
    h.cleanup();
  }
});

test("createWaveformViewer binary-search culls off-screen sliceOverlay items on zoom/pan and preserves alternating bit parity", () => {
  const h = createViewerHarness({ supportRaf: false });
  try {
    // 128 equal bits across 128,000 us (1000 us per bit), with 127 dividers and 128 gaps
    const parsed = makeLargeParsedSub(256); // 256 * 500 = 128,000 us
    const bitSpans = [];
    const gapSpans = [];
    const packetBoundariesUs = [];
    for (let i = 0; i < 128; i++) {
      bitSpans.push({ startUs: i * 1000, endUs: (i + 1) * 1000, bit: i % 2 === 0 ? "0" : "1" });
      gapSpans.push({ startUs: i * 1000, endUs: i * 1000 + 200, pulseIdx: i * 2 });
      if (i > 0) packetBoundariesUs.push(i * 1000);
    }

    h.viewer.setParsed(parsed);
    h.viewer.setSliceOverlay({ gapSpans, packetBoundariesUs, bitSpans });

    // Zoom 32x centered at 50% -> visible span is 4000 us (62,000 us .. 66,000 us): 4 bits (indices 62..65)
    h.resetStats();
    h.viewer.setZoom(32, 0.5);
    const state = h.viewer.getState();
    assert.equal(state.zoom, 32);
    assert.equal(state.panUs, 62000);

    // Only the 4 visible bits should be labeled (not all 128)
    assert.equal(h.stats.baseFillText, 4);
    assert.deepEqual(
      h.stats.baseFillTexts.map((t) => t.text),
      ["0", "1", "0", "1"],
    );

    // Alternating bit-bg shading uses original index i % 2 === 1 (indices 63 and 65 -> 2 bit-bg rects)
    const bitBgRects = h.stats.baseRects.filter((r) => r.y === 20);
    assert.equal(
      bitBgRects.length,
      2,
      "odd-indexed visible bits (63, 65) should receive alternating shading",
    );
    const gapRects = h.stats.baseRects.filter((r) => r.y === 0);
    assert.equal(gapRects.length, 4, "only visible gapSpans should be drawn");

    // 3 grid lines + 1 waveform + 5 visible boundaries (62000..66000 inclusive) = 9 strokes (not 127+)
    assert.equal(h.stats.baseStroke, 3 + 1 + 5);
  } finally {
    h.cleanup();
  }
});

test("createWaveformViewer deduplicates setSliceOverlay during onSignalChange to 1 render and recovers if onSignalChange throws", () => {
  const overlay = {
    gapSpans: [{ startUs: 0, endUs: 500, pulseIdx: 0 }],
    packetBoundariesUs: [],
    bitSpans: [{ startUs: 0, endUs: 1000, bit: "1" }],
  };
  let shouldThrow = false;
  let viewerRef = null;
  const h = createViewerHarness({
    onSignalChange() {
      if (shouldThrow) throw new Error("boom");
      if (viewerRef) viewerRef.setSliceOverlay(overlay);
    },
  });
  viewerRef = h.viewer;

  try {
    const parsed = parseSignalFile("RAW_Data: 500 -500 500 -500\n", "single.sub");
    h.viewer.setParsed(parsed);
    assert.equal(
      h.stats.mainRenders,
      1,
      "setParsed with synchronous setSliceOverlay must render only once",
    );
    assert.equal(h.stats.drawImage, 1);
    assert.equal(h.stats.baseFillText, 1);

    // If onSignalChange throws, suppressOverlayRender must reset via finally
    shouldThrow = true;
    assert.throws(() => h.viewer.setParsed(parsed), /boom/);
    shouldThrow = false;

    h.resetStats();
    h.viewer.setSliceOverlay({ gapSpans: [], packetBoundariesUs: [], bitSpans: [] });
    assert.equal(
      h.stats.mainRenders,
      1,
      "subsequent setSliceOverlay should still render after thrown callback",
    );
  } finally {
    h.cleanup();
  }
});

test("createWaveformViewer draws sliceOverlay directly when offscreen canvas is unavailable and tolerates minimal mock contexts", () => {
  const overlay = {
    gapSpans: [{ startUs: 0, endUs: 500, pulseIdx: 0 }],
    packetBoundariesUs: [1000],
    bitSpans: [
      { startUs: 0, endUs: 1000, bit: "0" },
      { startUs: 1000, endUs: 2000, bit: "1" },
    ],
  };
  const parsed = parseSignalFile("RAW_Data: 500 -500 500 -500\n", "fallback.sub");

  const fallback = createViewerHarness({
    supportOffscreen: false,
    supportDrawImage: false,
    supportRaf: false,
  });
  try {
    fallback.viewer.setParsed(parsed);
    fallback.resetStats();
    fallback.viewer.setSliceOverlay(overlay);
    assert.equal(fallback.stats.drawImage, 0);
    assert.ok(
      fallback.stats.mainFillRect > 0,
      "fallback mode should draw overlay rects on main context",
    );
    assert.equal(
      fallback.stats.mainFillText,
      2,
      "fallback mode should draw bit labels on main context",
    );
  } finally {
    fallback.cleanup();
  }

  const minimal = createViewerHarness({ minimalCtx: true, supportRaf: false });
  try {
    minimal.viewer.setParsed(parsed);
    assert.doesNotThrow(() => {
      minimal.viewer.setSliceOverlay(overlay);
      minimal.dispatch("pointermove", { clientX: 200 });
    });
  } finally {
    minimal.cleanup();
  }
});

test("createWaveformViewer transfers focus to enabled sibling or canvas when controls disable at limits", () => {
  const { window, $, viewer, cleanup } = setupWaveformDom();
  try {
    const doc = window.document;
    const outsideBtn = doc.createElement("button");
    outsideBtn.id = "outside-btn";
    doc.body.append(outsideBtn);

    const parsed = parseSignalFile(
      "Filetype: Flipper SubGhz RAW File\nVersion: 1\nFrequency: 433920000\nPreset: FuriHalSubGhzPresetOok650Async\nProtocol: RAW\nRAW_Data: 500 -500 1000 -500 500 -1000 500 -500\n",
      "sample.sub",
    );
    viewer.setParsed(parsed);

    // 1. Zoom in to MAX_ZOOM -> disables zoom-in and moves focus to zoom-out
    $("zoom-in").focus();
    for (let i = 0; i < 10; i++) {
      if (!$("zoom-in").disabled) $("zoom-in").click();
    }
    assert.equal($("zoom-in").disabled, true);
    assert.equal(doc.activeElement, $("zoom-out"), "focus moves to zoom-out at max zoom");

    // 2. Zoom out to 2x, then pan right to end -> disables pan-right and moves focus to pan-left
    for (let i = 0; i < 5; i++) $("zoom-out").click();
    assert.equal(viewer.getState().zoom, 2);
    $("pan-right").focus();
    for (let i = 0; i < 20; i++) {
      if (!$("pan-right").disabled) $("pan-right").click();
    }
    assert.equal($("pan-right").disabled, true);
    assert.equal(doc.activeElement, $("pan-left"), "focus moves to pan-left at right pan limit");

    // 3. Pan left to start -> disables pan-left and moves focus to pan-right
    $("pan-left").focus();
    for (let i = 0; i < 20; i++) {
      if (!$("pan-left").disabled) $("pan-left").click();
    }
    assert.equal($("pan-left").disabled, true);
    assert.equal(doc.activeElement, $("pan-right"), "focus moves to pan-right at left pan limit");

    // 4. Reset -> disables reset and moves focus to zoom-in
    $("reset").focus();
    $("reset").click();
    assert.equal($("reset").disabled, true);
    assert.equal(doc.activeElement, $("zoom-in"), "focus moves to zoom-in after reset");

    // 5. Zoom in once then zoom out to MIN_ZOOM -> disables zoom-out and moves focus to zoom-in
    $("zoom-in").click();
    $("zoom-out").focus();
    $("zoom-out").click();
    assert.equal($("zoom-out").disabled, true);
    assert.equal(doc.activeElement, $("zoom-in"), "focus moves to zoom-in at min zoom");

    // 6. When no sibling toolbar buttons are focusable, disabling active control falls back to canvas
    $("zoom-in").hidden = true;
    $("reset").hidden = true;
    $("pan-left").hidden = true;
    $("pan-right").hidden = true;
    $("zoom-in").disabled = false;
    $("zoom-in").click(); // zoom to 2x
    $("zoom-out").focus();
    $("zoom-out").click(); // back to 1x -> zoom-out disables, only canvas is focusable
    assert.equal($("zoom-out").disabled, true);
    assert.equal(
      doc.activeElement,
      $("canvas"),
      "focus falls back to canvas when no sibling buttons are focusable",
    );
    $("zoom-in").hidden = false;
    $("reset").hidden = false;
    $("pan-left").hidden = false;
    $("pan-right").hidden = false;

    // 7. External focus is never stolen when controls disable
    viewer.setParsed(parsed);
    outsideBtn.focus();
    viewer.setParsed(parseSignalFile("Protocol: Princeton\nFrequency: 315000000\n", "empty.sub"));
    assert.equal(doc.activeElement, outsideBtn, "external focus is preserved");
  } finally {
    cleanup();
  }
});

function encodeVarintUint32(value) {
  const out = [];
  let v = value >>> 0;
  while (v >= 0x80) {
    out.push((v & 0x7f) | 0x80);
    v >>>= 7;
  }
  out.push(v);
  return out;
}

function buildRiflCapture({
  version = 1,
  frequency = 125000,
  dutyCycle = 0.5,
  maxBufferSize = 1024,
  buffers = [],
} = {}) {
  const chunks = [];
  let totalLen = 20;
  for (const pairs of buffers) {
    const raw = [];
    for (const [high, low] of pairs) {
      raw.push(...encodeVarintUint32(high), ...encodeVarintUint32(high + low)); // (pulse, period)
    }
    const chunkBytes = Uint8Array.from(raw);
    chunks.push(chunkBytes);
    totalLen += 4 + chunkBytes.length;
  }
  const out = new Uint8Array(totalLen);
  const view = new DataView(out.buffer);
  view.setUint32(0, 0x4c464952, true); // "RIFL"
  view.setUint32(4, version, true);
  view.setFloat32(8, frequency, true);
  view.setFloat32(12, dutyCycle, true);
  view.setUint32(16, maxBufferSize, true);
  let offset = 20;
  for (const chunk of chunks) {
    view.setUint32(offset, chunk.length, true);
    offset += 4;
    out.set(chunk, offset);
    offset += chunk.length;
  }
  return out;
}

test("isRiflBinary matches 4-byte little-endian RIFL magic and rejects non-RIFL inputs", () => {
  assert.equal(isRiflBinary(new Uint8Array([0x52, 0x49, 0x46, 0x4c])), true);
  assert.equal(isRiflBinary(buildRiflCapture()), true);
  assert.equal(isRiflBinary(new Uint8Array([0x52, 0x49, 0x46])), false);
  assert.equal(isRiflBinary(new Uint8Array([0x4c, 0x46, 0x49, 0x52])), false);
  assert.equal(isRiflBinary(new Uint8Array([0x00, 0x01, 0x02, 0x03])), false);
  assert.equal(isRiflBinary("RIFL"), false);
  assert.equal(isRiflBinary(null), false);
});

test("parseSignalFile decodes valid multi-buffer binary RIFL .ask.raw and .psk.raw captures", () => {
  const askBytes = buildRiflCapture({
    frequency: 125000,
    dutyCycle: 0.5,
    maxBufferSize: 512,
    buffers: [
      [
        [64, 128],
        [256, 512],
      ],
      [
        [20000, 1024],
        [300, 600],
      ],
    ],
  });

  const ask = parseSignalFile(askBytes, "em4100.ask.raw");
  assert.equal(ask.kind, "ask.raw");
  assert.equal(ask.protocol, "ASK RAW");
  assert.equal(ask.isBinary, true);
  assert.equal(ask.hasWaveform, true);
  assert.equal(ask.frequencyHz, 125000);
  assert.equal(ask.frequencyLabel, "125 kHz");
  assert.equal(ask.dutyCycle, 0.5);
  assert.deepEqual(ask.pulses, [64, -128, 256, -512, 20000, -1024, 300, -600]);
  assert.equal(ask.totalDurationUs, 64 + 128 + 256 + 512 + 20000 + 1024 + 300 + 600);
  assert.equal(ask.metadataText, "ASK RAW · RIFL · 125 kHz · 50% duty · 8 pulses");
  assert.equal(ask.signals.length, 1);

  const pskBytes = buildRiflCapture({
    frequency: 125000,
    dutyCycle: 0.5,
    buffers: [[[128, 256]]],
  });
  const psk = parseSignalFile(pskBytes, "indala.psk.raw");
  assert.equal(psk.kind, "psk.raw");
  assert.equal(psk.protocol, "PSK RAW");
  assert.equal(psk.hasWaveform, true);
  assert.deepEqual(psk.pulses, [128, -256]);

  // Non-RIFL Uint8Array still decodes as UTF-8 text
  const textBytes = new TextEncoder().encode("500 -500 1000 -500");
  const textParsed = parseSignalFile(textBytes, "text.ask.raw");
  assert.equal(textParsed.hasWaveform, true);
  assert.deepEqual(textParsed.pulses, [500, -500, 1000, -500]);
});

test("parseSignalFile rejects malformed RIFL captures cleanly without throwing", () => {
  // 1. Truncated header (< 20 bytes)
  const shortHeader = new Uint8Array([0x52, 0x49, 0x46, 0x4c, 0x01, 0x00, 0x00, 0x00]);
  const r1 = parseSignalFile(shortHeader, "short.ask.raw");
  assert.equal(r1.hasWaveform, false);
  assert.deepEqual(r1.pulses, []);
  assert.match(r1.error, /Truncated RIFL header/i);

  // 2. Unsupported version
  const badVersion = buildRiflCapture({ version: 2, buffers: [[[100, 200]]] });
  const r2 = parseSignalFile(badVersion, "v2.ask.raw");
  assert.equal(r2.hasWaveform, false);
  assert.match(r2.error, /Unsupported RIFL version/i);

  // 3. buffer_size > max_buffer_size
  const tooLargeBuf = buildRiflCapture({ maxBufferSize: 2, buffers: [[[300, 400]]] });
  const r3 = parseSignalFile(tooLargeBuf, "bigbuf.ask.raw");
  assert.equal(r3.hasWaveform, false);
  assert.match(r3.error, /Invalid RIFL buffer size/i);

  // 4. buffer_size > remaining bytes (truncated buffer body)
  const valid = buildRiflCapture({ buffers: [[[300, 400]]] });
  const truncatedBody = valid.subarray(0, valid.length - 1);
  const r4 = parseSignalFile(truncatedBody, "truncbody.ask.raw");
  assert.equal(r4.hasWaveform, false);
  assert.match(r4.error, /Invalid RIFL buffer size/i);

  // 5. Truncated buffer size prefix (< 4 bytes trailing)
  const trailing = new Uint8Array(22);
  trailing.set(buildRiflCapture().subarray(0, 20), 0);
  trailing[20] = 0x04;
  trailing[21] = 0x00;
  const r5 = parseSignalFile(trailing, "truncprefix.ask.raw");
  assert.equal(r5.hasWaveform, false);
  assert.match(r5.error, /Truncated RIFL buffer size prefix/i);

  // 6. Truncated varint sequence (continuation bit set at end of buffer)
  const badVarint = new Uint8Array(20 + 4 + 2);
  badVarint.set(buildRiflCapture({ maxBufferSize: 64 }).subarray(0, 20), 0);
  new DataView(badVarint.buffer).setUint32(20, 2, true);
  badVarint[24] = 0x40; // valid high = 64
  badVarint[25] = 0x80; // unterminated low varint
  const r6 = parseSignalFile(badVarint, "badvarint.ask.raw");
  assert.equal(r6.hasWaveform, false);
  assert.match(r6.error, /Malformed or truncated RIFL varint/i);

  // 7. Incomplete varint pair (only 1 value in buffer)
  const oddPair = new Uint8Array(20 + 4 + 1);
  oddPair.set(buildRiflCapture({ maxBufferSize: 64 }).subarray(0, 20), 0);
  new DataView(oddPair.buffer).setUint32(20, 1, true);
  oddPair[24] = 0x40;
  const r7 = parseSignalFile(oddPair, "oddpair.ask.raw");
  assert.equal(r7.hasWaveform, false);
  assert.match(r7.error, /Malformed or truncated RIFL varint/i);

  // 8. Overlong varint (> 5 bytes / overflow)
  const overlong = new Uint8Array(20 + 4 + 6);
  overlong.set(buildRiflCapture({ maxBufferSize: 64 }).subarray(0, 20), 0);
  new DataView(overlong.buffer).setUint32(20, 6, true);
  overlong.set([0x80, 0x80, 0x80, 0x80, 0x80, 0x01], 24);
  const r8 = parseSignalFile(overlong, "overlong.ask.raw");
  assert.equal(r8.hasWaveform, false);
  assert.match(r8.error, /Malformed or truncated RIFL varint/i);
});
