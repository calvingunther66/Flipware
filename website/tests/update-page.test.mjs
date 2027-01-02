// The /update/ page end to end, in jsdom: the page's own script, a fake Web
// Serial port in front of the mock Flipper, and /api mocked with a small
// release. Checks what a person would see at each step.
import { test } from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { createHash } from "node:crypto";
import { fileURLToPath } from "node:url";
import { JSDOM } from "jsdom";

import { MockFlipper, loadProto } from "./mock-flipper.mjs";
import { samplePackage } from "./package-fixture.mjs";
import { REGION_API_URL, REGION_FILE_PATH } from "../public/js/flipper/region.js";
import { WebSerialTransport, USB_FILTER } from "../public/js/flipper/rpc.js";
import { MANUAL_DISCONNECT_KEY } from "../public/js/flipper/connection.js";
import { tar, untar, gzip, gunzip } from "../public/js/flipper/tar.js";
import { INT_BACKUP_TEMP, INT_RESTORE_TEMP } from "../public/js/flipper/backup.js";
import {
  DFU_USB_VENDOR_ID,
  DFU_USB_PRODUCT_ID,
  STM32WB55_FLASH_START,
  DFU_REQ,
  DFU_STATE,
  DFU_STATUS,
  DFUSE_CMD,
  crc32Dfu,
} from "../public/js/flipper/dfu.js";

const here = path.dirname(fileURLToPath(import.meta.url));
const html = fs.readFileSync(path.join(here, "../public/update/index.html"), "utf8");
const styleCss = fs.readFileSync(path.join(here, "../public/style.css"), "utf8");

// A Web Serial port backed by a MockFlipper. The readable stream ends when
// the Flipper restarts, as the real port does.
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
        if (!controller) return;
        try {
          controller.enqueue(d);
        } catch (e) {}
      });
      const write = flipper.write.bind(flipper);
      flipper.write = async (d) => {
        await write(d);
        if (flipper.rebooted !== null)
          setTimeout(() => {
            try {
              if (controller) controller.error(new Error("device lost"));
            } catch (e) {}
          }, 5);
      };
    },
    async setSignals() {},
    disconnect() {
      if (controller) {
        const c = controller;
        controller = null;
        c.error(new Error("device lost"));
      }
    },
    async close() {
      controller = null;
      this.closed = true;
      this.readable = null;
    },
  };
}

const until = async (check, what, ms = 20000) => {
  const end = Date.now() + ms;
  while (!check()) {
    if (Date.now() > end) throw new Error("timed out waiting for " + what);
    await new Promise((r) => setTimeout(r, 10));
  }
};

let cleanupPrevPage = null;

async function openPage({
  flipperOpts = {},
  serial = true,
  usb = undefined,
  isSecureContext = true,
  userAgent = undefined,
  platform = undefined,
  maxTouchPoints = undefined,
  userAgentData = undefined,
  sha = null,
  openError = null,
  failReleases = false,
  clipboard = undefined,
  hasSums = true,
  inlineSha = false,
  failTgzOnce = false,
  failSums = false,
  query = "",
  releases = null,
  fullReleases = null,
  notesHandler = null,
  savedRelease = null,
  brokenStorage = false,
  regionResponse = null,
  getPorts = null,
  requestPort = null,
  pollConfig = null,
  savedChannel = null,
  customTgz = null,
  customFetchHandler = null,
  downloadChunkSize = null,
  onDownloadChunk = null,
} = {}) {
  if (cleanupPrevPage) {
    cleanupPrevPage();
    cleanupPrevPage = null;
  }
  const tgz = customTgz ?? samplePackage();
  const sum = sha ?? createHash("sha256").update(tgz).digest("hex");
  const url =
    "https://flipware-fw.dev/update/" +
    (query ? (query.startsWith("?") ? query : "?" + query) : "");
  const dom = new JSDOM(html, { url });
  const { window } = dom;
  if (brokenStorage) {
    Object.defineProperty(window, "localStorage", {
      get() {
        throw new Error("storage disabled");
      },
      configurable: true,
    });
  } else {
    if (savedRelease !== null) {
      window.localStorage.setItem("flipware_selected_release", savedRelease);
    }
    if (savedChannel !== null) {
      window.localStorage.setItem("flipware-channel", savedChannel);
    }
  }
  const proto = await loadProto();
  let flipper = new MockFlipper(proto, flipperOpts);
  let currentPort = null;
  const canvasOps = {
    createImageData: [],
    putImageData: [],
    clearRect: 0,
    drawImage: [],
    fillRect: [],
  };
  window.HTMLCanvasElement.prototype.getContext = function (kind) {
    if (kind !== "2d") return null;
    return {
      createImageData: (w, h) => {
        const img = { width: w, height: h, data: new Uint8ClampedArray(w * h * 4) };
        canvasOps.createImageData.push(img);
        return img;
      },
      putImageData: (img, x, y) =>
        canvasOps.putImageData.push({ width: img.width, height: img.height, x, y, data: img.data }),
      clearRect: () => {
        canvasOps.clearRect++;
      },
      fillRect: (x, y, w, h) => canvasOps.fillRect.push({ x, y, w, h }),
      drawImage: (src, x, y, w, h) => canvasOps.drawImage.push({ w, h }),
    };
  };
  window.HTMLCanvasElement.prototype.toDataURL = function () {
    return "data:image/png;base64,iVBORw0KGgo=";
  };
  const fetches = [];
  let releaseFailLeft =
    typeof failReleases === "number" ? failReleases : failReleases ? Infinity : 0;
  const pkgName = "flipper-z-f7-update-flpw-test.tgz";
  const defaultRelease = {
    tag: "flpw-test",
    name: "flpw-test",
    prerelease: false,
    date: "2026-12-07T00:00:00Z",
    package: inlineSha
      ? { name: pkgName, size: tgz.length, sha256: sum }
      : { name: pkgName, size: tgz.length },
    hasSums,
  };
  const releaseList = releases ?? [defaultRelease];
  const fullReleaseList = fullReleases ?? releaseList;
  let tgzAttempts = 0;
  const fetchMock = async (reqUrl) => {
    fetches.push(String(reqUrl));
    const parsedUrl = new URL(String(reqUrl), "https://flipware-fw.dev");
    const notesMatch = /^\/api\/releases\/([^/]+)\/notes$/.exec(String(reqUrl));
    if (notesMatch) {
      const tag = decodeURIComponent(notesMatch[1]);
      if (notesHandler) {
        const handled = await notesHandler(String(reqUrl), tag);
        if (handled) return handled;
      }
      const found = fullReleaseList.find((r) => r.tag === tag);
      if (!found) return Response.json({ error: `Release '${tag}' not found.` }, { status: 404 });
      return Response.json({ tag: found.tag, url: found.url || "", notes: found.notes ?? "" });
    }
    const ghTagMatch =
      parsedUrl.hostname === "api.github.com" &&
      /^\/repos\/[^/]+\/[^/]+\/releases\/tags\/([^/]+)$/.exec(parsedUrl.pathname);
    if (ghTagMatch) {
      const tag = decodeURIComponent(ghTagMatch[1]);
      if (notesHandler) {
        const handled = await notesHandler(String(reqUrl), tag);
        if (handled) return handled;
      }
      const found = fullReleaseList.find((r) => r.tag === tag);
      if (!found) return new Response("{}", { status: 404 });
      return Response.json({
        tag_name: found.tag,
        html_url: found.url || "",
        body: found.notes ?? "",
        draft: false,
      });
    }
    if (reqUrl === "/api/releases?view=installer" || parsedUrl.hostname === "api.github.com") {
      if (releaseFailLeft > 0) {
        releaseFailLeft--;
        return new Response("{}", { status: 502 });
      }
      return Response.json({ releases: releaseList });
    }
    if (reqUrl === "/api/releases") return Response.json({ releases: fullReleaseList });
    const match = releaseList.find(
      (r) =>
        r.package &&
        reqUrl ===
          `/api/download/${encodeURIComponent(r.tag)}/${encodeURIComponent(r.package.name)}`,
    );
    if (match) {
      tgzAttempts += 1;
      if (failTgzOnce && tgzAttempts === 1)
        return Response.json({ error: "transient error" }, { status: 502 });
      if (downloadChunkSize) {
        let offset = 0;
        let chunkIdx = 0;
        const stream = new ReadableStream({
          pull(controller) {
            if (offset >= tgz.length) {
              controller.close();
              return;
            }
            const end = Math.min(tgz.length, offset + downloadChunkSize);
            const slice = tgz.subarray(offset, end);
            offset = end;
            chunkIdx++;
            if (onDownloadChunk) onDownloadChunk(chunkIdx, offset, tgz.length);
            controller.enqueue(slice);
          },
        });
        return new Response(stream, { headers: { "content-length": String(tgz.length) } });
      }
      return new Response(tgz, { headers: { "content-length": String(tgz.length) } });
    }
    if (
      (reqUrl === "/api/download/flpw-test/SHA256SUMS" ||
        reqUrl === "/api/download/flpw-dev/SHA256SUMS") &&
      hasSums
    ) {
      if (failSums === "network") throw new TypeError("Failed to fetch");
      if (failSums)
        return Response.json({ error: "GitHub answered 502 for SHA256SUMS" }, { status: 502 });
      const devEntry = releaseList.find((r) => r.tag === "flpw-dev" && r.package);
      const lines = [`${sum}  ${pkgName}`];
      if (devEntry) lines.push(`${sum}  ${devEntry.package.name}`);
      return new Response(lines.join("\n") + "\n");
    }
    if (reqUrl === REGION_API_URL && regionResponse) return regionResponse();
    if (customFetchHandler) {
      const handled = await customFetchHandler(String(reqUrl), parsedUrl);
      if (handled !== undefined && handled !== null) return handled;
    }
    return new Response("{}", { status: 404 });
  };
  Object.defineProperty(window, "isSecureContext", { value: isSecureContext });
  let openErrToThrow = openError;
  let requestCount = 0;
  const serialApi = {
    requestPort: async (...args) => {
      requestCount++;
      if (openErrToThrow) {
        const err = openErrToThrow;
        openErrToThrow = null;
        return {
          async open() {
            throw err;
          },
          async close() {},
        };
      }
      if (requestPort) {
        currentPort = requestPort(...args);
        return currentPort;
      }
      if (currentPort) flipper = new MockFlipper(proto, flipperOpts);
      currentPort = fakePort(flipper);
      return currentPort;
    },
    getPorts: async () => (getPorts ? getPorts() : []),
  };
  const nav = serial ? { serial: serialApi } : {};
  if (usb !== undefined) nav.usb = usb;
  if (clipboard !== undefined) nav.clipboard = clipboard;
  if (userAgent !== undefined) nav.userAgent = userAgent;
  if (platform !== undefined) nav.platform = platform;
  if (maxTouchPoints !== undefined) nav.maxTouchPoints = maxTouchPoints;
  if (userAgentData !== undefined) nav.userAgentData = userAgentData;
  // The page module reads these as globals.
  Object.assign(globalThis, {
    window,
    document: window.document,
    fetch: fetchMock,
    HTMLElement: window.HTMLElement,
  });
  Object.defineProperty(globalThis, "navigator", { value: nav, configurable: true });
  const events = [];
  window.gtag = (kind, name, params) => {
    events.push({ kind, name, params });
  };
  const mod = await import(`../public/js/update-page.js?${Math.random()}`);
  if (pollConfig) Object.assign(mod.pollConfig, pollConfig);
  const $ = (id) => window.document.getElementById(id);
  cleanupPrevPage = () => {
    const sw = $("stop-wait");
    if (sw && !sw.hidden) sw.click();
  };
  return {
    window,
    $,
    getFlipper: () => flipper,
    getPort: () => currentPort,
    flipper,
    proto,
    fetches,
    events,
    canvasOps,
    getRequestCount: () => requestCount,
  };
}

test("no Web Serial on mobile: loads releases, shows Bluetooth install panel, updates links on selection, and copies channel URL", async () => {
  const copied = [];
  const releases = [
    {
      tag: "flpw-002",
      name: "flpw-002",
      prerelease: false,
      channel: "release",
      date: "2026-12-07T00:00:00Z",
      package: { name: "flipper-z-f7-update-flpw-002.tgz", size: 12800000 },
      hasSums: true,
    },
    {
      tag: "flpw-003-rc1",
      name: "flpw-003-rc1",
      prerelease: true,
      channel: "rc",
      date: "2026-12-10T00:00:00Z",
      package: { name: "flipper-z-f7-update-flpw-003-rc1.tgz", size: 12900000 },
      hasSums: true,
    },
  ];
  const { $, window, events } = await openPage({
    serial: false,
    userAgent:
      "Mozilla/5.0 (iPhone; CPU iPhone OS 18_0 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/18.0 Mobile/15E148 Safari/604.1",
    releases,
    clipboard: {
      writeText: async (text) => {
        copied.push(text);
      },
    },
  });

  await until(() => $("release").value === "flpw-002", "releases loaded without Web Serial");

  assert.equal($("page-title").textContent, "Install on your phone");
  assert.equal($("unsupported-desktop").hidden, true);
  assert.equal($("installer").hidden, false);
  assert.equal($("step-firmware").hidden, false);
  assert.equal($("source-choice").hidden, true);
  assert.equal($("step-bluetooth").hidden, false);
  assert.equal($("step-desktop-fallback").hidden, true);
  assert.equal($("step-connect").hidden, true);
  assert.equal($("step-install").hidden, true);
  assert.deepEqual(events.find((e) => e.name === "installer_unsupported")?.params, {
    client: "mobile",
  });

  const expectedDl002 =
    "https://flipware-fw.dev/api/download/flpw-002/flipper-z-f7-update-flpw-002.tgz";
  assert.equal(
    $("mobile-install-link").getAttribute("href"),
    `https://lab.flipper.net/?url=${encodeURIComponent(expectedDl002)}&channel=release&version=flpw-002`,
  );
  assert.equal($("mobile-download-link").getAttribute("href"), expectedDl002);
  assert.equal($("channel-url").value, "https://flipware-fw.dev/firmware/directory.json");

  // Selecting a pre-release updates the Flipper Mobile App and .tgz links.
  $("show-pre").checked = true;
  $("show-pre").dispatchEvent(new window.Event("change"));
  $("release").value = "flpw-003-rc1";
  $("release").dispatchEvent(new window.Event("change"));

  const expectedDlRc =
    "https://flipware-fw.dev/api/download/flpw-003-rc1/flipper-z-f7-update-flpw-003-rc1.tgz";
  assert.equal(
    $("mobile-install-link").getAttribute("href"),
    `https://lab.flipper.net/?url=${encodeURIComponent(expectedDlRc)}&channel=release-candidate&version=flpw-003-rc1`,
  );
  assert.equal($("mobile-download-link").getAttribute("href"), expectedDlRc);

  // Copy button copies directory.json URL and shows feedback.
  $("copy-channel-url").click();
  await until(() => $("copy-channel-url").textContent === "Copied", "channel url copied");
  assert.deepEqual(copied, ["https://flipware-fw.dev/firmware/directory.json"]);
});

test("no Web Serial on desktop: shows Chromium banner and desktop fallback panel, syncs .tgz link, and copies channel URL", async () => {
  const copied = [];
  const releases = [
    {
      tag: "flpw-002",
      name: "flpw-002",
      prerelease: false,
      channel: "release",
      date: "2026-12-07T00:00:00Z",
      package: { name: "flipper-z-f7-update-flpw-002.tgz", size: 12800000 },
      hasSums: true,
    },
    {
      tag: "flpw-003-rc1",
      name: "flpw-003-rc1",
      prerelease: true,
      channel: "rc",
      date: "2026-12-10T00:00:00Z",
      package: { name: "flipper-z-f7-update-flpw-003-rc1.tgz", size: 12900000 },
      hasSums: true,
    },
    {
      tag: "flpw-dev",
      name: "flpw-dev",
      prerelease: true,
      channel: "dev",
      date: "2026-12-12T00:00:00Z",
      package: { name: "flipper-z-f7-update-flpw-dev-abc1234.tgz", size: 13000000 },
      hasSums: true,
    },
  ];
  const { $, window, events } = await openPage({
    serial: false,
    userAgent:
      "Mozilla/5.0 (Macintosh; Intel Mac OS X 10.15; rv:134.0) Gecko/20100101 Firefox/134.0",
    platform: "MacIntel",
    maxTouchPoints: 0,
    releases,
    clipboard: {
      writeText: async (text) => {
        copied.push(text);
      },
    },
  });

  await until(() => $("release").value === "flpw-002", "releases loaded on unsupported desktop");

  assert.equal($("page-title").textContent, "Install in your browser");
  assert.notEqual($("page-title").textContent, "Install on your phone");
  assert.equal($("unsupported-desktop").hidden, false);
  assert.equal($("unsupported-desktop").getAttribute("role"), "alert");
  assert.match($("unsupported-desktop").textContent, /Chrome, Edge, Opera/);
  assert.equal($("step-firmware").hidden, false);
  assert.equal($("source-choice").hidden, true);
  assert.equal($("file-pick").hidden, true);
  assert.equal($("step-bluetooth").hidden, true);
  assert.equal($("step-desktop-fallback").hidden, false);
  assert.equal($("step-connect").hidden, true);
  assert.equal($("step-install").hidden, true);
  assert.deepEqual(events.find((e) => e.name === "installer_unsupported")?.params, {
    client: "desktop",
  });

  const fallbackLinks = [...$("step-desktop-fallback").querySelectorAll("a")];
  assert.ok(fallbackLinks.some((a) => a.getAttribute("href") === "https://flipperzero.one/update"));
  assert.ok(fallbackLinks.some((a) => a.getAttribute("href") === "/#install"));

  const expectedDl002 =
    "https://flipware-fw.dev/api/download/flpw-002/flipper-z-f7-update-flpw-002.tgz";
  assert.equal($("desktop-download-link").getAttribute("href"), expectedDl002);
  assert.equal(
    $("desktop-download-link").getAttribute("download"),
    "flipper-z-f7-update-flpw-002.tgz",
  );
  assert.equal($("desktop-channel-url").value, "https://flipware-fw.dev/firmware/directory.json");

  // Switching release updates #desktop-download-link.
  $("show-pre").checked = true;
  $("show-pre").dispatchEvent(new window.Event("change"));
  $("release").value = "flpw-003-rc1";
  $("release").dispatchEvent(new window.Event("change"));
  const expectedDlRc =
    "https://flipware-fw.dev/api/download/flpw-003-rc1/flipper-z-f7-update-flpw-003-rc1.tgz";
  assert.equal($("desktop-download-link").getAttribute("href"), expectedDlRc);

  // Switching to Dev channel updates #desktop-download-link.
  $("channel-dev").click();
  const expectedDlDev =
    "https://flipware-fw.dev/api/download/flpw-dev/flipper-z-f7-update-flpw-dev-abc1234.tgz";
  assert.equal($("desktop-download-link").getAttribute("href"), expectedDlDev);

  // Desktop Copy button copies directory.json URL and shows feedback.
  $("copy-desktop-channel-url").click();
  await until(
    () => $("copy-desktop-channel-url").textContent === "Copied",
    "desktop channel url copied",
  );
  assert.deepEqual(copied, ["https://flipware-fw.dev/firmware/directory.json"]);
});

test("insecure desktop context takes desktop fallback without mislabeling as a phone", async () => {
  const { $, events } = await openPage({
    serial: true,
    isSecureContext: false,
    userAgent:
      "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36",
    maxTouchPoints: 0,
  });

  await until(() => $("release").value === "flpw-test", "releases loaded over insecure context");
  assert.equal($("page-title").textContent, "Install in your browser");
  assert.equal($("unsupported-desktop").hidden, false);
  assert.equal($("step-desktop-fallback").hidden, false);
  assert.equal($("step-bluetooth").hidden, true);
  assert.deepEqual(events.find((e) => e.name === "installer_unsupported")?.params, {
    client: "desktop",
  });
});

test("iPadOS desktop-mode user agent routes to mobile Bluetooth flow via maxTouchPoints", async () => {
  const { $, events } = await openPage({
    serial: false,
    userAgent:
      "Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/18.0 Safari/605.1.15",
    platform: "MacIntel",
    maxTouchPoints: 5,
  });

  await until(() => $("release").value === "flpw-test", "releases loaded on iPadOS desktop mode");
  assert.equal($("page-title").textContent, "Install on your phone");
  assert.equal($("unsupported-desktop").hidden, true);
  assert.equal($("step-bluetooth").hidden, false);
  assert.equal($("step-desktop-fallback").hidden, true);
  assert.deepEqual(events.find((e) => e.name === "installer_unsupported")?.params, {
    client: "mobile",
  });
});

test("semantic form labels, fieldset grouping, and ARIA progress/status attributes are wired", async () => {
  const { window, $ } = await openPage();
  const doc = window.document;

  const fieldset = doc.querySelector("fieldset.choice");
  assert.ok(fieldset, "source radios are grouped in fieldset.choice");
  assert.equal(fieldset.querySelector("legend")?.textContent.trim(), "Firmware source");
  assert.equal(fieldset.querySelectorAll('input[type="radio"][name="source"]').length, 2);

  const fileLabel = doc.querySelector('label[for="file"]');
  assert.equal(fileLabel?.textContent.trim(), "Firmware update package (.tgz)");
  assert.equal($("file").getAttribute("aria-describedby"), "file-hint");
  assert.ok($("file-hint"), "file hint paragraph exists");

  const progressBar = $("progress-bar");
  assert.equal(progressBar.getAttribute("role"), "progressbar");
  assert.equal(progressBar.getAttribute("aria-label"), "Firmware installation progress");
  assert.equal(progressBar.getAttribute("aria-valuemin"), "0");
  assert.equal(progressBar.getAttribute("aria-valuemax"), "100");
  assert.equal(progressBar.getAttribute("aria-valuenow"), "0");
  assert.equal(progressBar.getAttribute("aria-valuetext"), "0%");
  assert.equal(progressBar.getAttribute("aria-live"), null);

  assert.equal($("stage").getAttribute("aria-live"), "polite");
  assert.equal($("stage").getAttribute("aria-atomic"), "true");
});

test("pick the release, connect, install: the Flipper gets the package and restarts into the updater", async () => {
  const { $, flipper, fetches } = await openPage();
  await until(() => $("release").value === "flpw-test", "the release list");
  assert.match($("package-status").textContent, /downloaded and checked when you press Install/);
  assert.equal($("install").disabled, true, "Install waits for a Flipper");
  // Nothing big is downloaded before Install.
  assert.ok(!fetches.some((u) => u.startsWith("/api/download/")));

  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");
  assert.equal($("d-name").textContent, "Testy");
  assert.equal($("d-firmware").textContent, "Momentum mntm-012 (2026-11-18)");
  assert.equal($("d-target").textContent, "Flipper Zero, target f7");
  assert.equal($("d-battery").textContent, "85% (discharging)");
  assert.equal($("d-radio").textContent, "1.20.0 (BLE Full)");
  assert.equal($("d-sd").textContent, "14.0 GB / 16.0 GB (2.0 GB free)");
  assert.equal($("d-int").textContent, "128 KB / 256 KB");
  assert.equal($("d-db").textContent, "Present");
  assert.equal($("install").disabled, false);

  $("install").click();
  await until(
    () => /restarted into its updater/.test($("install-status").textContent),
    "the install",
    30000,
  );
  assert.ok(
    fetches.includes("/api/download/flpw-test/SHA256SUMS"),
    "fetches SHA256SUMS on demand during Install",
  );
  assert.match($("package-status").textContent, /Checksum matches/);
  assert.equal(flipper.rebooted, 2);
  assert.equal(flipper.updateRequested, "/ext/update/f7-update-test/update.fuf");
  assert.equal($("bar").style.width, "100%");
  assert.equal($("progress-bar").getAttribute("aria-valuenow"), "100");
  assert.equal($("progress-bar").getAttribute("aria-valuetext"), "100%");
});

test("a download that doesn't match the checksum is refused before anything is copied", async () => {
  const { $, flipper, fetches } = await openPage({ sha: "0".repeat(64) });
  await until(() => $("release").value === "flpw-test", "the release list");
  assert.ok(!fetches.some((u) => u.startsWith("/api/download/")));
  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");
  $("install").click();
  await until(() => $("install-status").className.includes("bad"), "the error");
  assert.ok(fetches.includes("/api/download/flpw-test/SHA256SUMS"));
  assert.match($("install-status").textContent, /doesn't match the release's checksum/);
  assert.equal(flipper.files.size, 0);
  assert.equal(flipper.rebooted, null);
});

test("a release without SHA256SUMS warns and skips fetching SHA256SUMS", async () => {
  const { $, flipper, fetches } = await openPage({ hasSums: false });
  await until(() => $("release").value === "flpw-test", "the release list");
  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");
  $("install").click();
  await until(
    () => /restarted into its updater/.test($("install-status").textContent),
    "the install",
    30000,
  );
  assert.ok(!fetches.includes("/api/download/flpw-test/SHA256SUMS"));
  assert.match($("package-status").textContent, /has no checksum file/);
  assert.ok($("package-status").className.includes("warn"));
  assert.equal(flipper.rebooted, 2);
});

test("when SHA256SUMS is listed but can't be fetched, install fails before anything is copied", async () => {
  for (const mode of ["502", "network"]) {
    const { $, flipper, fetches } = await openPage({ failSums: mode });
    await until(() => $("release").value === "flpw-test", "the release list");
    $("connect").click();
    await until(() => $("connect-status").textContent === "Connected.", "connect");
    $("install").click();
    await until(() => $("install-status").className.includes("bad"), `error for ${mode}`);
    assert.ok(fetches.includes("/api/download/flpw-test/SHA256SUMS"));
    assert.match($("install-status").textContent, /Couldn't fetch the release's checksum/);
    assert.doesNotMatch($("package-status").textContent, /has no checksum file/);
    assert.equal(flipper.files.size, 0);
    assert.equal(flipper.rebooted, null);
  }
});

test("pre-populated package.sha256 is still honored without refetching SHA256SUMS", async () => {
  const { $, flipper, fetches } = await openPage({ inlineSha: true, hasSums: false });
  await until(() => $("release").value === "flpw-test", "the release list");
  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");
  $("install").click();
  await until(
    () => /restarted into its updater/.test($("install-status").textContent),
    "the install",
    30000,
  );
  assert.ok(!fetches.includes("/api/download/flpw-test/SHA256SUMS"));
  assert.match($("package-status").textContent, /Checksum matches/);
  assert.equal(flipper.rebooted, 2);
});

test("retrying Install after a download failure reuses the cached SHA256SUMS digest", async () => {
  const { $, flipper, fetches } = await openPage({ failTgzOnce: true });
  await until(() => $("release").value === "flpw-test", "the release list");
  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");

  $("install").click();
  await until(() => $("install-status").className.includes("bad"), "first install error");
  assert.equal(fetches.filter((u) => u === "/api/download/flpw-test/SHA256SUMS").length, 1);

  $("install").click();
  await until(
    () => /restarted into its updater/.test($("install-status").textContent),
    "second install",
    30000,
  );
  assert.equal(
    fetches.filter((u) => u === "/api/download/flpw-test/SHA256SUMS").length,
    1,
    "SHA256SUMS not refetched",
  );
  assert.match($("package-status").textContent, /Checksum matches/);
  assert.equal(flipper.rebooted, 2);
});

test("a PIN-locked Flipper gets the unlock hint", async () => {
  const { $ } = await openPage({ flipperOpts: { locked: true } });
  $("connect").click();
  await until(() => $("connect-status").className.includes("bad"), "the error", 15000);
  assert.match($("connect-status").textContent, /If it has a PIN, unlock it/);
  assert.equal($("device").hidden, true);
});

test("no SD card: Install stays off and the page says why", async () => {
  const { $ } = await openPage({ flipperOpts: { sd: false } });
  await until(() => $("release").value === "flpw-test", "the release list");
  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");
  assert.equal($("d-sd").textContent, "none found");
  assert.equal($("d-db").textContent, "Unavailable");
  assert.equal($("install").disabled, true);
  $("install").click();
  await until(() => $("install-status").className.includes("bad"), "the error");
  assert.match($("install-status").textContent, /no SD card/);
});

function makeReleases() {
  return [
    {
      tag: "flpw-003-rc1",
      name: "flpw-003-rc1",
      prerelease: true,
      date: "2026-12-10T00:00:00Z",
      url: "https://github.com/calvingunther66/flipware/releases/tag/flpw-003-rc1",
      notes: "- Preview build with **new** radio stack",
      package: { name: "flipper-z-f7-update-flpw-003-rc1.tgz", size: 4194304, sha256: null },
      assets: [],
    },
    {
      tag: "flpw-002",
      name: "flpw-002",
      prerelease: false,
      date: "2026-12-07T00:00:00Z",
      url: "https://github.com/calvingunther66/flipware/releases/tag/flpw-002",
      notes: "## Highlights\n- More room via LTO\n- Better `Sub-GHz` decoding",
      package: { name: "flipper-z-f7-update-flpw-002.tgz", size: 4404019, sha256: null },
      assets: [],
    },
    {
      tag: "flpw-001",
      name: "flpw-001",
      prerelease: false,
      date: "2026-11-18T00:00:00Z",
      url: "https://github.com/calvingunther66/flipware/releases/tag/flpw-001",
      notes: "",
      package: { name: "flipper-z-f7-update-flpw-001.tgz", size: 4000000, sha256: null },
      assets: [],
    },
  ];
}

test("?tag= preselects a release, renders inline markdown notes, and links View on GitHub in a new tab", async () => {
  const { $ } = await openPage({ query: "?tag=flpw-002", releases: makeReleases() });
  await until(() => $("release").value === "flpw-002", "flpw-002 selected");
  assert.equal($("show-pre").checked, false);

  const link = $("release-info").querySelector("a");
  assert.ok(link);
  assert.equal(link.textContent, "View on GitHub");
  assert.equal(
    link.getAttribute("href"),
    "https://github.com/calvingunther66/flipware/releases/tag/flpw-002",
  );
  assert.equal(link.getAttribute("target"), "_blank");
  assert.equal(link.getAttribute("rel"), "noopener");

  assert.equal($("release-notes").hidden, false);
  const body = $("release-notes-body");
  assert.ok(body.querySelector("h3"), "markdown ## heading renders as h3 under step h2");
  assert.equal(body.querySelector("h4"), null, "markdown ## heading must not skip to h4");
  assert.equal(body.querySelectorAll("li").length, 2);
  assert.equal(body.querySelector("code")?.textContent, "Sub-GHz");
});

test("?tag= matching a pre-release auto-enables #show-pre", async () => {
  const { $ } = await openPage({ query: "?tag=flpw-003-rc1", releases: makeReleases() });
  await until(() => $("release").value === "flpw-003-rc1", "prerelease selected");
  assert.equal($("show-pre").checked, true);
  assert.match($("release-notes-body").innerHTML, /<strong>new<\/strong>/);
});

test("unknown ?tag= falls back to latest stable release and shows a brief note", async () => {
  const { $ } = await openPage({ query: "?tag=flpw-999", releases: makeReleases() });
  await until(() => $("release").value === "flpw-002", "fallback to latest stable");
  assert.match($("package-status").textContent, /flpw-999/);
  assert.match($("package-status").textContent, /flpw-002/);
});

test("localStorage restores previous release and dropdown changes persist to localStorage and URL", async () => {
  const { window, $ } = await openPage({ savedRelease: "flpw-001", releases: makeReleases() });
  await until(() => $("release").value === "flpw-001", "saved release restored");
  assert.equal($("release-notes-body").textContent.trim(), "No release notes provided.");

  $("release").value = "flpw-002";
  $("release").dispatchEvent(new window.Event("change"));
  assert.equal(window.localStorage.getItem("flipware_selected_release"), "flpw-002");
  assert.equal(new URLSearchParams(window.location.search).get("tag"), "flpw-002");
});

test("broken localStorage is ignored silently", async () => {
  const { window, $ } = await openPage({ brokenStorage: true, releases: makeReleases() });
  await until(() => $("release").value === "flpw-002", "loads without throwing");
  $("release").value = "flpw-001";
  $("release").dispatchEvent(new window.Event("change"));
  assert.equal($("release").value, "flpw-001");
});

test("connected device firmware comparison updates #version-status and #install CTA dynamically", async () => {
  const { window, $ } = await openPage({
    query: "?tag=flpw-002",
    releases: makeReleases(),
    flipperOpts: { firmware_origin_fork: "Flipware", firmware_version: "flpw-001" },
  });
  await until(() => $("release").value === "flpw-002", "release loaded");
  assert.equal($("version-status").hidden, true);
  assert.equal($("install").textContent, "Install");

  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connected");
  assert.equal($("version-status").hidden, false);
  assert.match($("version-status").textContent, /Update available: flpw-001 → flpw-002/);
  assert.equal($("install").textContent, "Update");

  // Select same version -> Up to date + Reinstall
  $("release").value = "flpw-001";
  $("release").dispatchEvent(new window.Event("change"));
  assert.match($("version-status").textContent, /Up to date/);
  assert.equal($("install").textContent, "Reinstall");

  // Switch to local .tgz -> hides version status and resets CTA to Install
  const fileRadio = window.document.querySelector('input[name="source"][value="file"]');
  fileRadio.checked = true;
  fileRadio.dispatchEvent(new window.Event("change"));
  assert.equal($("version-status").hidden, true);
  assert.equal($("install").textContent, "Install");
});

test("older release selected and switching from non-Flipware firmware show accurate status", async () => {
  const { $ } = await openPage({
    query: "?tag=flpw-001",
    releases: makeReleases(),
    flipperOpts: { firmware_origin_fork: "Flipware", firmware_version: "flpw-002" },
  });
  await until(() => $("release").value === "flpw-001", "older release loaded");
  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connected");
  assert.match($("version-status").textContent, /Older release selected/);
  assert.equal($("install").textContent, "Install");

  const other = await openPage({
    query: "?tag=flpw-002",
    releases: makeReleases(),
    flipperOpts: { firmware_origin_fork: "Momentum", firmware_version: "mntm-012" },
  });
  await until(() => other.$("release").value === "flpw-002", "release loaded");
  other.$("connect").click();
  await until(() => other.$("connect-status").textContent === "Connected.", "connected");
  assert.match(other.$("version-status").textContent, /Switching from Momentum mntm-012/);
  assert.equal(other.$("install").textContent, "Install");
});

test("low battery: highlights battery warning and disables Install immediately after connect", async () => {
  const { $ } = await openPage({ flipperOpts: { batteryLevel: 38, chargeState: "charging" } });
  await until(() => $("release").value === "flpw-test", "the release list");
  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");
  assert.equal($("d-battery").textContent, "38% (charging), below 50% minimum");
  assert.equal($("d-battery").className, "bad");
  assert.equal($("install").disabled, true);
  assert.ok($("install-status").className.includes("bad"));
  assert.equal(
    $("install-status").textContent,
    "Battery is at 38%. Charge the Flipper to at least 50% before updating.",
  );
});

test("corrupt radio stack and missing Manifest show warnings in device diagnostics", async () => {
  const { $ } = await openPage({
    flipperOpts: { radioAlive: false, extFiles: [{ type: 1, name: "apps" }] },
  });
  await until(() => $("release").value === "flpw-test", "the release list");
  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");
  assert.match($("d-radio").textContent, /Corrupt/);
  assert.equal($("d-radio").className, "bad");
  assert.equal($("radio-hint").hidden, false);
  assert.equal($("radio-hint").querySelector("a")?.getAttribute("href"), "/faq/#stuck");
  assert.equal($("d-db").textContent, "Missing");
  assert.equal($("d-db").className, "warn");
  assert.equal($("db-hint").hidden, false);
  assert.equal($("db-hint").querySelector("a")?.getAttribute("href"), "/faq/#sd-card");
  assert.equal($("install").disabled, false);
});

test("older firmware without powerInfo or radio_alive shows Unavailable and does not block install", async () => {
  const { $, flipper } = await openPage({
    flipperOpts: { powerInfoNotImplemented: true, radioAlive: null },
  });
  await until(() => $("release").value === "flpw-test", "the release list");
  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");
  assert.equal($("d-battery").textContent, "Unavailable");
  assert.equal($("d-radio").textContent, "Unavailable");
  assert.equal($("radio-hint").hidden, true);
  assert.equal($("db-hint").hidden, true);
  assert.equal($("install").disabled, false);
  $("install").click();
  await until(
    () => /restarted into its updater/.test($("install-status").textContent),
    "the install",
    30000,
  );
  assert.equal(flipper.rebooted, 2);
});

test("release load failure shows inline Retry button that recovers", async () => {
  // First 2 requests (/api/releases + GitHub fallback) fail, then Retry succeeds.
  const { $ } = await openPage({ failReleases: 2 });
  await until(() => $("package-status").className.includes("bad"), "release error");
  const retryBtn = $("package-status").querySelector("button");
  assert.equal(retryBtn?.textContent, "Retry");
  retryBtn.click();
  await until(() => $("release").value === "flpw-test", "release retry success");
  assert.ok(!$("package-status").className.includes("bad"));
});

test("distinct port-open errors show accurate message, Retry button, and /faq/#no-answer link", async () => {
  const secErr = Object.assign(new Error("permission denied"), { name: "SecurityError" });
  const { $ } = await openPage({ openError: secErr });
  await until(() => $("release").value === "flpw-test", "the release list");
  $("connect").click();
  await until(() => $("connect-status").className.includes("bad"), "security error");
  assert.match($("connect-status").textContent, /permissions/i);
  const link = $("connect-status").querySelector("a");
  assert.equal(link?.getAttribute("href"), "/faq/#no-answer");
  const retryBtn = $("connect-status").querySelector("button");
  assert.equal(retryBtn?.textContent, "Retry");
  // Clicking Retry now succeeds on the next requestPort call.
  retryBtn.click();
  await until(() => $("connect-status").textContent === "Connected.", "connect after retry");
});

test("PIN-locked Flipper shows Retry button and /faq/#no-answer link", async () => {
  const { $ } = await openPage({ flipperOpts: { locked: true } });
  $("connect").click();
  await until(() => $("connect-status").className.includes("bad"), "no cli error", 15000);
  assert.equal($("connect-status").querySelector("button")?.textContent, "Retry");
  assert.equal($("connect-status").querySelector("a")?.getAttribute("href"), "/faq/#no-answer");
});

test("protobuf below 0.6 blocks Install upfront and directs user to qFlipper", async () => {
  const { $ } = await openPage({ flipperOpts: { protobufVersion: { major: 0, minor: 5 } } });
  await until(() => $("release").value === "flpw-test", "the release list");
  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");
  assert.equal($("install").disabled, true);
  assert.match($("install-status").textContent, /0\.5.*qFlipper/);
});

test("Re-check SD re-probes storageInfo without reconnecting", async () => {
  const { $, flipper } = await openPage({ flipperOpts: { sd: false } });
  await until(() => $("release").value === "flpw-test", "the release list");
  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");
  assert.equal($("d-sd").textContent, "none found");
  assert.equal($("d-db").textContent, "Unavailable");
  assert.equal($("sd-hint").hidden, false);
  assert.equal($("sd-hint").querySelector("a")?.getAttribute("href"), "/faq/#sd-card");
  assert.equal($("db-hint").hidden, true);
  assert.equal($("radio-hint").hidden, true);
  assert.equal($("install").disabled, true);

  // User inserts SD card and clicks Re-check SD.
  flipper.opts.sd = true;
  $("recheck-sd").click();
  await until(() => /GB free/.test($("d-sd").textContent), "sd re-check");
  assert.equal($("d-sd").textContent, "14.0 GB / 16.0 GB (2.0 GB free)");
  assert.equal($("d-db").textContent, "Present");
  assert.equal($("sd-hint").hidden, true);
  assert.equal($("db-hint").hidden, true);
  assert.equal($("install").disabled, false);
});

test("refused package shows Retry, Clean stale update, and /faq/#stuck link, and cleanup deletes folder", async () => {
  const { $, flipper } = await openPage({ flipperOpts: { updateResult: 2 } });
  await until(() => $("release").value === "flpw-test", "the release list");
  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");
  $("install").click();
  await until(() => $("install-status").className.includes("bad"), "install error", 20000);
  assert.match($("install-status").textContent, /manifest folder not found/);
  const buttons = [...$("install-status").querySelectorAll("button")].map((b) => b.textContent);
  assert.deepEqual(buttons, ["Retry", "Clean stale update"]);
  assert.equal($("install-status").querySelector("a")?.getAttribute("href"), "/faq/#stuck");
  assert.ok(flipper.dirs.has("/ext/update/f7-update-test"), "stale folder exists before cleanup");

  const cleanBtn = [...$("install-status").querySelectorAll("button")].find(
    (b) => b.textContent === "Clean stale update",
  );
  cleanBtn.click();
  await until(() => $("install-status").className.includes("ok"), "cleanup ok");
  assert.equal(flipper.dirs.has("/ext/update/f7-update-test"), false, "stale folder removed");
});

test("Clean stale update after disconnect shows warning without RPC", async () => {
  const { $, flipper, getPort } = await openPage({ flipperOpts: { updateResult: 2 } });
  await until(() => $("release").value === "flpw-test", "the release list");
  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");
  $("install").click();
  await until(() => $("install-status").className.includes("bad"), "install error", 20000);

  const cleanBtn = [...$("install-status").querySelectorAll("button")].find(
    (b) => b.textContent === "Clean stale update",
  );
  assert.ok(cleanBtn);

  // Unplug USB before clicking Clean stale update.
  getPort().disconnect();
  await until(
    () => $("connect-status").textContent === "The Flipper was disconnected.",
    "disconnect",
  );

  const receivedBefore = flipper.received.length;
  cleanBtn.click();
  await until(() => $("install-status").className.includes("warn"), "disconnect warning");
  assert.match($("install-status").textContent, /Connect your Flipper first/);
  assert.equal(flipper.received.length, receivedBefore, "no RPC sent after disconnect");
});

test("Copy log and Download log work with and without navigator.clipboard", async () => {
  let copiedText = null;
  const { $ } = await openPage({
    clipboard: {
      writeText: async (t) => {
        copiedText = t;
      },
    },
  });
  await until(() => $("release").value === "flpw-test", "the release list");
  $("log").textContent = "[12:00:00] info: test line\n";

  $("copy-log").click();
  await until(() => $("log-status").textContent === "Copied.", "copied status");
  assert.equal(copiedText, "[12:00:00] info: test line\n");
  assert.equal(
    $("report-issue").getAttribute("href"),
    "https://github.com/calvingunther66/Flipware/issues/new?template=01_bug_report.yml",
  );
  assert.equal($("report-issue").getAttribute("target"), "_blank");
  assert.equal($("report-issue").getAttribute("rel"), "noopener");

  // Download log creates a blob URL and clicks an anchor with flipware-installer-log.txt.
  let createdBlob = null;
  let revokedUrl = null;
  const origCreate = URL.createObjectURL;
  const origRevoke = URL.revokeObjectURL;
  URL.createObjectURL = (b) => {
    createdBlob = b;
    return "blob:test-log";
  };
  URL.revokeObjectURL = (u) => {
    revokedUrl = u;
  };
  try {
    $("download-log").click();
    assert.ok(createdBlob);
    assert.equal(await createdBlob.text(), "[12:00:00] info: test line\n");
    assert.equal(revokedUrl, "blob:test-log");
    assert.equal($("log-status").textContent, "Downloaded.");
  } finally {
    URL.createObjectURL = origCreate;
    URL.revokeObjectURL = origRevoke;
  }

  // Without navigator.clipboard, Copy log falls back gracefully and doesn't throw.
  const { $: $2 } = await openPage({ clipboard: undefined });
  await until(() => $2("release").value === "flpw-test", "the release list 2");
  $2("log").textContent = "fallback test\n";
  $2("copy-log").click();
  await until(
    () => /Copy unavailable|Copied/.test($2("log-status").textContent),
    "fallback status",
  );
});

test("live LCD mirror: connects, renders rotated frames, stops before install, and shows updating state", async () => {
  const { window, $, flipper, canvasOps } = await openPage();
  await until(() => $("release").value === "flpw-test", "the release list");

  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");
  await until(() => canvasOps.putImageData.length >= 1, "initial screen frame");
  assert.equal($("workspace").classList.contains("connected"), true);
  assert.equal($("screen-wrap").hidden, false);
  assert.equal($("screen").hidden, false);
  assert.equal($("screen-overlay").hidden, true);
  assert.equal($("screen").width, 128);
  assert.equal($("screen").height, 64);

  // Push a vertical frame and confirm canvas resizes without clipping.
  const vert = new Uint8Array(1024);
  vert[0] = 1;
  flipper.sendScreenFrame(vert, 2);
  await until(() => canvasOps.putImageData.length >= 2, "vertical screen frame");
  assert.equal($("screen").width, 64);
  assert.equal($("screen").height, 128);
  assert.equal($("screen").dataset.orientation, "vertical");

  let sawUpdatingDuringInstall = false;
  let sawRemoteLockedDuringInstall = false;
  const origHandle = flipper._handle.bind(flipper);
  flipper._handle = (m) => {
    if (m.content === "storageMkdirRequest") {
      if (
        !$("screen-overlay").hidden &&
        /Updating firmware/.test($("screen-overlay-text").textContent)
      ) {
        sawUpdatingDuringInstall = true;
      }
      const remoteBtns = [...window.document.querySelectorAll(".remote-btn")];
      if (
        remoteBtns.length === 6 &&
        remoteBtns.every((b) => b.disabled) &&
        $("save-png").disabled
      ) {
        sawRemoteLockedDuringInstall = true;
      }
    }
    return origHandle(m);
  };

  $("install").click();
  await until(
    () => /restarted into its updater/.test($("install-status").textContent),
    "the install",
    30000,
  );

  assert.equal(
    sawUpdatingDuringInstall,
    true,
    "preview should show updating overlay during install",
  );
  assert.equal(
    sawRemoteLockedDuringInstall,
    true,
    "remote controls and Save PNG should be locked during install",
  );
  const types = flipper.received.map((m) => m.content);
  const stopIdx = types.indexOf("guiStopScreenStreamRequest");
  const mkdirIdx = types.indexOf("storageMkdirRequest");
  assert.ok(stopIdx >= 0, "guiStopScreenStreamRequest must be sent");
  assert.ok(mkdirIdx > stopIdx, "guiStopScreenStreamRequest must precede storageMkdirRequest");
});

test("live LCD mirror: RPC error on startScreenStream logs warning, keeps fields visible, and allows install", async () => {
  const { $, flipper } = await openPage({
    flipperOpts: { screenStreamError: 3 /* ERROR_NOT_IMPLEMENTED */ },
  });
  await until(() => $("release").value === "flpw-test", "the release list");

  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");
  assert.equal($("device").hidden, false);
  assert.equal($("d-name").textContent, "Testy");
  assert.equal($("screen-overlay").hidden, false);
  assert.match($("screen-overlay-text").textContent, /Live screen unavailable/);
  assert.equal($("save-png").disabled, true);
  assert.match($("log").textContent, /warn: Live screen preview unavailable/);
  assert.equal($("install").disabled, false);

  $("install").click();
  await until(
    () => /restarted into its updater/.test($("install-status").textContent),
    "the install",
    30000,
  );
  assert.equal(flipper.rebooted, 2);
});

test("remote controls: button clicks and keyboard shortcuts scoped to #screen-wrap send serialized PRESS/SHORT/RELEASE", async () => {
  const { window, $, flipper, canvasOps } = await openPage({ flipperOpts: { frameOnInput: true } });
  await until(() => $("release").value === "flpw-test", "the release list");

  const screenWrap = $("screen-wrap");
  assert.equal(screenWrap.getAttribute("tabindex"), "0");
  assert.equal(screenWrap.getAttribute("role"), "group");
  assert.equal(screenWrap.getAttribute("aria-label"), "Flipper Zero live screen");
  assert.equal(screenWrap.getAttribute("aria-describedby"), "remote-hint");
  assert.equal(
    screenWrap.getAttribute("aria-disabled"),
    "true",
    "screen-wrap marked aria-disabled before connect",
  );

  const remoteHint = $("remote-hint");
  assert.ok(remoteHint && !remoteHint.hidden, "#remote-hint must be visible");
  assert.match(remoteHint.textContent, /Arrow keys/i);
  assert.match(remoteHint.textContent, /Tab/i);

  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");
  await until(() => canvasOps.putImageData.length >= 1, "initial frame");
  assert.equal(
    screenWrap.getAttribute("aria-disabled"),
    null,
    "screen-wrap aria-disabled cleared when connected",
  );

  const okBtn = window.document.querySelector('.remote-btn[data-key="OK"]');
  const backBtn = window.document.querySelector('.remote-btn[data-key="BACK"]');
  assert.equal(okBtn.disabled, false);
  okBtn.click();
  backBtn.click();
  await until(() => flipper.inputEvents.length === 6, "serialized remote clicks");
  assert.deepEqual(flipper.inputEvents, [
    { key: 4, type: 0 },
    { key: 4, type: 2 },
    { key: 4, type: 1 },
    { key: 5, type: 0 },
    { key: 5, type: 2 },
    { key: 5, type: 1 },
  ]);
  await until(() => canvasOps.putImageData.length >= 3, "frames updated after input");

  // Keyboard shortcuts outside #screen-wrap (document.body and <pre id="log">) must not be prevented or send input.
  for (const key of ["ArrowUp", "ArrowDown", "Backspace", "Escape", "Enter"]) {
    const bodyEv = new window.KeyboardEvent("keydown", { key, bubbles: true, cancelable: true });
    window.document.body.dispatchEvent(bodyEv);
    assert.equal(bodyEv.defaultPrevented, false, `${key} on body must not be prevented`);
    const logEv = new window.KeyboardEvent("keydown", { key, bubbles: true, cancelable: true });
    $("log").dispatchEvent(logEv);
    assert.equal(logEv.defaultPrevented, false, `${key} on #log must not be prevented`);
  }
  await new Promise((r) => setTimeout(r, 30));
  assert.equal(flipper.inputEvents.length, 6, "keydown on body or #log must not send input events");

  // Shortcuts inside form controls (#release, #show-pre) or Enter on a button must also be ignored.
  $("release").dispatchEvent(
    new window.KeyboardEvent("keydown", { key: "ArrowDown", bubbles: true, cancelable: true }),
  );
  $("show-pre").dispatchEvent(
    new window.KeyboardEvent("keydown", { key: "ArrowLeft", bubbles: true, cancelable: true }),
  );
  $("connect").dispatchEvent(
    new window.KeyboardEvent("keydown", { key: "Enter", bubbles: true, cancelable: true }),
  );
  await new Promise((r) => setTimeout(r, 30));
  assert.equal(flipper.inputEvents.length, 6, "form-focused shortcuts must not send input events");

  // Keyboard shortcuts on #screen-wrap send UP (0), OK (4), BACK (5), BACK (5) and preventDefault.
  const screenKeys = [
    ["ArrowUp", 0],
    ["Enter", 4],
    ["Backspace", 5],
    ["Escape", 5],
  ];
  let expectedCount = 6;
  for (const [key, code] of screenKeys) {
    const ev = new window.KeyboardEvent("keydown", { key, bubbles: true, cancelable: true });
    screenWrap.dispatchEvent(ev);
    assert.equal(ev.defaultPrevented, true, `${key} on #screen-wrap must be prevented`);
    screenWrap.dispatchEvent(
      new window.KeyboardEvent("keyup", { key, bubbles: true, cancelable: true }),
    );
    expectedCount += 3;
    await until(
      () => flipper.inputEvents.length === expectedCount,
      `keyboard ${key} on #screen-wrap`,
    );
    assert.deepEqual(flipper.inputEvents.slice(expectedCount - 3), [
      { key: code, type: 0 },
      { key: code, type: 2 },
      { key: code, type: 1 },
    ]);
  }

  // Tab on #screen-wrap must remain unprevented so keyboard users can leave freely (no keyboard trap).
  const tabEv = new window.KeyboardEvent("keydown", {
    key: "Tab",
    bubbles: true,
    cancelable: true,
  });
  screenWrap.dispatchEvent(tabEv);
  assert.equal(tabEv.defaultPrevented, false, "Tab on #screen-wrap must not be prevented");

  // Shortcuts must be ignored (and not preventDefault'd) when a modal <dialog> is open or a dialog is targeted.
  const dialog = $("consent");
  dialog.setAttribute("open", "");
  const origQuerySelector = window.document.querySelector.bind(window.document);
  window.document.querySelector = (sel) =>
    sel === "dialog:modal" ? dialog : origQuerySelector(sel);
  const escOnScreen = new window.KeyboardEvent("keydown", {
    key: "Escape",
    bubbles: true,
    cancelable: true,
  });
  screenWrap.dispatchEvent(escOnScreen);
  assert.equal(
    escOnScreen.defaultPrevented,
    false,
    "Escape on #screen-wrap must not be prevented while a modal dialog is open",
  );
  window.document.querySelector = origQuerySelector;
  const escInDialog = new window.KeyboardEvent("keydown", {
    key: "Escape",
    bubbles: true,
    cancelable: true,
  });
  dialog.querySelector("[data-consent-close]").dispatchEvent(escInDialog);
  assert.equal(escInDialog.defaultPrevented, false, "Escape inside dialog must not be prevented");
  const bsInDialog = new window.KeyboardEvent("keydown", {
    key: "Backspace",
    bubbles: true,
    cancelable: true,
  });
  dialog.dispatchEvent(bsInDialog);
  assert.equal(bsInDialog.defaultPrevented, false, "Backspace inside dialog must not be prevented");
  dialog.removeAttribute("open");
  await new Promise((r) => setTimeout(r, 30));
  assert.equal(
    flipper.inputEvents.length,
    expectedCount,
    "dialog-open and Tab events must not send input events",
  );
});

test("Save PNG: disabled until first frame, then exports 4x scaled PNG with opaque background", async () => {
  const { window, $, flipper, canvasOps } = await openPage({
    flipperOpts: { initialFrame: false },
  });
  await until(() => $("release").value === "flpw-test", "the release list");

  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");
  assert.equal($("save-png").disabled, true, "Save PNG stays disabled before first frame");

  flipper.sendScreenFrame(new Uint8Array(1024), 0);
  await until(() => !$("save-png").disabled, "Save PNG enabled after frame");

  let downloaded = null;
  const origClick = window.HTMLAnchorElement.prototype.click;
  window.HTMLAnchorElement.prototype.click = function () {
    downloaded = { href: this.href, download: this.download };
  };
  try {
    $("save-png").click();
  } finally {
    window.HTMLAnchorElement.prototype.click = origClick;
  }

  assert.ok(downloaded, "Save PNG should trigger download");
  assert.match(downloaded.download, /^flipper-screen-\d{8}-\d{6}\.png$/);
  assert.match(downloaded.href, /^data:image\/png;base64,/);
  assert.ok(
    canvasOps.fillRect.some((r) => r.w === 512 && r.h === 256),
    "fills 4x background before drawImage",
  );
  assert.ok(
    canvasOps.drawImage.some((d) => d.w === 512 && d.h === 256),
    "scales 128x64 canvas by 4x",
  );
});

test("Expand button opens 4x live screen modal with rotation, PNG export, and keeps inline stream on close", async () => {
  const { window, $, flipper, canvasOps } = await openPage();
  await until(() => $("release").value === "flpw-test", "the release list");

  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");
  await until(() => canvasOps.putImageData.length >= 1, "initial frame");

  const expandBtn = $("expand-screen");
  assert.equal(expandBtn.disabled, false);
  expandBtn.click();

  const dialog = $("live-screen-dialog");
  assert.ok(dialog, "live screen modal dialog should be created");
  assert.equal(dialog.hasAttribute("open"), true);

  const modalCanvas = dialog.querySelector(".live-modal-canvas");
  assert.equal(modalCanvas.width, 128);
  assert.equal(modalCanvas.height, 64);
  assert.equal(modalCanvas.dataset.orientation, "horizontal");

  // Rotate 90 degrees -> vertical (64x128)
  dialog.querySelector(".live-modal-rotate").click();
  assert.equal(modalCanvas.width, 64);
  assert.equal(modalCanvas.height, 128);
  assert.equal(modalCanvas.dataset.orientation, "vertical");

  // Export rotated 4x PNG (256x512)
  let downloaded = null;
  const origClick = window.HTMLAnchorElement.prototype.click;
  window.HTMLAnchorElement.prototype.click = function () {
    downloaded = { href: this.href, download: this.download };
  };
  try {
    dialog.querySelector(".live-modal-save").click();
  } finally {
    window.HTMLAnchorElement.prototype.click = origClick;
  }
  assert.ok(downloaded);
  assert.match(downloaded.download, /^flipper-screen-\d{8}-\d{6}\.png$/);
  assert.ok(
    canvasOps.drawImage.some((d) => d.w === 256 && d.h === 512),
    "exports rotated 4x PNG",
  );

  // Closing the modal on /update/ keeps the inline stream active and restores focus.
  dialog.querySelector(".live-modal-close").click();
  assert.equal(dialog.hasAttribute("open"), false);
  assert.equal(flipper.streaming, true, "inline stream should remain active on /update/");
  assert.equal(window.document.activeElement, expandBtn, "focus returns to Expand button");
});

test("install failure while connected resumes live screen stream and unlocks remote controls", async () => {
  const { window, $, flipper, canvasOps } = await openPage({ flipperOpts: { updateResult: 2 } });
  await until(() => $("release").value === "flpw-test", "the release list");

  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");
  await until(() => canvasOps.putImageData.length >= 1, "initial frame");

  const framesBefore = canvasOps.putImageData.length;
  $("install").click();
  await until(() => $("install-status").className.includes("bad"), "install error", 20000);
  await until(
    () => canvasOps.putImageData.length > framesBefore,
    "resumed screen frame after install error",
  );
  assert.equal(flipper.streaming, true);
  assert.equal($("screen-overlay").hidden, true);
  assert.equal(window.document.querySelector('.remote-btn[data-key="OK"]').disabled, false);
});

test("live LCD mirror: disconnect hides device and clears canvas, reconnect starts a fresh stream", async () => {
  const { $, getPort, getFlipper, canvasOps } = await openPage();
  await until(() => $("release").value === "flpw-test", "the release list");

  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");
  await until(() => canvasOps.putImageData.length >= 1, "first stream frame");

  const clearsBefore = canvasOps.clearRect;
  getPort().disconnect();
  await until(() => $("device").hidden === true, "disconnect hides device");
  assert.ok(canvasOps.clearRect > clearsBefore, "disconnect clears canvas");

  const framesBefore = canvasOps.putImageData.length;
  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "reconnect");
  await until(
    () => canvasOps.putImageData.length > framesBefore,
    "fresh stream frame after reconnect",
  );
  assert.equal(getFlipper().streaming, true);
});

test("live LCD mirror: subsequent frames skip refresh and createImageData while #save-png enables on first frame", async () => {
  const { window, $, flipper, canvasOps } = await openPage({
    flipperOpts: { initialFrame: false },
  });
  await until(() => $("release").value === "flpw-test", "the release list");

  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");
  assert.equal($("save-png").disabled, true, "#save-png stays disabled before first frame");
  assert.equal(canvasOps.createImageData.length, 0);

  let qsaCalls = 0;
  const origQsa = window.document.querySelectorAll.bind(window.document);
  window.document.querySelectorAll = (...args) => {
    qsaCalls++;
    return origQsa(...args);
  };

  // Short/invalid frame should not enable #save-png or allocate ImageData.
  flipper.sendScreenFrame(new Uint8Array(10), 0);
  await new Promise((r) => setTimeout(r, 25));
  assert.equal($("save-png").disabled, true);
  assert.equal(canvasOps.createImageData.length, 0);
  assert.equal(qsaCalls, 0);

  // First valid frame allocates one ImageData, hides overlay, and runs refresh() to enable #save-png.
  const frame1 = new Uint8Array(1024);
  frame1[0] = 1;
  flipper.sendScreenFrame(frame1, 0);
  await until(() => canvasOps.putImageData.length === 1, "first rendered frame");
  assert.equal($("save-png").disabled, false, "#save-png enables on first frame");
  assert.equal($("screen-overlay").hidden, true);
  assert.equal(canvasOps.createImageData.length, 1);
  assert.ok(qsaCalls > 0, "refresh() runs on the first frame");

  // Subsequent same-orientation frames reuse ImageData and skip refresh() entirely.
  qsaCalls = 0;
  const firstBuf = canvasOps.putImageData[0].data;
  for (let i = 0; i < 10; i++) {
    const f = new Uint8Array(1024);
    f[i] = 0xff;
    flipper.sendScreenFrame(f, 0);
  }
  await until(() => canvasOps.putImageData.length === 11, "10 subsequent frames rendered");
  assert.equal(
    canvasOps.createImageData.length,
    1,
    "no new ImageData allocated for subsequent frames",
  );
  assert.equal(qsaCalls, 0, "subsequent frames must not trigger refresh() DOM sweeps");
  for (let i = 1; i < 11; i++) {
    assert.equal(
      canvasOps.putImageData[i].data,
      firstBuf,
      `frame ${i} reuses cached ImageData buffer`,
    );
  }

  // Orientation change reallocates ImageData once without triggering refresh().
  const vert = new Uint8Array(1024);
  vert[0] = 1;
  flipper.sendScreenFrame(vert, 2);
  await until(() => canvasOps.putImageData.length === 12, "vertical frame rendered");
  assert.equal(canvasOps.createImageData.length, 2, "vertical frame reallocates ImageData once");
  assert.equal(qsaCalls, 0, "orientation change does not trigger refresh()");
  assert.equal($("screen").width, 64);
  assert.equal($("screen").height, 128);
});

test("WebSerialTransport.findKnown() filters granted ports by USB_FILTER", async () => {
  const flipperPort = {
    getInfo: () => ({ usbVendorId: USB_FILTER.usbVendorId, usbProductId: USB_FILTER.usbProductId }),
  };
  const otherPort = { getInfo: () => ({ usbVendorId: 0x1234, usbProductId: 0x5678 }) };
  const noInfoPort = {};
  Object.defineProperty(globalThis, "navigator", {
    value: { serial: { getPorts: async () => [otherPort, flipperPort, noInfoPort] } },
    configurable: true,
  });
  const known = await WebSerialTransport.findKnown();
  assert.equal(known.length, 1);
  assert.equal(known[0].port, flipperPort);
});

test("granted Flipper port auto-connects on load without opening the port picker", async () => {
  const proto = await loadProto();
  const knownFlipper = new MockFlipper(proto, {
    firmwareOrigin: "Flipware",
    firmwareVersion: "flpw-0.1.0",
  });
  const port = fakePort(knownFlipper);
  const { $, getRequestCount } = await openPage({
    getPorts: () => [port],
  });
  await until(() => $("connect-status").textContent === "Auto-connected via USB.", "auto-connect");
  assert.equal(getRequestCount(), 0, "requestPort must not be called for auto-connect");
  assert.equal($("device").hidden, false);
  assert.equal($("d-name").textContent, "Testy");
  assert.equal($("d-firmware").textContent, "Flipware flpw-0.1.0 (2026-11-18)");
  assert.equal($("connect").textContent, "Disconnect");
});

test("clicking Disconnect stops the RPC session, closes the port, and resets Step 2", async () => {
  const proto = await loadProto();
  const knownFlipper = new MockFlipper(proto);
  const port = fakePort(knownFlipper);
  const { $ } = await openPage({
    getPorts: () => [port],
  });
  await until(() => $("connect").textContent === "Disconnect", "auto-connect");
  await until(() => $("release").value === "flpw-test", "the release list");
  assert.equal($("install").disabled, false);

  $("connect").click();
  await until(() => $("connect").textContent === "Connect", "disconnect");
  await until(() => port.closed === true, "serial port should be closed");
  assert.ok(
    knownFlipper.received.some((m) => m.content === "stopSession"),
    "session.stop() should send stopSession",
  );
  assert.equal($("device").hidden, true);
  assert.equal($("install").disabled, true);
  assert.equal($("connect-status").textContent, "Disconnected.");
});

test("post-reboot polling reconnects when Flipper returns and reports its firmware", async () => {
  const proto = await loadProto();
  const initialFlipper = new MockFlipper(proto, {
    firmwareOrigin: "Momentum",
    firmwareVersion: "mntm-012",
  });
  const updatedFlipper = new MockFlipper(proto, {
    firmwareOrigin: "Flipware",
    firmwareVersion: "flpw-test",
  });
  let pollAttempts = 0;
  let booted = false;

  const { $ } = await openPage({
    requestPort: () => fakePort(initialFlipper),
    getPorts: () => {
      if (initialFlipper.rebooted === null) return [];
      pollAttempts++;
      if (pollAttempts < 2) return []; // still rebooting
      if (!booted) booted = true;
      return [fakePort(updatedFlipper)];
    },
    pollConfig: { intervalMs: 25, timeoutMs: 5000 },
  });

  await until(() => $("release").value === "flpw-test", "the release list");
  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");
  assert.equal($("d-firmware").textContent, "Momentum mntm-012 (2026-11-18)");

  $("install").click();
  await until(
    () => /Reconnected\./.test($("install-status").textContent),
    "post-reboot reconnection",
    15000,
  );
  assert.equal($("d-firmware").textContent, "Flipware flpw-test (2026-11-18)");
  assert.equal($("device").hidden, false);
  assert.equal($("connect").textContent, "Disconnect");
  assert.equal($("connect-status").textContent, "Auto-connected via USB.");
  assert.equal($("stop-wait").hidden, true);
  assert.equal($("stage").textContent, "Reconnected after reboot");
  assert.equal(
    $("install-status").textContent,
    "Reconnected. Testy now reports Flipware flpw-test.",
  );
  assert.ok(!/verified/i.test($("install-status").textContent));
  assert.ok($("install-status").className.includes("ok"));
});

test("Stop waiting cancels post-reboot polling cleanly", async () => {
  const proto = await loadProto();
  const initialFlipper = new MockFlipper(proto);
  let pollsAfterStop = 0;
  let stopped = false;

  const { $ } = await openPage({
    requestPort: () => fakePort(initialFlipper),
    getPorts: () => {
      if (stopped) pollsAfterStop++;
      return [];
    },
    pollConfig: { intervalMs: 25, timeoutMs: 5000 },
  });

  await until(() => $("release").value === "flpw-test", "the release list");
  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");
  $("install").click();
  await until(() => $("stop-wait").hidden === false, "waiting state");

  $("stop-wait").click();
  stopped = true;
  assert.equal($("stop-wait").hidden, true);
  assert.match($("install-status").textContent, /Stopped waiting/);
  assert.ok($("install-status").className.includes("warn"));
  await new Promise((r) => setTimeout(r, 80));
  assert.equal(pollsAfterStop, 0, "no further polls should occur after Stop waiting");
});

test("post-reboot polling times out and advises checking the Flipper screen and clicking Connect", async () => {
  const proto = await loadProto();
  const initialFlipper = new MockFlipper(proto);

  const { $ } = await openPage({
    requestPort: () => fakePort(initialFlipper),
    getPorts: () => [],
    pollConfig: { intervalMs: 20, timeoutMs: 60 },
  });

  await until(() => $("release").value === "flpw-test", "the release list");
  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");
  $("install").click();
  await until(
    () => /Check the Flipper's screen and click Connect/.test($("install-status").textContent),
    "poll timeout",
    5000,
  );
  assert.equal($("stop-wait").hidden, true);
  assert.ok($("install-status").className.includes("warn"));
});

test("post-reboot polling reports unchanged firmware without claiming it is verified", async () => {
  const proto = await loadProto();
  const initialFlipper = new MockFlipper(proto, {
    firmwareOrigin: "Momentum",
    firmwareVersion: "mntm-012",
  });
  const unchangedFlipper = new MockFlipper(proto, {
    firmwareOrigin: "Momentum",
    firmwareVersion: "mntm-012",
  });

  const { $ } = await openPage({
    requestPort: () => fakePort(initialFlipper),
    getPorts: () => (initialFlipper.rebooted !== null ? [fakePort(unchangedFlipper)] : []),
    pollConfig: { intervalMs: 20, timeoutMs: 5000 },
  });

  await until(() => $("release").value === "flpw-test", "the release list");
  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");
  $("install").click();
  await until(
    () => /now reports Momentum mntm-012/.test($("install-status").textContent),
    "reconnection report",
    15000,
  );
  assert.ok(!/verified/i.test($("install-status").textContent));
  assert.equal($("d-firmware").textContent, "Momentum mntm-012 (2026-11-18)");
  assert.equal($("stop-wait").hidden, true);
});

test("clicking Connect manually during post-reboot polling stops polling and connects", async () => {
  const proto = await loadProto();
  const initialFlipper = new MockFlipper(proto);
  const manualFlipper = new MockFlipper(proto, {
    firmwareOrigin: "Flipware",
    firmwareVersion: "flpw-test",
  });
  let reqIdx = 0;

  const { $ } = await openPage({
    requestPort: () => fakePort(reqIdx++ === 0 ? initialFlipper : manualFlipper),
    getPorts: () => [],
    pollConfig: { intervalMs: 25, timeoutMs: 5000 },
  });

  await until(() => $("release").value === "flpw-test", "the release list");
  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");
  $("install").click();
  await until(() => $("stop-wait").hidden === false, "waiting state");

  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "manual reconnect");
  assert.equal($("stop-wait").hidden, true);
  assert.equal($("d-firmware").textContent, "Flipware flpw-test (2026-11-18)");
  assert.equal($("connect").textContent, "Disconnect");
});

test("requests /api/releases?view=installer and preserves empty-state message when releases lack packages", async () => {
  const { $, fetches } = await openPage({
    releases: [
      {
        tag: "v1.0.0",
        name: "First",
        prerelease: false,
        date: "2026-11-01T00:00:00Z",
        package: null,
        hasSums: false,
      },
    ],
  });
  await until(
    () => $("release").textContent.includes("No release with an update package yet"),
    "empty package message",
  );
  assert.deepEqual(fetches, ["/api/releases?view=installer"]);
});

test("slim view=installer payload constructs View on GitHub link and lazily loads per-tag release notes on expand", async () => {
  const slim = makeReleases().map(({ tag, name, prerelease, date, package: pkg }) => ({
    tag,
    name,
    prerelease,
    date,
    package: pkg,
    hasSums: true,
  }));
  const { window, $, fetches } = await openPage({
    query: "?tag=flpw-002",
    releases: slim,
    fullReleases: makeReleases(),
  });
  await until(() => $("release").value === "flpw-002", "slim flpw-002 selected");
  assert.deepEqual(fetches, ["/api/releases?view=installer"]);

  const link = $("release-info").querySelector("a");
  assert.equal(
    link?.getAttribute("href"),
    "https://github.com/calvingunther66/flipware/releases/tag/flpw-002",
  );

  const notesBox = $("release-notes");
  assert.equal(notesBox.hidden, false);
  notesBox.open = true;
  notesBox.dispatchEvent(new window.Event("toggle"));
  await until(
    () => $("release-notes-body").querySelector("code")?.textContent === "Sub-GHz",
    "lazy notes rendered",
  );
  assert.deepEqual(fetches, ["/api/releases?view=installer", "/api/releases/flpw-002/notes"]);
  assert.ok(!fetches.includes("/api/releases"), "must never fetch full /api/releases");

  // Switching to flpw-001 fetches only flpw-001 notes and renders empty state without refetching on re-expand.
  $("release").value = "flpw-001";
  $("release").dispatchEvent(new window.Event("change"));
  await until(
    () => $("release-notes-body").textContent.trim() === "No release notes provided.",
    "flpw-001 empty notes rendered",
  );
  assert.deepEqual(fetches, [
    "/api/releases?view=installer",
    "/api/releases/flpw-002/notes",
    "/api/releases/flpw-001/notes",
  ]);

  // Collapsing and re-expanding empty notes does not refetch.
  notesBox.open = false;
  notesBox.dispatchEvent(new window.Event("toggle"));
  notesBox.open = true;
  notesBox.dispatchEvent(new window.Event("toggle"));
  assert.equal($("release-notes-body").textContent.trim(), "No release notes provided.");
  assert.equal(fetches.length, 3);

  // Switching back to flpw-002 uses cached notes with zero additional network requests.
  $("release").value = "flpw-002";
  $("release").dispatchEvent(new window.Event("change"));
  assert.equal($("release-notes-body").querySelector("code")?.textContent, "Sub-GHz");
  assert.equal(fetches.length, 3);
});

test("switching releases while notes fetch is in flight discards stale response and deduplicates concurrent loads", async () => {
  const full = [
    { ...makeReleases()[0], tag: "flpw-002", name: "flpw-002", notes: "Notes for **release A**." },
    { ...makeReleases()[1], tag: "flpw-001", name: "flpw-001", notes: "Notes for **release B**." },
  ];
  const slim = full.map(({ tag, name, prerelease, date, package: pkg }) => ({
    tag,
    name,
    prerelease,
    date,
    package: pkg,
    hasSums: true,
  }));

  let resolveA;
  const gateA = new Promise((r) => {
    resolveA = r;
  });
  const { window, $, fetches } = await openPage({
    query: "?tag=flpw-002",
    releases: slim,
    fullReleases: full,
    notesHandler: async (url, tag) => {
      if (tag === "flpw-002") {
        await gateA;
        return Response.json({ tag: "flpw-002", url: full[0].url, notes: full[0].notes });
      }
      if (tag === "flpw-001") {
        return Response.json({ tag: "flpw-001", url: full[1].url, notes: full[1].notes });
      }
      return null;
    },
  });
  await until(() => $("release").value === "flpw-002", "flpw-002 selected");

  const notesBox = $("release-notes");
  notesBox.open = true;
  notesBox.dispatchEvent(new window.Event("toggle"));
  // Fire a second toggle while A is still pending to verify per-tag deduplication.
  notesBox.dispatchEvent(new window.Event("toggle"));
  await until(() => fetches.includes("/api/releases/flpw-002/notes"), "A notes requested");
  assert.equal(fetches.filter((u) => u === "/api/releases/flpw-002/notes").length, 1);

  // Switch to release B while A is still pending.
  $("release").value = "flpw-001";
  $("release").dispatchEvent(new window.Event("change"));
  await until(() => $("release-notes-body").textContent.includes("release B"), "B notes rendered");

  // Resolve A now; B's rendered notes must NOT be overwritten.
  resolveA();
  await new Promise((r) => setTimeout(r, 25));
  assert.ok(
    $("release-notes-body").textContent.includes("release B"),
    "stale A response must not overwrite B",
  );
  assert.ok(!$("release-notes-body").textContent.includes("release A"));

  // Switching back to A uses the cached notes that arrived while B was active (0 new fetches).
  const fetchCountBefore = fetches.length;
  $("release").value = "flpw-002";
  $("release").dispatchEvent(new window.Event("change"));
  assert.ok($("release-notes-body").textContent.includes("release A"));
  assert.equal(fetches.length, fetchCountBefore);
});

test("falls back to GitHub single-release tag endpoint when /api/releases/<tag>/notes returns HTTP 502", async () => {
  const full = makeReleases();
  const slim = full.map(({ tag, name, prerelease, date, package: pkg }) => ({
    tag,
    name,
    prerelease,
    date,
    package: pkg,
    hasSums: true,
  }));
  const { window, $, fetches } = await openPage({
    query: "?tag=flpw-002",
    releases: slim,
    fullReleases: full,
    notesHandler: async (url) => {
      if (url === "/api/releases/flpw-002/notes") {
        return Response.json({ error: "Upstream 502" }, { status: 502 });
      }
      return null;
    },
  });
  await until(() => $("release").value === "flpw-002", "flpw-002 selected");

  const notesBox = $("release-notes");
  notesBox.open = true;
  notesBox.dispatchEvent(new window.Event("toggle"));
  await until(
    () => $("release-notes-body").querySelector("code")?.textContent === "Sub-GHz",
    "fallback notes rendered",
  );
  assert.deepEqual(fetches, [
    "/api/releases?view=installer",
    "/api/releases/flpw-002/notes",
    "https://api.github.com/repos/calvingunther66/flipware/releases/tags/flpw-002",
  ]);
  assert.ok(!fetches.includes("/api/releases"), "must not fall back to full /api/releases");
});

test("unparseable firmware tag not in the release list shows neutral status instead of Update available", async () => {
  const { $ } = await openPage({
    query: "?tag=flpw-002",
    releases: makeReleases(),
    flipperOpts: { firmware_origin_fork: "Flipware", firmware_version: "dev-abc1234" },
  });
  await until(() => $("release").value === "flpw-002", "release loaded");
  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connected");
  assert.equal($("version-status").hidden, false);
  assert.equal($("version-status").textContent, "Installed: dev-abc1234 · Selected: flpw-002");
  assert.equal($("version-status").className, "version-status");
  assert.equal($("install").textContent, "Install");
});

test("non-zero hardware_region provisions /int/.region_data and logs stages", async () => {
  const bundle = {
    success: {
      bands: { F_US_433: { start: 433050000, end: 434790000, max_power: 12, duty_cycle: 50 } },
      countries: { US: ["F_US_433"] },
      country: "US",
      default: ["F_US_433"],
    },
  };
  const { $, flipper, fetches } = await openPage({
    flipperOpts: { region: "1" },
    regionResponse: () => Response.json(bundle),
  });
  await until(() => $("release").value === "flpw-test", "the release list");
  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");
  $("install").click();
  await until(
    () => /restarted into its updater/.test($("install-status").textContent),
    "the install",
    30000,
  );
  assert.ok(fetches.includes(REGION_API_URL));
  assert.ok(flipper.files.has(REGION_FILE_PATH));
  assert.match($("log").textContent, /Provisioning Sub-GHz region data/);
  assert.match($("log").textContent, /Writing Sub-GHz region \(US\)/);
  assert.equal(flipper.rebooted, 2);
});

test("region API failure aborts when /int/.region_data is missing, and warns + continues when it exists", async () => {
  // Missing /int/.region_data -> aborts with error, no reboot.
  {
    const { $, flipper } = await openPage({
      flipperOpts: { region: "1" },
      regionResponse: () => new Response("offline", { status: 503 }),
    });
    await until(() => $("release").value === "flpw-test", "the release list");
    $("connect").click();
    await until(() => $("connect-status").textContent === "Connected.", "connect");
    $("install").click();
    await until(() => $("install-status").className.includes("bad"), "the error");
    assert.match($("install-status").textContent, /no existing \/int\/\.region_data/);
    assert.equal(flipper.rebooted, null);
  }

  // Existing /int/.region_data -> logs warning and finishes install.
  {
    const { $, flipper } = await openPage({
      flipperOpts: { region: "1" },
      regionResponse: () => new Response("offline", { status: 503 }),
    });
    flipper.files.set(REGION_FILE_PATH, new Uint8Array([0x0a, 0x02, 0x4a, 0x50]));
    await until(() => $("release").value === "flpw-test", "the release list");
    $("connect").click();
    await until(() => $("connect-status").textContent === "Connected.", "connect");
    $("install").click();
    await until(
      () => /restarted into its updater/.test($("install-status").textContent),
      "the install",
      30000,
    );
    assert.match($("log").textContent, /warn: Could not refresh Sub-GHz region data/);
    assert.equal(flipper.rebooted, 2);
  }
});

test("status and stage live regions remain exposed on initial load and after clearing", async () => {
  const { window, $ } = await openPage();
  const doc = window.document;

  const statusIds = ["package-status", "connect-status", "install-status"];
  for (const id of [...statusIds, "stage"]) {
    const el = $(id);
    assert.ok(el, `#${id} exists`);
    assert.equal(
      el.closest("[hidden]"),
      null,
      `#${id} must not have a [hidden] ancestor on initial load`,
    );
  }
  for (const id of statusIds) {
    assert.equal($(id).getAttribute("role"), "status", `#${id} has stable role="status"`);
  }
  assert.equal(
    $("progress").hidden,
    true,
    "progress bar wrapper starts hidden until install starts",
  );

  // Wait for initial release status, then switch to local file source to clear #package-status.
  await until(() => $("release").value === "flpw-test", "the release list");
  assert.notEqual($("package-status").textContent, "");

  const fileRadio = doc.querySelector('input[name="source"][value="file"]');
  fileRadio.checked = true;
  fileRadio.dispatchEvent(new window.Event("change", { bubbles: true }));

  assert.equal($("package-status").textContent, "");
  assert.equal($("package-status").getAttribute("role"), "status");
  assert.equal($("package-status").closest("[hidden]"), null);
});

test("style.css collapses empty status and stage live regions without hiding them from assistive tech", () => {
  const statusEmptyRule = styleCss.match(/\.status:empty\s*\{([^}]*)\}/);
  assert.ok(statusEmptyRule, ".status:empty rule exists in style.css");
  assert.doesNotMatch(statusEmptyRule[1], /\bdisplay\s*:\s*none\b/i);
  assert.doesNotMatch(statusEmptyRule[1], /\bvisibility\s*:\s*hidden\b/i);
  assert.doesNotMatch(statusEmptyRule[1], /\bcontent-visibility\s*:\s*hidden\b/i);
  assert.match(statusEmptyRule[1], /\bheight\s*:\s*0\b/i);
  assert.match(statusEmptyRule[1], /\bmin-height\s*:\s*0\b/i);
  assert.match(statusEmptyRule[1], /\bmargin\s*:\s*0\b/i);
  assert.match(statusEmptyRule[1], /\boverflow\s*:\s*hidden\b/i);

  const stageEmptyRule = styleCss.match(/#stage:empty\s*\{([^}]*)\}/);
  assert.ok(stageEmptyRule, "#stage:empty rule exists in style.css");
  assert.doesNotMatch(stageEmptyRule[1], /\bdisplay\s*:\s*none\b/i);
  assert.doesNotMatch(stageEmptyRule[1], /\bvisibility\s*:\s*hidden\b/i);
  assert.doesNotMatch(stageEmptyRule[1], /\bcontent-visibility\s*:\s*hidden\b/i);
  assert.match(stageEmptyRule[1], /\bheight\s*:\s*0\b/i);
  assert.match(stageEmptyRule[1], /\bmin-height\s*:\s*0\b/i);
  assert.match(stageEmptyRule[1], /\bmargin\s*:\s*0\b/i);
  assert.match(stageEmptyRule[1], /\boverflow\s*:\s*hidden\b/i);

  assert.doesNotMatch(
    styleCss,
    /#releases-status\s*\{[^}]*\bmargin\b/i,
    "#releases-status margin must not override .status:empty",
  );
});

test("channel switcher defaults to Release, switches to Dev with summary/warning/changelog, and installs with SHA-256 check", async () => {
  const tgz = samplePackage();
  const releases = [
    {
      tag: "flpw-dev",
      name: "flpw-dev-a1b2c3d4",
      prerelease: true,
      channel: "dev",
      date: "2026-12-12T12:00:00Z",
      package: { name: "flipper-z-f7-update-flpw-dev-a1b2c3d4.tgz", size: tgz.length },
      hasSums: true,
    },
    {
      tag: "flpw-003-rc1",
      name: "flpw-003-rc1",
      prerelease: true,
      channel: "rc",
      date: "2026-12-10T00:00:00Z",
      package: { name: "flipper-z-f7-update-flpw-003-rc1.tgz", size: tgz.length },
      hasSums: true,
    },
    {
      tag: "flpw-002",
      name: "flpw-002",
      prerelease: false,
      channel: "release",
      date: "2026-12-07T00:00:00Z",
      package: { name: "flipper-z-f7-update-flpw-002.tgz", size: tgz.length },
      hasSums: true,
    },
  ];
  const { window, $, flipper, fetches } = await openPage({ releases });
  await until(() => $("release").value === "flpw-002", "stable release loaded");

  // First-time visitor defaults to Release channel; flpw-dev is excluded from dropdown.
  assert.equal($("channel-release").getAttribute("aria-pressed"), "true");
  assert.equal($("channel-dev").getAttribute("aria-pressed"), "false");
  assert.equal($("release-controls").hidden, false);
  assert.equal($("dev-summary").hidden, true);
  assert.equal($("dev-warning").hidden, true);
  assert.deepEqual(
    [...$("release").options].map((o) => o.value),
    ["flpw-002"],
  );

  // Show pre-releases reveals -rc1, still excluding flpw-dev.
  $("show-pre").checked = true;
  $("show-pre").dispatchEvent(new window.Event("change", { bubbles: true }));
  assert.deepEqual(
    [...$("release").options].map((o) => o.value),
    ["flpw-003-rc1", "flpw-002"],
  );

  // Switch to Dev channel.
  $("channel-dev").click();
  assert.equal($("channel-release").getAttribute("aria-pressed"), "false");
  assert.equal($("channel-dev").getAttribute("aria-pressed"), "true");
  assert.equal(window.localStorage.getItem("flipware-channel"), "dev");
  assert.equal($("release-controls").hidden, true);
  assert.equal($("dev-summary").hidden, false);
  assert.equal($("dev-warning").hidden, false);
  assert.match($("dev-build-title").textContent, /flpw-dev-a1b2c3d4/);
  assert.match($("dev-build-meta").textContent, /flipper-z-f7-update-flpw-dev-a1b2c3d4\.tgz/);
  const link = $("dev-build-meta").querySelector("a");
  assert.ok(link);
  assert.equal(
    link.getAttribute("href"),
    "https://github.com/calvingunther66/flipware/blob/dev/CHANGELOG.md#unreleased",
  );
  assert.match($("dev-warning").textContent, /Built from the latest dev commit/);

  // Connect and install the Dev build; verify SHA256SUMS + .tgz download and reboot.
  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");
  assert.equal($("install").disabled, false);
  $("install").click();
  await until(
    () => /restarted into its updater/.test($("install-status").textContent),
    "dev install",
    30000,
  );
  assert.ok(fetches.includes("/api/download/flpw-dev/flipper-z-f7-update-flpw-dev-a1b2c3d4.tgz"));
  assert.ok(fetches.includes("/api/download/flpw-dev/SHA256SUMS"));
  assert.match($("package-status").textContent, /Checksum matches the release/);
  assert.equal(flipper.rebooted, 2);
});

test("reloading /update/ restores Dev channel from localStorage without breaking local .tgz upload", async () => {
  const tgz = samplePackage();
  const releases = [
    {
      tag: "flpw-dev",
      name: "flpw-dev-deadbeef",
      prerelease: true,
      channel: "dev",
      date: "2026-12-13T12:00:00Z",
      package: { name: "flipper-z-f7-update-flpw-dev-deadbeef.tgz", size: tgz.length },
      hasSums: true,
    },
    {
      tag: "flpw-002",
      name: "flpw-002",
      prerelease: false,
      channel: "release",
      date: "2026-12-07T00:00:00Z",
      package: { name: "flipper-z-f7-update-flpw-002.tgz", size: tgz.length },
      hasSums: true,
    },
  ];
  const { window, $ } = await openPage({ releases, savedChannel: "dev" });
  await until(
    () => /flpw-dev-deadbeef/.test($("dev-build-title").textContent),
    "restored dev channel",
  );
  assert.equal($("channel-dev").getAttribute("aria-pressed"), "true");
  assert.equal($("dev-summary").hidden, false);
  assert.equal($("dev-warning").hidden, false);

  // Switch to local .tgz file source: hides #release-pick and accepts a local file cleanly.
  const fileRadio = window.document.querySelector('input[name="source"][value="file"]');
  fileRadio.checked = true;
  fileRadio.dispatchEvent(new window.Event("change", { bubbles: true }));
  assert.equal($("release-pick").hidden, true);
  assert.equal($("file-pick").hidden, false);

  const file = {
    name: "local-dev.tgz",
    arrayBuffer: async () => tgz.buffer.slice(tgz.byteOffset, tgz.byteOffset + tgz.byteLength),
  };
  Object.defineProperty($("file"), "files", { value: [file], configurable: true });
  $("file").dispatchEvent(new window.Event("change", { bubbles: true }));
  await until(
    () => /local-dev\.tgz is ready/.test($("package-status").textContent),
    "local tgz unpacked",
  );
});

test("pagehide stops screen stream, sends stopSession, and closes port without setting manual disconnect opt-out", async () => {
  const proto = await loadProto();
  const knownFlipper = new MockFlipper(proto);
  const port = fakePort(knownFlipper);
  const { window, $ } = await openPage({
    getPorts: () => [port],
  });
  await until(() => $("connect").textContent === "Disconnect", "auto-connect");
  assert.equal(knownFlipper.streaming, true, "screen stream should be running");

  window.dispatchEvent(new window.Event("pagehide"));
  await until(() => port.closed === true, "pagehide port close");
  assert.equal(knownFlipper.streaming, false, "screen stream should stop before session stop");
  assert.ok(
    knownFlipper.received.some((m) => m.content === "stopSession"),
    "pagehide should send stopSession",
  );
  assert.equal(window.sessionStorage.getItem(MANUAL_DISCONNECT_KEY), null);
});

test("manual Disconnect stores sessionStorage opt-out flag that pauses auto-reconnect on next load", async () => {
  const proto = await loadProto();
  const knownFlipper = new MockFlipper(proto);
  const port = fakePort(knownFlipper);
  const { window, $ } = await openPage({
    getPorts: () => [port],
  });
  await until(() => $("connect").textContent === "Disconnect", "auto-connect");

  $("connect").click();
  await until(() => $("connect-status").textContent === "Disconnected.", "manual disconnect");
  assert.equal(window.sessionStorage.getItem(MANUAL_DISCONNECT_KEY), "1");
});

test("/update/ connect() continues to run all 6 diagnostic RPCs via inspectDevice(session)", async () => {
  const { $, flipper } = await openPage();
  await until(() => !$("connect").disabled, "ready to connect");
  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connected");

  const rpcs = flipper.received
    .filter((m) => m.content !== "systemPingRequest")
    .map((m) => {
      if (m.content === "storageInfoRequest")
        return `storageInfoRequest(${m.storageInfoRequest.path})`;
      if (m.content === "storageListRequest")
        return `storageListRequest(${m.storageListRequest.path})`;
      return m.content;
    });

  assert.deepEqual(rpcs.slice(0, 6), [
    "systemDeviceInfoRequest",
    "systemProtobufVersionRequest",
    "storageInfoRequest(/ext)",
    "storageInfoRequest(/int)",
    "systemPowerInfoRequest",
    "storageListRequest(/ext)",
  ]);
});

test("post-reboot polling timeout shows /faq/#stuck recovery link", async () => {
  const proto = await loadProto();
  const initialFlipper = new MockFlipper(proto);

  const { $ } = await openPage({
    requestPort: () => fakePort(initialFlipper),
    getPorts: () => [],
    pollConfig: { intervalMs: 20, timeoutMs: 60 },
  });

  await until(() => $("release").value === "flpw-test", "the release list");
  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");
  $("install").click();
  await until(
    () => /Check the Flipper's screen and click Connect/.test($("install-status").textContent),
    "poll timeout",
    5000,
  );

  const link = $("install-status").querySelector("a");
  assert.ok(link, "timeout warning includes a recovery link");
  assert.equal(link.getAttribute("href"), "/faq/#stuck");
  assert.equal(link.textContent, "Recovery FAQ");
});

test("install failure and cleanup failure show LEFT + BACK DFU hint and /faq/#stuck link", async () => {
  const { $, flipper } = await openPage({ flipperOpts: { updateResult: 2 } });
  await until(() => $("release").value === "flpw-test", "the release list");
  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");
  $("install").click();
  await until(() => $("install-status").className.includes("bad"), "install error", 20000);

  assert.match($("install-status").textContent, /LEFT \+ BACK/);
  const installLink = $("install-status").querySelector("a");
  assert.equal(installLink?.getAttribute("href"), "/faq/#stuck");

  // Make storageDeleteRequest fail so cleanStaleUpdate hits its error handler.
  const origHandle = flipper._handle.bind(flipper);
  flipper._handle = (m) => {
    if (m.content === "storageDeleteRequest") {
      flipper._reply(m.commandId, undefined, { status: 6 /* ERROR_STORAGE_INTERNAL */ });
      return;
    }
    return origHandle(m);
  };

  const cleanBtn = [...$("install-status").querySelectorAll("button")].find(
    (b) => b.textContent === "Clean stale update",
  );
  assert.ok(cleanBtn);
  cleanBtn.click();
  await until(
    () => /Couldn't remove SD\/update\//.test($("install-status").textContent),
    "cleanup error",
    10000,
  );
  assert.match($("install-status").textContent, /LEFT \+ BACK/);
  const cleanupLink = $("install-status").querySelector("a");
  assert.equal(cleanupLink?.getAttribute("href"), "/faq/#stuck");
});

test("/update/ announces #version-status and #screen-overlay via shared polite announcer without double-speaking", async () => {
  const { window, $ } = await openPage({
    query: "?tag=flpw-002",
    releases: makeReleases(),
    flipperOpts: { firmware_origin_fork: "Flipware", firmware_version: "flpw-001" },
  });
  await until(() => $("release").value === "flpw-002", "release loaded");

  assert.equal($("version-status").getAttribute("aria-live"), null);
  assert.equal($("version-status").getAttribute("role"), null);
  assert.equal($("screen-overlay").getAttribute("aria-live"), null);
  assert.equal($("screen-overlay").getAttribute("role"), null);

  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connected");

  const polite = $("a11y-announce-polite");
  assert.ok(polite, "shared polite announcer mounted");
  await until(
    () => /Update available: flpw-001 → flpw-002/.test(polite.textContent),
    "initial version status announced",
  );

  // Changing selected release updates #version-status and announces the new status
  $("release").value = "flpw-001";
  $("release").dispatchEvent(new window.Event("change"));
  await until(() => /Up to date \(flpw-001\)/.test(polite.textContent), "announcement");
  assert.match(polite.textContent, /Up to date \(flpw-001\)/);
});

test("/update/ live modal closes native dialog before focus(), falls back to #connect on disconnect, and allows inline keys with non-modal #consent", async () => {
  const { window, $, flipper, getPort, canvasOps } = await openPage();
  await until(() => $("release").value === "flpw-test", "the release list");

  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");
  await until(() => canvasOps.putImageData.length >= 1, "initial frame");

  // Non-modal #consent (opened via show()) must not block inline keyboard capture on #screen-wrap.
  const consent = $("consent");
  if (consent) {
    consent.setAttribute("open", "");
    consent.hidden = false;
  }
  const screenWrap = $("screen-wrap");
  screenWrap.focus();
  screenWrap.dispatchEvent(
    new window.KeyboardEvent("keydown", { key: "ArrowRight", bubbles: true, cancelable: true }),
  );
  screenWrap.dispatchEvent(new window.KeyboardEvent("keyup", { key: "ArrowRight", bubbles: true }));
  await until(
    () => flipper.inputEvents.length >= 3,
    "inline keyboard input while non-modal #consent is open",
  );

  // Open modal and verify closeNativeDialog() runs before opener.focus().
  const expandBtn = $("expand-screen");
  expandBtn.click();
  const dialog = $("live-screen-dialog");
  assert.equal(dialog.hasAttribute("open"), true);

  const order = [];
  dialog.open = true;
  dialog.close = () => {
    order.push("close");
    dialog.open = false;
    dialog.removeAttribute("open");
    dialog.dispatchEvent(new window.Event("close"));
  };
  const origFocus = expandBtn.focus.bind(expandBtn);
  expandBtn.focus = () => {
    order.push("focus");
    origFocus();
  };
  dialog.querySelector(".live-modal-close").click();
  assert.deepEqual(order, ["close", "focus"], "dialog.close() must run before opener.focus()");
  assert.equal(window.document.activeElement, expandBtn);

  // Reopen modal, then unplug Flipper -> dialog closes and focus moves to #connect fallback.
  dialog.showModal = () => {
    dialog.open = true;
    dialog.setAttribute("open", "");
  };
  expandBtn.click();
  assert.equal(dialog.hasAttribute("open"), true);
  getPort().disconnect();
  await until(
    () => !dialog.hasAttribute("open") && $("device").hidden === true,
    "modal closed on disconnect",
  );
  assert.equal(
    window.document.activeElement,
    $("connect"),
    "disconnect while modal open moves focus to #connect",
  );
});

test("/update/ preserves keyboard focus across Retry, Connect/Disconnect, Re-check SD, Stop waiting, and Clean stale update", async () => {
  // 1. Package release fetch failure -> Retry stays on recreated Retry on error, then moves to #release on success
  {
    const { window, $ } = await openPage({ failReleases: false });
    const doc0 = window.document;
    assert.equal($("connect").dataset.focusKey, "update:connect");
    assert.equal($("install").dataset.focusKey, "update:install");
    assert.equal($("stop-wait").dataset.focusKey, "update:stop-wait");
    assert.equal($("recheck-sd").dataset.focusKey, "update:recheck-sd");
    assert.equal(
      doc0.activeElement,
      doc0.body,
      "initial loadReleases does not steal focus from body",
    );
  }

  {
    const { window, $ } = await openPage({ failReleases: true });
    const doc = window.document;
    await until(
      () => $("package-status").className.includes("bad"),
      "initial release fetch failed",
    );
    assert.equal(doc.activeElement, doc.body, "initial failure does not steal focus");

    const retry1 = $("package-status").querySelector("button");
    assert.ok(retry1);
    assert.equal(retry1.dataset.focusKey, "status:package-status:retry");

    // Repeated failure keeps focus on the recreated Retry button
    retry1.focus();
    retry1.click();
    await until(() => {
      const btn = $("package-status").querySelector("button");
      return btn && btn !== retry1;
    }, "retry recreated on second failure");
    const retry2 = $("package-status").querySelector("button");
    assert.equal(
      doc.activeElement,
      retry2,
      "focus returns to recreated Retry button on repeated failure",
    );

    // Subsequent success moves focus to #release
    const origFetch = globalThis.fetch;
    globalThis.fetch = async (url, init) => {
      if (String(url).includes("/api/releases")) {
        return new Response(
          JSON.stringify({
            releases: [
              {
                tag: "flpw-test",
                name: "flpw-test",
                channel: "release",
                prerelease: false,
                date: "2026-01-01T00:00:00Z",
                package: { name: "flipper-z-f7-update-flpw-test.tgz", size: 1234 },
              },
            ],
          }),
          { status: 200, headers: { "content-type": "application/json" } },
        );
      }
      return origFetch(url, init);
    };
    retry2.focus();
    retry2.click();
    await until(() => $("release").value === "flpw-test", "releases loaded after retry");
    assert.equal(doc.activeElement, $("release"), "focus moves to #release after Retry succeeds");
  }

  // 2. Connect failure Retry, Connect success, Re-check SD, Disconnect, and unrelated focus preservation
  {
    const proto = await loadProto();
    let failCount = 2;
    const { window, $ } = await openPage({
      requestPort: () => {
        if (failCount > 0) {
          failCount--;
          return {
            getInfo: () => USB_FILTER,
            open: async () => {
              throw new Error("port busy");
            },
            close: async () => {},
          };
        }
        return fakePort(new MockFlipper(proto));
      },
    });
    const doc = window.document;
    await until(() => $("release").value === "flpw-test", "releases loaded");

    // Connect fails while focused on #connect -> stays on #connect
    $("connect").focus();
    $("connect").click();
    await until(() => $("connect-status").className.includes("bad"), "connect failed");
    assert.equal(doc.activeElement, $("connect"), "focus returns to #connect after connect error");

    // Retry fails again while focused on Retry -> returns to recreated Retry button
    const retry1 = $("connect-status").querySelector("button");
    assert.ok(retry1);
    assert.equal(retry1.dataset.focusKey, "status:connect-status:retry");
    retry1.focus();
    retry1.click();
    await until(() => {
      const btn = $("connect-status").querySelector("button");
      return btn && btn !== retry1;
    }, "connect Retry recreated");
    const retry2 = $("connect-status").querySelector("button");
    assert.equal(doc.activeElement, retry2, "focus returns to recreated connect Retry on error");

    // Retry succeeds -> moves focus to #connect (now "Disconnect")
    retry2.focus();
    retry2.click();
    await until(() => $("connect-status").textContent === "Connected.", "connected via Retry");
    assert.equal(
      doc.activeElement,
      $("connect"),
      "focus moves to #connect after connect Retry succeeds",
    );

    // Re-check SD restores focus to #recheck-sd
    $("recheck-sd").focus();
    $("recheck-sd").click();
    await until(
      () => !$("recheck-sd").disabled && $("recheck-sd").getAttribute("aria-busy") !== "true",
      "recheck-sd finished",
    );
    assert.equal(doc.activeElement, $("recheck-sd"), "focus returns to #recheck-sd after SD check");

    // Manual disconnect restores focus to #connect
    $("connect").focus();
    $("connect").click();
    await until(() => $("connect-status").textContent === "Disconnected.", "disconnected");
    assert.equal(doc.activeElement, $("connect"), "focus returns to #connect after disconnect");

    // Clicking connect while focus is outside #step-connect does not steal focus
    $("release").focus();
    $("connect").click();
    await until(
      () => $("connect-status").textContent === "Connected.",
      "reconnected with external focus",
    );
    assert.equal(
      doc.activeElement,
      $("release"),
      "does not steal focus when focus started outside #step-connect",
    );
  }

  // 3. Install failure -> Retry and Clean stale update focus restoration
  {
    const { window, $, flipper } = await openPage({ flipperOpts: { updateResult: 2 } });
    const doc = window.document;
    await until(() => $("release").value === "flpw-test", "releases loaded");
    $("connect").click();
    await until(() => $("connect-status").textContent === "Connected.", "connected");

    $("install").focus();
    $("install").click();
    await until(() => $("install-status").className.includes("bad"), "install failed");
    assert.equal(doc.activeElement, $("install"), "focus returns to #install after install error");

    const retry1 = $("install-status").querySelector(
      '[data-focus-key="status:install-status:retry"]',
    );
    const clean1 = $("install-status").querySelector(
      '[data-focus-key="status:install-status:clean-stale-update"]',
    );
    assert.ok(retry1, "install status Retry has deterministic data-focus-key");
    assert.ok(clean1, "install status Clean stale update has deterministic data-focus-key");

    // Retry failure returns focus to recreated Retry button
    retry1.focus();
    retry1.click();
    await until(() => {
      const btn = $("install-status").querySelector(
        '[data-focus-key="status:install-status:retry"]',
      );
      return btn && btn !== retry1;
    }, "install Retry recreated");
    assert.equal(
      doc.activeElement,
      $("install-status").querySelector('[data-focus-key="status:install-status:retry"]'),
      "focus returns to recreated install Retry button",
    );

    // Clean stale update failure returns focus to recreated Clean stale update button
    const origHandle = flipper._handle.bind(flipper);
    let failDelete = true;
    flipper._handle = (m) => {
      if (failDelete && m.content === "storageDeleteRequest") {
        flipper._reply(m.commandId, undefined, { status: 6 });
        return;
      }
      return origHandle(m);
    };
    const clean2 = $("install-status").querySelector(
      '[data-focus-key="status:install-status:clean-stale-update"]',
    );
    clean2.focus();
    clean2.click();
    await until(() => {
      const btn = $("install-status").querySelector(
        '[data-focus-key="status:install-status:clean-stale-update"]',
      );
      return btn && btn !== clean2;
    }, "Clean stale update recreated on error");
    const clean3 = $("install-status").querySelector(
      '[data-focus-key="status:install-status:clean-stale-update"]',
    );
    assert.equal(
      doc.activeElement,
      clean3,
      "focus returns to recreated Clean stale update button on error",
    );

    // Clean stale update success moves focus to #install
    failDelete = false;
    clean3.focus();
    clean3.click();
    await until(
      () => /Removed stale update folder/.test($("install-status").textContent),
      "stale folder removed",
    );
    assert.equal(
      doc.activeElement,
      $("install"),
      "focus moves to #install after Clean stale update succeeds",
    );
  }

  // 4. Stop waiting transfers focus from #stop-wait to #connect before hiding #stop-wait
  {
    const { window, $ } = await openPage({
      getPorts: async () => [],
      pollConfig: { intervalMs: 20, timeoutMs: 5000 },
    });
    const doc = window.document;
    await until(() => $("release").value === "flpw-test", "releases loaded");
    $("connect").click();
    await until(() => $("connect-status").textContent === "Connected.", "connected");

    $("install").focus();
    $("install").click();
    await until(() => !$("stop-wait").hidden, "post-reboot polling started");
    assert.equal(
      doc.activeElement,
      $("stop-wait"),
      "focus moves to #stop-wait during post-reboot polling",
    );

    $("stop-wait").focus();
    $("stop-wait").click();
    assert.equal($("stop-wait").hidden, true);
    assert.equal(
      doc.activeElement,
      $("connect"),
      "cancelPolling transfers focus from #stop-wait to #connect",
    );
  }
});

test("coalesces download status and install progress per animation frame, deduplicates unchanged percentages, and cancels pending frames on unpack, error, and disconnect", async () => {
  const prevRaf = globalThis.requestAnimationFrame;
  const prevCaf = globalThis.cancelAnimationFrame;

  // Part 1: Immediate fallback deduplication (requestAnimationFrame undefined)
  // Streaming a package in small chunks that map to repeated integer percentages skips duplicate setStatus writes.
  delete globalThis.requestAnimationFrame;
  delete globalThis.cancelAnimationFrame;
  try {
    const tgz = samplePackage();
    // Choose a small chunk size (~4 bytes) so >150 chunks map to <=101 distinct integer percentages.
    const chunkSize = Math.max(1, Math.floor(tgz.length / 220));
    let rawChunks = 0;
    const { $ } = await openPage({
      customTgz: tgz,
      downloadChunkSize: chunkSize,
      onDownloadChunk: () => {
        rawChunks++;
      },
      pollConfig: { intervalMs: 20, timeoutMs: 5000 },
    });
    await until(() => $("release").value === "flpw-test", "releases loaded");

    let downloadStatusWrites = 0;
    const pkgStatus = $("package-status");
    const origAppend = pkgStatus.append.bind(pkgStatus);
    pkgStatus.append = (...nodes) => {
      const text = nodes.map((n) => (typeof n === "string" ? n : n?.textContent || "")).join("");
      if (text.startsWith("Downloading ")) downloadStatusWrites++;
      return origAppend(...nodes);
    };

    $("connect").click();
    await until(() => $("connect-status").textContent === "Connected.", "connected");
    $("install").click();
    await until(() => !$("stop-wait").hidden, "install finished");

    assert.ok(rawChunks >= 150, `expected >= 150 raw download chunks, got ${rawChunks}`);
    assert.ok(
      downloadStatusWrites <= 101 && downloadStatusWrites < rawChunks,
      `expected deduplicated download status writes (<=101 and < ${rawChunks}), got ${downloadStatusWrites}`,
    );
    assert.match($("package-status").textContent, /flpw-test downloaded\./);
    assert.equal($("bar").style.width, "100%");
    $("stop-wait").click();
  } finally {
    if (prevRaf !== undefined) globalThis.requestAnimationFrame = prevRaf;
    else delete globalThis.requestAnimationFrame;
    if (prevCaf !== undefined) globalThis.cancelAnimationFrame = prevCaf;
    else delete globalThis.cancelAnimationFrame;
  }

  // Part 2: rAF frame coalescing + cancellation on unpack, error, and disconnect
  const frames = new Map();
  let nextHandle = 1;
  let rafCancels = 0;
  globalThis.requestAnimationFrame = (cb) => {
    const h = nextHandle++;
    frames.set(h, cb);
    return h;
  };
  globalThis.cancelAnimationFrame = (h) => {
    if (frames.delete(h)) rafCancels++;
  };
  const flushOneFrame = () => {
    const entries = [...frames.entries()];
    frames.clear();
    for (const [, cb] of entries) cb();
    return entries.length;
  };

  try {
    // Create a package with a 64 KB firmware file so installPackage emits multiple 8 KB writeFile progress callbacks.
    const { createTgz } = await import("../public/js/flipper/tar.js");
    const bigFw = new Uint8Array(64 * 1024);
    bigFw.fill(0x42);
    const manifest =
      [
        "Filetype: Flipper firmware upgrade configuration",
        "Version: 2",
        "Info: flpw-test",
        "Target: 7",
        "Loader: loader.bin",
        "Loader CRC: 00000000",
        "Firmware: firmware.dfu",
      ].join("\n") + "\n";
    const bigTgz = await createTgz([
      { name: "f7-update-flpw-test", type: "dir" },
      {
        name: "f7-update-flpw-test/update.fuf",
        type: "file",
        data: new TextEncoder().encode(manifest),
      },
      { name: "f7-update-flpw-test/loader.bin", type: "file", data: new Uint8Array(128) },
      { name: "f7-update-flpw-test/firmware.dfu", type: "file", data: bigFw },
    ]);

    const chunkSize = Math.max(1, Math.floor(bigTgz.length / 80));
    let dlChunks = 0;
    let flushedDownloadFrame = false;

    const { $, flipper } = await openPage({
      customTgz: bigTgz,
      downloadChunkSize: chunkSize,
      onDownloadChunk: (idx) => {
        dlChunks++;
        if (idx === 40 && !flushedDownloadFrame) {
          flushedDownloadFrame = true;
          flushOneFrame();
        }
      },
      pollConfig: { intervalMs: 20, timeoutMs: 5000 },
    });
    await until(() => $("release").value === "flpw-test", "releases loaded");

    let downloadStatusWrites = 0;
    const pkgStatus = $("package-status");
    const origAppend = pkgStatus.append.bind(pkgStatus);
    pkgStatus.append = (...nodes) => {
      const text = nodes.map((n) => (typeof n === "string" ? n : n?.textContent || "")).join("");
      if (text.startsWith("Downloading ")) downloadStatusWrites++;
      return origAppend(...nodes);
    };

    let progressBarWrites = 0;
    const progressBar = $("progress-bar");
    const origSetAttr = progressBar.setAttribute.bind(progressBar);
    progressBar.setAttribute = (name, value) => {
      if (name === "aria-valuenow") progressBarWrites++;
      return origSetAttr(name, value);
    };

    // Flush one frame during installPackage writes
    const origHandle = flipper._handle.bind(flipper);
    let writeMsgCount = 0;
    let flushedInstallFrame = false;
    flipper._handle = (m) => {
      if (m.content === "storageWriteRequest") {
        writeMsgCount++;
        if (writeMsgCount === 32 && !flushedInstallFrame) {
          flushedInstallFrame = true;
          flushOneFrame();
        }
      }
      return origHandle(m);
    };

    $("connect").click();
    await until(() => $("connect-status").textContent === "Connected.", "connected");

    const cancelsBeforeInstall = rafCancels;
    $("install").click();
    await until(() => !$("stop-wait").hidden, "install finished");

    assert.ok(dlChunks >= 60, `expected >= 60 download chunks, got ${dlChunks}`);
    assert.equal(
      downloadStatusWrites,
      1,
      "80 download chunks with 1 frame tick should produce exactly 1 package-status write",
    );
    assert.match(
      $("package-status").textContent,
      /flpw-test downloaded\./,
      "cancelled download frame did not overwrite final package-status",
    );
    assert.ok(writeMsgCount >= 64, `expected >= 64 writeFile chunks, got ${writeMsgCount}`);
    // 1 mid-install frame flush + 1 immediate 100% completion flush = 2 writes
    assert.ok(
      progressBarWrites <= 2,
      `expected <= 2 coalesced install progress writes, got ${progressBarWrites}`,
    );
    assert.equal($("bar").style.width, "100%");
    assert.equal($("progress-bar").getAttribute("aria-valuenow"), "100");
    assert.equal(frames.size, 0, "no pending animation frame left after install completes");
    assert.ok(
      rafCancels > cancelsBeforeInstall,
      "pending download/install frames were cancelled cleanly",
    );
    $("stop-wait").click();

    // Part 2b: Checksum fetch error mid-download cancels pending download frame cleanly
    const { $: $sumErr } = await openPage({
      customTgz: bigTgz,
      downloadChunkSize: chunkSize,
      failSums: true,
      pollConfig: { intervalMs: 20, timeoutMs: 5000 },
    });
    await until(() => $sumErr("release").value === "flpw-test", "sumErr releases loaded");
    $sumErr("connect").click();
    await until(() => $sumErr("connect-status").textContent === "Connected.", "sumErr connected");
    $sumErr("install").click();
    await until(() => $sumErr("install-status").classList.contains("bad"), "checksum error shown");
    assert.equal(frames.size, 0, "no pending download animation frame left after checksum error");

    // Part 3: Install error cancels pending install frame
    const { $: $err, flipper: errFlipper } = await openPage({
      customTgz: bigTgz,
      pollConfig: { intervalMs: 20, timeoutMs: 5000 },
    });
    await until(() => $err("release").value === "flpw-test", "err releases loaded");
    const origErrHandle = errFlipper._handle.bind(errFlipper);
    let errWrites = 0;
    errFlipper._handle = (m) => {
      if (m.content === "storageWriteRequest") {
        errWrites++;
        if (errWrites === 20) {
          errFlipper._reply(m.commandId, undefined, { status: 6 }); // ERROR_STORAGE_INTERNAL
          return;
        }
      }
      return origErrHandle(m);
    };
    $err("connect").click();
    await until(() => $err("connect-status").textContent === "Connected.", "err connected");
    const cancelsBeforeErr = rafCancels;
    $err("install").click();
    await until(() => $err("install-status").classList.contains("bad"), "install error shown");
    assert.equal(frames.size, 0, "no pending animation frame left after install error");
    assert.ok(rafCancels > cancelsBeforeErr, "install catch block cancelled pending frame");

    // Part 4: Unexpected disconnect mid-install cancels pending install frame
    const {
      $: $disc,
      flipper: discFlipper,
      getPort: getDiscPort,
    } = await openPage({
      customTgz: bigTgz,
      pollConfig: { intervalMs: 20, timeoutMs: 5000 },
    });
    await until(() => $disc("release").value === "flpw-test", "disc releases loaded");
    const origDiscHandle = discFlipper._handle.bind(discFlipper);
    let discWrites = 0;
    let heldForDisconnect = false;
    discFlipper._handle = (m) => {
      if (m.content === "storageWriteRequest") {
        discWrites++;
        if (discWrites >= 20) {
          heldForDisconnect = true;
          return; // hang until disconnect (ignore remaining chunks including final !hasNext)
        }
      }
      return origDiscHandle(m);
    };
    $disc("connect").click();
    await until(() => $disc("connect-status").textContent === "Connected.", "disc connected");
    const cancelsBeforeDisc = rafCancels;
    $disc("install").click();
    await until(() => heldForDisconnect && frames.size === 1, "install active with pending frame");
    getDiscPort().disconnect();
    await until(() => $disc("install-status").classList.contains("bad"), "disconnect error shown");
    assert.equal(frames.size, 0, "no pending animation frame left after disconnect");
    assert.ok(rafCancels > cancelsBeforeDisc, "disconnect cancelled pending install frame");
  } finally {
    if (prevRaf !== undefined) globalThis.requestAnimationFrame = prevRaf;
    else delete globalThis.requestAnimationFrame;
    if (prevCaf !== undefined) globalThis.cancelAnimationFrame = prevCaf;
    else delete globalThis.cancelAnimationFrame;
  }
});

test("post-flash next-steps card shows after reconnect with all four links, persists on disconnect, and hides on new install", async () => {
  const proto = await loadProto();
  const initialFlipper = new MockFlipper(proto, {
    firmwareOrigin: "Momentum",
    firmwareVersion: "mntm-012",
  });
  const updatedFlipper = new MockFlipper(proto, {
    firmwareOrigin: "Flipware",
    firmwareVersion: "flpw-test",
  });
  const secondFlipper = new MockFlipper(proto, {
    firmwareOrigin: "Flipware",
    firmwareVersion: "flpw-test",
  });
  const origSecondHandle = secondFlipper._handle.bind(secondFlipper);
  secondFlipper._handle = (m) => {
    if (m.content === "storageWriteRequest") {
      secondFlipper._reply(m.commandId, undefined, { status: 6 }); // ERROR_STORAGE_INTERNAL
      return;
    }
    return origSecondHandle(m);
  };
  let connectCount = 0;
  let pollAttempts = 0;

  const { $ } = await openPage({
    requestPort: () => fakePort(connectCount++ === 0 ? initialFlipper : secondFlipper),
    getPorts: () => {
      if (initialFlipper.rebooted === null) return [];
      pollAttempts++;
      if (pollAttempts < 2) return [];
      return [fakePort(updatedFlipper)];
    },
    pollConfig: { intervalMs: 20, timeoutMs: 5000 },
  });

  const card = $("post-flash-next-steps");
  assert.ok(card, "#post-flash-next-steps exists");
  assert.equal(card.hidden, true, "card starts hidden");

  await until(() => $("release").value === "flpw-test", "the release list");
  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");
  assert.equal(card.hidden, true, "card stays hidden before install");

  $("install").click();
  await until(
    () => /Reconnected\./.test($("install-status").textContent),
    "post-reboot reconnection",
    15000,
  );
  assert.equal(card.hidden, false, "card becomes visible after post-reboot reconnection");

  const hrefs = [...card.querySelectorAll("a")].map((a) => a.getAttribute("href"));
  assert.deepEqual(hrefs, ["/apps/", "/asset-packs/", "/vgm/", "/releases/"]);

  // Manual disconnect keeps the handoff card visible so users can still click the links.
  $("connect").click();
  await until(() => $("connect-status").textContent === "Disconnected.", "manual disconnect");
  assert.equal(card.hidden, false, "card remains visible after manual disconnect");

  // Reconnecting and starting a new install hides the card immediately and keeps it hidden on failure.
  $("connect").click();
  await until(
    () => $("connect-status").textContent === "Connected.",
    "reconnect for second install",
  );
  assert.equal(card.hidden, false, "card still visible before second install starts");

  $("install").click();
  await until(() => $("install-status").classList.contains("bad"), "second install failure");
  assert.equal(
    card.hidden,
    true,
    "card hides when a new install starts and stays hidden on failure",
  );
});

test("post-flash next-steps card stays hidden on polling timeout, Stop waiting, and install failure", async () => {
  const proto = await loadProto();

  // 1. Polling timeout keeps card hidden
  const timeoutFlipper = new MockFlipper(proto);
  const { $: $to } = await openPage({
    requestPort: () => fakePort(timeoutFlipper),
    getPorts: () => [],
    pollConfig: { intervalMs: 20, timeoutMs: 60 },
  });
  await until(() => $to("release").value === "flpw-test", "timeout release list");
  $to("connect").click();
  await until(() => $to("connect-status").textContent === "Connected.", "timeout connect");
  $to("install").click();
  await until(
    () => /Check the Flipper's screen and click Connect/.test($to("install-status").textContent),
    "poll timeout",
    5000,
  );
  assert.equal($to("post-flash-next-steps").hidden, true, "card stays hidden on timeout");

  // 2. Stop waiting (cancelPolling) keeps card hidden
  const cancelFlipper = new MockFlipper(proto);
  const { $: $can } = await openPage({
    requestPort: () => fakePort(cancelFlipper),
    getPorts: () => [],
    pollConfig: { intervalMs: 25, timeoutMs: 5000 },
  });
  await until(() => $can("release").value === "flpw-test", "cancel release list");
  $can("connect").click();
  await until(() => $can("connect-status").textContent === "Connected.", "cancel connect");
  $can("install").click();
  await until(() => $can("stop-wait").hidden === false, "cancel waiting state");
  $can("stop-wait").click();
  assert.equal($can("post-flash-next-steps").hidden, true, "card stays hidden on Stop waiting");

  // 3. Install failure keeps card hidden
  const { $: $err, flipper: errFlipper } = await openPage({
    pollConfig: { intervalMs: 20, timeoutMs: 5000 },
  });
  const origErrHandle = errFlipper._handle.bind(errFlipper);
  errFlipper._handle = (m) => {
    if (m.content === "storageWriteRequest") {
      errFlipper._reply(m.commandId, undefined, { status: 6 }); // ERROR_STORAGE_INTERNAL
      return;
    }
    return origErrHandle(m);
  };
  await until(() => $err("release").value === "flpw-test", "err release list");
  $err("connect").click();
  await until(() => $err("connect-status").textContent === "Connected.", "err connect");
  $err("install").click();
  await until(() => $err("install-status").classList.contains("bad"), "err install failure");
  assert.equal($err("post-flash-next-steps").hidden, true, "card stays hidden on install failure");
});

test("pre-flash backup checkbox: defaults checked on Dev with opt-out, downloads valid .tgz before install, and aborts on failure", async () => {
  const tgz = samplePackage();
  const releases = [
    {
      tag: "flpw-dev",
      name: "flpw-dev-1234abcd",
      prerelease: true,
      channel: "dev",
      date: "2026-12-15T00:00:00Z",
      package: { name: "flipper-z-f7-update-flpw-dev-1234abcd.tgz", size: tgz.length },
      hasSums: true,
    },
    {
      tag: "flpw-002",
      name: "flpw-002",
      prerelease: false,
      channel: "release",
      date: "2026-12-07T00:00:00Z",
      package: { name: "flipper-z-f7-update-flpw-002.tgz", size: tgz.length },
      hasSums: true,
    },
  ];
  const { window, $, flipper } = await openPage({ releases });
  await until(() => $("release").value === "flpw-002", "releases loaded");

  // Unchecked on Release, auto-checked on Dev, user can opt out.
  assert.equal($("backup-before-install").checked, false);
  $("channel-dev").click();
  assert.equal($("backup-before-install").checked, true);
  $("backup-before-install").checked = false;
  $("backup-before-install").dispatchEvent(new window.Event("change", { bubbles: true }));
  $("channel-release").click();
  $("channel-dev").click();
  assert.equal(
    $("backup-before-install").checked,
    false,
    "user opt-out persists across channel switches",
  );

  // Re-check and run install: downloads valid .tgz before installPackage runs.
  flipper.files.set("/int/.bt.settings", new TextEncoder().encode("pairings-data"));
  $("backup-before-install").checked = true;
  $("backup-before-install").dispatchEvent(new window.Event("change", { bubbles: true }));

  const downloads = [];
  const origCreate = URL.createObjectURL;
  const origRevoke = URL.revokeObjectURL;
  const origAnchorClick = window.HTMLAnchorElement.prototype.click;
  let lastBlob = null;
  URL.createObjectURL = (b) => {
    lastBlob = b;
    return "blob:preflash-backup";
  };
  URL.revokeObjectURL = () => {};
  window.HTMLAnchorElement.prototype.click = function () {
    downloads.push({ filename: this.download, blob: lastBlob });
  };
  try {
    $("connect").click();
    await until(() => $("connect-status").textContent === "Connected.", "connected");
    $("install").click();
    await until(
      () => /restarted into its updater/.test($("install-status").textContent),
      "install finished",
      30000,
    );

    assert.equal(downloads.length, 1);
    assert.match(downloads[0].filename, /^Testy-int-backup-\d{4}-\d{2}-\d{2}\.tgz$/);
    const gzBytes = new Uint8Array(await downloads[0].blob.arrayBuffer());
    const entries = untar(await gunzip(gzBytes));
    assert.ok(
      entries.some(
        (e) => e.name === ".bt.settings" && new TextDecoder().decode(e.data) === "pairings-data",
      ),
    );
    assert.equal(flipper.files.has(INT_BACKUP_TEMP), false, "temp backup cleaned up");

    const backupIdx = flipper.received.findIndex((m) => m.content === "storageBackupCreateRequest");
    const updateIdx = flipper.received.findIndex((m) => m.content === "systemUpdateRequest");
    assert.ok(
      backupIdx >= 0 && updateIdx > backupIdx,
      "backupCreate ran before systemUpdateRequest",
    );
    assert.equal(flipper.rebooted, 2);
  } finally {
    URL.createObjectURL = origCreate;
    URL.revokeObjectURL = origRevoke;
    window.HTMLAnchorElement.prototype.click = origAnchorClick;
  }

  // Backup failure aborts install before installPackage and resumes live screen.
  const { $: $fail, flipper: failFlipper } = await openPage({
    flipperOpts: { backupCreateError: "ERROR_STORAGE_INTERNAL" },
  });
  await until(() => $fail("release").value === "flpw-test", "fail releases loaded");
  $fail("backup-before-install").checked = true;
  $fail("connect").click();
  await until(() => $fail("connect-status").textContent === "Connected.", "fail connected");
  await until(() => failFlipper.streaming === true, "live screen streaming");

  $fail("install").click();
  await until(() => $fail("install-status").classList.contains("bad"), "backup error reported");
  assert.match($fail("install-status").textContent, /Pre-flash internal storage backup failed/i);
  assert.equal(failFlipper.updateRequested, null, "installPackage did not run");
  assert.equal(failFlipper.rebooted, null, "device did not reboot");
  await until(() => failFlipper.streaming === true, "live screen resumed after backup failure");
});

test("Device Maintenance drawer: gates controls by connection/SD state, backs up and restores /int, and cleans temp files", async () => {
  // Without SD card: Backup /int, Restore /int, and pre-flash backup are disabled; reboot/reset stay enabled.
  const { $: $noSd } = await openPage({ flipperOpts: { sd: false } });
  await until(() => $noSd("release").value === "flpw-test", "no-sd releases loaded");
  $noSd("connect").click();
  await until(() => $noSd("connect-status").textContent === "Connected.", "no-sd connected");
  assert.equal($noSd("maint-backup").disabled, true);
  assert.equal($noSd("maint-restore").disabled, true);
  assert.equal($noSd("backup-before-install").disabled, true);
  assert.equal($noSd("maint-sd-note").hidden, false);
  assert.equal($noSd("maint-reboot-os").disabled, false);
  assert.equal($noSd("maint-reboot-dfu").disabled, false);
  assert.equal($noSd("maint-factory-reset").disabled, false);

  // With SD card: all 5 enabled when connected, disabled when disconnected.
  const { window, $, flipper } = await openPage();
  await until(() => $("release").value === "flpw-test", "releases loaded");
  assert.equal($("maint-backup").disabled, true);
  assert.equal($("maint-reboot-os").disabled, true);

  flipper.files.set("/int/.bt.settings", new TextEncoder().encode("original-bt"));
  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connected");
  await until(() => flipper.streaming === true, "streaming started");

  $("maintenance-drawer").open = true;
  assert.equal($("maint-backup").disabled, false);
  assert.equal($("maint-restore").disabled, false);
  assert.equal($("maint-reboot-os").disabled, false);
  assert.equal($("maint-reboot-dfu").disabled, false);
  assert.equal($("maint-factory-reset").disabled, false);
  assert.equal($("maint-sd-note").hidden, true);

  // Backup /int from drawer
  const downloads = [];
  const origCreate = URL.createObjectURL;
  const origRevoke = URL.revokeObjectURL;
  const origAnchorClick = window.HTMLAnchorElement.prototype.click;
  let lastBlob = null;
  URL.createObjectURL = (b) => {
    lastBlob = b;
    return "blob:maint-backup";
  };
  URL.revokeObjectURL = () => {};
  window.HTMLAnchorElement.prototype.click = function () {
    downloads.push({ filename: this.download, blob: lastBlob });
  };
  try {
    $("maint-backup").click();
    await until(() => $("maint-status").classList.contains("ok"), "maint backup complete");
    assert.equal(downloads.length, 1);
    assert.match(downloads[0].filename, /^Testy-int-backup-\d{4}-\d{2}-\d{2}\.tgz$/);
    assert.equal(flipper.files.has(INT_BACKUP_TEMP), false, "maint backup temp cleaned");
    await until(() => flipper.streaming === true, "live screen resumed after backup");
  } finally {
    URL.createObjectURL = origCreate;
    URL.revokeObjectURL = origRevoke;
    window.HTMLAnchorElement.prototype.click = origAnchorClick;
  }

  // Restore /int: rejects unsafe archive before writing bytes
  await until(
    () => !$("maint-restore").disabled && $("maint-restore").getAttribute("aria-busy") !== "true",
    "controls re-enabled after backup",
  );
  $("maint-restore").focus();
  $("maint-restore").click();
  assert.equal($("maint-restore-dialog").hasAttribute("open"), true);

  const badTar = tar([{ name: "../escape.txt", type: "file", data: new Uint8Array([1, 2]) }]);
  const badFile = {
    name: "bad.tar",
    async arrayBuffer() {
      return badTar.buffer.slice(badTar.byteOffset, badTar.byteOffset + badTar.byteLength);
    },
  };
  Object.defineProperty($("maint-restore-input"), "files", {
    value: [badFile],
    configurable: true,
  });
  $("maint-restore-input").dispatchEvent(new window.Event("change", { bubbles: true }));
  await until(
    () => /unsafe path/i.test($("maint-restore-error").textContent),
    "unsafe archive rejected",
  );
  assert.equal($("maint-restore-start").disabled, true);
  assert.equal($("maint-restore-input").getAttribute("aria-invalid"), "true");

  // Valid .tgz archive -> cancel confirmation sends no restore RPC
  const restoreTgz = await gzip(
    tar([{ name: ".bt.settings", type: "file", data: new TextEncoder().encode("restored-bt") }]),
  );
  const goodFile = {
    name: "good-backup.tgz",
    async arrayBuffer() {
      return restoreTgz.buffer.slice(
        restoreTgz.byteOffset,
        restoreTgz.byteOffset + restoreTgz.byteLength,
      );
    },
  };
  Object.defineProperty($("maint-restore-input"), "files", {
    value: [goodFile],
    configurable: true,
  });
  $("maint-restore-input").dispatchEvent(new window.Event("change", { bubbles: true }));
  await until(() => $("maint-restore-start").disabled === false, "valid archive enabled restore");
  assert.match($("maint-restore-summary").textContent, /1 file/);

  $("maint-restore-form").dispatchEvent(
    new window.Event("submit", { bubbles: true, cancelable: true }),
  );
  await until(() => $("maint-confirm-dialog").hasAttribute("open"), "restore confirm opened");
  $("maint-confirm-cancel").click();
  assert.equal(
    flipper.received.some((m) => m.content === "storageBackupRestoreRequest"),
    false,
    "cancel sent no restore RPC",
  );

  // Confirm restore -> overwrites /int, cleans temp file, resumes live screen
  $("maint-restore").click();
  Object.defineProperty($("maint-restore-input"), "files", {
    value: [goodFile],
    configurable: true,
  });
  $("maint-restore-input").dispatchEvent(new window.Event("change", { bubbles: true }));
  await until(() => $("maint-restore-start").disabled === false, "valid archive enabled restore 2");
  $("maint-restore-form").dispatchEvent(
    new window.Event("submit", { bubbles: true, cancelable: true }),
  );
  await until(() => $("maint-confirm-dialog").hasAttribute("open"), "restore confirm opened 2");
  $("maint-confirm-ok").click();

  await until(
    () => /Restored internal storage from good-backup\.tgz/.test($("maint-status").textContent),
    "maint restore done",
  );
  assert.equal(new TextDecoder().decode(flipper.files.get("/int/.bt.settings")), "restored-bt");
  assert.equal(flipper.files.has(INT_RESTORE_TEMP), false, "restore temp cleaned up");
  await until(() => flipper.streaming === true, "live screen resumed after restore");
});

test("Device Maintenance drawer: Reboot OS and Factory Reset reconnect via polling; Reboot DFU disconnects with guidance", async () => {
  // 1. Reboot OS -> sends mode 0 and reconnects via post-reboot polling
  let returnedPorts = [];
  const {
    $: $os,
    flipper: osFlipper,
    proto: osProto,
  } = await openPage({
    pollConfig: { intervalMs: 20, timeoutMs: 3000 },
    getPorts: () => returnedPorts,
  });
  await until(() => $os("release").value === "flpw-test", "os releases loaded");
  $os("connect").click();
  await until(() => $os("connect-status").textContent === "Connected.", "os connected");

  $os("maint-reboot-os").click();
  await until(() => osFlipper.rebooted === 0, "OS reboot sent");
  await until(() => !$os("stop-wait").hidden, "post-reboot polling active after OS reboot");
  assert.match($os("install-status").textContent, /rebooting into OS/i);

  const freshOsFlipper = new MockFlipper(osProto, { firmwareVersion: "flpw-002" });
  returnedPorts = [fakePort(freshOsFlipper)];
  await until(
    () => /Reconnected after reboot/.test($os("install-status").textContent),
    "reconnected after OS reboot",
  );
  assert.equal($os("device").hidden, false);

  // 2. Reboot DFU -> requires confirmation, sends mode 1, disconnects without polling, shows DFU guidance
  const {
    $: $dfu,
    flipper: dfuFlipper,
    window: dfuWin,
  } = await openPage({
    pollConfig: { intervalMs: 20, timeoutMs: 3000 },
  });
  await until(() => $dfu("release").value === "flpw-test", "dfu releases loaded");
  $dfu("connect").click();
  await until(() => $dfu("connect-status").textContent === "Connected.", "dfu connected");

  $dfu("maintenance-drawer").open = true;
  $dfu("maint-reboot-dfu").focus();
  $dfu("maint-reboot-dfu").click();
  await until(() => $dfu("maint-confirm-dialog").hasAttribute("open"), "DFU confirm opened");
  $dfu("maint-confirm-cancel").click();
  assert.equal(dfuFlipper.rebooted, null, "cancelling DFU dialog does not reboot");
  assert.equal(
    dfuWin.document.activeElement,
    $dfu("maint-reboot-dfu"),
    "focus restored to DFU trigger on cancel",
  );

  $dfu("maint-reboot-dfu").click();
  await until(() => $dfu("maint-confirm-dialog").hasAttribute("open"), "DFU confirm opened 2");
  $dfu("maint-confirm-ok").click();
  await until(() => dfuFlipper.rebooted === 1, "DFU reboot sent");
  await until(() => /DFU mode/.test($dfu("connect-status").textContent), "DFU guidance shown");
  assert.equal($dfu("stop-wait").hidden, true, "DFU reboot does not start post-reboot polling");
  assert.equal($dfu("device").hidden, true);
  assert.ok(
    $dfu("connect-status").querySelector('a[href="/faq/#stuck"]'),
    "DFU guidance links to Recovery FAQ",
  );

  // 3. Factory Reset -> requires confirmation, sends PB_Main field 34, starts post-reboot polling and reconnects
  let resetReturnedPorts = [];
  const {
    $: $rst,
    flipper: rstFlipper,
    proto: rstProto,
  } = await openPage({
    pollConfig: { intervalMs: 20, timeoutMs: 3000 },
    getPorts: () => resetReturnedPorts,
  });
  await until(() => $rst("release").value === "flpw-test", "reset releases loaded");
  $rst("connect").click();
  await until(() => $rst("connect-status").textContent === "Connected.", "reset connected");

  $rst("maint-factory-reset").click();
  await until(
    () => $rst("maint-confirm-dialog").hasAttribute("open"),
    "factory reset confirm opened",
  );
  $rst("maint-confirm-cancel").click();
  assert.equal(rstFlipper.factoryResetRequested, false, "cancelling factory reset sends no RPC");

  $rst("maint-factory-reset").click();
  await until(
    () => $rst("maint-confirm-dialog").hasAttribute("open"),
    "factory reset confirm opened 2",
  );
  $rst("maint-confirm-ok").click();
  await until(() => rstFlipper.factoryResetRequested === true, "factory reset RPC field 34 sent");
  await until(() => !$rst("stop-wait").hidden, "post-reboot polling active after factory reset");
  assert.match($rst("install-status").textContent, /Factory reset started/i);

  const freshResetFlipper = new MockFlipper(rstProto, { firmwareVersion: "flpw-002" });
  resetReturnedPorts = [fakePort(freshResetFlipper)];
  await until(
    () => /Reconnected after factory reset/.test($rst("install-status").textContent),
    "reconnected after factory reset",
  );
  assert.equal($rst("device").hidden, false);
});

test("release notes announce loading, loaded, empty, and HTTP 500 states with aria-busy and render h3 under h2", async () => {
  const full = makeReleases();
  const slim = full.map(({ tag, name, prerelease, date, package: pkg }) => ({
    tag,
    name,
    prerelease,
    date,
    package: pkg,
    hasSums: true,
  }));

  let resolveNotes;
  let notesGate = new Promise((r) => {
    resolveNotes = r;
  });
  let failTag = null;

  const { window, $ } = await openPage({
    query: "?tag=flpw-002",
    releases: slim,
    fullReleases: full,
    notesHandler: async (url, tag) => {
      if (tag === failTag) {
        return new Response("Internal Server Error", { status: 500 });
      }
      if (tag === "flpw-002" && notesGate) {
        await notesGate;
        return Response.json({ tag: "flpw-002", url: full[1].url, notes: full[1].notes });
      }
      return null;
    },
  });
  await until(() => $("release").value === "flpw-002", "flpw-002 selected");

  // Backup checkbox links to its SD card helper note via aria-describedby.
  const backupCheckbox = $("backup-before-install");
  const backupNote = $("backup-before-install-note");
  assert.ok(backupCheckbox, "#backup-before-install exists");
  assert.ok(backupNote, "#backup-before-install-note exists");
  assert.equal(backupCheckbox.getAttribute("aria-describedby"), "backup-before-install-note");
  assert.match(backupNote.textContent, /SD card/i);

  const notesBox = $("release-notes");
  const notesBody = $("release-notes-body");
  assert.equal(notesBody.getAttribute("aria-busy"), null);

  // 1. Expanding triggers loading state with aria-busy="true" and polite announcement.
  notesBox.open = true;
  notesBox.dispatchEvent(new window.Event("toggle"));
  assert.equal(notesBody.getAttribute("aria-busy"), "true");
  await until(
    () => $("a11y-announce-polite")?.textContent === "Loading release notes…",
    "loading release notes announced",
  );

  // 2. Successful load clears aria-busy, renders <h3> under step <h2>, and announces completion.
  resolveNotes();
  await until(
    () => notesBody.querySelector("h3")?.textContent === "Highlights",
    "h3 heading rendered",
  );
  assert.equal(notesBody.getAttribute("aria-busy"), null);
  assert.equal(notesBody.querySelector("h4"), null);
  const stepHeading = $("step-firmware").querySelector("h2");
  assert.ok(stepHeading, "step-firmware has h2 heading");
  await until(
    () => $("a11y-announce-polite")?.textContent === "Release notes loaded.",
    "announcement",
  );
  assert.equal($("a11y-announce-polite")?.textContent, "Release notes loaded.");

  // 3. Switching to a release with empty notes announces empty state and clears aria-busy.
  $("release").value = "flpw-001";
  $("release").dispatchEvent(new window.Event("change"));
  assert.equal(notesBody.getAttribute("aria-busy"), "true");
  await until(
    () => $("a11y-announce-polite")?.textContent === "Loading release notes…",
    "announcement",
  );
  assert.equal($("a11y-announce-polite")?.textContent, "Loading release notes…");
  await until(
    () => notesBody.textContent.trim() === "No release notes provided.",
    "empty notes rendered",
  );
  assert.equal(notesBody.getAttribute("aria-busy"), null);
  await until(
    () => $("a11y-announce-polite")?.textContent === "No release notes provided.",
    "announcement",
  );
  assert.equal($("a11y-announce-polite")?.textContent, "No release notes provided.");

  // 4. HTTP 500 error clears aria-busy, renders fallback error with inline Retry button, and announces failure.
  failTag = "flpw-003-rc1";
  $("show-pre").checked = true;
  $("show-pre").dispatchEvent(new window.Event("change"));
  $("release").value = "flpw-003-rc1";
  $("release").dispatchEvent(new window.Event("change"));
  assert.equal(notesBody.getAttribute("aria-busy"), "true");
  await until(
    () => $("a11y-announce-polite")?.textContent === "Loading release notes…",
    "announcement",
  );
  assert.equal($("a11y-announce-polite")?.textContent, "Loading release notes…");
  await until(
    () => notesBody.querySelector("button.btn-inline")?.textContent === "Retry",
    "error state rendered",
  );
  assert.match(notesBody.textContent, /Couldn't load release notes\./);
  assert.equal(notesBody.getAttribute("aria-busy"), null);
  await until(
    () => $("a11y-announce-polite")?.textContent === "Couldn't load release notes.",
    "announcement",
  );
  assert.equal($("a11y-announce-polite")?.textContent, "Couldn't load release notes.");

  // 5. Clicking inline Retry reloads release notes in place and restores focus cleanly.
  failTag = null;
  const retryBtn = notesBody.querySelector("button.btn-inline");
  assert.equal(retryBtn.dataset.focusKey, "status:release-notes:retry");
  retryBtn.focus();
  retryBtn.click();
  await until(
    () =>
      notesBody.getAttribute("aria-busy") === null &&
      notesBody.querySelector("button.btn-inline") === null &&
      !notesBody.textContent.includes("Couldn't load release notes."),
    "release notes recovered on Retry",
  );
  assert.equal(window.document.activeElement, $("release-notes").querySelector("summary"));
});

test("release notes stay silent for stale tag, closed details, and dev channel responses", async () => {
  const full = [
    { ...makeReleases()[1], tag: "flpw-002", name: "flpw-002", notes: "## A\n- Notes A" },
    { ...makeReleases()[2], tag: "flpw-001", name: "flpw-001", notes: "## B\n- Notes B" },
    {
      tag: "flpw-dev",
      name: "flpw-dev",
      channel: "dev",
      prerelease: true,
      date: "2026-12-11T00:00:00Z",
      package: { name: "flipper-z-f7-update-flpw-dev.tgz", size: 4000000, sha256: null },
      hasSums: true,
    },
  ];
  const slim = full.map(({ tag, name, channel, prerelease, date, package: pkg }) => ({
    tag,
    name,
    ...(channel ? { channel } : {}),
    prerelease,
    date,
    package: pkg,
    hasSums: true,
  }));

  let resolveA;
  const gateA = new Promise((r) => {
    resolveA = r;
  });
  let resolveB;
  const gateB = new Promise((r) => {
    resolveB = r;
  });

  const { window, $ } = await openPage({
    query: "?tag=flpw-002",
    releases: slim,
    fullReleases: full,
    notesHandler: async (url, tag) => {
      if (tag === "flpw-002") {
        await gateA;
        return new Response("Internal Server Error", { status: 500 });
      }
      if (tag === "flpw-001") {
        await gateB;
        return Response.json({ tag: "flpw-001", url: full[1].url, notes: full[1].notes });
      }
      return null;
    },
  });
  await until(() => $("release").value === "flpw-002", "flpw-002 selected");

  const notesBox = $("release-notes");
  const notesBody = $("release-notes-body");
  notesBox.open = true;
  notesBox.dispatchEvent(new window.Event("toggle"));
  await until(
    () => $("a11y-announce-polite")?.textContent === "Loading release notes…",
    "loading release notes announced",
  );

  // Closing #release-notes clears aria-busy and suppresses announcement when the fetch settles.
  notesBox.open = false;
  notesBox.dispatchEvent(new window.Event("toggle"));
  assert.equal(notesBody.getAttribute("aria-busy"), null);
  $("a11y-announce-polite").textContent = "Sentinel";
  resolveA();
  await new Promise((r) => setTimeout(r, 30));
  assert.equal(
    $("a11y-announce-polite").textContent,
    "Sentinel",
    "closed details must not announce error",
  );

  // Reopen on flpw-001, then switch to dev channel before flpw-001 resolves.
  $("release").value = "flpw-001";
  $("release").dispatchEvent(new window.Event("change"));
  notesBox.open = true;
  notesBox.dispatchEvent(new window.Event("toggle"));
  assert.equal(notesBody.getAttribute("aria-busy"), "true");

  $("channel-dev").click();
  assert.equal(notesBox.hidden, true);
  assert.equal(notesBody.getAttribute("aria-busy"), null);
  $("a11y-announce-polite").textContent = "Dev sentinel";
  resolveB();
  await new Promise((r) => setTimeout(r, 30));
  assert.equal(
    $("a11y-announce-polite").textContent,
    "Dev sentinel",
    "dev channel must suppress stale release notes announcement",
  );
});

test("copy-channel-url focuses and selects URL when clipboard is missing or rejects", async () => {
  for (const clipboard of [
    undefined,
    {
      writeText: async () => {
        throw new Error("clipboard denied");
      },
    },
  ]) {
    const { window, $ } = await openPage({
      serial: undefined,
      userAgent: "Mozilla/5.0 (iPhone; CPU iPhone OS 17_0 like Mac OS X) AppleWebKit/605.1.15",
      clipboard,
    });
    await until(() => $("release").value === "flpw-test", "the release list");

    const input = $("channel-url");
    let selected = false;
    const origSelect = input.select.bind(input);
    input.select = () => {
      selected = true;
      origSelect();
    };

    $("copy-channel-url").click();
    await until(
      () => $("channel-copy-status").textContent === "Select the update channel URL to copy.",
      "manual copy status",
    );
    assert.equal(window.document.activeElement, input);
    assert.equal(selected, true);
    assert.equal($("copy-channel-url").textContent, "Copy");
  }
});

test("?channel=dev and ?channel=release override localStorage without overwriting it until a channel button is clicked", async () => {
  const tgz = samplePackage();
  const releases = [
    {
      tag: "flpw-dev",
      name: "flpw-dev-abc1234",
      prerelease: true,
      channel: "dev",
      date: "2026-12-12T12:00:00Z",
      package: { name: "flipper-z-f7-update-flpw-dev-abc1234.tgz", size: tgz.length },
      hasSums: true,
    },
    {
      tag: "flpw-002",
      name: "flpw-002",
      prerelease: false,
      channel: "release",
      date: "2026-12-07T00:00:00Z",
      package: { name: "flipper-z-f7-update-flpw-002.tgz", size: tgz.length },
      hasSums: true,
    },
    {
      tag: "flpw-001",
      name: "flpw-001",
      prerelease: false,
      channel: "release",
      date: "2026-11-18T00:00:00Z",
      package: { name: "flipper-z-f7-update-flpw-001.tgz", size: tgz.length },
      hasSums: true,
    },
  ];

  // ?channel=DEV (case-insensitive) overrides saved "release" channel without persisting to localStorage.
  const devPage = await openPage({ query: "?channel=DEV", savedChannel: "release", releases });
  await until(
    () => /flpw-dev-abc1234/.test(devPage.$("dev-build-title").textContent),
    "dev channel active",
  );
  assert.equal(devPage.$("channel-dev").getAttribute("aria-pressed"), "true");
  assert.equal(devPage.$("channel-release").getAttribute("aria-pressed"), "false");
  assert.equal(devPage.window.localStorage.getItem("flipware-channel"), "release");

  // ?channel=release overrides saved "dev" channel without persisting to localStorage.
  const relPage = await openPage({ query: "?channel=release", savedChannel: "dev", releases });
  await until(() => relPage.$("release").value === "flpw-002", "release channel active");
  assert.equal(relPage.$("channel-release").getAttribute("aria-pressed"), "true");
  assert.equal(relPage.$("channel-dev").getAttribute("aria-pressed"), "false");
  assert.equal(relPage.window.localStorage.getItem("flipware-channel"), "dev");

  // Clicking Dev button persists to localStorage and syncs ?channel=dev while clearing tag/url.
  relPage.$("channel-dev").click();
  assert.equal(relPage.window.localStorage.getItem("flipware-channel"), "dev");
  const devParams = new URLSearchParams(relPage.window.location.search);
  assert.equal(devParams.get("channel"), "dev");
  assert.equal(devParams.get("tag"), null);
  assert.equal(devParams.get("url"), null);

  // Clicking Release button persists to localStorage and syncs channel=release + selected tag.
  relPage.$("channel-release").click();
  assert.equal(relPage.window.localStorage.getItem("flipware-channel"), "release");
  const relParams = new URLSearchParams(relPage.window.location.search);
  assert.equal(relParams.get("channel"), "release");
  assert.equal(relParams.get("tag"), "flpw-002");
  assert.equal(relParams.get("url"), null);

  // Selecting a release tag sets ?tag=<tag> and clears channel/url.
  relPage.$("release").value = "flpw-001";
  relPage.$("release").dispatchEvent(new relPage.window.Event("change"));
  const tagParams = new URLSearchParams(relPage.window.location.search);
  assert.equal(tagParams.get("tag"), "flpw-001");
  assert.equal(tagParams.get("channel"), null);
  assert.equal(tagParams.get("url"), null);
});

test("?channel= combined with ?tag= honors matching release tag, and unknown ?channel= reports a warning", async () => {
  const tgz = samplePackage();
  const releases = [
    {
      tag: "flpw-dev",
      name: "flpw-dev-abc1234",
      prerelease: true,
      channel: "dev",
      date: "2026-12-12T12:00:00Z",
      package: { name: "flipper-z-f7-update-flpw-dev-abc1234.tgz", size: tgz.length },
      hasSums: true,
    },
    {
      tag: "flpw-002",
      name: "flpw-002",
      prerelease: false,
      channel: "release",
      date: "2026-12-07T00:00:00Z",
      package: { name: "flipper-z-f7-update-flpw-002.tgz", size: tgz.length },
      hasSums: true,
    },
  ];

  // Both ?channel=dev and ?tag=flpw-002 -> matching release tag wins on release channel.
  const both = await openPage({ query: "?channel=dev&tag=flpw-002", releases });
  await until(() => both.$("release").value === "flpw-002", "matching release tag selected");
  assert.equal(both.$("channel-release").getAttribute("aria-pressed"), "true");
  assert.equal(both.$("channel-dev").getAttribute("aria-pressed"), "false");

  // Unknown ?channel=nightly falls back to saved channel and shows a warning in #package-status.
  const unknown = await openPage({ query: "?channel=nightly", savedChannel: "release", releases });
  await until(() => unknown.$("release").value === "flpw-002", "fallback release loaded");
  assert.equal(unknown.$("channel-release").getAttribute("aria-pressed"), "true");
  assert.ok(unknown.$("package-status").className.includes("warn"));
  assert.match(unknown.$("package-status").textContent, /Unknown channel "nightly" ignored/);
});

test("valid HTTPS ?url= downloads and unpacks custom .tgz with unverified warning, installs it, and clears ?url= on channel switch", async () => {
  const tgz = samplePackage();
  const customUrl = "https://builds.example.com/firmware/flipper-z-f7-update-custom.tgz";
  const { window, $, flipper, fetches } = await openPage({
    query: `?url=${encodeURIComponent(customUrl)}`,
    customFetchHandler: async (reqUrl) => {
      if (reqUrl === customUrl) {
        return new Response(tgz, { headers: { "content-length": String(tgz.length) } });
      }
      return null;
    },
  });

  await until(
    () =>
      $("package-status").className.includes("warn") &&
      $("package-status").textContent.includes(customUrl),
    "custom URL package prepared",
  );
  assert.ok(fetches.includes(customUrl), "fetches the custom bundle URL");
  assert.ok(
    !fetches.some((u) => u.startsWith("/api/download/")),
    "does not fetch official release downloads",
  );
  assert.match($("package-status").textContent, /Unverified source/);
  assert.match($("package-status").textContent, /flipper-z-f7-update-custom\.tgz/);

  // Connect and install the custom URL bundle.
  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");
  assert.equal(
    $("version-status").hidden,
    true,
    "official version comparison stays hidden for custom URL",
  );
  assert.equal($("install").disabled, false);

  $("install").click();
  await until(
    () => /restarted into its updater/.test($("install-status").textContent),
    "custom URL install",
    30000,
  );
  assert.equal(flipper.rebooted, 2);
  assert.equal(flipper.updateRequested, "/ext/update/f7-update-test/update.fuf");
  assert.ok(
    !fetches.some((u) => u.startsWith("/api/download/")),
    "install uses custom URL bundle instead of official release",
  );

  // Switching to Dev channel clears ?url= and sets ?channel=dev.
  const devSwitch = await openPage({
    query: `?url=${encodeURIComponent(customUrl)}`,
    customFetchHandler: async (reqUrl) => (reqUrl === customUrl ? new Response(tgz) : null),
  });
  await until(
    () => devSwitch.$("package-status").textContent.includes(customUrl),
    "custom URL ready before switch",
  );
  devSwitch.$("channel-dev").click();
  const paramsAfterDev = new URLSearchParams(devSwitch.window.location.search);
  assert.equal(paramsAfterDev.get("channel"), "dev");
  assert.equal(paramsAfterDev.get("url"), null);

  // http://localhost is also permitted for local testing.
  const localUrl = "http://localhost:8787/local-test.tgz";
  const localPage = await openPage({
    query: `?url=${encodeURIComponent(localUrl)}`,
    customFetchHandler: async (reqUrl) => (reqUrl === localUrl ? new Response(tgz) : null),
  });
  await until(
    () =>
      localPage.$("package-status").className.includes("warn") &&
      localPage.$("package-status").textContent.includes(localUrl),
    "localhost http custom URL prepared",
  );
  assert.ok(localPage.fetches.includes(localUrl));
});

test("invalid ?url= schemes are rejected without fetching, and CORS or HTTP errors surface actionable guidance", async () => {
  for (const badUrl of [
    "javascript:alert(1)",
    "data:application/gzip;base64,H4sIAAAAAAAA",
    "http://example.com/firmware.tgz",
    "not-a-valid-url",
  ]) {
    const { $, fetches } = await openPage({ query: `?url=${encodeURIComponent(badUrl)}` });
    await until(() => $("package-status").className.includes("bad"), `rejected ${badUrl}`);
    assert.ok(!fetches.includes(badUrl), `must not fetch invalid URL ${badUrl}`);
    assert.match($("package-status").textContent, /HTTPS|invalid/i);
    assert.match($("package-status").textContent, /local \.tgz file/i);
  }

  // CORS / network failure (TypeError from fetch).
  const corsUrl = "https://blocked.example.com/firmware.tgz";
  const corsPage = await openPage({
    query: `?url=${encodeURIComponent(corsUrl)}`,
    customFetchHandler: async (reqUrl) => {
      if (reqUrl === corsUrl) throw new TypeError("Failed to fetch");
      return null;
    },
  });
  await until(() => corsPage.$("package-status").className.includes("bad"), "CORS error shown");
  assert.match(corsPage.$("package-status").textContent, /CORS|network error/i);
  assert.match(corsPage.$("package-status").textContent, /local package/i);

  // Non-200 HTTP response from custom URL.
  const missingUrl = "https://cdn.example.com/missing.tgz";
  const httpErrPage = await openPage({
    query: `?url=${encodeURIComponent(missingUrl)}`,
    customFetchHandler: async (reqUrl) => {
      if (reqUrl === missingUrl) return new Response("Not Found", { status: 404 });
      return null;
    },
  });
  await until(
    () => httpErrPage.$("package-status").className.includes("bad"),
    "HTTP 404 error shown",
  );
  assert.match(httpErrPage.$("package-status").textContent, /HTTP 404/);
  assert.match(httpErrPage.$("package-status").textContent, /local package/i);
});

test("/update/ ?url= custom package Retry preserves focus on repeated failure, falls back on success, and never steals external focus", async () => {
  const tgz = samplePackage();
  const customUrl = "https://builds.example.com/firmware/flipper-z-f7-update-retry.tgz";

  // 1. Disconnected flow: initial failure does not steal focus; repeated failure keeps focus on recreated Retry;
  //    success moves focus to #connect (since #install is disabled while disconnected).
  {
    let attempts = 0;
    const { window, $ } = await openPage({
      query: `?url=${encodeURIComponent(customUrl)}`,
      customFetchHandler: async (reqUrl) => {
        if (reqUrl !== customUrl) return null;
        attempts++;
        if (attempts <= 2) throw new TypeError("Failed to fetch");
        return new Response(tgz, { headers: { "content-length": String(tgz.length) } });
      },
    });
    const doc = window.document;

    await until(() => $("package-status").className.includes("bad"), "initial custom URL failure");
    assert.equal(doc.activeElement, doc.body, "initial custom URL failure does not steal focus");

    const retry1 = $("package-status").querySelector("button");
    assert.ok(retry1, "Retry button rendered on custom URL failure");
    assert.equal(retry1.dataset.focusKey, "status:package-status:retry");

    // Repeated failure restores focus to the recreated Retry button
    retry1.focus();
    retry1.click();
    await until(() => {
      const btn = $("package-status").querySelector("button");
      return attempts === 2 && btn && btn !== retry1;
    }, "Retry button recreated on second failure");
    const retry2 = $("package-status").querySelector("button");
    assert.equal(
      doc.activeElement,
      retry2,
      "focus returns to recreated Retry button on repeated custom URL failure",
    );

    // Retry succeeds while disconnected -> focus moves to #connect
    retry2.focus();
    retry2.click();
    await until(
      () =>
        $("package-status").className.includes("warn") &&
        $("package-status").textContent.includes(customUrl),
      "custom URL succeeded after retry while disconnected",
    );
    assert.equal($("install").disabled, true, "#install remains disabled when disconnected");
    assert.equal(
      doc.activeElement,
      $("connect"),
      "focus moves to #connect when custom URL retry succeeds while disconnected",
    );
  }

  // 2. Connected flow: retry success enables #install via refresh() inside preserveFocus -> focus moves to #install.
  {
    let attempts = 0;
    const { window, $ } = await openPage({
      query: `?url=${encodeURIComponent(customUrl)}`,
      customFetchHandler: async (reqUrl) => {
        if (reqUrl !== customUrl) return null;
        attempts++;
        if (attempts === 1) return new Response("Server Error", { status: 503 });
        return new Response(tgz, { headers: { "content-length": String(tgz.length) } });
      },
    });
    const doc = window.document;

    await until(() => $("package-status").className.includes("bad"), "initial custom URL 503");

    $("connect").click();
    await until(() => $("connect-status").textContent === "Connected.", "Flipper connected");

    const retry = $("package-status").querySelector("button");
    assert.ok(retry, "Retry button present while connected");
    retry.focus();
    retry.click();
    await until(
      () =>
        $("package-status").className.includes("warn") &&
        $("package-status").textContent.includes(customUrl),
      "custom URL succeeded after retry while connected",
    );
    assert.equal($("install").disabled, false, "#install enabled after custom URL retry succeeds");
    assert.equal(
      doc.activeElement,
      $("install"),
      "focus moves to #install when custom URL retry succeeds while connected",
    );
  }

  // 3. No focus stealing: moving focus outside #package-status during an in-flight download, or triggering
  //    Retry while focus is outside #package-status, does not yank focus back.
  {
    let attempts = 0;
    let releaseDownload;
    const { window, $ } = await openPage({
      query: `?url=${encodeURIComponent(customUrl)}`,
      customFetchHandler: async (reqUrl) => {
        if (reqUrl !== customUrl) return null;
        attempts++;
        if (attempts === 1) throw new TypeError("Failed to fetch");
        if (attempts === 2) {
          await new Promise((resolve) => {
            releaseDownload = resolve;
          });
          throw new TypeError("Still failing");
        }
        return new Response(tgz, { headers: { "content-length": String(tgz.length) } });
      },
    });
    const doc = window.document;

    await until(
      () => $("package-status").className.includes("bad"),
      "initial failure for move test",
    );
    const retry1 = $("package-status").querySelector("button");
    assert.ok(retry1);

    // Focus Retry, start download, then tab away to #channel-dev before download settles
    retry1.focus();
    retry1.click();
    await until(() => typeof releaseDownload === "function", "second attempt in flight");
    $("channel-dev").focus();
    assert.equal(doc.activeElement, $("channel-dev"));
    releaseDownload();
    await until(() => {
      const btn = $("package-status").querySelector("button");
      return btn && btn !== retry1;
    }, "second attempt failed and re-rendered Retry");
    assert.equal(
      doc.activeElement,
      $("channel-dev"),
      "focus moved outside #package-status during download is not yanked back to Retry",
    );

    // Trigger Retry while focus is already outside #package-status -> focus stays on #channel-release
    const retry2 = $("package-status").querySelector("button");
    $("channel-release").focus();
    assert.equal(doc.activeElement, $("channel-release"));
    retry2.click();
    await until(
      () =>
        $("package-status").className.includes("warn") &&
        $("package-status").textContent.includes(customUrl),
      "third attempt succeeded",
    );
    assert.equal(
      doc.activeElement,
      $("channel-release"),
      "Retry clicked while focus started outside #package-status does not steal focus",
    );
  }
});

test("/update/ hideDevice transfers focus from #device to #connect on unexpected disconnect without stealing external focus", async () => {
  const { window, $, getPort } = await openPage();
  const doc = window.document;
  await until(() => $("release").value === "flpw-test", "releases loaded");

  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connected");
  assert.equal($("device").hidden, false);

  // Focus a control inside #device, then trigger unexpected USB disconnect
  $("recheck-sd").focus();
  assert.equal(doc.activeElement, $("recheck-sd"));
  getPort().disconnect();
  await until(() => $("device").hidden === true, "device hidden on disconnect");
  assert.equal(doc.activeElement, $("connect"), "focus moves to #connect when #device hides");

  // Reconnect, focus an external control outside #device, and disconnect -> focus is not stolen
  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "reconnected");
  assert.equal($("device").hidden, false);
  $("release").focus();
  assert.equal(doc.activeElement, $("release"));
  getPort().disconnect();
  await until(() => $("device").hidden === true, "device hidden on second disconnect");
  assert.equal(doc.activeElement, $("release"), "external focus outside #device is preserved");
});

function buildSampleDfuBytes(payload = new Uint8Array(4096).fill(0xa5)) {
  const elem = new Uint8Array(8 + payload.length);
  const edv = new DataView(elem.buffer);
  edv.setUint32(0, STM32WB55_FLASH_START, true);
  edv.setUint32(4, payload.length, true);
  elem.set(payload, 8);

  const targetHeader = new Uint8Array(274);
  const thdv = new DataView(targetHeader.buffer);
  targetHeader.set(Buffer.from("Target", "ascii"), 0);
  targetHeader[6] = 0;
  thdv.setUint32(7, 1, true);
  targetHeader.set(Buffer.from("Internal Flash", "ascii"), 11);
  thdv.setUint32(266, elem.length, true);
  thdv.setUint32(270, 1, true);

  const imageSize = 11 + targetHeader.length + elem.length;
  const out = new Uint8Array(imageSize + 16);
  const dv = new DataView(out.buffer);
  out.set(Buffer.from("DfuSe", "ascii"), 0);
  out[5] = 0x01;
  dv.setUint32(6, imageSize, true);
  out[10] = 1;
  out.set(targetHeader, 11);
  out.set(elem, 11 + targetHeader.length);

  const sOff = imageSize;
  dv.setUint16(sOff, 0xffff, true);
  dv.setUint16(sOff + 2, DFU_USB_PRODUCT_ID, true);
  dv.setUint16(sOff + 4, DFU_USB_VENDOR_ID, true);
  dv.setUint16(sOff + 6, 0x011a, true);
  out.set(Buffer.from("UFD", "ascii"), sOff + 8);
  out[sOff + 11] = 16;
  dv.setUint32(sOff + 12, crc32Dfu(out.subarray(0, out.length - 4)), true);
  return out;
}

function createFakeWebUsbDfuDevice() {
  const flash = new Map();
  const erased = [];
  let state = DFU_STATE.DFU_IDLE;
  let addrPtr = STM32WB55_FLASH_START;
  let left = false;

  const device = {
    vendorId: DFU_USB_VENDOR_ID,
    productId: DFU_USB_PRODUCT_ID,
    opened: false,
    configuration: null,
    async open() {
      this.opened = true;
    },
    async close() {
      this.opened = false;
    },
    async selectConfiguration() {
      this.configuration = {
        configurationValue: 1,
        interfaces: [
          {
            interfaceNumber: 0,
            alternates: [
              {
                alternateSetting: 0,
                interfaceClass: 0xfe,
                interfaceSubclass: 0x01,
                interfaceName: "@Internal Flash  /0x08000000/256*04Kg",
              },
            ],
          },
        ],
      };
    },
    async claimInterface() {},
    async releaseInterface() {},
    async selectAlternateInterface() {},
    async controlTransferOut(setup, data) {
      const bytes = data
        ? new Uint8Array(data.buffer || data, data.byteOffset || 0, data.byteLength ?? data.length)
        : new Uint8Array(0);
      if (setup.request === DFU_REQ.CLRSTATUS || setup.request === DFU_REQ.ABORT) {
        state = DFU_STATE.DFU_IDLE;
        return { status: "ok", bytesWritten: 0 };
      }
      if (setup.request === DFU_REQ.DNLOAD) {
        if (setup.value === 0) {
          if (bytes.length === 0) {
            state = DFU_STATE.DFU_MANIFEST_SYNC;
            left = true;
            return { status: "ok", bytesWritten: 0 };
          }
          const addr = (bytes[1] | (bytes[2] << 8) | (bytes[3] << 16) | (bytes[4] << 24)) >>> 0;
          if (bytes[0] === DFUSE_CMD.SET_ADDRESS) {
            addrPtr = addr;
            state = DFU_STATE.DFU_DNBUSY;
          } else if (bytes[0] === DFUSE_CMD.ERASE_PAGE) {
            erased.push(addr);
            for (let i = 0; i < 4096; i++) flash.set(addr + i, 0xff);
            state = DFU_STATE.DFU_DNBUSY;
          }
        } else if (setup.value >= 2) {
          const writeAddr = addrPtr + (setup.value - 2) * 2048;
          for (let i = 0; i < bytes.length; i++) flash.set(writeAddr + i, bytes[i]);
          state = DFU_STATE.DFU_DNBUSY;
        }
      }
      return { status: "ok", bytesWritten: bytes.length };
    },
    async controlTransferIn(setup, length) {
      if (setup.requestType === "standard") {
        // Configuration, interface, and DFU functional descriptors
        const config = [9, 2, 27, 0, 1, 1, 0, 0x80, 50, 9, 4, 0, 0, 0, 0xfe, 1, 2, 0];
        config.push(9, 0x21, 0x0b, 0xff, 0, 0x00, 0x08, 0x1a, 0x01);
        return {
          status: "ok",
          data: new DataView(new Uint8Array(config).buffer, 0, Math.min(length, 27)),
        };
      }
      if (setup.request === DFU_REQ.GETSTATUS) {
        if (state === DFU_STATE.DFU_MANIFEST_SYNC) {
          const err = new Error("device disconnected");
          err.name = "NetworkError";
          throw err;
        }
        if (state === DFU_STATE.DFU_DNBUSY) state = DFU_STATE.DFU_DNLOAD_IDLE;
        const out = new Uint8Array([DFU_STATUS.OK, 0, 0, 0, state, 0]);
        return { status: "ok", data: new DataView(out.buffer) };
      }
      if (setup.request === DFU_REQ.UPLOAD && setup.value >= 2) {
        const readAddr = addrPtr + (setup.value - 2) * 2048;
        const out = new Uint8Array(length);
        for (let i = 0; i < length; i++)
          out[i] = flash.has(readAddr + i) ? flash.get(readAddr + i) : 0xff;
        return { status: "ok", data: new DataView(out.buffer) };
      }
      return { status: "ok", data: new DataView(new ArrayBuffer(0)) };
    },
  };
  return { device, erased, hasLeft: () => left };
}

test("/update/ Reboot DFU offers inline Connect DFU action and DFU repair flashes verified .dfu then guides radio recovery", async () => {
  const dfuBytes = buildSampleDfuBytes();
  const dfuSha = createHash("sha256").update(dfuBytes).digest("hex");
  const dfuName = "flipper-z-f7-full-flpw-dfu-test.dfu";
  const pkgName = "flipper-z-f7-update-flpw-dfu-test.tgz";
  const fakeUsb = createFakeWebUsbDfuDevice();
  const listeners = new Map();
  let returnedPorts = [];

  const usbApi = {
    async getDevices() {
      return [];
    },
    async requestDevice() {
      return fakeUsb.device;
    },
    addEventListener(type, fn) {
      listeners.set(type, fn);
    },
  };

  const releases = [
    {
      tag: "flpw-dfu-test",
      name: "flpw-dfu-test",
      prerelease: false,
      channel: "release",
      date: "2026-12-07T00:00:00Z",
      package: { name: pkgName, size: 1024 },
      dfu: { name: dfuName, size: dfuBytes.length },
      hasSums: true,
    },
  ];

  const { $, flipper, proto } = await openPage({
    releases,
    usb: usbApi,
    pollConfig: { intervalMs: 20, timeoutMs: 3000 },
    getPorts: () => returnedPorts,
    customFetchHandler: (url) => {
      if (url === `/api/download/flpw-dfu-test/${dfuName}`) {
        return new Response(dfuBytes, { headers: { "content-length": String(dfuBytes.length) } });
      }
      if (url === "/api/download/flpw-dfu-test/SHA256SUMS") {
        return new Response(`${dfuSha}  ${dfuName}\n`);
      }
      return null;
    },
  });

  await until(() => $("release").value === "flpw-dfu-test", "releases loaded");

  // Trigger Reboot DFU from Device maintenance -> offers inline Connect DFU button
  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connected");
  $("maintenance-drawer").open = true;
  $("maint-reboot-dfu").click();
  await until(() => $("maint-confirm-dialog").hasAttribute("open"), "confirm opened");
  $("maint-confirm-ok").click();
  await until(() => flipper.rebooted === 1, "rebootToDfu sent");
  await until(
    () => $("connect-status").querySelector("button")?.textContent === "Connect DFU",
    "Connect DFU button rendered after Reboot DFU",
  );

  // WebUSB connect event surfaces the DFU detected banner
  listeners.get("connect")?.({ device: fakeUsb.device });
  assert.equal($("dfu-detected-banner").hidden, false);

  // Prepare post-reboot MockFlipper with radioAlive === false so we verify guided radio handoff
  const postDfuFlipper = new MockFlipper(proto, {
    radioAlive: false,
  });

  // Start repair via Connect DFU button
  $("connect-status").querySelector("button").click();
  await until(() => fakeUsb.hasLeft(), "DFU flash + leave completed");

  assert.deepEqual(fakeUsb.erased, [STM32WB55_FLASH_START]);
  assert.equal($("dfu-progress-bar").getAttribute("aria-valuenow"), "100");
  assert.match($("dfu-log").textContent, /SHA-256 verified/);
  assert.match($("log").textContent, /DFU: flash complete/);

  // Simulate Flipper booting into normal OS mode over Web Serial
  returnedPorts = [fakePort(postDfuFlipper)];
  await until(
    () =>
      $("device").hidden === false &&
      /wireless radio stack is stopped/i.test($("install-status").textContent),
    "reconnected after DFU and prompted for .tgz radio recovery",
  );
  assert.equal(
    $("install-status").querySelector("button")?.textContent,
    "Run .tgz update",
    "offers one-click .tgz update action for stopped radio stack",
  );
  assert.equal(
    $("install-status").querySelector("a")?.getAttribute("href"),
    "https://flipperzero.one/update",
    "offers qFlipper fallback link",
  );
  assert.equal($("radio-hint").hidden, false);
  assert.ok($("radio-hint-repair"), "radio-hint links to DFU repair flow");
});

test("/update/ DFU repair aborts before erasing on SHA-256 mismatch and handles unsupported WebUSB / SecurityError gracefully", async () => {
  // 1. Unsupported WebUSB shows clear fallback guidance without crashing
  const { $: $noUsb } = await openPage({ usb: undefined });
  await until(() => $noUsb("release").value === "flpw-test", "no-usb releases loaded");
  $noUsb("repair-dfu").click();
  assert.ok($noUsb("dfu-repair-dialog").hasAttribute("open"));
  assert.equal($noUsb("dfu-start").disabled, true);
  assert.equal($noUsb("dfu-fallback-help").hidden, false);
  assert.match($noUsb("dfu-status").textContent, /does not support WebUSB/i);
  assert.match($noUsb("dfu-fallback-help").textContent, /WinUSB.*udev.*qFlipper/is);

  // 2. WebUSB SecurityError shows driver setup help without crashing
  const { $: $sec } = await openPage({
    releases: [
      {
        tag: "flpw-dfu-test",
        name: "flpw-dfu-test",
        prerelease: false,
        channel: "release",
        date: "2026-12-07T00:00:00Z",
        package: { name: "flipper-z-f7-update-flpw-dfu-test.tgz", size: 1024 },
        dfu: { name: "flipper-z-f7-full-flpw-dfu-test.dfu", size: 4096 },
        hasSums: true,
      },
    ],
    usb: {
      async getDevices() {
        return [];
      },
      async requestDevice() {
        const err = new Error("Access denied");
        err.name = "SecurityError";
        throw err;
      },
    },
  });
  await until(() => $sec("release").value === "flpw-dfu-test", "sec releases loaded");
  $sec("repair-dfu").click();
  $sec("dfu-start").click();
  await until(
    () => /WinUSB/i.test($sec("dfu-status").textContent),
    "SecurityError driver guidance",
  );
  assert.equal($sec("dfu-fallback-help").hidden, false);
  assert.equal($sec("dfu-retry"), null, "duplicate #dfu-retry button is removed");
  assert.equal($sec("dfu-start").textContent, "Retry DFU Repair");
  assert.equal($sec("dfu-start").disabled, false);

  // 3. SHA-256 mismatch aborts BEFORE opening or erasing any flash sector
  const dfuBytes = buildSampleDfuBytes();
  const fakeUsb = createFakeWebUsbDfuDevice();
  const dfuName = "flipper-z-f7-full-flpw-dfu-test.dfu";
  const { $: $badSha } = await openPage({
    releases: [
      {
        tag: "flpw-dfu-test",
        name: "flpw-dfu-test",
        prerelease: false,
        channel: "release",
        date: "2026-12-07T00:00:00Z",
        package: { name: "flipper-z-f7-update-flpw-dfu-test.tgz", size: 1024 },
        dfu: { name: dfuName, size: dfuBytes.length },
        hasSums: true,
      },
    ],
    usb: {
      async getDevices() {
        return [fakeUsb.device];
      },
      async requestDevice() {
        return fakeUsb.device;
      },
    },
    customFetchHandler: (url) => {
      if (url === `/api/download/flpw-dfu-test/${dfuName}`) {
        return new Response(dfuBytes, { headers: { "content-length": String(dfuBytes.length) } });
      }
      if (url === "/api/download/flpw-dfu-test/SHA256SUMS") {
        return new Response(`${"0".repeat(64)}  ${dfuName}\n`);
      }
      return null;
    },
  });
  await until(
    () =>
      $badSha("release").value === "flpw-dfu-test" &&
      $badSha("dfu-detected-banner").hidden === false,
    "known DFU detected and releases loaded",
  );
  $badSha("dfu-detected-action").click();
  await until(
    () => /checksum mismatch/i.test($badSha("dfu-status").textContent),
    "checksum mismatch reported",
  );
  assert.equal(fakeUsb.erased.length, 0, "aborted before erasing any flash sector");
  assert.equal($badSha("dfu-retry"), null, "duplicate #dfu-retry button is removed");
  assert.equal($badSha("dfu-start").textContent, "Retry DFU Repair");
  assert.equal($badSha("dfu-start").disabled, false);
});

test("/update/ first-time DFU reconnect via modal Connect Flipper and Step 2 Connect preserves radio and SD database handoff", async () => {
  const dfuBytes = buildSampleDfuBytes();
  const dfuSha = createHash("sha256").update(dfuBytes).digest("hex");
  const dfuName = "flipper-z-f7-full-flpw-dfu-first.dfu";
  const pkgName = "flipper-z-f7-update-flpw-dfu-first.tgz";
  const releases = [
    {
      tag: "flpw-dfu-first",
      name: "flpw-dfu-first",
      prerelease: false,
      channel: "release",
      date: "2026-12-07T00:00:00Z",
      package: { name: pkgName, size: 1024 },
      dfu: { name: dfuName, size: dfuBytes.length },
      hasSums: true,
    },
  ];
  const customFetchHandler = (url) => {
    if (url === `/api/download/flpw-dfu-first/${dfuName}`) {
      return new Response(dfuBytes, { headers: { "content-length": String(dfuBytes.length) } });
    }
    if (url === "/api/download/flpw-dfu-first/SHA256SUMS") {
      return new Response(`${dfuSha}  ${dfuName}\n`);
    }
    return null;
  };

  // 1. Click "Connect Flipper" inside #dfu-repair-dialog when getPorts() is empty (first-time user)
  {
    const fakeUsb = createFakeWebUsbDfuDevice();
    const { $, proto } = await openPage({
      releases,
      usb: {
        async getDevices() {
          return [];
        },
        async requestDevice() {
          return fakeUsb.device;
        },
      },
      pollConfig: { intervalMs: 25, timeoutMs: 5000 },
      getPorts: () => [],
      requestPort: () => fakePort(new MockFlipper(proto, { radioAlive: false })),
      customFetchHandler,
    });

    await until(() => $("release").value === "flpw-dfu-first", "releases loaded");
    $("repair-dfu").click();
    assert.equal($("dfu-start").textContent, "Connect DFU & Repair");
    $("dfu-start").click();
    await until(() => fakeUsb.hasLeft(), "DFU flash + leave completed");

    await until(
      () => $("dfu-start").textContent === "Connect Flipper" && $("dfu-start").disabled === false,
      "modal primary button switched to enabled Connect Flipper",
    );
    assert.equal($("stop-wait").hidden, false, "background polling runs alongside Connect Flipper");
    assert.equal(
      $("install-status").querySelector("button")?.textContent,
      "Connect Flipper",
      "#install-status also offers Connect Flipper button",
    );

    $("dfu-start").click();
    await until(
      () =>
        $("device").hidden === false &&
        !$("dfu-repair-dialog").hasAttribute("open") &&
        /wireless radio stack is stopped/i.test($("install-status").textContent),
      "Connect Flipper closed modal and triggered radio recovery handoff",
    );
    assert.equal($("install-status").querySelector("button")?.textContent, "Run .tgz update");
  }

  // 2. Manual Step 2 "Connect" after DFU flash preserves databasesPresent === false handoff
  {
    const fakeUsb = createFakeWebUsbDfuDevice();
    const { $, proto } = await openPage({
      releases,
      usb: {
        async getDevices() {
          return [];
        },
        async requestDevice() {
          return fakeUsb.device;
        },
      },
      pollConfig: { intervalMs: 25, timeoutMs: 5000 },
      getPorts: () => [],
      requestPort: () =>
        fakePort(
          new MockFlipper(proto, { radioAlive: true, extFiles: [{ type: 1, name: "apps" }] }),
        ),
      customFetchHandler,
    });

    await until(() => $("release").value === "flpw-dfu-first", "releases loaded 2");
    $("repair-dfu").click();
    $("dfu-start").click();
    await until(
      () => $("dfu-start").textContent === "Connect Flipper" && $("dfu-start").disabled === false,
      "post-DFU wait ready",
    );

    // User closes modal and clicks Step 2 Connect manually
    $("dfu-close").click();
    assert.ok(!$("dfu-repair-dialog").hasAttribute("open"));
    $("connect").click();
    await until(
      () =>
        $("device").hidden === false &&
        /SD card databases are missing/i.test($("install-status").textContent),
      "manual Step 2 Connect triggered missing databases handoff",
    );
    assert.equal($("install-status").querySelector("button")?.textContent, "Run .tgz update");
  }
});

test("/update/ DFU post-reboot timeout guides clicking Connect Flipper before qFlipper Core2 FUS recovery", async () => {
  const dfuBytes = buildSampleDfuBytes();
  const dfuSha = createHash("sha256").update(dfuBytes).digest("hex");
  const dfuName = "flipper-z-f7-full-flpw-dfu-to.dfu";
  const fakeUsb = createFakeWebUsbDfuDevice();

  const { $, proto } = await openPage({
    releases: [
      {
        tag: "flpw-dfu-to",
        name: "flpw-dfu-to",
        prerelease: false,
        channel: "release",
        date: "2026-12-07T00:00:00Z",
        package: { name: "flipper-z-f7-update-flpw-dfu-to.tgz", size: 1024 },
        dfu: { name: dfuName, size: dfuBytes.length },
        hasSums: true,
      },
    ],
    usb: {
      async getDevices() {
        return [];
      },
      async requestDevice() {
        return fakeUsb.device;
      },
    },
    pollConfig: { intervalMs: 10, timeoutMs: 40 },
    getPorts: () => [],
    requestPort: () => fakePort(new MockFlipper(proto, { radioAlive: false })),
    customFetchHandler: (url) => {
      if (url === `/api/download/flpw-dfu-to/${dfuName}`) {
        return new Response(dfuBytes, { headers: { "content-length": String(dfuBytes.length) } });
      }
      if (url === "/api/download/flpw-dfu-to/SHA256SUMS") {
        return new Response(`${dfuSha}  ${dfuName}\n`);
      }
      return null;
    },
  });

  await until(() => $("release").value === "flpw-dfu-to", "releases loaded");
  $("repair-dfu").click();
  $("dfu-start").click();
  await until(
    () => /timed out/i.test($("dfu-status").textContent),
    "post-DFU polling timed out cleanly",
  );

  assert.match(
    $("dfu-status").textContent,
    /on its desktop.*click Connect Flipper.*qFlipper/is,
    "dfu-status guides clicking Connect Flipper on desktop before qFlipper Core2 FUS",
  );
  assert.match(
    $("install-status").textContent,
    /on its desktop.*click Connect Flipper.*qFlipper/is,
    "install-status guides clicking Connect Flipper on desktop before qFlipper Core2 FUS",
  );
  assert.equal($("dfu-start").textContent, "Connect Flipper");
  assert.equal($("dfu-start").disabled, false);
  assert.equal($("install-status").querySelector("button")?.textContent, "Connect Flipper");

  // Clicking Connect Flipper even after timeout still runs the post-DFU handoff
  $("dfu-start").click();
  await until(
    () =>
      !$("dfu-repair-dialog").hasAttribute("open") &&
      /wireless radio stack is stopped/i.test($("install-status").textContent),
    "post-timeout Connect Flipper completes radio handoff",
  );
});

test("/update/ DFU error clears stale dfuSelectedDevice and reopens WebUSB chooser on Retry DFU Repair", async () => {
  const dfuBytes = buildSampleDfuBytes();
  const dfuSha = createHash("sha256").update(dfuBytes).digest("hex");
  const dfuName = "flipper-z-f7-full-flpw-dfu-retry.dfu";

  const staleUsb = createFakeWebUsbDfuDevice();
  staleUsb.device.claimInterface = async () => {
    const err = new Error("Unable to claim interface");
    err.name = "NetworkError";
    throw err;
  };
  const freshUsb = createFakeWebUsbDfuDevice();
  let requestCalls = 0;

  const { $ } = await openPage({
    releases: [
      {
        tag: "flpw-dfu-retry",
        name: "flpw-dfu-retry",
        prerelease: false,
        channel: "release",
        date: "2026-12-07T00:00:00Z",
        package: { name: "flipper-z-f7-update-flpw-dfu-retry.tgz", size: 1024 },
        dfu: { name: dfuName, size: dfuBytes.length },
        hasSums: true,
      },
    ],
    usb: {
      async getDevices() {
        return [staleUsb.device];
      },
      async requestDevice() {
        requestCalls++;
        return freshUsb.device;
      },
    },
    pollConfig: { intervalMs: 50, timeoutMs: 5000 },
    getPorts: () => [],
    customFetchHandler: (url) => {
      if (url === `/api/download/flpw-dfu-retry/${dfuName}`) {
        return new Response(dfuBytes, { headers: { "content-length": String(dfuBytes.length) } });
      }
      if (url === "/api/download/flpw-dfu-retry/SHA256SUMS") {
        return new Response(`${dfuSha}  ${dfuName}\n`);
      }
      return null;
    },
  });

  await until(
    () => $("release").value === "flpw-dfu-retry" && $("dfu-detected-banner").hidden === false,
    "known DFU detected",
  );

  // First attempt uses staleUsb from banner -> fails to claim interface
  $("dfu-detected-action").click();
  await until(
    () => $("dfu-start").textContent === "Retry DFU Repair" && $("dfu-start").disabled === false,
    "error transitions single primary button to Retry DFU Repair",
  );
  assert.equal(requestCalls, 0, "first attempt used detected device without chooser");
  assert.equal(
    $("dfu-repair-dialog").querySelectorAll(".dfu-modal-actions .primary").length,
    1,
    "exactly one primary action button in DFU modal",
  );

  // Retry must reopen WebUSB chooser and use freshUsb instead of staleUsb
  $("dfu-start").click();
  await until(() => freshUsb.hasLeft(), "retry flashed fresh WebUSB device");
  assert.equal(requestCalls, 1, "Retry DFU Repair reopened WebUSB chooser");
});

test("/update/ opening #dfu-repair-dialog from #radio-hint-repair while connected offers inline Reboot into DFU mode", async () => {
  const { $, flipper, proto } = await openPage({
    flipper: undefined,
    usb: {
      async getDevices() {
        return [];
      },
      async requestDevice() {
        return createFakeWebUsbDfuDevice().device;
      },
    },
    requestPort: () => fakePort(new MockFlipper(proto, { radioAlive: false })),
  });

  await until(() => $("release").value === "flpw-test", "releases loaded");
  $("connect").click();
  await until(() => $("radio-hint").hidden === false, "radio-hint visible for corrupt radio");

  $("radio-hint-repair").click();
  assert.ok($("dfu-repair-dialog").hasAttribute("open"), "DFU modal opened");
  assert.equal($("dfu-start").textContent, "Reboot into DFU mode");
  assert.equal($("dfu-start").disabled, false);
  assert.doesNotMatch(
    $("dfu-status").textContent,
    /Device maintenance/i,
    "does not point to blocked Device maintenance drawer",
  );

  // Click inline Reboot into DFU mode -> reboots without closing modal and updates button label
  $("dfu-start").click();
  await until(
    () =>
      $("dfu-start").textContent === "Connect DFU & Repair" &&
      $("dfu-start").disabled === false &&
      $("device").hidden === true,
    "inline Reboot into DFU mode disconnected serial and updated primary button",
  );
  assert.ok(
    $("dfu-repair-dialog").hasAttribute("open"),
    "modal remained open during inline DFU reboot",
  );
  assert.match($("dfu-status").textContent, /rebooted into DFU mode/i);
  assert.equal(flipper.rebooted, null, "used the connected radioAlive=false session");
});

test("/update/ DFU repair preserves focus across busy start, completion, retry, cancel, and post-reboot dismissal", async () => {
  const dfuBytes = buildSampleDfuBytes();
  const dfuSha = createHash("sha256").update(dfuBytes).digest("hex");
  const dfuName = "flipper-z-f7-full-flpw-dfu-focus.dfu";
  const pkgName = "flipper-z-f7-update-flpw-dfu-focus.tgz";

  // 1. Starting from #dfu-start keeps focus on #dfu-start with aria-disabled/aria-busy,
  // blocks re-entrant clicks, transitions #dfu-start to enabled "Connect Flipper" after flash
  // completes while re-enabling #dfu-close, and transfers focus to the #install-status action
  // button on post-reboot radio recovery.
  {
    const fakeUsb = createFakeWebUsbDfuDevice();
    let returnedPorts = [];
    let dfuFetchCount = 0;
    let releaseDownload;
    const downloadGate = new Promise((resolve) => {
      releaseDownload = resolve;
    });

    const { window, $, proto } = await openPage({
      releases: [
        {
          tag: "flpw-dfu-focus",
          name: "flpw-dfu-focus",
          prerelease: false,
          channel: "release",
          date: "2026-12-07T00:00:00Z",
          package: { name: pkgName, size: 1024 },
          dfu: { name: dfuName, size: dfuBytes.length },
          hasSums: true,
        },
      ],
      usb: {
        async getDevices() {
          return [fakeUsb.device];
        },
        async requestDevice() {
          return fakeUsb.device;
        },
      },
      pollConfig: { intervalMs: 20, timeoutMs: 3000 },
      getPorts: () => returnedPorts,
      customFetchHandler: async (url) => {
        if (url === `/api/download/flpw-dfu-focus/${dfuName}`) {
          dfuFetchCount += 1;
          await downloadGate;
          return new Response(dfuBytes, { headers: { "content-length": String(dfuBytes.length) } });
        }
        if (url === "/api/download/flpw-dfu-focus/SHA256SUMS") {
          return new Response(`${dfuSha}  ${dfuName}\n`);
        }
        return null;
      },
    });
    const doc = window.document;
    await until(() => $("release").value === "flpw-dfu-focus", "releases loaded");

    $("repair-dfu").focus();
    $("repair-dfu").click();
    assert.ok($("dfu-repair-dialog").hasAttribute("open"));
    assert.equal($("dfu-start").hasAttribute("aria-busy"), false);
    assert.equal($("dfu-start").hasAttribute("aria-disabled"), false);

    $("dfu-start").focus();
    $("dfu-start").click();
    await until(() => dfuFetchCount === 1, "DFU download started");

    assert.equal(doc.activeElement, $("dfu-start"), "focus stays on #dfu-start while busy");
    assert.equal($("dfu-start").disabled, false, "#dfu-start stays natively enabled while busy");
    assert.equal($("dfu-start").getAttribute("aria-disabled"), "true");
    assert.equal($("dfu-start").getAttribute("aria-busy"), "true");
    assert.equal($("dfu-start").textContent, "Flashing…");
    assert.equal($("dfu-close").disabled, true);

    // Re-entrant click while busy is ignored
    $("dfu-start").click();
    assert.equal(dfuFetchCount, 1, "re-entrant click ignored while busy");

    releaseDownload();
    await until(
      () => fakeUsb.hasLeft() && $("dfu-close").disabled === false,
      "DFU flash finished and #dfu-close re-enabled",
    );

    assert.equal(
      $("dfu-start").disabled,
      false,
      "#dfu-start transitions to enabled Connect Flipper",
    );
    assert.equal($("dfu-start").textContent, "Connect Flipper");
    assert.equal($("dfu-start").hasAttribute("aria-disabled"), false);
    assert.equal($("dfu-start").hasAttribute("aria-busy"), false);
    assert.equal(
      doc.activeElement,
      $("dfu-start"),
      "focus stays on #dfu-start for Connect Flipper",
    );

    // Reconnect with radioAlive === false -> focus moves to "Run .tgz update" button
    const postDfuFlipper = new MockFlipper(proto, { radioAlive: false });
    returnedPorts = [fakePort(postDfuFlipper)];
    await until(
      () =>
        !$("dfu-repair-dialog").hasAttribute("open") &&
        $("install-status").querySelector("button")?.textContent === "Run .tgz update",
      "post-reboot dialog dismissed with radio recovery action",
    );
    assert.equal(
      doc.activeElement,
      $("install-status").querySelector("button"),
      "focus moves to #install-status action button after post-reboot dismissal",
    );
  }

  // 2. Retrying from #dfu-start ("Retry DFU Repair") preserves focus on #dfu-start while busy,
  // and clean post-reboot reconnection transfers focus to #install when a package is ready.
  {
    const fakeUsb = createFakeWebUsbDfuDevice();
    let returnedPorts = [];
    let attempt = 0;
    let releaseRetryDownload;
    const retryDownloadGate = new Promise((resolve) => {
      releaseRetryDownload = resolve;
    });

    const { window, $, proto } = await openPage({
      releases: [
        {
          tag: "flpw-dfu-focus",
          name: "flpw-dfu-focus",
          prerelease: false,
          channel: "release",
          date: "2026-12-07T00:00:00Z",
          package: { name: pkgName, size: 1024 },
          dfu: { name: dfuName, size: dfuBytes.length },
          hasSums: true,
        },
      ],
      usb: {
        async getDevices() {
          return [fakeUsb.device];
        },
        async requestDevice() {
          return fakeUsb.device;
        },
      },
      pollConfig: { intervalMs: 20, timeoutMs: 3000 },
      getPorts: () => returnedPorts,
      customFetchHandler: async (url) => {
        if (url === `/api/download/flpw-dfu-focus/${dfuName}`) {
          attempt += 1;
          if (attempt === 1) {
            return new Response("Server error", { status: 500 });
          }
          if (attempt === 2) await retryDownloadGate;
          return new Response(dfuBytes, { headers: { "content-length": String(dfuBytes.length) } });
        }
        if (url === "/api/download/flpw-dfu-focus/SHA256SUMS") {
          return new Response(`${dfuSha}  ${dfuName}\n`);
        }
        return null;
      },
    });
    const doc = window.document;
    await until(() => $("release").value === "flpw-dfu-focus", "retry releases loaded");

    $("repair-dfu").click();
    $("dfu-start").focus();
    $("dfu-start").click();
    await until(
      () =>
        $("dfu-start").textContent === "Retry DFU Repair" &&
        $("dfu-start").disabled === false &&
        !$("dfu-start").hasAttribute("aria-busy"),
      "first attempt failed and switched #dfu-start to Retry DFU Repair",
    );
    assert.equal($("dfu-start").hasAttribute("aria-busy"), false);
    assert.equal($("dfu-start").hasAttribute("aria-disabled"), false);
    assert.equal($("dfu-start").disabled, false);
    assert.equal(doc.activeElement, $("dfu-start"), "focus stays on #dfu-start in retry phase");

    // Click #dfu-start in retry phase -> stays focused with aria-busy/aria-disabled while flashing
    $("dfu-start").click();
    await until(() => attempt === 2, "retry download started");
    assert.equal(doc.activeElement, $("dfu-start"), "focus stays on #dfu-start during retry flash");
    assert.equal($("dfu-start").getAttribute("aria-busy"), "true");
    assert.equal($("dfu-start").getAttribute("aria-disabled"), "true");

    releaseRetryDownload();
    await until(
      () => fakeUsb.hasLeft() && $("dfu-close").disabled === false,
      "retry DFU flash completed",
    );
    assert.equal($("dfu-start").textContent, "Connect Flipper");
    assert.equal(doc.activeElement, $("dfu-start"));

    // Clean reconnect with package ready -> focus moves to #install
    const postDfuFlipper = new MockFlipper(proto);
    returnedPorts = [fakePort(postDfuFlipper)];
    await until(
      () =>
        !$("dfu-repair-dialog").hasAttribute("open") &&
        /DFU repair complete\./.test($("install-status").textContent),
      "reconnected cleanly after DFU retry",
    );
    assert.equal(
      doc.activeElement,
      $("install"),
      "focus moves to #install after clean post-reboot dismissal",
    );
  }

  // 3. Cancelling WebUSB picker from retry phase keeps focus on #dfu-start instead of document.body.
  {
    let requestCount = 0;
    const { window, $ } = await openPage({
      releases: [
        {
          tag: "flpw-dfu-focus",
          name: "flpw-dfu-focus",
          prerelease: false,
          channel: "release",
          date: "2026-12-07T00:00:00Z",
          package: { name: pkgName, size: 1024 },
          dfu: { name: dfuName, size: dfuBytes.length },
          hasSums: true,
        },
      ],
      usb: {
        async getDevices() {
          return [];
        },
        async requestDevice() {
          requestCount += 1;
          const err = new Error(requestCount === 1 ? "Access denied" : "No device selected");
          err.name = requestCount === 1 ? "SecurityError" : "NotFoundError";
          throw err;
        },
      },
    });
    const doc = window.document;
    await until(() => $("release").value === "flpw-dfu-focus", "cancel releases loaded");

    $("repair-dfu").click();
    $("dfu-start").focus();
    $("dfu-start").click();
    await until(
      () => $("dfu-start").textContent === "Retry DFU Repair",
      "SecurityError switches #dfu-start to Retry DFU Repair",
    );

    $("dfu-start").focus();
    $("dfu-start").click();
    await until(
      () => requestCount === 2 && $("dfu-start").textContent === "Connect DFU & Repair",
      "retry cancelled",
    );
    assert.equal(
      doc.activeElement,
      $("dfu-start"),
      "cancelling picker from retry keeps focus on #dfu-start",
    );
  }

  // 4. Clean post-reboot dismissal falls back to #repair-dfu when #install is disabled,
  // and manually closing #dfu-repair-dialog before reconnection does not steal focus.
  {
    const fakeUsb = createFakeWebUsbDfuDevice();
    let returnedPorts = [];
    const { window, $, proto } = await openPage({
      releases: [
        {
          tag: "flpw-dfu-focus",
          name: "flpw-dfu-focus",
          prerelease: false,
          channel: "release",
          date: "2026-12-07T00:00:00Z",
          package: { name: pkgName, size: 1024 },
          dfu: { name: dfuName, size: dfuBytes.length },
          hasSums: true,
        },
      ],
      usb: {
        async getDevices() {
          return [fakeUsb.device];
        },
        async requestDevice() {
          return fakeUsb.device;
        },
      },
      pollConfig: { intervalMs: 20, timeoutMs: 3000 },
      getPorts: () => returnedPorts,
      customFetchHandler: (url) => {
        if (url === `/api/download/flpw-dfu-focus/${dfuName}`) {
          return new Response(dfuBytes, { headers: { "content-length": String(dfuBytes.length) } });
        }
        if (url === "/api/download/flpw-dfu-focus/SHA256SUMS") {
          return new Response(`${dfuSha}  ${dfuName}\n`);
        }
        return null;
      },
    });
    const doc = window.document;
    await until(() => $("release").value === "flpw-dfu-focus", "no-pkg releases loaded");

    // Switch to local file source with no file selected so #install stays disabled
    const fileRadio = doc.querySelector('input[name="source"][value="file"]');
    fileRadio.checked = true;
    fileRadio.dispatchEvent(new window.Event("change", { bubbles: true }));

    $("repair-dfu").click();
    $("dfu-start").focus();
    $("dfu-start").click();
    await until(
      () => fakeUsb.hasLeft() && $("dfu-close").disabled === false,
      "no-pkg DFU flash completed",
    );
    assert.equal(doc.activeElement, $("dfu-start"));

    const postDfuFlipper = new MockFlipper(proto);
    returnedPorts = [fakePort(postDfuFlipper)];
    await until(
      () =>
        !$("dfu-repair-dialog").hasAttribute("open") &&
        /DFU repair complete\./.test($("install-status").textContent),
      "no-pkg reconnected after DFU",
    );
    assert.equal($("install").disabled, true, "#install remains disabled with no .tgz package");
    assert.equal(
      doc.activeElement,
      $("repair-dfu"),
      "focus falls back to #repair-dfu when #install is disabled",
    );
  }

  // 5. Clicking modal "Connect Flipper" transfers focus to #install after post-DFU handoff.
  {
    const fakeUsb = createFakeWebUsbDfuDevice();
    let serialFlipper = null;
    const { window, $, proto } = await openPage({
      releases: [
        {
          tag: "flpw-dfu-focus",
          name: "flpw-dfu-focus",
          prerelease: false,
          channel: "release",
          date: "2026-12-07T00:00:00Z",
          package: { name: pkgName, size: 1024 },
          dfu: { name: dfuName, size: dfuBytes.length },
          hasSums: true,
        },
      ],
      usb: {
        async getDevices() {
          return [fakeUsb.device];
        },
        async requestDevice() {
          return fakeUsb.device;
        },
      },
      pollConfig: { intervalMs: 5000, timeoutMs: 20000 },
      getPorts: () => [],
      requestPort: async () => fakePort(serialFlipper),
      customFetchHandler: (url) => {
        if (url === `/api/download/flpw-dfu-focus/${dfuName}`) {
          return new Response(dfuBytes, { headers: { "content-length": String(dfuBytes.length) } });
        }
        if (url === "/api/download/flpw-dfu-focus/SHA256SUMS") {
          return new Response(`${dfuSha}  ${dfuName}\n`);
        }
        return null;
      },
    });
    const doc = window.document;
    await until(() => $("release").value === "flpw-dfu-focus", "manual-connect releases loaded");

    $("repair-dfu").click();
    $("dfu-start").focus();
    $("dfu-start").click();
    await until(
      () => fakeUsb.hasLeft() && $("dfu-start").textContent === "Connect Flipper",
      "manual-connect DFU flash completed",
    );
    assert.equal(doc.activeElement, $("dfu-start"));

    serialFlipper = new MockFlipper(proto);
    $("dfu-start").click();
    await until(
      () =>
        !$("dfu-repair-dialog").hasAttribute("open") &&
        /DFU repair complete\./.test($("install-status").textContent) &&
        $("install").disabled === false,
      "manual Connect Flipper completed post-DFU handoff",
    );
    assert.equal(
      doc.activeElement,
      $("install"),
      "focus moves to #install after manual Connect Flipper handoff",
    );
  }

  {
    const fakeUsb = createFakeWebUsbDfuDevice();
    let returnedPorts = [];
    const { window, $, proto } = await openPage({
      releases: [
        {
          tag: "flpw-dfu-focus",
          name: "flpw-dfu-focus",
          prerelease: false,
          channel: "release",
          date: "2026-12-07T00:00:00Z",
          package: { name: pkgName, size: 1024 },
          dfu: { name: dfuName, size: dfuBytes.length },
          hasSums: true,
        },
      ],
      usb: {
        async getDevices() {
          return [fakeUsb.device];
        },
        async requestDevice() {
          return fakeUsb.device;
        },
      },
      pollConfig: { intervalMs: 20, timeoutMs: 3000 },
      getPorts: () => returnedPorts,
      customFetchHandler: (url) => {
        if (url === `/api/download/flpw-dfu-focus/${dfuName}`) {
          return new Response(dfuBytes, { headers: { "content-length": String(dfuBytes.length) } });
        }
        if (url === "/api/download/flpw-dfu-focus/SHA256SUMS") {
          return new Response(`${dfuSha}  ${dfuName}\n`);
        }
        return null;
      },
    });
    const doc = window.document;
    await until(() => $("release").value === "flpw-dfu-focus", "manual-close releases loaded");

    $("repair-dfu").click();
    $("dfu-start").focus();
    $("dfu-start").click();
    await until(
      () => fakeUsb.hasLeft() && $("dfu-close").disabled === false,
      "manual-close DFU flash completed",
    );

    // User manually closes the dialog and focuses another control before reboot reconnects
    $("dfu-close").click();
    assert.equal($("dfu-repair-dialog").hasAttribute("open"), false);
    $("release").focus();
    assert.equal(doc.activeElement, $("release"));

    const postDfuFlipper = new MockFlipper(proto);
    returnedPorts = [fakePort(postDfuFlipper)];
    await until(
      () => /DFU repair complete\./.test($("install-status").textContent),
      "reconnected after manual dialog close",
    );
    assert.equal(
      doc.activeElement,
      $("release"),
      "post-reboot reconnection does not steal focus after manual dialog dismissal",
    );
  }
});

test("desktop Web Serial ?url= hides #release-pick, shows custom URL panel, resets in one click, and clears on local file switch", async () => {
  const tgz = samplePackage();
  const customUrl = "https://example.com/my-custom-fw.tgz";
  const { window, $, fetches } = await openPage({
    query: `?url=${encodeURIComponent(customUrl)}`,
    customFetchHandler: async (reqUrl) => {
      if (reqUrl === customUrl) {
        return new Response(tgz, { headers: { "content-length": String(tgz.length) } });
      }
      return null;
    },
  });
  const doc = window.document;

  await until(
    () =>
      $("package-status").className.includes("warn") &&
      $("package-status").textContent.includes(customUrl),
    "custom URL package prepared",
  );
  assert.equal($("release-pick").hidden, true, "#release-pick hidden during custom URL mode");
  assert.equal($("file-pick").hidden, true, "#file-pick hidden during custom URL mode");
  assert.equal($("custom-url-pick").hidden, false, "#custom-url-pick visible");
  assert.equal($("custom-url-name").textContent, "my-custom-fw.tgz");
  assert.equal($("custom-url-value").textContent, customUrl);
  assert.equal($("custom-url-notice").hidden, false);
  assert.match($("custom-url-notice").textContent, /Unverified source/);
  assert.equal(
    doc.querySelector('input[name="source"]:checked')?.value,
    "url",
    "Custom URL source radio is checked",
  );
  assert.ok(fetches.includes(customUrl), "Web Serial browser fetches custom URL package");

  // Clicking Use an official release clears ?url=, restores #release-pick, and moves focus cleanly.
  $("custom-url-reset").focus();
  $("custom-url-reset").click();
  await until(
    () =>
      $("release-pick").hidden === false &&
      /downloaded and checked when you press Install/.test($("package-status").textContent),
    "reset to official release",
  );
  assert.equal($("custom-url-pick").hidden, true);
  assert.equal($("source-url-option"), null, "Custom URL radio removed after reset");
  assert.equal(doc.querySelector('input[name="source"]:checked')?.value, "release");
  assert.equal(new URLSearchParams(window.location.search).get("url"), null);
  assert.equal(doc.activeElement, $("release"), "focus moves to #release after reset");

  // Switching from Custom URL to local file radio clears ?url= and hides custom URL card.
  const fileSwitch = await openPage({
    query: `?url=${encodeURIComponent(customUrl)}`,
    customFetchHandler: async (reqUrl) => (reqUrl === customUrl ? new Response(tgz) : null),
  });
  await until(
    () => fileSwitch.$("package-status").textContent.includes(customUrl),
    "custom URL ready before local file switch",
  );
  const fileRadio = fileSwitch.window.document.querySelector('input[name="source"][value="file"]');
  fileRadio.checked = true;
  fileRadio.dispatchEvent(new fileSwitch.window.Event("change"));
  assert.equal(fileSwitch.$("custom-url-pick").hidden, true);
  assert.equal(fileSwitch.$("release-pick").hidden, true);
  assert.equal(fileSwitch.$("file-pick").hidden, false);
  assert.equal(new URLSearchParams(fileSwitch.window.location.search).get("url"), null);
});

test("desktop Web Serial ?url= download failure shows Retry and Use an official release actions", async () => {
  const customUrl = "https://example.com/missing-custom.tgz";
  const { window, $ } = await openPage({
    query: `?url=${encodeURIComponent(customUrl)}`,
    customFetchHandler: async (reqUrl) => {
      if (reqUrl === customUrl) return new Response("Not Found", { status: 404 });
      return null;
    },
  });

  await until(() => $("package-status").className.includes("bad"), "404 error shown");
  const buttons = [...$("package-status").querySelectorAll("button")];
  assert.deepEqual(
    buttons.map((b) => b.textContent),
    ["Retry", "Use an official release"],
  );
  buttons[1].focus();
  buttons[1].click();
  await until(
    () =>
      $("release-pick").hidden === false &&
      /downloaded and checked when you press Install/.test($("package-status").textContent),
    "recovered to official release from inline error action",
  );
  assert.equal($("custom-url-pick").hidden, true);
  assert.equal(new URLSearchParams(window.location.search).get("url"), null);
});

test("non-Web-Serial mobile and desktop browsers skip .tgz fetch for valid ?url=, wire Step 2 fallback links to custom URL, and reset cleanly", async () => {
  const customUrl = "https://example.com/custom.tgz";

  // Mobile client (Android Chrome without Web Serial).
  {
    const { window, $, fetches } = await openPage({
      serial: false,
      userAgent:
        "Mozilla/5.0 (Linux; Android 14; Pixel 8) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Mobile Safari/537.36",
      query: `?url=${encodeURIComponent(customUrl)}`,
    });
    await until(() => $("release").value === "flpw-test", "releases loaded on mobile");

    assert.ok(!fetches.includes(customUrl), "mobile browser performs zero .tgz fetches on load");
    assert.equal($("release-pick").hidden, true);
    assert.equal($("custom-url-pick").hidden, false);
    assert.equal($("custom-url-name").textContent, "custom.tgz");
    assert.equal($("custom-url-value").textContent, customUrl);
    assert.equal($("step-bluetooth").hidden, false);
    assert.match($("bluetooth-note").textContent, /custom package/i);
    assert.equal(
      $("mobile-install-link").getAttribute("href"),
      `https://lab.flipper.net/?url=${encodeURIComponent(customUrl)}&channel=custom&version=custom.tgz`,
    );
    assert.equal($("mobile-install-link").getAttribute("aria-disabled"), null);
    assert.equal($("mobile-download-link").getAttribute("href"), customUrl);
    assert.equal($("mobile-download-link").getAttribute("download"), "custom.tgz");
    assert.equal($("mobile-download-link").getAttribute("aria-disabled"), null);

    // One-click reset restores official release links and copy.
    $("custom-url-reset").click();
    assert.equal($("release-pick").hidden, false);
    assert.equal($("custom-url-pick").hidden, true);
    assert.equal(new URLSearchParams(window.location.search).get("url"), null);
    const expectedOfficial =
      "https://flipware-fw.dev/api/download/flpw-test/flipper-z-f7-update-flpw-test.tgz";
    assert.equal(
      $("mobile-install-link").getAttribute("href"),
      `https://lab.flipper.net/?url=${encodeURIComponent(expectedOfficial)}&channel=release&version=flpw-test`,
    );
    assert.equal($("mobile-download-link").getAttribute("href"), expectedOfficial);
    assert.match($("bluetooth-note").textContent, /start the update/i);
  }

  // Non-USB desktop client (Firefox).
  {
    const { window, $, fetches } = await openPage({
      serial: false,
      userAgent: "Mozilla/5.0 (X11; Linux x86_64; rv:133.0) Gecko/20100101 Firefox/133.0",
      maxTouchPoints: 0,
      query: `?url=${encodeURIComponent(customUrl)}`,
    });
    await until(() => $("release").value === "flpw-test", "releases loaded on Firefox");

    assert.ok(!fetches.includes(customUrl), "Firefox performs zero .tgz fetches on load");
    assert.equal($("release-pick").hidden, true);
    assert.equal($("custom-url-pick").hidden, false);
    assert.equal($("step-desktop-fallback").hidden, false);
    assert.match($("desktop-fallback-note").textContent, /custom package/i);
    assert.equal($("desktop-download-link").getAttribute("href"), customUrl);
    assert.equal($("desktop-download-link").getAttribute("download"), "custom.tgz");
    assert.equal($("desktop-download-link").getAttribute("aria-disabled"), null);

    $("custom-url-reset").click();
    assert.equal($("release-pick").hidden, false);
    assert.equal($("custom-url-pick").hidden, true);
    assert.equal(new URLSearchParams(window.location.search).get("url"), null);
    assert.equal(
      $("desktop-download-link").getAttribute("href"),
      "https://flipware-fw.dev/api/download/flpw-test/flipper-z-f7-update-flpw-test.tgz",
    );
    assert.match($("desktop-fallback-note").textContent, /selected release package/i);
  }
});

test("invalid or non-HTTPS ?url= on non-Web-Serial browsers disables Step 2 fallback links and omits local-upload instructions", async () => {
  const badUrl = "http://insecure.example/fw.tgz";
  const { window, $, fetches } = await openPage({
    serial: false,
    userAgent:
      "Mozilla/5.0 (Linux; Android 14; Pixel 8) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Mobile Safari/537.36",
    query: `?url=${encodeURIComponent(badUrl)}`,
  });

  await until(() => $("package-status").className.includes("bad"), "invalid URL error shown");
  assert.ok(!fetches.includes(badUrl), "must not fetch invalid URL");
  assert.equal($("release-pick").hidden, true);
  assert.equal($("custom-url-pick").hidden, false);
  assert.equal($("custom-url-value").textContent, badUrl);
  assert.equal($("custom-url-notice").hidden, true);
  assert.match($("package-status").textContent, /HTTPS/i);
  assert.doesNotMatch(
    $("package-status").textContent,
    /upload|local \.tgz/i,
    "non-USB error must not suggest local file upload",
  );

  for (const id of ["mobile-install-link", "mobile-download-link", "desktop-download-link"]) {
    assert.equal($(id).getAttribute("href"), null, `${id} has no href when custom URL is invalid`);
    assert.equal($(id).getAttribute("aria-disabled"), "true", `${id} is aria-disabled`);
    assert.equal($(id).getAttribute("tabindex"), "-1", `${id} has tabindex -1`);
  }

  // Clicking Use an official release re-enables Step 2 fallback links.
  $("custom-url-reset").click();
  await until(() => $("release-pick").hidden === false, "restored official release");
  assert.equal(new URLSearchParams(window.location.search).get("url"), null);
  assert.equal($("mobile-install-link").getAttribute("aria-disabled"), null);
  assert.equal($("mobile-download-link").getAttribute("aria-disabled"), null);
  assert.equal($("desktop-download-link").getAttribute("aria-disabled"), null);
});

test("/update/ Device Info modal renders grouped RPC fields, copies formatted text, and restores focus on close", async () => {
  let copiedText = "";
  const { window, $ } = await openPage({
    flipperOpts: {
      hardwareModel: "Flipper Zero",
      hardwareUid: "0123456789ABCDEF0123456789ABCDEF",
      hardwareVer: "12",
      target: "7",
      hardwareBody: "9",
      hardwareConnect: "6",
      region: "2",
      hardwareRegionProvisioned: "US",
      firmwareOrigin: "Flipware",
      firmwareVersion: "flpw-1.2.3",
      firmwareBranch: "dev",
      firmwareCommit: "abc1234def",
      firmwareCommitDirty: "false",
      firmwareOriginGit: "https://github.com/calvingunther66/Flipware.git",
      firmwareApiMajor: "88",
      firmwareApiMinor: "3",
      protoMajor: 0,
      protoMinor: 25,
      extraDeviceInfo: {
        radio_ble_mac: "AABBCCDDEEFF",
        enclave_valid: "true",
        system_debug: "1",
        custom_vendor_flag: "enabled",
      },
    },
    clipboard: {
      async writeText(text) {
        copiedText = text;
      },
    },
  });
  const doc = window.document;
  await until(() => $("release").value === "flpw-test", "releases loaded");

  assert.equal($("device-info-open").disabled, true, "#device-info-open starts disabled");
  assert.equal($("device-info-open").dataset.focusKey, "update:device-info-open");

  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connected");
  assert.equal($("device-info-open").disabled, false, "#device-info-open enabled after connect");

  // Existing eight-row summary remains compact and unchanged
  assert.equal(
    $("device").querySelectorAll(":scope > dl.device-meta > .meta-row").length,
    8,
    "sidebar device-meta keeps 8 summary rows",
  );

  // Open Device Info modal
  $("device-info-open").focus();
  $("device-info-open").click();
  const dialog = $("device-info-dialog");
  assert.ok(dialog.open || dialog.hasAttribute("open"), "Device Info dialog opens");
  assert.equal(dialog.getAttribute("aria-labelledby"), "device-info-title");

  // Verify grouped sections and values
  const sections = [...$("device-info-body").querySelectorAll(".device-info-section")];
  const sectionTitles = sections.map(
    (s) => s.querySelector(".device-info-section-title").textContent,
  );
  assert.deepEqual(sectionTitles, ["Hardware", "Firmware", "Radio Stack", "System", "Other"]);

  const rowsBySection = Object.fromEntries(
    sections.map((s) => [
      s.querySelector(".device-info-section-title").textContent,
      Object.fromEntries(
        [...s.querySelectorAll(".meta-row")].map((row) => [
          row.querySelector("dt").textContent.replace(/:$/, ""),
          row.querySelector("dd").textContent,
        ]),
      ),
    ]),
  );

  assert.equal(rowsBySection.Hardware.UID, "0123456789ABCDEF0123456789ABCDEF");
  assert.equal(rowsBySection.Hardware["Hardware revision"], "12.7.9.6");
  assert.equal(rowsBySection.Hardware.Region, "2");
  assert.equal(rowsBySection.Hardware["Region provisioned"], "US");

  assert.equal(rowsBySection.Firmware.Commit, "abc1234def");
  assert.equal(rowsBySection.Firmware["Commit dirty"], "false");
  assert.equal(rowsBySection.Firmware.Branch, "dev");
  assert.equal(rowsBySection.Firmware["API version"], "88.3");
  assert.equal(
    rowsBySection.Firmware["Origin Git"],
    "https://github.com/calvingunther66/Flipware.git",
  );

  assert.equal(rowsBySection["Radio Stack"]["BLE MAC"], "AABBCCDDEEFF");
  assert.equal(rowsBySection["Radio Stack"]["Stack version"], "1.20.0");

  assert.equal(rowsBySection.System["Protobuf version"], "0.25");
  assert.equal(rowsBySection.System["Enclave valid"], "true");
  assert.equal(rowsBySection.System.Debug, "1");

  assert.equal(rowsBySection.Other.custom_vendor_flag, "enabled");

  // Copy all writes formatted key: value lines and updates status
  $("device-info-copy").click();
  await until(() => copiedText.length > 0, "clipboard written");
  assert.match(copiedText, /UID: 0123456789ABCDEF0123456789ABCDEF/);
  assert.match(copiedText, /Hardware revision: 12\.7\.9\.6/);
  assert.match(copiedText, /Commit: abc1234def/);
  assert.match(copiedText, /API version: 88\.3/);
  assert.match(copiedText, /Protobuf version: 0\.25/);
  assert.match(copiedText, /custom_vendor_flag: enabled/);
  assert.equal($("device-info-copy").textContent, "Copied");
  assert.equal($("device-info-copy-status").textContent, "Device info copied.");

  // Escape (cancel event) closes dialog and restores focus to #device-info-open
  $("device-info-copy").focus();
  dialog.dispatchEvent(new window.Event("cancel", { cancelable: true }));
  assert.ok(!dialog.open && !dialog.hasAttribute("open"), "dialog closes on cancel");
  assert.equal(doc.activeElement, $("device-info-open"), "focus returns to #device-info-open");

  // Re-open and close via Close button
  $("device-info-open").click();
  assert.ok(dialog.open || dialog.hasAttribute("open"), "dialog re-opens");
  assert.equal($("device-info-copy-status").textContent, "", "copy status resets on re-open");
  $("device-info-close").focus();
  $("device-info-close").click();
  assert.ok(!dialog.open && !dialog.hasAttribute("open"), "dialog closes on Close button");
  assert.equal(doc.activeElement, $("device-info-open"), "focus returns to #device-info-open");
});

test("/update/ Device Info modal handles missing fields and unavailable clipboard gracefully", async () => {
  const { $ } = await openPage({
    flipperOpts: {
      protobufVersion: null,
      target: "7",
      region: "0",
      firmwareBuildDate: "",
    },
    clipboard: undefined,
  });
  await until(() => $("release").value === "flpw-test", "releases loaded");

  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connected");

  $("device-info-open").click();
  const dialog = $("device-info-dialog");
  assert.ok(dialog.open || dialog.hasAttribute("open"), "dialog opens for older firmware");

  const bodyText = $("device-info-body").textContent;
  assert.ok(!bodyText.includes("undefined"), "no undefined strings rendered");
  assert.ok(!bodyText.includes("null"), "no null strings rendered");
  assert.ok(!bodyText.includes(".."), "no broken dotted revision strings rendered");
  assert.ok(!bodyText.includes(".7"), "no leading dot on incomplete revision");

  const sectionTitles = [
    ...$("device-info-body").querySelectorAll(".device-info-section-title"),
  ].map((el) => el.textContent);
  assert.ok(!sectionTitles.includes("Other"), "empty Other section is omitted");
  assert.ok(bodyText.includes("Hardware target:7"), "individual hardware_target shown cleanly");
  assert.ok(
    bodyText.includes("Protobuf version:Unavailable"),
    "missing protobufVersion shows Unavailable",
  );

  // Missing navigator.clipboard shows polite fallback status without throwing
  $("device-info-copy").click();
  await until(
    () => $("device-info-copy-status").textContent.includes("Clipboard unavailable"),
    "clipboard fallback status set",
  );
  assert.equal($("device-info-copy").textContent, "Copy all");
});

test("/update/ Device Info modal auto-closes when Flipper disconnects unexpectedly", async () => {
  const { window, $, getPort } = await openPage();
  const doc = window.document;
  await until(() => $("release").value === "flpw-test", "releases loaded");

  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connected");

  $("device-info-open").focus();
  $("device-info-open").click();
  const dialog = $("device-info-dialog");
  assert.ok(dialog.open || dialog.hasAttribute("open"), "dialog opens before disconnect");
  $("device-info-close").focus();

  getPort().disconnect();
  await until(() => $("device").hidden === true, "device hidden on disconnect");
  assert.ok(
    !dialog.open && !dialog.hasAttribute("open"),
    "Device Info dialog closes on disconnect",
  );
  assert.equal($("device-info-open").disabled, true, "#device-info-open disabled on disconnect");
  assert.equal(doc.activeElement, $("connect"), "focus moves safely to #connect on disconnect");
});

test("/update/ #maint-confirm-dialog preserves primary+btn-danger, traps Tab, dismisses on Escape/backdrop, and cancels on disconnect", async () => {
  const { window, $, flipper, getPort } = await openPage();
  const doc = window.document;
  await until(() => $("release").value === "flpw-test", "releases loaded");

  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connected");
  $("maintenance-drawer").open = true;

  // 1. Open DFU confirm -> preserves .primary.btn-danger, focuses Cancel, traps Tab, dismisses on Escape
  $("maint-reboot-dfu").focus();
  $("maint-reboot-dfu").click();
  await until(() => $("maint-confirm-dialog").hasAttribute("open"), "DFU confirm opened");
  assert.equal($("maint-confirm-ok").classList.contains("primary"), true);
  assert.equal($("maint-confirm-ok").classList.contains("btn-danger"), true);
  assert.equal(doc.activeElement, $("maint-confirm-cancel"), "Cancel receives initial focus");

  const shiftTab = new window.KeyboardEvent("keydown", {
    key: "Tab",
    shiftKey: true,
    bubbles: true,
    cancelable: true,
  });
  $("maint-confirm-dialog").dispatchEvent(shiftTab);
  assert.equal(shiftTab.defaultPrevented, true);
  assert.equal(doc.activeElement, $("maint-confirm-ok"));

  const fwdTab = new window.KeyboardEvent("keydown", {
    key: "Tab",
    bubbles: true,
    cancelable: true,
  });
  $("maint-confirm-dialog").dispatchEvent(fwdTab);
  assert.equal(fwdTab.defaultPrevented, true);
  assert.equal(doc.activeElement, $("maint-confirm-cancel"));

  $("maint-confirm-dialog").dispatchEvent(
    new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true, cancelable: true }),
  );
  assert.equal($("maint-confirm-dialog").hasAttribute("open"), false);
  assert.equal(doc.activeElement, $("maint-reboot-dfu"));
  assert.equal(flipper.rebooted, null);

  // 2. Backdrop click dismisses and restores focus
  $("maint-reboot-dfu").focus();
  $("maint-reboot-dfu").click();
  await until(() => $("maint-confirm-dialog").hasAttribute("open"), "DFU confirm reopened");
  $("maint-confirm-dialog").dispatchEvent(new window.MouseEvent("click", { bubbles: true }));
  assert.equal($("maint-confirm-dialog").hasAttribute("open"), false);
  assert.equal(doc.activeElement, $("maint-reboot-dfu"));

  // 3. Disconnect while dialog is open calls .cancel(): closes dialog, resolves false, detaches listeners
  $("maint-reboot-dfu").focus();
  $("maint-reboot-dfu").click();
  await until(() => $("maint-confirm-dialog").hasAttribute("open"), "DFU confirm opened 3");
  getPort().disconnect();
  await until(() => $("device").hidden === true, "device hidden on disconnect");
  assert.equal($("maint-confirm-dialog").hasAttribute("open"), false);
  assert.equal(flipper.rebooted, null, "disconnect cancels pending confirmation without rebooting");
  // Clicking OK after disconnect must be a no-op (listeners detached)
  $("maint-confirm-ok").click();
  assert.equal(flipper.rebooted, null);
});

test("/update/ #connect stays focusable with aria-disabled and aria-busy across connecting, cancel, error, and manualDisconnect, and ignores re-entrant clicks", async () => {
  let requestPortCalls = 0;
  let openRelease = null;
  let closeRelease = null;
  let closeCalls = 0;
  let mode = "cancel";

  const proto = await loadProto();
  const baseFlipper = new MockFlipper(proto);

  function makeControlledPort() {
    const base = fakePort(baseFlipper);
    const origOpen = base.open.bind(base);
    const origClose = base.close.bind(base);
    base.open = async (...args) => {
      if (mode === "open-error") {
        await new Promise((resolve) => {
          openRelease = resolve;
        });
        throw Object.assign(new Error("Port busy"), { name: "NetworkError" });
      }
      return origOpen(...args);
    };
    base.close = async (...args) => {
      closeCalls++;
      if (mode === "defer-close") {
        await new Promise((resolve) => {
          closeRelease = resolve;
        });
      }
      return origClose(...args);
    };
    return base;
  }

  const { window, $ } = await openPage({
    requestPort: async () => {
      requestPortCalls++;
      if (mode === "cancel") {
        throw Object.assign(new Error("No port selected"), { name: "NotFoundError" });
      }
      return makeControlledPort();
    },
  });
  const doc = window.document;
  await until(() => $("release").value === "flpw-test", "releases loaded");

  const connectBtn = $("connect");

  // 1. Canceling the Web Serial picker keeps focus on #connect with idle attributes.
  connectBtn.focus();
  assert.equal(doc.activeElement, connectBtn);
  connectBtn.click();
  await until(() => requestPortCalls === 1, "picker requested");
  await new Promise((r) => setTimeout(r, 20));
  assert.equal(doc.activeElement, connectBtn);
  assert.equal(connectBtn.disabled, false);
  assert.equal(connectBtn.getAttribute("aria-disabled"), null);
  assert.equal(connectBtn.getAttribute("aria-busy"), null);

  // 2. During connecting: focus stays on #connect, ARIA busy/disabled are set, duplicate clicks are ignored, and error restores idle state.
  mode = "open-error";
  connectBtn.focus();
  connectBtn.click();
  await until(() => connectBtn.getAttribute("aria-busy") === "true", "connecting busy state");
  assert.equal(
    doc.activeElement,
    connectBtn,
    "focus must not drop to document.body while connecting",
  );
  assert.equal(connectBtn.disabled, false);
  assert.equal(connectBtn.getAttribute("aria-disabled"), "true");
  assert.equal(connectBtn.getAttribute("aria-busy"), "true");
  assert.equal($("connect-status").textContent, "Connecting…");

  // Duplicate click while busy must be ignored.
  connectBtn.click();
  assert.equal(requestPortCalls, 2, "re-entrant click during connecting must be ignored");

  openRelease();
  await until(() => connectBtn.getAttribute("aria-busy") === null, "connecting error settled");
  assert.equal(doc.activeElement, connectBtn, "focus remains on #connect after connect failure");
  assert.equal(connectBtn.disabled, false);
  assert.equal(connectBtn.getAttribute("aria-disabled"), null);
  assert.equal(connectBtn.getAttribute("aria-busy"), null);
  assert.match($("connect-status").textContent, /busy or disconnected/i);

  // 3. Connect successfully, then manualDisconnect keeps focus on #connect with busy/disabled attributes and ignores duplicate clicks.
  mode = "defer-close";
  connectBtn.focus();
  connectBtn.click();
  await until(() => $("connect-status").textContent === "Connected.", "connected");
  assert.equal(connectBtn.textContent, "Disconnect");

  connectBtn.focus();
  assert.equal(doc.activeElement, connectBtn);
  connectBtn.click();
  await until(() => connectBtn.getAttribute("aria-busy") === "true", "disconnect busy state");
  assert.equal(
    doc.activeElement,
    connectBtn,
    "focus must not drop to document.body during manualDisconnect",
  );
  assert.equal(connectBtn.disabled, false);
  assert.equal(connectBtn.getAttribute("aria-disabled"), "true");
  assert.equal(connectBtn.getAttribute("aria-busy"), "true");

  // Duplicate click while disconnecting must be ignored.
  connectBtn.click();
  await until(() => closeCalls > 0, "port close started");
  await new Promise((r) => setTimeout(r, 10));
  assert.equal(closeCalls, 1, "re-entrant click during manualDisconnect must be ignored");

  closeRelease();
  await until(() => $("connect-status").textContent === "Disconnected.", "manual disconnect done");
  assert.equal(doc.activeElement, connectBtn, "focus stays on #connect after manualDisconnect");
  assert.equal(connectBtn.disabled, false);
  assert.equal(connectBtn.getAttribute("aria-disabled"), null);
  assert.equal(connectBtn.getAttribute("aria-busy"), null);
});

test("/update/ #recheck-sd, #maint-backup, and #install preserve focus with aria-disabled/aria-busy during busy states and block duplicate clicks", async () => {
  const { window, $, flipper } = await openPage({
    pollConfig: { intervalMs: 20, timeoutMs: 5000 },
  });
  const doc = window.document;
  await until(() => $("release").value === "flpw-test", "releases loaded");

  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connected");

  const origHandle = flipper._handle.bind(flipper);
  let holdStorageInfo = false;
  let storageInfoCalls = 0;
  let releaseStorageInfo = null;
  let holdBackupList = false;
  let backupListCalls = 0;
  let releaseBackupList = null;
  let holdInstallWrite = false;
  let installWriteCalls = 0;
  let releaseInstallWrite = null;

  flipper._handle = (m) => {
    if (holdStorageInfo && m.content === "storageInfoRequest") {
      storageInfoCalls++;
      if (!releaseStorageInfo) {
        releaseStorageInfo = () => origHandle(m);
        return;
      }
    }
    if (holdBackupList && m.content === "storageBackupCreateRequest") {
      backupListCalls++;
      if (!releaseBackupList) {
        releaseBackupList = () => origHandle(m);
        return;
      }
    }
    if (holdInstallWrite && m.content === "storageMkdirRequest") {
      installWriteCalls++;
      if (!releaseInstallWrite) {
        releaseInstallWrite = () => origHandle(m);
        return;
      }
    }
    return origHandle(m);
  };

  // 1. #recheck-sd keeps focus with aria-disabled/aria-busy and blocks duplicate clicks
  holdStorageInfo = true;
  $("recheck-sd").focus();
  assert.equal(doc.activeElement, $("recheck-sd"));
  $("recheck-sd").click();
  await until(() => releaseStorageInfo !== null, "recheck-sd storageInfo held");
  assert.equal(
    doc.activeElement,
    $("recheck-sd"),
    "focus stays on #recheck-sd while busy instead of dropping to document.body",
  );
  assert.equal($("recheck-sd").disabled, false);
  assert.equal($("recheck-sd").getAttribute("aria-disabled"), "true");
  assert.equal($("recheck-sd").getAttribute("aria-busy"), "true");

  $("recheck-sd").click();
  await new Promise((r) => setTimeout(r, 15));
  assert.equal(storageInfoCalls, 1, "re-entrant #recheck-sd click while busy must be ignored");

  holdStorageInfo = false;
  releaseStorageInfo();
  await until(() => $("recheck-sd").getAttribute("aria-busy") === null, "recheck-sd idle");
  assert.equal(doc.activeElement, $("recheck-sd"));
  assert.equal($("recheck-sd").getAttribute("aria-disabled"), null);

  // 2. #maint-backup keeps focus with aria-disabled/aria-busy and blocks duplicate clicks
  const origCreate = URL.createObjectURL;
  const origRevoke = URL.revokeObjectURL;
  const origAnchorClick = window.HTMLAnchorElement.prototype.click;
  URL.createObjectURL = () => "blob:maint-focus-test";
  URL.revokeObjectURL = () => {};
  window.HTMLAnchorElement.prototype.click = () => {};
  try {
    holdBackupList = true;
    $("maint-backup").focus();
    assert.equal(doc.activeElement, $("maint-backup"));
    $("maint-backup").click();
    await until(() => releaseBackupList !== null, "maint-backup list held");
    assert.equal(doc.activeElement, $("maint-backup"), "focus stays on #maint-backup while busy");
    assert.equal($("maint-backup").disabled, false);
    assert.equal($("maint-backup").getAttribute("aria-disabled"), "true");
    assert.equal($("maint-backup").getAttribute("aria-busy"), "true");

    $("maint-backup").click();
    $("maint-restore").click();
    await new Promise((r) => setTimeout(r, 15));
    assert.equal(backupListCalls, 1, "re-entrant #maint-backup click while busy must be ignored");
    assert.equal(
      $("maint-restore-dialog").hasAttribute("open"),
      false,
      "clicking #maint-restore while busy must not open restore dialog",
    );

    holdBackupList = false;
    releaseBackupList();
    await until(() => $("maint-backup").getAttribute("aria-busy") === null, "maint-backup idle");
    assert.equal(doc.activeElement, $("maint-backup"));
    assert.equal($("maint-backup").getAttribute("aria-disabled"), null);
  } finally {
    URL.createObjectURL = origCreate;
    URL.revokeObjectURL = origRevoke;
    window.HTMLAnchorElement.prototype.click = origAnchorClick;
  }

  // 3. #install keeps focus with aria-disabled/aria-busy while busy and blocks duplicate clicks
  holdInstallWrite = true;
  $("install").focus();
  assert.equal(doc.activeElement, $("install"));
  $("install").click();
  await until(() => releaseInstallWrite !== null, "install storageWrite held");
  assert.equal(
    doc.activeElement,
    $("install"),
    "focus stays on #install while busy instead of dropping to document.body",
  );
  assert.equal($("install").disabled, false);
  assert.equal($("install").getAttribute("aria-disabled"), "true");
  assert.equal($("install").getAttribute("aria-busy"), "true");

  const writesBeforeDup = installWriteCalls;
  $("install").click();
  await new Promise((r) => setTimeout(r, 15));
  assert.equal(installWriteCalls, writesBeforeDup, "re-entrant #install click while busy ignored");

  holdInstallWrite = false;
  releaseInstallWrite();
  await until(() => !$("stop-wait").hidden, "install entered post-reboot polling");
  assert.notEqual(doc.activeElement, doc.body, "focus does not drop to body after install");
  $("stop-wait").click();
});

test("/update/ DFU repair modal announces log downloads and manages #dfu-log-status lifecycle", async () => {
  const { $, window } = await openPage();
  const doc = window.document;
  await until(() => $("release").value === "flpw-test", "releases loaded");

  const origCreate = URL.createObjectURL;
  const origRevoke = URL.revokeObjectURL;
  const downloads = [];
  URL.createObjectURL = () => `blob:dfu-log-${downloads.length + 1}`;
  URL.revokeObjectURL = () => {};

  const origCreateElement = doc.createElement.bind(doc);
  doc.createElement = (tag, ...rest) => {
    const el = origCreateElement(tag, ...rest);
    if (String(tag).toLowerCase() === "a") {
      el.click = () => {
        downloads.push({ href: el.href, download: el.download });
      };
    }
    return el;
  };

  try {
    const dialog = $("dfu-repair-dialog");
    const dfuLogStatus = $("dfu-log-status");
    assert.ok(dfuLogStatus, "#dfu-log-status exists inside #dfu-repair-dialog");
    assert.ok(dfuLogStatus.classList.contains("small"));
    assert.equal(dfuLogStatus.getAttribute("role"), null, "#dfu-log-status omits role=status");
    assert.equal(dfuLogStatus.getAttribute("aria-live"), null, "#dfu-log-status omits aria-live");

    // Empty log and collapsed details.log
    $("log").textContent = "";
    assert.equal(doc.querySelector("details.log").open, false);

    $("repair-dfu").click();
    assert.ok(dialog.hasAttribute("open"));
    assert.equal(dfuLogStatus.textContent, "");

    await new Promise((r) => setTimeout(r, 70));
    const modalPolite = dialog.querySelector('[data-a11y-announce="polite"]');
    assert.ok(modalPolite, "modal polite live region mounted in #dfu-repair-dialog");

    // First click with empty log
    $("dfu-download-log").click();
    assert.equal(downloads.length, 1);
    assert.equal(downloads[0].download, "flipware-installer-log.txt");
    assert.equal(dfuLogStatus.textContent, "Downloaded.");
    assert.equal(modalPolite.textContent, "Downloaded flipware-installer-log.txt.");

    // Consecutive click re-announces via { force: true }
    $("dfu-download-log").click();
    assert.equal(downloads.length, 2);
    assert.equal(modalPolite.textContent, "", "consecutive click forces re-announcement");
    await Promise.resolve();
    assert.equal(modalPolite.textContent, "Downloaded flipware-installer-log.txt.");
    assert.equal(dfuLogStatus.textContent, "Downloaded.");

    // Closing clears #dfu-log-status
    $("dfu-close").click();
    assert.equal(dfuLogStatus.textContent, "");

    // Reopening starts clean and announces again on click
    $("repair-dfu").click();
    assert.equal(dfuLogStatus.textContent, "");
    await new Promise((r) => setTimeout(r, 70));
    const reopenedModalPolite = dialog.querySelector('[data-a11y-announce="polite"]');
    assert.ok(reopenedModalPolite, "modal polite live region remounted on reopen");

    $("dfu-download-log").click();
    assert.equal(dfuLogStatus.textContent, "Downloaded.");
    assert.equal(reopenedModalPolite.textContent, "Downloaded flipware-installer-log.txt.");
  } finally {
    URL.createObjectURL = origCreate;
    URL.revokeObjectURL = origRevoke;
  }
});
