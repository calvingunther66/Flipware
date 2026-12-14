// End-to-end jsdom tests for /asset-packs/index.html + js/packs-page.js
// against MockFlipper and a mocked /api/asset-packs catalog.
import { test } from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { createHash } from "node:crypto";
import { fileURLToPath } from "node:url";
import { JSDOM } from "jsdom";

import { MockFlipper, loadProto } from "./mock-flipper.mjs";
import { PACKS_DIR, MANIFESTS_DIR, TMP_DIR } from "../public/js/flipper/packs.js";
import { USB_FILTER } from "../public/js/flipper/rpc.js";
import { MANUAL_DISCONNECT_KEY } from "../public/js/flipper/connection.js";

const here = path.dirname(fileURLToPath(import.meta.url));
const html = fs.readFileSync(path.join(here, "../public/asset-packs/index.html"), "utf8");
const enc = new TextEncoder();
const sha = (buf) => createHash("sha256").update(buf).digest("hex");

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
      flipper.onData((d) => controller.enqueue(d));
    },
    async setSignals() {},
    async close() {
      this.closed = true;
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
  const bytesA = enc.encode("archive-alpha-v2");
  const bytesB = enc.encode("archive-beta-v1");
  const shaA = sha(bytesA);
  const shaB = sha(bytesB);
  const urlA = "https://up.momentum-fw.dev/builds/asset-packs/alpha/download/alpha.tar.gz";
  const urlB = "https://up.momentum-fw.dev/builds/asset-packs/beta/download/beta.tar.gz";
  return {
    bytes: new Map([
      [urlA, bytesA],
      [urlB, bytesB],
    ]),
    shaA,
    shaB,
    packs: [
      {
        id: "alpha",
        name: "Alpha Pack",
        author: "Kuro",
        description: "Cyberpunk animations",
        files: [
          { url: "https://up.momentum-fw.dev/builds/asset-packs/alpha/download/alpha.zip", type: "pack_zip", sha256: "1".repeat(64) },
          { url: urlA, type: "pack_targz", sha256: shaA },
        ],
        preview_urls: ["https://up.momentum-fw.dev/p/1.gif", "https://up.momentum-fw.dev/p/2.png"],
        stats: { packs: 1, anims: 12, icons: 4, fonts: ["Primary"], folders: ["Alpha"], updated: 1730000000, added: 1710000000 },
      },
      {
        id: "beta",
        name: "Beta Pack",
        author: "Milo",
        description: "Minimal icons",
        files: [
          { url: "https://up.momentum-fw.dev/builds/asset-packs/beta/download/beta.zip", type: "pack_zip", sha256: "2".repeat(64) },
          { url: urlB, type: "pack_targz", sha256: shaB },
        ],
        preview_urls: ["https://up.momentum-fw.dev/p/b1.png"],
        stats: { packs: 1, anims: 0, icons: 20, fonts: [], folders: ["Beta"], updated: 1720000000, added: 1725000000 },
      },
    ],
  };
}

async function openPage({ flipperOpts = {}, serial = true, seedFlipper = null, getPorts = null, manualDisconnected = false } = {}) {
  const cat = sampleCatalog();
  const dom = new JSDOM(html, { url: "https://flipware-fw.dev/asset-packs/" });
  const { window } = dom;
  if (manualDisconnected) window.sessionStorage.setItem(MANUAL_DISCONNECT_KEY, "1");
  const flipper = new MockFlipper(await loadProto(), flipperOpts);
  if (seedFlipper) seedFlipper(flipper, cat);

  const fetchMock = async (url) => {
    const s = String(url);
    if (s === "/api/asset-packs") return Response.json({ packs: cat.packs });
    if (s.startsWith("/api/asset-packs/download?")) {
      const target = new URL(s, "https://flipware-fw.dev").searchParams.get("url");
      const bytes = cat.bytes.get(target);
      if (bytes) return new Response(bytes, { headers: { "content-length": String(bytes.length) } });
      return Response.json({ error: "not allowlisted" }, { status: 400 });
    }
    return new Response("{}", { status: 404 });
  };

  Object.defineProperty(window, "isSecureContext", { value: true });
  let requestCount = 0;
  const nav = serial
    ? {
        serial: {
          requestPort: async () => {
            requestCount++;
            return fakePort(flipper);
          },
          getPorts: async () => (getPorts ? getPorts(flipper) : []),
        },
      }
    : {};
  Object.assign(globalThis, { window, document: window.document, fetch: fetchMock, HTMLElement: window.HTMLElement });
  Object.defineProperty(globalThis, "navigator", { value: nav, configurable: true });
  window.gtag = () => {};

  await import(`../public/js/packs-page.js?${Math.random()}`);
  const $ = (id) => window.document.getElementById(id);
  return { window, $, flipper, cat, getRequestCount: () => requestCount };
}

test("without Web Serial: catalog loads, previews cycle, search/sort work, ZIP downloads stay available", async () => {
  const { window, $ } = await openPage({ serial: false });
  await until(() => $("packs-grid").querySelectorAll(".pack-card").length === 2, "catalog cards");

  assert.equal($("connect").hidden, true);
  assert.match($("device-summary").textContent, /Web Serial requires/);

  // Carousel cycles slides
  const alphaCard = window.document.querySelector('[data-pack-id="alpha"]');
  const img = alphaCard.querySelector(".pack-img");
  assert.equal(img.src, "https://up.momentum-fw.dev/p/1.gif");
  alphaCard.querySelector(".carousel-next").click();
  assert.equal(img.src, "https://up.momentum-fw.dev/p/2.png");

  // Direct ZIP link present
  const zipLink = alphaCard.querySelector("a.btn");
  assert.equal(zipLink.textContent, "Download ZIP");
  assert.match(zipLink.href, /alpha\.zip$/);

  // Sort by New Packs puts beta (added 1725000000) before alpha (added 1710000000)
  $("pack-sort").value = "new-packs";
  $("pack-sort").dispatchEvent(new window.Event("change"));
  const ids = [...$("packs-grid").querySelectorAll(".pack-card")].map((el) => el.dataset.packId);
  assert.deepEqual(ids, ["beta", "alpha"]);

  // Search filters cards
  $("pack-search").value = "cyberpunk";
  $("pack-search").dispatchEvent(new window.Event("input"));
  assert.equal($("packs-grid").querySelectorAll(".pack-card").length, 1);
});

test("connect detects installed/outdated packs and completes update, install, and remove", async () => {
  const { window, $, flipper } = await openPage({
    seedFlipper: (f) => {
      f.dirs.add(PACKS_DIR);
      f.dirs.add(MANIFESTS_DIR);
      f.dirs.add(`${PACKS_DIR}/AlphaOld`);
      f.files.set(
        `${MANIFESTS_DIR}/alpha.pack`,
        enc.encode(JSON.stringify({ sha256: "0".repeat(64), folders: ["AlphaOld"] })),
      );
    },
  });
  await until(() => $("packs-grid").querySelectorAll(".pack-card").length === 2, "catalog cards");

  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");
  assert.match($("device-summary").textContent, /Testy.*1 pack installed/);

  // Alpha shows Update + Remove; Beta shows Install
  const alphaUpdate = window.document.querySelector('[data-pack-id="alpha"] [data-action="update"]');
  const betaInstall = window.document.querySelector('[data-pack-id="beta"] [data-action="install"]');
  assert.ok(alphaUpdate, "alpha should show Update button");
  assert.ok(betaInstall, "beta should show Install button");

  // Click Update on alpha
  alphaUpdate.click();
  await until(() => window.document.querySelector('[data-pack-id="alpha"] [data-action="reflash"]'), "alpha updated");
  assert.equal(flipper.dirs.has(`${PACKS_DIR}/AlphaOld`), false, "old folder removed on update");
  assert.equal(flipper.files.has(`${TMP_DIR}/alpha.tar.gz`), false, "tmp archive removed");

  // Click Install on beta
  window.document.querySelector('[data-pack-id="beta"] [data-action="install"]').click();
  await until(() => window.document.querySelector('[data-pack-id="beta"] [data-action="reflash"]'), "beta installed");
  assert.match($("device-summary").textContent, /2 packs installed/);

  // Click Remove on beta
  window.document.querySelector('[data-pack-id="beta"] [data-action="remove"]').click();
  await until(() => window.document.querySelector('[data-pack-id="beta"] [data-action="install"]'), "beta removed");
  assert.equal(flipper.files.has(`${MANIFESTS_DIR}/beta.pack`), false);
  assert.match($("device-summary").textContent, /1 pack installed/);
});

test("outdated protobuf (< 0.23) shows Update firmware link to /update/", async () => {
  const { window, $ } = await openPage({ flipperOpts: { protoMajor: 0, protoMinor: 22 } });
  await until(() => $("packs-grid").querySelectorAll(".pack-card").length === 2, "catalog cards");

  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");

  assert.equal($("proto-warning").hidden, false);
  assert.match($("proto-warning-text").textContent, /v0\.22/);
  const updateLinks = window.document.querySelectorAll('a[href="/update/"]');
  assert.ok(updateLinks.length >= 2, "should show Update firmware links");
  assert.equal(window.document.querySelector('[data-action="install"]'), null, "should not offer Install on protobuf < 0.23");
});

test("disconnected pack cards render Connect button when Web Serial is available and connect on click", async () => {
  const { window, $, getRequestCount } = await openPage({ serial: true });
  await until(() => $("packs-grid").querySelectorAll(".pack-card").length === 2, "catalog cards");

  const cardConnectBtns = window.document.querySelectorAll('.pack-card [data-action="connect"]');
  assert.equal(cardConnectBtns.length, 2, "each disconnected pack card should render a Connect button");
  assert.equal(cardConnectBtns[0].textContent, "Connect");

  cardConnectBtns[0].click();
  await until(() => $("connect-status").textContent === "Connected.", "connect from pack card");
  assert.equal(getRequestCount(), 1);
  assert.equal(window.document.querySelectorAll('.pack-card [data-action="connect"]').length, 0);
  assert.ok(window.document.querySelector('[data-pack-id="alpha"] [data-action="install"]'));
});

test("auto-reconnects on load, releases port on pagehide, and respects manual disconnect opt-out", async () => {
  let port;
  const { window, $, flipper, getRequestCount } = await openPage({
    getPorts: (f) => {
      port = fakePort(f);
      return [port];
    },
  });
  await until(() => $("packs-grid").querySelectorAll(".pack-card").length === 2, "catalog cards");
  await until(() => $("connect-status").textContent === "Auto-connected via USB.", "packs auto-reconnect");
  assert.equal(getRequestCount(), 0, "requestPort must not be called for auto-reconnect");
  assert.ok(window.document.querySelector('[data-pack-id="alpha"] [data-action="install"]'));

  window.dispatchEvent(new window.Event("pagehide"));
  await until(() => port.closed === true, "pagehide closes port");
  assert.ok(flipper.received.some((m) => m.content === "stopSession"), "pagehide should stop RPC session");
  assert.equal(window.sessionStorage.getItem(MANUAL_DISCONNECT_KEY), null);

  // Manual disconnect persists opt-out flag
  const { window: w2, $: $2 } = await openPage({ getPorts: (f) => [fakePort(f)] });
  await until(() => $2("connect-status").textContent === "Auto-connected via USB.", "second load auto-reconnect");
  $2("disconnect").click();
  await until(() => $2("connect-status").textContent === "Disconnected.", "manual disconnect");
  assert.equal(w2.sessionStorage.getItem(MANUAL_DISCONNECT_KEY), "1");

  // Next load with opt-out flag stays disconnected
  const { window: w3, $: $3 } = await openPage({
    getPorts: (f) => [fakePort(f)],
    manualDisconnected: true,
  });
  await until(() => $3("packs-grid").querySelectorAll(".pack-card").length === 2, "catalog cards");
  await new Promise((r) => setTimeout(r, 40));
  assert.equal($3("disconnect").hidden, true);
  assert.equal(w3.document.querySelectorAll('.pack-card [data-action="connect"]').length, 2);
});
