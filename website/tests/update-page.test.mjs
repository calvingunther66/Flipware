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
        if (flipper.rebooted !== null) setTimeout(() => {
          try {
            if (controller) controller.error(new Error("device lost"));
          } catch (e) {}
        }, 5);
      };
    },
    disconnect() {
      if (controller) {
        const c = controller;
        controller = null;
        c.error(new Error("disconnected"));
      }
    },
    async setSignals() {},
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

async function openPage({
  flipperOpts = {},
  serial = true,
  sha = null,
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
  let flipper = new MockFlipper(proto, flipperOpts);
  let currentPort = null;
  const fetches = [];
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
    if (url === "/api/releases?view=installer") return Response.json({ releases: list });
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
  let requestCount = 0;
  const serialApi = {
    requestPort: async (...args) => {
      requestCount++;
      if (requestPort) return requestPort(...args);
      if (currentPort) flipper = new MockFlipper(proto, flipperOpts);
      currentPort = fakePort(flipper);
      return currentPort;
    },
    getPorts: async () => (getPorts ? getPorts() : []),
  };
  const nav = serial ? { serial: serialApi } : {};
  // The page module reads these as globals.
  Object.assign(globalThis, { window, document: window.document, fetch: fetchMock, HTMLElement: window.HTMLElement });
  Object.defineProperty(globalThis, "navigator", { value: nav, configurable: true });
  window.gtag = () => {};
  // Stub canvas 2D/PNG in jsdom so live screen rendering and Save PNG work cleanly without native canvas.
  const canvasStats = { puts: 0, clearRect: 0 };
  const fakePng = "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mNk+A8AAQUBAScY42YAAAAASUVORK5CYII=";
  window.HTMLCanvasElement.prototype.getContext = function () {
    return {
      imageSmoothingEnabled: true,
      createImageData: (w, h) => ({ width: w, height: h, data: new Uint8ClampedArray(w * h * 4) }),
      putImageData: () => { canvasStats.puts++; },
      clearRect: () => { canvasStats.clearRect++; },
      drawImage: () => {},
    };
  };
  window.HTMLCanvasElement.prototype.toDataURL = () => fakePng;
  const mod = await import(`../public/js/update-page.js?${Math.random()}`);
  if (pollConfig) Object.assign(mod.pollConfig, pollConfig);
  const $ = (id) => window.document.getElementById(id);
  return {
    window,
    $,
    getFlipper: () => flipper,
    getPort: () => currentPort,
    flipper,
    proto,
    fetches,
    canvasStats,
    getRequestCount: () => requestCount,
  };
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

test("connected sidebar streams live screen, sends remote input events, respects form focus, and exports PNG", async () => {
  const { window, $, flipper, canvasStats } = await openPage();
  await until(() => $("release").value === "flpw-test", "the release list");

  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");
  await until(() => canvasStats.puts >= 1 && !$("save-png").disabled, "first screen frame");

  assert.equal($("device").hidden, false);
  assert.equal($("workspace").classList.contains("connected"), true);
  assert.equal($("screen").width, 128);
  assert.equal($("screen").height, 64);

  // Push a vertical frame and confirm canvas resizes cleanly.
  const vert = new Uint8Array(1024);
  vert[0] = 1;
  flipper.pushScreenFrame(vert, 2);
  await until(() => canvasStats.puts >= 2, "vertical screen frame");
  assert.equal($("screen").width, 64);
  assert.equal($("screen").height, 128);
  assert.equal($("screen").dataset.orientation, "vertical");

  // Remote buttons are enabled once connected.
  const backBtn = window.document.querySelector('.remote-btn[data-key="BACK"]');
  const upBtn = window.document.querySelector('.remote-btn[data-key="UP"]');
  assert.equal(backBtn.disabled, false);
  assert.equal(upBtn.disabled, false);

  // Rapid clicks are serialized as PRESS -> SHORT -> RELEASE per button.
  backBtn.click();
  upBtn.click();
  await until(() => flipper.inputEvents.length === 6, "queued remote input events");
  assert.deepEqual(flipper.inputEvents, [
    { key: 5, type: 0 }, // BACK PRESS
    { key: 5, type: 2 }, // BACK SHORT
    { key: 5, type: 1 }, // BACK RELEASE
    { key: 0, type: 0 }, // UP PRESS
    { key: 0, type: 2 }, // UP SHORT
    { key: 0, type: 1 }, // UP RELEASE
  ]);
  await until(() => canvasStats.puts >= 4, "screen updated after remote input");

  // Keyboard shortcuts work outside form controls, and are disabled inside form controls.
  $("release").dispatchEvent(new window.KeyboardEvent("keydown", { key: "Backspace", bubbles: true }));
  $("show-pre").dispatchEvent(new window.KeyboardEvent("keydown", { key: "ArrowDown", bubbles: true }));
  await new Promise((r) => setTimeout(r, 40));
  assert.equal(flipper.inputEvents.length, 6, "form control focus must suppress shortcuts");

  window.document.body.dispatchEvent(new window.KeyboardEvent("keydown", { key: "Backspace", bubbles: true }));
  await until(() => flipper.inputEvents.length === 9, "Backspace keyboard shortcut");
  assert.deepEqual(flipper.inputEvents.slice(6), [
    { key: 5, type: 0 },
    { key: 5, type: 2 },
    { key: 5, type: 1 },
  ]);

  // Save PNG downloads a PNG data URL.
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
  assert.ok(downloaded, "Save PNG should trigger a download");
  assert.equal(downloaded.download, "flipper-screen.png");
  assert.match(downloaded.href, /^data:image\/png;base64,/);
});

test("Install locks remote controls, stops screen stream before copying files, and shows updating state", async () => {
  const { window, $, flipper } = await openPage();
  await until(() => $("release").value === "flpw-test", "the release list");
  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");
  await until(() => flipper.screenStreaming, "stream started");

  let sawLockedDuringCopy = false;
  let sawOverlayDuringCopy = false;
  const origHandle = flipper._handle.bind(flipper);
  flipper._handle = (m) => {
    if (m.content === "storageWriteRequest" && !sawLockedDuringCopy) {
      const btns = [...window.document.querySelectorAll(".remote-btn[data-key]")];
      sawLockedDuringCopy = btns.every((b) => b.disabled);
      sawOverlayDuringCopy = !$("screen-overlay").hidden && /Updating/.test($("screen-overlay-text").textContent);
    }
    return origHandle(m);
  };

  $("install").click();
  await until(() => /restarted into its updater/.test($("install-status").textContent), "install completes", 30000);

  assert.equal(sawLockedDuringCopy, true, "remote controls must be disabled during install");
  assert.equal(sawOverlayDuringCopy, true, "LCD area must show updating state during install");

  const types = flipper.received.map((m) => m.content);
  const stopIdx = types.indexOf("guiStopScreenStreamRequest");
  const firstMkdirIdx = types.indexOf("storageMkdirRequest");
  const firstWriteIdx = types.indexOf("storageWriteRequest");
  assert.ok(stopIdx >= 0, "guiStopScreenStreamRequest must be sent");
  assert.ok(stopIdx < firstMkdirIdx, "screen stream must stop before mkdir");
  assert.ok(stopIdx < firstWriteIdx, "screen stream must stop before writing files");
});

test("screen stream errors never block connecting or firmware installation", async () => {
  const { $, flipper } = await openPage({ flipperOpts: { failScreenStream: true, failStopScreenStream: true } });
  await until(() => $("release").value === "flpw-test", "the release list");
  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");
  assert.equal($("device").hidden, false);
  assert.equal($("screen-overlay").hidden, false);
  assert.match($("screen-overlay-text").textContent, /unavailable/i);
  assert.equal($("install").disabled, false);

  $("install").click();
  await until(() => /restarted into its updater/.test($("install-status").textContent), "install completes despite stream error", 30000);
  assert.equal(flipper.rebooted, 2);
});

test("disconnect hides device and clears canvas, reconnect starts a fresh stream", async () => {
  const { $, getPort, getFlipper, canvasStats } = await openPage();
  await until(() => $("release").value === "flpw-test", "the release list");

  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");
  await until(() => canvasStats.puts >= 1, "first stream frame");

  const clearsBefore = canvasStats.clearRect;
  getPort().disconnect();
  await until(() => $("device").hidden === true, "disconnect hides device");
  assert.ok(canvasStats.clearRect > clearsBefore, "disconnect clears canvas");

  const framesBefore = canvasStats.puts;
  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "reconnect");
  await until(() => canvasStats.puts > framesBefore, "fresh stream frame after reconnect");
  assert.equal(getFlipper().screenStreaming, true);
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

test("status and stage live regions remain exposed on initial load and after clearing", async () => {
  const { window, $ } = await openPage();
  const doc = window.document;

  const statusIds = ["package-status", "connect-status", "install-status"];
  for (const id of [...statusIds, "stage"]) {
    const el = $(id);
    assert.ok(el, `#${id} exists`);
    assert.equal(el.closest("[hidden]"), null, `#${id} must not have a [hidden] ancestor on initial load`);
  }
  for (const id of statusIds) {
    assert.equal($(id).getAttribute("role"), "status", `#${id} has stable role="status"`);
  }
  assert.equal($("progress").hidden, true, "progress bar wrapper starts hidden until install starts");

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

  assert.doesNotMatch(styleCss, /#releases-status\s*\{[^}]*\bmargin\b/i, "#releases-status margin must not override .status:empty");
});
