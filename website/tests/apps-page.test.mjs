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

async function openPage(t, { flipperOpts = {}, serial = true, seedFlipper = null, catalogOverride = null } = {}) {
  const sample = sampleCatalog();
  if (catalogOverride) {
    sample.catalog = { ...sample.catalog, ...catalogOverride };
  }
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

  await until(
    () => window.document.querySelectorAll(".app-row").length === sample.catalog.apps.length &&
      window.document.getElementById("catalog-status").textContent !== "Loading apps…",
    "apps rendered",
  );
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
  assert.deepEqual(
    downloads.map((a) => [a.textContent, a.getAttribute("aria-label")]),
    [
      ["Download .fap", "Download .fap for Sub-GHz Remote"],
      ["Download .fap", "Download .fap for NFC Magic"],
      ["Download .fap", "Download .fap for UART Terminal"],
    ],
  );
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

test("/apps/ connect() sends exactly 2 RPCs before scanInstalledApps", async (t) => {
  const { document, flipper } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
    },
  });

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  const rpcs = flipper.received
    .filter((m) => m.content !== "systemPingRequest")
    .map((m) => {
      if (m.content === "storageInfoRequest") return `storageInfoRequest(${m.storageInfoRequest.path})`;
      if (m.content === "storageListRequest") return `storageListRequest(${m.storageListRequest.path})`;
      return m.content;
    });

  const firstScanIdx = rpcs.findIndex((r) => r.startsWith(`storageListRequest(${APPS_DIR}/`));
  assert.ok(firstScanIdx >= 0, "expected scanInstalledApps to list app category folders");
  assert.deepEqual(rpcs.slice(0, firstScanIdx), [
    "systemDeviceInfoRequest",
    "storageInfoRequest(/ext)",
  ]);
  assert.match(document.getElementById("device-summary").textContent, /Testy.*API 88\.3.*SD card .* free/);
  assert.equal(document.getElementById("api-warning").hidden, true);
});

test("/apps/ omits aria-live on #app-list, debounces catalog count, and routes warnings to assertive announcer", async (t) => {
  const { window, document } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Momentum",
      firmwareVersion: "mntm-012",
      firmwareApiMajor: "87",
      firmwareApiMinor: "1",
    },
  });

  const appList = document.getElementById("app-list");
  assert.equal(appList.getAttribute("aria-live"), null, "#app-list must not have aria-live");
  assert.equal(document.getElementById("api-warning").getAttribute("role"), null, "#api-warning relies on shared assertive announcer");

  // Rapid search input should coalesce into a single debounced polite announcement.
  const search = document.getElementById("app-search");
  search.value = "n";
  search.dispatchEvent(new window.Event("input", { bubbles: true }));
  search.value = "nf";
  search.dispatchEvent(new window.Event("input", { bubbles: true }));
  search.value = "nfc";
  search.dispatchEvent(new window.Event("input", { bubbles: true }));

  const polite = document.getElementById("a11y-announce-polite");
  assert.ok(polite, "shared polite region mounted");
  assert.equal(polite.textContent, "", "debounced announcement has not fired yet");

  await new Promise((r) => setTimeout(r, 360));
  assert.match(polite.textContent, /Showing 1 app.*nfc/i);

  // Connecting an incompatible Flipper announces #api-warning assertively.
  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");
  const assertive = document.getElementById("a11y-announce-assertive");
  assert.ok(assertive, "shared assertive region mounted");
  assert.equal(assertive.getAttribute("role"), "alert");
  assert.match(assertive.textContent, /87\.1/);
});

test("/apps/ rejects unsafe sdk_url values and falls back to the GitHub release URL", async (t) => {
  const expectedTagged =
    "https://github.com/calvingunther66/Flipware/releases/download/flpw-003/flipper-z-f7-sdk-flpw-003.zip";

  for (const badSdkUrl of ["javascript:void(0)", "  JaVaScRiPt:void(0)", "data:text/html,hi", "/relative/sdk.zip"]) {
    const { document } = await openPage(t, {
      serial: false,
      catalogOverride: { sdk_url: badSdkUrl },
    });
    const sdkHref = document.getElementById("sdk-download-link")?.getAttribute("href") ?? null;
    assert.equal(sdkHref, expectedTagged, `expected GitHub fallback for ${badSdkUrl}`);
  }

  const { document: untaggedDoc } = await openPage(t, {
    serial: false,
    catalogOverride: { tag: null, sdk_asset: null, sdk_url: "javascript:void(0)", apps: [] },
  });
  assert.equal(
    untaggedDoc.getElementById("sdk-download-link")?.getAttribute("href"),
    "https://github.com/calvingunther66/Flipware/releases/latest",
  );
});

test("/apps/ multi-chunk install patches active button in place without rebuilding sibling rows", async (t) => {
  // 24 KiB .fap triggers multiple 8 KiB RPC writeFile progress batches.
  const largeFap = new Uint8Array(24 * 1024);
  for (let i = 0; i < largeFap.length; i++) largeFap[i] = (i * 5) & 0xff;

  const sample = sampleCatalog();
  sample.bytes.set("nfc_magic.fap", largeFap);
  sample.catalog.apps[1].size = largeFap.length;
  sample.catalog.apps[1].sha256 = sha256(largeFap);
  sample.catalog.apps[1].md5 = md5(largeFap);

  const dom = new JSDOM(html, { url: "https://flipware-fw.dev/apps/" });
  const { window } = dom;
  t.after(() => window.close());

  const flipper = new MockFlipper(await loadProto(), {
    firmwareOrigin: "Flipware",
    firmwareVersion: "flpw-003",
    firmwareApiMajor: "88",
    firmwareApiMinor: "3",
  });

  let releaseBinary;
  const binaryGate = new Promise((r) => (releaseBinary = r));

  const fetchMock = async (url) => {
    const s = String(url);
    if (s === "/api/apps") return Response.json(sample.catalog);
    const m = /^\/api\/apps\/download\/flpw-003\/([^/]+)$/.exec(s);
    if (m) {
      const name = decodeURIComponent(m[1]);
      if (name === "nfc_magic.fap") {
        await binaryGate;
        return new Response(largeFap, { headers: { "content-length": String(largeFap.length) } });
      }
      const b = sample.bytes.get(name);
      if (b) return new Response(b, { headers: { "content-length": String(b.length) } });
    }
    return new Response("not found", { status: 404 });
  };

  const prev = {
    window: globalThis.window,
    document: globalThis.document,
    navigator: globalThis.navigator,
    fetch: globalThis.fetch,
  };
  Object.defineProperty(window, "isSecureContext", { value: true, configurable: true });
  Object.defineProperty(window.navigator, "serial", {
    value: { requestPort: async () => fakePort(flipper), getPorts: async () => [] },
    configurable: true,
  });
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

  const pageUrl = new URL("../public/js/apps-page.js", import.meta.url);
  pageUrl.searchParams.set("t", String(Date.now()) + Math.random());
  await import(pageUrl.href);
  const { document } = window;
  await until(() => document.querySelectorAll(".app-row").length === 3, "apps rendered");

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  // Start installing NFC Magic
  document.querySelector('[data-app-id="nfc_magic"] [data-action="install"]').click();
  await until(
    () => document.querySelector('[data-app-id="nfc_magic"] .app-install-btn')?.textContent === "Downloading…",
    "downloading stage shown",
  );

  // Capture DOM node identities once active progress has started
  const subRow = document.querySelector('[data-app-id="subghz_remote"]');
  const nfcRow = document.querySelector('[data-app-id="nfc_magic"]');
  const nfcBtn = nfcRow.querySelector(".app-install-btn");
  const gpioRow = document.querySelector('[data-app-id="uart_terminal"]');

  const observedStages = [nfcBtn.textContent];
  let siblingMutated = false;

  const btnObserver = new window.MutationObserver(() => {
    if (!observedStages.includes(nfcBtn.textContent)) observedStages.push(nfcBtn.textContent);
    if (document.querySelector('[data-app-id="subghz_remote"]') !== subRow) siblingMutated = true;
    if (document.querySelector('[data-app-id="uart_terminal"]') !== gpioRow) siblingMutated = true;
    if (document.querySelector('[data-app-id="nfc_magic"]') !== nfcRow) siblingMutated = true;
  });
  btnObserver.observe(nfcBtn, { childList: true, characterData: true, subtree: true });

  let listRebuildsDuringProgress = 0;
  const listObserver = new window.MutationObserver(() => {
    const curBtn = document.querySelector('[data-app-id="nfc_magic"] .app-install-btn');
    if (curBtn && curBtn.disabled && curBtn.textContent !== "Installed ✓") {
      listRebuildsDuringProgress++;
    }
  });
  listObserver.observe(document.getElementById("app-list"), { childList: true });

  releaseBinary();
  await until(() => {
    const r = document.querySelector('[data-app-id="nfc_magic"]');
    return r && r.textContent.includes("Installed ✓");
  }, "NFC Magic installed");

  btnObserver.disconnect();
  listObserver.disconnect();

  assert.equal(siblingMutated, false, "sibling and active app rows must keep DOM identity during progress");
  assert.equal(listRebuildsDuringProgress, 0, "app-list must not be rebuilt during progress ticks");
  assert.ok(observedStages.includes("Downloading…"), `expected Downloading… stage, got ${JSON.stringify(observedStages)}`);
  assert.ok(observedStages.includes("Verifying SHA-256…"), `expected Verifying SHA-256… stage, got ${JSON.stringify(observedStages)}`);
  assert.ok(observedStages.some((s) => /^Writing \(\d+%\)\u2026$/.test(s)), `expected Writing (N%)… stage, got ${JSON.stringify(observedStages)}`);
  assert.ok(observedStages.includes("Verifying MD5 on Flipper…"), `expected Verifying MD5 stage, got ${JSON.stringify(observedStages)}`);
  assert.deepEqual(flipper.files.get(`${APPS_DIR}/NFC/nfc_magic.fap`), largeFap);
});

test("/apps/ filtering out active app mid-transfer skips DOM writes safely and restores live progress", async (t) => {
  const sample = sampleCatalog();
  const dom = new JSDOM(html, { url: "https://flipware-fw.dev/apps/" });
  const { window } = dom;
  t.after(() => window.close());

  const flipper = new MockFlipper(await loadProto(), {
    firmwareOrigin: "Flipware",
    firmwareVersion: "flpw-003",
    firmwareApiMajor: "88",
    firmwareApiMinor: "3",
  });

  let releaseBinary;
  const binaryGate = new Promise((r) => (releaseBinary = r));

  const fetchMock = async (url) => {
    const s = String(url);
    if (s === "/api/apps") return Response.json(sample.catalog);
    const m = /^\/api\/apps\/download\/flpw-003\/([^/]+)$/.exec(s);
    if (m) {
      await binaryGate;
      const b = sample.bytes.get(decodeURIComponent(m[1]));
      if (b) return new Response(b, { headers: { "content-length": String(b.length) } });
    }
    return new Response("not found", { status: 404 });
  };

  const prev = {
    window: globalThis.window,
    document: globalThis.document,
    navigator: globalThis.navigator,
    fetch: globalThis.fetch,
  };
  Object.defineProperty(window, "isSecureContext", { value: true, configurable: true });
  Object.defineProperty(window.navigator, "serial", {
    value: { requestPort: async () => fakePort(flipper), getPorts: async () => [] },
    configurable: true,
  });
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

  const pageUrl = new URL("../public/js/apps-page.js", import.meta.url);
  pageUrl.searchParams.set("t", String(Date.now()) + Math.random());
  await import(pageUrl.href);
  const { document } = window;
  await until(() => document.querySelectorAll(".app-row").length === 3, "apps rendered");

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  document.querySelector('[data-app-id="nfc_magic"] [data-action="install"]').click();
  await until(
    () => document.querySelector('[data-app-id="nfc_magic"] .app-install-btn')?.textContent === "Downloading…",
    "downloading stage shown",
  );

  // Filter to GPIO so NFC Magic is hidden
  document.querySelector('.category-btn[data-category="GPIO"]').click();
  assert.equal(document.querySelector('[data-app-id="nfc_magic"]'), null, "nfc_magic should be hidden by filter");

  // Clear filter back to All and verify live progress button is restored
  document.querySelector('.category-btn[data-category="All"]').click();
  const restoredBtn = document.querySelector('[data-app-id="nfc_magic"] .app-install-btn');
  assert.ok(restoredBtn, "nfc_magic button should be restored");
  assert.equal(restoredBtn.disabled, true);
  assert.equal(restoredBtn.textContent, "Downloading…");

  releaseBinary();
  await until(() => {
    const r = document.querySelector('[data-app-id="nfc_magic"]');
    return r && r.textContent.includes("Installed ✓");
  }, "NFC Magic installed");
});

test("/apps/ disconnecting mid-install cancels pending animation frame cleanly", async (t) => {
  const sample = sampleCatalog();
  const dom = new JSDOM(html, { url: "https://flipware-fw.dev/apps/" });
  const { window } = dom;
  t.after(() => window.close());

  const flipper = new MockFlipper(await loadProto(), {
    firmwareOrigin: "Flipware",
    firmwareVersion: "flpw-003",
    firmwareApiMajor: "88",
    firmwareApiMinor: "3",
  });

  const pendingFrames = new Map();
  let nextFrame = 1;
  const cancelledFrames = [];
  const prevRaf = globalThis.requestAnimationFrame;
  const prevCaf = globalThis.cancelAnimationFrame;
  globalThis.requestAnimationFrame = (cb) => {
    const id = nextFrame++;
    pendingFrames.set(id, cb);
    return id;
  };
  globalThis.cancelAnimationFrame = (id) => {
    cancelledFrames.push(id);
    pendingFrames.delete(id);
  };
  t.after(() => {
    if (prevRaf !== undefined) globalThis.requestAnimationFrame = prevRaf;
    else delete globalThis.requestAnimationFrame;
    if (prevCaf !== undefined) globalThis.cancelAnimationFrame = prevCaf;
    else delete globalThis.cancelAnimationFrame;
  });

  let releaseBinary;
  const binaryGate = new Promise((r) => (releaseBinary = r));

  const fetchMock = async (url) => {
    const s = String(url);
    if (s === "/api/apps") return Response.json(sample.catalog);
    if (s.startsWith("/api/apps/download/")) {
      await binaryGate;
      return new Response("disconnected", { status: 500 });
    }
    return new Response("not found", { status: 404 });
  };

  const prev = {
    window: globalThis.window,
    document: globalThis.document,
    navigator: globalThis.navigator,
    fetch: globalThis.fetch,
  };
  Object.defineProperty(window, "isSecureContext", { value: true, configurable: true });
  Object.defineProperty(window.navigator, "serial", {
    value: { requestPort: async () => fakePort(flipper), getPorts: async () => [] },
    configurable: true,
  });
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

  const pageUrl = new URL("../public/js/apps-page.js", import.meta.url);
  pageUrl.searchParams.set("t", String(Date.now()) + Math.random());
  await import(pageUrl.href);
  const { document } = window;
  await until(() => document.querySelectorAll(".app-row").length === 3, "apps rendered");

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  document.querySelector('[data-app-id="nfc_magic"] [data-action="install"]').click();
  await until(() => pendingFrames.size > 0, "queued animation frame");

  const disconnectBtn = document.getElementById("disconnect");
  disconnectBtn.disabled = false;
  disconnectBtn.click();
  await until(() => document.getElementById("connect").hidden === false, "disconnected");

  assert.equal(pendingFrames.size, 0, "pending animation frame should be cancelled on disconnect");
  assert.ok(cancelledFrames.length >= 1, "cancelAnimationFrame should have been invoked");
  const btn = document.querySelector('[data-app-id="nfc_magic"] .app-install-btn');
  assert.equal(btn.textContent, "Install to SD");

  // Release the in-flight fetch so the aborted job settles before globalThis.document is torn down
  releaseBinary();
  await until(() => document.querySelector('[data-app-id="nfc_magic"] .app-error'), "aborted install settled");
  assert.equal(pendingFrames.size, 0, "no stale progress frames scheduled after disconnect");
});

test("/apps/ announces queued, throttled progress, and completion via polite live region without stealing focus", async (t) => {
  const sample = sampleCatalog();
  const dom = new JSDOM(html, { url: "https://flipware-fw.dev/apps/" });
  const { window } = dom;
  t.after(() => window.close());

  const flipper = new MockFlipper(await loadProto(), {
    firmwareOrigin: "Flipware",
    firmwareVersion: "flpw-003",
    firmwareApiMajor: "88",
    firmwareApiMinor: "3",
  });

  let releaseNfc;
  const nfcGate = new Promise((r) => (releaseNfc = r));
  let failSub = true;

  const fetchMock = async (url) => {
    const s = String(url);
    if (s === "/api/apps") return Response.json(sample.catalog);
    const m = /^\/api\/apps\/download\/flpw-003\/([^/]+)$/.exec(s);
    if (m) {
      const file = decodeURIComponent(m[1]);
      if (file === "nfc_magic.fap") {
        await nfcGate;
      }
      if (file === "subghz_remote.fap" && failSub) {
        return Response.json({ error: "download failed" }, { status: 500 });
      }
      const b = sample.bytes.get(file);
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
  };
  Object.defineProperty(window, "isSecureContext", { value: true, configurable: true });
  Object.defineProperty(window.navigator, "serial", {
    value: { requestPort: async () => fakePort(flipper), getPorts: async () => [] },
    configurable: true,
  });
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

  const pageUrl = new URL("../public/js/apps-page.js", import.meta.url);
  pageUrl.searchParams.set("t", String(Date.now()) + Math.random());
  await import(pageUrl.href);
  const { document } = window;
  await until(() => document.querySelectorAll(".app-row").length === 3, "apps rendered");

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  const searchInput = document.getElementById("app-search");
  searchInput.focus();
  assert.equal(document.activeElement, searchInput);

  // Start first install (gated on download)
  document.querySelector('[data-app-id="nfc_magic"] [data-action="install"]').click();
  await until(() => {
    const polite = document.getElementById("a11y-announce-polite");
    return polite && polite.textContent.includes("NFC Magic: Downloading…");
  }, "initial polite progress");

  const polite = document.getElementById("a11y-announce-polite");
  assert.equal(polite.getAttribute("role"), "status");
  assert.equal(polite.getAttribute("aria-live"), "polite");
  assert.equal(polite.getAttribute("aria-atomic"), "true");

  const announcements = [polite.textContent];
  const observer = new window.MutationObserver(() => {
    if (polite.textContent) announcements.push(polite.textContent);
  });
  observer.observe(polite, { childList: true, characterData: true, subtree: true });
  t.after(() => observer.disconnect());

  // Queue second app while first is active
  document.querySelector('[data-app-id="uart_terminal"] [data-action="install"]').click();
  assert.equal(polite.textContent, "UART Terminal queued for install");

  // Focus must remain on the search input rather than moving to the live region
  assert.equal(document.activeElement, searchInput);

  // Release first install and wait for both to complete
  releaseNfc();
  await until(
    () =>
      document.querySelector('[data-app-id="nfc_magic"]')?.textContent.includes("Installed ✓") &&
      document.querySelector('[data-app-id="uart_terminal"]')?.textContent.includes("Installed ✓"),
    "both apps installed",
  );

  assert.ok(
    announcements.includes("NFC Magic installed"),
    `expected NFC Magic completion in ${JSON.stringify(announcements)}`,
  );
  assert.ok(
    announcements.includes("UART Terminal installed"),
    `expected UART Terminal completion in ${JSON.stringify(announcements)}`,
  );
  assert.equal(document.activeElement, searchInput);

  // Trigger an install failure to verify assertive announcements are preserved
  document.querySelector('[data-app-id="subghz_remote"] [data-action="install"]').click();
  await until(() => document.querySelector('[data-app-id="subghz_remote"] .app-error'), "install error rendered");
  const assertive = document.getElementById("a11y-announce-assertive");
  assert.ok(assertive, "assertive announcer mounted");
  assert.equal(assertive.getAttribute("role"), "alert");
  assert.equal(assertive.getAttribute("aria-live"), "assertive");
  assert.match(assertive.textContent, /Sub-GHz Remote: download failed/);
});

