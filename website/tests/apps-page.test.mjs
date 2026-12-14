// End-to-end jsdom tests for /apps/index.html + js/apps-page.js
// against MockFlipper and a mocked /api/apps catalog.
import { test } from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { createHash } from "node:crypto";
import { fileURLToPath } from "node:url";
import { JSDOM } from "jsdom";

import { MockFlipper, loadProto } from "./mock-flipper.mjs";
import { APPS_DIR } from "../public/js/flipper/apps.js";

const here = path.dirname(fileURLToPath(import.meta.url));
const html = fs.readFileSync(path.join(here, "../public/apps/index.html"), "utf8");
const enc = new TextEncoder();
const sha256 = (buf) => createHash("sha256").update(buf).digest("hex");
const md5 = (buf) => createHash("md5").update(buf).digest("hex");

function fakePort(flipper) {
  let controller;
  return {
    async open() {
      this.readable = new ReadableStream({ start: (c) => (controller = c) });
      this.writable = new WritableStream({ write: (chunk) => flipper.write(chunk) });
      flipper.onData((d) => controller.enqueue(d));
    },
    async setSignals() {},
    async close() {
      this.readable = null;
    },
  };
}

const until = async (check, what, ms = 15000) => {
  const end = Date.now() + ms;
  while (!check()) {
    if (Date.now() > end) throw new Error("timed out waiting for " + what);
    await new Promise((r) => setTimeout(r, 10));
  }
};

function sampleCatalog() {
  const subBytes = enc.encode("\x7fELF-subghz-remote");
  const nfcBytes = enc.encode("\x7fELF-nfc-magic");
  const gpioBytes = enc.encode("\x7fELF-uart-terminal");
  return {
    bytes: new Map([
      ["subghz_remote.fap", subBytes],
      ["nfc_magic.fap", nfcBytes],
      ["uart_terminal.fap", gpioBytes],
    ]),
    catalog: {
      schema_version: 1,
      tag: "flpw-003",
      api_version: "88.3",
      sdk_asset: "flipper-z-f7-sdk-flpw-003.zip",
      sdk_url: "https://github.com/calvingunther66/Flipware/releases/download/flpw-003/flipper-z-f7-sdk-flpw-003.zip",
      apps: [
        {
          id: "subghz_remote",
          name: "Sub-GHz Remote",
          category: "Sub-GHz",
          sd_category: "Sub-GHz",
          version: "1.2",
          api_version: "88.3",
          description: "Map saved Sub-GHz captures to buttons.",
          file: "subghz_remote.fap",
          size: subBytes.length,
          sha256: sha256(subBytes),
          md5: md5(subBytes),
        },
        {
          id: "nfc_magic",
          name: "NFC Magic",
          category: "NFC",
          sd_category: "NFC",
          version: "2.1",
          api_version: "88.3",
          description: "Read, write, and wipe magic MIFARE cards.",
          file: "nfc_magic.fap",
          size: nfcBytes.length,
          sha256: sha256(nfcBytes),
          md5: md5(nfcBytes),
        },
        {
          id: "uart_terminal",
          name: "UART Terminal",
          category: "GPIO",
          sd_category: "GPIO",
          version: "1.3",
          api_version: "88.3",
          description: "Interactive serial terminal over GPIO UART.",
          file: "uart_terminal.fap",
          size: gpioBytes.length,
          sha256: sha256(gpioBytes),
          md5: md5(gpioBytes),
        },
      ],
    },
  };
}

async function openPage(t, { flipperOpts = {}, serial = true, seedFlipper = null } = {}) {
  const sample = sampleCatalog();
  const dom = new JSDOM(html, { url: "https://flipware-fw.dev/apps/" });
  const { window } = dom;
  t.after(() => window.close());

  const flipper = new MockFlipper(await loadProto(), flipperOpts);
  if (seedFlipper) seedFlipper(flipper, sample);

  const fetchMock = async (url) => {
    const s = String(url);
    if (s === "/api/apps") return Response.json(sample.catalog);
    const m = /^\/api\/apps\/download\/flpw-003\/([^/]+)$/.exec(s);
    if (m) {
      const b = sample.bytes.get(decodeURIComponent(m[1]));
      if (b) return new Response(b, { headers: { "content-length": String(b.length) } });
      return Response.json({ error: "not found" }, { status: 404 });
    }
    return new Response("not found", { status: 404 });
  };

  const prev = {
    window: globalThis.window,
    document: globalThis.document,
    navigator: globalThis.navigator,
    fetch: globalThis.fetch,
    isSecureContext: window.isSecureContext,
  };

  Object.defineProperty(window, "isSecureContext", { value: true, configurable: true });
  if (serial) {
    Object.defineProperty(window.navigator, "serial", {
      value: {
        requestPort: async () => fakePort(flipper),
        getPorts: async () => [],
      },
      configurable: true,
    });
  } else {
    delete window.navigator.serial;
  }

  globalThis.window = window;
  globalThis.document = window.document;
  Object.defineProperty(globalThis, "navigator", { value: window.navigator, configurable: true });
  globalThis.fetch = fetchMock;
  window.fetch = fetchMock;

  t.after(() => {
    globalThis.window = prev.window;
    globalThis.document = prev.document;
    Object.defineProperty(globalThis, "navigator", { value: prev.navigator, configurable: true });
    globalThis.fetch = prev.fetch;
  });

  // Load a fresh module instance per test via cache-busting query string.
  const pageUrl = new URL("../public/js/apps-page.js", import.meta.url);
  pageUrl.searchParams.set("t", String(Date.now()) + Math.random());
  await import(pageUrl.href);

  await until(() => window.document.querySelectorAll(".app-row").length === 3, "apps rendered");
  return { window, document: window.document, flipper, sample };
}

test("/apps/ connects over Web Serial, filters by category, installs .fap to SD, and marks Installed", async (t) => {
  const { document, flipper, sample } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
    },
    seedFlipper: (f, s) => {
      f.dirs.add(APPS_DIR);
      f.dirs.add(`${APPS_DIR}/Sub-GHz`);
      f.files.set(`${APPS_DIR}/Sub-GHz/subghz_remote.fap`, s.bytes.get("subghz_remote.fap"));
    },
  });

  // Connect Flipper
  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");
  assert.match(document.getElementById("device-summary").textContent, /API 88\.3/);
  assert.equal(document.getElementById("api-warning").hidden, true);

  // Sub-GHz Remote should already show Installed ✓
  const subRow = document.querySelector('[data-app-id="subghz_remote"]');
  assert.match(subRow.textContent, /Installed ✓/);

  // Filter by NFC category
  document.querySelector('.category-btn[data-category="NFC"]').click();
  assert.equal(document.querySelectorAll(".app-row").length, 1);
  const nfcRow = document.querySelector('[data-app-id="nfc_magic"]');
  assert.ok(nfcRow);

  // Click Install to SD
  nfcRow.querySelector('[data-action="install"]').click();
  await until(() => {
    const r = document.querySelector('[data-app-id="nfc_magic"]');
    return r && r.textContent.includes("Installed ✓");
  }, "NFC Magic installed");

  assert.deepEqual(flipper.files.get(`${APPS_DIR}/NFC/nfc_magic.fap`), sample.bytes.get("nfc_magic.fap"));

  // SDK rebuild panel updated with release tag
  assert.match(document.getElementById("sdk-command").textContent, /flipper-z-f7-sdk-flpw-003\.zip/);
});

test("/apps/ warns when connected Flipper runs Momentum API 87.1", async (t) => {
  const { document } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Momentum",
      firmwareVersion: "mntm-012",
      firmwareApiMajor: "87",
      firmwareApiMinor: "1",
    },
  });

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");
  assert.equal(document.getElementById("api-warning").hidden, false);
  assert.match(document.getElementById("api-warning-text").textContent, /87\.1/);
  assert.match(document.getElementById("api-warning-text").textContent, /88\.3/);
});

test("/apps/ shows Web Serial notice and direct .fap download links on unsupported browsers", async (t) => {
  const { document } = await openPage(t, { serial: false });

  assert.equal(document.getElementById("connect").hidden, true);
  assert.match(document.getElementById("device-summary").textContent, /Web Serial requires a Chromium desktop browser/);
  assert.equal(document.querySelectorAll('[data-action="install"]').length, 0);

  const downloads = [...document.querySelectorAll(".app-download")];
  assert.equal(downloads.length, 3);
  assert.equal(downloads[0].getAttribute("href"), "/api/apps/download/flpw-003/subghz_remote.fap");
});

test("/apps/ keeps sibling row identity and focus during PackQueue/onProgress updates and transfers connect/disconnect focus", async (t) => {
  const { document } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
    },
  });

  // Connect transfers focus from #connect to #disconnect
  const connectBtn = document.getElementById("connect");
  const disconnectBtn = document.getElementById("disconnect");
  connectBtn.focus();
  connectBtn.click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");
  assert.equal(document.activeElement, disconnectBtn, "focus transfers from #connect to #disconnect");

  // Capture DOM node identity of sibling rows before installing
  const subRow = document.querySelector('[data-app-id="subghz_remote"]');
  const nfcRow = document.querySelector('[data-app-id="nfc_magic"]');
  const uartRow = document.querySelector('[data-app-id="uart_terminal"]');
  const subInstallBtn = subRow.querySelector('[data-action="install"]');
  const subDownloadLink = subRow.querySelector(".app-download");

  // Clicking focused Install button moves focus to .app-download instead of document.body
  subInstallBtn.focus();
  assert.equal(document.activeElement, subInstallBtn);
  subInstallBtn.click();
  assert.equal(document.activeElement, subDownloadLink, "focus moves to row .app-download when install button disables");

  // Move focus to sibling row button while install is running; sibling row keeps identity & focus
  const nfcInstallBtn = nfcRow.querySelector('[data-action="install"]');
  nfcInstallBtn.focus();
  assert.equal(document.activeElement, nfcInstallBtn);

  await until(() => subRow.textContent.includes("Installed ✓"), "subghz_remote installed");
  assert.equal(document.querySelector('[data-app-id="subghz_remote"]'), subRow, "patched row keeps DOM node identity");
  assert.equal(document.querySelector('[data-app-id="nfc_magic"]'), nfcRow, "sibling row keeps DOM node identity");
  assert.equal(document.querySelector('[data-app-id="uart_terminal"]'), uartRow, "other sibling row keeps DOM node identity");
  assert.equal(document.activeElement, nfcInstallBtn, "focus remains on sibling row button during progress and completion");

  // Search input focus is never stolen during install
  const searchInput = document.getElementById("app-search");
  searchInput.focus();
  nfcInstallBtn.click();
  await until(() => nfcRow.textContent.includes("Installed ✓"), "nfc_magic installed");
  assert.equal(document.activeElement, searchInput, "focus stays in #app-search");

  // Disconnect transfers focus from #disconnect back to #connect
  disconnectBtn.focus();
  disconnectBtn.click();
  await until(() => !connectBtn.hidden, "disconnected");
  assert.equal(document.activeElement, connectBtn, "focus transfers from #disconnect back to #connect");
});

