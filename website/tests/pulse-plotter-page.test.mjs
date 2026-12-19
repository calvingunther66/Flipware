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
  const bytes =
    content instanceof Uint8Array ? content : new TextEncoder().encode(String(content));
  return {
    name,
    size: bytes.length,
    async arrayBuffer() {
      return bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.byteLength);
    },
  };
}

async function openPlotterPage({ handoff = null } = {}) {
  const dom = new JSDOM(html, { url: "https://flipware-fw.dev/pulse-plotter/" });
  const { window } = dom;
  if (handoff !== null) {
    window.sessionStorage.setItem(
      PLOTTER_HANDOFF_KEY,
      typeof handoff === "string" ? handoff : JSON.stringify(handoff),
    );
  }

  // Deliberately omit navigator.serial to verify zero Web Serial dependency
  const nav = {
    clipboard: {
      lastWritten: "",
      async writeText(text) {
        this.lastWritten = text;
      },
    },
  };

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

    assert.equal($("plotter-workspace").hidden, false);
    assert.equal($("plotter-file-name").textContent, "garage.sub");
    assert.equal($("plotter-file-source").textContent, "Local file");
    assert.match($("waveform-meta").textContent, /RAW · 433\.92 MHz · OOK 650 · 16 pulses/);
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

    // Editing timing thresholds and submitting Slice updates output
    $("slicer-modulation").value = "PPM";
    $("slicer-short").value = "350";
    $("slicer-long").value = "1050";
    $("slicer-form").dispatchEvent(new window.Event("submit", { cancelable: true }));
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
    assert.equal($("slicer-modulation").value, "PPM");
    assert.equal($("slicer-binary").querySelector("code").textContent, "01011001");
    assert.equal($("slicer-hex").querySelector("code").textContent, "59");

    // Switch to second IR signal (Vol_Up)
    $("waveform-signal-select").value = "1";
    $("waveform-signal-select").dispatchEvent(new window.Event("change"));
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
