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

const here = path.dirname(fileURLToPath(import.meta.url));
const html = fs.readFileSync(path.join(here, "../public/asset-packs/index.html"), "utf8");
const enc = new TextEncoder();
const sha = (buf) => createHash("sha256").update(buf).digest("hex");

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

async function openPage({ flipperOpts = {}, serial = true, seedFlipper = null, packs = null } = {}) {
  const cat = sampleCatalog();
  if (packs) cat.packs = packs;
  const dom = new JSDOM(html, { url: "https://flipware-fw.dev/asset-packs/" });
  const { window } = dom;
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
  const nav = serial ? { serial: { requestPort: async () => fakePort(flipper) } } : {};
  Object.assign(globalThis, { window, document: window.document, fetch: fetchMock, HTMLElement: window.HTMLElement });
  Object.defineProperty(globalThis, "navigator", { value: nav, configurable: true });
  window.gtag = () => {};

  await import(`../public/js/packs-page.js?${Math.random()}`);
  const $ = (id) => window.document.getElementById(id);
  return { window, $, flipper, cat };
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

test("omits unsafe source_url, pack_zip, and preview_urls while keeping valid https links", async () => {
  const { window, $ } = await openPage({
    serial: false,
    packs: [
      {
        id: "unsafe-js",
        name: "Unsafe JS",
        author: "Mallory",
        source_url: "javascript:void(0)",
        files: [{ url: "javascript:void(0)", type: "pack_zip", sha256: "1".repeat(64) }],
        preview_urls: ["javascript:void(0)", "data:image/svg+xml,<svg/>"],
        stats: { updated: 1730000000, added: 1710000000 },
      },
      {
        id: "unsafe-mixed",
        name: "Unsafe Mixed",
        author: "Mallory",
        source_url: "  JaVaScRiPt:void(0)",
        files: [{ url: "data:text/html,hi", type: "pack_zip", sha256: "2".repeat(64) }],
        preview_urls: ["/relative/img.png"],
        stats: { updated: 1720000000, added: 1710000000 },
      },
      {
        id: "safe-pack",
        name: "Safe Pack",
        author: "Alice",
        source_url: "https://github.com/example/safe-pack",
        files: [{ url: "https://up.momentum-fw.dev/builds/asset-packs/safe/download/safe.zip", type: "pack_zip", sha256: "3".repeat(64) }],
        preview_urls: ["https://up.momentum-fw.dev/p/safe.png"],
        stats: { updated: 1710000000, added: 1710000000 },
      },
    ],
  });
  await until(() => $("packs-grid").querySelectorAll(".pack-card").length === 3, "catalog cards");

  for (const id of ["unsafe-js", "unsafe-mixed"]) {
    const card = window.document.querySelector(`[data-pack-id="${id}"]`);
    assert.equal(card.querySelector("a.pack-source"), null, `${id} must omit unsafe source link`);
    assert.equal(card.querySelector("a.btn"), null, `${id} must omit unsafe ZIP link`);
    assert.equal(card.querySelector("img.pack-img"), null, `${id} must omit unsafe preview image`);
  }

  const safeCard = window.document.querySelector('[data-pack-id="safe-pack"]');
  assert.equal(safeCard.querySelector("a.pack-source")?.getAttribute("href"), "https://github.com/example/safe-pack");
  assert.equal(
    safeCard.querySelector("a.btn")?.getAttribute("href"),
    "https://up.momentum-fw.dev/builds/asset-packs/safe/download/safe.zip",
  );
  assert.equal(safeCard.querySelector("img.pack-img")?.getAttribute("src"), "https://up.momentum-fw.dev/p/safe.png");
});
