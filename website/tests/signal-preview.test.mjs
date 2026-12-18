// Unit tests for raw .sub/.ir/.ask.raw/.psk.raw signal waveform parsing
// and zero-build syntax tokenization for .sub, .ir, .nfc, .rfid, .ibtn files.
import { test } from "node:test";
import assert from "node:assert/strict";
import { JSDOM } from "jsdom";

import {
  isInspectableSignalFile,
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
    [".sub", "# comment\nFiletype: Flipper SubGhz RAW File\nFrequency: 433920000\nPreset: FuriHalSubGhzPresetOok650Async\nProtocol: RAW\nRAW_Data: 512 -504 1024\n"],
    [".ir", "Filetype: IR signals file\nname: Power\ntype: raw\nfrequency: 38000\ndata: 9000 4500 560\naddress: 04 00 00 00\n"],
    [".nfc", "Filetype: Flipper NFC device\nDevice type: Mifare Classic\nUID: 04 1A 2B 3C\nBlock 0: FF FF FF FF ?? ??\n"],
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
    viewer.setParsed(parseSignalFile("Filetype: IR signals file\nVersion: 1\n", "remote.ir"), { preserveView: true });
    assert.equal(stage.hidden, true);
    assert.equal(emptyEl.hidden, false);
    assert.equal(viewer.getState().zoom, 1);
    assert.equal(viewer.getState().pulseCount, 0);
  } finally {
    globalThis.document = prevDoc;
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
    assert.equal(announcements.length, countBeforeHover, "pointer hover must not trigger live announcements");
    canvas.dispatchEvent(new window.MouseEvent("pointerleave", { bubbles: true }));
    assert.equal($("tooltip").hidden, false, "keyboard pulse readout remains visible after pointer leaves");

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
    $("canvas").dispatchEvent(new window.KeyboardEvent("keydown", { key: "]", bubbles: true, cancelable: true }));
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
