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
import { WebSerialTransport, USB_FILTER } from "../public/js/flipper/rpc.js";

const here = path.dirname(fileURLToPath(import.meta.url));
const html = fs.readFileSync(path.join(here, "../public/update/index.html"), "utf8");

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
        try {
          controller.enqueue(d);
        } catch (e) {}
      });
      const write = flipper.write.bind(flipper);
      flipper.write = async (d) => {
        await write(d);
        if (flipper.rebooted !== null) setTimeout(() => {
          try {
            controller.error(new Error("device lost"));
          } catch (e) {}
        }, 5);
      };
    },
    async setSignals() {},
    disconnect() {
      if (controller) controller.error(new Error("device lost"));
    },
    async close() {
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

async function openPage({
  flipperOpts = {},
  serial = true,
  sha = null,
  openError = null,
  failReleases = false,
  clipboard = undefined,
  hasSums = true,
  inlineSha = false,
  failTgzOnce = false,
  failSums = false,
  releases = null,
  getPorts = null,
  requestPort = null,
  pollConfig = null,
} = {}) {
  const tgz = samplePackage();
  const sum = sha ?? createHash("sha256").update(tgz).digest("hex");
  const dom = new JSDOM(html, { url: "https://flipware-fw.dev/update/" });
  const { window } = dom;
  const proto = await loadProto();
  const flipper = new MockFlipper(proto, flipperOpts);
  const fetches = [];
  let releaseFailLeft = typeof failReleases === "number" ? failReleases : failReleases ? Infinity : 0;
  const pkgName = "flipper-z-f7-update-flpw-test.tgz";
  const release = {
    tag: "flpw-test",
    name: "flpw-test",
    prerelease: false,
    date: "2026-12-07T00:00:00Z",
    package: inlineSha ? { name: pkgName, size: tgz.length, sha256: sum } : { name: pkgName, size: tgz.length },
    hasSums,
  };
  const list = releases ?? [release];
  let tgzAttempts = 0;
  const fetchMock = async (url) => {
    fetches.push(String(url));
    const parsedUrl = new URL(String(url), "https://flipware-fw.dev");
    if (url === "/api/releases?view=installer" || parsedUrl.hostname === "api.github.com") {
      if (releaseFailLeft > 0) {
        releaseFailLeft--;
        return new Response("{}", { status: 502 });
      }
      return Response.json({ releases: list });
    }
    if (url === `/api/download/flpw-test/${release.package.name}`) {
      tgzAttempts += 1;
      if (failTgzOnce && tgzAttempts === 1) return Response.json({ error: "transient error" }, { status: 502 });
      return new Response(tgz, { headers: { "content-length": String(tgz.length) } });
    }
    if (url === "/api/download/flpw-test/SHA256SUMS" && hasSums) {
      if (failSums === "network") throw new TypeError("Failed to fetch");
      if (failSums) return Response.json({ error: "GitHub answered 502 for SHA256SUMS" }, { status: 502 });
      return new Response(`${sum}  ${pkgName}\n`);
    }
    return new Response("{}", { status: 404 });
  };
  Object.defineProperty(window, "isSecureContext", { value: true });
  let currentPort = null;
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
      currentPort = requestPort ? requestPort(...args) : fakePort(flipper);
      return currentPort;
    },
    getPorts: async () => (getPorts ? getPorts() : []),
  };
  const nav = serial ? { serial: serialApi } : {};
  if (clipboard !== undefined) nav.clipboard = clipboard;
  // The page module reads these as globals.
  Object.assign(globalThis, { window, document: window.document, fetch: fetchMock, HTMLElement: window.HTMLElement });
  Object.defineProperty(globalThis, "navigator", { value: nav, configurable: true });
  window.gtag = () => {};
  const mod = await import(`../public/js/update-page.js?${Math.random()}`);
  if (pollConfig) Object.assign(mod.pollConfig, pollConfig);
  const $ = (id) => window.document.getElementById(id);
  return { window, $, flipper, proto, fetches, getPort: () => currentPort, getRequestCount: () => requestCount };
}

test("no Web Serial: the page says so and hides the installer", async () => {
  const { $ } = await openPage({ serial: false });
  assert.equal($("unsupported").hidden, false);
  assert.equal($("unsupported").getAttribute("role"), "alert");
  assert.equal($("installer").hidden, true);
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
  assert.equal($("d-target").textContent, "Flipper Zero, target f7");
  assert.match($("d-sd").textContent, /MB free/);
  assert.equal($("install").disabled, false);

  $("install").click();
  await until(() => /restarted into its updater/.test($("install-status").textContent), "the install", 30000);
  assert.ok(fetches.includes("/api/download/flpw-test/SHA256SUMS"), "fetches SHA256SUMS on demand during Install");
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
  await until(() => /restarted into its updater/.test($("install-status").textContent), "the install", 30000);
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
  await until(() => /restarted into its updater/.test($("install-status").textContent), "the install", 30000);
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
  await until(() => /restarted into its updater/.test($("install-status").textContent), "second install", 30000);
  assert.equal(fetches.filter((u) => u === "/api/download/flpw-test/SHA256SUMS").length, 1, "SHA256SUMS not refetched");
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
  $("install").click();
  await until(() => $("install-status").className.includes("bad"), "the error");
  assert.match($("install-status").textContent, /no SD card/);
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
  assert.equal($("sd-hint").hidden, false);
  assert.equal($("install").disabled, true);

  // User inserts SD card and clicks Re-check SD.
  flipper.opts.sd = true;
  $("recheck-sd").click();
  await until(() => /MB free/.test($("d-sd").textContent), "sd re-check");
  assert.equal($("sd-hint").hidden, true);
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

  const cleanBtn = [...$("install-status").querySelectorAll("button")].find((b) => b.textContent === "Clean stale update");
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

  const cleanBtn = [...$("install-status").querySelectorAll("button")].find((b) => b.textContent === "Clean stale update");
  assert.ok(cleanBtn);

  // Unplug USB before clicking Clean stale update.
  getPort().disconnect();
  await until(() => $("connect-status").textContent === "The Flipper was disconnected.", "disconnect");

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
  const { $ : $2 } = await openPage({ clipboard: undefined });
  await until(() => $2("release").value === "flpw-test", "the release list 2");
  $2("log").textContent = "fallback test\n";
  $2("copy-log").click();
  await until(() => /Copy unavailable|Copied/.test($2("log-status").textContent), "fallback status");
});

test("WebSerialTransport.findKnown() filters granted ports by USB_FILTER", async () => {
  const flipperPort = { getInfo: () => ({ usbVendorId: USB_FILTER.usbVendorId, usbProductId: USB_FILTER.usbProductId }) };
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
  const knownFlipper = new MockFlipper(proto, { firmwareOrigin: "Flipware", firmwareVersion: "flpw-0.1.0" });
  const port = fakePort(knownFlipper);
  const { $, getRequestCount } = await openPage({
    getPorts: () => [port],
  });
  await until(() => $("connect-status").textContent === "Auto-connected via USB.", "auto-connect");
  assert.equal(getRequestCount(), 0, "requestPort must not be called for auto-connect");
  assert.equal($("device").hidden, false);
  assert.equal($("d-name").textContent, "Testy");
  assert.equal($("d-firmware").textContent, "Flipware flpw-0.1.0");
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
  assert.equal(port.closed, true, "serial port should be closed");
  assert.ok(knownFlipper.received.some((m) => m.content === "stopSession"), "session.stop() should send stopSession");
  assert.equal($("device").hidden, true);
  assert.equal($("install").disabled, true);
  assert.equal($("connect-status").textContent, "Disconnected.");
});

test("post-reboot polling reconnects when Flipper returns and reports its firmware", async () => {
  const proto = await loadProto();
  const initialFlipper = new MockFlipper(proto, { firmwareOrigin: "Momentum", firmwareVersion: "mntm-012" });
  const updatedFlipper = new MockFlipper(proto, { firmwareOrigin: "Flipware", firmwareVersion: "flpw-test" });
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
  assert.equal($("d-firmware").textContent, "Momentum mntm-012");

  $("install").click();
  await until(() => /Reconnected\./.test($("install-status").textContent), "post-reboot reconnection", 15000);
  assert.equal($("d-firmware").textContent, "Flipware flpw-test");
  assert.equal($("device").hidden, false);
  assert.equal($("connect").textContent, "Disconnect");
  assert.equal($("connect-status").textContent, "Auto-connected via USB.");
  assert.equal($("stop-wait").hidden, true);
  assert.equal($("stage").textContent, "Reconnected after reboot");
  assert.equal($("install-status").textContent, "Reconnected. Testy now reports Flipware flpw-test.");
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
  await until(() => /Check the Flipper's screen and click Connect/.test($("install-status").textContent), "poll timeout", 5000);
  assert.equal($("stop-wait").hidden, true);
  assert.ok($("install-status").className.includes("warn"));
});

test("post-reboot polling reports unchanged firmware without claiming it is verified", async () => {
  const proto = await loadProto();
  const initialFlipper = new MockFlipper(proto, { firmwareOrigin: "Momentum", firmwareVersion: "mntm-012" });
  const unchangedFlipper = new MockFlipper(proto, { firmwareOrigin: "Momentum", firmwareVersion: "mntm-012" });

  const { $ } = await openPage({
    requestPort: () => fakePort(initialFlipper),
    getPorts: () => (initialFlipper.rebooted !== null ? [fakePort(unchangedFlipper)] : []),
    pollConfig: { intervalMs: 20, timeoutMs: 5000 },
  });

  await until(() => $("release").value === "flpw-test", "the release list");
  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");
  $("install").click();
  await until(() => /now reports Momentum mntm-012/.test($("install-status").textContent), "reconnection report", 15000);
  assert.ok(!/verified/i.test($("install-status").textContent));
  assert.equal($("d-firmware").textContent, "Momentum mntm-012");
  assert.equal($("stop-wait").hidden, true);
});

test("clicking Connect manually during post-reboot polling stops polling and connects", async () => {
  const proto = await loadProto();
  const initialFlipper = new MockFlipper(proto);
  const manualFlipper = new MockFlipper(proto, { firmwareOrigin: "Flipware", firmwareVersion: "flpw-test" });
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
  assert.equal($("d-firmware").textContent, "Flipware flpw-test");
  assert.equal($("connect").textContent, "Disconnect");
});

test("requests /api/releases?view=installer and preserves empty-state message when releases lack packages", async () => {
  const { $, fetches } = await openPage({
    releases: [{ tag: "v1.0.0", name: "First", prerelease: false, date: "2026-11-01T00:00:00Z", package: null, hasSums: false }],
  });
  await until(() => $("release").textContent.includes("No release with an update package yet"), "empty package message");
  assert.deepEqual(fetches, ["/api/releases?view=installer"]);
});
