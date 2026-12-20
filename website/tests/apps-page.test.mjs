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
    getInfo() {
      return { usbVendorId: 0x0483, usbProductId: 0x5740 };
    },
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

async function openPage(
  t,
  {
    url = "https://flipware-fw.dev/apps/",
    flipperOpts = {},
    serial = true,
    seedFlipper = null,
    catalogOverride = null,
    knownPorts = null,
    requestPortImpl = null,
    fetchOverride = null,
    waitForApps = true,
    expectedAppCount = null,
  } = {},
) {
  const sample = sampleCatalog();
  if (catalogOverride) {
    sample.catalog = { ...sample.catalog, ...catalogOverride };
  }
  const dom = new JSDOM(html, { url });
  const { window } = dom;
  t.after(() => window.close());

  const canvasOps = { putImageData: [], clearRect: [], fillRect: [], drawImage: [] };
  window.HTMLCanvasElement.prototype.getContext = function () {
    return {
      imageSmoothingEnabled: true,
      fillStyle: "#000",
      createImageData: (w, h) => ({ width: w, height: h, data: new Uint8ClampedArray(w * h * 4) }),
      putImageData: (img) => canvasOps.putImageData.push(img),
      clearRect: (x, y, w, h) => canvasOps.clearRect.push({ x, y, w, h }),
      fillRect: (x, y, w, h) => canvasOps.fillRect.push({ x, y, w, h }),
      drawImage: (src, x, y, w, h) => canvasOps.drawImage.push({ w, h }),
    };
  };
  window.HTMLCanvasElement.prototype.toDataURL = () => "data:image/png;base64,iVBORw0KGgo=";

  const flipper = new MockFlipper(await loadProto(), flipperOpts);
  if (seedFlipper) seedFlipper(flipper, sample);

  const defaultFetch = async (url) => {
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
  const fetchMock = fetchOverride ? (url, init) => fetchOverride(url, init, { defaultFetch, sample }) : defaultFetch;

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
        requestPort: requestPortImpl || (async () => fakePort(flipper)),
        getPorts: async () => (typeof knownPorts === "function" ? knownPorts(flipper) : knownPorts || []),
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

  if (waitForApps) {
    const targetCount = expectedAppCount === null ? sample.catalog.apps.length : expectedAppCount;
    await until(
      () =>
        window.document.querySelectorAll(".app-row").length === targetCount &&
        window.document.getElementById("catalog-status").textContent !== "Loading apps…",
      "apps rendered",
    );
  }
  return { window, document: window.document, flipper, sample, canvasOps };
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

  // Sub-GHz Remote should already show Installed badge and Uninstall action
  const subRow = document.querySelector('[data-app-id="subghz_remote"]');
  assert.equal(subRow.querySelector(".app-badge-installed")?.textContent, "Installed");
  assert.ok(subRow.querySelector('[data-action="uninstall"]'));

  // Filter by NFC category
  document.querySelector('.category-btn[data-category="NFC"]').click();
  assert.equal(document.querySelectorAll(".app-row").length, 1);
  const nfcRow = document.querySelector('[data-app-id="nfc_magic"]');
  assert.ok(nfcRow);

  // Click Install to SD
  nfcRow.querySelector('[data-action="install"]').click();
  await until(() => {
    const r = document.querySelector('[data-app-id="nfc_magic"]');
    return r && r.querySelector(".app-badge-installed")?.textContent === "Installed" && r.querySelector('[data-action="uninstall"]');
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

  await until(
    () => subRow.querySelector(".app-badge-installed")?.textContent === "Installed" && subRow.querySelector('[data-action="uninstall"]'),
    "subghz_remote installed",
  );
  assert.equal(document.querySelector('[data-app-id="subghz_remote"]'), subRow, "patched row keeps DOM node identity");
  assert.equal(document.querySelector('[data-app-id="nfc_magic"]'), nfcRow, "sibling row keeps DOM node identity");
  assert.equal(document.querySelector('[data-app-id="uart_terminal"]'), uartRow, "other sibling row keeps DOM node identity");
  assert.equal(document.activeElement, nfcInstallBtn, "focus remains on sibling row button during progress and completion");

  // Search input focus is never stolen during install
  const searchInput = document.getElementById("app-search");
  searchInput.focus();
  nfcInstallBtn.click();
  await until(
    () => nfcRow.querySelector(".app-badge-installed")?.textContent === "Installed" && nfcRow.querySelector('[data-action="uninstall"]'),
    "nfc_magic installed",
  );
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
    if (curBtn && curBtn.disabled) {
      listRebuildsDuringProgress++;
    }
  });
  listObserver.observe(document.getElementById("app-list"), { childList: true });

  releaseBinary();
  await until(() => {
    const r = document.querySelector('[data-app-id="nfc_magic"]');
    return r && r.querySelector(".app-badge-installed")?.textContent === "Installed" && r.querySelector('[data-action="uninstall"]');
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
    return r && r.querySelector(".app-badge-installed")?.textContent === "Installed" && r.querySelector('[data-action="uninstall"]');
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
  assert.equal(btn.getAttribute("aria-label"), "Install to SD: NFC Magic");

  // Release the in-flight fetch so the aborted job settles before globalThis.document is torn down
  releaseBinary();
  await until(() => document.querySelector('[data-app-id="nfc_magic"] .app-error'), "aborted install settled");
  assert.equal(pendingFrames.size, 0, "no stale progress frames scheduled after disconnect");
});

test("/apps/ detects outdated .fap binaries, filters by Installed/Updates, and updates or uninstalls inline", async (t) => {
  const staleSubBytes = enc.encode("\x7fELF-old-subghz-remote");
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
      f.dirs.add(`${APPS_DIR}/NFC`);
      f.dirs.add("/ext/apps_data");
      f.dirs.add("/ext/apps_data/nfc_magic");
      f.files.set(`${APPS_DIR}/Sub-GHz/subghz_remote.fap`, staleSubBytes);
      f.files.set(`${APPS_DIR}/NFC/nfc_magic.fap`, s.bytes.get("nfc_magic.fap"));
      f.files.set("/ext/apps_data/nfc_magic/settings.txt", enc.encode("keep"));
    },
  });

  // Status bar is hidden before connect
  assert.equal(document.getElementById("apps-status-bar").hidden, true);

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  // Status bar shows accurate counts: All (3), Installed (2), Updates (1), Update all (1)
  assert.equal(document.getElementById("apps-status-bar").hidden, false);
  assert.equal(document.querySelector('.status-filter-btn[data-status="all"]').textContent, "All (3)");
  assert.equal(document.querySelector('.status-filter-btn[data-status="installed"]').textContent, "Installed (2)");
  assert.equal(document.querySelector('.status-filter-btn[data-status="updates"]').textContent, "Updates (1)");
  const updateAllBtn = document.getElementById("update-all-btn");
  assert.equal(updateAllBtn.hidden, false);
  assert.equal(updateAllBtn.textContent, "Update all (1)");

  // Outdated app has Update available badge, Update, and Uninstall buttons
  const subRow = document.querySelector('[data-app-id="subghz_remote"]');
  assert.equal(subRow.querySelector(".app-badge-update")?.textContent, "Update available");
  assert.ok(subRow.querySelector('[data-action="update"]'));
  assert.ok(subRow.querySelector('[data-action="uninstall"]'));

  // Filter by Updates -> only subghz_remote
  document.querySelector('.status-filter-btn[data-status="updates"]').click();
  assert.deepEqual(
    [...document.querySelectorAll(".app-row")].map((r) => r.dataset.appId),
    ["subghz_remote"],
  );

  // Filter by Installed -> subghz_remote and nfc_magic
  document.querySelector('.status-filter-btn[data-status="installed"]').click();
  assert.deepEqual(
    [...document.querySelectorAll(".app-row")].map((r) => r.dataset.appId),
    ["subghz_remote", "nfc_magic"],
  );

  // Uninstall NFC Magic from Installed filter -> removes .fap, keeps apps_data, decrements Installed count
  const nfcUninstall = document.querySelector('[data-app-id="nfc_magic"] [data-action="uninstall"]');
  nfcUninstall.focus();
  nfcUninstall.click();
  await until(() => !document.querySelector('[data-app-id="nfc_magic"]'), "nfc_magic removed from Installed filter");

  assert.equal(flipper.files.has(`${APPS_DIR}/NFC/nfc_magic.fap`), false);
  assert.equal(flipper.files.has("/ext/apps_data/nfc_magic/settings.txt"), true);
  assert.equal(document.querySelector('.status-filter-btn[data-status="installed"]').textContent, "Installed (1)");
  assert.notEqual(document.activeElement, document.body, "focus must not fall to document.body after row removal");
  assert.match(document.getElementById("a11y-announce-polite").textContent, /NFC Magic uninstalled/i);

  // Switch back to All -> NFC Magic shows Install to SD
  document.querySelector('.status-filter-btn[data-status="all"]').click();
  const nfcRow = document.querySelector('[data-app-id="nfc_magic"]');
  assert.ok(nfcRow.querySelector('[data-action="install"]'));
  assert.equal(nfcRow.querySelector(".app-badge"), null);

  // Click Update on Sub-GHz Remote -> verifies and clears Updates count to 0
  document.querySelector('[data-app-id="subghz_remote"] [data-action="update"]').click();
  await until(
    () => document.querySelector('[data-app-id="subghz_remote"] .app-badge-installed')?.textContent === "Installed",
    "subghz_remote updated",
  );
  assert.deepEqual(flipper.files.get(`${APPS_DIR}/Sub-GHz/subghz_remote.fap`), sample.bytes.get("subghz_remote.fap"));
  assert.equal(document.querySelector('.status-filter-btn[data-status="updates"]').textContent, "Updates (0)");
  assert.equal(document.getElementById("update-all-btn").hidden, true);
});

test("/apps/ Update all updates multiple outdated apps sequentially and prevents duplicate queueing", async (t) => {
  const staleSub = enc.encode("\x7fELF-stale-sub");
  const staleNfc = enc.encode("\x7fELF-stale-nfc");
  const downloadOrder = [];

  const { document, flipper, sample } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
    },
    seedFlipper: (f) => {
      f.dirs.add(APPS_DIR);
      f.dirs.add(`${APPS_DIR}/Sub-GHz`);
      f.dirs.add(`${APPS_DIR}/NFC`);
      f.files.set(`${APPS_DIR}/Sub-GHz/subghz_remote.fap`, staleSub);
      f.files.set(`${APPS_DIR}/NFC/nfc_magic.fap`, staleNfc);
    },
    fetchOverride: async (url, init, { defaultFetch }) => {
      const s = String(url);
      const m = /^\/api\/apps\/download\/flpw-003\/([^/]+)$/.exec(s);
      if (m) downloadOrder.push(decodeURIComponent(m[1]));
      return defaultFetch(url, init);
    },
  });

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  const updateAllBtn = document.getElementById("update-all-btn");
  assert.equal(updateAllBtn.hidden, false);
  assert.equal(updateAllBtn.textContent, "Update all (2)");

  // Click Update all twice quickly — second click must be ignored while active
  updateAllBtn.focus();
  updateAllBtn.click();
  assert.equal(updateAllBtn.disabled, true);
  assert.equal(updateAllBtn.textContent, "Updating…");
  updateAllBtn.click();

  await until(() => updateAllBtn.hidden === true, "all updates completed");

  assert.deepEqual(downloadOrder, ["subghz_remote.fap", "nfc_magic.fap"]);
  assert.deepEqual(flipper.files.get(`${APPS_DIR}/Sub-GHz/subghz_remote.fap`), sample.bytes.get("subghz_remote.fap"));
  assert.deepEqual(flipper.files.get(`${APPS_DIR}/NFC/nfc_magic.fap`), sample.bytes.get("nfc_magic.fap"));
  assert.equal(document.querySelector('.status-filter-btn[data-status="updates"]').textContent, "Updates (0)");
  assert.equal(document.querySelector('.status-filter-btn[data-status="installed"]').textContent, "Installed (2)");
  assert.match(document.getElementById("a11y-announce-polite").textContent, /Updated 2 apps/i);
});

test("/apps/ auto-reconnects via FlipperConnection.tryAutoReconnect without opening port picker", async (t) => {
  let requestPortCalls = 0;
  const { document } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
    },
    knownPorts: (flipper) => [fakePort(flipper)],
    requestPortImpl: async () => {
      requestPortCalls++;
      throw new Error("requestPort must not be called during auto-reconnect");
    },
  });

  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "auto-reconnected");
  assert.equal(requestPortCalls, 0);
  assert.equal(document.getElementById("connect-status").textContent, "Auto-connected via USB.");
});

test("/apps/ surfaces actionable describePortOpenError messages on USB open failures", async (t) => {
  const securityErr = Object.assign(new Error("Access denied"), { name: "SecurityError" });
  const { document } = await openPage(t, {
    requestPortImpl: async () => ({
      async open() {
        throw securityErr;
      },
      async close() {},
    }),
  });

  document.getElementById("connect").click();
  await until(() => document.getElementById("connect-status").textContent.length > 0, "error shown");
  assert.match(document.getElementById("connect-status").textContent, /blocked access to the Flipper's USB port/i);
});

test("/apps/ falls back to GitHub Releases API when /api/apps fails and shows direct downloads with notice", async (t) => {
  const { document } = await openPage(t, {
    waitForApps: false,
    fetchOverride: async (url) => {
      const s = String(url);
      if (s === "/api/apps") {
        return Response.json({ error: "Worker rate limited" }, { status: 502 });
      }
      if (s.startsWith("https://api.github.com/repos/calvingunther66/flipware/releases")) {
        return Response.json([
          {
            tag_name: "flpw-004",
            draft: false,
            prerelease: false,
            assets: [
              {
                name: "flipper-z-f7-sdk-flpw-004.zip",
                size: 1024000,
                browser_download_url: "https://github.com/calvingunther66/flipware/releases/download/flpw-004/flipper-z-f7-sdk-flpw-004.zip",
              },
              {
                name: "subghz_remote.fap",
                size: 42000,
                browser_download_url: "https://github.com/calvingunther66/flipware/releases/download/flpw-004/subghz_remote.fap",
              },
              {
                name: "nfc_magic.fap",
                size: 68000,
                browser_download_url: "https://github.com/calvingunther66/flipware/releases/download/flpw-004/nfc_magic.fap",
              },
            ],
          },
        ]);
      }
      return new Response("not found", { status: 404 });
    },
  });

  await until(() => document.querySelectorAll(".app-row").length === 2, "fallback apps rendered");

  const status = document.getElementById("catalog-status");
  assert.match(status.textContent, /flpw-004/);
  assert.match(status.textContent, /Worker proxy/i);
  assert.ok(status.classList.contains("warn"));

  const downloads = [...document.querySelectorAll(".app-download")];
  assert.equal(
    downloads[0].getAttribute("href"),
    "https://github.com/calvingunther66/flipware/releases/download/flpw-004/subghz_remote.fap",
  );
  assert.equal(
    downloads[1].getAttribute("href"),
    "https://github.com/calvingunther66/flipware/releases/download/flpw-004/nfc_magic.fap",
  );
  assert.match(document.getElementById("sdk-download-link").getAttribute("href"), /flipper-z-f7-sdk-flpw-004\.zip/);

  // Install buttons are disabled in fallback mode with explanatory title
  const installBtn = document.querySelector('[data-action="install"]');
  assert.equal(installBtn.disabled, true);
  assert.match(installBtn.title, /Worker proxy/i);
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
      document.querySelector('[data-app-id="nfc_magic"] .app-badge-installed')?.textContent === "Installed" &&
      document.querySelector('[data-app-id="uart_terminal"] .app-badge-installed')?.textContent === "Installed",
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

test("/apps/ renders 11 category chips with counts, sorts by popular/updated/name, and shows Flipware curated badges", async (t) => {
  const bytes = enc.encode("\x7fELF-sample");
  const { window, document } = await openPage(t, {
    serial: false,
    catalogOverride: {
      apps: [
        {
          id: "subghz_remote",
          name: "Sub-GHz Remote",
          category: "Sub-GHz",
          sd_category: "Sub-GHz",
          version: "1.2",
          api_version: "88.3",
          description: "Curated remote.",
          downloads: 120,
          updated_at: 1710000000,
          curated: true,
          source: "flipware",
          file: "subghz_remote.fap",
          sha256: sha256(bytes),
        },
        {
          id: "pokemon",
          name: "Pokemon Trade Tool",
          category: "Games",
          sd_category: "Games",
          version: "2.3",
          api_version: "88.2",
          description: "Game Boy link cable trading.",
          downloads: 5000,
          updated_at: 1720000000,
          curated: false,
          source: "flipper-lab",
          file: "pokemon.fap",
          sha256: sha256(bytes),
          download_path: "/api/apps/upstream/66705c5ab4ce289ac47422b6/pokemon.fap",
        },
        {
          id: "ble_spam",
          name: "BLE Scanner",
          category: "Bluetooth",
          sd_category: "Bluetooth",
          version: "1.0",
          api_version: "88.2",
          description: "Bluetooth LE scanner.",
          downloads: 800,
          updated_at: 1730000000,
          curated: false,
          source: "flipper-lab",
          file: "ble_spam.fap",
          sha256: sha256(bytes),
          download_path: "/api/apps/upstream/678790efd9b4ee25ba4f10a8/ble_spam.fap",
        },
      ],
    },
  });

  // All 11 categories + All chip are rendered with counts
  const chips = [...document.querySelectorAll(".category-btn")];
  assert.equal(chips.length, 12);
  assert.equal(document.querySelector('.category-btn[data-category="All"] .category-count').textContent, "3");
  assert.equal(document.querySelector('.category-btn[data-category="Games"] .category-count').textContent, "1");
  assert.equal(document.querySelector('.category-btn[data-category="Bluetooth"] .category-count').textContent, "1");

  // Default sort: Most popular (downloads desc)
  assert.deepEqual(
    [...document.querySelectorAll(".app-row")].map((r) => r.dataset.appId),
    ["pokemon", "ble_spam", "subghz_remote"],
  );

  // Flipware curated badge only on curated apps
  assert.equal(document.querySelector('[data-app-id="subghz_remote"] .app-badge-curated')?.textContent, "Flipware curated");
  assert.equal(document.querySelector('[data-app-id="pokemon"] .app-badge-curated'), null);

  // Upstream download_path is used for Flipper Lab apps
  assert.equal(
    document.querySelector('[data-app-id="pokemon"] .app-download').getAttribute("href"),
    "/api/apps/upstream/66705c5ab4ce289ac47422b6/pokemon.fap",
  );

  // Sort by Recently updated
  const sortEl = document.getElementById("app-sort");
  sortEl.value = "updated";
  sortEl.dispatchEvent(new window.Event("change", { bubbles: true }));
  assert.deepEqual(
    [...document.querySelectorAll(".app-row")].map((r) => r.dataset.appId),
    ["ble_spam", "pokemon", "subghz_remote"],
  );

  // Sort by Name (A-Z)
  sortEl.value = "name";
  sortEl.dispatchEvent(new window.Event("change", { bubbles: true }));
  assert.deepEqual(
    [...document.querySelectorAll(".app-row")].map((r) => r.dataset.appId),
    ["ble_spam", "pokemon", "subghz_remote"],
  );

  // Filter by Games
  document.querySelector('.category-btn[data-category="Games"]').click();
  assert.deepEqual(
    [...document.querySelectorAll(".app-row")].map((r) => r.dataset.appId),
    ["pokemon"],
  );
});

test("/apps/ opens accessible App Detail modal, lazily hydrates screenshots from detail API, and restores focus on Escape", async (t) => {
  const bytes = enc.encode("\x7fELF-pokemon");
  const uid = "64971d4d577d519190ede5c6";
  const shot1 = "https://catalog.flipperzero.one/api/v0/application/version/assets/678790efd9b4ee25ba4f1065";
  const shot2 = "https://catalog.flipperzero.one/api/v0/application/version/assets/678790efd9b4ee25ba4f1067";
  const { window, document } = await openPage(t, {
    serial: false,
    catalogOverride: {
      apps: [
        {
          id: "pokemon",
          uid,
          name: "Pokemon Trade Tool",
          category: "Games",
          version: "2.3",
          api_version: "88.2",
          author: "KBEmbedded",
          license: "MIT",
          description: "Short description.",
          downloads: 5000,
          file: "pokemon.fap",
          sha256: sha256(bytes),
        },
      ],
    },
    fetchOverride: async (url, init, { defaultFetch }) => {
      if (String(url) === `/api/apps/detail/${uid}`) {
        return Response.json({
          uid,
          description: "Full enriched description from Flipper Lab.",
          source_url: "https://github.com/kbembedded/Flipper-Zero-Game-Boy-Pokemon-Trading",
          screenshots: [shot1, "javascript:alert(1)", shot2],
        });
      }
      return defaultFetch(url, init);
    },
  });

  const trigger = document.querySelector('[data-app-id="pokemon"] .app-detail-trigger');
  trigger.focus();
  trigger.click();

  const dialog = document.getElementById("app-detail-dialog");
  const shotsEl = document.getElementById("app-detail-screenshots");
  assert.ok(dialog.hasAttribute("open") || dialog.open, "detail dialog should be open");
  assert.equal(document.getElementById("app-detail-title").textContent, "Pokemon Trade Tool");
  assert.match(document.getElementById("app-detail-meta").textContent, /by KBEmbedded/);
  assert.match(document.getElementById("app-detail-meta").textContent, /v2\.3/);
  assert.match(document.getElementById("app-detail-meta").textContent, /MIT/);
  assert.equal(shotsEl.hidden, true, "screenshots container starts hidden when catalog omits screenshots");
  assert.equal(shotsEl.querySelectorAll("img").length, 0);

  await until(
    () => document.getElementById("app-detail-desc").textContent.includes("Full enriched description"),
    "detail enriched",
  );
  assert.equal(shotsEl.hidden, false, "screenshots container becomes visible after detail hydration");
  assert.deepEqual(
    [...shotsEl.querySelectorAll("img")].map((img) => img.getAttribute("src")),
    [shot1, shot2],
  );
  assert.equal(
    document.querySelector("#app-detail-links a")?.getAttribute("href"),
    "https://github.com/kbembedded/Flipper-Zero-Game-Boy-Pokemon-Trading",
  );

  // Press Escape -> closes modal and restores focus to triggering card button
  document.dispatchEvent(new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true }));
  assert.equal(dialog.hasAttribute("open") || dialog.open, false, "dialog should close on Escape");
  assert.equal(document.activeElement, trigger, "focus must return to triggering card button on Escape");
});

test("/apps/ renders inline curated screenshots, keeps them on empty detail response, and ignores stale detail responses", async (t) => {
  const curatedBytes = enc.encode("\x7fELF-curated");
  const upstreamBytes = enc.encode("\x7fELF-upstream");
  const curatedUid = "64971d4d577d519190ede5c1";
  const upstreamUid = "64971d4d577d519190ede5c2";
  const curatedShot = "https://catalog.flipperzero.one/api/v0/application/version/assets/678790efd9b4ee25ba4f1065";
  const staleShot = "https://catalog.flipperzero.one/api/v0/application/version/assets/678790efd9b4ee25ba4f1069";

  let resolveSlowDetail;
  const slowDetailPromise = new Promise((resolve) => {
    resolveSlowDetail = resolve;
  });

  const { document } = await openPage(t, {
    serial: false,
    catalogOverride: {
      apps: [
        {
          id: "curated_app",
          uid: curatedUid,
          name: "Curated App",
          category: "Tools",
          curated: true,
          source: "flipware",
          version: "1.0",
          api_version: "88.3",
          description: "Curated description.",
          file: "curated_app.fap",
          sha256: sha256(curatedBytes),
          screenshots: [curatedShot],
        },
        {
          id: "slow_app",
          uid: upstreamUid,
          name: "Slow App",
          category: "Games",
          version: "1.0",
          api_version: "88.3",
          description: "Slow description.",
          file: "slow_app.fap",
          sha256: sha256(upstreamBytes),
        },
      ],
    },
    fetchOverride: async (url, init, { defaultFetch }) => {
      if (String(url) === `/api/apps/detail/${curatedUid}`) {
        return Response.json({
          uid: curatedUid,
          description: "Curated enriched description.",
          screenshots: [],
        });
      }
      if (String(url) === `/api/apps/detail/${upstreamUid}`) {
        return slowDetailPromise;
      }
      return defaultFetch(url, init);
    },
  });

  const shotsEl = document.getElementById("app-detail-screenshots");

  // Open slow upstream app first, then immediately switch to curated app before slow detail resolves
  document.querySelector('[data-app-id="slow_app"] .app-detail-trigger').click();
  assert.equal(shotsEl.hidden, true);

  document.querySelector('[data-app-id="curated_app"] .app-detail-trigger').click();
  assert.equal(shotsEl.hidden, false, "inline curated screenshots render immediately");
  assert.deepEqual(
    [...shotsEl.querySelectorAll("img")].map((img) => img.getAttribute("src")),
    [curatedShot],
  );

  // Wait for curated detail enrichment with empty screenshots -> must keep inline curated screenshot
  await until(
    () => document.getElementById("app-detail-desc").textContent.includes("Curated enriched description"),
    "curated detail enriched",
  );
  assert.equal(shotsEl.hidden, false);
  assert.deepEqual(
    [...shotsEl.querySelectorAll("img")].map((img) => img.getAttribute("src")),
    [curatedShot],
  );

  // Now resolve the slow detail response for slow_app -> must NOT overwrite curated_app's modal
  resolveSlowDetail(
    Response.json({
      uid: upstreamUid,
      description: "Stale slow description.",
      screenshots: [staleShot],
    }),
  );
  await new Promise((r) => setTimeout(r, 20));
  assert.equal(document.getElementById("app-detail-desc").textContent, "Curated enriched description.");
  assert.deepEqual(
    [...shotsEl.querySelectorAll("img")].map((img) => img.getAttribute("src")),
    [curatedShot],
  );
});

test("/apps/ exposes Open on Flipper for installed apps, launches via RPC, and handles locked-app errors", async (t) => {
  const { document, flipper } = await openPage(t, {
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

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  const openBtn = document.querySelector('[data-app-id="subghz_remote"] [data-action="open"]');
  assert.ok(openBtn, "installed app should expose Open on Flipper button");
  assert.equal(openBtn.textContent, "Open on Flipper");

  openBtn.click();
  await until(
    () =>
      flipper.startedApps.length === 1 &&
      /Opened Sub-GHz Remote on Flipper/i.test(document.getElementById("a11y-announce-polite").textContent) &&
      document.getElementById("live-screen-dialog")?.hasAttribute("open"),
    "appStartRequest completed, announced, and live screen modal opened",
  );
  assert.deepEqual(flipper.startedApps, [{ name: `${APPS_DIR}/Sub-GHz/subghz_remote.fap`, args: "" }]);
  document.querySelector("#live-screen-dialog .live-modal-close").click();
  await until(() => !flipper.streaming, "live screen stream stopped");

  // Simulate another app already running on the Flipper
  flipper.opts.appStartError = "ERROR_APP_SYSTEM_LOCKED";
  document.querySelector('[data-app-id="subghz_remote"] [data-action="open"]').click();
  await until(() => document.querySelector('[data-app-id="subghz_remote"] .app-error'), "locked error rendered");
  assert.match(document.querySelector('[data-app-id="subghz_remote"] .app-error').textContent, /Another app is already running/i);
});

test("/apps/ displays degraded-mode banner when upstream is unavailable while keeping curated apps installable", async (t) => {
  const { document, flipper, sample } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
    },
    catalogOverride: {
      upstream_degraded: true,
      upstream_notice: "Official Flipper Lab catalog is temporarily unavailable. Showing Flipware-curated apps.",
    },
  });

  const status = document.getElementById("catalog-status");
  assert.ok(status.classList.contains("warn"));
  assert.match(status.textContent, /Official Flipper Lab catalog is temporarily unavailable/i);

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  const installBtn = document.querySelector('[data-app-id="nfc_magic"] [data-action="install"]');
  assert.equal(installBtn.disabled, false, "Flipware-curated apps remain installable in degraded mode");
  installBtn.click();
  await until(() => flipper.files.has(`${APPS_DIR}/NFC/nfc_magic.fap`), "curated app installed");
  assert.deepEqual(flipper.files.get(`${APPS_DIR}/NFC/nfc_magic.fap`), sample.bytes.get("nfc_magic.fap"));
});

test("/apps/ renderApps preserves focus by data-focus-key and row/toolbar fallbacks across connect, disconnect, and error", async (t) => {
  let failNextConnect = false;
  const { document, flipper } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
    },
    seedFlipper: (f, s) => {
      f.dirs.add(APPS_DIR);
      f.dirs.add(`${APPS_DIR}/Sub-GHz`);
      f.files.set(`${APPS_DIR}/Sub-GHz/subghz_remote.fap`, enc.encode("\x7fELF-old-subghz"));
      f.dirs.add(`${APPS_DIR}/GPIO`);
      f.files.set(`${APPS_DIR}/GPIO/uart_terminal.fap`, s.bytes.get("uart_terminal.fap"));
    },
    requestPortImpl: async () => {
      if (failNextConnect) {
        failNextConnect = false;
        throw new Error("Simulated USB failure");
      }
      return fakePort(flipper);
    },
  });

  // Verify deterministic data-focus-key attributes on initial row controls
  const dlLink = document.querySelector('[data-app-id="nfc_magic"] .app-download');
  const detailBtn = document.querySelector('[data-app-id="nfc_magic"] .app-detail-trigger');
  const installBtn = document.querySelector('[data-app-id="nfc_magic"] [data-action="install"]');
  assert.equal(dlLink.dataset.focusKey, "app:nfc_magic:download");
  assert.equal(detailBtn.dataset.focusKey, "app:nfc_magic:detail");
  assert.equal(installBtn.dataset.focusKey, "app:nfc_magic:install");

  // 1. Focus inside #app-list while connecting -> restores exact matching key
  dlLink.focus();
  assert.equal(document.activeElement, dlLink);
  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  assert.notEqual(document.activeElement, document.body, "connect must not drop focus to document.body");
  assert.equal(document.activeElement.dataset.focusKey, "app:nfc_magic:download");

  // Verify connected status keys (update, uninstall, open)
  assert.equal(
    document.querySelector('[data-app-id="subghz_remote"] [data-action="update"]')?.dataset.focusKey,
    "app:subghz_remote:update",
  );
  assert.equal(
    document.querySelector('[data-app-id="subghz_remote"] [data-action="uninstall"]')?.dataset.focusKey,
    "app:subghz_remote:uninstall",
  );
  assert.equal(
    document.querySelector('[data-app-id="uart_terminal"] [data-action="open"]')?.dataset.focusKey,
    "app:uart_terminal:open",
  );

  // 2. Focus enabled Install button, then disconnect -> button becomes disabled so focus falls back to same row's .app-download
  const connectedInstallBtn = document.querySelector('[data-app-id="nfc_magic"] [data-action="install"]');
  connectedInstallBtn.focus();
  assert.equal(document.activeElement, connectedInstallBtn);

  document.getElementById("disconnect").click();
  await until(() => document.getElementById("disconnect").hidden, "disconnected");

  assert.notEqual(document.activeElement, document.body, "disconnect must not drop focus to document.body");
  assert.equal(
    document.activeElement.dataset.focusKey,
    "app:nfc_magic:download",
    "disconnecting from now-disabled install button should fall back to same row download link",
  );

  // 3. Focus inside #app-list while connection errors -> restores matching key
  failNextConnect = true;
  const subDetail = document.querySelector('[data-app-id="subghz_remote"] .app-detail-trigger');
  subDetail.focus();
  assert.equal(document.activeElement, subDetail);

  document.getElementById("connect").click();
  await until(() => document.getElementById("connect-status").classList.contains("bad"), "connect error rendered");

  assert.notEqual(document.activeElement, document.body, "connect error must not drop focus to document.body");
  assert.equal(document.activeElement.dataset.focusKey, "app:subghz_remote:detail");
});

test("/apps/ renderApps leaves focus untouched on #app-search, category buttons, and status filter buttons", async (t) => {
  const { window, document } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
    },
  });

  // Search input keeps focus while filtering
  const search = document.getElementById("app-search");
  search.focus();
  search.value = "nfc";
  search.dispatchEvent(new window.Event("input", { bubbles: true }));
  assert.equal(document.activeElement, search, "typing in #app-search must keep focus on #app-search");

  search.value = "";
  search.dispatchEvent(new window.Event("input", { bubbles: true }));
  assert.equal(document.activeElement, search);

  // Category filter button keeps focus when clicked
  const nfcCategoryBtn = document.querySelector('.category-btn[data-category="NFC"]');
  nfcCategoryBtn.focus();
  nfcCategoryBtn.click();
  assert.equal(document.activeElement, nfcCategoryBtn, "clicking a category button must keep focus on that button");

  // Status filter button keeps focus when clicked (connected)
  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  const installedFilterBtn = document.querySelector('.status-filter-btn[data-status="installed"]');
  installedFilterBtn.focus();
  installedFilterBtn.click();
  assert.equal(
    document.activeElement,
    installedFilterBtn,
    "clicking a status filter button must keep focus on that button",
  );
});

test("/apps/ uninstall on installed app disables row buttons, sets aria-busy, announces progress, and survives filter round-trip", async (t) => {
  let releaseDelete;
  const deleteGate = new Promise((r) => (releaseDelete = r));
  let deleteRequests = 0;

  const { document, flipper } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
    },
    seedFlipper: (f, s) => {
      f.dirs.add(APPS_DIR);
      f.dirs.add(`${APPS_DIR}/NFC`);
      f.files.set(`${APPS_DIR}/NFC/nfc_magic.fap`, s.bytes.get("nfc_magic.fap"));
      const origHandle = f._handle.bind(f);
      f._handle = (m) => {
        if (m.content === "storageDeleteRequest") {
          deleteRequests++;
          deleteGate.then(() => origHandle(m));
          return;
        }
        return origHandle(m);
      };
    },
  });

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  const nfcRow = document.querySelector('[data-app-id="nfc_magic"]');
  const uninstallBtn = nfcRow.querySelector('[data-action="uninstall"]');
  const openBtn = nfcRow.querySelector('[data-action="open"]');
  const dlLink = nfcRow.querySelector(".app-download");
  assert.ok(uninstallBtn && openBtn && dlLink);

  uninstallBtn.focus();
  assert.equal(document.activeElement, uninstallBtn);
  uninstallBtn.click();

  await until(
    () => document.querySelector('[data-app-id="nfc_magic"] .app-uninstall-btn')?.textContent === "Uninstalling…",
    "uninstalling stage shown",
  );

  const activeUninstallBtn = document.querySelector('[data-app-id="nfc_magic"] .app-uninstall-btn');
  const activeOpenBtn = document.querySelector('[data-app-id="nfc_magic"] .app-open-btn');
  assert.equal(activeUninstallBtn.disabled, true, "uninstall button must be disabled while uninstalling");
  assert.equal(activeUninstallBtn.getAttribute("aria-busy"), "true", "uninstall button must set aria-busy=true");
  assert.equal(activeUninstallBtn.getAttribute("aria-label"), "NFC Magic: Uninstalling…");
  assert.equal(activeUninstallBtn.dataset.action, undefined);
  assert.equal(activeOpenBtn.disabled, true, "sibling Open on Flipper button must also be disabled while uninstalling");
  assert.equal(activeOpenBtn.textContent, "Open on Flipper", "sibling Open on Flipper label must remain unchanged");
  assert.equal(activeOpenBtn.getAttribute("aria-busy"), null);
  assert.equal(document.activeElement, dlLink, "focus must transfer from row button to download link");

  const polite = document.getElementById("a11y-announce-polite");
  assert.ok(polite, "polite live region must be mounted");
  assert.equal(polite.getAttribute("role"), "status");
  assert.equal(polite.textContent, "NFC Magic: Uninstalling…");

  // Filter away and back mid-uninstall -> restores disabled uninstall button with aria-busy="true"
  document.querySelector('.category-btn[data-category="Sub-GHz"]').click();
  assert.equal(document.querySelector('[data-app-id="nfc_magic"]'), null);
  document.querySelector('.category-btn[data-category="All"]').click();

  const restoredBtn = document.querySelector('[data-app-id="nfc_magic"] .app-uninstall-btn');
  assert.ok(restoredBtn, "uninstall button should be restored with matching class");
  assert.equal(restoredBtn.disabled, true);
  assert.equal(restoredBtn.getAttribute("aria-busy"), "true");
  assert.equal(restoredBtn.textContent, "Uninstalling…");
  assert.equal(restoredBtn.getAttribute("aria-label"), "NFC Magic: Uninstalling…");

  releaseDelete();
  await until(
    () => document.querySelector('[data-app-id="nfc_magic"] [data-action="install"]'),
    "nfc_magic reconciled to Install to SD",
  );

  assert.equal(deleteRequests, 1);
  assert.equal(flipper.files.has(`${APPS_DIR}/NFC/nfc_magic.fap`), false);
  const reconciledBtn = document.querySelector('[data-app-id="nfc_magic"] [data-action="install"]');
  assert.equal(reconciledBtn.getAttribute("aria-busy"), null);
  assert.match(polite.textContent, /NFC Magic uninstalled/i);
});

test("/apps/ uninstall on outdated app targets Uninstall without mutating Update, blocks duplicates, and announces queued uninstalls", async (t) => {
  const staleSubBytes = enc.encode("\x7fELF-old-subghz-remote");
  let releaseSubDelete;
  const subDeleteGate = new Promise((r) => (releaseSubDelete = r));
  const deletedPaths = [];

  const pendingFrames = new Map();
  let nextFrame = 1;
  const prevRaf = globalThis.requestAnimationFrame;
  const prevCaf = globalThis.cancelAnimationFrame;
  globalThis.requestAnimationFrame = (cb) => {
    const id = nextFrame++;
    pendingFrames.set(id, cb);
    return id;
  };
  globalThis.cancelAnimationFrame = (id) => {
    pendingFrames.delete(id);
  };
  t.after(() => {
    if (prevRaf !== undefined) globalThis.requestAnimationFrame = prevRaf;
    else delete globalThis.requestAnimationFrame;
    if (prevCaf !== undefined) globalThis.cancelAnimationFrame = prevCaf;
    else delete globalThis.cancelAnimationFrame;
  });

  const flushFrames = () => {
    const callbacks = [...pendingFrames.values()];
    pendingFrames.clear();
    for (const cb of callbacks) cb();
  };

  const { document, flipper } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
    },
    seedFlipper: (f, s) => {
      f.dirs.add(APPS_DIR);
      f.dirs.add(`${APPS_DIR}/Sub-GHz`);
      f.dirs.add(`${APPS_DIR}/NFC`);
      f.files.set(`${APPS_DIR}/Sub-GHz/subghz_remote.fap`, staleSubBytes);
      f.files.set(`${APPS_DIR}/NFC/nfc_magic.fap`, s.bytes.get("nfc_magic.fap"));
      const origHandle = f._handle.bind(f);
      f._handle = (m) => {
        if (m.content === "storageDeleteRequest") {
          const p = m.storageDeleteRequest.path;
          deletedPaths.push(p);
          if (p.endsWith("/subghz_remote.fap")) {
            subDeleteGate.then(() => origHandle(m));
            return;
          }
        }
        return origHandle(m);
      };
    },
  });

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  const subRow = document.querySelector('[data-app-id="subghz_remote"]');
  const subUninstall = subRow.querySelector('[data-action="uninstall"]');
  assert.ok(subUninstall && subRow.querySelector('[data-action="update"]'));

  // First click starts uninstall and queues an animation frame
  subUninstall.click();
  await until(() => pendingFrames.size > 0, "uninstall progress frame scheduled");

  // Second click before rAF flushes must be ignored without clearing state.progress or reconciling early
  const preFlushUninstall = document.querySelector('[data-app-id="subghz_remote"] .app-uninstall-btn');
  preFlushUninstall.click();
  assert.equal(pendingFrames.size, 1, "duplicate click must not cancel pending progress frame");

  // Focus the sibling Update button before flushing rAF to verify focus transfers from any row button
  const preFlushUpdate = document.querySelector('[data-app-id="subghz_remote"] [data-action="update"]');
  preFlushUpdate.focus();
  assert.equal(document.activeElement, preFlushUpdate);

  flushFrames();

  const busyUninstall = document.querySelector('[data-app-id="subghz_remote"] .app-uninstall-btn');
  const siblingUpdate = document.querySelector('[data-app-id="subghz_remote"] .app-install-btn');
  const subDownload = document.querySelector('[data-app-id="subghz_remote"] .app-download');
  assert.equal(busyUninstall.disabled, true);
  assert.equal(busyUninstall.getAttribute("aria-busy"), "true");
  assert.equal(busyUninstall.textContent, "Uninstalling…");
  assert.equal(busyUninstall.getAttribute("aria-label"), "Sub-GHz Remote: Uninstalling…");
  assert.equal(siblingUpdate.disabled, true, "Update button must be disabled while uninstalling outdated app");
  assert.equal(siblingUpdate.textContent, "Update", "Update button label must not be overwritten with Uninstalling…");
  assert.equal(siblingUpdate.getAttribute("aria-busy"), null);
  assert.equal(document.activeElement, subDownload, "focus must transfer from sibling Update button to download link");

  const polite = document.getElementById("a11y-announce-polite");
  assert.equal(polite.textContent, "Sub-GHz Remote: Uninstalling…");

  // Queue a second uninstall while the first is active -> polite queued announcement
  document.querySelector('[data-app-id="nfc_magic"] [data-action="uninstall"]').click();
  assert.equal(polite.textContent, "NFC Magic queued for uninstall");
  const queuedNfcBtn = document.querySelector('[data-app-id="nfc_magic"] .app-uninstall-btn');
  assert.ok(queuedNfcBtn, "queued uninstall should use .app-uninstall-btn class");
  assert.equal(queuedNfcBtn.disabled, true);
  assert.equal(queuedNfcBtn.textContent, "Queued…");

  releaseSubDelete();
  await until(
    () =>
      document.querySelector('[data-app-id="subghz_remote"] [data-action="install"]') &&
      document.querySelector('[data-app-id="nfc_magic"] [data-action="install"]'),
    "both uninstalls completed",
  );

  assert.deepEqual(deletedPaths, [`${APPS_DIR}/Sub-GHz/subghz_remote.fap`, `${APPS_DIR}/NFC/nfc_magic.fap`]);
  assert.equal(flipper.files.has(`${APPS_DIR}/Sub-GHz/subghz_remote.fap`), false);
  assert.equal(flipper.files.has(`${APPS_DIR}/NFC/nfc_magic.fap`), false);
});

test("/apps/ disconnecting mid-uninstall cancels pending animation frame and clears aria-busy", async (t) => {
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

  const { document } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
    },
    seedFlipper: (f, s) => {
      f.dirs.add(APPS_DIR);
      f.dirs.add(`${APPS_DIR}/NFC`);
      f.files.set(`${APPS_DIR}/NFC/nfc_magic.fap`, s.bytes.get("nfc_magic.fap"));
      const origHandle = f._handle.bind(f);
      let heldDeleteId = null;
      f._handle = (m) => {
        if (m.content === "storageDeleteRequest") {
          heldDeleteId = m.commandId;
          return;
        }
        if (m.content === "stopSession" && heldDeleteId !== null) {
          f._reply(heldDeleteId, undefined, { status: 1 });
          heldDeleteId = null;
        }
        return origHandle(m);
      };
    },
  });

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  document.querySelector('[data-app-id="nfc_magic"] [data-action="uninstall"]').click();
  await until(() => pendingFrames.size > 0, "queued uninstall animation frame");

  const disconnectBtn = document.getElementById("disconnect");
  disconnectBtn.disabled = false;
  disconnectBtn.click();
  await until(() => document.getElementById("connect").hidden === false, "disconnected");

  assert.equal(pendingFrames.size, 0, "pending uninstall animation frame must be cancelled on disconnect");
  assert.ok(cancelledFrames.length >= 1, "cancelAnimationFrame must be called on disconnect");
  const rebuiltBtn = document.querySelector('[data-app-id="nfc_magic"] .app-install-btn');
  assert.equal(rebuiltBtn.textContent, "Install to SD");
  assert.equal(rebuiltBtn.getAttribute("aria-busy"), null, "aria-busy must be cleared after disconnect rebuild");

  await until(() => document.querySelector('[data-app-id="nfc_magic"] .app-error'), "aborted uninstall settled");
  assert.equal(pendingFrames.size, 0, "no stale progress frames scheduled after disconnect");
});

test("/apps/ #app-detail-dialog mounts modal live regions, announces modal actions, surfaces errors once via role=alert, and restores on close", async (t) => {
  const { window, document, flipper } = await openPage(t, {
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

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  const errEl = document.getElementById("app-detail-error");
  assert.equal(errEl.getAttribute("role"), "alert", "#app-detail-error must carry role=alert");

  // Open detail modal for installed app
  const trigger = document.querySelector('[data-app-id="subghz_remote"] .app-detail-trigger');
  trigger.focus();
  trigger.click();

  const dialog = document.getElementById("app-detail-dialog");
  assert.ok(dialog.hasAttribute("open") || dialog.open, "detail dialog should open");

  const modalPolite = dialog.querySelector('[data-a11y-announce="polite"]');
  const modalAssertive = dialog.querySelector('[data-a11y-announce="assertive"]');
  assert.ok(modalPolite, "modal polite live region mounted inside #app-detail-dialog");
  assert.ok(modalAssertive, "modal assertive live region mounted inside #app-detail-dialog");
  assert.equal(modalPolite.getAttribute("role"), "status");
  assert.equal(modalPolite.getAttribute("aria-live"), "polite");
  assert.equal(modalAssertive.getAttribute("role"), "alert");
  assert.equal(modalAssertive.getAttribute("aria-live"), "assertive");

  // Trigger launch from inside modal -> polite announcement routes to modal polite region and auto-opens live screen modal
  const modalOpenBtn = dialog.querySelector('#app-detail-actions [data-action="open"]');
  assert.ok(modalOpenBtn, "modal exposes Open on Flipper button");
  modalOpenBtn.click();
  await until(
    () =>
      /Opened Sub-GHz Remote on Flipper/i.test(modalPolite.textContent) &&
      document.getElementById("live-screen-dialog")?.hasAttribute("open"),
    "launch announced in modal polite live region and live screen modal opened",
  );
  document.querySelector("#live-screen-dialog .live-modal-close").click();
  await until(
    () => !flipper.streaming && !document.getElementById("live-screen-dialog")?.hasAttribute("open"),
    "live screen modal closed before testing detail modal error",
  );

  // Trigger launch failure while modal is open -> rendered in #app-detail-error (role="alert") ONLY, not duplicated in modalAssertive
  flipper.opts.appStartError = "ERROR_APP_SYSTEM_LOCKED";
  dialog.querySelector('#app-detail-actions [data-action="open"]').click();
  await until(() => !errEl.hidden && /Another app is already running/i.test(errEl.textContent), "modal error shown");
  assert.equal(
    modalAssertive.textContent,
    "",
    "modal-displayed error must not be duplicated into modal assertive live region",
  );

  // Close modal via Escape -> cleans up modal regions and restores focus + document.body routing
  document.dispatchEvent(new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true }));
  assert.equal(dialog.hasAttribute("open") || dialog.open, false);
  assert.equal(dialog.querySelector('[data-a11y-announce="polite"]'), null);
  assert.equal(dialog.querySelector('[data-a11y-announce="assertive"]'), null);
  assert.equal(document.activeElement, trigger);

  // Triggering a launch failure with modal closed announces via document.body assertive region
  document.querySelector('[data-app-id="subghz_remote"] [data-action="open"]').click();
  await until(
    () => /Another app is already running/i.test(document.getElementById("a11y-announce-assertive")?.textContent || ""),
    "closed-modal error announced via document.body assertive region",
  );
});

test("/apps/ sets app-specific aria-label on rendered, patched, and modal Install to SD buttons", async (t) => {
  const { document } = await openPage(t, {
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

  // 1. Rendered catalog rows (disconnected / disabled) expose Install to SD: <appName>
  const initialButtons = [...document.querySelectorAll(".app-install-btn")];
  assert.deepEqual(
    initialButtons.map((b) => [b.textContent, b.getAttribute("aria-label"), b.disabled]),
    [
      ["Install to SD", "Install to SD: Sub-GHz Remote", true],
      ["Install to SD", "Install to SD: NFC Magic", true],
      ["Install to SD", "Install to SD: UART Terminal", true],
    ],
  );

  // 2. Detail modal Install to SD button exposes the same aria-label
  document.querySelector('[data-app-id="nfc_magic"] .app-detail-trigger').click();
  const modalInstallBtn = document.querySelector("#app-detail-actions .app-install-btn");
  assert.ok(modalInstallBtn, "detail modal should render Install to SD button");
  assert.equal(modalInstallBtn.textContent, "Install to SD");
  assert.equal(modalInstallBtn.getAttribute("aria-label"), "Install to SD: NFC Magic");

  // 3. Connect and uninstall Sub-GHz Remote -> patchAppRow rebuilds Install to SD with aria-label
  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  const nfcConnectedBtn = document.querySelector('[data-app-id="nfc_magic"] .app-install-btn');
  assert.equal(nfcConnectedBtn.disabled, false);
  assert.equal(nfcConnectedBtn.textContent, "Install to SD");
  assert.equal(nfcConnectedBtn.getAttribute("aria-label"), "Install to SD: NFC Magic");

  document.querySelector('[data-app-id="subghz_remote"] [data-action="uninstall"]').click();
  await until(
    () => document.querySelector('[data-app-id="subghz_remote"] [data-action="install"]'),
    "subghz_remote patched back to Install to SD",
  );
  const patchedBtn = document.querySelector('[data-app-id="subghz_remote"] .app-install-btn');
  assert.equal(patchedBtn.textContent, "Install to SD");
  assert.equal(patchedBtn.getAttribute("aria-label"), "Install to SD: Sub-GHz Remote");
});

test("/apps/ omits aria-label on Install to SD button when app name, id, and file are empty", async (t) => {
  const { document } = await openPage(t, {
    catalogOverride: {
      apps: [
        {
          id: "",
          name: "",
          category: "Misc",
          sd_category: "Misc",
          version: "1.0",
          api_version: "88.3",
          description: "Nameless test entry.",
          file: "",
        },
      ],
    },
  });

  const btn = document.querySelector(".app-install-btn");
  assert.ok(btn, "install button should render for nameless entry");
  assert.equal(btn.textContent, "Install to SD");
  assert.equal(btn.getAttribute("aria-label"), null);
});

test("/apps/ hydrates initial filters from URL, syncs changes, omits defaults, and preserves unrelated params", async (t) => {
  const { window, document } = await openPage(t, {
    url: "https://flipware-fw.dev/apps/?category=NFC&q=magic&sort=name&utm_source=docs#top",
    expectedAppCount: 1,
  });

  // Initial controls and rendered list hydrated from URL
  assert.equal(document.getElementById("app-search").value, "magic");
  assert.equal(document.getElementById("app-sort").value, "name");
  const nfcBtn = document.querySelector('.category-btn[data-category="NFC"]');
  assert.equal(nfcBtn.classList.contains("active"), true);
  assert.equal(nfcBtn.getAttribute("aria-pressed"), "true");
  assert.deepEqual(
    [...document.querySelectorAll(".app-row")].map((r) => r.dataset.appId),
    ["nfc_magic"],
  );

  // Reset filters to defaults -> default params omitted, unrelated utm_source and hash preserved
  const search = document.getElementById("app-search");
  search.value = "";
  search.dispatchEvent(new window.Event("input", { bubbles: true }));
  document.querySelector('.category-btn[data-category="All"]').click();
  const sort = document.getElementById("app-sort");
  sort.value = "popular";
  sort.dispatchEvent(new window.Event("change", { bubbles: true }));

  assert.equal(window.location.search, "?utm_source=docs");
  assert.equal(window.location.hash, "#top");
  assert.equal(document.querySelectorAll(".app-row").length, 3);

  // Applying non-default filters writes them back while preserving utm_source
  document.querySelector('.category-btn[data-category="GPIO"]').click();
  search.value = "uart";
  search.dispatchEvent(new window.Event("input", { bubbles: true }));
  sort.value = "updated";
  sort.dispatchEvent(new window.Event("change", { bubbles: true }));

  const params = new URLSearchParams(window.location.search);
  assert.equal(params.get("category"), "GPIO");
  assert.equal(params.get("q"), "uart");
  assert.equal(params.get("sort"), "updated");
  assert.equal(params.get("utm_source"), "docs");
  assert.equal(params.has("status"), false);
  assert.equal(params.has("app"), false);
});

test("/apps/ deep-links ?app= modal on load, syncs ?app= on open/close, and ignores unknown ?app= IDs", async (t) => {
  const { window, document } = await openPage(t, {
    url: "https://flipware-fw.dev/apps/?app=nfc_magic",
  });

  const dialog = document.getElementById("app-detail-dialog");
  assert.equal(dialog.hasAttribute("open"), true, "deep-linked ?app= should open detail dialog");
  assert.equal(document.getElementById("app-detail-title").textContent, "NFC Magic");
  assert.equal(new URLSearchParams(window.location.search).get("app"), "nfc_magic");

  // Closing modal removes ?app= from URL
  document.getElementById("app-detail-close").click();
  assert.equal(dialog.hasAttribute("open"), false);
  assert.equal(window.location.search, "");

  // Clicking another app opens modal and writes ?app=
  document.querySelector('[data-app-id="subghz_remote"] .app-detail-trigger').click();
  assert.equal(dialog.hasAttribute("open"), true);
  assert.equal(new URLSearchParams(window.location.search).get("app"), "subghz_remote");

  // Unknown ?app= ID on load does not throw or open an empty modal
  const { document: docUnknown } = await openPage(t, {
    url: "https://flipware-fw.dev/apps/?app=does_not_exist",
  });
  const unknownDialog = docUnknown.getElementById("app-detail-dialog");
  assert.equal(unknownDialog.hasAttribute("open"), false, "unknown ?app= must not open modal");
  assert.equal(docUnknown.querySelectorAll(".app-row").length, 3);
});

test("/apps/ handles popstate transitions for filters and detail modal", async (t) => {
  const { window, document } = await openPage(t);
  const dialog = document.getElementById("app-detail-dialog");

  // Navigate to filtered view + open modal via popstate
  window.history.pushState(null, "", "/apps/?category=Sub-GHz&q=remote&sort=name&app=subghz_remote");
  window.dispatchEvent(new window.PopStateEvent("popstate"));

  assert.equal(document.getElementById("app-search").value, "remote");
  assert.equal(document.getElementById("app-sort").value, "name");
  assert.equal(document.querySelector('.category-btn[data-category="Sub-GHz"]').classList.contains("active"), true);
  assert.deepEqual(
    [...document.querySelectorAll(".app-row")].map((r) => r.dataset.appId),
    ["subghz_remote"],
  );
  assert.equal(dialog.hasAttribute("open"), true);
  assert.equal(document.getElementById("app-detail-title").textContent, "Sub-GHz Remote");

  // Switch open modal to another app via popstate
  window.history.pushState(null, "", "/apps/?app=nfc_magic");
  window.dispatchEvent(new window.PopStateEvent("popstate"));

  assert.equal(document.getElementById("app-search").value, "");
  assert.equal(document.querySelector('.category-btn[data-category="All"]').classList.contains("active"), true);
  assert.equal(document.querySelectorAll(".app-row").length, 3);
  assert.equal(dialog.hasAttribute("open"), true);
  assert.equal(document.getElementById("app-detail-title").textContent, "NFC Magic");

  // Navigate back to clean /apps/ via popstate -> closes modal
  window.history.pushState(null, "", "/apps/");
  window.dispatchEvent(new window.PopStateEvent("popstate"));

  assert.equal(dialog.hasAttribute("open"), false);
  assert.equal(document.querySelectorAll(".app-row").length, 3);
});

test("/apps/ ignores unknown params, defers ?status= until Flipper connects, clears ?status= on disconnect, and tolerates restricted history", async (t) => {
  // Unknown category/sort/status fall back cleanly to defaults
  const { document: fallbackDoc } = await openPage(t, {
    url: "https://flipware-fw.dev/apps/?category=NotACategory&sort=invalid&status=bogus",
  });
  assert.equal(fallbackDoc.getElementById("app-sort").value, "popular");
  assert.equal(fallbackDoc.querySelector('.category-btn[data-category="All"]').classList.contains("active"), true);
  assert.equal(fallbackDoc.querySelectorAll(".app-row").length, 3);

  // ?status=installed is ignored while disconnected so visitors see all apps, then applies on connect and clears on disconnect
  const { window, document } = await openPage(t, {
    url: "https://flipware-fw.dev/apps/?status=installed",
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
    },
    seedFlipper: (f, s) => {
      f.dirs.add(APPS_DIR);
      f.dirs.add(`${APPS_DIR}/NFC`);
      f.files.set(`${APPS_DIR}/NFC/nfc_magic.fap`, s.bytes.get("nfc_magic.fap"));
    },
  });

  // Disconnected: all 3 apps are shown instead of an empty list
  assert.equal(document.querySelectorAll(".app-row").length, 3);

  // Connect Flipper -> deferred ?status=installed activates automatically
  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");
  assert.deepEqual(
    [...document.querySelectorAll(".app-row")].map((r) => r.dataset.appId),
    ["nfc_magic"],
  );
  assert.equal(new URLSearchParams(window.location.search).get("status"), "installed");

  // Switch status to all -> omits ?status=
  document.querySelector('.status-filter-btn[data-status="all"]').click();
  assert.equal(new URLSearchParams(window.location.search).has("status"), false);

  // Switch back to installed, then disconnect -> clearSessionState removes ?status=
  document.querySelector('.status-filter-btn[data-status="installed"]').click();
  assert.equal(new URLSearchParams(window.location.search).get("status"), "installed");

  document.getElementById("disconnect").click();
  await until(() => document.getElementById("connect").hidden === false, "disconnected");
  assert.equal(new URLSearchParams(window.location.search).has("status"), false);
  assert.equal(document.querySelectorAll(".app-row").length, 3);

  // Restricted browser where history.replaceState throws does not break filter/modal actions
  window.history.replaceState = () => {
    throw new Error("SecurityError");
  };
  document.querySelector('.category-btn[data-category="NFC"]').click();
  assert.deepEqual(
    [...document.querySelectorAll(".app-row")].map((r) => r.dataset.appId),
    ["nfc_magic"],
  );
  document.querySelector('[data-app-id="nfc_magic"] .app-detail-trigger').click();
  assert.equal(document.getElementById("app-detail-dialog").hasAttribute("open"), true);
});

test("/apps/ detail modal Copy link copies shareable ?app= URL and handles clipboard errors", async (t) => {
  const { window, document } = await openPage(t, {
    url: "https://flipware-fw.dev/apps/?category=NFC&utm_source=docs",
    expectedAppCount: 1,
  });

  const copied = [];
  let failCopy = false;
  Object.defineProperty(window.navigator, "clipboard", {
    value: {
      writeText: async (text) => {
        if (failCopy) throw new Error("NotAllowedError");
        copied.push(text);
      },
    },
    configurable: true,
  });

  document.querySelector('[data-app-id="nfc_magic"] .app-detail-trigger').click();
  const copyBtn = document.getElementById("app-detail-copy-link");
  const live = document.getElementById("app-detail-copy-status");
  assert.ok(copyBtn, "Copy link button rendered in #app-detail-actions");
  assert.ok(live, "polite live region exists in #app-detail-dialog");
  assert.equal(live.getAttribute("role"), "status");
  assert.equal(live.getAttribute("aria-live"), "polite");
  assert.equal(copyBtn.getAttribute("aria-label"), "Copy link to NFC Magic");

  copyBtn.click();
  await until(() => copyBtn.textContent === "Copied", "copy link succeeded");
  assert.deepEqual(copied, ["https://flipware-fw.dev/apps/?app=nfc_magic"]);
  assert.match(live.textContent, /Link to NFC Magic copied to clipboard/i);

  // Rejected clipboard write announces failure and restores button label
  failCopy = true;
  copyBtn.click();
  await until(() => /Copy failed/i.test(live.textContent), "copy failure announced");
  assert.equal(copyBtn.textContent, "Copy link");

  // Missing clipboard API announces failure gracefully
  Object.defineProperty(window.navigator, "clipboard", {
    value: undefined,
    configurable: true,
  });
  live.textContent = "";
  copyBtn.click();
  assert.match(live.textContent, /Copy failed/i);
});

test("/apps/ detail modal preserves focus across action rebuilds during install and launch", async (t) => {
  let releaseDownload;
  const downloadGate = new Promise((r) => (releaseDownload = r));
  let releaseStartApp;
  const startAppGate = new Promise((r) => (releaseStartApp = r));

  const { document } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
    },
    seedFlipper: (f) => {
      const origHandle = f._handle.bind(f);
      f._handle = (m) => {
        if (m.content === "appStartRequest") {
          startAppGate.then(() => origHandle(m));
          return;
        }
        return origHandle(m);
      };
    },
    fetchOverride: async (url, init, { defaultFetch }) => {
      if (String(url) === "/api/apps/download/flpw-003/nfc_magic.fap") {
        await downloadGate;
      }
      return defaultFetch(url, init);
    },
  });

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  // Start installing nfc_magic so the queue is busy and subghz_remote will enter the Queued… state
  document.querySelector('[data-app-id="nfc_magic"] [data-action="install"]').click();

  const trigger = document.querySelector('[data-app-id="subghz_remote"] .app-detail-trigger');
  trigger.focus();
  trigger.click();

  const dialog = document.getElementById("app-detail-dialog");
  assert.ok(dialog.hasAttribute("open") || dialog.open, "detail dialog should open");

  // Modal download link exposes a deterministic data-focus-key
  const modalDownload = document.querySelector("#app-detail-actions .app-detail-download");
  assert.ok(modalDownload, "modal should render .app-detail-download");
  assert.equal(modalDownload.dataset.focusKey, "detail:subghz_remote:download");

  // Focusing Install to SD and clicking it queues the app (disabling the button) -> focus transfers to .app-detail-download
  const modalInstall = document.querySelector('#app-detail-actions [data-action="install"]');
  assert.ok(modalInstall && !modalInstall.disabled, "Install to SD should be enabled");
  modalInstall.focus();
  assert.equal(document.activeElement, modalInstall);
  modalInstall.click();

  const queuedBtn = document.querySelector("#app-detail-actions .app-install-btn");
  assert.equal(queuedBtn?.disabled, true, "modal install button should enter disabled Queued… state");
  assert.equal(queuedBtn?.textContent, "Queued…");
  const rebuiltDownload = document.querySelector("#app-detail-actions .app-detail-download");
  assert.equal(
    document.activeElement,
    rebuiltDownload,
    "focus must move to .app-detail-download instead of document.body when modal install button disables",
  );

  // When install finishes while focus is on .app-detail-download, focus stays on the rebuilt .app-detail-download
  releaseDownload();
  await until(
    () => document.querySelector('#app-detail-actions [data-action="open"]'),
    "modal actions reconciled to installed state",
  );
  const postInstallDownload = document.querySelector("#app-detail-actions .app-detail-download");
  assert.equal(
    document.activeElement,
    postInstallDownload,
    "focus on .app-detail-download must survive modal action rebuild by data-focus-key",
  );

  // Focusing Open on Flipper and launching disables the button -> focus transfers to .app-detail-download
  const modalOpen = document.querySelector('#app-detail-actions [data-action="open"]');
  modalOpen.focus();
  assert.equal(document.activeElement, modalOpen);
  modalOpen.click();

  const duringLaunchDownload = document.querySelector("#app-detail-actions .app-detail-download");
  assert.equal(
    document.activeElement,
    duringLaunchDownload,
    "focus must transfer to .app-detail-download while Open on Flipper is disabled during launch",
  );

  // Move focus outside #app-detail-actions (to #app-detail-desc) and finish launch ->
  // action rebuild preserves #app-detail-desc as opener, then auto-opened remote modal takes focus
  // and returns it cleanly to #app-detail-desc on close.
  const descEl = document.getElementById("app-detail-desc");
  descEl.focus();
  assert.equal(document.activeElement, descEl);
  releaseStartApp();
  await until(
    () =>
      document.querySelector('#app-detail-actions [data-action="open"]')?.disabled === false &&
      document.getElementById("live-screen-dialog")?.hasAttribute("open"),
    "launch finished, modal actions re-enabled, and live screen modal auto-opened",
  );
  const liveDialog = document.getElementById("live-screen-dialog");
  assert.equal(
    document.activeElement,
    liveDialog.querySelector(".live-modal-close"),
    "focus should move into the auto-opened live screen modal",
  );
  liveDialog.querySelector(".live-modal-close").click();
  await until(() => !liveDialog.hasAttribute("open"), "live screen modal closed");
  assert.equal(
    document.activeElement,
    descEl,
    "closing the auto-opened live screen modal must return focus cleanly to #app-detail-desc",
  );
});

test("/apps/ detail modal restores focus across in-place sort, detached trigger data-focus-key, and toolbar fallback", async (t) => {
  const { window, document } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
    },
  });

  const dialog = document.getElementById("app-detail-dialog");
  const originalTrigger = document.querySelector('[data-app-id="nfc_magic"] .app-detail-trigger');
  originalTrigger.focus();
  originalTrigger.click();
  assert.ok(dialog.hasAttribute("open") || dialog.open, "detail dialog should open");

  // Sorting reconciles rows in place while modal is open; closing restores focus to the trigger
  const sortEl = document.getElementById("app-sort");
  sortEl.value = "name";
  sortEl.dispatchEvent(new window.Event("change", { bubbles: true }));
  assert.equal(originalTrigger.isConnected, true, "in-place sort keeps original trigger connected");

  document.getElementById("app-detail-close").click();
  assert.equal(dialog.hasAttribute("open") || dialog.open, false, "detail dialog should close");
  assert.equal(
    document.activeElement,
    originalTrigger,
    "closing modal after in-place sort must restore focus to app:nfc_magic:detail trigger",
  );

  // Re-open the modal (verifies dialog.hidden was cleared) and filter out nfc_magic while open
  originalTrigger.click();
  assert.ok(dialog.hasAttribute("open") || dialog.open, "detail dialog should re-open cleanly");
  assert.equal(dialog.hidden, false, "re-opened dialog must not remain hidden");

  document.querySelector('.category-btn[data-category="Sub-GHz"]').click();
  assert.equal(document.querySelector('[data-app-id="nfc_magic"]'), null, "nfc_magic filtered out");

  // Close with Escape -> falls back to #app-search (since status bar is hidden while disconnected)
  document.dispatchEvent(new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true }));
  assert.equal(dialog.hasAttribute("open") || dialog.open, false, "detail dialog should close on Escape");
  assert.equal(
    document.activeElement,
    document.getElementById("app-search"),
    "closing modal when trigger app is filtered out must fall back to appToolbarFallbacks()",
  );

  // If the trigger node is detached and replaced by a new node with the same data-focus-key,
  // closing the modal restores focus to the replacement via data-focus-key
  document.querySelector('.category-btn[data-category="All"]').click();
  originalTrigger.focus();
  originalTrigger.click();
  assert.ok(dialog.hasAttribute("open") || dialog.open, "detail dialog should open before trigger replacement");
  const replacementTrigger = originalTrigger.cloneNode(true);
  originalTrigger.replaceWith(replacementTrigger);
  assert.equal(originalTrigger.isConnected, false, "original trigger must be detached after replacement");

  document.getElementById("app-detail-close").click();
  assert.equal(dialog.hasAttribute("open") || dialog.open, false, "detail dialog should close");
  assert.equal(
    document.activeElement,
    replacementTrigger,
    "closing modal when trigger is detached must restore focus by data-focus-key",
  );
});

test("/apps/ reuses cached .app-row DOM nodes across filter, sort, search, connect, disconnect, and detached re-mount", async (t) => {
  const { window, document } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
    },
    seedFlipper: (f, s) => {
      f.dirs.add(APPS_DIR);
      f.dirs.add(`${APPS_DIR}/NFC`);
      f.files.set(`${APPS_DIR}/NFC/nfc_magic.fap`, s.bytes.get("nfc_magic.fap"));
    },
  });

  const subRow = document.querySelector('[data-app-id="subghz_remote"]');
  const nfcRow = document.querySelector('[data-app-id="nfc_magic"]');
  const uartRow = document.querySelector('[data-app-id="uart_terminal"]');
  assert.ok(subRow && nfcRow && uartRow);

  // 1. Sort change reorders in place without recreating rows
  const sortEl = document.getElementById("app-sort");
  sortEl.value = "name";
  sortEl.dispatchEvent(new window.Event("change", { bubbles: true }));
  assert.deepEqual(
    [...document.querySelectorAll(".app-row")],
    [nfcRow, subRow, uartRow],
    "sort must reuse exact .app-row DOM nodes",
  );

  // 2. Category filter detaches unmatched rows and re-mounts the same nodes when cleared
  document.querySelector('.category-btn[data-category="NFC"]').click();
  assert.deepEqual([...document.querySelectorAll(".app-row")], [nfcRow]);
  document.querySelector('.category-btn[data-category="All"]').click();
  assert.deepEqual([...document.querySelectorAll(".app-row")], [nfcRow, subRow, uartRow]);

  // 3. Search reuses cached rows
  const search = document.getElementById("app-search");
  search.value = "uart";
  search.dispatchEvent(new window.Event("input", { bubbles: true }));
  await until(() => document.querySelectorAll(".app-row").length === 1, "debounced search rendered");
  assert.equal(document.querySelector('[data-app-id="uart_terminal"]'), uartRow);
  search.value = "";
  search.dispatchEvent(new window.Event("input", { bubbles: true }));
  await until(() => document.querySelectorAll(".app-row").length === 3, "cleared search rendered");
  assert.deepEqual([...document.querySelectorAll(".app-row")], [nfcRow, subRow, uartRow]);

  // 4. Connect patches mounted rows in place (same node identity, updated badges & actions)
  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");
  assert.equal(document.querySelector('[data-app-id="nfc_magic"]'), nfcRow);
  assert.equal(document.querySelector('[data-app-id="subghz_remote"]'), subRow);
  assert.equal(document.querySelector('[data-app-id="uart_terminal"]'), uartRow);
  assert.equal(nfcRow.querySelector(".app-badge-installed")?.textContent, "Installed");
  assert.ok(nfcRow.querySelector('[data-action="uninstall"]'));
  assert.equal(subRow.querySelector('[data-action="install"]')?.disabled, false);

  // 5. Row detached by reconcileRowAfterAction is patched when it re-enters view
  document.querySelector('.status-filter-btn[data-status="installed"]').click();
  assert.deepEqual([...document.querySelectorAll(".app-row")], [nfcRow]);
  nfcRow.querySelector('[data-action="uninstall"]').click();
  await until(() => document.querySelectorAll(".app-row").length === 0, "nfc_magic detached after uninstall");
  document.querySelector('.status-filter-btn[data-status="all"]').click();
  assert.deepEqual([...document.querySelectorAll(".app-row")], [nfcRow, subRow, uartRow]);
  assert.equal(nfcRow.querySelector(".app-badge-installed"), null, "re-mounted row must clear Installed badge");
  assert.ok(nfcRow.querySelector('[data-action="install"]'), "re-mounted row must restore Install button");

  // 6. Disconnect patches mounted rows in place
  document.getElementById("disconnect").click();
  await until(() => document.getElementById("disconnect").hidden, "disconnected");
  assert.equal(document.querySelector('[data-app-id="nfc_magic"]'), nfcRow);
  assert.equal(document.querySelector('[data-app-id="subghz_remote"]'), subRow);
  assert.equal(document.querySelector('[data-app-id="uart_terminal"]'), uartRow);
  assert.equal(nfcRow.querySelector('[data-action="install"]')?.disabled, true);
});

test("/apps/ debounces #app-search input, cancels pending timer on immediate filter/sort, preserves focus, and keeps 300ms polite announcement delay", async (t) => {
  const { window, document } = await openPage(t);

  const appList = document.getElementById("app-list");
  let listMutations = 0;
  const observer = new window.MutationObserver(() => {
    listMutations++;
  });
  observer.observe(appList, { childList: true });
  t.after(() => observer.disconnect());

  // Rapid typing must coalesce into a single debounced DOM update after ~100ms
  const search = document.getElementById("app-search");
  search.focus();
  for (const val of ["n", "nf", "nfc"]) {
    search.value = val;
    search.dispatchEvent(new window.Event("input", { bubbles: true }));
  }

  // Immediately after typing, list has not yet re-rendered and focus remains in search
  assert.equal(document.querySelectorAll(".app-row").length, 3, "debounced search must not render synchronously");
  assert.equal(listMutations, 0);
  assert.equal(document.activeElement, search);

  // Wait for 100ms search debounce (plus margin); list updates once, polite announcement still pending (~200ms remaining)
  await until(() => document.querySelectorAll(".app-row").length === 1, "coalesced search rendered");
  assert.equal(listMutations, 1, "rapid keystrokes must coalesce into a single list mutation");
  assert.equal(document.querySelector('[data-app-id="nfc_magic"]')?.dataset.appId, "nfc_magic");

  const polite = document.getElementById("a11y-announce-polite");
  assert.ok(polite);
  assert.equal(polite.textContent, "", "polite announcement must still wait for total ~300ms delay");

  await new Promise((r) => setTimeout(r, 250));
  assert.match(polite.textContent, /Showing 1 app.*nfc/i);

  // Typing and immediately clicking a category button must cancel the pending debounce timer and render with latest query
  listMutations = 0;
  search.value = "sub";
  search.dispatchEvent(new window.Event("input", { bubbles: true }));
  document.querySelector('.category-btn[data-category="Sub-GHz"]').click();
  assert.deepEqual(
    [...document.querySelectorAll(".app-row")].map((r) => r.dataset.appId),
    ["subghz_remote"],
    "immediate category click must render immediately using latest state.query",
  );
  // Flush the MutationObserver microtask from the immediate click before waiting
  await Promise.resolve();
  const mutationsAfterClick = listMutations;
  assert.equal(mutationsAfterClick, 1, "immediate category click should produce one list mutation");

  // Wait past the 100ms debounce window to confirm no duplicate stale timer fires
  await new Promise((r) => setTimeout(r, 150));
  assert.equal(listMutations, mutationsAfterClick, "cancelled search timer must not trigger a second render");

  // Preserves data-focus-key when sorting while focus is inside #app-list
  document.querySelector('.category-btn[data-category="All"]').click();
  search.value = "";
  search.dispatchEvent(new window.Event("input", { bubbles: true }));
  await until(() => document.querySelectorAll(".app-row").length === 3, "all rows restored");

  const detailBtn = document.querySelector('[data-app-id="uart_terminal"] .app-detail-trigger');
  detailBtn.focus();
  assert.equal(document.activeElement, detailBtn);

  const sortEl = document.getElementById("app-sort");
  sortEl.value = "name";
  sortEl.dispatchEvent(new window.Event("change", { bubbles: true }));
  assert.equal(document.activeElement, detailBtn, "focus must stay on same data-focus-key control after in-place sort");
});

test("/apps/ #live-screen-btn toggles on connect/disconnect, opens remote modal, and transfers focus on disconnect", async (t) => {
  const { document, flipper, canvasOps } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
    },
  });

  const liveBtn = document.getElementById("live-screen-btn");
  assert.ok(liveBtn, "#live-screen-btn should exist in .device-bar-actions");
  assert.equal(liveBtn.hidden, true, "#live-screen-btn hidden while disconnected");

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");
  assert.equal(flipper.streaming, false, "must not auto-stream on connect");
  assert.equal(liveBtn.hidden, false, "#live-screen-btn visible when connected");
  assert.equal(liveBtn.disabled, false, "#live-screen-btn enabled when connected and idle");

  liveBtn.focus();
  liveBtn.click();
  await until(() => flipper.streaming && canvasOps.putImageData.length >= 1, "stream started on modal open");
  const liveDialog = document.getElementById("live-screen-dialog");
  assert.equal(liveDialog.hasAttribute("open"), true, "live screen modal opened");

  liveDialog.querySelector(".live-modal-close").click();
  await until(() => !flipper.streaming && !liveDialog.hasAttribute("open"), "stream stopped on modal close");
  assert.equal(document.activeElement, liveBtn, "focus returns to #live-screen-btn on modal close");

  // Disconnecting while #live-screen-btn is focused transfers focus to #connect
  liveBtn.focus();
  assert.equal(document.activeElement, liveBtn);
  document.getElementById("disconnect").click();
  await until(() => document.getElementById("connect").hidden === false, "disconnected");
  assert.equal(liveBtn.hidden, true, "#live-screen-btn hidden after disconnect");
  assert.equal(document.activeElement, document.getElementById("connect"), "focus transferred from #live-screen-btn to #connect");
});

test("/apps/ launchApp auto-opens live screen modal and restores focus to triggering control or #live-screen-btn", async (t) => {
  const { document, flipper, canvasOps } = await openPage(t, {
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

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  // Click Open on Flipper without prior focus -> opener falls back to #live-screen-btn
  const openBtn = document.querySelector('[data-app-id="subghz_remote"] [data-action="open"]');
  openBtn.click();
  await until(
    () =>
      flipper.startedApps.length === 1 &&
      flipper.streaming &&
      canvasOps.putImageData.length >= 1 &&
      document.getElementById("live-screen-dialog")?.hasAttribute("open"),
    "launch auto-opened live screen modal and started stream",
  );
  const liveDialog = document.getElementById("live-screen-dialog");
  assert.equal(document.activeElement, liveDialog.querySelector(".live-modal-close"));

  liveDialog.querySelector(".live-modal-close").click();
  await until(() => !flipper.streaming && !liveDialog.hasAttribute("open"), "live screen modal closed");
  assert.equal(
    document.activeElement,
    document.getElementById("live-screen-btn"),
    "focus falls back to #live-screen-btn when opener was document.body",
  );

  // Focusing Open on Flipper before launch transfers focus to .app-download during launch; closing returns focus there
  const openBtn2 = document.querySelector('[data-app-id="subghz_remote"] [data-action="open"]');
  openBtn2.focus();
  openBtn2.click();
  await until(
    () => flipper.startedApps.length === 2 && flipper.streaming && liveDialog.hasAttribute("open"),
    "second launch auto-opened live screen modal",
  );
  liveDialog.querySelector(".live-modal-close").click();
  await until(() => !flipper.streaming && !liveDialog.hasAttribute("open"), "live screen modal closed again");
  assert.equal(
    document.activeElement,
    document.querySelector('[data-app-id="subghz_remote"] .app-download'),
    "focus returns to the row control that held focus when remote modal opened",
  );
});

test("/apps/ Escape over stacked #app-detail-dialog closes only #live-screen-dialog, and disconnect cleans up focus", async (t) => {
  const { window, document, flipper } = await openPage(t, {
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

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  const detailTrigger = document.querySelector('[data-app-id="subghz_remote"] .app-detail-trigger');
  detailTrigger.focus();
  detailTrigger.click();
  const detailDialog = document.getElementById("app-detail-dialog");
  assert.equal(detailDialog.hasAttribute("open"), true, "detail dialog opened");

  const modalOpenBtn = detailDialog.querySelector('#app-detail-actions [data-action="open"]');
  modalOpenBtn.focus();
  modalOpenBtn.click();
  await until(
    () => flipper.streaming && document.getElementById("live-screen-dialog")?.hasAttribute("open"),
    "live screen modal opened over detail dialog",
  );
  const liveDialog = document.getElementById("live-screen-dialog");

  // Document Escape keydown while remote modal is open must NOT close #app-detail-dialog
  document.dispatchEvent(new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true }));
  assert.equal(detailDialog.hasAttribute("open"), true, "#app-detail-dialog must stay open when remote modal is open");

  // Native dialog cancel event on #live-screen-dialog closes only #live-screen-dialog
  liveDialog.dispatchEvent(new window.Event("cancel", { cancelable: true }));
  await until(() => !flipper.streaming && !liveDialog.hasAttribute("open"), "live screen modal closed on cancel");
  assert.equal(detailDialog.hasAttribute("open"), true, "#app-detail-dialog remains open after closing live screen modal");
  assert.equal(
    document.activeElement,
    detailDialog.querySelector("#app-detail-actions .app-detail-download"),
    "focus returns inside #app-detail-dialog",
  );

  // Re-open live screen modal over #app-detail-dialog, then disconnect -> closes remote modal without stranding focus
  detailDialog.querySelector('#app-detail-actions [data-action="open"]').click();
  await until(() => flipper.streaming && liveDialog.hasAttribute("open"), "live screen modal re-opened");
  document.getElementById("disconnect").click();
  await until(() => document.getElementById("connect").hidden === false && !liveDialog.hasAttribute("open"), "disconnected");
  assert.equal(flipper.streaming, false, "stream stopped on disconnect");
  assert.equal(liveDialog.hasAttribute("open"), false, "live screen modal closed on disconnect");
  assert.notEqual(document.activeElement, document.body, "focus must not be stranded on document.body");
  assert.equal(document.activeElement?.hidden, false, "restored focus target must not be hidden");
});

test("/apps/ PackQueue install and uninstall transfers pause and resume live screen streaming", async (t) => {
  let releaseDownload;
  const downloadGate = new Promise((r) => (releaseDownload = r));
  let releaseDelete;
  const deleteGate = new Promise((r) => (releaseDelete = r));

  const { document, flipper, canvasOps } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
    },
    seedFlipper: (f) => {
      const origHandle = f._handle.bind(f);
      f._handle = (m) => {
        if (m.content === "storageDeleteRequest") {
          deleteGate.then(() => origHandle(m));
          return;
        }
        return origHandle(m);
      };
    },
    fetchOverride: async (url, init, { defaultFetch }) => {
      if (String(url) === "/api/apps/download/flpw-003/nfc_magic.fap") {
        await downloadGate;
      }
      return defaultFetch(url, init);
    },
  });

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  // Open live screen modal so streaming is active
  document.getElementById("live-screen-btn").click();
  await until(() => flipper.streaming && canvasOps.putImageData.length >= 1, "live screen streaming");

  // Enqueue install -> pauses stream and disables #live-screen-btn
  document.querySelector('[data-app-id="nfc_magic"] [data-action="install"]').click();
  await until(() => !flipper.streaming, "stream paused during install");
  assert.equal(document.getElementById("live-screen-btn").disabled, true, "#live-screen-btn disabled during transfer");
  assert.ok(flipper.received.some((m) => m.content === "guiStopScreenStreamRequest"));

  // Finish install -> resumes stream
  releaseDownload();
  await until(
    () =>
      document.querySelector('[data-app-id="nfc_magic"] [data-action="uninstall"]') &&
      flipper.streaming &&
      document.getElementById("live-screen-btn").disabled === false,
    "install finished and stream resumed",
  );

  // Enqueue uninstall -> pauses stream again
  const stopsBeforeUninstall = flipper.received.filter((m) => m.content === "guiStopScreenStreamRequest").length;
  document.querySelector('[data-app-id="nfc_magic"] [data-action="uninstall"]').click();
  await until(
    () =>
      !flipper.streaming &&
      flipper.received.filter((m) => m.content === "guiStopScreenStreamRequest").length > stopsBeforeUninstall,
    "stream paused during uninstall",
  );

  // Finish uninstall -> resumes stream
  releaseDelete();
  await until(
    () =>
      document.querySelector('[data-app-id="nfc_magic"] [data-action="install"]') &&
      flipper.streaming,
    "uninstall finished and stream resumed",
  );

  document.querySelector("#live-screen-dialog .live-modal-close").click();
  await until(() => !flipper.streaming, "stream stopped on cleanup");
});

test("/apps/ ERROR_APP_SYSTEM_LOCKED renders Open Live Screen recovery button in row and detail modal", async (t) => {
  const { document, flipper, canvasOps } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
      appStartError: "ERROR_APP_SYSTEM_LOCKED",
    },
    seedFlipper: (f, s) => {
      f.dirs.add(APPS_DIR);
      f.dirs.add(`${APPS_DIR}/Sub-GHz`);
      f.files.set(`${APPS_DIR}/Sub-GHz/subghz_remote.fap`, s.bytes.get("subghz_remote.fap"));
    },
  });

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  // Launch from app row -> fails with ERROR_APP_SYSTEM_LOCKED and renders Open Live Screen recovery button
  document.querySelector('[data-app-id="subghz_remote"] [data-action="open"]').click();
  await until(
    () => document.querySelector('[data-app-id="subghz_remote"] .app-error button'),
    "row locked error recovery button rendered",
  );
  const rowRecoveryBtn = document.querySelector('[data-app-id="subghz_remote"] .app-error button');
  assert.equal(rowRecoveryBtn.textContent, "Open Live Screen");
  assert.equal(document.getElementById("live-screen-dialog"), null, "live screen modal does not auto-open on launch error");

  // Clicking row recovery button opens live screen modal without opening detail dialog
  rowRecoveryBtn.focus();
  rowRecoveryBtn.click();
  await until(
    () => flipper.streaming && canvasOps.putImageData.length >= 1 && document.getElementById("live-screen-dialog")?.hasAttribute("open"),
    "live screen opened from row recovery button",
  );
  assert.equal(document.getElementById("app-detail-dialog").hasAttribute("open"), false, "row recovery click must not open detail modal");
  const liveDialog = document.getElementById("live-screen-dialog");
  liveDialog.querySelector(".live-modal-close").click();
  await until(() => !flipper.streaming && !liveDialog.hasAttribute("open"), "live screen closed");
  assert.equal(document.activeElement, rowRecoveryBtn, "focus returns to row recovery button on close");

  // Open detail modal -> #app-detail-error also shows Open Live Screen recovery button
  document.querySelector('[data-app-id="subghz_remote"] .app-detail-trigger').click();
  const detailDialog = document.getElementById("app-detail-dialog");
  assert.equal(detailDialog.hasAttribute("open"), true);
  const modalRecoveryBtn = document.querySelector("#app-detail-error button");
  assert.ok(modalRecoveryBtn, "detail modal error should render Open Live Screen button");
  assert.equal(modalRecoveryBtn.textContent, "Open Live Screen");

  modalRecoveryBtn.focus();
  modalRecoveryBtn.click();
  await until(() => flipper.streaming && liveDialog.hasAttribute("open"), "live screen opened from detail modal recovery button");
  liveDialog.querySelector(".live-modal-close").click();
  await until(() => !flipper.streaming && !liveDialog.hasAttribute("open"), "live screen closed");
  assert.equal(document.activeElement, modalRecoveryBtn, "focus returns to detail modal recovery button");

  // Disconnect -> removes Open Live Screen button from row and detail modal without stranding focus
  document.getElementById("disconnect").click();
  await until(() => document.getElementById("connect").hidden === false, "disconnected");
  assert.equal(document.querySelector('[data-app-id="subghz_remote"] .app-error button'), null, "row recovery button hidden after disconnect");
  assert.equal(document.querySelector("#app-detail-error button"), null, "detail modal recovery button hidden after disconnect");
  assert.equal(document.activeElement, document.getElementById("app-detail-close"), "focus moves safely to detail close button on disconnect");
});

test("/apps/ blocks install pre-write on low sdFree and renders /files/ link in row, modal, and assertive announcement", async (t) => {
  const { document, flipper } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
      freeSpace: 16 * 1024, // Below 32 KiB FAT cluster margin + .fap size
    },
  });

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");
  assert.match(document.getElementById("device-summary").textContent, /SD card 16 KB free/);

  flipper.received.length = 0;
  document.querySelector('[data-app-id="nfc_magic"] [data-action="install"]').click();

  await until(() => document.querySelector('[data-app-id="nfc_magic"] .app-error'), "no-free-space row error");

  const writeRpcs = flipper.received.filter((m) => m.content === "storageWriteRequest");
  assert.equal(writeRpcs.length, 0, "storageWriteRequest must not be sent when sdFree is insufficient");

  const rowErr = document.querySelector('[data-app-id="nfc_magic"] .app-error');
  assert.match(rowErr.textContent, /Not enough free space/i);
  const rowLink = rowErr.querySelector('a[href="/files/"]');
  assert.ok(rowLink, "row error must render inline /files/ link");
  assert.equal(rowLink.textContent, "Open Files to free space");

  const assertive = document.getElementById("a11y-announce-assertive");
  assert.match(assertive.textContent, /NFC Magic:.*Not enough free space/i);

  // Open detail modal and verify #app-detail-error also renders the message and /files/ link
  document.querySelector('[data-app-id="nfc_magic"] .app-detail-trigger').click();
  const modalErr = document.getElementById("app-detail-error");
  assert.equal(modalErr.hidden, false);
  assert.match(modalErr.textContent, /Not enough free space/i);
  const modalLink = modalErr.querySelector('a[href="/files/"]');
  assert.ok(modalLink, "modal error must render inline /files/ link");
  assert.equal(modalLink.textContent, "Open Files to free space");
});

test("/apps/ translates ERROR_STORAGE_INTERNAL and ERROR_STORAGE_NOT_READY with appropriate /files/ recovery link", async (t) => {
  const { document, flipper } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
      failWritePath: `${APPS_DIR}/NFC/nfc_magic.fap`,
    },
  });

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  // Trigger ERROR_STORAGE_INTERNAL while detail modal is open
  document.querySelector('[data-app-id="nfc_magic"] .app-detail-trigger').click();
  const dialog = document.getElementById("app-detail-dialog");
  dialog.querySelector('#app-detail-actions [data-action="install"]').click();

  const modalErr = document.getElementById("app-detail-error");
  await until(
    () => !modalErr.hidden && /internal storage error/i.test(modalErr.textContent),
    "translated ERROR_STORAGE_INTERNAL in modal",
  );
  assert.match(modalErr.textContent, /SD card has free space/i);
  assert.equal(modalErr.querySelector('a[href="/files/"]')?.textContent, "Open Files to free space");

  const rowErr = document.querySelector('[data-app-id="nfc_magic"] .app-error');
  assert.match(rowErr.textContent, /internal storage error/i);
  assert.equal(rowErr.querySelector('a[href="/files/"]')?.textContent, "Open Files to free space");

  // Close modal, simulate SD card removal (ERROR_STORAGE_NOT_READY) on another app install
  document.getElementById("app-detail-close").click();
  flipper.opts.sd = false;
  document.querySelector('[data-app-id="uart_terminal"] [data-action="install"]').click();

  await until(
    () => /Storage is not ready/i.test(document.querySelector('[data-app-id="uart_terminal"] .app-error')?.textContent || ""),
    "translated ERROR_STORAGE_NOT_READY in row",
  );
  const notReadyErr = document.querySelector('[data-app-id="uart_terminal"] .app-error');
  assert.match(notReadyErr.textContent, /Make sure an SD card is inserted and mounted/i);
  assert.equal(notReadyErr.querySelector('a[href="/files/"]'), null, "ERROR_STORAGE_NOT_READY must not show /files/ link");

  // Post-operation storageInfo("/ext") also detected SD card removal gracefully without unhandled rejection
  assert.match(document.getElementById("device-summary").textContent, /No SD card/);
});

test("/apps/ refreshes sdFree in device bar after install and uninstall", async (t) => {
  const { document, flipper } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
      freeSpace: 10 * 1024 * 1024, // 10.0 MB
    },
  });

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");
  assert.match(document.getElementById("device-summary").textContent, /SD card 10\.0 MB free/);

  // Simulate SD free space decreasing after install
  flipper.opts.freeSpace = 8 * 1024 * 1024;
  document.querySelector('[data-app-id="nfc_magic"] [data-action="install"]').click();
  await until(
    () => document.querySelector('[data-app-id="nfc_magic"] .app-badge-installed')?.textContent === "Installed",
    "nfc_magic installed",
  );
  assert.match(
    document.getElementById("device-summary").textContent,
    /SD card 8\.0 MB free/,
    "device bar must refresh sdFree after install",
  );

  // Simulate SD free space increasing after uninstall
  flipper.opts.freeSpace = 9 * 1024 * 1024;
  document.querySelector('[data-app-id="nfc_magic"] [data-action="uninstall"]').click();
  await until(
    () => document.querySelector('[data-app-id="nfc_magic"] [data-action="install"]'),
    "nfc_magic uninstalled",
  );
  assert.match(
    document.getElementById("device-summary").textContent,
    /SD card 9\.0 MB free/,
    "device bar must refresh sdFree after uninstall",
  );
});

test("/apps/ restores focus on Escape for deep-linked ?app= modal on load and popstate (visible row and filtered-out fallback)", async (t) => {
  // 1. Initial load with /apps/?app=nfc_magic (row visible): Escape returns focus to matching .app-detail-trigger
  const { window, document } = await openPage(t, {
    url: "https://flipware-fw.dev/apps/?app=nfc_magic",
  });
  const dialog = document.getElementById("app-detail-dialog");
  assert.equal(dialog.hasAttribute("open"), true);
  assert.equal(document.activeElement, document.getElementById("app-detail-close"));

  document.dispatchEvent(new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true, cancelable: true }));
  assert.equal(dialog.hasAttribute("open"), false);
  const nfcTrigger = document.querySelector('[data-app-id="nfc_magic"] .app-detail-trigger');
  assert.ok(nfcTrigger);
  assert.equal(document.activeElement, nfcTrigger, "Escape on deep-linked modal must focus matching .app-detail-trigger");

  // 2. Initial load with /apps/?category=Sub-GHz&app=nfc_magic (row filtered out): Escape falls back to #app-search
  const { window: filteredWin, document: filteredDoc } = await openPage(t, {
    url: "https://flipware-fw.dev/apps/?category=Sub-GHz&app=nfc_magic",
    expectedAppCount: 1,
  });
  const filteredDialog = filteredDoc.getElementById("app-detail-dialog");
  assert.equal(filteredDialog.hasAttribute("open"), true);
  assert.equal(filteredDoc.querySelector('[data-app-id="nfc_magic"]'), null, "nfc_magic row should be filtered out");
  assert.equal(filteredDoc.activeElement, filteredDoc.getElementById("app-detail-close"));

  filteredDoc.dispatchEvent(
    new filteredWin.KeyboardEvent("keydown", { key: "Escape", bubbles: true, cancelable: true }),
  );
  assert.equal(filteredDialog.hasAttribute("open"), false);
  assert.equal(
    filteredDoc.activeElement,
    filteredDoc.getElementById("app-search"),
    "Escape on filtered-out deep-linked modal must fall back to #app-search",
  );

  // 3. popstate navigation from clean page with activeElement on body -> visible row trigger
  const { window: popWin, document: popDoc } = await openPage(t);
  const popDialog = popDoc.getElementById("app-detail-dialog");
  assert.equal(popDoc.activeElement, popDoc.body);

  popWin.history.pushState(null, "", "/apps/?app=subghz_remote");
  popWin.dispatchEvent(new popWin.PopStateEvent("popstate"));
  assert.equal(popDialog.hasAttribute("open"), true);
  assert.equal(popDoc.activeElement, popDoc.getElementById("app-detail-close"));

  // Switching an already-open modal via popstate keeps the original focus record intact
  popWin.history.pushState(null, "", "/apps/?app=nfc_magic");
  popWin.dispatchEvent(new popWin.PopStateEvent("popstate"));
  assert.equal(popDialog.hasAttribute("open"), true);
  assert.equal(popDoc.getElementById("app-detail-title").textContent, "NFC Magic");

  popDoc.dispatchEvent(new popWin.KeyboardEvent("keydown", { key: "Escape", bubbles: true, cancelable: true }));
  assert.equal(popDialog.hasAttribute("open"), false);
  const subTrigger = popDoc.querySelector('[data-app-id="subghz_remote"] .app-detail-trigger');
  assert.equal(
    popDoc.activeElement,
    subTrigger,
    "Escape after popstate modal switch must restore original trigger focus record",
  );

  // 4. popstate navigation to filtered-out app while activeElement is body -> #app-search fallback
  subTrigger.blur();
  assert.equal(popDoc.activeElement, popDoc.body);
  popWin.history.pushState(null, "", "/apps/?category=NFC&app=subghz_remote");
  popWin.dispatchEvent(new popWin.PopStateEvent("popstate"));
  assert.equal(popDialog.hasAttribute("open"), true);
  assert.equal(popDoc.querySelector('[data-app-id="subghz_remote"]'), null);

  popDoc.dispatchEvent(new popWin.KeyboardEvent("keydown", { key: "Escape", bubbles: true, cancelable: true }));
  assert.equal(popDialog.hasAttribute("open"), false);
  assert.equal(
    popDoc.activeElement,
    popDoc.getElementById("app-search"),
    "Escape after popstate to filtered-out app must fall back to #app-search",
  );
});

test("/apps/ #app-detail-dialog renders formatted .fap size and changelog from detail API, omits/hides when empty or zero, and ignores stale responses", async (t) => {
  const richUid = "64971d4d577d519190ede601";
  const emptyUid = "64971d4d577d519190ede602";
  const slowUid = "64971d4d577d519190ede603";
  const catalogSizedUid = "64971d4d577d519190ede604";

  let resolveSlowDetail;
  const slowDetailPromise = new Promise((resolve) => {
    resolveSlowDetail = resolve;
  });

  const { document } = await openPage(t, {
    serial: false,
    catalogOverride: {
      apps: [
        {
          id: "rich_app",
          uid: richUid,
          name: "Rich App",
          category: "Tools",
          version: "3.1",
          api_version: "88.3",
          author: "Alice",
          license: "MIT",
          description: "Short description.",
          downloads: 1200,
          file: "rich_app.fap",
          size: 0,
        },
        {
          id: "empty_app",
          uid: emptyUid,
          name: "Empty App",
          category: "Games",
          version: "1.0",
          api_version: "88.3",
          author: "Bob",
          description: "Minimal app without size or changelog.",
          file: "empty_app.fap",
        },
        {
          id: "slow_app",
          uid: slowUid,
          name: "Slow App",
          category: "NFC",
          version: "0.9",
          api_version: "88.3",
          description: "Slow detail app.",
          file: "slow_app.fap",
        },
        {
          id: "catalog_sized_app",
          uid: catalogSizedUid,
          name: "Catalog Sized App",
          category: "Sub-GHz",
          version: "2.0",
          api_version: "88.3",
          description: "Has catalog size.",
          file: "catalog_sized_app.fap",
          size: 1572864,
        },
      ],
    },
    fetchOverride: async (url, init, { defaultFetch }) => {
      if (String(url) === `/api/apps/detail/${richUid}`) {
        return Response.json({
          uid: richUid,
          description: "Enriched rich description.",
          changelog: "  - Fixed <script>alert(1)</script> crash\n- Added dark theme  ",
          size: 49152,
          screenshots: [],
        });
      }
      if (String(url) === `/api/apps/detail/${emptyUid}`) {
        return Response.json({
          uid: emptyUid,
          description: "Enriched empty description.",
          changelog: "   \n\t  ",
          size: 0,
          screenshots: [],
        });
      }
      if (String(url) === `/api/apps/detail/${slowUid}`) {
        return slowDetailPromise;
      }
      if (String(url) === `/api/apps/detail/${catalogSizedUid}`) {
        return Response.json({
          uid: catalogSizedUid,
          description: "Enriched catalog sized description.",
          changelog: "",
          size: 0,
          screenshots: [],
        });
      }
      return defaultFetch(url, init);
    },
  });

  const metaEl = document.getElementById("app-detail-meta");
  const changelogEl = document.getElementById("app-detail-changelog");
  const changelogBodyEl = document.getElementById("app-detail-changelog-body");

  // 1. Open rich_app (catalog size is 0 -> omitted initially, then populated from detail.size + detail.changelog)
  document.querySelector('[data-app-id="rich_app"] .app-detail-trigger').click();
  assert.doesNotMatch(metaEl.textContent, /\b\d+(?:\.\d+)?\s*(?:KB|MB|GB)\b/, "zero catalog size must be omitted");
  assert.equal(changelogEl.hidden, true, "changelog starts hidden before enrichment");

  await until(() => !changelogEl.hidden, "rich_app changelog rendered");
  assert.match(metaEl.textContent, /48 KB/, "detail.size renders formatted .fap size in #app-detail-meta");
  assert.equal(changelogEl.hidden, false);
  assert.equal(
    changelogBodyEl.textContent,
    "- Fixed <script>alert(1)</script> crash\n- Added dark theme",
    "changelog renders trimmed plain text safely",
  );
  assert.equal(changelogBodyEl.querySelector("script"), null, "changelog must not parse HTML");

  // 2. Switch to empty_app -> changelog resets immediately and stays hidden on whitespace changelog + zero size
  document.querySelector('[data-app-id="empty_app"] .app-detail-trigger').click();
  assert.equal(changelogEl.hidden, true, "changelog must reset and hide when opening another app");
  assert.equal(changelogBodyEl.textContent, "");
  await until(
    () => document.getElementById("app-detail-desc").textContent === "Enriched empty description.",
    "empty_app detail enriched",
  );
  assert.equal(changelogEl.hidden, true, "whitespace-only changelog must stay hidden");
  assert.equal(changelogBodyEl.textContent, "");
  assert.doesNotMatch(metaEl.textContent, /\b\d+(?:\.\d+)?\s*(?:KB|MB|GB)\b/, "zero/missing size must be omitted");

  // 3. Open slow_app, immediately switch to catalog_sized_app -> catalog size (1.5 MB) stays intact and stale response is ignored
  document.querySelector('[data-app-id="slow_app"] .app-detail-trigger').click();
  document.querySelector('[data-app-id="catalog_sized_app"] .app-detail-trigger').click();
  assert.match(metaEl.textContent, /1\.5 MB/, "positive catalog app.size renders immediately");
  assert.equal(changelogEl.hidden, true);

  await until(
    () => document.getElementById("app-detail-desc").textContent === "Enriched catalog sized description.",
    "catalog_sized_app detail enriched",
  );
  assert.match(metaEl.textContent, /1\.5 MB/, "zero detail.size preserves positive catalog app.size");
  assert.equal(changelogEl.hidden, true);

  resolveSlowDetail(
    Response.json({
      uid: slowUid,
      description: "Stale slow description.",
      changelog: "Stale changelog entry.",
      size: 262144,
      screenshots: [],
    }),
  );
  await new Promise((r) => setTimeout(r, 20));
  assert.match(metaEl.textContent, /1\.5 MB/, "stale detail.size must not overwrite current modal");
  assert.doesNotMatch(metaEl.textContent, /256 KB/);
  assert.equal(changelogEl.hidden, true, "stale detail.changelog must not show in current modal");
  assert.equal(changelogBodyEl.textContent, "");
});

test("/apps/ displays degraded-mode banner when upstream is unavailable while keeping curated apps installable", async (t) => {
  const { document, flipper, sample } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
    },
    catalogOverride: {
      upstream_degraded: true,
      upstream_notice: "Official Flipper Lab catalog is temporarily unavailable. Showing Flipware-curated apps.",
    },
  });

  const status = document.getElementById("catalog-status");
  assert.ok(status.classList.contains("warn"));
  assert.match(status.textContent, /Official Flipper Lab catalog is temporarily unavailable/i);

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  const installBtn = document.querySelector('[data-app-id="nfc_magic"] [data-action="install"]');
  assert.equal(installBtn.disabled, false, "Flipware-curated apps remain installable in degraded mode");
  installBtn.click();
  await until(() => flipper.files.has(`${APPS_DIR}/NFC/nfc_magic.fap`), "curated app installed");
  assert.deepEqual(flipper.files.get(`${APPS_DIR}/NFC/nfc_magic.fap`), sample.bytes.get("nfc_magic.fap"));
});

test("/apps/ renderApps preserves focus by data-focus-key and row/toolbar fallbacks across connect, disconnect, and error", async (t) => {
  let failNextConnect = false;
  const { document, flipper } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
    },
    seedFlipper: (f, s) => {
      f.dirs.add(APPS_DIR);
      f.dirs.add(`${APPS_DIR}/Sub-GHz`);
      f.files.set(`${APPS_DIR}/Sub-GHz/subghz_remote.fap`, enc.encode("\x7fELF-old-subghz"));
      f.dirs.add(`${APPS_DIR}/GPIO`);
      f.files.set(`${APPS_DIR}/GPIO/uart_terminal.fap`, s.bytes.get("uart_terminal.fap"));
    },
    requestPortImpl: async () => {
      if (failNextConnect) {
        failNextConnect = false;
        throw new Error("Simulated USB failure");
      }
      return fakePort(flipper);
    },
  });

  // Verify deterministic data-focus-key attributes on initial row controls
  const dlLink = document.querySelector('[data-app-id="nfc_magic"] .app-download');
  const detailBtn = document.querySelector('[data-app-id="nfc_magic"] .app-detail-trigger');
  const installBtn = document.querySelector('[data-app-id="nfc_magic"] [data-action="install"]');
  assert.equal(dlLink.dataset.focusKey, "app:nfc_magic:download");
  assert.equal(detailBtn.dataset.focusKey, "app:nfc_magic:detail");
  assert.equal(installBtn.dataset.focusKey, "app:nfc_magic:install");

  // 1. Focus inside #app-list while connecting -> restores exact matching key
  dlLink.focus();
  assert.equal(document.activeElement, dlLink);
  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  assert.notEqual(document.activeElement, document.body, "connect must not drop focus to document.body");
  assert.equal(document.activeElement.dataset.focusKey, "app:nfc_magic:download");

  // Verify connected status keys (update, uninstall, open)
  assert.equal(
    document.querySelector('[data-app-id="subghz_remote"] [data-action="update"]')?.dataset.focusKey,
    "app:subghz_remote:update",
  );
  assert.equal(
    document.querySelector('[data-app-id="subghz_remote"] [data-action="uninstall"]')?.dataset.focusKey,
    "app:subghz_remote:uninstall",
  );
  assert.equal(
    document.querySelector('[data-app-id="uart_terminal"] [data-action="open"]')?.dataset.focusKey,
    "app:uart_terminal:open",
  );

  // 2. Focus enabled Install button, then disconnect -> button becomes disabled so focus falls back to same row's .app-download
  const connectedInstallBtn = document.querySelector('[data-app-id="nfc_magic"] [data-action="install"]');
  connectedInstallBtn.focus();
  assert.equal(document.activeElement, connectedInstallBtn);

  document.getElementById("disconnect").click();
  await until(() => document.getElementById("disconnect").hidden, "disconnected");

  assert.notEqual(document.activeElement, document.body, "disconnect must not drop focus to document.body");
  assert.equal(
    document.activeElement.dataset.focusKey,
    "app:nfc_magic:download",
    "disconnecting from now-disabled install button should fall back to same row download link",
  );

  // 3. Focus inside #app-list while connection errors -> restores matching key
  failNextConnect = true;
  const subDetail = document.querySelector('[data-app-id="subghz_remote"] .app-detail-trigger');
  subDetail.focus();
  assert.equal(document.activeElement, subDetail);

  document.getElementById("connect").click();
  await until(() => document.getElementById("connect-status").classList.contains("bad"), "connect error rendered");

  assert.notEqual(document.activeElement, document.body, "connect error must not drop focus to document.body");
  assert.equal(document.activeElement.dataset.focusKey, "app:subghz_remote:detail");
});

test("/apps/ renderApps leaves focus untouched on #app-search, category buttons, and status filter buttons", async (t) => {
  const { window, document } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
    },
  });

  // Search input keeps focus while filtering
  const search = document.getElementById("app-search");
  search.focus();
  search.value = "nfc";
  search.dispatchEvent(new window.Event("input", { bubbles: true }));
  assert.equal(document.activeElement, search, "typing in #app-search must keep focus on #app-search");

  search.value = "";
  search.dispatchEvent(new window.Event("input", { bubbles: true }));
  assert.equal(document.activeElement, search);

  // Category filter button keeps focus when clicked
  const nfcCategoryBtn = document.querySelector('.category-btn[data-category="NFC"]');
  nfcCategoryBtn.focus();
  nfcCategoryBtn.click();
  assert.equal(document.activeElement, nfcCategoryBtn, "clicking a category button must keep focus on that button");

  // Status filter button keeps focus when clicked (connected)
  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  const installedFilterBtn = document.querySelector('.status-filter-btn[data-status="installed"]');
  installedFilterBtn.focus();
  installedFilterBtn.click();
  assert.equal(
    document.activeElement,
    installedFilterBtn,
    "clicking a status filter button must keep focus on that button",
  );
});

test("/apps/ uninstall on installed app disables row buttons, sets aria-busy, announces progress, and survives filter round-trip", async (t) => {
  let releaseDelete;
  const deleteGate = new Promise((r) => (releaseDelete = r));
  let deleteRequests = 0;

  const { document, flipper } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
    },
    seedFlipper: (f, s) => {
      f.dirs.add(APPS_DIR);
      f.dirs.add(`${APPS_DIR}/NFC`);
      f.files.set(`${APPS_DIR}/NFC/nfc_magic.fap`, s.bytes.get("nfc_magic.fap"));
      const origHandle = f._handle.bind(f);
      f._handle = (m) => {
        if (m.content === "storageDeleteRequest") {
          deleteRequests++;
          deleteGate.then(() => origHandle(m));
          return;
        }
        return origHandle(m);
      };
    },
  });

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  const nfcRow = document.querySelector('[data-app-id="nfc_magic"]');
  const uninstallBtn = nfcRow.querySelector('[data-action="uninstall"]');
  const openBtn = nfcRow.querySelector('[data-action="open"]');
  const dlLink = nfcRow.querySelector(".app-download");
  assert.ok(uninstallBtn && openBtn && dlLink);

  uninstallBtn.focus();
  assert.equal(document.activeElement, uninstallBtn);
  uninstallBtn.click();

  await until(
    () => document.querySelector('[data-app-id="nfc_magic"] .app-uninstall-btn')?.textContent === "Uninstalling…",
    "uninstalling stage shown",
  );

  const activeUninstallBtn = document.querySelector('[data-app-id="nfc_magic"] .app-uninstall-btn');
  const activeOpenBtn = document.querySelector('[data-app-id="nfc_magic"] .app-open-btn');
  assert.equal(activeUninstallBtn.disabled, true, "uninstall button must be disabled while uninstalling");
  assert.equal(activeUninstallBtn.getAttribute("aria-busy"), "true", "uninstall button must set aria-busy=true");
  assert.equal(activeUninstallBtn.getAttribute("aria-label"), "NFC Magic: Uninstalling…");
  assert.equal(activeUninstallBtn.dataset.action, undefined);
  assert.equal(activeOpenBtn.disabled, true, "sibling Open on Flipper button must also be disabled while uninstalling");
  assert.equal(activeOpenBtn.textContent, "Open on Flipper", "sibling Open on Flipper label must remain unchanged");
  assert.equal(activeOpenBtn.getAttribute("aria-busy"), null);
  assert.equal(document.activeElement, dlLink, "focus must transfer from row button to download link");

  const polite = document.getElementById("a11y-announce-polite");
  assert.ok(polite, "polite live region must be mounted");
  assert.equal(polite.getAttribute("role"), "status");
  assert.equal(polite.textContent, "NFC Magic: Uninstalling…");

  // Filter away and back mid-uninstall -> restores disabled uninstall button with aria-busy="true"
  document.querySelector('.category-btn[data-category="Sub-GHz"]').click();
  assert.equal(document.querySelector('[data-app-id="nfc_magic"]'), null);
  document.querySelector('.category-btn[data-category="All"]').click();

  const restoredBtn = document.querySelector('[data-app-id="nfc_magic"] .app-uninstall-btn');
  assert.ok(restoredBtn, "uninstall button should be restored with matching class");
  assert.equal(restoredBtn.disabled, true);
  assert.equal(restoredBtn.getAttribute("aria-busy"), "true");
  assert.equal(restoredBtn.textContent, "Uninstalling…");
  assert.equal(restoredBtn.getAttribute("aria-label"), "NFC Magic: Uninstalling…");

  releaseDelete();
  await until(
    () => document.querySelector('[data-app-id="nfc_magic"] [data-action="install"]'),
    "nfc_magic reconciled to Install to SD",
  );

  assert.equal(deleteRequests, 1);
  assert.equal(flipper.files.has(`${APPS_DIR}/NFC/nfc_magic.fap`), false);
  const reconciledBtn = document.querySelector('[data-app-id="nfc_magic"] [data-action="install"]');
  assert.equal(reconciledBtn.getAttribute("aria-busy"), null);
  assert.match(polite.textContent, /NFC Magic uninstalled/i);
});

test("/apps/ uninstall on outdated app targets Uninstall without mutating Update, blocks duplicates, and announces queued uninstalls", async (t) => {
  const staleSubBytes = enc.encode("\x7fELF-old-subghz-remote");
  let releaseSubDelete;
  const subDeleteGate = new Promise((r) => (releaseSubDelete = r));
  const deletedPaths = [];

  const pendingFrames = new Map();
  let nextFrame = 1;
  const prevRaf = globalThis.requestAnimationFrame;
  const prevCaf = globalThis.cancelAnimationFrame;
  globalThis.requestAnimationFrame = (cb) => {
    const id = nextFrame++;
    pendingFrames.set(id, cb);
    return id;
  };
  globalThis.cancelAnimationFrame = (id) => {
    pendingFrames.delete(id);
  };
  t.after(() => {
    if (prevRaf !== undefined) globalThis.requestAnimationFrame = prevRaf;
    else delete globalThis.requestAnimationFrame;
    if (prevCaf !== undefined) globalThis.cancelAnimationFrame = prevCaf;
    else delete globalThis.cancelAnimationFrame;
  });

  const flushFrames = () => {
    const callbacks = [...pendingFrames.values()];
    pendingFrames.clear();
    for (const cb of callbacks) cb();
  };

  const { document, flipper } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
    },
    seedFlipper: (f, s) => {
      f.dirs.add(APPS_DIR);
      f.dirs.add(`${APPS_DIR}/Sub-GHz`);
      f.dirs.add(`${APPS_DIR}/NFC`);
      f.files.set(`${APPS_DIR}/Sub-GHz/subghz_remote.fap`, staleSubBytes);
      f.files.set(`${APPS_DIR}/NFC/nfc_magic.fap`, s.bytes.get("nfc_magic.fap"));
      const origHandle = f._handle.bind(f);
      f._handle = (m) => {
        if (m.content === "storageDeleteRequest") {
          const p = m.storageDeleteRequest.path;
          deletedPaths.push(p);
          if (p.endsWith("/subghz_remote.fap")) {
            subDeleteGate.then(() => origHandle(m));
            return;
          }
        }
        return origHandle(m);
      };
    },
  });

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  const subRow = document.querySelector('[data-app-id="subghz_remote"]');
  const subUninstall = subRow.querySelector('[data-action="uninstall"]');
  assert.ok(subUninstall && subRow.querySelector('[data-action="update"]'));

  // First click starts uninstall and queues an animation frame
  subUninstall.click();
  await until(() => pendingFrames.size > 0, "uninstall progress frame scheduled");

  // Second click before rAF flushes must be ignored without clearing state.progress or reconciling early
  const preFlushUninstall = document.querySelector('[data-app-id="subghz_remote"] .app-uninstall-btn');
  preFlushUninstall.click();
  assert.equal(pendingFrames.size, 1, "duplicate click must not cancel pending progress frame");

  // Focus the sibling Update button before flushing rAF to verify focus transfers from any row button
  const preFlushUpdate = document.querySelector('[data-app-id="subghz_remote"] [data-action="update"]');
  preFlushUpdate.focus();
  assert.equal(document.activeElement, preFlushUpdate);

  flushFrames();

  const busyUninstall = document.querySelector('[data-app-id="subghz_remote"] .app-uninstall-btn');
  const siblingUpdate = document.querySelector('[data-app-id="subghz_remote"] .app-install-btn');
  const subDownload = document.querySelector('[data-app-id="subghz_remote"] .app-download');
  assert.equal(busyUninstall.disabled, true);
  assert.equal(busyUninstall.getAttribute("aria-busy"), "true");
  assert.equal(busyUninstall.textContent, "Uninstalling…");
  assert.equal(busyUninstall.getAttribute("aria-label"), "Sub-GHz Remote: Uninstalling…");
  assert.equal(siblingUpdate.disabled, true, "Update button must be disabled while uninstalling outdated app");
  assert.equal(siblingUpdate.textContent, "Update", "Update button label must not be overwritten with Uninstalling…");
  assert.equal(siblingUpdate.getAttribute("aria-busy"), null);
  assert.equal(document.activeElement, subDownload, "focus must transfer from sibling Update button to download link");

  const polite = document.getElementById("a11y-announce-polite");
  assert.equal(polite.textContent, "Sub-GHz Remote: Uninstalling…");

  // Queue a second uninstall while the first is active -> polite queued announcement
  document.querySelector('[data-app-id="nfc_magic"] [data-action="uninstall"]').click();
  assert.equal(polite.textContent, "NFC Magic queued for uninstall");
  const queuedNfcBtn = document.querySelector('[data-app-id="nfc_magic"] .app-uninstall-btn');
  assert.ok(queuedNfcBtn, "queued uninstall should use .app-uninstall-btn class");
  assert.equal(queuedNfcBtn.disabled, true);
  assert.equal(queuedNfcBtn.textContent, "Queued…");

  releaseSubDelete();
  await until(
    () =>
      document.querySelector('[data-app-id="subghz_remote"] [data-action="install"]') &&
      document.querySelector('[data-app-id="nfc_magic"] [data-action="install"]'),
    "both uninstalls completed",
  );

  assert.deepEqual(deletedPaths, [`${APPS_DIR}/Sub-GHz/subghz_remote.fap`, `${APPS_DIR}/NFC/nfc_magic.fap`]);
  assert.equal(flipper.files.has(`${APPS_DIR}/Sub-GHz/subghz_remote.fap`), false);
  assert.equal(flipper.files.has(`${APPS_DIR}/NFC/nfc_magic.fap`), false);
});

test("/apps/ disconnecting mid-uninstall cancels pending animation frame and clears aria-busy", async (t) => {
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

  const { document } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
    },
    seedFlipper: (f, s) => {
      f.dirs.add(APPS_DIR);
      f.dirs.add(`${APPS_DIR}/NFC`);
      f.files.set(`${APPS_DIR}/NFC/nfc_magic.fap`, s.bytes.get("nfc_magic.fap"));
      const origHandle = f._handle.bind(f);
      let heldDeleteId = null;
      f._handle = (m) => {
        if (m.content === "storageDeleteRequest") {
          heldDeleteId = m.commandId;
          return;
        }
        if (m.content === "stopSession" && heldDeleteId !== null) {
          f._reply(heldDeleteId, undefined, { status: 1 });
          heldDeleteId = null;
        }
        return origHandle(m);
      };
    },
  });

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  document.querySelector('[data-app-id="nfc_magic"] [data-action="uninstall"]').click();
  await until(() => pendingFrames.size > 0, "queued uninstall animation frame");

  const disconnectBtn = document.getElementById("disconnect");
  disconnectBtn.disabled = false;
  disconnectBtn.click();
  await until(() => document.getElementById("connect").hidden === false, "disconnected");

  assert.equal(pendingFrames.size, 0, "pending uninstall animation frame must be cancelled on disconnect");
  assert.ok(cancelledFrames.length >= 1, "cancelAnimationFrame must be called on disconnect");
  const rebuiltBtn = document.querySelector('[data-app-id="nfc_magic"] .app-install-btn');
  assert.equal(rebuiltBtn.textContent, "Install to SD");
  assert.equal(rebuiltBtn.getAttribute("aria-busy"), null, "aria-busy must be cleared after disconnect rebuild");

  await until(() => document.querySelector('[data-app-id="nfc_magic"] .app-error'), "aborted uninstall settled");
  assert.equal(pendingFrames.size, 0, "no stale progress frames scheduled after disconnect");
});

test("/apps/ #app-detail-dialog mounts modal live regions, announces modal actions, surfaces errors once via role=alert, and restores on close", async (t) => {
  const { window, document, flipper } = await openPage(t, {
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

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  const errEl = document.getElementById("app-detail-error");
  assert.equal(errEl.getAttribute("role"), "alert", "#app-detail-error must carry role=alert");

  // Open detail modal for installed app
  const trigger = document.querySelector('[data-app-id="subghz_remote"] .app-detail-trigger');
  trigger.focus();
  trigger.click();

  const dialog = document.getElementById("app-detail-dialog");
  assert.ok(dialog.hasAttribute("open") || dialog.open, "detail dialog should open");

  const modalPolite = dialog.querySelector('[data-a11y-announce="polite"]');
  const modalAssertive = dialog.querySelector('[data-a11y-announce="assertive"]');
  assert.ok(modalPolite, "modal polite live region mounted inside #app-detail-dialog");
  assert.ok(modalAssertive, "modal assertive live region mounted inside #app-detail-dialog");
  assert.equal(modalPolite.getAttribute("role"), "status");
  assert.equal(modalPolite.getAttribute("aria-live"), "polite");
  assert.equal(modalAssertive.getAttribute("role"), "alert");
  assert.equal(modalAssertive.getAttribute("aria-live"), "assertive");

  // Trigger launch from inside modal -> polite announcement routes to modal polite region and auto-opens live screen modal
  const modalOpenBtn = dialog.querySelector('#app-detail-actions [data-action="open"]');
  assert.ok(modalOpenBtn, "modal exposes Open on Flipper button");
  modalOpenBtn.click();
  await until(
    () =>
      /Opened Sub-GHz Remote on Flipper/i.test(modalPolite.textContent) &&
      document.getElementById("live-screen-dialog")?.hasAttribute("open"),
    "launch announced in modal polite live region and live screen modal opened",
  );
  document.querySelector("#live-screen-dialog .live-modal-close").click();
  await until(
    () => !flipper.streaming && !document.getElementById("live-screen-dialog")?.hasAttribute("open"),
    "live screen modal closed before testing detail modal error",
  );

  // Trigger launch failure while modal is open -> rendered in #app-detail-error (role="alert") ONLY, not duplicated in modalAssertive
  flipper.opts.appStartError = "ERROR_APP_SYSTEM_LOCKED";
  dialog.querySelector('#app-detail-actions [data-action="open"]').click();
  await until(() => !errEl.hidden && /Another app is already running/i.test(errEl.textContent), "modal error shown");
  assert.equal(
    modalAssertive.textContent,
    "",
    "modal-displayed error must not be duplicated into modal assertive live region",
  );

  // Close modal via Escape -> cleans up modal regions and restores focus + document.body routing
  document.dispatchEvent(new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true }));
  assert.equal(dialog.hasAttribute("open") || dialog.open, false);
  assert.equal(dialog.querySelector('[data-a11y-announce="polite"]'), null);
  assert.equal(dialog.querySelector('[data-a11y-announce="assertive"]'), null);
  assert.equal(document.activeElement, trigger);

  // Triggering a launch failure with modal closed announces via document.body assertive region
  document.querySelector('[data-app-id="subghz_remote"] [data-action="open"]').click();
  await until(
    () => /Another app is already running/i.test(document.getElementById("a11y-announce-assertive")?.textContent || ""),
    "closed-modal error announced via document.body assertive region",
  );
});

test("/apps/ sets app-specific aria-label on rendered, patched, and modal Install to SD buttons", async (t) => {
  const { document } = await openPage(t, {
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

  // 1. Rendered catalog rows (disconnected / disabled) expose Install to SD: <appName>
  const initialButtons = [...document.querySelectorAll(".app-install-btn")];
  assert.deepEqual(
    initialButtons.map((b) => [b.textContent, b.getAttribute("aria-label"), b.disabled]),
    [
      ["Install to SD", "Install to SD: Sub-GHz Remote", true],
      ["Install to SD", "Install to SD: NFC Magic", true],
      ["Install to SD", "Install to SD: UART Terminal", true],
    ],
  );

  // 2. Detail modal Install to SD button exposes the same aria-label
  document.querySelector('[data-app-id="nfc_magic"] .app-detail-trigger').click();
  const modalInstallBtn = document.querySelector("#app-detail-actions .app-install-btn");
  assert.ok(modalInstallBtn, "detail modal should render Install to SD button");
  assert.equal(modalInstallBtn.textContent, "Install to SD");
  assert.equal(modalInstallBtn.getAttribute("aria-label"), "Install to SD: NFC Magic");

  // 3. Connect and uninstall Sub-GHz Remote -> patchAppRow rebuilds Install to SD with aria-label
  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  const nfcConnectedBtn = document.querySelector('[data-app-id="nfc_magic"] .app-install-btn');
  assert.equal(nfcConnectedBtn.disabled, false);
  assert.equal(nfcConnectedBtn.textContent, "Install to SD");
  assert.equal(nfcConnectedBtn.getAttribute("aria-label"), "Install to SD: NFC Magic");

  document.querySelector('[data-app-id="subghz_remote"] [data-action="uninstall"]').click();
  await until(
    () => document.querySelector('[data-app-id="subghz_remote"] [data-action="install"]'),
    "subghz_remote patched back to Install to SD",
  );
  const patchedBtn = document.querySelector('[data-app-id="subghz_remote"] .app-install-btn');
  assert.equal(patchedBtn.textContent, "Install to SD");
  assert.equal(patchedBtn.getAttribute("aria-label"), "Install to SD: Sub-GHz Remote");
});

test("/apps/ omits aria-label on Install to SD button when app name, id, and file are empty", async (t) => {
  const { document } = await openPage(t, {
    catalogOverride: {
      apps: [
        {
          id: "",
          name: "",
          category: "Misc",
          sd_category: "Misc",
          version: "1.0",
          api_version: "88.3",
          description: "Nameless test entry.",
          file: "",
        },
      ],
    },
  });

  const btn = document.querySelector(".app-install-btn");
  assert.ok(btn, "install button should render for nameless entry");
  assert.equal(btn.textContent, "Install to SD");
  assert.equal(btn.getAttribute("aria-label"), null);
});

test("/apps/ hydrates initial filters from URL, syncs changes, omits defaults, and preserves unrelated params", async (t) => {
  const { window, document } = await openPage(t, {
    url: "https://flipware-fw.dev/apps/?category=NFC&q=magic&sort=name&utm_source=docs#top",
    expectedAppCount: 1,
  });

  // Initial controls and rendered list hydrated from URL
  assert.equal(document.getElementById("app-search").value, "magic");
  assert.equal(document.getElementById("app-sort").value, "name");
  const nfcBtn = document.querySelector('.category-btn[data-category="NFC"]');
  assert.equal(nfcBtn.classList.contains("active"), true);
  assert.equal(nfcBtn.getAttribute("aria-pressed"), "true");
  assert.deepEqual(
    [...document.querySelectorAll(".app-row")].map((r) => r.dataset.appId),
    ["nfc_magic"],
  );

  // Reset filters to defaults -> default params omitted, unrelated utm_source and hash preserved
  const search = document.getElementById("app-search");
  search.value = "";
  search.dispatchEvent(new window.Event("input", { bubbles: true }));
  document.querySelector('.category-btn[data-category="All"]').click();
  const sort = document.getElementById("app-sort");
  sort.value = "popular";
  sort.dispatchEvent(new window.Event("change", { bubbles: true }));

  assert.equal(window.location.search, "?utm_source=docs");
  assert.equal(window.location.hash, "#top");
  assert.equal(document.querySelectorAll(".app-row").length, 3);

  // Applying non-default filters writes them back while preserving utm_source
  document.querySelector('.category-btn[data-category="GPIO"]').click();
  search.value = "uart";
  search.dispatchEvent(new window.Event("input", { bubbles: true }));
  sort.value = "updated";
  sort.dispatchEvent(new window.Event("change", { bubbles: true }));

  const params = new URLSearchParams(window.location.search);
  assert.equal(params.get("category"), "GPIO");
  assert.equal(params.get("q"), "uart");
  assert.equal(params.get("sort"), "updated");
  assert.equal(params.get("utm_source"), "docs");
  assert.equal(params.has("status"), false);
  assert.equal(params.has("app"), false);
});

test("/apps/ deep-links ?app= modal on load, syncs ?app= on open/close, and ignores unknown ?app= IDs", async (t) => {
  const { window, document } = await openPage(t, {
    url: "https://flipware-fw.dev/apps/?app=nfc_magic",
  });

  const dialog = document.getElementById("app-detail-dialog");
  assert.equal(dialog.hasAttribute("open"), true, "deep-linked ?app= should open detail dialog");
  assert.equal(document.getElementById("app-detail-title").textContent, "NFC Magic");
  assert.equal(new URLSearchParams(window.location.search).get("app"), "nfc_magic");

  // Closing modal removes ?app= from URL
  document.getElementById("app-detail-close").click();
  assert.equal(dialog.hasAttribute("open"), false);
  assert.equal(window.location.search, "");

  // Clicking another app opens modal and writes ?app=
  document.querySelector('[data-app-id="subghz_remote"] .app-detail-trigger').click();
  assert.equal(dialog.hasAttribute("open"), true);
  assert.equal(new URLSearchParams(window.location.search).get("app"), "subghz_remote");

  // Unknown ?app= ID on load does not throw or open an empty modal
  const { document: docUnknown } = await openPage(t, {
    url: "https://flipware-fw.dev/apps/?app=does_not_exist",
  });
  const unknownDialog = docUnknown.getElementById("app-detail-dialog");
  assert.equal(unknownDialog.hasAttribute("open"), false, "unknown ?app= must not open modal");
  assert.equal(docUnknown.querySelectorAll(".app-row").length, 3);
});

test("/apps/ handles popstate transitions for filters and detail modal", async (t) => {
  const { window, document } = await openPage(t);
  const dialog = document.getElementById("app-detail-dialog");

  // Navigate to filtered view + open modal via popstate
  window.history.pushState(null, "", "/apps/?category=Sub-GHz&q=remote&sort=name&app=subghz_remote");
  window.dispatchEvent(new window.PopStateEvent("popstate"));

  assert.equal(document.getElementById("app-search").value, "remote");
  assert.equal(document.getElementById("app-sort").value, "name");
  assert.equal(document.querySelector('.category-btn[data-category="Sub-GHz"]').classList.contains("active"), true);
  assert.deepEqual(
    [...document.querySelectorAll(".app-row")].map((r) => r.dataset.appId),
    ["subghz_remote"],
  );
  assert.equal(dialog.hasAttribute("open"), true);
  assert.equal(document.getElementById("app-detail-title").textContent, "Sub-GHz Remote");

  // Switch open modal to another app via popstate
  window.history.pushState(null, "", "/apps/?app=nfc_magic");
  window.dispatchEvent(new window.PopStateEvent("popstate"));

  assert.equal(document.getElementById("app-search").value, "");
  assert.equal(document.querySelector('.category-btn[data-category="All"]').classList.contains("active"), true);
  assert.equal(document.querySelectorAll(".app-row").length, 3);
  assert.equal(dialog.hasAttribute("open"), true);
  assert.equal(document.getElementById("app-detail-title").textContent, "NFC Magic");

  // Navigate back to clean /apps/ via popstate -> closes modal
  window.history.pushState(null, "", "/apps/");
  window.dispatchEvent(new window.PopStateEvent("popstate"));

  assert.equal(dialog.hasAttribute("open"), false);
  assert.equal(document.querySelectorAll(".app-row").length, 3);
});

test("/apps/ ignores unknown params, defers ?status= until Flipper connects, clears ?status= on disconnect, and tolerates restricted history", async (t) => {
  // Unknown category/sort/status fall back cleanly to defaults
  const { document: fallbackDoc } = await openPage(t, {
    url: "https://flipware-fw.dev/apps/?category=NotACategory&sort=invalid&status=bogus",
  });
  assert.equal(fallbackDoc.getElementById("app-sort").value, "popular");
  assert.equal(fallbackDoc.querySelector('.category-btn[data-category="All"]').classList.contains("active"), true);
  assert.equal(fallbackDoc.querySelectorAll(".app-row").length, 3);

  // ?status=installed is ignored while disconnected so visitors see all apps, then applies on connect and clears on disconnect
  const { window, document } = await openPage(t, {
    url: "https://flipware-fw.dev/apps/?status=installed",
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
    },
    seedFlipper: (f, s) => {
      f.dirs.add(APPS_DIR);
      f.dirs.add(`${APPS_DIR}/NFC`);
      f.files.set(`${APPS_DIR}/NFC/nfc_magic.fap`, s.bytes.get("nfc_magic.fap"));
    },
  });

  // Disconnected: all 3 apps are shown instead of an empty list
  assert.equal(document.querySelectorAll(".app-row").length, 3);

  // Connect Flipper -> deferred ?status=installed activates automatically
  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");
  assert.deepEqual(
    [...document.querySelectorAll(".app-row")].map((r) => r.dataset.appId),
    ["nfc_magic"],
  );
  assert.equal(new URLSearchParams(window.location.search).get("status"), "installed");

  // Switch status to all -> omits ?status=
  document.querySelector('.status-filter-btn[data-status="all"]').click();
  assert.equal(new URLSearchParams(window.location.search).has("status"), false);

  // Switch back to installed, then disconnect -> clearSessionState removes ?status=
  document.querySelector('.status-filter-btn[data-status="installed"]').click();
  assert.equal(new URLSearchParams(window.location.search).get("status"), "installed");

  document.getElementById("disconnect").click();
  await until(() => document.getElementById("connect").hidden === false, "disconnected");
  assert.equal(new URLSearchParams(window.location.search).has("status"), false);
  assert.equal(document.querySelectorAll(".app-row").length, 3);

  // Restricted browser where history.replaceState throws does not break filter/modal actions
  window.history.replaceState = () => {
    throw new Error("SecurityError");
  };
  document.querySelector('.category-btn[data-category="NFC"]').click();
  assert.deepEqual(
    [...document.querySelectorAll(".app-row")].map((r) => r.dataset.appId),
    ["nfc_magic"],
  );
  document.querySelector('[data-app-id="nfc_magic"] .app-detail-trigger').click();
  assert.equal(document.getElementById("app-detail-dialog").hasAttribute("open"), true);
});

test("/apps/ detail modal Copy link copies shareable ?app= URL and handles clipboard errors", async (t) => {
  const { window, document } = await openPage(t, {
    url: "https://flipware-fw.dev/apps/?category=NFC&utm_source=docs",
    expectedAppCount: 1,
  });

  const copied = [];
  let failCopy = false;
  Object.defineProperty(window.navigator, "clipboard", {
    value: {
      writeText: async (text) => {
        if (failCopy) throw new Error("NotAllowedError");
        copied.push(text);
      },
    },
    configurable: true,
  });

  document.querySelector('[data-app-id="nfc_magic"] .app-detail-trigger').click();
  const copyBtn = document.getElementById("app-detail-copy-link");
  const live = document.getElementById("app-detail-copy-status");
  assert.ok(copyBtn, "Copy link button rendered in #app-detail-actions");
  assert.ok(live, "polite live region exists in #app-detail-dialog");
  assert.equal(live.getAttribute("role"), "status");
  assert.equal(live.getAttribute("aria-live"), "polite");
  assert.equal(copyBtn.getAttribute("aria-label"), "Copy link to NFC Magic");

  copyBtn.click();
  await until(() => copyBtn.textContent === "Copied", "copy link succeeded");
  assert.deepEqual(copied, ["https://flipware-fw.dev/apps/?app=nfc_magic"]);
  assert.match(live.textContent, /Link to NFC Magic copied to clipboard/i);

  // Rejected clipboard write announces failure and restores button label
  failCopy = true;
  copyBtn.click();
  await until(() => /Copy failed/i.test(live.textContent), "copy failure announced");
  assert.equal(copyBtn.textContent, "Copy link");

  // Missing clipboard API announces failure gracefully
  Object.defineProperty(window.navigator, "clipboard", {
    value: undefined,
    configurable: true,
  });
  live.textContent = "";
  copyBtn.click();
  assert.match(live.textContent, /Copy failed/i);
});

test("/apps/ detail modal preserves focus across action rebuilds during install and launch", async (t) => {
  let releaseDownload;
  const downloadGate = new Promise((r) => (releaseDownload = r));
  let releaseStartApp;
  const startAppGate = new Promise((r) => (releaseStartApp = r));

  const { document } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
    },
    seedFlipper: (f) => {
      const origHandle = f._handle.bind(f);
      f._handle = (m) => {
        if (m.content === "appStartRequest") {
          startAppGate.then(() => origHandle(m));
          return;
        }
        return origHandle(m);
      };
    },
    fetchOverride: async (url, init, { defaultFetch }) => {
      if (String(url) === "/api/apps/download/flpw-003/nfc_magic.fap") {
        await downloadGate;
      }
      return defaultFetch(url, init);
    },
  });

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  // Start installing nfc_magic so the queue is busy and subghz_remote will enter the Queued… state
  document.querySelector('[data-app-id="nfc_magic"] [data-action="install"]').click();

  const trigger = document.querySelector('[data-app-id="subghz_remote"] .app-detail-trigger');
  trigger.focus();
  trigger.click();

  const dialog = document.getElementById("app-detail-dialog");
  assert.ok(dialog.hasAttribute("open") || dialog.open, "detail dialog should open");

  // Modal download link exposes a deterministic data-focus-key
  const modalDownload = document.querySelector("#app-detail-actions .app-detail-download");
  assert.ok(modalDownload, "modal should render .app-detail-download");
  assert.equal(modalDownload.dataset.focusKey, "detail:subghz_remote:download");

  // Focusing Install to SD and clicking it queues the app (disabling the button) -> focus transfers to .app-detail-download
  const modalInstall = document.querySelector('#app-detail-actions [data-action="install"]');
  assert.ok(modalInstall && !modalInstall.disabled, "Install to SD should be enabled");
  modalInstall.focus();
  assert.equal(document.activeElement, modalInstall);
  modalInstall.click();

  const queuedBtn = document.querySelector("#app-detail-actions .app-install-btn");
  assert.equal(queuedBtn?.disabled, true, "modal install button should enter disabled Queued… state");
  assert.equal(queuedBtn?.textContent, "Queued…");
  const rebuiltDownload = document.querySelector("#app-detail-actions .app-detail-download");
  assert.equal(
    document.activeElement,
    rebuiltDownload,
    "focus must move to .app-detail-download instead of document.body when modal install button disables",
  );

  // When install finishes while focus is on .app-detail-download, focus stays on the rebuilt .app-detail-download
  releaseDownload();
  await until(
    () => document.querySelector('#app-detail-actions [data-action="open"]'),
    "modal actions reconciled to installed state",
  );
  const postInstallDownload = document.querySelector("#app-detail-actions .app-detail-download");
  assert.equal(
    document.activeElement,
    postInstallDownload,
    "focus on .app-detail-download must survive modal action rebuild by data-focus-key",
  );

  // Focusing Open on Flipper and launching disables the button -> focus transfers to .app-detail-download
  const modalOpen = document.querySelector('#app-detail-actions [data-action="open"]');
  modalOpen.focus();
  assert.equal(document.activeElement, modalOpen);
  modalOpen.click();

  const duringLaunchDownload = document.querySelector("#app-detail-actions .app-detail-download");
  assert.equal(
    document.activeElement,
    duringLaunchDownload,
    "focus must transfer to .app-detail-download while Open on Flipper is disabled during launch",
  );

  // Move focus outside #app-detail-actions (to #app-detail-desc) and finish launch ->
  // action rebuild preserves #app-detail-desc as opener, then auto-opened remote modal takes focus
  // and returns it cleanly to #app-detail-desc on close.
  const descEl = document.getElementById("app-detail-desc");
  descEl.focus();
  assert.equal(document.activeElement, descEl);
  releaseStartApp();
  await until(
    () =>
      document.querySelector('#app-detail-actions [data-action="open"]')?.disabled === false &&
      document.getElementById("live-screen-dialog")?.hasAttribute("open"),
    "launch finished, modal actions re-enabled, and live screen modal auto-opened",
  );
  const liveDialog = document.getElementById("live-screen-dialog");
  assert.equal(
    document.activeElement,
    liveDialog.querySelector(".live-modal-close"),
    "focus should move into the auto-opened live screen modal",
  );
  liveDialog.querySelector(".live-modal-close").click();
  await until(() => !liveDialog.hasAttribute("open"), "live screen modal closed");
  assert.equal(
    document.activeElement,
    descEl,
    "closing the auto-opened live screen modal must return focus cleanly to #app-detail-desc",
  );
});

test("/apps/ detail modal restores focus across in-place sort, detached trigger data-focus-key, and toolbar fallback", async (t) => {
  const { window, document } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
    },
  });

  const dialog = document.getElementById("app-detail-dialog");
  const originalTrigger = document.querySelector('[data-app-id="nfc_magic"] .app-detail-trigger');
  originalTrigger.focus();
  originalTrigger.click();
  assert.ok(dialog.hasAttribute("open") || dialog.open, "detail dialog should open");

  // Sorting reconciles rows in place while modal is open; closing restores focus to the trigger
  const sortEl = document.getElementById("app-sort");
  sortEl.value = "name";
  sortEl.dispatchEvent(new window.Event("change", { bubbles: true }));
  assert.equal(originalTrigger.isConnected, true, "in-place sort keeps original trigger connected");

  document.getElementById("app-detail-close").click();
  assert.equal(dialog.hasAttribute("open") || dialog.open, false, "detail dialog should close");
  assert.equal(
    document.activeElement,
    originalTrigger,
    "closing modal after in-place sort must restore focus to app:nfc_magic:detail trigger",
  );

  // Re-open the modal (verifies dialog.hidden was cleared) and filter out nfc_magic while open
  originalTrigger.click();
  assert.ok(dialog.hasAttribute("open") || dialog.open, "detail dialog should re-open cleanly");
  assert.equal(dialog.hidden, false, "re-opened dialog must not remain hidden");

  document.querySelector('.category-btn[data-category="Sub-GHz"]').click();
  assert.equal(document.querySelector('[data-app-id="nfc_magic"]'), null, "nfc_magic filtered out");

  // Close with Escape -> falls back to #app-search (since status bar is hidden while disconnected)
  document.dispatchEvent(new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true }));
  assert.equal(dialog.hasAttribute("open") || dialog.open, false, "detail dialog should close on Escape");
  assert.equal(
    document.activeElement,
    document.getElementById("app-search"),
    "closing modal when trigger app is filtered out must fall back to appToolbarFallbacks()",
  );

  // If the trigger node is detached and replaced by a new node with the same data-focus-key,
  // closing the modal restores focus to the replacement via data-focus-key
  document.querySelector('.category-btn[data-category="All"]').click();
  originalTrigger.focus();
  originalTrigger.click();
  assert.ok(dialog.hasAttribute("open") || dialog.open, "detail dialog should open before trigger replacement");
  const replacementTrigger = originalTrigger.cloneNode(true);
  originalTrigger.replaceWith(replacementTrigger);
  assert.equal(originalTrigger.isConnected, false, "original trigger must be detached after replacement");

  document.getElementById("app-detail-close").click();
  assert.equal(dialog.hasAttribute("open") || dialog.open, false, "detail dialog should close");
  assert.equal(
    document.activeElement,
    replacementTrigger,
    "closing modal when trigger is detached must restore focus by data-focus-key",
  );
});

test("/apps/ reuses cached .app-row DOM nodes across filter, sort, search, connect, disconnect, and detached re-mount", async (t) => {
  const { window, document } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
    },
    seedFlipper: (f, s) => {
      f.dirs.add(APPS_DIR);
      f.dirs.add(`${APPS_DIR}/NFC`);
      f.files.set(`${APPS_DIR}/NFC/nfc_magic.fap`, s.bytes.get("nfc_magic.fap"));
    },
  });

  const subRow = document.querySelector('[data-app-id="subghz_remote"]');
  const nfcRow = document.querySelector('[data-app-id="nfc_magic"]');
  const uartRow = document.querySelector('[data-app-id="uart_terminal"]');
  assert.ok(subRow && nfcRow && uartRow);

  // 1. Sort change reorders in place without recreating rows
  const sortEl = document.getElementById("app-sort");
  sortEl.value = "name";
  sortEl.dispatchEvent(new window.Event("change", { bubbles: true }));
  assert.deepEqual(
    [...document.querySelectorAll(".app-row")],
    [nfcRow, subRow, uartRow],
    "sort must reuse exact .app-row DOM nodes",
  );

  // 2. Category filter detaches unmatched rows and re-mounts the same nodes when cleared
  document.querySelector('.category-btn[data-category="NFC"]').click();
  assert.deepEqual([...document.querySelectorAll(".app-row")], [nfcRow]);
  document.querySelector('.category-btn[data-category="All"]').click();
  assert.deepEqual([...document.querySelectorAll(".app-row")], [nfcRow, subRow, uartRow]);

  // 3. Search reuses cached rows
  const search = document.getElementById("app-search");
  search.value = "uart";
  search.dispatchEvent(new window.Event("input", { bubbles: true }));
  await until(() => document.querySelectorAll(".app-row").length === 1, "debounced search rendered");
  assert.equal(document.querySelector('[data-app-id="uart_terminal"]'), uartRow);
  search.value = "";
  search.dispatchEvent(new window.Event("input", { bubbles: true }));
  await until(() => document.querySelectorAll(".app-row").length === 3, "cleared search rendered");
  assert.deepEqual([...document.querySelectorAll(".app-row")], [nfcRow, subRow, uartRow]);

  // 4. Connect patches mounted rows in place (same node identity, updated badges & actions)
  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");
  assert.equal(document.querySelector('[data-app-id="nfc_magic"]'), nfcRow);
  assert.equal(document.querySelector('[data-app-id="subghz_remote"]'), subRow);
  assert.equal(document.querySelector('[data-app-id="uart_terminal"]'), uartRow);
  assert.equal(nfcRow.querySelector(".app-badge-installed")?.textContent, "Installed");
  assert.ok(nfcRow.querySelector('[data-action="uninstall"]'));
  assert.equal(subRow.querySelector('[data-action="install"]')?.disabled, false);

  // 5. Row detached by reconcileRowAfterAction is patched when it re-enters view
  document.querySelector('.status-filter-btn[data-status="installed"]').click();
  assert.deepEqual([...document.querySelectorAll(".app-row")], [nfcRow]);
  nfcRow.querySelector('[data-action="uninstall"]').click();
  await until(() => document.querySelectorAll(".app-row").length === 0, "nfc_magic detached after uninstall");
  document.querySelector('.status-filter-btn[data-status="all"]').click();
  assert.deepEqual([...document.querySelectorAll(".app-row")], [nfcRow, subRow, uartRow]);
  assert.equal(nfcRow.querySelector(".app-badge-installed"), null, "re-mounted row must clear Installed badge");
  assert.ok(nfcRow.querySelector('[data-action="install"]'), "re-mounted row must restore Install button");

  // 6. Disconnect patches mounted rows in place
  document.getElementById("disconnect").click();
  await until(() => document.getElementById("disconnect").hidden, "disconnected");
  assert.equal(document.querySelector('[data-app-id="nfc_magic"]'), nfcRow);
  assert.equal(document.querySelector('[data-app-id="subghz_remote"]'), subRow);
  assert.equal(document.querySelector('[data-app-id="uart_terminal"]'), uartRow);
  assert.equal(nfcRow.querySelector('[data-action="install"]')?.disabled, true);
});

test("/apps/ debounces #app-search input, cancels pending timer on immediate filter/sort, preserves focus, and keeps 300ms polite announcement delay", async (t) => {
  const { window, document } = await openPage(t);

  const appList = document.getElementById("app-list");
  let listMutations = 0;
  const observer = new window.MutationObserver(() => {
    listMutations++;
  });
  observer.observe(appList, { childList: true });
  t.after(() => observer.disconnect());

  // Rapid typing must coalesce into a single debounced DOM update after ~100ms
  const search = document.getElementById("app-search");
  search.focus();
  for (const val of ["n", "nf", "nfc"]) {
    search.value = val;
    search.dispatchEvent(new window.Event("input", { bubbles: true }));
  }

  // Immediately after typing, list has not yet re-rendered and focus remains in search
  assert.equal(document.querySelectorAll(".app-row").length, 3, "debounced search must not render synchronously");
  assert.equal(listMutations, 0);
  assert.equal(document.activeElement, search);

  // Wait for 100ms search debounce (plus margin); list updates once, polite announcement still pending (~200ms remaining)
  await until(() => document.querySelectorAll(".app-row").length === 1, "coalesced search rendered");
  assert.equal(listMutations, 1, "rapid keystrokes must coalesce into a single list mutation");
  assert.equal(document.querySelector('[data-app-id="nfc_magic"]')?.dataset.appId, "nfc_magic");

  const polite = document.getElementById("a11y-announce-polite");
  assert.ok(polite);
  assert.equal(polite.textContent, "", "polite announcement must still wait for total ~300ms delay");

  await new Promise((r) => setTimeout(r, 250));
  assert.match(polite.textContent, /Showing 1 app.*nfc/i);

  // Typing and immediately clicking a category button must cancel the pending debounce timer and render with latest query
  listMutations = 0;
  search.value = "sub";
  search.dispatchEvent(new window.Event("input", { bubbles: true }));
  document.querySelector('.category-btn[data-category="Sub-GHz"]').click();
  assert.deepEqual(
    [...document.querySelectorAll(".app-row")].map((r) => r.dataset.appId),
    ["subghz_remote"],
    "immediate category click must render immediately using latest state.query",
  );
  // Flush the MutationObserver microtask from the immediate click before waiting
  await Promise.resolve();
  const mutationsAfterClick = listMutations;
  assert.equal(mutationsAfterClick, 1, "immediate category click should produce one list mutation");

  // Wait past the 100ms debounce window to confirm no duplicate stale timer fires
  await new Promise((r) => setTimeout(r, 150));
  assert.equal(listMutations, mutationsAfterClick, "cancelled search timer must not trigger a second render");

  // Preserves data-focus-key when sorting while focus is inside #app-list
  document.querySelector('.category-btn[data-category="All"]').click();
  search.value = "";
  search.dispatchEvent(new window.Event("input", { bubbles: true }));
  await until(() => document.querySelectorAll(".app-row").length === 3, "all rows restored");

  const detailBtn = document.querySelector('[data-app-id="uart_terminal"] .app-detail-trigger');
  detailBtn.focus();
  assert.equal(document.activeElement, detailBtn);

  const sortEl = document.getElementById("app-sort");
  sortEl.value = "name";
  sortEl.dispatchEvent(new window.Event("change", { bubbles: true }));
  assert.equal(document.activeElement, detailBtn, "focus must stay on same data-focus-key control after in-place sort");
});

test("/apps/ #live-screen-btn toggles on connect/disconnect, opens remote modal, and transfers focus on disconnect", async (t) => {
  const { document, flipper, canvasOps } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
    },
  });

  const liveBtn = document.getElementById("live-screen-btn");
  assert.ok(liveBtn, "#live-screen-btn should exist in .device-bar-actions");
  assert.equal(liveBtn.hidden, true, "#live-screen-btn hidden while disconnected");

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");
  assert.equal(flipper.streaming, false, "must not auto-stream on connect");
  assert.equal(liveBtn.hidden, false, "#live-screen-btn visible when connected");
  assert.equal(liveBtn.disabled, false, "#live-screen-btn enabled when connected and idle");

  liveBtn.focus();
  liveBtn.click();
  await until(() => flipper.streaming && canvasOps.putImageData.length >= 1, "stream started on modal open");
  const liveDialog = document.getElementById("live-screen-dialog");
  assert.equal(liveDialog.hasAttribute("open"), true, "live screen modal opened");

  liveDialog.querySelector(".live-modal-close").click();
  await until(() => !flipper.streaming && !liveDialog.hasAttribute("open"), "stream stopped on modal close");
  assert.equal(document.activeElement, liveBtn, "focus returns to #live-screen-btn on modal close");

  // Disconnecting while #live-screen-btn is focused transfers focus to #connect
  liveBtn.focus();
  assert.equal(document.activeElement, liveBtn);
  document.getElementById("disconnect").click();
  await until(() => document.getElementById("connect").hidden === false, "disconnected");
  assert.equal(liveBtn.hidden, true, "#live-screen-btn hidden after disconnect");
  assert.equal(document.activeElement, document.getElementById("connect"), "focus transferred from #live-screen-btn to #connect");
});

test("/apps/ launchApp auto-opens live screen modal and restores focus to triggering control or #live-screen-btn", async (t) => {
  const { document, flipper, canvasOps } = await openPage(t, {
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

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  // Click Open on Flipper without prior focus -> opener falls back to #live-screen-btn
  const openBtn = document.querySelector('[data-app-id="subghz_remote"] [data-action="open"]');
  openBtn.click();
  await until(
    () =>
      flipper.startedApps.length === 1 &&
      flipper.streaming &&
      canvasOps.putImageData.length >= 1 &&
      document.getElementById("live-screen-dialog")?.hasAttribute("open"),
    "launch auto-opened live screen modal and started stream",
  );
  const liveDialog = document.getElementById("live-screen-dialog");
  assert.equal(document.activeElement, liveDialog.querySelector(".live-modal-close"));

  liveDialog.querySelector(".live-modal-close").click();
  await until(() => !flipper.streaming && !liveDialog.hasAttribute("open"), "live screen modal closed");
  assert.equal(
    document.activeElement,
    document.getElementById("live-screen-btn"),
    "focus falls back to #live-screen-btn when opener was document.body",
  );

  // Focusing Open on Flipper before launch transfers focus to .app-download during launch; closing returns focus there
  const openBtn2 = document.querySelector('[data-app-id="subghz_remote"] [data-action="open"]');
  openBtn2.focus();
  openBtn2.click();
  await until(
    () => flipper.startedApps.length === 2 && flipper.streaming && liveDialog.hasAttribute("open"),
    "second launch auto-opened live screen modal",
  );
  liveDialog.querySelector(".live-modal-close").click();
  await until(() => !flipper.streaming && !liveDialog.hasAttribute("open"), "live screen modal closed again");
  assert.equal(
    document.activeElement,
    document.querySelector('[data-app-id="subghz_remote"] .app-download'),
    "focus returns to the row control that held focus when remote modal opened",
  );
});

test("/apps/ Escape over stacked #app-detail-dialog closes only #live-screen-dialog, and disconnect cleans up focus", async (t) => {
  const { window, document, flipper } = await openPage(t, {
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

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  const detailTrigger = document.querySelector('[data-app-id="subghz_remote"] .app-detail-trigger');
  detailTrigger.focus();
  detailTrigger.click();
  const detailDialog = document.getElementById("app-detail-dialog");
  assert.equal(detailDialog.hasAttribute("open"), true, "detail dialog opened");

  const modalOpenBtn = detailDialog.querySelector('#app-detail-actions [data-action="open"]');
  modalOpenBtn.focus();
  modalOpenBtn.click();
  await until(
    () => flipper.streaming && document.getElementById("live-screen-dialog")?.hasAttribute("open"),
    "live screen modal opened over detail dialog",
  );
  const liveDialog = document.getElementById("live-screen-dialog");

  // Document Escape keydown while remote modal is open must NOT close #app-detail-dialog
  document.dispatchEvent(new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true }));
  assert.equal(detailDialog.hasAttribute("open"), true, "#app-detail-dialog must stay open when remote modal is open");

  // Native dialog cancel event on #live-screen-dialog closes only #live-screen-dialog
  liveDialog.dispatchEvent(new window.Event("cancel", { cancelable: true }));
  await until(() => !flipper.streaming && !liveDialog.hasAttribute("open"), "live screen modal closed on cancel");
  assert.equal(detailDialog.hasAttribute("open"), true, "#app-detail-dialog remains open after closing live screen modal");
  assert.equal(
    document.activeElement,
    detailDialog.querySelector("#app-detail-actions .app-detail-download"),
    "focus returns inside #app-detail-dialog",
  );

  // Re-open live screen modal over #app-detail-dialog, then disconnect -> closes remote modal without stranding focus
  detailDialog.querySelector('#app-detail-actions [data-action="open"]').click();
  await until(() => flipper.streaming && liveDialog.hasAttribute("open"), "live screen modal re-opened");
  document.getElementById("disconnect").click();
  await until(() => document.getElementById("connect").hidden === false && !liveDialog.hasAttribute("open"), "disconnected");
  assert.equal(flipper.streaming, false, "stream stopped on disconnect");
  assert.equal(liveDialog.hasAttribute("open"), false, "live screen modal closed on disconnect");
  assert.notEqual(document.activeElement, document.body, "focus must not be stranded on document.body");
  assert.equal(document.activeElement?.hidden, false, "restored focus target must not be hidden");
});

test("/apps/ PackQueue install and uninstall transfers pause and resume live screen streaming", async (t) => {
  let releaseDownload;
  const downloadGate = new Promise((r) => (releaseDownload = r));
  let releaseDelete;
  const deleteGate = new Promise((r) => (releaseDelete = r));

  const { document, flipper, canvasOps } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
    },
    seedFlipper: (f) => {
      const origHandle = f._handle.bind(f);
      f._handle = (m) => {
        if (m.content === "storageDeleteRequest") {
          deleteGate.then(() => origHandle(m));
          return;
        }
        return origHandle(m);
      };
    },
    fetchOverride: async (url, init, { defaultFetch }) => {
      if (String(url) === "/api/apps/download/flpw-003/nfc_magic.fap") {
        await downloadGate;
      }
      return defaultFetch(url, init);
    },
  });

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  // Open live screen modal so streaming is active
  document.getElementById("live-screen-btn").click();
  await until(() => flipper.streaming && canvasOps.putImageData.length >= 1, "live screen streaming");

  // Enqueue install -> pauses stream and disables #live-screen-btn
  document.querySelector('[data-app-id="nfc_magic"] [data-action="install"]').click();
  await until(() => !flipper.streaming, "stream paused during install");
  assert.equal(document.getElementById("live-screen-btn").disabled, true, "#live-screen-btn disabled during transfer");
  assert.ok(flipper.received.some((m) => m.content === "guiStopScreenStreamRequest"));

  // Finish install -> resumes stream
  releaseDownload();
  await until(
    () =>
      document.querySelector('[data-app-id="nfc_magic"] [data-action="uninstall"]') &&
      flipper.streaming &&
      document.getElementById("live-screen-btn").disabled === false,
    "install finished and stream resumed",
  );

  // Enqueue uninstall -> pauses stream again
  const stopsBeforeUninstall = flipper.received.filter((m) => m.content === "guiStopScreenStreamRequest").length;
  document.querySelector('[data-app-id="nfc_magic"] [data-action="uninstall"]').click();
  await until(
    () =>
      !flipper.streaming &&
      flipper.received.filter((m) => m.content === "guiStopScreenStreamRequest").length > stopsBeforeUninstall,
    "stream paused during uninstall",
  );

  // Finish uninstall -> resumes stream
  releaseDelete();
  await until(
    () =>
      document.querySelector('[data-app-id="nfc_magic"] [data-action="install"]') &&
      flipper.streaming,
    "uninstall finished and stream resumed",
  );

  document.querySelector("#live-screen-dialog .live-modal-close").click();
  await until(() => !flipper.streaming, "stream stopped on cleanup");
});

test("/apps/ ERROR_APP_SYSTEM_LOCKED renders Open Live Screen recovery button in row and detail modal", async (t) => {
  const { document, flipper, canvasOps } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
      appStartError: "ERROR_APP_SYSTEM_LOCKED",
    },
    seedFlipper: (f, s) => {
      f.dirs.add(APPS_DIR);
      f.dirs.add(`${APPS_DIR}/Sub-GHz`);
      f.files.set(`${APPS_DIR}/Sub-GHz/subghz_remote.fap`, s.bytes.get("subghz_remote.fap"));
    },
  });

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  // Launch from app row -> fails with ERROR_APP_SYSTEM_LOCKED and renders Open Live Screen recovery button
  document.querySelector('[data-app-id="subghz_remote"] [data-action="open"]').click();
  await until(
    () => document.querySelector('[data-app-id="subghz_remote"] .app-error button'),
    "row locked error recovery button rendered",
  );
  const rowRecoveryBtn = document.querySelector('[data-app-id="subghz_remote"] .app-error button');
  assert.equal(rowRecoveryBtn.textContent, "Open Live Screen");
  assert.equal(document.getElementById("live-screen-dialog"), null, "live screen modal does not auto-open on launch error");

  // Clicking row recovery button opens live screen modal without opening detail dialog
  rowRecoveryBtn.focus();
  rowRecoveryBtn.click();
  await until(
    () => flipper.streaming && canvasOps.putImageData.length >= 1 && document.getElementById("live-screen-dialog")?.hasAttribute("open"),
    "live screen opened from row recovery button",
  );
  assert.equal(document.getElementById("app-detail-dialog").hasAttribute("open"), false, "row recovery click must not open detail modal");
  const liveDialog = document.getElementById("live-screen-dialog");
  liveDialog.querySelector(".live-modal-close").click();
  await until(() => !flipper.streaming && !liveDialog.hasAttribute("open"), "live screen closed");
  assert.equal(document.activeElement, rowRecoveryBtn, "focus returns to row recovery button on close");

  // Open detail modal -> #app-detail-error also shows Open Live Screen recovery button
  document.querySelector('[data-app-id="subghz_remote"] .app-detail-trigger').click();
  const detailDialog = document.getElementById("app-detail-dialog");
  assert.equal(detailDialog.hasAttribute("open"), true);
  const modalRecoveryBtn = document.querySelector("#app-detail-error button");
  assert.ok(modalRecoveryBtn, "detail modal error should render Open Live Screen button");
  assert.equal(modalRecoveryBtn.textContent, "Open Live Screen");

  modalRecoveryBtn.focus();
  modalRecoveryBtn.click();
  await until(() => flipper.streaming && liveDialog.hasAttribute("open"), "live screen opened from detail modal recovery button");
  liveDialog.querySelector(".live-modal-close").click();
  await until(() => !flipper.streaming && !liveDialog.hasAttribute("open"), "live screen closed");
  assert.equal(document.activeElement, modalRecoveryBtn, "focus returns to detail modal recovery button");

  // Disconnect -> removes Open Live Screen and Retry buttons from row and detail modal while keeping Dismiss
  document.getElementById("disconnect").click();
  await until(() => document.getElementById("connect").hidden === false, "disconnected");
  assert.equal(document.querySelector('[data-app-id="subghz_remote"] .app-error .app-error-live-screen'), null, "row Open Live Screen button hidden after disconnect");
  assert.equal(document.querySelector("#app-detail-error .app-error-live-screen"), null, "detail modal Open Live Screen button hidden after disconnect");
  assert.equal(document.querySelector('[data-app-id="subghz_remote"] .app-error [data-focus-key$=":retry"]'), null, "row Retry button hidden after disconnect");
  assert.equal(document.querySelector('#app-detail-error [data-focus-key$=":retry"]'), null, "detail modal Retry button hidden after disconnect");
  const modalDismissAfterDisconnect = document.querySelector('#app-detail-error [data-focus-key$=":dismiss"]');
  assert.ok(modalDismissAfterDisconnect, "Dismiss button stays available after disconnect");
  assert.equal(document.activeElement, modalDismissAfterDisconnect, "focus moves safely to remaining Dismiss button on disconnect");
  modalDismissAfterDisconnect.click();
  assert.equal(document.getElementById("app-detail-error").hidden, true, "Dismiss hides detail modal error");
  assert.equal(document.activeElement, document.getElementById("app-detail-close"), "focus moves safely to detail close button after Dismiss");
});

test("/apps/ blocks install pre-write on low sdFree and renders /files/ link in row, modal, and assertive announcement", async (t) => {
  const { document, flipper } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
      freeSpace: 16 * 1024, // Below 32 KiB FAT cluster margin + .fap size
    },
  });

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");
  assert.match(document.getElementById("device-summary").textContent, /SD card 16 KB free/);

  flipper.received.length = 0;
  document.querySelector('[data-app-id="nfc_magic"] [data-action="install"]').click();

  await until(() => document.querySelector('[data-app-id="nfc_magic"] .app-error'), "no-free-space row error");

  const writeRpcs = flipper.received.filter((m) => m.content === "storageWriteRequest");
  assert.equal(writeRpcs.length, 0, "storageWriteRequest must not be sent when sdFree is insufficient");

  const rowErr = document.querySelector('[data-app-id="nfc_magic"] .app-error');
  assert.match(rowErr.textContent, /Not enough free space/i);
  const rowLink = rowErr.querySelector('a[href="/files/"]');
  assert.ok(rowLink, "row error must render inline /files/ link");
  assert.equal(rowLink.textContent, "Open Files to free space");

  const assertive = document.getElementById("a11y-announce-assertive");
  assert.match(assertive.textContent, /NFC Magic:.*Not enough free space/i);

  // Open detail modal and verify #app-detail-error also renders the message and /files/ link
  document.querySelector('[data-app-id="nfc_magic"] .app-detail-trigger').click();
  const modalErr = document.getElementById("app-detail-error");
  assert.equal(modalErr.hidden, false);
  assert.match(modalErr.textContent, /Not enough free space/i);
  const modalLink = modalErr.querySelector('a[href="/files/"]');
  assert.ok(modalLink, "modal error must render inline /files/ link");
  assert.equal(modalLink.textContent, "Open Files to free space");
});

test("/apps/ translates ERROR_STORAGE_INTERNAL and ERROR_STORAGE_NOT_READY with appropriate /files/ recovery link", async (t) => {
  const { document, flipper } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
      failWritePath: `${APPS_DIR}/NFC/nfc_magic.fap`,
    },
  });

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  // Trigger ERROR_STORAGE_INTERNAL while detail modal is open
  document.querySelector('[data-app-id="nfc_magic"] .app-detail-trigger').click();
  const dialog = document.getElementById("app-detail-dialog");
  dialog.querySelector('#app-detail-actions [data-action="install"]').click();

  const modalErr = document.getElementById("app-detail-error");
  await until(
    () => !modalErr.hidden && /internal storage error/i.test(modalErr.textContent),
    "translated ERROR_STORAGE_INTERNAL in modal",
  );
  assert.match(modalErr.textContent, /SD card has free space/i);
  assert.equal(modalErr.querySelector('a[href="/files/"]')?.textContent, "Open Files to free space");

  const rowErr = document.querySelector('[data-app-id="nfc_magic"] .app-error');
  assert.match(rowErr.textContent, /internal storage error/i);
  assert.equal(rowErr.querySelector('a[href="/files/"]')?.textContent, "Open Files to free space");

  // Close modal, simulate SD card removal (ERROR_STORAGE_NOT_READY) on another app install
  document.getElementById("app-detail-close").click();
  flipper.opts.sd = false;
  document.querySelector('[data-app-id="uart_terminal"] [data-action="install"]').click();

  await until(
    () => /Storage is not ready/i.test(document.querySelector('[data-app-id="uart_terminal"] .app-error')?.textContent || ""),
    "translated ERROR_STORAGE_NOT_READY in row",
  );
  const notReadyErr = document.querySelector('[data-app-id="uart_terminal"] .app-error');
  assert.match(notReadyErr.textContent, /Make sure an SD card is inserted and mounted/i);
  assert.equal(notReadyErr.querySelector('a[href="/files/"]'), null, "ERROR_STORAGE_NOT_READY must not show /files/ link");

  // Post-operation storageInfo("/ext") also detected SD card removal gracefully without unhandled rejection
  assert.match(document.getElementById("device-summary").textContent, /No SD card/);
});

test("/apps/ refreshes sdFree in device bar after install and uninstall", async (t) => {
  const { document, flipper } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
      freeSpace: 10 * 1024 * 1024, // 10.0 MB
    },
  });

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");
  assert.match(document.getElementById("device-summary").textContent, /SD card 10\.0 MB free/);

  // Simulate SD free space decreasing after install
  flipper.opts.freeSpace = 8 * 1024 * 1024;
  document.querySelector('[data-app-id="nfc_magic"] [data-action="install"]').click();
  await until(
    () => document.querySelector('[data-app-id="nfc_magic"] .app-badge-installed')?.textContent === "Installed",
    "nfc_magic installed",
  );
  assert.match(
    document.getElementById("device-summary").textContent,
    /SD card 8\.0 MB free/,
    "device bar must refresh sdFree after install",
  );

  // Simulate SD free space increasing after uninstall
  flipper.opts.freeSpace = 9 * 1024 * 1024;
  document.querySelector('[data-app-id="nfc_magic"] [data-action="uninstall"]').click();
  await until(
    () => document.querySelector('[data-app-id="nfc_magic"] [data-action="install"]'),
    "nfc_magic uninstalled",
  );
  assert.match(
    document.getElementById("device-summary").textContent,
    /SD card 9\.0 MB free/,
    "device bar must refresh sdFree after uninstall",
  );
});

test("/apps/ restores focus on Escape for deep-linked ?app= modal on load and popstate (visible row and filtered-out fallback)", async (t) => {
  // 1. Initial load with /apps/?app=nfc_magic (row visible): Escape returns focus to matching .app-detail-trigger
  const { window, document } = await openPage(t, {
    url: "https://flipware-fw.dev/apps/?app=nfc_magic",
  });
  const dialog = document.getElementById("app-detail-dialog");
  assert.equal(dialog.hasAttribute("open"), true);
  assert.equal(document.activeElement, document.getElementById("app-detail-close"));

  document.dispatchEvent(new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true, cancelable: true }));
  assert.equal(dialog.hasAttribute("open"), false);
  const nfcTrigger = document.querySelector('[data-app-id="nfc_magic"] .app-detail-trigger');
  assert.ok(nfcTrigger);
  assert.equal(document.activeElement, nfcTrigger, "Escape on deep-linked modal must focus matching .app-detail-trigger");

  // 2. Initial load with /apps/?category=Sub-GHz&app=nfc_magic (row filtered out): Escape falls back to #app-search
  const { window: filteredWin, document: filteredDoc } = await openPage(t, {
    url: "https://flipware-fw.dev/apps/?category=Sub-GHz&app=nfc_magic",
    expectedAppCount: 1,
  });
  const filteredDialog = filteredDoc.getElementById("app-detail-dialog");
  assert.equal(filteredDialog.hasAttribute("open"), true);
  assert.equal(filteredDoc.querySelector('[data-app-id="nfc_magic"]'), null, "nfc_magic row should be filtered out");
  assert.equal(filteredDoc.activeElement, filteredDoc.getElementById("app-detail-close"));

  filteredDoc.dispatchEvent(
    new filteredWin.KeyboardEvent("keydown", { key: "Escape", bubbles: true, cancelable: true }),
  );
  assert.equal(filteredDialog.hasAttribute("open"), false);
  assert.equal(
    filteredDoc.activeElement,
    filteredDoc.getElementById("app-search"),
    "Escape on filtered-out deep-linked modal must fall back to #app-search",
  );

  // 3. popstate navigation from clean page with activeElement on body -> visible row trigger
  const { window: popWin, document: popDoc } = await openPage(t);
  const popDialog = popDoc.getElementById("app-detail-dialog");
  assert.equal(popDoc.activeElement, popDoc.body);

  popWin.history.pushState(null, "", "/apps/?app=subghz_remote");
  popWin.dispatchEvent(new popWin.PopStateEvent("popstate"));
  assert.equal(popDialog.hasAttribute("open"), true);
  assert.equal(popDoc.activeElement, popDoc.getElementById("app-detail-close"));

  // Switching an already-open modal via popstate keeps the original focus record intact
  popWin.history.pushState(null, "", "/apps/?app=nfc_magic");
  popWin.dispatchEvent(new popWin.PopStateEvent("popstate"));
  assert.equal(popDialog.hasAttribute("open"), true);
  assert.equal(popDoc.getElementById("app-detail-title").textContent, "NFC Magic");

  popDoc.dispatchEvent(new popWin.KeyboardEvent("keydown", { key: "Escape", bubbles: true, cancelable: true }));
  assert.equal(popDialog.hasAttribute("open"), false);
  const subTrigger = popDoc.querySelector('[data-app-id="subghz_remote"] .app-detail-trigger');
  assert.equal(
    popDoc.activeElement,
    subTrigger,
    "Escape after popstate modal switch must restore original trigger focus record",
  );

  // 4. popstate navigation to filtered-out app while activeElement is body -> #app-search fallback
  subTrigger.blur();
  assert.equal(popDoc.activeElement, popDoc.body);
  popWin.history.pushState(null, "", "/apps/?category=NFC&app=subghz_remote");
  popWin.dispatchEvent(new popWin.PopStateEvent("popstate"));
  assert.equal(popDialog.hasAttribute("open"), true);
  assert.equal(popDoc.querySelector('[data-app-id="subghz_remote"]'), null);

  popDoc.dispatchEvent(new popWin.KeyboardEvent("keydown", { key: "Escape", bubbles: true, cancelable: true }));
  assert.equal(popDialog.hasAttribute("open"), false);
  assert.equal(
    popDoc.activeElement,
    popDoc.getElementById("app-search"),
    "Escape after popstate to filtered-out app must fall back to #app-search",
  );
});

test("/apps/ catalog failure renders inline Retry button that re-fetches /api/apps without dropping USB session", async (t) => {
  let failCatalog = true;
  const { document, window } = await openPage(t, {
    waitForApps: false,
    fetchOverride: async (url, init, { defaultFetch }) => {
      const parsed = new URL(String(url), "https://flipware-fw.dev");
      if (failCatalog && (parsed.pathname === "/api/apps" || parsed.hostname === "api.github.com")) {
        return new Response("{}", { status: 503 });
      }
      return defaultFetch(url, init);
    },
  });

  await until(() => document.getElementById("catalog-status").classList.contains("bad"), "catalog error rendered");
  const retryBtn = document.getElementById("catalog-status").querySelector("button.btn-inline");
  assert.ok(retryBtn, "catalog error renders inline Retry button");
  assert.equal(retryBtn.textContent, "Retry");
  assert.equal(retryBtn.dataset.focusKey, "status:catalog-status:retry");

  // Connect Flipper while catalog is failed, then click Retry -> catalog loads and USB stays connected
  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected before retry");

  failCatalog = false;
  retryBtn.focus();
  retryBtn.click();
  await until(
    () =>
      document.querySelectorAll(".app-row").length === 3 &&
      window.document.activeElement === document.getElementById("app-search"),
    "catalog loaded and focus restored on Retry",
  );
  assert.equal(document.getElementById("catalog-status").textContent, "");
  assert.ok(document.getElementById("device-summary").textContent.includes("Connected:"), "USB session preserved across catalog retry");
});

test("/apps/ USB connect failure renders inline Retry and Troubleshooting FAQ link and recovers on Retry", async (t) => {
  let attempt = 0;
  const unlockedFlipper = new MockFlipper(await loadProto(), {
    firmwareOrigin: "Flipware",
    firmwareVersion: "flpw-003",
    firmwareApiMajor: "88",
    firmwareApiMinor: "3",
  });
  const { document } = await openPage(t, {
    requestPortImpl: async () => {
      attempt++;
      if (attempt === 1) {
        throw new DOMException("Access denied", "SecurityError");
      }
      if (attempt === 2) {
        const port = fakePort(unlockedFlipper);
        port.open = async () => {
          throw new DOMException("Port busy", "InvalidStateError");
        };
        return port;
      }
      return fakePort(unlockedFlipper);
    },
  });

  document.getElementById("connect").click();
  await until(() => document.getElementById("connect-status").classList.contains("bad"), "request error rendered");
  const statusEl = document.getElementById("connect-status");
  assert.match(statusEl.textContent, /Couldn't open the list of USB devices:/);
  assert.equal(statusEl.querySelector("button.btn-inline")?.textContent, "Retry");
  assert.equal(statusEl.querySelector('a.status-link[href="/faq/#no-answer"]')?.textContent, "Troubleshooting FAQ");

  statusEl.querySelector("button.btn-inline").focus();
  statusEl.querySelector("button.btn-inline").click();
  await until(() => /already in use|another app|tab/i.test(statusEl.textContent), "port open error rendered");
  assert.equal(statusEl.querySelector("button.btn-inline")?.textContent, "Retry");
  assert.equal(statusEl.querySelector('a.status-link[href="/faq/#no-answer"]')?.textContent, "Troubleshooting FAQ");

  statusEl.querySelector("button.btn-inline").focus();
  statusEl.querySelector("button.btn-inline").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected on Retry");
  assert.equal(document.getElementById("connect-status").textContent, "Connected.");
  assert.equal(document.activeElement, document.getElementById("disconnect"));
});

test("/apps/ per-item install and launch errors render Retry and Dismiss in row and detail modal with focus restoration", async (t) => {
  let failDownload = true;
  const { document, flipper } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
    },
    fetchOverride: async (url, init, { defaultFetch }) => {
      if (failDownload && String(url).includes("nfc_magic.fap")) {
        return new Response(JSON.stringify({ error: "Upstream 502" }), { status: 502 });
      }
      return defaultFetch(url, init);
    },
  });

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  // Trigger install failure on nfc_magic
  document.querySelector('[data-app-id="nfc_magic"] [data-action="install"]').click();
  await until(() => document.querySelector('[data-app-id="nfc_magic"] .app-error'), "install error rendered");

  const rowErr = document.querySelector('[data-app-id="nfc_magic"] .app-error');
  const rowRetry = rowErr.querySelector('[data-focus-key="row:nfc_magic:error:retry"]');
  const rowDismiss = rowErr.querySelector('[data-focus-key="row:nfc_magic:error:dismiss"]');
  assert.ok(rowRetry, "row error has Retry button");
  assert.equal(rowRetry.textContent, "Retry");
  assert.ok(rowDismiss, "row error has Dismiss button");
  assert.equal(rowDismiss.textContent, "Dismiss");

  // Dismiss from row -> removes error and moves focus to a valid control in the row
  rowDismiss.focus();
  rowDismiss.click();
  assert.equal(document.querySelector('[data-app-id="nfc_magic"] .app-error'), null, "row error cleared on Dismiss");
  const nfcRow = document.querySelector('[data-app-id="nfc_magic"]');
  assert.ok(nfcRow.contains(document.activeElement), "focus moved to a valid control inside the app row");

  // Trigger install failure again, open detail modal, and click Retry in modal -> succeeds
  document.querySelector('[data-app-id="nfc_magic"] [data-action="install"]').click();
  await until(() => document.querySelector('[data-app-id="nfc_magic"] .app-error'), "second install error");
  document.querySelector('[data-app-id="nfc_magic"] .app-detail-trigger').click();
  const modalErr = document.getElementById("app-detail-error");
  assert.equal(modalErr.hidden, false);
  const modalRetry = modalErr.querySelector('[data-focus-key="detail:nfc_magic:error:retry"]');
  assert.ok(modalRetry, "detail modal error has Retry button");

  failDownload = false;
  modalRetry.focus();
  modalRetry.click();
  await until(
    () => flipper.files.has(`${APPS_DIR}/NFC/nfc_magic.fap`) && modalErr.hidden,
    "nfc_magic installed on modal Retry",
  );
  assert.equal(document.querySelector('[data-app-id="nfc_magic"] .app-error'), null);
});

test("/apps/ cancels queued and active installs cleanly and supports batch Cancel queue", async (t) => {
  let activeFetchSignal = null;
  const abortedUrls = [];

  const { document, flipper } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
    },
    fetchOverride: async (url, init = {}, { defaultFetch }) => {
      if (String(url).endsWith(".fap")) {
        activeFetchSignal = init.signal || null;
        return new Promise((_resolve, reject) => {
          const onAbort = () => {
            abortedUrls.push(String(url));
            const err = new Error("Aborted");
            err.name = "AbortError";
            reject(err);
          };
          if (init.signal?.aborted) return onAbort();
          init.signal?.addEventListener("abort", onAbort, { once: true });
        });
      }
      return defaultFetch(url, init);
    },
  });

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  // Enqueue two installs: first becomes active (blocked in fetch), second is queued
  document.querySelector('[data-app-id="nfc_magic"] [data-action="install"]').click();
  await until(() => document.querySelector('[data-app-id="nfc_magic"] [data-action="cancel"]'), "nfc_magic active cancel button");
  document.querySelector('[data-app-id="subghz_remote"] [data-action="install"]').click();
  await until(() => document.querySelector('[data-app-id="subghz_remote"] [data-action="cancel"]'), "subghz_remote queued cancel button");

  // Batch Cancel queue button is visible when multiple jobs are active/queued
  const cancelQueueBtn = document.getElementById("cancel-queue-btn");
  assert.equal(cancelQueueBtn.hidden, false, "#cancel-queue-btn visible for multi-job queue");

  // 1. Cancel only the queued item -> active fetch keeps running
  document.querySelector('[data-app-id="subghz_remote"] [data-action="cancel"]').click();
  await until(() => document.querySelector('[data-app-id="subghz_remote"] [data-action="install"]'), "queued app restored to Install");
  assert.equal(activeFetchSignal?.aborted, false, "cancelling queued item must not abort active download");

  // 2. Cancel the active item -> aborts fetch immediately with no red error banner
  document.querySelector('[data-app-id="nfc_magic"] [data-action="cancel"]').click();
  await until(() => document.querySelector('[data-app-id="nfc_magic"] [data-action="install"]'), "active app restored to Install");
  assert.equal(abortedUrls.length, 1);
  assert.equal(document.getElementById("connect-status").classList.contains("bad"), false, "cancelled install must not show red error banner");
  assert.equal(document.querySelector(".app-error:not([hidden])"), null, "cancelled install must not show row error");
  assert.equal(flipper.files.has(`${APPS_DIR}/NFC/nfc_magic.fap`), false);

  // 3. Batch Cancel queue clears active + queued jobs together
  document.querySelector('[data-app-id="nfc_magic"] [data-action="install"]').click();
  await until(() => document.querySelector('[data-app-id="nfc_magic"] [data-action="cancel"]'), "nfc_magic active again");
  document.querySelector('[data-app-id="subghz_remote"] [data-action="install"]').click();
  await until(() => !cancelQueueBtn.hidden, "cancel-queue-btn visible again");
  cancelQueueBtn.click();
  await until(
    () =>
      cancelQueueBtn.hidden &&
      document.querySelector('[data-app-id="nfc_magic"] [data-action="install"]') &&
      document.querySelector('[data-app-id="subghz_remote"] [data-action="install"]'),
    "batch cancel cleared all jobs",
  );
  assert.equal(document.getElementById("connect-status").classList.contains("bad"), false);
  assert.equal(document.querySelector(".app-error:not([hidden])"), null);
});

test("/apps/ Uninstall opens accessible #confirm-dialog, supports Cancel/Escape/focus-trap, and deletes only on confirm", async (t) => {
  const { window, document, flipper } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
    },
    seedFlipper: (f, s) => {
      f.dirs.add(APPS_DIR);
      f.dirs.add(`${APPS_DIR}/GPIO`);
      f.files.set(`${APPS_DIR}/GPIO/uart_terminal.fap`, s.bytes.get("uart_terminal.fap"));
    },
  });

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  const dialog = document.getElementById("confirm-dialog");
  const cancelBtn = document.getElementById("confirm-cancel");
  const okBtn = document.getElementById("confirm-ok");
  const uninstallBtn = document.querySelector('[data-app-id="uart_terminal"] [data-action="uninstall"]');

  // 1. Click Uninstall -> opens modal naming app, focuses Cancel, does not delete yet
  uninstallBtn.focus();
  uninstallBtn.click();
  assert.equal(dialog.hasAttribute("open"), true);
  assert.match(document.getElementById("confirm-title").textContent, /Uninstall UART Terminal/i);
  assert.equal(document.activeElement, cancelBtn, "safe Cancel button receives initial focus");
  assert.equal(flipper.files.has(`${APPS_DIR}/GPIO/uart_terminal.fap`), true);

  // Focus trap: Shift+Tab from first button wraps to okBtn
  const shiftTab = new window.KeyboardEvent("keydown", { key: "Tab", shiftKey: true, bubbles: true, cancelable: true });
  dialog.dispatchEvent(shiftTab);
  assert.equal(shiftTab.defaultPrevented, true);
  assert.equal(document.activeElement, okBtn);

  // Click Cancel -> closes without deleting and restores focus to trigger
  cancelBtn.click();
  assert.equal(dialog.hasAttribute("open"), false);
  assert.equal(flipper.files.has(`${APPS_DIR}/GPIO/uart_terminal.fap`), true);
  assert.equal(document.activeElement, uninstallBtn);

  // 2. Escape cancels without deleting and restores focus
  uninstallBtn.click();
  assert.equal(dialog.hasAttribute("open"), true);
  dialog.dispatchEvent(new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true, cancelable: true }));
  assert.equal(dialog.hasAttribute("open"), false);
  assert.equal(flipper.files.has(`${APPS_DIR}/GPIO/uart_terminal.fap`), true);
  assert.equal(document.activeElement, uninstallBtn);

  // 3. Confirming deletes the .fap
  uninstallBtn.click();
  okBtn.click();
  await until(() => !flipper.files.has(`${APPS_DIR}/GPIO/uart_terminal.fap`), "app deleted after confirm");
});

test("/apps/ #app-detail-dialog mounts modal live regions, announces modal actions, surfaces errors once via role=alert, and restores on close", async (t) => {
  const { window, document, flipper } = await openPage(t, {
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

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  const errEl = document.getElementById("app-detail-error");
  assert.equal(errEl.getAttribute("role"), "alert", "#app-detail-error must carry role=alert");
  assert.equal(errEl.getAttribute("aria-atomic"), "true", "#app-detail-error must carry aria-atomic=true");
  assert.equal(errEl.hasAttribute("hidden"), false, "#app-detail-error must remain mounted without hidden attribute");
  assert.equal(errEl.textContent, "", "#app-detail-error starts empty");
  const errActionsEl = document.getElementById("app-detail-error-actions");
  assert.ok(errActionsEl, "#app-detail-error-actions sibling container exists");
  assert.equal(errActionsEl.hidden, true, "#app-detail-error-actions starts hidden when empty");

  // Open detail modal for installed app
  const trigger = document.querySelector('[data-app-id="subghz_remote"] .app-detail-trigger');
  trigger.focus();
  trigger.click();

  const dialog = document.getElementById("app-detail-dialog");
  assert.ok(dialog.hasAttribute("open") || dialog.open, "detail dialog should open");

  const modalPolite = dialog.querySelector('[data-a11y-announce="polite"]');
  const modalAssertive = dialog.querySelector('[data-a11y-announce="assertive"]');
  assert.ok(modalPolite, "modal polite live region mounted inside #app-detail-dialog");
  assert.ok(modalAssertive, "modal assertive live region mounted inside #app-detail-dialog");
  assert.equal(modalPolite.getAttribute("role"), "status");
  assert.equal(modalPolite.getAttribute("aria-live"), "polite");
  assert.equal(modalAssertive.getAttribute("role"), "alert");
  assert.equal(modalAssertive.getAttribute("aria-live"), "assertive");

  // Trigger launch from inside modal -> polite announcement routes to modal polite region and auto-opens live screen modal
  const modalOpenBtn = dialog.querySelector('#app-detail-actions [data-action="open"]');
  assert.ok(modalOpenBtn, "modal exposes Open on Flipper button");
  modalOpenBtn.click();
  await until(
    () =>
      /Opened Sub-GHz Remote on Flipper/i.test(modalPolite.textContent) &&
      document.getElementById("live-screen-dialog")?.hasAttribute("open"),
    "launch announced in modal polite live region and live screen modal opened",
  );
  document.querySelector("#live-screen-dialog .live-modal-close").click();
  await until(
    () => !flipper.streaming && !document.getElementById("live-screen-dialog")?.hasAttribute("open"),
    "live screen modal closed before testing detail modal error",
  );

  // Trigger launch failure while modal is open -> rendered in #app-detail-error (role="alert") ONLY, not duplicated in modalAssertive
  flipper.opts.appStartError = "ERROR_APP_SYSTEM_LOCKED";
  dialog.querySelector('#app-detail-actions [data-action="open"]').click();
  await until(() => !errEl.hasAttribute("hidden") && /Another app is already running/i.test(errEl.textContent), "modal error shown");
  assert.equal(errEl.querySelector("a, button"), null, "#app-detail-error must contain only plain text, no interactive controls");
  assert.equal(errActionsEl.hidden, false, "#app-detail-error-actions shown for locked recovery control");
  const modalLiveBtn = errActionsEl.querySelector("button");
  assert.ok(modalLiveBtn, "#app-detail-error-actions renders Open Live Screen button");
  assert.equal(modalLiveBtn.dataset.focusKey, "detail:subghz_remote:error-live-screen");
  assert.equal(
    modalAssertive.textContent,
    "",
    "modal-displayed error must not be duplicated into modal assertive live region",
  );

  // Close modal via Escape -> cleans up modal regions and restores focus + document.body routing
  document.dispatchEvent(new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true }));
  assert.equal(dialog.hasAttribute("open") || dialog.open, false);
  assert.equal(dialog.querySelector('[data-a11y-announce="polite"]'), null);
  assert.equal(dialog.querySelector('[data-a11y-announce="assertive"]'), null);
  assert.equal(document.activeElement, trigger);

  // Triggering a launch failure with modal closed announces via document.body assertive region
  document.querySelector('[data-app-id="subghz_remote"] [data-action="open"]').click();
  await until(
    () => /Another app is already running/i.test(document.getElementById("a11y-announce-assertive")?.textContent || ""),
    "closed-modal error announced via document.body assertive region",
  );
});

test("/apps/ sets app-specific aria-label on rendered, patched, and modal Install to SD buttons", async (t) => {
  const { document } = await openPage(t, {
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

  // 1. Rendered catalog rows (disconnected / disabled) expose Install to SD: <appName>
  const initialButtons = [...document.querySelectorAll(".app-install-btn")];
  assert.deepEqual(
    initialButtons.map((b) => [b.textContent, b.getAttribute("aria-label"), b.disabled]),
    [
      ["Install to SD", "Install to SD: Sub-GHz Remote", true],
      ["Install to SD", "Install to SD: NFC Magic", true],
      ["Install to SD", "Install to SD: UART Terminal", true],
    ],
  );

  // 2. Detail modal Install to SD button exposes the same aria-label
  document.querySelector('[data-app-id="nfc_magic"] .app-detail-trigger').click();
  const modalInstallBtn = document.querySelector("#app-detail-actions .app-install-btn");
  assert.ok(modalInstallBtn, "detail modal should render Install to SD button");
  assert.equal(modalInstallBtn.textContent, "Install to SD");
  assert.equal(modalInstallBtn.getAttribute("aria-label"), "Install to SD: NFC Magic");

  // 3. Connect and uninstall Sub-GHz Remote -> patchAppRow rebuilds Install to SD with aria-label
  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  const nfcConnectedBtn = document.querySelector('[data-app-id="nfc_magic"] .app-install-btn');
  assert.equal(nfcConnectedBtn.disabled, false);
  assert.equal(nfcConnectedBtn.textContent, "Install to SD");
  assert.equal(nfcConnectedBtn.getAttribute("aria-label"), "Install to SD: NFC Magic");

  document.querySelector('[data-app-id="subghz_remote"] [data-action="uninstall"]').click();
  await until(
    () => document.querySelector('[data-app-id="subghz_remote"] [data-action="install"]'),
    "subghz_remote patched back to Install to SD",
  );
  const patchedBtn = document.querySelector('[data-app-id="subghz_remote"] .app-install-btn');
  assert.equal(patchedBtn.textContent, "Install to SD");
  assert.equal(patchedBtn.getAttribute("aria-label"), "Install to SD: Sub-GHz Remote");
});

test("/apps/ omits aria-label on Install to SD button when app name, id, and file are empty", async (t) => {
  const { document } = await openPage(t, {
    catalogOverride: {
      apps: [
        {
          id: "",
          name: "",
          category: "Misc",
          sd_category: "Misc",
          version: "1.0",
          api_version: "88.3",
          description: "Nameless test entry.",
          file: "",
        },
      ],
    },
  });

  const btn = document.querySelector(".app-install-btn");
  assert.ok(btn, "install button should render for nameless entry");
  assert.equal(btn.textContent, "Install to SD");
  assert.equal(btn.getAttribute("aria-label"), null);
});

test("/apps/ hydrates initial filters from URL, syncs changes, omits defaults, and preserves unrelated params", async (t) => {
  const { window, document } = await openPage(t, {
    url: "https://flipware-fw.dev/apps/?category=NFC&q=magic&sort=name&utm_source=docs#top",
    expectedAppCount: 1,
  });

  // Initial controls and rendered list hydrated from URL
  assert.equal(document.getElementById("app-search").value, "magic");
  assert.equal(document.getElementById("app-sort").value, "name");
  const nfcBtn = document.querySelector('.category-btn[data-category="NFC"]');
  assert.equal(nfcBtn.classList.contains("active"), true);
  assert.equal(nfcBtn.getAttribute("aria-pressed"), "true");
  assert.deepEqual(
    [...document.querySelectorAll(".app-row")].map((r) => r.dataset.appId),
    ["nfc_magic"],
  );

  // Reset filters to defaults -> default params omitted, unrelated utm_source and hash preserved
  const search = document.getElementById("app-search");
  search.value = "";
  search.dispatchEvent(new window.Event("input", { bubbles: true }));
  document.querySelector('.category-btn[data-category="All"]').click();
  const sort = document.getElementById("app-sort");
  sort.value = "popular";
  sort.dispatchEvent(new window.Event("change", { bubbles: true }));

  assert.equal(window.location.search, "?utm_source=docs");
  assert.equal(window.location.hash, "#top");
  assert.equal(document.querySelectorAll(".app-row").length, 3);

  // Applying non-default filters writes them back while preserving utm_source
  document.querySelector('.category-btn[data-category="GPIO"]').click();
  search.value = "uart";
  search.dispatchEvent(new window.Event("input", { bubbles: true }));
  sort.value = "updated";
  sort.dispatchEvent(new window.Event("change", { bubbles: true }));

  const params = new URLSearchParams(window.location.search);
  assert.equal(params.get("category"), "GPIO");
  assert.equal(params.get("q"), "uart");
  assert.equal(params.get("sort"), "updated");
  assert.equal(params.get("utm_source"), "docs");
  assert.equal(params.has("status"), false);
  assert.equal(params.has("app"), false);
});

test("/apps/ deep-links ?app= modal on load, syncs ?app= on open/close, and ignores unknown ?app= IDs", async (t) => {
  const { window, document } = await openPage(t, {
    url: "https://flipware-fw.dev/apps/?app=nfc_magic",
  });

  const dialog = document.getElementById("app-detail-dialog");
  assert.equal(dialog.hasAttribute("open"), true, "deep-linked ?app= should open detail dialog");
  assert.equal(document.getElementById("app-detail-title").textContent, "NFC Magic");
  assert.equal(new URLSearchParams(window.location.search).get("app"), "nfc_magic");

  // Closing modal removes ?app= from URL
  document.getElementById("app-detail-close").click();
  assert.equal(dialog.hasAttribute("open"), false);
  assert.equal(window.location.search, "");

  // Clicking another app opens modal and writes ?app=
  document.querySelector('[data-app-id="subghz_remote"] .app-detail-trigger').click();
  assert.equal(dialog.hasAttribute("open"), true);
  assert.equal(new URLSearchParams(window.location.search).get("app"), "subghz_remote");

  // Unknown ?app= ID on load does not throw or open an empty modal
  const { document: docUnknown } = await openPage(t, {
    url: "https://flipware-fw.dev/apps/?app=does_not_exist",
  });
  const unknownDialog = docUnknown.getElementById("app-detail-dialog");
  assert.equal(unknownDialog.hasAttribute("open"), false, "unknown ?app= must not open modal");
  assert.equal(docUnknown.querySelectorAll(".app-row").length, 3);
});

test("/apps/ handles popstate transitions for filters and detail modal", async (t) => {
  const { window, document } = await openPage(t);
  const dialog = document.getElementById("app-detail-dialog");

  // Navigate to filtered view + open modal via popstate
  window.history.pushState(null, "", "/apps/?category=Sub-GHz&q=remote&sort=name&app=subghz_remote");
  window.dispatchEvent(new window.PopStateEvent("popstate"));

  assert.equal(document.getElementById("app-search").value, "remote");
  assert.equal(document.getElementById("app-sort").value, "name");
  assert.equal(document.querySelector('.category-btn[data-category="Sub-GHz"]').classList.contains("active"), true);
  assert.deepEqual(
    [...document.querySelectorAll(".app-row")].map((r) => r.dataset.appId),
    ["subghz_remote"],
  );
  assert.equal(dialog.hasAttribute("open"), true);
  assert.equal(document.getElementById("app-detail-title").textContent, "Sub-GHz Remote");

  // Switch open modal to another app via popstate
  window.history.pushState(null, "", "/apps/?app=nfc_magic");
  window.dispatchEvent(new window.PopStateEvent("popstate"));

  assert.equal(document.getElementById("app-search").value, "");
  assert.equal(document.querySelector('.category-btn[data-category="All"]').classList.contains("active"), true);
  assert.equal(document.querySelectorAll(".app-row").length, 3);
  assert.equal(dialog.hasAttribute("open"), true);
  assert.equal(document.getElementById("app-detail-title").textContent, "NFC Magic");

  // Navigate back to clean /apps/ via popstate -> closes modal
  window.history.pushState(null, "", "/apps/");
  window.dispatchEvent(new window.PopStateEvent("popstate"));

  assert.equal(dialog.hasAttribute("open"), false);
  assert.equal(document.querySelectorAll(".app-row").length, 3);
});

test("/apps/ ignores unknown params, defers ?status= until Flipper connects, clears ?status= on disconnect, and tolerates restricted history", async (t) => {
  // Unknown category/sort/status fall back cleanly to defaults
  const { document: fallbackDoc } = await openPage(t, {
    url: "https://flipware-fw.dev/apps/?category=NotACategory&sort=invalid&status=bogus",
  });
  assert.equal(fallbackDoc.getElementById("app-sort").value, "popular");
  assert.equal(fallbackDoc.querySelector('.category-btn[data-category="All"]').classList.contains("active"), true);
  assert.equal(fallbackDoc.querySelectorAll(".app-row").length, 3);

  // ?status=installed is ignored while disconnected so visitors see all apps, then applies on connect and clears on disconnect
  const { window, document } = await openPage(t, {
    url: "https://flipware-fw.dev/apps/?status=installed",
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
    },
    seedFlipper: (f, s) => {
      f.dirs.add(APPS_DIR);
      f.dirs.add(`${APPS_DIR}/NFC`);
      f.files.set(`${APPS_DIR}/NFC/nfc_magic.fap`, s.bytes.get("nfc_magic.fap"));
    },
  });

  // Disconnected: all 3 apps are shown instead of an empty list
  assert.equal(document.querySelectorAll(".app-row").length, 3);

  // Connect Flipper -> deferred ?status=installed activates automatically
  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");
  assert.deepEqual(
    [...document.querySelectorAll(".app-row")].map((r) => r.dataset.appId),
    ["nfc_magic"],
  );
  assert.equal(new URLSearchParams(window.location.search).get("status"), "installed");

  // Switch status to all -> omits ?status=
  document.querySelector('.status-filter-btn[data-status="all"]').click();
  assert.equal(new URLSearchParams(window.location.search).has("status"), false);

  // Switch back to installed, then disconnect -> clearSessionState removes ?status=
  document.querySelector('.status-filter-btn[data-status="installed"]').click();
  assert.equal(new URLSearchParams(window.location.search).get("status"), "installed");

  document.getElementById("disconnect").click();
  await until(() => document.getElementById("connect").hidden === false, "disconnected");
  assert.equal(new URLSearchParams(window.location.search).has("status"), false);
  assert.equal(document.querySelectorAll(".app-row").length, 3);

  // Restricted browser where history.replaceState throws does not break filter/modal actions
  window.history.replaceState = () => {
    throw new Error("SecurityError");
  };
  document.querySelector('.category-btn[data-category="NFC"]').click();
  assert.deepEqual(
    [...document.querySelectorAll(".app-row")].map((r) => r.dataset.appId),
    ["nfc_magic"],
  );
  document.querySelector('[data-app-id="nfc_magic"] .app-detail-trigger').click();
  assert.equal(document.getElementById("app-detail-dialog").hasAttribute("open"), true);
});

test("/apps/ detail modal Copy link copies shareable ?app= URL and handles clipboard errors", async (t) => {
  const { window, document } = await openPage(t, {
    url: "https://flipware-fw.dev/apps/?category=NFC&utm_source=docs",
    expectedAppCount: 1,
  });

  const copied = [];
  let failCopy = false;
  Object.defineProperty(window.navigator, "clipboard", {
    value: {
      writeText: async (text) => {
        if (failCopy) throw new Error("NotAllowedError");
        copied.push(text);
      },
    },
    configurable: true,
  });

  document.querySelector('[data-app-id="nfc_magic"] .app-detail-trigger').click();
  const copyBtn = document.getElementById("app-detail-copy-link");
  const live = document.getElementById("app-detail-copy-status");
  assert.ok(copyBtn, "Copy link button rendered in #app-detail-actions");
  assert.ok(live, "polite live region exists in #app-detail-dialog");
  assert.equal(live.getAttribute("role"), "status");
  assert.equal(live.getAttribute("aria-live"), "polite");
  assert.equal(copyBtn.getAttribute("aria-label"), "Copy link to NFC Magic");

  copyBtn.click();
  await until(() => copyBtn.textContent === "Copied", "copy link succeeded");
  assert.deepEqual(copied, ["https://flipware-fw.dev/apps/?app=nfc_magic"]);
  assert.match(live.textContent, /Link to NFC Magic copied to clipboard/i);

  // Rejected clipboard write announces failure and restores button label
  failCopy = true;
  copyBtn.click();
  await until(() => /Copy failed/i.test(live.textContent), "copy failure announced");
  assert.equal(copyBtn.textContent, "Copy link");

  // Missing clipboard API announces failure gracefully
  Object.defineProperty(window.navigator, "clipboard", {
    value: undefined,
    configurable: true,
  });
  live.textContent = "";
  copyBtn.click();
  assert.match(live.textContent, /Copy failed/i);
});

test("/apps/ detail modal preserves focus across action rebuilds during install and launch", async (t) => {
  let releaseDownload;
  const downloadGate = new Promise((r) => (releaseDownload = r));
  let releaseStartApp;
  const startAppGate = new Promise((r) => (releaseStartApp = r));

  const { document } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
    },
    seedFlipper: (f) => {
      const origHandle = f._handle.bind(f);
      f._handle = (m) => {
        if (m.content === "appStartRequest") {
          startAppGate.then(() => origHandle(m));
          return;
        }
        return origHandle(m);
      };
    },
    fetchOverride: async (url, init, { defaultFetch }) => {
      if (String(url) === "/api/apps/download/flpw-003/nfc_magic.fap") {
        await downloadGate;
      }
      return defaultFetch(url, init);
    },
  });

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  // Start installing nfc_magic so the queue is busy and subghz_remote will enter the Queued… state
  document.querySelector('[data-app-id="nfc_magic"] [data-action="install"]').click();

  const trigger = document.querySelector('[data-app-id="subghz_remote"] .app-detail-trigger');
  trigger.focus();
  trigger.click();

  const dialog = document.getElementById("app-detail-dialog");
  assert.ok(dialog.hasAttribute("open") || dialog.open, "detail dialog should open");

  // Modal download link exposes a deterministic data-focus-key
  const modalDownload = document.querySelector("#app-detail-actions .app-detail-download");
  assert.ok(modalDownload, "modal should render .app-detail-download");
  assert.equal(modalDownload.dataset.focusKey, "detail:subghz_remote:download");

  // Focusing Install to SD and clicking it queues the app (disabling the button) -> focus transfers to .app-detail-download
  const modalInstall = document.querySelector('#app-detail-actions [data-action="install"]');
  assert.ok(modalInstall && !modalInstall.disabled, "Install to SD should be enabled");
  modalInstall.focus();
  assert.equal(document.activeElement, modalInstall);
  modalInstall.click();

  const queuedBtn = document.querySelector("#app-detail-actions .app-install-btn");
  assert.equal(queuedBtn?.disabled, true, "modal install button should enter disabled Queued… state");
  assert.equal(queuedBtn?.textContent, "Queued…");
  const rebuiltDownload = document.querySelector("#app-detail-actions .app-detail-download");
  assert.equal(
    document.activeElement,
    rebuiltDownload,
    "focus must move to .app-detail-download instead of document.body when modal install button disables",
  );

  // When install finishes while focus is on .app-detail-download, focus stays on the rebuilt .app-detail-download
  releaseDownload();
  await until(
    () => document.querySelector('#app-detail-actions [data-action="open"]'),
    "modal actions reconciled to installed state",
  );
  const postInstallDownload = document.querySelector("#app-detail-actions .app-detail-download");
  assert.equal(
    document.activeElement,
    postInstallDownload,
    "focus on .app-detail-download must survive modal action rebuild by data-focus-key",
  );

  // Focusing Open on Flipper and launching disables the button -> focus transfers to .app-detail-download
  const modalOpen = document.querySelector('#app-detail-actions [data-action="open"]');
  modalOpen.focus();
  assert.equal(document.activeElement, modalOpen);
  modalOpen.click();

  const duringLaunchDownload = document.querySelector("#app-detail-actions .app-detail-download");
  assert.equal(
    document.activeElement,
    duringLaunchDownload,
    "focus must transfer to .app-detail-download while Open on Flipper is disabled during launch",
  );

  // Move focus outside #app-detail-actions (to #app-detail-desc) and finish launch ->
  // action rebuild preserves #app-detail-desc as opener, then auto-opened remote modal takes focus
  // and returns it cleanly to #app-detail-desc on close.
  const descEl = document.getElementById("app-detail-desc");
  descEl.focus();
  assert.equal(document.activeElement, descEl);
  releaseStartApp();
  await until(
    () =>
      document.querySelector('#app-detail-actions [data-action="open"]')?.disabled === false &&
      document.getElementById("live-screen-dialog")?.hasAttribute("open"),
    "launch finished, modal actions re-enabled, and live screen modal auto-opened",
  );
  const liveDialog = document.getElementById("live-screen-dialog");
  assert.equal(
    document.activeElement,
    liveDialog.querySelector(".live-modal-close"),
    "focus should move into the auto-opened live screen modal",
  );
  liveDialog.querySelector(".live-modal-close").click();
  await until(() => !liveDialog.hasAttribute("open"), "live screen modal closed");
  assert.equal(
    document.activeElement,
    descEl,
    "closing the auto-opened live screen modal must return focus cleanly to #app-detail-desc",
  );
});

test("/apps/ detail modal restores focus across in-place sort, detached trigger data-focus-key, and toolbar fallback", async (t) => {
  const { window, document } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
    },
  });

  const dialog = document.getElementById("app-detail-dialog");
  const originalTrigger = document.querySelector('[data-app-id="nfc_magic"] .app-detail-trigger');
  originalTrigger.focus();
  originalTrigger.click();
  assert.ok(dialog.hasAttribute("open") || dialog.open, "detail dialog should open");

  // Sorting reconciles rows in place while modal is open; closing restores focus to the trigger
  const sortEl = document.getElementById("app-sort");
  sortEl.value = "name";
  sortEl.dispatchEvent(new window.Event("change", { bubbles: true }));
  assert.equal(originalTrigger.isConnected, true, "in-place sort keeps original trigger connected");

  document.getElementById("app-detail-close").click();
  assert.equal(dialog.hasAttribute("open") || dialog.open, false, "detail dialog should close");
  assert.equal(
    document.activeElement,
    originalTrigger,
    "closing modal after in-place sort must restore focus to app:nfc_magic:detail trigger",
  );

  // Re-open the modal (verifies dialog.hidden was cleared) and filter out nfc_magic while open
  originalTrigger.click();
  assert.ok(dialog.hasAttribute("open") || dialog.open, "detail dialog should re-open cleanly");
  assert.equal(dialog.hidden, false, "re-opened dialog must not remain hidden");

  document.querySelector('.category-btn[data-category="Sub-GHz"]').click();
  assert.equal(document.querySelector('[data-app-id="nfc_magic"]'), null, "nfc_magic filtered out");

  // Close with Escape -> falls back to #app-search (since status bar is hidden while disconnected)
  document.dispatchEvent(new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true }));
  assert.equal(dialog.hasAttribute("open") || dialog.open, false, "detail dialog should close on Escape");
  assert.equal(
    document.activeElement,
    document.getElementById("app-search"),
    "closing modal when trigger app is filtered out must fall back to appToolbarFallbacks()",
  );

  // If the trigger node is detached and replaced by a new node with the same data-focus-key,
  // closing the modal restores focus to the replacement via data-focus-key
  document.querySelector('.category-btn[data-category="All"]').click();
  originalTrigger.focus();
  originalTrigger.click();
  assert.ok(dialog.hasAttribute("open") || dialog.open, "detail dialog should open before trigger replacement");
  const replacementTrigger = originalTrigger.cloneNode(true);
  originalTrigger.replaceWith(replacementTrigger);
  assert.equal(originalTrigger.isConnected, false, "original trigger must be detached after replacement");

  document.getElementById("app-detail-close").click();
  assert.equal(dialog.hasAttribute("open") || dialog.open, false, "detail dialog should close");
  assert.equal(
    document.activeElement,
    replacementTrigger,
    "closing modal when trigger is detached must restore focus by data-focus-key",
  );
});

test("/apps/ reuses cached .app-row DOM nodes across filter, sort, search, connect, disconnect, and detached re-mount", async (t) => {
  const { window, document } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
    },
    seedFlipper: (f, s) => {
      f.dirs.add(APPS_DIR);
      f.dirs.add(`${APPS_DIR}/NFC`);
      f.files.set(`${APPS_DIR}/NFC/nfc_magic.fap`, s.bytes.get("nfc_magic.fap"));
    },
  });

  const subRow = document.querySelector('[data-app-id="subghz_remote"]');
  const nfcRow = document.querySelector('[data-app-id="nfc_magic"]');
  const uartRow = document.querySelector('[data-app-id="uart_terminal"]');
  assert.ok(subRow && nfcRow && uartRow);

  // 1. Sort change reorders in place without recreating rows
  const sortEl = document.getElementById("app-sort");
  sortEl.value = "name";
  sortEl.dispatchEvent(new window.Event("change", { bubbles: true }));
  assert.deepEqual(
    [...document.querySelectorAll(".app-row")],
    [nfcRow, subRow, uartRow],
    "sort must reuse exact .app-row DOM nodes",
  );

  // 2. Category filter detaches unmatched rows and re-mounts the same nodes when cleared
  document.querySelector('.category-btn[data-category="NFC"]').click();
  assert.deepEqual([...document.querySelectorAll(".app-row")], [nfcRow]);
  document.querySelector('.category-btn[data-category="All"]').click();
  assert.deepEqual([...document.querySelectorAll(".app-row")], [nfcRow, subRow, uartRow]);

  // 3. Search reuses cached rows
  const search = document.getElementById("app-search");
  search.value = "uart";
  search.dispatchEvent(new window.Event("input", { bubbles: true }));
  await until(() => document.querySelectorAll(".app-row").length === 1, "debounced search rendered");
  assert.equal(document.querySelector('[data-app-id="uart_terminal"]'), uartRow);
  search.value = "";
  search.dispatchEvent(new window.Event("input", { bubbles: true }));
  await until(() => document.querySelectorAll(".app-row").length === 3, "cleared search rendered");
  assert.deepEqual([...document.querySelectorAll(".app-row")], [nfcRow, subRow, uartRow]);

  // 4. Connect patches mounted rows in place (same node identity, updated badges & actions)
  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");
  assert.equal(document.querySelector('[data-app-id="nfc_magic"]'), nfcRow);
  assert.equal(document.querySelector('[data-app-id="subghz_remote"]'), subRow);
  assert.equal(document.querySelector('[data-app-id="uart_terminal"]'), uartRow);
  assert.equal(nfcRow.querySelector(".app-badge-installed")?.textContent, "Installed");
  assert.ok(nfcRow.querySelector('[data-action="uninstall"]'));
  assert.equal(subRow.querySelector('[data-action="install"]')?.disabled, false);

  // 5. Row detached by reconcileRowAfterAction is patched when it re-enters view
  document.querySelector('.status-filter-btn[data-status="installed"]').click();
  assert.deepEqual([...document.querySelectorAll(".app-row")], [nfcRow]);
  nfcRow.querySelector('[data-action="uninstall"]').click();
  await until(() => document.querySelectorAll(".app-row").length === 0, "nfc_magic detached after uninstall");
  document.querySelector('.status-filter-btn[data-status="all"]').click();
  assert.deepEqual([...document.querySelectorAll(".app-row")], [nfcRow, subRow, uartRow]);
  assert.equal(nfcRow.querySelector(".app-badge-installed"), null, "re-mounted row must clear Installed badge");
  assert.ok(nfcRow.querySelector('[data-action="install"]'), "re-mounted row must restore Install button");

  // 6. Disconnect patches mounted rows in place
  document.getElementById("disconnect").click();
  await until(() => document.getElementById("disconnect").hidden, "disconnected");
  assert.equal(document.querySelector('[data-app-id="nfc_magic"]'), nfcRow);
  assert.equal(document.querySelector('[data-app-id="subghz_remote"]'), subRow);
  assert.equal(document.querySelector('[data-app-id="uart_terminal"]'), uartRow);
  assert.equal(nfcRow.querySelector('[data-action="install"]')?.disabled, true);
});

test("/apps/ debounces #app-search input, cancels pending timer on immediate filter/sort, preserves focus, and keeps 300ms polite announcement delay", async (t) => {
  const { window, document } = await openPage(t);

  const appList = document.getElementById("app-list");
  let listMutations = 0;
  const observer = new window.MutationObserver(() => {
    listMutations++;
  });
  observer.observe(appList, { childList: true });
  t.after(() => observer.disconnect());

  // Rapid typing must coalesce into a single debounced DOM update after ~100ms
  const search = document.getElementById("app-search");
  search.focus();
  for (const val of ["n", "nf", "nfc"]) {
    search.value = val;
    search.dispatchEvent(new window.Event("input", { bubbles: true }));
  }

  // Immediately after typing, list has not yet re-rendered and focus remains in search
  assert.equal(document.querySelectorAll(".app-row").length, 3, "debounced search must not render synchronously");
  assert.equal(listMutations, 0);
  assert.equal(document.activeElement, search);

  // Wait for 100ms search debounce (plus margin); list updates once, polite announcement still pending (~200ms remaining)
  await until(() => document.querySelectorAll(".app-row").length === 1, "coalesced search rendered");
  assert.equal(listMutations, 1, "rapid keystrokes must coalesce into a single list mutation");
  assert.equal(document.querySelector('[data-app-id="nfc_magic"]')?.dataset.appId, "nfc_magic");

  const polite = document.getElementById("a11y-announce-polite");
  assert.ok(polite);
  assert.equal(polite.textContent, "", "polite announcement must still wait for total ~300ms delay");

  await new Promise((r) => setTimeout(r, 250));
  assert.match(polite.textContent, /Showing 1 app.*nfc/i);

  // Typing and immediately clicking a category button must cancel the pending debounce timer and render with latest query
  listMutations = 0;
  search.value = "sub";
  search.dispatchEvent(new window.Event("input", { bubbles: true }));
  document.querySelector('.category-btn[data-category="Sub-GHz"]').click();
  assert.deepEqual(
    [...document.querySelectorAll(".app-row")].map((r) => r.dataset.appId),
    ["subghz_remote"],
    "immediate category click must render immediately using latest state.query",
  );
  // Flush the MutationObserver microtask from the immediate click before waiting
  await Promise.resolve();
  const mutationsAfterClick = listMutations;
  assert.equal(mutationsAfterClick, 1, "immediate category click should produce one list mutation");

  // Wait past the 100ms debounce window to confirm no duplicate stale timer fires
  await new Promise((r) => setTimeout(r, 150));
  assert.equal(listMutations, mutationsAfterClick, "cancelled search timer must not trigger a second render");

  // Preserves data-focus-key when sorting while focus is inside #app-list
  document.querySelector('.category-btn[data-category="All"]').click();
  search.value = "";
  search.dispatchEvent(new window.Event("input", { bubbles: true }));
  await until(() => document.querySelectorAll(".app-row").length === 3, "all rows restored");

  const detailBtn = document.querySelector('[data-app-id="uart_terminal"] .app-detail-trigger');
  detailBtn.focus();
  assert.equal(document.activeElement, detailBtn);

  const sortEl = document.getElementById("app-sort");
  sortEl.value = "name";
  sortEl.dispatchEvent(new window.Event("change", { bubbles: true }));
  assert.equal(document.activeElement, detailBtn, "focus must stay on same data-focus-key control after in-place sort");
});

test("/apps/ #live-screen-btn toggles on connect/disconnect, opens remote modal, and transfers focus on disconnect", async (t) => {
  const { document, flipper, canvasOps } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
    },
  });

  const liveBtn = document.getElementById("live-screen-btn");
  assert.ok(liveBtn, "#live-screen-btn should exist in .device-bar-actions");
  assert.equal(liveBtn.hidden, true, "#live-screen-btn hidden while disconnected");

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");
  assert.equal(flipper.streaming, false, "must not auto-stream on connect");
  assert.equal(liveBtn.hidden, false, "#live-screen-btn visible when connected");
  assert.equal(liveBtn.disabled, false, "#live-screen-btn enabled when connected and idle");

  liveBtn.focus();
  liveBtn.click();
  await until(() => flipper.streaming && canvasOps.putImageData.length >= 1, "stream started on modal open");
  const liveDialog = document.getElementById("live-screen-dialog");
  assert.equal(liveDialog.hasAttribute("open"), true, "live screen modal opened");

  liveDialog.querySelector(".live-modal-close").click();
  await until(() => !flipper.streaming && !liveDialog.hasAttribute("open"), "stream stopped on modal close");
  assert.equal(document.activeElement, liveBtn, "focus returns to #live-screen-btn on modal close");

  // Disconnecting while #live-screen-btn is focused transfers focus to #connect
  liveBtn.focus();
  assert.equal(document.activeElement, liveBtn);
  document.getElementById("disconnect").click();
  await until(() => document.getElementById("connect").hidden === false, "disconnected");
  assert.equal(liveBtn.hidden, true, "#live-screen-btn hidden after disconnect");
  assert.equal(document.activeElement, document.getElementById("connect"), "focus transferred from #live-screen-btn to #connect");
});

test("/apps/ launchApp auto-opens live screen modal and restores focus to triggering control or #live-screen-btn", async (t) => {
  const { document, flipper, canvasOps } = await openPage(t, {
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

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  // Click Open on Flipper without prior focus -> opener falls back to #live-screen-btn
  const openBtn = document.querySelector('[data-app-id="subghz_remote"] [data-action="open"]');
  openBtn.click();
  await until(
    () =>
      flipper.startedApps.length === 1 &&
      flipper.streaming &&
      canvasOps.putImageData.length >= 1 &&
      document.getElementById("live-screen-dialog")?.hasAttribute("open"),
    "launch auto-opened live screen modal and started stream",
  );
  const liveDialog = document.getElementById("live-screen-dialog");
  assert.equal(document.activeElement, liveDialog.querySelector(".live-modal-close"));

  liveDialog.querySelector(".live-modal-close").click();
  await until(() => !flipper.streaming && !liveDialog.hasAttribute("open"), "live screen modal closed");
  assert.equal(
    document.activeElement,
    document.getElementById("live-screen-btn"),
    "focus falls back to #live-screen-btn when opener was document.body",
  );

  // Focusing Open on Flipper before launch transfers focus to .app-download during launch; closing returns focus there
  const openBtn2 = document.querySelector('[data-app-id="subghz_remote"] [data-action="open"]');
  openBtn2.focus();
  openBtn2.click();
  await until(
    () => flipper.startedApps.length === 2 && flipper.streaming && liveDialog.hasAttribute("open"),
    "second launch auto-opened live screen modal",
  );
  liveDialog.querySelector(".live-modal-close").click();
  await until(() => !flipper.streaming && !liveDialog.hasAttribute("open"), "live screen modal closed again");
  assert.equal(
    document.activeElement,
    document.querySelector('[data-app-id="subghz_remote"] .app-download'),
    "focus returns to the row control that held focus when remote modal opened",
  );
});

test("/apps/ Escape over stacked #app-detail-dialog closes only #live-screen-dialog, and disconnect cleans up focus", async (t) => {
  const { window, document, flipper } = await openPage(t, {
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

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  const detailTrigger = document.querySelector('[data-app-id="subghz_remote"] .app-detail-trigger');
  detailTrigger.focus();
  detailTrigger.click();
  const detailDialog = document.getElementById("app-detail-dialog");
  assert.equal(detailDialog.hasAttribute("open"), true, "detail dialog opened");

  const modalOpenBtn = detailDialog.querySelector('#app-detail-actions [data-action="open"]');
  modalOpenBtn.focus();
  modalOpenBtn.click();
  await until(
    () => flipper.streaming && document.getElementById("live-screen-dialog")?.hasAttribute("open"),
    "live screen modal opened over detail dialog",
  );
  const liveDialog = document.getElementById("live-screen-dialog");

  // Document Escape keydown while remote modal is open must NOT close #app-detail-dialog
  document.dispatchEvent(new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true }));
  assert.equal(detailDialog.hasAttribute("open"), true, "#app-detail-dialog must stay open when remote modal is open");

  // Native dialog cancel event on #live-screen-dialog closes only #live-screen-dialog
  liveDialog.dispatchEvent(new window.Event("cancel", { cancelable: true }));
  await until(() => !flipper.streaming && !liveDialog.hasAttribute("open"), "live screen modal closed on cancel");
  assert.equal(detailDialog.hasAttribute("open"), true, "#app-detail-dialog remains open after closing live screen modal");
  assert.equal(
    document.activeElement,
    detailDialog.querySelector("#app-detail-actions .app-detail-download"),
    "focus returns inside #app-detail-dialog",
  );

  // Re-open live screen modal over #app-detail-dialog, then disconnect -> closes remote modal without stranding focus
  detailDialog.querySelector('#app-detail-actions [data-action="open"]').click();
  await until(() => flipper.streaming && liveDialog.hasAttribute("open"), "live screen modal re-opened");
  document.getElementById("disconnect").click();
  await until(() => document.getElementById("connect").hidden === false && !liveDialog.hasAttribute("open"), "disconnected");
  assert.equal(flipper.streaming, false, "stream stopped on disconnect");
  assert.equal(liveDialog.hasAttribute("open"), false, "live screen modal closed on disconnect");
  assert.notEqual(document.activeElement, document.body, "focus must not be stranded on document.body");
  assert.equal(document.activeElement?.hidden, false, "restored focus target must not be hidden");
});

test("/apps/ PackQueue install and uninstall transfers pause and resume live screen streaming", async (t) => {
  let releaseDownload;
  const downloadGate = new Promise((r) => (releaseDownload = r));
  let releaseDelete;
  const deleteGate = new Promise((r) => (releaseDelete = r));

  const { document, flipper, canvasOps } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
    },
    seedFlipper: (f) => {
      const origHandle = f._handle.bind(f);
      f._handle = (m) => {
        if (m.content === "storageDeleteRequest") {
          deleteGate.then(() => origHandle(m));
          return;
        }
        return origHandle(m);
      };
    },
    fetchOverride: async (url, init, { defaultFetch }) => {
      if (String(url) === "/api/apps/download/flpw-003/nfc_magic.fap") {
        await downloadGate;
      }
      return defaultFetch(url, init);
    },
  });

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  // Open live screen modal so streaming is active
  document.getElementById("live-screen-btn").click();
  await until(() => flipper.streaming && canvasOps.putImageData.length >= 1, "live screen streaming");

  // Enqueue install -> pauses stream and disables #live-screen-btn
  document.querySelector('[data-app-id="nfc_magic"] [data-action="install"]').click();
  await until(() => !flipper.streaming, "stream paused during install");
  assert.equal(document.getElementById("live-screen-btn").disabled, true, "#live-screen-btn disabled during transfer");
  assert.ok(flipper.received.some((m) => m.content === "guiStopScreenStreamRequest"));

  // Finish install -> resumes stream
  releaseDownload();
  await until(
    () =>
      document.querySelector('[data-app-id="nfc_magic"] [data-action="uninstall"]') &&
      flipper.streaming &&
      document.getElementById("live-screen-btn").disabled === false,
    "install finished and stream resumed",
  );

  // Enqueue uninstall -> pauses stream again
  const stopsBeforeUninstall = flipper.received.filter((m) => m.content === "guiStopScreenStreamRequest").length;
  document.querySelector('[data-app-id="nfc_magic"] [data-action="uninstall"]').click();
  await until(
    () =>
      !flipper.streaming &&
      flipper.received.filter((m) => m.content === "guiStopScreenStreamRequest").length > stopsBeforeUninstall,
    "stream paused during uninstall",
  );

  // Finish uninstall -> resumes stream
  releaseDelete();
  await until(
    () =>
      document.querySelector('[data-app-id="nfc_magic"] [data-action="install"]') &&
      flipper.streaming,
    "uninstall finished and stream resumed",
  );

  document.querySelector("#live-screen-dialog .live-modal-close").click();
  await until(() => !flipper.streaming, "stream stopped on cleanup");
});

test("/apps/ ERROR_APP_SYSTEM_LOCKED renders Open Live Screen recovery button in row and detail modal", async (t) => {
  const { document, flipper, canvasOps } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
      appStartError: "ERROR_APP_SYSTEM_LOCKED",
    },
    seedFlipper: (f, s) => {
      f.dirs.add(APPS_DIR);
      f.dirs.add(`${APPS_DIR}/Sub-GHz`);
      f.files.set(`${APPS_DIR}/Sub-GHz/subghz_remote.fap`, s.bytes.get("subghz_remote.fap"));
    },
  });

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  // Launch from app row -> fails with ERROR_APP_SYSTEM_LOCKED and renders Open Live Screen recovery button
  document.querySelector('[data-app-id="subghz_remote"] [data-action="open"]').click();
  await until(
    () => document.querySelector('[data-app-id="subghz_remote"] .app-error button'),
    "row locked error recovery button rendered",
  );
  const rowRecoveryBtn = document.querySelector('[data-app-id="subghz_remote"] .app-error button');
  assert.equal(rowRecoveryBtn.dataset.focusKey, "app:subghz_remote:error-live-screen");
  assert.equal(rowRecoveryBtn.textContent, "Open Live Screen");
  assert.equal(document.getElementById("live-screen-dialog"), null, "live screen modal does not auto-open on launch error");

  // Clicking row recovery button opens live screen modal without opening detail dialog
  rowRecoveryBtn.focus();
  rowRecoveryBtn.click();
  await until(
    () => flipper.streaming && canvasOps.putImageData.length >= 1 && document.getElementById("live-screen-dialog")?.hasAttribute("open"),
    "live screen opened from row recovery button",
  );
  assert.equal(document.getElementById("app-detail-dialog").hasAttribute("open"), false, "row recovery click must not open detail modal");
  const liveDialog = document.getElementById("live-screen-dialog");
  liveDialog.querySelector(".live-modal-close").click();
  await until(() => !flipper.streaming && !liveDialog.hasAttribute("open"), "live screen closed");
  assert.equal(document.activeElement, rowRecoveryBtn, "focus returns to row recovery button on close");

  // Open detail modal -> #app-detail-error shows plain text and #app-detail-error-actions shows Open Live Screen recovery button
  document.querySelector('[data-app-id="subghz_remote"] .app-detail-trigger').click();
  const detailDialog = document.getElementById("app-detail-dialog");
  assert.equal(detailDialog.hasAttribute("open"), true);
  assert.equal(document.querySelector("#app-detail-error a, #app-detail-error button"), null, "#app-detail-error must not nest interactive controls");
  const modalRecoveryBtn = document.querySelector("#app-detail-error-actions button");
  assert.ok(modalRecoveryBtn, "detail modal error actions should render Open Live Screen button");
  assert.equal(modalRecoveryBtn.textContent, "Open Live Screen");
  assert.equal(modalRecoveryBtn.dataset.focusKey, "detail:subghz_remote:error-live-screen");

  modalRecoveryBtn.focus();
  modalRecoveryBtn.click();
  await until(() => flipper.streaming && liveDialog.hasAttribute("open"), "live screen opened from detail modal recovery button");
  liveDialog.querySelector(".live-modal-close").click();
  await until(() => !flipper.streaming && !liveDialog.hasAttribute("open"), "live screen closed");
  assert.equal(document.activeElement, modalRecoveryBtn, "focus returns to detail modal recovery button");

  // Disconnect -> removes Open Live Screen button from row and detail modal without stranding focus
  document.getElementById("disconnect").click();
  await until(() => document.getElementById("connect").hidden === false, "disconnected");
  assert.equal(document.querySelector('[data-app-id="subghz_remote"] .app-error button'), null, "row recovery button hidden after disconnect");
  assert.equal(document.querySelector("#app-detail-error-actions button"), null, "detail modal recovery button hidden after disconnect");
  assert.equal(document.getElementById("app-detail-error-actions").hidden, true, "#app-detail-error-actions hidden after disconnect");
  assert.equal(document.activeElement, document.getElementById("app-detail-close"), "focus moves safely to detail close button on disconnect");
});

test("/apps/ blocks install pre-write on low sdFree and renders /files/ link in row, modal, and assertive announcement", async (t) => {
  const { document, flipper } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
      freeSpace: 16 * 1024, // Below 32 KiB FAT cluster margin + .fap size
    },
  });

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");
  assert.match(document.getElementById("device-summary").textContent, /SD card 16 KB free/);

  flipper.received.length = 0;
  document.querySelector('[data-app-id="nfc_magic"] [data-action="install"]').click();

  await until(() => document.querySelector('[data-app-id="nfc_magic"] .app-error'), "no-free-space row error");

  const writeRpcs = flipper.received.filter((m) => m.content === "storageWriteRequest");
  assert.equal(writeRpcs.length, 0, "storageWriteRequest must not be sent when sdFree is insufficient");

  const rowErr = document.querySelector('[data-app-id="nfc_magic"] .app-error');
  assert.match(rowErr.textContent, /Not enough free space/i);
  const rowLink = rowErr.querySelector('a[href="/files/"]');
  assert.ok(rowLink, "row error must render inline /files/ link");
  assert.equal(rowLink.textContent, "Open Files to free space");
  assert.equal(rowLink.dataset.focusKey, "app:nfc_magic:error-files");

  const assertive = document.getElementById("a11y-announce-assertive");
  assert.match(assertive.textContent, /NFC Magic:.*Not enough free space/i);

  // Open detail modal and verify #app-detail-error renders plain text and #app-detail-error-actions renders /files/ link
  document.querySelector('[data-app-id="nfc_magic"] .app-detail-trigger').click();
  const modalErr = document.getElementById("app-detail-error");
  assert.equal(modalErr.hasAttribute("hidden"), false);
  assert.match(modalErr.textContent, /Not enough free space/i);
  assert.equal(modalErr.querySelector("a, button"), null, "#app-detail-error must not contain interactive links or buttons");
  const modalErrActions = document.getElementById("app-detail-error-actions");
  assert.equal(modalErrActions.hidden, false);
  const modalLink = modalErrActions.querySelector('a[href="/files/"]');
  assert.ok(modalLink, "modal error actions must render /files/ link");
  assert.equal(modalLink.textContent, "Open Files to free space");
  assert.equal(modalLink.dataset.focusKey, "detail:nfc_magic:error-files");
});

test("/apps/ translates ERROR_STORAGE_INTERNAL and ERROR_STORAGE_NOT_READY with appropriate /files/ recovery link", async (t) => {
  const { document, flipper } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
      failWritePath: `${APPS_DIR}/NFC/nfc_magic.fap`,
    },
  });

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  // Trigger ERROR_STORAGE_INTERNAL while detail modal is open
  document.querySelector('[data-app-id="nfc_magic"] .app-detail-trigger').click();
  const dialog = document.getElementById("app-detail-dialog");
  dialog.querySelector('#app-detail-actions [data-action="install"]').click();

  const modalErr = document.getElementById("app-detail-error");
  await until(
    () => !modalErr.hasAttribute("hidden") && /internal storage error/i.test(modalErr.textContent),
    "translated ERROR_STORAGE_INTERNAL in modal",
  );
  assert.match(modalErr.textContent, /SD card has free space/i);
  assert.equal(modalErr.querySelector("a, button"), null, "#app-detail-error must contain only plain text");
  const modalErrActions = document.getElementById("app-detail-error-actions");
  assert.equal(modalErrActions.hidden, false);
  const modalFilesLink = modalErrActions.querySelector('a[href="/files/"]');
  assert.equal(modalFilesLink?.textContent, "Open Files to free space");
  assert.equal(modalFilesLink?.dataset.focusKey, "detail:nfc_magic:error-files");

  const rowErr = document.querySelector('[data-app-id="nfc_magic"] .app-error');
  assert.match(rowErr.textContent, /internal storage error/i);
  assert.equal(rowErr.querySelector('a[href="/files/"]')?.textContent, "Open Files to free space");

  // Close modal, simulate SD card removal (ERROR_STORAGE_NOT_READY) on another app install
  document.getElementById("app-detail-close").click();
  flipper.opts.sd = false;
  document.querySelector('[data-app-id="uart_terminal"] [data-action="install"]').click();

  await until(
    () => /Storage is not ready/i.test(document.querySelector('[data-app-id="uart_terminal"] .app-error')?.textContent || ""),
    "translated ERROR_STORAGE_NOT_READY in row",
  );
  const notReadyErr = document.querySelector('[data-app-id="uart_terminal"] .app-error');
  assert.match(notReadyErr.textContent, /Make sure an SD card is inserted and mounted/i);
  assert.equal(notReadyErr.querySelector('a[href="/files/"]'), null, "ERROR_STORAGE_NOT_READY must not show /files/ link");

  // Post-operation storageInfo("/ext") also detected SD card removal gracefully without unhandled rejection
  assert.match(document.getElementById("device-summary").textContent, /No SD card/);
});

test("/apps/ refreshes sdFree in device bar after install and uninstall", async (t) => {
  const { document, flipper } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
      freeSpace: 10 * 1024 * 1024, // 10.0 MB
    },
  });

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");
  assert.match(document.getElementById("device-summary").textContent, /SD card 10\.0 MB free/);

  // Simulate SD free space decreasing after install
  flipper.opts.freeSpace = 8 * 1024 * 1024;
  document.querySelector('[data-app-id="nfc_magic"] [data-action="install"]').click();
  await until(
    () => document.querySelector('[data-app-id="nfc_magic"] .app-badge-installed')?.textContent === "Installed",
    "nfc_magic installed",
  );
  assert.match(
    document.getElementById("device-summary").textContent,
    /SD card 8\.0 MB free/,
    "device bar must refresh sdFree after install",
  );

  // Simulate SD free space increasing after uninstall
  flipper.opts.freeSpace = 9 * 1024 * 1024;
  document.querySelector('[data-app-id="nfc_magic"] [data-action="uninstall"]').click();
  await until(
    () => document.querySelector('[data-app-id="nfc_magic"] [data-action="install"]'),
    "nfc_magic uninstalled",
  );
  assert.match(
    document.getElementById("device-summary").textContent,
    /SD card 9\.0 MB free/,
    "device bar must refresh sdFree after uninstall",
  );
});

test("/apps/ restores focus on Escape for deep-linked ?app= modal on load and popstate (visible row and filtered-out fallback)", async (t) => {
  // 1. Initial load with /apps/?app=nfc_magic (row visible): Escape returns focus to matching .app-detail-trigger
  const { window, document } = await openPage(t, {
    url: "https://flipware-fw.dev/apps/?app=nfc_magic",
  });
  const dialog = document.getElementById("app-detail-dialog");
  assert.equal(dialog.hasAttribute("open"), true);
  assert.equal(document.activeElement, document.getElementById("app-detail-close"));

  document.dispatchEvent(new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true, cancelable: true }));
  assert.equal(dialog.hasAttribute("open"), false);
  const nfcTrigger = document.querySelector('[data-app-id="nfc_magic"] .app-detail-trigger');
  assert.ok(nfcTrigger);
  assert.equal(document.activeElement, nfcTrigger, "Escape on deep-linked modal must focus matching .app-detail-trigger");

  // 2. Initial load with /apps/?category=Sub-GHz&app=nfc_magic (row filtered out): Escape falls back to #app-search
  const { window: filteredWin, document: filteredDoc } = await openPage(t, {
    url: "https://flipware-fw.dev/apps/?category=Sub-GHz&app=nfc_magic",
    expectedAppCount: 1,
  });
  const filteredDialog = filteredDoc.getElementById("app-detail-dialog");
  assert.equal(filteredDialog.hasAttribute("open"), true);
  assert.equal(filteredDoc.querySelector('[data-app-id="nfc_magic"]'), null, "nfc_magic row should be filtered out");
  assert.equal(filteredDoc.activeElement, filteredDoc.getElementById("app-detail-close"));

  filteredDoc.dispatchEvent(
    new filteredWin.KeyboardEvent("keydown", { key: "Escape", bubbles: true, cancelable: true }),
  );
  assert.equal(filteredDialog.hasAttribute("open"), false);
  assert.equal(
    filteredDoc.activeElement,
    filteredDoc.getElementById("app-search"),
    "Escape on filtered-out deep-linked modal must fall back to #app-search",
  );

  // 3. popstate navigation from clean page with activeElement on body -> visible row trigger
  const { window: popWin, document: popDoc } = await openPage(t);
  const popDialog = popDoc.getElementById("app-detail-dialog");
  assert.equal(popDoc.activeElement, popDoc.body);

  popWin.history.pushState(null, "", "/apps/?app=subghz_remote");
  popWin.dispatchEvent(new popWin.PopStateEvent("popstate"));
  assert.equal(popDialog.hasAttribute("open"), true);
  assert.equal(popDoc.activeElement, popDoc.getElementById("app-detail-close"));

  // Switching an already-open modal via popstate keeps the original focus record intact
  popWin.history.pushState(null, "", "/apps/?app=nfc_magic");
  popWin.dispatchEvent(new popWin.PopStateEvent("popstate"));
  assert.equal(popDialog.hasAttribute("open"), true);
  assert.equal(popDoc.getElementById("app-detail-title").textContent, "NFC Magic");

  popDoc.dispatchEvent(new popWin.KeyboardEvent("keydown", { key: "Escape", bubbles: true, cancelable: true }));
  assert.equal(popDialog.hasAttribute("open"), false);
  const subTrigger = popDoc.querySelector('[data-app-id="subghz_remote"] .app-detail-trigger');
  assert.equal(
    popDoc.activeElement,
    subTrigger,
    "Escape after popstate modal switch must restore original trigger focus record",
  );

  // 4. popstate navigation to filtered-out app while activeElement is body -> #app-search fallback
  subTrigger.blur();
  assert.equal(popDoc.activeElement, popDoc.body);
  popWin.history.pushState(null, "", "/apps/?category=NFC&app=subghz_remote");
  popWin.dispatchEvent(new popWin.PopStateEvent("popstate"));
  assert.equal(popDialog.hasAttribute("open"), true);
  assert.equal(popDoc.querySelector('[data-app-id="subghz_remote"]'), null);

  popDoc.dispatchEvent(new popWin.KeyboardEvent("keydown", { key: "Escape", bubbles: true, cancelable: true }));
  assert.equal(popDialog.hasAttribute("open"), false);
  assert.equal(
    popDoc.activeElement,
    popDoc.getElementById("app-search"),
    "Escape after popstate to filtered-out app must fall back to #app-search",
  );
});

test("/apps/ repeated modal errors clear and re-apply #app-detail-error via rAF without duplicating modalAssertive across install, update, uninstall, and launch", async (t) => {
  const rafQueue = [];
  let nextRafId = 1;
  const prevRaf = globalThis.requestAnimationFrame;
  const prevCaf = globalThis.cancelAnimationFrame;
  globalThis.requestAnimationFrame = (cb) => {
    const id = nextRafId++;
    rafQueue.push({ id, cb });
    return id;
  };
  globalThis.cancelAnimationFrame = (id) => {
    const idx = rafQueue.findIndex((item) => item.id === id);
    if (idx !== -1) rafQueue.splice(idx, 1);
  };
  t.after(() => {
    if (prevRaf !== undefined) globalThis.requestAnimationFrame = prevRaf;
    else delete globalThis.requestAnimationFrame;
    if (prevCaf !== undefined) globalThis.cancelAnimationFrame = prevCaf;
    else delete globalThis.cancelAnimationFrame;
  });
  const flushRaf = () => {
    const batch = rafQueue.splice(0, rafQueue.length);
    for (const item of batch) item.cb(Date.now());
  };

  const { document, flipper } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
      freeSpace: 16 * 1024, // Triggers low-space install/update failure
    },
    seedFlipper: (f, s) => {
      f.dirs.add(APPS_DIR);
      f.dirs.add(`${APPS_DIR}/Sub-GHz`);
      f.dirs.add(`${APPS_DIR}/GPIO`);
      // Outdated bytes so Update and Uninstall are both available
      f.files.set(`${APPS_DIR}/Sub-GHz/subghz_remote.fap`, new Uint8Array([1, 2, 3, 4]));
      // Installed matching bytes so Open on Flipper is available
      f.files.set(`${APPS_DIR}/GPIO/uart_terminal.fap`, s.bytes.get("uart_terminal.fap"));
    },
  });

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  const dialog = document.getElementById("app-detail-dialog");
  const errEl = document.getElementById("app-detail-error");
  const errActionsEl = document.getElementById("app-detail-error-actions");

  // 1. Open modal for nfc_magic and trigger repeated low-space install error
  document.querySelector('[data-app-id="nfc_magic"] .app-detail-trigger').click();
  const modalAssertive = dialog.querySelector('[data-a11y-announce="assertive"]');
  assert.ok(modalAssertive, "modal assertive live region exists");

  dialog.querySelector('#app-detail-actions [data-action="install"]').click();
  await until(() => /Not enough free space/i.test(errEl.textContent), "initial install error shown");
  assert.equal(errEl.querySelector("a, button"), null);
  assert.equal(errActionsEl.hidden, false);
  assert.equal(errActionsEl.querySelector('a[href="/files/"]')?.dataset.focusKey, "detail:nfc_magic:error-files");
  assert.equal(modalAssertive.textContent, "", "install error not duplicated into modalAssertive");

  // Retry same failing install -> #app-detail-error clears synchronously and re-applies on rAF
  dialog.querySelector('#app-detail-actions [data-action="install"]').click();
  await until(
    () => errActionsEl.hidden === false && errEl.textContent === "" && rafQueue.length > 0,
    "repeated install error settled with recovery actions mounted and rAF queued",
  );
  assert.equal(errEl.textContent, "", "repeated identical alert clears text before animation frame");
  assert.equal(errActionsEl.hidden, false, "recovery actions stay mounted while alert text re-announces");
  flushRaf();
  assert.match(errEl.textContent, /Not enough free space/i, "repeated install error re-applied on rAF");
  assert.equal(modalAssertive.textContent, "", "repeated install error not duplicated into modalAssertive");

  // 2. Switch to uart_terminal (installed) -> test first + repeated launch error
  document.getElementById("app-detail-close").click();
  flipper.opts.appStartError = "ERROR_APP_SYSTEM_LOCKED";
  document.querySelector('[data-app-id="uart_terminal"] .app-detail-trigger').click();
  const uartAssertive = dialog.querySelector('[data-a11y-announce="assertive"]');

  // First launch error
  dialog.querySelector('#app-detail-actions [data-action="open"]').click();
  await until(() => /Another app is already running/i.test(errEl.textContent), "first launch error shown");
  assert.equal(errEl.querySelector("a, button"), null);
  assert.equal(uartAssertive.textContent, "", "launch error not duplicated into modalAssertive");

  // Repeated launch error -> clears and re-applies via rAF
  dialog.querySelector('#app-detail-actions [data-action="open"]').click();
  await until(
    () => errActionsEl.hidden === false && errEl.textContent === "" && rafQueue.length > 0,
    "repeated launch error settled with rAF queued",
  );
  assert.equal(errEl.textContent, "", "repeated launch alert clears text before animation frame");
  flushRaf();
  assert.match(errEl.textContent, /Another app is already running/i, "repeated launch error re-applied on rAF");
  assert.equal(uartAssertive.textContent, "", "repeated launch error not duplicated into modalAssertive");

  // 3. Switch to subghz_remote (outdated) -> test update error and uninstall error
  document.getElementById("app-detail-close").click();
  document.querySelector('[data-app-id="subghz_remote"] .app-detail-trigger').click();
  const subAssertive = dialog.querySelector('[data-a11y-announce="assertive"]');

  // Update error (low sdFree)
  dialog.querySelector('#app-detail-actions [data-action="update"]').click();
  await until(() => /Not enough free space/i.test(errEl.textContent), "update error shown in modal");
  assert.equal(errEl.querySelector("a, button"), null);
  assert.equal(subAssertive.textContent, "", "update error not duplicated into modalAssertive");

  // Uninstall error (SD card not ready)
  flipper.opts.sd = false;
  dialog.querySelector('#app-detail-actions [data-action="uninstall"]').click();
  await until(() => /Storage is not ready/i.test(errEl.textContent), "uninstall error shown in modal");
  assert.equal(errEl.querySelector("a, button"), null);
  assert.doesNotMatch(
    subAssertive.textContent,
    /Storage is not ready/i,
    "uninstall error not duplicated into modalAssertive",
  );
});

test("/apps/ closing live screen modal after background detail modal re-render restores focus to Open Live Screen by data-focus-key", async (t) => {
  const { document, flipper } = await openPage(t, {
    flipperOpts: {
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-003",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
      appStartError: "ERROR_APP_SYSTEM_LOCKED",
    },
    seedFlipper: (f, s) => {
      f.dirs.add(APPS_DIR);
      f.dirs.add(`${APPS_DIR}/Sub-GHz`);
      f.files.set(`${APPS_DIR}/Sub-GHz/subghz_remote.fap`, s.bytes.get("subghz_remote.fap"));
    },
  });

  document.getElementById("connect").click();
  await until(() => document.getElementById("device-summary").textContent.includes("Connected:"), "connected");

  // Open detail modal and trigger locked launch error
  document.querySelector('[data-app-id="subghz_remote"] .app-detail-trigger').click();
  const detailDialog = document.getElementById("app-detail-dialog");
  detailDialog.querySelector('#app-detail-actions [data-action="open"]').click();

  await until(
    () => document.querySelector("#app-detail-error-actions button"),
    "Open Live Screen recovery button rendered in #app-detail-error-actions",
  );

  const originalBtn = document.querySelector("#app-detail-error-actions button");
  assert.equal(originalBtn.dataset.focusKey, "detail:subghz_remote:error-live-screen");

  // Focus and click Open Live Screen -> opens #live-screen-dialog
  originalBtn.focus();
  originalBtn.click();
  const liveDialog = document.getElementById("live-screen-dialog");
  await until(() => flipper.streaming && liveDialog.hasAttribute("open"), "live screen modal opened");

  // Trigger a background re-render of #app-detail-dialog while #live-screen-dialog stays open and holds focus
  detailDialog.querySelector('#app-detail-actions [data-action="open"]').click();
  await until(
    () => {
      const currentBtn = document.querySelector("#app-detail-error-actions button");
      return Boolean(currentBtn && currentBtn !== originalBtn && !currentBtn.disabled);
    },
    "background re-render replaced original recovery button with enabled replacement",
  );

  const replacementBtn = document.querySelector("#app-detail-error-actions button");
  assert.ok(replacementBtn, "replacement recovery button exists");
  assert.notEqual(replacementBtn, originalBtn, "background re-render replaced the original recovery button node");
  assert.equal(originalBtn.isConnected, false, "original recovery button is detached");
  assert.equal(replacementBtn.dataset.focusKey, "detail:subghz_remote:error-live-screen");

  // Close live screen modal -> createDialogFocus().close() restores focus to replacementBtn by data-focus-key
  liveDialog.querySelector(".live-modal-close").click();
  await until(() => !flipper.streaming && !liveDialog.hasAttribute("open"), "live screen modal closed");
  assert.equal(
    document.activeElement,
    replacementBtn,
    "closing live screen modal after background re-render must restore focus to Open Live Screen by data-focus-key",
  );

  // Disconnect while focused on replacementBtn -> focus moves safely to #app-detail-close
  document.getElementById("disconnect").click();
  await until(() => document.getElementById("connect").hidden === false, "disconnected");
  assert.equal(document.getElementById("app-detail-error-actions").hidden, true);
  assert.equal(
    document.activeElement,
    document.getElementById("app-detail-close"),
    "disconnecting while focused on recovery control must fall back to #app-detail-close",
  );
});


