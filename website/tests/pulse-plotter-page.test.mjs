// JSDOM end-to-end tests for the standalone offline /pulse-plotter/ page:
// offline load without Web Serial, local file picker & drag-and-drop,
// size/binary/extension guards, IR signal switching, interactive slicing,
// and sessionStorage handoff from /files/.
import { test } from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { JSDOM } from "jsdom";

import { PLOTTER_HANDOFF_KEY, MAX_PLOTTER_BYTES } from "../public/js/flipper/pulse-slicer.js";

const here = path.dirname(fileURLToPath(import.meta.url));
const html = fs.readFileSync(path.join(here, "../public/pulse-plotter/index.html"), "utf8");

const SAMPLE_SUB = [
  "Filetype: Flipper SubGhz RAW File",
  "Version: 1",
  "Frequency: 433920000",
  "Preset: FuriHalSubGhzPresetOok650Async",
  "Protocol: RAW",
  "RAW_Data: 350 -1050 1050 -350 350 -1050 1050 -350 1050 -350 350 -1050 350 -1050 1050 -350",
].join("\n");

const SAMPLE_IR = [
  "Filetype: IR signals file",
  "Version: 1",
  "#",
  "name: Power",
  "type: raw",
  "frequency: 38000",
  "duty_cycle: 0.330000",
  "data: 9000 4500 560 560 560 1690 560 560 560 1690 560 1690 560 560 560 560 560 1690 560",
  "#",
  "name: Vol_Up",
  "type: raw",
  "frequency: 36000",
  "duty_cycle: 0.500000",
  "data: 1200 400 400 1200 1200 400 1200 400 400 1200 400 1200 1200 400 400 1200",
].join("\n");

function makeFakeFile(name, content) {
  const bytes = content instanceof Uint8Array ? content : new TextEncoder().encode(String(content));
  return {
    name,
    size: bytes.length,
    async arrayBuffer() {
      return bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.byteLength);
    },
  };
}

async function openPlotterPage({
  handoff = null,
  clipboard = {
    lastWritten: "",
    async writeText(text) {
      this.lastWritten = text;
    },
  },
} = {}) {
  const dom = new JSDOM(html, { url: "https://flipware-fw.dev/pulse-plotter/" });
  const { window } = dom;
  if (handoff !== null) {
    window.sessionStorage.setItem(
      PLOTTER_HANDOFF_KEY,
      typeof handoff === "string" ? handoff : JSON.stringify(handoff),
    );
  }

  // Deliberately omit navigator.serial to verify zero Web Serial dependency
  const nav = clipboard ? { clipboard } : {};

  Object.assign(globalThis, {
    window,
    document: window.document,
    HTMLElement: window.HTMLElement,
    Event: window.Event,
    CustomEvent: window.CustomEvent,
    getComputedStyle: window.getComputedStyle.bind(window),
  });
  Object.defineProperty(globalThis, "navigator", { value: nav, configurable: true });
  window.gtag = () => {};

  await import(`../public/js/pulse-plotter-page.js?${Math.random()}`);
  const $ = (id) => window.document.getElementById(id);
  return { dom, window, $, nav };
}

test("/pulse-plotter/ loads cleanly without navigator.serial and renders offline dropzone", async () => {
  const { dom, $ } = await openPlotterPage();
  try {
    assert.equal($("plotter-dropzone").hidden, false);
    assert.equal($("plotter-workspace").hidden, true);
    assert.equal($("plotter-error").textContent, "");
  } finally {
    dom.window.close();
  }
});

test("/pulse-plotter/ loads a local .sub file via file picker, auto-detects OOK/PWM, and slices bits", async () => {
  const { dom, window, $, nav } = await openPlotterPage();
  try {
    const fileInput = $("plotter-file-input");
    const fakeFile = makeFakeFile("garage.sub", SAMPLE_SUB);
    Object.defineProperty(fileInput, "files", { value: [fakeFile], configurable: true });
    fileInput.dispatchEvent(new window.Event("change"));
    await new Promise((r) => setTimeout(r, 20));

    assert.equal(fileInput.value, "");
    assert.equal($("plotter-workspace").hidden, false);
    assert.equal($("plotter-file-name").textContent, "garage.sub");
    assert.equal($("plotter-file-source").textContent, "Local file");
    assert.match($("waveform-meta").textContent, /RAW · 433\.92 MHz · OOK 650 · 16 pulses/);
    assert.equal($("slicer-form").hasAttribute("novalidate"), false);
    assert.equal($("slicer-form").checkValidity(), true);
    assert.equal($("slicer-modulation").value, "OOK/PWM");
    assert.equal($("slicer-binary").querySelector("code").textContent, "01011001");
    assert.equal($("slicer-hex").querySelector("code").textContent, "59");
    assert.equal($("stat-bits").textContent, "8");
    assert.equal($("stat-packets").textContent, "1");

    // Copy binary works and announces status
    $("copy-binary-btn").click();
    await new Promise((r) => setTimeout(r, 10));
    assert.equal(nav.clipboard.lastWritten, "01011001");
    assert.equal($("copy-binary-status").textContent, "Copied");

    // Editing timing thresholds and submitting Slice via native form validation updates output
    $("slicer-modulation").value = "PPM";
    $("slicer-short").value = "350";
    $("slicer-long").value = "1050";
    assert.equal($("slicer-form").checkValidity(), true);
    $("slicer-run").click();
    assert.equal($("slicer-binary").querySelector("code").textContent, "10100110");
    assert.equal($("slicer-hex").querySelector("code").textContent, "A6");
    assert.equal($("slicer-detected-badge").textContent, "Manual: PPM");
  } finally {
    dom.window.close();
  }
});

test("/pulse-plotter/ supports drag-and-drop and multi-signal .ir switching", async () => {
  const { dom, window, $ } = await openPlotterPage();
  try {
    const dropEvent = new window.Event("drop", { bubbles: true, cancelable: true });
    dropEvent.dataTransfer = { files: [makeFakeFile("tv.ir", SAMPLE_IR)] };
    $("plotter-dropzone").dispatchEvent(dropEvent);
    await new Promise((r) => setTimeout(r, 20));

    assert.equal($("plotter-workspace").hidden, false);
    assert.equal($("waveform-signal-select").hidden, false);
    assert.equal($("waveform-signal-select").options.length, 2);
    assert.equal($("slicer-form").checkValidity(), true);
    assert.equal($("slicer-modulation").value, "PPM");
    assert.equal($("slicer-binary").querySelector("code").textContent, "01011001");
    assert.equal($("slicer-hex").querySelector("code").textContent, "59");

    // Switch to second IR signal (Vol_Up)
    $("waveform-signal-select").value = "1";
    $("waveform-signal-select").dispatchEvent(new window.Event("change"));
    assert.equal($("slicer-form").checkValidity(), true);
    assert.match($("waveform-meta").textContent, /Vol_Up · IR RAW · 36 kHz/);
    assert.equal($("slicer-modulation").value, "OOK/PWM");
    assert.equal($("slicer-binary").querySelector("code").textContent, "10110010");
    assert.equal($("slicer-hex").querySelector("code").textContent, "B2");
  } finally {
    dom.window.close();
  }
});

test("/pulse-plotter/ enforces extension, size limit, and NUL-byte binary guards", async () => {
  const { dom, window, $ } = await openPlotterPage();
  try {
    const triggerDrop = async (file) => {
      const ev = new window.Event("drop", { bubbles: true, cancelable: true });
      ev.dataTransfer = { files: [file] };
      $("plotter-dropzone").dispatchEvent(ev);
      await new Promise((r) => setTimeout(r, 20));
    };

    // Unsupported extension
    await triggerDrop(makeFakeFile("firmware.fap", "hello"));
    assert.match($("plotter-error").textContent, /Unsupported file/);

    // Binary file (NUL byte)
    await triggerDrop(makeFakeFile("binary.ask.raw", new Uint8Array([0x01, 0x00, 0x02])));
    assert.match($("plotter-error").textContent, /binary file detected/i);

    // Oversized file
    const oversized = {
      name: "huge.sub",
      size: MAX_PLOTTER_BYTES + 1,
      async arrayBuffer() {
        return new ArrayBuffer(0);
      },
    };
    await triggerDrop(oversized);
    assert.match($("plotter-error").textContent, /exceeds the/i);
  } finally {
    dom.window.close();
  }
});

test("/pulse-plotter/ consumes and removes sessionStorage handoff payload on load", async () => {
  const { dom, window, $ } = await openPlotterPage({
    handoff: {
      filename: "door.sub",
      path: "/ext/subghz/door.sub",
      text: SAMPLE_SUB,
      source: "files",
    },
  });
  try {
    assert.equal(window.sessionStorage.getItem(PLOTTER_HANDOFF_KEY), null);
    assert.equal($("plotter-workspace").hidden, false);
    assert.equal($("plotter-file-name").textContent, "/ext/subghz/door.sub");
    assert.equal($("plotter-file-source").textContent, "From File Manager");
    assert.equal($("slicer-binary").querySelector("code").textContent, "01011001");
    assert.equal($("slicer-hex").querySelector("code").textContent, "59");
  } finally {
    dom.window.close();
  }
});

test("/pulse-plotter/ waveform markup matches /files/ accessibility parity", async () => {
  const { dom, $ } = await openPlotterPage();
  try {
    const stage = $("waveform-stage");
    const canvas = $("waveform-canvas");
    const tooltip = $("waveform-tooltip");
    const status = $("waveform-status");
    const shortcuts = $("plotter-shortcuts");
    const panLeft = $("waveform-pan-left");
    const panRight = $("waveform-pan-right");

    assert.ok(stage && canvas && tooltip && status && shortcuts && panLeft && panRight);
    assert.equal(
      stage.contains(tooltip),
      false,
      "#waveform-tooltip must sit outside #waveform-stage",
    );
    assert.equal(
      stage.nextElementSibling,
      tooltip,
      "#waveform-tooltip should immediately follow #waveform-stage",
    );
    assert.equal(
      tooltip.getAttribute("role"),
      null,
      "#waveform-tooltip must not duplicate role=status",
    );
    assert.equal(
      tooltip.getAttribute("aria-live"),
      null,
      "#waveform-tooltip must not duplicate aria-live",
    );

    assert.equal(canvas.getAttribute("role"), "group");
    assert.equal(canvas.getAttribute("aria-roledescription"), "interactive waveform viewer");
    assert.equal(canvas.getAttribute("aria-describedby"), "plotter-shortcuts");

    assert.equal(status.classList.contains("sr-only"), true);
    assert.equal(status.getAttribute("role"), "status");
    assert.equal(status.getAttribute("aria-live"), "polite");
    assert.equal(status.getAttribute("aria-atomic"), "true");

    for (const token of [
      "+",
      "-",
      "←",
      "→",
      "[",
      "]",
      "PageUp",
      "PageDown",
      "Home",
      "End",
      "0",
      "Escape",
    ]) {
      assert.ok(
        shortcuts.textContent.includes(token),
        `#plotter-shortcuts should document "${token}"`,
      );
    }
  } finally {
    dom.window.close();
  }
});

test("/pulse-plotter/ exposes #slicer-summary with group role and Timing summary label", async () => {
  const { dom, $ } = await openPlotterPage();
  try {
    const summary = $("slicer-summary");
    assert.ok(summary, "#slicer-summary should exist");
    assert.equal(summary.getAttribute("role"), "group");
    assert.equal(summary.getAttribute("aria-label"), "Timing summary");
  } finally {
    dom.window.close();
  }
});

test("/pulse-plotter/ wires pan buttons, keyboard pulse stepping, and live announcements", async () => {
  const { dom, window, $ } = await openPlotterPage({
    handoff: {
      filename: "garage.sub",
      text: SAMPLE_SUB,
      source: "files",
    },
  });
  try {
    const panLeft = $("waveform-pan-left");
    const panRight = $("waveform-pan-right");
    const zoomIn = $("waveform-zoom-in");
    const canvas = $("waveform-canvas");
    const tooltip = $("waveform-tooltip");
    const status = $("waveform-status");

    // At 1x zoom, pan buttons are disabled
    assert.equal(panLeft.disabled, true);
    assert.equal(panRight.disabled, true);

    // Zooming in enables panning and announces zoom level
    zoomIn.click();
    assert.equal(status.textContent, "Zoom 2x");
    assert.equal(panLeft.disabled, false);
    assert.equal(panRight.disabled, false);

    // Clicking Pan right pans the waveform and announces pan position
    panRight.click();
    assert.match(status.textContent, /^Panned to \d+%$/);

    // Clicking Pan left pans back
    panLeft.click();
    assert.match(status.textContent, /^Panned to \d+%$/);

    // Stepping with ] updates external tooltip and announces pulse
    canvas.dispatchEvent(new window.KeyboardEvent("keydown", { key: "]", cancelable: true }));
    assert.equal(tooltip.hidden, false);
    assert.match($("waveform-tooltip-text").textContent, /^Pulse 1 of 16 · High \+350 µs$/);
    assert.match(status.textContent, /^Pulse 1 of 16, high, \+350 µs$/);

    // Debounced announcePolite delivers announcement to shared polite live region
    await new Promise((r) => setTimeout(r, 150));
    const politeRegion = window.document.getElementById("a11y-announce-polite");
    assert.ok(politeRegion, "Shared polite live region should be mounted");
    assert.match(politeRegion.textContent, /^Pulse 1 of 16, high, \+350 µs$/);
  } finally {
    dom.window.close();
  }
});

test("/pulse-plotter/ announces manual re-slice results even when modulation does not change", async () => {
  const { dom, window, $ } = await openPlotterPage({
    handoff: {
      filename: "garage.sub",
      text: SAMPLE_SUB,
      source: "files",
    },
  });
  try {
    // Initial auto-detect is OOK/PWM (1 packet, 8 bits); submit without changing modulation
    assert.equal($("slicer-form").checkValidity(), true);
    $("slicer-form").requestSubmit();
    const politeRegion = window.document.getElementById("a11y-announce-polite");
    assert.ok(politeRegion, "Shared polite live region should be mounted");
    await new Promise((r) => setTimeout(r, 70));
    assert.equal(politeRegion.textContent, "Sliced with OOK/PWM: 1 packet, 8 decoded bits.");

    // Submitting a second time with the exact same modulation and counts still re-announces
    // via force:true (clears synchronously and restores on microtask)
    $("slicer-form").requestSubmit();
    assert.equal(politeRegion.textContent, "");
    await Promise.resolve();
    assert.equal(politeRegion.textContent, "Sliced with OOK/PWM: 1 packet, 8 decoded bits.");
  } finally {
    dom.window.close();
  }
});

test("/pulse-plotter/ dropzone avoids nested interactive semantics and preserves focus on load and clear", async () => {
  const { dom, window, $ } = await openPlotterPage();
  try {
    const dropzone = $("plotter-dropzone");
    const pickBtn = $("plotter-pick-btn");
    const replaceBtn = $("plotter-replace-btn");
    const clearBtn = $("plotter-clear-btn");
    const fileInput = $("plotter-file-input");

    // #plotter-dropzone must not act as a nested button around #plotter-pick-btn
    assert.equal(dropzone.getAttribute("role"), null);
    assert.equal(dropzone.getAttribute("tabindex"), null);
    assert.equal(dropzone.getAttribute("aria-label"), null);
    assert.equal(pickBtn.tagName, "BUTTON");

    // Pointer click anywhere on #plotter-dropzone still triggers the file input
    let fileInputClicks = 0;
    fileInput.addEventListener("click", () => {
      fileInputClicks += 1;
    });
    dropzone.click();
    assert.equal(fileInputClicks, 1);

    // Loading a capture while #plotter-pick-btn is focused moves focus to #plotter-replace-btn
    pickBtn.focus();
    assert.equal(window.document.activeElement, pickBtn);

    const fakeFile = makeFakeFile("garage.sub", SAMPLE_SUB);
    Object.defineProperty(fileInput, "files", { value: [fakeFile], configurable: true });
    fileInput.dispatchEvent(new window.Event("change"));
    await new Promise((r) => setTimeout(r, 20));

    assert.equal(dropzone.hidden, true);
    assert.equal($("plotter-file-bar").hidden, false);
    assert.equal(window.document.activeElement, replaceBtn);

    // Clearing the capture while #plotter-clear-btn is focused moves focus to #plotter-pick-btn
    clearBtn.focus();
    assert.equal(window.document.activeElement, clearBtn);
    clearBtn.click();

    assert.equal(dropzone.hidden, false);
    assert.equal($("plotter-file-bar").hidden, true);
    assert.equal(window.document.activeElement, pickBtn);

    // Drag-and-drop load with focus outside #plotter-dropzone does not steal focus
    const outsideLink = window.document.querySelector("header a");
    outsideLink.focus();
    assert.equal(window.document.activeElement, outsideLink);

    const dropEvent = new window.Event("drop", { bubbles: true, cancelable: true });
    dropEvent.dataTransfer = { files: [makeFakeFile("garage.sub", SAMPLE_SUB)] };
    dropzone.dispatchEvent(dropEvent);
    await new Promise((r) => setTimeout(r, 20));

    assert.equal(dropzone.hidden, true);
    assert.equal(window.document.activeElement, outsideLink);
  } finally {
    dom.window.close();
  }
});

test("/pulse-plotter/ reports Copy failed without textarea when clipboard is missing or rejects", async () => {
  for (const clipboard of [
    null,
    {
      async writeText() {
        throw new Error("clipboard denied");
      },
    },
  ]) {
    const { dom, window, $ } = await openPlotterPage({ clipboard });
    try {
      const fileInput = $("plotter-file-input");
      const fakeFile = makeFakeFile("garage.sub", SAMPLE_SUB);
      Object.defineProperty(fileInput, "files", { value: [fakeFile], configurable: true });
      fileInput.dispatchEvent(new window.Event("change"));
      await new Promise((r) => setTimeout(r, 20));

      $("copy-binary-btn").click();
      await new Promise((r) => setTimeout(r, 10));
      assert.equal($("copy-binary-status").textContent, "Copy failed");
      assert.equal(window.document.querySelectorAll("textarea").length, 0);

      $("copy-hex-btn").click();
      await new Promise((r) => setTimeout(r, 10));
      assert.equal($("copy-hex-status").textContent, "Copy failed");
      assert.equal(window.document.querySelectorAll("textarea").length, 0);
    } finally {
      dom.window.close();
    }
  }
});

test("/pulse-plotter/ passes native HTML5 validation for all canonical fixtures and arbitrary integer timings", async () => {
  const SAMPLE_OOK_MULTI = [
    "Filetype: Flipper SubGhz RAW File",
    "Version: 1",
    "Frequency: 433920000",
    "Preset: FuriHalSubGhzPresetOok650Async",
    "Protocol: RAW",
    "RAW_Data: 350 -1050 1050 -350 350 -1050 1050 -350 -11000 1050 -350 350 -1050 1050 -350 350 -1050",
  ].join("\n");

  const SAMPLE_MANCHESTER = [
    "Filetype: Flipper SubGhz RAW File",
    "Version: 1",
    "Frequency: 433920000",
    "Preset: FuriHalSubGhzPresetOok650Async",
    "Protocol: RAW",
    "RAW_Data: -500 1000 -1000 500 -500 500 -1000 1000 -500 500 -500 1000 -1000 500 -500 500",
  ].join("\n");

  const SAMPLE_DIFF_MANCHESTER = [
    "Filetype: Flipper SubGhz RAW File",
    "Version: 1",
    "Frequency: 433920000",
    "Preset: FuriHalSubGhzPresetOok650Async",
    "Protocol: RAW",
    "RAW_Data: 400 -400 800 -400 400 -400 400 -800 800 -400 400 -800",
  ].join("\n");

  const fixtures = [
    { filename: "ook-multi.sub", text: SAMPLE_OOK_MULTI },
    { filename: "nec.ir", text: SAMPLE_IR },
    { filename: "manchester.sub", text: SAMPLE_MANCHESTER },
    { filename: "diff-manchester.sub", text: SAMPLE_DIFF_MANCHESTER },
  ];

  for (const fixture of fixtures) {
    const { dom, $ } = await openPlotterPage({
      handoff: { filename: fixture.filename, text: fixture.text, source: "files" },
    });
    try {
      const form = $("slicer-form");
      assert.equal(form.hasAttribute("novalidate"), false);
      assert.equal(
        form.checkValidity(),
        true,
        `${fixture.filename} should pass #slicer-form checkValidity() after auto-detect`,
      );
      form.requestSubmit();
      assert.match($("slicer-detected-badge").textContent, /^Manual: /);
    } finally {
      dom.window.close();
    }
  }

  // Round multiples of 10 and arbitrary positive integer timings submit cleanly
  const { dom, $ } = await openPlotterPage({
    handoff: { filename: "garage.sub", text: SAMPLE_SUB, source: "files" },
  });
  try {
    const form = $("slicer-form");
    const timingCases = [
      { modulation: "OOK/PWM", shortUs: "350", longUs: "1050", syncUs: "0", gapUs: "0" },
      { modulation: "PPM", shortUs: "560", longUs: "1690", syncUs: "7650", gapUs: "8800" },
      { modulation: "PPM", shortUs: "353", longUs: "1047", syncUs: "7651", gapUs: "8803" },
    ];
    for (const tc of timingCases) {
      $("slicer-modulation").value = tc.modulation;
      $("slicer-short").value = tc.shortUs;
      $("slicer-long").value = tc.longUs;
      $("slicer-sync").value = tc.syncUs;
      $("slicer-gap").value = tc.gapUs;
      assert.equal(
        form.checkValidity(),
        true,
        `timings ${JSON.stringify(tc)} should pass checkValidity()`,
      );
      $("slicer-run").click();
      assert.equal($("slicer-detected-badge").textContent, `Manual: ${tc.modulation}`);
    }
    assert.equal($("slicer-binary").querySelector("code").textContent, "10100110");
    assert.equal($("slicer-hex").querySelector("code").textContent, "A6");
  } finally {
    dom.window.close();
  }
});

test("/pulse-plotter/ blocks #slicer-form submission for zero, negative, or empty timings", async () => {
  const { dom, $ } = await openPlotterPage({
    handoff: { filename: "garage.sub", text: SAMPLE_SUB, source: "files" },
  });
  try {
    const form = $("slicer-form");
    let submitCount = 0;
    form.addEventListener("submit", () => {
      submitCount += 1;
    });

    const invalidCases = [
      { shortUs: "0", longUs: "1050", syncUs: "0", gapUs: "0", label: "zero shortUs" },
      { shortUs: "-10", longUs: "1050", syncUs: "0", gapUs: "0", label: "negative shortUs" },
      { shortUs: "", longUs: "1050", syncUs: "0", gapUs: "0", label: "blank shortUs" },
      { shortUs: "350", longUs: "0", syncUs: "0", gapUs: "0", label: "zero longUs" },
      { shortUs: "350", longUs: "", syncUs: "0", gapUs: "0", label: "blank longUs" },
      { shortUs: "350", longUs: "1050", syncUs: "-1", gapUs: "0", label: "negative syncUs" },
      { shortUs: "350", longUs: "1050", syncUs: "0", gapUs: "-5", label: "negative gapUs" },
    ];

    for (const ic of invalidCases) {
      $("slicer-short").value = ic.shortUs;
      $("slicer-long").value = ic.longUs;
      $("slicer-sync").value = ic.syncUs;
      $("slicer-gap").value = ic.gapUs;
      assert.equal(form.checkValidity(), false, `${ic.label} must fail checkValidity()`);
      $("slicer-run").click();
      form.requestSubmit();
      assert.equal(submitCount, 0, `${ic.label} must block form submission`);
      assert.equal($("slicer-detected-badge").textContent, "Auto-detected: OOK/PWM");
    }

    // Restoring valid timings allows submission again
    $("slicer-short").value = "350";
    $("slicer-long").value = "1050";
    $("slicer-sync").value = "0";
    $("slicer-gap").value = "0";
    assert.equal(form.checkValidity(), true);
    $("slicer-run").click();
    assert.equal(submitCount, 1);
    assert.equal($("slicer-detected-badge").textContent, "Manual: OOK/PWM");
  } finally {
    dom.window.close();
  }
});

test("/pulse-plotter/ resets #plotter-file-input so re-selecting the same filename reloads updated contents", async () => {
  const { dom, window, $ } = await openPlotterPage();
  try {
    const fileInput = $("plotter-file-input");

    // Track whether the change handler explicitly clears fileInput.value
    const valueSetterCalls = [];
    const origDesc = Object.getOwnPropertyDescriptor(window.HTMLInputElement.prototype, "value");
    Object.defineProperty(fileInput, "value", {
      configurable: true,
      get() {
        return origDesc.get.call(this);
      },
      set(v) {
        valueSetterCalls.push(v);
        origDesc.set.call(this, v);
      },
    });

    const firstFile = makeFakeFile("garage.sub", SAMPLE_SUB);
    Object.defineProperty(fileInput, "files", { value: [firstFile], configurable: true });
    fileInput.dispatchEvent(new window.Event("change"));
    await new Promise((r) => setTimeout(r, 20));

    assert.deepEqual(valueSetterCalls, [""]);
    assert.equal(fileInput.value, "");
    assert.equal($("plotter-file-name").textContent, "garage.sub");
    assert.equal($("slicer-binary").querySelector("code").textContent, "01011001");
    assert.equal($("slicer-hex").querySelector("code").textContent, "59");

    // Simulate editing the same file on disk and re-selecting "garage.sub"
    const updatedSub = [
      "Filetype: Flipper SubGhz RAW File",
      "Version: 1",
      "Frequency: 433920000",
      "Preset: FuriHalSubGhzPresetOok650Async",
      "Protocol: RAW",
      "RAW_Data: 1050 -350 350 -1050 1050 -350 350 -1050 350 -1050 1050 -350 1050 -350 350 -1050",
    ].join("\n");
    const secondFile = makeFakeFile("garage.sub", updatedSub);
    Object.defineProperty(fileInput, "files", { value: [secondFile], configurable: true });
    fileInput.dispatchEvent(new window.Event("change"));
    await new Promise((r) => setTimeout(r, 20));

    assert.deepEqual(valueSetterCalls, ["", ""]);
    assert.equal(fileInput.value, "");
    assert.equal($("plotter-file-name").textContent, "garage.sub");
    assert.equal($("slicer-binary").querySelector("code").textContent, "10100110");
    assert.equal($("slicer-hex").querySelector("code").textContent, "A6");
  } finally {
    dom.window.close();
  }
});

test("/pulse-plotter/ renders once per file load and signal switch and updates overlay on toggle", async () => {
  const { dom, window, $ } = await openPlotterPage();
  try {
    const counts = { mainRenders: 0, drawImage: 0, baseFillText: 0, mainFillText: 0 };
    const makeCtx = (isBase) => ({
      strokeStyle: "",
      fillStyle: "",
      lineWidth: 1,
      lineJoin: "miter",
      font: "",
      textAlign: "",
      textBaseline: "",
      setTransform() {},
      clearRect() {
        if (!isBase) counts.mainRenders++;
      },
      beginPath() {},
      moveTo() {},
      lineTo() {},
      stroke() {},
      setLineDash() {},
      fillRect() {},
      fillText() {
        if (isBase) counts.baseFillText++;
        else counts.mainFillText++;
      },
      ...(isBase
        ? {}
        : {
            drawImage() {
              counts.drawImage++;
            },
          }),
    });

    const mainCanvas = $("waveform-canvas");
    const mainCtx = makeCtx(false);
    mainCanvas.getContext = (kind) => (kind === "2d" ? mainCtx : null);
    mainCanvas.getBoundingClientRect = () => ({ left: 0, top: 0, width: 600, height: 108 });

    const origCreateElement = window.document.createElement.bind(window.document);
    window.document.createElement = (tag, ...args) => {
      const el = origCreateElement(tag, ...args);
      if (String(tag).toLowerCase() === "canvas") {
        const baseCtx = makeCtx(true);
        el.getContext = (kind) => (kind === "2d" ? baseCtx : null);
      }
      return el;
    };

    const resetCounts = () => {
      counts.mainRenders = 0;
      counts.drawImage = 0;
      counts.baseFillText = 0;
      counts.mainFillText = 0;
    };

    // Loading a .sub file should execute exactly 1 synchronous render with overlay cached in baseCanvas
    const fileInput = $("plotter-file-input");
    Object.defineProperty(fileInput, "files", {
      value: [makeFakeFile("garage.sub", SAMPLE_SUB)],
      configurable: true,
    });
    fileInput.dispatchEvent(new window.Event("change"));
    await new Promise((r) => setTimeout(r, 20));

    assert.equal(counts.mainRenders, 1, "initial .sub load should render exactly once");
    assert.equal(counts.drawImage, 1);
    assert.ok(counts.baseFillText > 0, "slice overlay bit labels should render into baseCanvas");
    assert.equal(counts.mainFillText, 0, "slice overlay bit labels should not draw on main canvas");

    // Toggling overlay off and back on renders once each time
    resetCounts();
    const toggle = $("plotter-overlay-toggle");
    toggle.checked = false;
    toggle.dispatchEvent(new window.Event("change"));
    assert.equal(counts.mainRenders, 1);
    assert.equal(counts.baseFillText, 0);

    resetCounts();
    toggle.checked = true;
    toggle.dispatchEvent(new window.Event("change"));
    assert.equal(counts.mainRenders, 1);
    assert.ok(counts.baseFillText > 0);

    // Loading a multi-signal .ir file renders once, and switching signals renders once
    resetCounts();
    const dropEvent = new window.Event("drop", { bubbles: true, cancelable: true });
    dropEvent.dataTransfer = { files: [makeFakeFile("tv.ir", SAMPLE_IR)] };
    $("plotter-dropzone").dispatchEvent(dropEvent);
    await new Promise((r) => setTimeout(r, 20));
    assert.equal(counts.mainRenders, 1, "multi-signal .ir load should render exactly once");

    resetCounts();
    $("waveform-signal-select").value = "1";
    $("waveform-signal-select").dispatchEvent(new window.Event("change"));
    assert.equal(counts.mainRenders, 1, "switching IR signal should render exactly once");
  } finally {
    dom.window.close();
  }
});

test("/pulse-plotter/ exposes all 8 modulations, adapts field labels/hints, and slices PCM, NRZI, CMI, and PIWM", async () => {
  const PCM_SUB = [
    "Filetype: Flipper SubGhz RAW File",
    "Version: 1",
    "Frequency: 433920000",
    "Preset: FuriHalSubGhzPresetOok650Async",
    "Protocol: RAW",
    // PCM for 1100101110001100 (CB 8C) at T = 500 us
    "RAW_Data: 1000 -1000 500 -500 1500 -1500 1000 -1000",
  ].join("\n");

  const PIWM_SUB = [
    "Filetype: Flipper SubGhz RAW File",
    "Version: 1",
    "Frequency: 433920000",
    "Preset: FuriHalSubGhzPresetOok650Async",
    "Protocol: RAW",
    // PIWM for 0110100111000101 (69 C5) at 400/1100 us
    "RAW_Data: 400 -1100 1100 -400 1100 -400 400 -1100 1100 -1100 400 -400 400 -1100 400 -1100",
  ].join("\n");

  const CMI_SUB = [
    "Filetype: Flipper SubGhz RAW File",
    "Version: 1",
    "Frequency: 433920000",
    "Preset: FuriHalSubGhzPresetOok650Async",
    "Protocol: RAW",
    // CMI for 10110010 (B2) at T = 500 us
    "RAW_Data: 1000 -500 500 -1000 1000 -500 500 -500 500 -1500 500",
  ].join("\n");

  const NRZI_SUB = [
    "Filetype: Flipper SubGhz RAW File",
    "Version: 1",
    "Frequency: 433920000",
    "Preset: FuriHalSubGhzPresetOok650Async",
    "Protocol: RAW",
    // NRZI for 1111011100111011 (F7 3B) at T = 500 us
    "RAW_Data: 500 -500 500 -1000 500 -500 1500 -500 500 -1000 500 -500",
  ].join("\n");

  const { dom, window, $, nav } = await openPlotterPage({
    handoff: {
      filename: "pcm.sub",
      text: PCM_SUB,
      source: "files",
    },
  });

  try {
    const modSelect = $("slicer-modulation");
    const optionValues = Array.from(modSelect.options).map((o) => o.value);
    assert.deepEqual(optionValues, [
      "OOK/PWM",
      "PPM",
      "Manchester",
      "Differential Manchester",
      "PCM",
      "NRZI",
      "CMI",
      "PIWM",
    ]);

    // Auto-detected PCM capture updates labels, hint, and outputs
    assert.equal(modSelect.value, "PCM");
    assert.equal($("slicer-detected-badge").textContent, "Auto-detected: PCM");
    assert.equal($("slicer-short-label").textContent, "Bit period T (µs)");
    assert.equal($("slicer-long-label").textContent, "2T reference (µs)");
    assert.equal($("slicer-long").required, false);
    assert.match($("slicer-modulation-hint").textContent, /Clocked NRZ/i);
    assert.equal($("slicer-binary").querySelector("code").textContent, "1100101110001100");
    assert.equal($("slicer-hex").querySelector("code").textContent, "CB 8C");

    // Copy hex works for PCM output
    $("copy-hex-btn").click();
    await new Promise((r) => setTimeout(r, 10));
    assert.equal(nav.clipboard.lastWritten, "CB 8C");
    assert.equal($("copy-hex-status").textContent, "Copied");

    // Switching modulation dropdown adapts labels immediately
    modSelect.value = "PIWM";
    modSelect.dispatchEvent(new window.Event("change"));
    assert.equal($("slicer-short-label").textContent, "Short (µs)");
    assert.equal($("slicer-long-label").textContent, "Long (µs)");
    assert.equal($("slicer-long").required, true);
    assert.match($("slicer-modulation-hint").textContent, /Pulse interval/i);

    modSelect.value = "CMI";
    modSelect.dispatchEvent(new window.Event("change"));
    assert.equal($("slicer-short-label").textContent, "Half-bit T (µs)");
    assert.equal($("slicer-long-label").textContent, "Full-bit 2T (µs)");
    assert.match($("slicer-modulation-hint").textContent, /Coded Mark Inversion/i);

    modSelect.value = "NRZI";
    modSelect.dispatchEvent(new window.Event("change"));
    assert.equal($("slicer-short-label").textContent, "Bit period T (µs)");
    assert.match($("slicer-modulation-hint").textContent, /non-return-to-zero inverted/i);

    const loadViaDrop = async (name, text) => {
      const ev = new window.Event("drop", { bubbles: true, cancelable: true });
      ev.dataTransfer = { files: [makeFakeFile(name, text)] };
      $("plotter-dropzone").dispatchEvent(ev);
      await new Promise((r) => setTimeout(r, 20));
    };

    // Load PIWM capture -> auto-detects PIWM and decodes
    await loadViaDrop("piwm.sub", PIWM_SUB);
    assert.equal(modSelect.value, "PIWM");
    assert.equal($("slicer-binary").querySelector("code").textContent, "0110100111000101");
    assert.equal($("slicer-hex").querySelector("code").textContent, "69 C5");

    // Load CMI capture -> auto-detects CMI and decodes
    await loadViaDrop("cmi.sub", CMI_SUB);
    assert.equal(modSelect.value, "CMI");
    assert.equal($("slicer-binary").querySelector("code").textContent, "10110010");
    assert.equal($("slicer-hex").querySelector("code").textContent, "B2");

    // Load NRZI capture -> auto-detects NRZI, manual re-slice announces bit count
    await loadViaDrop("nrzi.sub", NRZI_SUB);
    assert.equal(modSelect.value, "NRZI");
    assert.equal($("slicer-binary").querySelector("code").textContent, "1111011100111011");
    assert.equal($("slicer-hex").querySelector("code").textContent, "F7 3B");

    $("slicer-form").dispatchEvent(new window.Event("submit", { cancelable: true }));
    const politeRegion = window.document.getElementById("a11y-announce-polite");
    assert.ok(politeRegion);
    await new Promise((r) => setTimeout(r, 70));
    assert.equal(politeRegion.textContent, "Sliced with NRZI: 1 packet, 16 decoded bits.");
  } finally {
    dom.window.close();
  }
});

test("/pulse-plotter/ defers Timing Diagnostics & RfRaw until opened, updates when open, caches per signal, and clears cleanly", async () => {
  const { dom, window, $, nav } = await openPlotterPage();
  const origFloat64From = Float64Array.from;
  let float64FromCalls = 0;
  Float64Array.from = (...args) => {
    float64FromCalls += 1;
    return origFloat64From.apply(Float64Array, args);
  };

  const setDiagnosticsOpen = async (panel, open) => {
    panel.open = open;
    await new Promise((r) => setTimeout(r, 0));
  };

  const assertDiagnosticsEmpty = () => {
    assert.equal($("diagnostics-dc-bias-badge").textContent, "");
    assert.equal($("diagnostics-summary-meta").textContent, "");
    assert.equal($("diagnostics-dc-bias").textContent, "—");
    assert.equal($("diagnostics-modulation-summary").textContent, "—");
    assert.equal($("diagnostics-histogram-body").children.length, 0);
    assert.equal($("diagnostics-rfraw-aab1").querySelector("code").textContent, "—");
    assert.equal($("diagnostics-rfraw-aab0").querySelector("code").textContent, "—");
    assert.equal($("copy-rfraw-aab1-btn").disabled, true);
    assert.equal($("copy-rfraw-aab0-btn").disabled, true);
  };

  try {
    const diagPanel = $("diagnostics-panel");
    const diagToggle = $("diagnostics-toggle");
    const tableHeaders = Array.from(
      $("diagnostics-histogram-table").querySelectorAll("thead th"),
    ).map((th) => ({ text: th.textContent.trim(), scope: th.getAttribute("scope") }));

    // Collapsible native <details>/<summary> starts closed with semantic column headers
    assert.equal(diagPanel.tagName, "DETAILS");
    assert.equal(diagToggle.tagName, "SUMMARY");
    assert.equal(diagPanel.open, false);
    assert.deepEqual(tableHeaders, [
      { text: "Category", scope: "col" },
      { text: "Count", scope: "col" },
      { text: "Mean (µs)", scope: "col" },
      { text: "Std dev (µs)", scope: "col" },
      { text: "Min (µs)", scope: "col" },
      { text: "Max (µs)", scope: "col" },
    ]);

    // Opening diagnostics before loading a capture is a safe no-op
    float64FromCalls = 0;
    await setDiagnosticsOpen(diagPanel, true);
    assert.equal(float64FromCalls, 0);
    assertDiagnosticsEmpty();
    await setDiagnosticsOpen(diagPanel, false);

    // Load .sub capture while panel is closed -> diagnostics remain empty (not computed eagerly)
    const fileInput = $("plotter-file-input");
    Object.defineProperty(fileInput, "files", {
      value: [makeFakeFile("garage.sub", SAMPLE_SUB)],
      configurable: true,
    });
    fileInput.dispatchEvent(new window.Event("change"));
    await new Promise((r) => setTimeout(r, 20));
    assertDiagnosticsEmpty();

    // Open diagnostics panel -> computes once (4 clusterTimingBins sorts, reusing detected settings)
    float64FromCalls = 0;
    await setDiagnosticsOpen(diagPanel, true);
    assert.equal(float64FromCalls, 4);

    // DC bias badge, modulation breakdown, histogram rows, and RfRaw payloads populate
    assert.equal($("diagnostics-dc-bias-badge").textContent, "DC bias 0.0% (balanced)");
    assert.equal($("diagnostics-dc-bias").textContent, "0.0% (balanced)");
    assert.match($("diagnostics-modulation-summary").textContent, /OOK\/PWM/);
    assert.ok($("diagnostics-modulation-notes").children.length >= 2);

    const subRows = Array.from($("diagnostics-histogram-body").querySelectorAll("tr")).map((tr) =>
      Array.from(tr.querySelectorAll("td")).map((td) => td.textContent),
    );
    assert.ok(subRows.some((r) => r[0] === "Pulses (marks)" && r[2] === "350"));
    assert.ok(subRows.some((r) => r[0] === "Gaps (spaces)" && r[2] === "1050"));
    assert.ok(subRows.some((r) => r[0] === "Periods" && r[2] === "1400"));
    assert.ok(subRows.some((r) => r[0] === "All timings" && r[2] === "350"));

    const expectedAab1 = "AA B1 02 015E 041A 8190819090818190 55";
    const expectedAab0 = "AA B0 0E 02 01 015E 041A 8190819090818190 55";
    assert.equal($("diagnostics-rfraw-aab1").querySelector("code").textContent, expectedAab1);
    assert.equal($("diagnostics-rfraw-aab0").querySelector("code").textContent, expectedAab0);
    assert.equal($("copy-rfraw-aab1-btn").disabled, false);
    assert.equal($("copy-rfraw-aab0-btn").disabled, false);
    assert.equal($("diagnostics-rfraw-note").hidden, true);

    // Copy AAB1 and Copy AAB0 write exact strings to clipboard and update live status
    $("copy-rfraw-aab1-btn").click();
    await new Promise((r) => setTimeout(r, 10));
    assert.equal(nav.clipboard.lastWritten, expectedAab1);
    assert.equal($("copy-rfraw-aab1-status").textContent, "Copied");

    $("copy-rfraw-aab0-btn").click();
    await new Promise((r) => setTimeout(r, 10));
    assert.equal(nav.clipboard.lastWritten, expectedAab0);
    assert.equal($("copy-rfraw-aab0-status").textContent, "Copied");

    // Closing and re-opening on the same signal reuses the cached analysis (0 sorts)
    await setDiagnosticsOpen(diagPanel, false);
    float64FromCalls = 0;
    await setDiagnosticsOpen(diagPanel, true);
    assert.equal(float64FromCalls, 0);
    assert.equal($("diagnostics-rfraw-aab1").querySelector("code").textContent, expectedAab1);

    // Close panel, then load multi-signal .ir capture -> stale .sub diagnostics clear while closed
    await setDiagnosticsOpen(diagPanel, false);
    const dropEvent = new window.Event("drop", { bubbles: true, cancelable: true });
    dropEvent.dataTransfer = { files: [makeFakeFile("tv.ir", SAMPLE_IR)] };
    $("plotter-dropzone").dispatchEvent(dropEvent);
    await new Promise((r) => setTimeout(r, 20));
    assertDiagnosticsEmpty();

    // Open panel -> computes Power signal diagnostics
    float64FromCalls = 0;
    await setDiagnosticsOpen(diagPanel, true);
    assert.equal(float64FromCalls, 4);
    assert.match($("diagnostics-modulation-summary").textContent, /PPM/);
    const irPowerAab1 = $("diagnostics-rfraw-aab1").querySelector("code").textContent;
    assert.match(irPowerAab1, /^AA B1 04 0230 069A 1194 2328 /);
    assert.equal($("copy-rfraw-aab1-status").textContent, "");

    // Switch to Vol_Up signal while panel is open -> diagnostics update immediately
    $("waveform-signal-select").value = "1";
    $("waveform-signal-select").dispatchEvent(new window.Event("change"));
    assert.match($("diagnostics-modulation-summary").textContent, /OOK\/PWM/);
    const irVolAab1 = $("diagnostics-rfraw-aab1").querySelector("code").textContent;
    assert.notEqual(irVolAab1, irPowerAab1);
    assert.match(irVolAab1, /^AA B1 02 0190 04B0 /);

    // Close panel, switch back to Power -> stale Vol_Up diagnostics clear while closed
    await setDiagnosticsOpen(diagPanel, false);
    $("waveform-signal-select").value = "0";
    $("waveform-signal-select").dispatchEvent(new window.Event("change"));
    assertDiagnosticsEmpty();

    // Re-open panel on Power -> reuses cached Power analysis (0 sorts)
    float64FromCalls = 0;
    await setDiagnosticsOpen(diagPanel, true);
    assert.equal(float64FromCalls, 0);
    assert.match($("diagnostics-modulation-summary").textContent, /PPM/);
    assert.equal($("diagnostics-rfraw-aab1").querySelector("code").textContent, irPowerAab1);

    // Clear -> resets and collapses panel, and re-opening after Clear remains a safe no-op
    $("plotter-clear-btn").click();
    assert.equal(diagPanel.open, false);
    assertDiagnosticsEmpty();

    float64FromCalls = 0;
    await setDiagnosticsOpen(diagPanel, true);
    assert.equal(float64FromCalls, 0);
    assertDiagnosticsEmpty();
  } finally {
    Float64Array.from = origFloat64From;
    dom.window.close();
  }
});

test("/pulse-plotter/ decodes, plots, and slices local binary RIFL .ask.raw captures", async () => {
  const riflBytes = makeRiflBytes({
    frequency: 125000,
    dutyCycle: 0.5,
    pairs: [
      [350, 1050],
      [1050, 350],
      [350, 1050],
      [1050, 350],
      [1050, 350],
      [350, 1050],
      [350, 1050],
      [1050, 350],
    ],
  });

  const { dom, window, $ } = await openPlotterPage();
  try {
    const ev = new window.Event("drop", { bubbles: true, cancelable: true });
    ev.dataTransfer = { files: [makeFakeFile("em4100.ask.raw", riflBytes)] };
    $("plotter-dropzone").dispatchEvent(ev);
    await new Promise((r) => setTimeout(r, 20));

    assert.equal($("plotter-error").textContent, "");
    assert.equal($("plotter-workspace").hidden, false);
    assert.equal($("plotter-file-name").textContent, "em4100.ask.raw");
    assert.match($("plotter-file-meta").textContent, /Binary RIFL/);
    assert.match($("waveform-meta").textContent, /ASK RAW · RIFL · 125 kHz · 50% duty · 16 pulses/);
    assert.equal($("slicer-binary").querySelector("code").textContent, "01011001");
    assert.equal($("slicer-hex").querySelector("code").textContent, "59");
    assert.equal($("stat-pulses").textContent, "16");

    // Malformed RIFL file shows empty waveform state without throwing
    const badRifl = makeRiflBytes({ version: 99, pairs: [[350, 1050]] });
    const badEv = new window.Event("drop", { bubbles: true, cancelable: true });
    badEv.dataTransfer = { files: [makeFakeFile("corrupt.ask.raw", badRifl)] };
    $("plotter-dropzone").dispatchEvent(badEv);
    await new Promise((r) => setTimeout(r, 20));

    assert.equal($("plotter-error").textContent, "");
    assert.match($("waveform-empty").textContent, /Unsupported RIFL version/i);
    assert.match($("plotter-status").textContent, /does not contain valid RIFL pulse timings/i);
  } finally {
    dom.window.close();
  }
});

test("/pulse-plotter/ accepts base64 binary RIFL handoff and rejects non-RIFL binary or invalid base64 handoffs", async () => {
  const riflBytes = makeRiflBytes({
    frequency: 125000,
    dutyCycle: 0.5,
    pairs: [
      [350, 1050],
      [1050, 350],
      [350, 1050],
      [1050, 350],
    ],
  });
  const base64 = Buffer.from(riflBytes).toString("base64");

  const validPage = await openPlotterPage({
    handoff: {
      filename: "card.psk.raw",
      path: "/ext/lfrfid/card.psk.raw",
      base64,
      encoding: "base64",
      source: "files",
    },
  });
  try {
    assert.equal(validPage.window.sessionStorage.getItem(PLOTTER_HANDOFF_KEY), null);
    assert.equal(validPage.$("plotter-workspace").hidden, false);
    assert.equal(validPage.$("plotter-file-name").textContent, "/ext/lfrfid/card.psk.raw");
    assert.equal(validPage.$("plotter-file-source").textContent, "From File Manager");
    assert.match(validPage.$("plotter-file-meta").textContent, /Binary RIFL/);
    assert.match(
      validPage.$("waveform-meta").textContent,
      /PSK RAW · RIFL · 125 kHz · 50% duty · 8 pulses/,
    );
  } finally {
    validPage.dom.window.close();
  }

  // Non-RIFL binary base64 payload with NUL bytes is rejected
  const nonRiflPage = await openPlotterPage({
    handoff: {
      filename: "junk.ask.raw",
      base64: Buffer.from([0x01, 0x00, 0x02, 0x03]).toString("base64"),
      encoding: "base64",
      source: "files",
    },
  });
  try {
    assert.match(nonRiflPage.$("plotter-error").textContent, /binary file detected/i);
    assert.equal(nonRiflPage.$("plotter-workspace").hidden, true);
  } finally {
    nonRiflPage.dom.window.close();
  }

  // Invalid base64 payload fails cleanly
  const invalidB64Page = await openPlotterPage({
    handoff: {
      filename: "broken.ask.raw",
      base64: "!!!not-valid-base64!!!",
      encoding: "base64",
      source: "files",
    },
  });
  try {
    assert.match(
      invalidB64Page.$("plotter-error").textContent,
      /Could not decode binary signal payload/i,
    );
  } finally {
    invalidB64Page.dom.window.close();
  }
});

test("/pulse-plotter/ disables #slicer-long for single-clock modulations, re-slices on modulation change, and preserves shortUs > leftover longUs", async () => {
  const SINGLE_CLOCK_SUB = [
    "Filetype: Flipper SubGhz RAW File",
    "Version: 1",
    "Frequency: 433920000",
    "Preset: FuriHalSubGhzPresetOok650Async",
    "Protocol: RAW",
    "RAW_Data: 1000 -1000 2000 -1000 1000 -2000",
  ].join("\n");

  const { dom, window, $ } = await openPlotterPage({
    handoff: {
      filename: "clock.sub",
      text: SINGLE_CLOCK_SUB,
      source: "files",
    },
  });

  try {
    const modSelect = $("slicer-modulation");
    const shortInput = $("slicer-short");
    const longInput = $("slicer-long");
    const form = $("slicer-form");
    const binCode = $("slicer-binary").querySelector("code");
    const hexCode = $("slicer-hex").querySelector("code");

    // Track canvas redraws on modulation change to verify waveform overlay updates
    let overlayRedraws = 0;
    const makeCtx = () => ({
      strokeStyle: "",
      fillStyle: "",
      lineWidth: 1,
      lineJoin: "miter",
      font: "",
      textAlign: "",
      textBaseline: "",
      setTransform() {},
      clearRect() {
        overlayRedraws++;
      },
      beginPath() {},
      moveTo() {},
      lineTo() {},
      stroke() {},
      setLineDash() {},
      fillRect() {},
      fillText() {},
      drawImage() {},
    });
    const mainCanvas = $("waveform-canvas");
    const mainCtx = makeCtx();
    mainCanvas.getContext = (kind) => (kind === "2d" ? mainCtx : null);
    mainCanvas.getBoundingClientRect = () => ({ left: 0, top: 0, width: 600, height: 108 });

    // Verify #slicer-long disabled/required/min toggles across all 8 modulations
    for (const mod of ["PCM", "NRZI", "CMI"]) {
      modSelect.value = mod;
      modSelect.dispatchEvent(new window.Event("change"));
      assert.equal(longInput.disabled, true, `${mod} must disable #slicer-long`);
      assert.equal(longInput.required, false, `${mod} must set #slicer-long required=false`);
      assert.equal(
        longInput.hasAttribute("min"),
        false,
        `${mod} must remove min from #slicer-long`,
      );
      assert.equal($("slicer-detected-badge").textContent, `Manual: ${mod}`);
    }

    for (const mod of ["OOK/PWM", "PPM", "Manchester", "Differential Manchester", "PIWM"]) {
      modSelect.value = mod;
      modSelect.dispatchEvent(new window.Event("change"));
      assert.equal(longInput.disabled, false, `${mod} must enable #slicer-long`);
      assert.equal(longInput.required, true, `${mod} must set #slicer-long required=true`);
      assert.equal(
        longInput.getAttribute("min"),
        "1",
        `${mod} must restore min="1" on #slicer-long`,
      );
      assert.equal($("slicer-detected-badge").textContent, `Manual: ${mod}`);
    }

    // Set a smaller leftover longUs (800) while enabled, then switch to PCM, NRZI, and CMI
    // with shortUs=1000 and verify immediate re-slicing and no timing swap
    longInput.value = "800";
    shortInput.value = "1000";

    const expected = [
      { mod: "PCM", bits: "10110100", hex: "B4" },
      { mod: "NRZI", bits: "11101110", hex: "EE" },
      { mod: "CMI", bits: "001", hex: "2" },
    ];

    for (const { mod, bits, hex } of expected) {
      overlayRedraws = 0;
      modSelect.value = mod;
      modSelect.dispatchEvent(new window.Event("change"));

      assert.equal(longInput.disabled, true);
      assert.equal(form.checkValidity(), true, `${mod} form must be valid even with leftover long`);
      assert.equal($("slicer-detected-badge").textContent, `Manual: ${mod}`);
      assert.equal(binCode.textContent, bits, `${mod} immediate re-slice binary`);
      assert.equal(hexCode.textContent, hex, `${mod} immediate re-slice hex`);
      assert.ok(overlayRedraws > 0, `${mod} change must redraw waveform overlay`);
    }
  } finally {
    dom.window.close();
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

function makeRiflBytes({
  version = 1,
  frequency = 125000,
  dutyCycle = 0.5,
  maxBufferSize = 1024,
  pairs = [],
} = {}) {
  const payload = [];
  for (const [h, l] of pairs) {
    payload.push(...encodeVarintUint32(h), ...encodeVarintUint32(h + l)); // (pulse, period)
  }
  const out = new Uint8Array(20 + (payload.length ? 4 + payload.length : 0));
  const view = new DataView(out.buffer);
  view.setUint32(0, 0x4c464952, true);
  view.setUint32(4, version, true);
  view.setFloat32(8, frequency, true);
  view.setFloat32(12, dutyCycle, true);
  view.setUint32(16, maxBufferSize, true);
  if (payload.length) {
    view.setUint32(20, payload.length, true);
    out.set(payload, 24);
  }
  return out;
}
