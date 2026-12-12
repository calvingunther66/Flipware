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

const here = path.dirname(fileURLToPath(import.meta.url));
const html = fs.readFileSync(path.join(here, "../public/update/index.html"), "utf8");

// A Web Serial port backed by a MockFlipper. The readable stream ends when
// the Flipper restarts, as the real port does.
function fakePort(flipper) {
  let controller;
  return {
    async open() {
      this.readable = new ReadableStream({ start: (c) => (controller = c) });
      this.writable = new WritableStream({ write: (chunk) => flipper.write(chunk) });
      flipper.onData((d) => {
        if (controller) controller.enqueue(d);
      });
      const write = flipper.write.bind(flipper);
      flipper.write = async (d) => {
        await write(d);
        if (flipper.rebooted !== null) setTimeout(() => controller && controller.error(new Error("device lost")), 5);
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

async function openPage({ flipperOpts = {}, serial = true, sha = null } = {}) {
  const tgz = samplePackage();
  const sum = sha ?? createHash("sha256").update(tgz).digest("hex");
  const dom = new JSDOM(html, { url: "https://flipware-fw.dev/update/" });
  const { window } = dom;
  const proto = await loadProto();
  let flipper = new MockFlipper(proto, flipperOpts);
  let currentPort = null;
  const canvasOps = { putImageData: [], clearRect: 0 };
  window.HTMLCanvasElement.prototype.getContext = function (kind) {
    if (kind !== "2d") return null;
    return {
      createImageData: (w, h) => ({ width: w, height: h, data: new Uint8ClampedArray(w * h * 4) }),
      putImageData: (img, x, y) => canvasOps.putImageData.push({ width: img.width, height: img.height, x, y, data: img.data }),
      clearRect: () => {
        canvasOps.clearRect++;
      },
    };
  };
  const fetches = [];
  const release = {
    tag: "flpw-test",
    name: "flpw-test",
    prerelease: false,
    date: "2026-12-07T00:00:00Z",
    url: "https://github.com/calvingunther66/flipware/releases/tag/flpw-test",
    notes: "",
    package: { name: "flipper-z-f7-update-flpw-test.tgz", size: tgz.length, sha256: sum },
    assets: [],
  };
  const fetchMock = async (url) => {
    fetches.push(String(url));
    if (url === "/api/releases") return Response.json({ releases: [release] });
    if (url === `/api/download/flpw-test/${release.package.name}`) {
      return new Response(tgz, { headers: { "content-length": String(tgz.length) } });
    }
    return new Response("{}", { status: 404 });
  };
  Object.defineProperty(window, "isSecureContext", { value: true });
  const nav = serial
    ? {
        serial: {
          requestPort: async () => {
            if (currentPort) flipper = new MockFlipper(proto, flipperOpts);
            currentPort = fakePort(flipper);
            return currentPort;
          },
        },
      }
    : {};
  // The page module reads these as globals.
  Object.assign(globalThis, { window, document: window.document, fetch: fetchMock, HTMLElement: window.HTMLElement });
  Object.defineProperty(globalThis, "navigator", { value: nav, configurable: true });
  window.gtag = () => {};
  await import(`../public/js/update-page.js?${Math.random()}`);
  const $ = (id) => window.document.getElementById(id);
  return { window, $, getFlipper: () => flipper, getPort: () => currentPort, flipper, fetches, canvasOps };
}

test("no Web Serial: the page says so and hides the installer", async () => {
  const { $ } = await openPage({ serial: false });
  assert.equal($("unsupported").hidden, false);
  assert.equal($("installer").hidden, true);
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
  assert.match($("package-status").textContent, /Checksum matches/);
  assert.equal(flipper.rebooted, 2);
  assert.equal(flipper.updateRequested, "/ext/update/f7-update-test/update.fuf");
  assert.equal($("bar").style.width, "100%");
});

test("a download that doesn't match the checksum is refused before anything is copied", async () => {
  const { $, flipper } = await openPage({ sha: "0".repeat(64) });
  await until(() => $("release").value === "flpw-test", "the release list");
  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");
  $("install").click();
  await until(() => $("install-status").className.includes("bad"), "the error");
  assert.match($("install-status").textContent, /doesn't match the release's checksum/);
  assert.equal(flipper.files.size, 0);
  assert.equal(flipper.rebooted, null);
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

test("live LCD mirror: connects, renders rotated frames, stops before install, and shows updating state", async () => {
  const { $, flipper, canvasOps } = await openPage();
  await until(() => $("release").value === "flpw-test", "the release list");

  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");
  await until(() => canvasOps.putImageData.length >= 1, "initial screen frame");
  assert.equal($("screen-wrap").hidden, false);
  assert.equal($("screen").hidden, false);
  assert.equal($("screen-updating").hidden, true);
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
  const origHandle = flipper._handle.bind(flipper);
  flipper._handle = (m) => {
    if (m.content === "storageMkdirRequest" && !$("screen-updating").hidden && $("screen").hidden) {
      sawUpdatingDuringInstall = true;
    }
    return origHandle(m);
  };

  $("install").click();
  await until(() => /restarted into its updater/.test($("install-status").textContent), "the install", 30000);

  assert.equal(sawUpdatingDuringInstall, true, "preview should show updating state during install");
  const types = flipper.received.map((m) => m.content);
  const stopIdx = types.indexOf("guiStopScreenStreamRequest");
  const mkdirIdx = types.indexOf("storageMkdirRequest");
  assert.ok(stopIdx >= 0, "guiStopScreenStreamRequest must be sent");
  assert.ok(mkdirIdx > stopIdx, "guiStopScreenStreamRequest must precede storageMkdirRequest");
});

test("live LCD mirror: RPC error on startScreenStream logs warning, keeps fields visible, and allows install", async () => {
  const { $, flipper } = await openPage({ flipperOpts: { screenStreamError: 3 /* ERROR_NOT_IMPLEMENTED */ } });
  await until(() => $("release").value === "flpw-test", "the release list");

  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");
  assert.equal($("device").hidden, false);
  assert.equal($("d-name").textContent, "Testy");
  assert.equal($("screen-wrap").hidden, true);
  assert.match($("log").textContent, /warn: Live screen preview unavailable/);
  assert.equal($("install").disabled, false);

  $("install").click();
  await until(() => /restarted into its updater/.test($("install-status").textContent), "the install", 30000);
  assert.equal(flipper.rebooted, 2);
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
  await until(() => canvasOps.putImageData.length > framesBefore, "fresh stream frame after reconnect");
  assert.equal(getFlipper().streaming, true);
});
