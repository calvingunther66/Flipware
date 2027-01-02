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
      flipper.onData((d) => {
        if (this.closed) return;
        try {
          controller.enqueue(d);
        } catch {
          /* port already errored/closed */
        }
      });
    },
    async setSignals() {},
    async close() {
      this.closed = true;
      this.readable = null;
    },
    disconnect() {
      this.closed = true;
      try {
        controller?.error(new Error("The device has been lost."));
      } catch {
        /* ignore */
      }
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
        source_url: "https://github.com/example/alpha-pack",
        files: [
          {
            url: "https://up.momentum-fw.dev/builds/asset-packs/alpha/download/alpha.zip",
            type: "pack_zip",
            sha256: "1".repeat(64),
          },
          { url: urlA, type: "pack_targz", sha256: shaA },
        ],
        preview_urls: ["https://up.momentum-fw.dev/p/1.gif", "https://up.momentum-fw.dev/p/2.png"],
        stats: {
          packs: 1,
          anims: 12,
          icons: 4,
          fonts: ["Primary"],
          folders: ["Alpha"],
          updated: 1730000000,
          added: 1710000000,
        },
      },
      {
        id: "beta",
        name: "Beta Pack",
        author: "Milo",
        description: "Minimal icons",
        files: [
          {
            url: "https://up.momentum-fw.dev/builds/asset-packs/beta/download/beta.zip",
            type: "pack_zip",
            sha256: "2".repeat(64),
          },
          { url: urlB, type: "pack_targz", sha256: shaB },
        ],
        preview_urls: ["https://up.momentum-fw.dev/p/b1.png"],
        stats: {
          packs: 1,
          anims: 0,
          icons: 20,
          fonts: [],
          folders: ["Beta"],
          updated: 1720000000,
          added: 1725000000,
        },
      },
    ],
  };
}

async function openPage({
  flipperOpts = {},
  serial = true,
  seedFlipper = null,
  fetchHook = null,
  getPorts = null,
  manualDisconnected = false,
  packs = null,
} = {}) {
  const cat = sampleCatalog();
  if (packs) cat.packs = packs;
  const dom = new JSDOM(html, { url: "https://flipware-fw.dev/asset-packs/" });
  const { window } = dom;
  if (manualDisconnected) window.sessionStorage.setItem(MANUAL_DISCONNECT_KEY, "1");
  const flipper = new MockFlipper(await loadProto(), flipperOpts);
  if (seedFlipper) seedFlipper(flipper, cat);

  const fetchMock = async (url, init) => {
    if (fetchHook) {
      const custom = await fetchHook(String(url), cat, init);
      if (custom) return custom;
    }
    const s = String(url);
    if (s === "/api/asset-packs") return Response.json({ packs: cat.packs });
    if (s.startsWith("/api/asset-packs/download?")) {
      const target = new URL(s, "https://flipware-fw.dev").searchParams.get("url");
      const bytes = cat.bytes.get(target);
      if (bytes)
        return new Response(bytes, { headers: { "content-length": String(bytes.length) } });
      return Response.json({ error: "not allowlisted" }, { status: 400 });
    }
    return new Response("{}", { status: 404 });
  };

  Object.defineProperty(window, "isSecureContext", { value: true });
  let requestCount = 0;
  let lastPort = null;
  const nav = serial
    ? {
        serial: {
          requestPort: async () => {
            requestCount++;
            lastPort = fakePort(flipper);
            return lastPort;
          },
          getPorts: async () => (getPorts ? getPorts(flipper) : []),
        },
      }
    : {};
  Object.assign(globalThis, {
    window,
    document: window.document,
    fetch: fetchMock,
    HTMLElement: window.HTMLElement,
  });
  Object.defineProperty(globalThis, "navigator", { value: nav, configurable: true });
  window.gtag = () => {};

  await import(`../public/js/packs-page.js?${Math.random()}`);
  const $ = (id) => window.document.getElementById(id);
  return { window, $, flipper, cat, getRequestCount: () => requestCount, getPort: () => lastPort };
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

  // Search filters cards (debounced)
  $("pack-search").value = "cyberpunk";
  $("pack-search").dispatchEvent(new window.Event("input"));
  await until(() => $("packs-grid").querySelectorAll(".pack-card").length === 1, "search filtered");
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
  const alphaUpdate = window.document.querySelector(
    '[data-pack-id="alpha"] [data-action="update"]',
  );
  const betaInstall = window.document.querySelector(
    '[data-pack-id="beta"] [data-action="install"]',
  );
  assert.ok(alphaUpdate, "alpha should show Update button");
  assert.ok(betaInstall, "beta should show Install button");

  // Click Update on alpha
  alphaUpdate.click();
  await until(
    () => window.document.querySelector('[data-pack-id="alpha"] [data-action="reflash"]'),
    "alpha updated",
  );
  assert.equal(flipper.dirs.has(`${PACKS_DIR}/AlphaOld`), false, "old folder removed on update");
  assert.equal(flipper.files.has(`${TMP_DIR}/alpha.tar.gz`), false, "tmp archive removed");

  // Click Install on beta
  window.document.querySelector('[data-pack-id="beta"] [data-action="install"]').click();
  await until(
    () => window.document.querySelector('[data-pack-id="beta"] [data-action="reflash"]'),
    "beta installed",
  );
  assert.match($("device-summary").textContent, /2 packs installed/);

  // Click Remove on beta
  window.document.querySelector('[data-pack-id="beta"] [data-action="remove"]').click();
  window.document.getElementById("confirm-ok").click();
  await until(
    () => window.document.querySelector('[data-pack-id="beta"] [data-action="install"]'),
    "beta removed",
  );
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
  const alphaUpdateFirmware = window.document.querySelector(
    '[data-pack-id="alpha"] a[href="/update/"]',
  );
  assert.equal(alphaUpdateFirmware.textContent, "Update firmware");
  assert.equal(alphaUpdateFirmware.getAttribute("aria-label"), "Update firmware for Alpha Pack");
  assert.equal(
    window.document.querySelector('[data-action="install"]'),
    null,
    "should not offer Install on protobuf < 0.23",
  );
});

test("exposes visible form labels, dot aria-current, contextual link names, pack-scoped action labels, carousel announcements, and progressbar semantics", async () => {
  let releaseDownload;
  const downloadGate = new Promise((resolve) => {
    releaseDownload = resolve;
  });

  const { window, $ } = await openPage({
    seedFlipper: (f) => {
      f.dirs.add(PACKS_DIR);
      f.dirs.add(MANIFESTS_DIR);
      f.dirs.add(`${PACKS_DIR}/BetaOld`);
      f.files.set(
        `${MANIFESTS_DIR}/beta.pack`,
        enc.encode(JSON.stringify({ sha256: "0".repeat(64), folders: ["BetaOld"] })),
      );
    },
    fetchHook: async (url, cat) => {
      if (!url.startsWith("/api/asset-packs/download?")) return null;
      const target = new URL(url, "https://flipware-fw.dev").searchParams.get("url");
      const bytes = cat.bytes.get(target);
      if (!bytes) return null;
      const mid = Math.max(1, Math.floor(bytes.length / 2));
      const stream = new ReadableStream({
        async start(controller) {
          controller.enqueue(bytes.subarray(0, mid));
          await downloadGate;
          controller.enqueue(bytes.subarray(mid));
          controller.close();
        },
      });
      return new Response(stream, { headers: { "content-length": String(bytes.length) } });
    },
  });

  await until(() => $("packs-grid").querySelectorAll(".pack-card").length === 2, "catalog cards");

  // Visible form labels for #pack-search and #pack-sort
  const searchLabel = window.document.querySelector('label[for="pack-search"]');
  const sortLabel = window.document.querySelector('label[for="pack-sort"]');
  assert.ok(searchLabel && searchLabel.textContent.trim().length > 0, "visible search label");
  assert.ok(sortLabel && sortLabel.textContent.trim().length > 0, "visible sort label");
  assert.equal(searchLabel.classList.contains("sr-only"), false);
  assert.equal(sortLabel.classList.contains("sr-only"), false);
  assert.equal(searchLabel.control, $("pack-search"));
  assert.equal(sortLabel.control, $("pack-sort"));

  // Contextual aria-label on Source, Download ZIP, and disconnected Connect controls
  const alphaCard = window.document.querySelector('[data-pack-id="alpha"]');
  const betaCard = window.document.querySelector('[data-pack-id="beta"]');
  const sourceLink = alphaCard.querySelector(".pack-source");
  assert.ok(sourceLink, "Source link rendered");
  assert.equal(sourceLink.textContent, "Source");
  assert.equal(sourceLink.getAttribute("aria-label"), "Source for Alpha Pack");

  const zipLink = alphaCard.querySelector(".pack-actions a.btn");
  assert.equal(zipLink.textContent, "Download ZIP");
  assert.equal(zipLink.getAttribute("aria-label"), "Download ZIP for Alpha Pack");

  const alphaConnect = alphaCard.querySelector('[data-action="connect"]');
  const betaConnect = betaCard.querySelector('[data-action="connect"]');
  assert.equal(alphaConnect.textContent, "Connect");
  assert.equal(alphaConnect.getAttribute("aria-label"), "Connect for Alpha Pack");
  assert.equal(betaConnect.textContent, "Connect");
  assert.equal(betaConnect.getAttribute("aria-label"), "Connect for Beta Pack");

  // Carousel controls include packName, update aria-current, and announce slide changes politely
  const prevBtn = alphaCard.querySelector(".carousel-prev");
  const nextBtn = alphaCard.querySelector(".carousel-next");
  assert.equal(prevBtn.getAttribute("aria-label"), "Previous preview for Alpha Pack");
  assert.equal(nextBtn.getAttribute("aria-label"), "Next preview for Alpha Pack");

  const dots = [...alphaCard.querySelectorAll(".pack-dot")];
  assert.equal(dots.length, 2);
  assert.equal(dots[0].getAttribute("aria-label"), "Preview 1 of 2 for Alpha Pack");
  assert.equal(dots[1].getAttribute("aria-label"), "Preview 2 of 2 for Alpha Pack");
  assert.equal(dots[0].getAttribute("aria-current"), "true");
  assert.equal(dots[1].getAttribute("aria-current"), null);

  nextBtn.focus();
  nextBtn.click();
  assert.equal(dots[0].getAttribute("aria-current"), null);
  assert.equal(dots[1].getAttribute("aria-current"), "true");
  const polite = $("a11y-announce-polite");
  assert.ok(polite, "shared polite region mounted");
  await until(
    () => polite.textContent === "Alpha Pack preview 2 of 2",
    "carousel preview announcement flushed",
  );
  assert.equal(window.document.activeElement, nextBtn, "slide announcement must not move focus");

  // Clicking the already-active dot does not re-announce
  polite.textContent = "";
  dots[1].click();
  assert.equal(polite.textContent, "", "clicking active dot must not emit duplicate announcement");

  prevBtn.click();
  await until(() => polite.textContent === "Alpha Pack preview 1 of 2", "announcement");
  assert.equal(polite.textContent, "Alpha Pack preview 1 of 2");

  // Connect and inspect pack-scoped aria-label across Install, Update, Remove, Queued…, and Reflash
  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");

  const alphaInstall = alphaCard.querySelector('[data-action="install"]');
  assert.equal(alphaInstall.textContent, "Install");
  assert.equal(alphaInstall.getAttribute("aria-label"), "Install Alpha Pack");

  const betaUpdate = betaCard.querySelector('[data-action="update"]');
  const betaRemove = betaCard.querySelector('[data-action="remove"]');
  assert.equal(betaUpdate.textContent, "Update");
  assert.equal(betaUpdate.getAttribute("aria-label"), "Update Beta Pack");
  assert.equal(betaRemove.textContent, "Remove");
  assert.equal(betaRemove.getAttribute("aria-label"), "Remove Beta Pack");

  // Start install on alpha and queue update on beta
  alphaInstall.click();
  await until(
    () => window.document.querySelector('[data-pack-id="alpha"] .bar[role="progressbar"]'),
    "active progressbar rendered",
  );

  betaUpdate.click();
  await until(
    () => betaCard.querySelector('[data-action="cancel"]')?.textContent === "Queued · Cancel",
    "beta queued cancel button rendered",
  );
  const betaQueuedBadge = betaCard.querySelector(".pack-badge-queued");
  assert.ok(betaQueuedBadge, "queued pack card should render visible Queued badge");
  assert.equal(betaQueuedBadge.textContent, "Queued");
  const betaQueued = betaCard.querySelector('[data-action="cancel"]');
  assert.equal(betaQueued.disabled, false);
  assert.equal(betaQueued.textContent, "Queued · Cancel");
  assert.equal(betaQueued.getAttribute("aria-label"), "Cancel queued Beta Pack");

  const bar = window.document.querySelector('[data-pack-id="alpha"] .bar');
  assert.equal(bar.getAttribute("role"), "progressbar");
  assert.equal(bar.getAttribute("aria-label"), "Alpha Pack progress");
  assert.equal(bar.getAttribute("aria-valuemin"), "0");
  assert.equal(bar.getAttribute("aria-valuemax"), "100");
  const now = Number(bar.getAttribute("aria-valuenow"));
  assert.ok(
    Number.isInteger(now) && now >= 0 && now <= 100,
    `expected integer 0..100 aria-valuenow, got ${bar.getAttribute("aria-valuenow")}`,
  );
  assert.ok(bar.getAttribute("aria-valuetext").length > 0, "aria-valuetext populated");

  releaseDownload();
  await until(
    () => window.document.querySelector('[data-pack-id="alpha"] [data-action="reflash"]'),
    "alpha installed",
  );
  await until(
    () => window.document.querySelector('[data-pack-id="beta"] [data-action="reflash"]'),
    "beta updated",
  );

  const alphaReflash = alphaCard.querySelector('[data-action="reflash"]');
  const alphaRemove = alphaCard.querySelector('[data-action="remove"]');
  assert.equal(alphaReflash.textContent, "Reflash");
  assert.equal(alphaReflash.getAttribute("aria-label"), "Reflash Alpha Pack");
  assert.equal(alphaRemove.textContent, "Remove");
  assert.equal(alphaRemove.getAttribute("aria-label"), "Remove Alpha Pack");
});

test("syncCardConnectButtons updates aria-label across Connecting…/Reconnecting… transitions and falls back to pack.id", async () => {
  let releaseAutoOpen;
  const autoOpenGate = new Promise((resolve) => {
    releaseAutoOpen = resolve;
  });
  let releaseManualOpen;
  const manualOpenGate = new Promise((resolve) => {
    releaseManualOpen = resolve;
  });

  const makeGatedFailPort = (gate) => ({
    getInfo: () => USB_FILTER,
    async open() {
      await gate;
      const err = new Error("Port open denied");
      err.name = "SecurityError";
      throw err;
    },
    async close() {},
  });

  const cat = sampleCatalog();
  const unnamedPack = {
    ...cat.packs[0],
    id: "unnamed-pack",
    name: "",
  };
  const dom = new JSDOM(html, { url: "https://flipware-fw.dev/asset-packs/" });
  const { window } = dom;

  const fetchMock = async (url) => {
    if (String(url) === "/api/asset-packs")
      return Response.json({ packs: [unnamedPack, cat.packs[1]] });
    return new Response("{}", { status: 404 });
  };

  Object.defineProperty(window, "isSecureContext", { value: true });
  const nav = {
    serial: {
      requestPort: async () => makeGatedFailPort(manualOpenGate),
      getPorts: async () => [makeGatedFailPort(autoOpenGate)],
    },
  };
  Object.assign(globalThis, {
    window,
    document: window.document,
    fetch: fetchMock,
    HTMLElement: window.HTMLElement,
  });
  Object.defineProperty(globalThis, "navigator", { value: nav, configurable: true });
  window.gtag = () => {};

  await import(`../public/js/packs-page.js?${Math.random()}`);
  const $ = (id) => window.document.getElementById(id);
  await until(() => $("packs-grid").querySelectorAll(".pack-card").length === 2, "catalog cards");

  // During initial auto-reconnect, card connect buttons should expose Reconnecting… + packName
  const unnamedCard = window.document.querySelector('[data-pack-id="unnamed-pack"]');
  const betaCard = window.document.querySelector('[data-pack-id="beta"]');
  const unnamedConnect = unnamedCard.querySelector('[data-action="connect"]');
  const betaConnect = betaCard.querySelector('[data-action="connect"]');

  await until(() => betaConnect.textContent === "Reconnecting…", "Reconnecting… state");
  assert.equal(unnamedConnect.textContent, "Reconnecting…");
  assert.equal(unnamedConnect.getAttribute("aria-label"), "Reconnecting… for unnamed-pack");
  assert.equal(betaConnect.textContent, "Reconnecting…");
  assert.equal(betaConnect.getAttribute("aria-label"), "Reconnecting… for Beta Pack");

  // Carousel controls and announcements fall back to pack.id when pack.name is empty
  assert.equal(
    unnamedCard.querySelector(".carousel-prev").getAttribute("aria-label"),
    "Previous preview for unnamed-pack",
  );
  assert.equal(
    unnamedCard.querySelector(".carousel-next").getAttribute("aria-label"),
    "Next preview for unnamed-pack",
  );
  assert.equal(
    unnamedCard.querySelector(".pack-dot").getAttribute("aria-label"),
    "Preview 1 of 2 for unnamed-pack",
  );
  unnamedCard.querySelector(".carousel-next").click();
  await until(
    () => $("a11y-announce-polite")?.textContent === "unnamed-pack preview 2 of 2",
    "unnamed-pack preview announcement flushed",
  );

  // Finish auto-reconnect with open error -> returns to Connect
  releaseAutoOpen();
  await until(() => betaConnect.textContent === "Connect", "reverted to Connect");
  assert.equal(unnamedConnect.getAttribute("aria-label"), "Connect for unnamed-pack");
  assert.equal(betaConnect.getAttribute("aria-label"), "Connect for Beta Pack");

  // Manual connect transitions to Connecting… and then back to Connect on open error
  betaConnect.click();
  await until(() => betaConnect.textContent === "Connecting…", "Connecting… state");
  assert.equal(unnamedConnect.getAttribute("aria-label"), "Connecting… for unnamed-pack");
  assert.equal(betaConnect.getAttribute("aria-label"), "Connecting… for Beta Pack");

  releaseManualOpen();
  await until(() => betaConnect.textContent === "Connect", "back to Connect after error");
  assert.equal(unnamedConnect.getAttribute("aria-label"), "Connect for unnamed-pack");
  assert.equal(betaConnect.getAttribute("aria-label"), "Connect for Beta Pack");
});

test("disconnected pack cards render Connect button when Web Serial is available and connect on click", async () => {
  const { window, $, getRequestCount } = await openPage({ serial: true });
  await until(() => $("packs-grid").querySelectorAll(".pack-card").length === 2, "catalog cards");

  const cardConnectBtns = window.document.querySelectorAll('.pack-card [data-action="connect"]');
  assert.equal(
    cardConnectBtns.length,
    2,
    "each disconnected pack card should render a Connect button",
  );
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
  await until(
    () => $("connect-status").textContent === "Auto-connected via USB.",
    "packs auto-reconnect",
  );
  assert.equal(getRequestCount(), 0, "requestPort must not be called for auto-reconnect");
  assert.ok(window.document.querySelector('[data-pack-id="alpha"] [data-action="install"]'));

  window.dispatchEvent(new window.Event("pagehide"));
  await until(() => port.closed === true, "pagehide closes port");
  assert.ok(
    flipper.received.some((m) => m.content === "stopSession"),
    "pagehide should stop RPC session",
  );
  assert.equal(window.sessionStorage.getItem(MANUAL_DISCONNECT_KEY), null);

  // Manual disconnect persists opt-out flag
  const { window: w2, $: $2 } = await openPage({ getPorts: (f) => [fakePort(f)] });
  await until(
    () => $2("connect-status").textContent === "Auto-connected via USB.",
    "second load auto-reconnect",
  );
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

test("streamed fetchArchive chunks patch pack card in place, preserve .pack-preview and .carousel-next focus, and transfer device bar focus", async () => {
  const cat = sampleCatalog();
  const dom = new JSDOM(html, { url: "https://flipware-fw.dev/asset-packs/" });
  const { window } = dom;
  const flipper = new MockFlipper(await loadProto());

  let pushChunk;
  let closeStream;
  const fetchMock = async (url) => {
    const s = String(url);
    if (s === "/api/asset-packs") return Response.json({ packs: cat.packs });
    if (s.startsWith("/api/asset-packs/download?")) {
      const target = new URL(s, "https://flipware-fw.dev").searchParams.get("url");
      const bytes = cat.bytes.get(target);
      if (bytes) {
        const stream = new ReadableStream({
          start(controller) {
            pushChunk = (slice) => controller.enqueue(slice);
            closeStream = () => controller.close();
          },
        });
        return new Response(stream, { headers: { "content-length": String(bytes.length) } });
      }
      return Response.json({ error: "not allowlisted" }, { status: 400 });
    }
    return new Response("{}", { status: 404 });
  };

  Object.defineProperty(window, "isSecureContext", { value: true });
  const nav = { serial: { requestPort: async () => fakePort(flipper) } };
  Object.assign(globalThis, {
    window,
    document: window.document,
    fetch: fetchMock,
    HTMLElement: window.HTMLElement,
  });
  Object.defineProperty(globalThis, "navigator", { value: nav, configurable: true });
  window.gtag = () => {};

  await import(`../public/js/packs-page.js?${Math.random()}`);
  const $ = (id) => window.document.getElementById(id);
  await until(() => $("packs-grid").querySelectorAll(".pack-card").length === 2, "catalog cards");

  // Connect transfers focus from #connect to #disconnect
  $("connect").focus();
  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");
  assert.equal(
    window.document.activeElement,
    $("disconnect"),
    "focus moves to #disconnect on connect",
  );

  const alphaCard = window.document.querySelector('[data-pack-id="alpha"]');
  const betaCard = window.document.querySelector('[data-pack-id="beta"]');
  const alphaPreview = alphaCard.querySelector(".pack-preview");
  const betaPreview = betaCard.querySelector(".pack-preview");
  const carouselNext = alphaCard.querySelector(".carousel-next");

  // Start installing alpha while focused on its .carousel-next button
  carouselNext.focus();
  alphaCard.querySelector('[data-action="install"]').click();
  await until(() => typeof pushChunk === "function", "stream started");

  const bytesA = cat.bytes.get(cat.packs[0].files[1].url);
  const mid = Math.floor(bytesA.length / 2);
  pushChunk(bytesA.subarray(0, mid));
  await new Promise((r) => setTimeout(r, 20));
  assert.equal(
    window.document.activeElement,
    carouselNext,
    "focus stays on .carousel-next after chunk 1",
  );
  assert.equal(
    alphaCard.querySelector(".pack-preview"),
    alphaPreview,
    ".pack-preview node is not recreated",
  );
  assert.equal(
    window.document.querySelector('[data-pack-id="beta"]'),
    betaCard,
    "sibling card node is not recreated",
  );
  assert.equal(
    betaCard.querySelector(".pack-preview"),
    betaPreview,
    "sibling .pack-preview node is not recreated",
  );

  pushChunk(bytesA.subarray(mid));
  closeStream();
  await until(() => alphaCard.querySelector('[data-action="reflash"]'), "alpha installed");
  assert.equal(
    window.document.activeElement,
    carouselNext,
    "focus stays on .carousel-next after install finishes",
  );
  assert.equal(
    alphaCard.querySelector(".pack-preview"),
    alphaPreview,
    ".pack-preview identity preserved",
  );

  // Disconnect transfers focus from #disconnect back to #connect
  $("disconnect").focus();
  $("disconnect").click();
  await until(() => !$("connect").hidden, "disconnected");
  assert.equal(
    window.document.activeElement,
    $("connect"),
    "focus returns to #connect on disconnect",
  );
});

test("Live screen modal on /asset-packs/ streams only while open, rotates, exports PNG, and restores focus on close", async () => {
  const { window, $, flipper } = await openPage();
  const canvasOps = { putImageData: [], drawImage: [], fillRect: [] };
  window.HTMLCanvasElement.prototype.getContext = function (kind) {
    if (kind !== "2d") return null;
    return {
      createImageData: (w, h) => ({ width: w, height: h, data: new Uint8ClampedArray(w * h * 4) }),
      putImageData: (img) => canvasOps.putImageData.push({ width: img.width, height: img.height }),
      clearRect: () => {},
      fillRect: (x, y, w, h) => canvasOps.fillRect.push({ w, h }),
      drawImage: (src, x, y, w, h) => canvasOps.drawImage.push({ w, h }),
    };
  };
  window.HTMLCanvasElement.prototype.toDataURL = () => "data:image/png;base64,iVBORw0KGgo=";

  await until(() => $("packs-grid").querySelectorAll(".pack-card").length === 2, "catalog cards");
  assert.equal($("live-screen-btn").hidden, true, "Live screen hidden while disconnected");

  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");
  assert.equal(flipper.streaming, false, "must not start screen stream on connect");

  const liveBtn = $("live-screen-btn");
  assert.equal(liveBtn.hidden, false);
  assert.equal(liveBtn.disabled, false);

  liveBtn.click();
  await until(
    () => flipper.streaming && canvasOps.putImageData.length >= 1,
    "stream started on modal open",
  );
  const dialog = $("live-screen-dialog");
  assert.equal(dialog.hasAttribute("open"), true);

  const modalCanvas = dialog.querySelector(".live-modal-canvas");
  assert.equal(modalCanvas.width, 128);
  assert.equal(modalCanvas.height, 64);

  dialog.querySelector(".live-modal-rotate").click();
  assert.equal(modalCanvas.width, 64);
  assert.equal(modalCanvas.height, 128);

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
  assert.equal(downloaded?.download, "flipper-screen.png");
  assert.ok(canvasOps.drawImage.some((d) => d.w === 256 && d.h === 512));

  dialog.querySelector(".live-modal-close").click();
  await until(() => !flipper.streaming, "stream stopped on modal close");
  assert.equal(dialog.hasAttribute("open"), false);
  assert.equal(window.document.activeElement, liveBtn, "focus returns to Live screen button");
  assert.ok(flipper.received.some((m) => m.content === "guiStopScreenStreamRequest"));
});

test("/asset-packs/ omits aria-live on #packs-grid, debounces counts, and routes #proto-warning to assertive announcer", async () => {
  const { window, $ } = await openPage({ flipperOpts: { protoMajor: 0, protoMinor: 22 } });
  await until(() => $("packs-grid").querySelectorAll(".pack-card").length === 2, "catalog cards");

  assert.equal(
    $("packs-grid").getAttribute("aria-live"),
    null,
    "#packs-grid must not have aria-live",
  );
  assert.equal(
    $("proto-warning").getAttribute("role"),
    null,
    "#proto-warning relies on shared assertive announcer",
  );

  const search = $("pack-search");
  search.value = "al";
  search.dispatchEvent(new window.Event("input", { bubbles: true }));
  search.value = "alpha";
  search.dispatchEvent(new window.Event("input", { bubbles: true }));

  const polite = $("a11y-announce-polite");
  assert.ok(polite, "shared polite region mounted");
  assert.equal(polite.textContent, "", "count announcement debounced while typing");

  await new Promise((r) => setTimeout(r, 360));
  await until(() => /Showing 1 asset pack.*alpha/i.test(polite.textContent), "announcement");
  assert.match(polite.textContent, /Showing 1 asset pack.*alpha/i);

  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");
  const assertive = $("a11y-announce-assertive");
  assert.ok(assertive, "shared assertive region mounted");
  assert.match(assertive.textContent, /v0\.22/);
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
        files: [
          {
            url: "https://up.momentum-fw.dev/builds/asset-packs/safe/download/safe.zip",
            type: "pack_zip",
            sha256: "3".repeat(64),
          },
        ],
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
  assert.equal(
    safeCard.querySelector("a.pack-source")?.getAttribute("href"),
    "https://github.com/example/safe-pack",
  );
  assert.equal(
    safeCard.querySelector("a.btn")?.getAttribute("href"),
    "https://up.momentum-fw.dev/builds/asset-packs/safe/download/safe.zip",
  );
  assert.equal(
    safeCard.querySelector("img.pack-img")?.getAttribute("src"),
    "https://up.momentum-fw.dev/p/safe.png",
  );
});

test("multi-chunk pack install patches progress in place without rebuilding sibling cards or carousels", async () => {
  // 24 KiB archive triggers multiple HTTP chunks and multiple 8 KiB RPC writeFile batches.
  const largeBytes = new Uint8Array(24 * 1024);
  for (let i = 0; i < largeBytes.length; i++) largeBytes[i] = i & 0xff;
  const largeSha = sha(largeBytes);
  const urlA = "https://up.momentum-fw.dev/builds/asset-packs/alpha/download/alpha.tar.gz";

  const cat = sampleCatalog();
  cat.packs[0].files[1].sha256 = largeSha;

  const dom = new JSDOM(html, { url: "https://flipware-fw.dev/asset-packs/" });
  const { window } = dom;
  const flipper = new MockFlipper(await loadProto(), {});

  let releaseDownload;
  const downloadGate = new Promise((r) => (releaseDownload = r));
  let sentChunks = 0;

  const fetchMock = async (url) => {
    const s = String(url);
    if (s === "/api/asset-packs") return Response.json({ packs: cat.packs });
    if (s.startsWith("/api/asset-packs/download?")) {
      const target = new URL(s, "https://flipware-fw.dev").searchParams.get("url");
      if (target === urlA) {
        let offset = 0;
        const stream = new ReadableStream({
          async pull(controller) {
            if (offset >= largeBytes.length) {
              controller.close();
              return;
            }
            if (sentChunks === 1) await downloadGate;
            const end = Math.min(largeBytes.length, offset + 4096);
            controller.enqueue(largeBytes.subarray(offset, end));
            offset = end;
            sentChunks++;
          },
        });
        return new Response(stream, { headers: { "content-length": String(largeBytes.length) } });
      }
      return Response.json({ error: "not allowlisted" }, { status: 400 });
    }
    return new Response("{}", { status: 404 });
  };

  Object.defineProperty(window, "isSecureContext", { value: true });
  const nav = { serial: { requestPort: async () => fakePort(flipper) } };
  Object.assign(globalThis, {
    window,
    document: window.document,
    fetch: fetchMock,
    HTMLElement: window.HTMLElement,
  });
  Object.defineProperty(globalThis, "navigator", { value: nav, configurable: true });
  window.gtag = () => {};

  await import(`../public/js/packs-page.js?${Math.random()}`);
  const $ = (id) => window.document.getElementById(id);
  await until(() => $("packs-grid").querySelectorAll(".pack-card").length === 2, "catalog cards");

  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");

  // Start installing alpha
  window.document.querySelector('[data-pack-id="alpha"] [data-action="install"]').click();
  await until(
    () => window.document.querySelector('[data-pack-id="alpha"] .pack-progress-label'),
    "progress shown",
  );

  // Capture DOM node identities once active progress has started
  const alphaCard = window.document.querySelector('[data-pack-id="alpha"]');
  const alphaImg = alphaCard.querySelector(".pack-img");
  const betaCard = window.document.querySelector('[data-pack-id="beta"]');
  const betaImg = betaCard.querySelector(".pack-img");

  const observedStages = [];
  const observedWidths = [];
  let siblingMutated = false;

  const progressObserver = new window.MutationObserver(() => {
    const label = alphaCard.querySelector(".pack-progress-label");
    const fill = alphaCard.querySelector(".bar span");
    if (label && !observedStages.includes(label.textContent))
      observedStages.push(label.textContent);
    if (fill) observedWidths.push(fill.style.width);
    if (window.document.querySelector('[data-pack-id="beta"]') !== betaCard) siblingMutated = true;
    if (window.document.querySelector('[data-pack-id="alpha"]') !== alphaCard)
      siblingMutated = true;
  });
  progressObserver.observe(alphaCard.querySelector(".pack-footer"), {
    childList: true,
    subtree: true,
    characterData: true,
    attributes: true,
  });

  // Also ensure #packs-grid itself is not rebuilt during progress ticks
  let gridRebuildsDuringProgress = 0;
  const gridObserver = new window.MutationObserver(() => {
    // Ignore the final completion render after progress finishes
    if (window.document.querySelector('[data-pack-id="alpha"] .pack-progress')) {
      gridRebuildsDuringProgress++;
    }
  });
  gridObserver.observe($("packs-grid"), { childList: true });

  // Release remaining download chunks and let full upload + extract + manifest complete
  releaseDownload();
  await until(
    () => window.document.querySelector('[data-pack-id="alpha"] [data-action="reflash"]'),
    "alpha installed",
  );

  progressObserver.disconnect();
  gridObserver.disconnect();

  assert.equal(
    siblingMutated,
    false,
    "sibling and active cards must keep DOM identity during progress",
  );
  assert.equal(
    gridRebuildsDuringProgress,
    0,
    "packs-grid must not be rebuilt during progress ticks",
  );
  assert.ok(alphaImg, "active card preview image should have been captured");
  assert.ok(betaImg, "sibling card preview image should have been captured");
  assert.ok(
    observedStages.some((s) => s.startsWith("Downloading…")),
    `expected download progress stage, got ${JSON.stringify(observedStages)}`,
  );
  assert.ok(
    observedStages.some((s) => s.startsWith("Uploading to Flipper…")),
    `expected upload progress stage, got ${JSON.stringify(observedStages)}`,
  );
  assert.ok(
    observedStages.includes("Extracting on Flipper…"),
    `expected extract stage, got ${JSON.stringify(observedStages)}`,
  );
  assert.ok(
    observedStages.includes("Writing manifest…"),
    `expected manifest stage, got ${JSON.stringify(observedStages)}`,
  );
  assert.ok(
    observedWidths.some((w) => w === "100%"),
    `expected 100% bar width, got ${JSON.stringify(observedWidths)}`,
  );
  assert.ok(
    window.document.querySelector('[data-pack-id="alpha"] [data-action="remove"]'),
    "completed card should show Remove button",
  );
});

test("filtering out active pack mid-transfer skips DOM writes safely and restores live progress on clear", async () => {
  const largeBytes = new Uint8Array(16 * 1024);
  for (let i = 0; i < largeBytes.length; i++) largeBytes[i] = (i * 3) & 0xff;
  const largeSha = sha(largeBytes);
  const urlA = "https://up.momentum-fw.dev/builds/asset-packs/alpha/download/alpha.tar.gz";

  const cat = sampleCatalog();
  cat.packs[0].files[1].sha256 = largeSha;

  const dom = new JSDOM(html, { url: "https://flipware-fw.dev/asset-packs/" });
  const { window } = dom;
  const flipper = new MockFlipper(await loadProto(), {});

  let releaseSecondChunk;
  const secondChunkGate = new Promise((r) => (releaseSecondChunk = r));
  let releaseThirdChunk;
  const thirdChunkGate = new Promise((r) => (releaseThirdChunk = r));
  let chunkIndex = 0;

  const fetchMock = async (url) => {
    const s = String(url);
    if (s === "/api/asset-packs") return Response.json({ packs: cat.packs });
    if (s.startsWith("/api/asset-packs/download?")) {
      const target = new URL(s, "https://flipware-fw.dev").searchParams.get("url");
      if (target === urlA) {
        let offset = 0;
        const stream = new ReadableStream({
          async pull(controller) {
            if (offset >= largeBytes.length) {
              controller.close();
              return;
            }
            if (chunkIndex === 1) await secondChunkGate;
            if (chunkIndex === 2) await thirdChunkGate;
            const end = Math.min(largeBytes.length, offset + 4096);
            controller.enqueue(largeBytes.subarray(offset, end));
            offset = end;
            chunkIndex++;
          },
        });
        return new Response(stream, { headers: { "content-length": String(largeBytes.length) } });
      }
      return Response.json({ error: "not allowlisted" }, { status: 400 });
    }
    return new Response("{}", { status: 404 });
  };

  Object.defineProperty(window, "isSecureContext", { value: true });
  const nav = { serial: { requestPort: async () => fakePort(flipper) } };
  Object.assign(globalThis, {
    window,
    document: window.document,
    fetch: fetchMock,
    HTMLElement: window.HTMLElement,
  });
  Object.defineProperty(globalThis, "navigator", { value: nav, configurable: true });
  window.gtag = () => {};

  await import(`../public/js/packs-page.js?${Math.random()}`);
  const $ = (id) => window.document.getElementById(id);
  await until(() => $("packs-grid").querySelectorAll(".pack-card").length === 2, "catalog cards");

  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");

  window.document.querySelector('[data-pack-id="alpha"] [data-action="install"]').click();
  await until(
    () =>
      window.document
        .querySelector('[data-pack-id="alpha"] .pack-progress-label')
        ?.textContent.includes("25%"),
    "25% progress",
  );

  // Filter out alpha while transfer is active
  $("pack-search").value = "minimal";
  $("pack-search").dispatchEvent(new window.Event("input"));
  await until(
    () => window.document.querySelector('[data-pack-id="alpha"]') === null,
    "alpha filtered out",
  );
  assert.equal(
    window.document.querySelector('[data-pack-id="alpha"]'),
    null,
    "alpha should be filtered out",
  );

  // Advance transfer while alpha is hidden (must not throw)
  releaseSecondChunk();
  await until(() => chunkIndex >= 2, "second chunk streamed while hidden");
  await new Promise((r) => setTimeout(r, 20));

  // Clear filter and verify alpha restores with live 50% progress
  $("pack-search").value = "";
  $("pack-search").dispatchEvent(new window.Event("input"));
  await until(
    () => window.document.querySelector('[data-pack-id="alpha"] .pack-progress-label') !== null,
    "alpha progress restored",
  );
  const restoredLabel = window.document.querySelector(
    '[data-pack-id="alpha"] .pack-progress-label',
  );
  assert.ok(restoredLabel, "alpha progress should be restored when filter is cleared");
  assert.match(restoredLabel.textContent, /50%/);

  // Finish install cleanly
  releaseThirdChunk();
  await until(
    () => window.document.querySelector('[data-pack-id="alpha"] [data-action="reflash"]'),
    "alpha installed",
  );
});

test("disconnecting mid-install cancels pending animation frame so stale progress never overwrites UI", async () => {
  const largeBytes = new Uint8Array(16 * 1024);
  const largeSha = sha(largeBytes);
  const urlA = "https://up.momentum-fw.dev/builds/asset-packs/alpha/download/alpha.tar.gz";

  const cat = sampleCatalog();
  cat.packs[0].files[1].sha256 = largeSha;

  const dom = new JSDOM(html, { url: "https://flipware-fw.dev/asset-packs/" });
  const { window } = dom;
  const flipper = new MockFlipper(await loadProto(), {});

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

  let releaseDownload;
  const downloadGate = new Promise((r) => (releaseDownload = r));

  try {
    const fetchMock = async (url) => {
      const s = String(url);
      if (s === "/api/asset-packs") return Response.json({ packs: cat.packs });
      if (s.startsWith("/api/asset-packs/download?")) {
        const target = new URL(s, "https://flipware-fw.dev").searchParams.get("url");
        if (target === urlA) {
          const stream = new ReadableStream({
            async pull(controller) {
              await downloadGate;
              controller.close();
            },
          });
          return new Response(stream, { headers: { "content-length": String(largeBytes.length) } });
        }
      }
      return new Response("{}", { status: 404 });
    };

    Object.defineProperty(window, "isSecureContext", { value: true });
    const nav = { serial: { requestPort: async () => fakePort(flipper) } };
    Object.assign(globalThis, {
      window,
      document: window.document,
      fetch: fetchMock,
      HTMLElement: window.HTMLElement,
    });
    Object.defineProperty(globalThis, "navigator", { value: nav, configurable: true });
    window.gtag = () => {};

    await import(`../public/js/packs-page.js?${Math.random()}`);
    const $ = (id) => window.document.getElementById(id);
    await until(() => $("packs-grid").querySelectorAll(".pack-card").length === 2, "catalog cards");

    $("connect").click();
    await until(() => $("connect-status").textContent === "Connected.", "connect");

    window.document.querySelector('[data-pack-id="alpha"] [data-action="install"]').click();
    await until(() => pendingFrames.size > 0, "queued animation frame");

    // Disconnect while rAF is still queued (enable button to simulate user/transport disconnect)
    $("disconnect").disabled = false;
    $("disconnect").click();
    await until(() => $("connect").hidden === false, "disconnected");

    assert.equal(
      pendingFrames.size,
      0,
      "pending animation frame should be cancelled on disconnect",
    );
    assert.ok(cancelledFrames.length >= 1, "cancelAnimationFrame should have been invoked");
    assert.equal(
      window.document.querySelector('[data-pack-id="alpha"] .pack-progress'),
      null,
      "stale progress must not render after disconnect",
    );
  } finally {
    releaseDownload?.();
    if (prevRaf !== undefined) globalThis.requestAnimationFrame = prevRaf;
    else delete globalThis.requestAnimationFrame;
    if (prevCaf !== undefined) globalThis.cancelAnimationFrame = prevCaf;
    else delete globalThis.cancelAnimationFrame;
  }
});

test("connect() sends exactly 3 RPCs before readInstalledManifests and handles old/busy protobuf responses", async () => {
  const summarize = (msgs) =>
    msgs
      .filter((m) => m.content !== "systemPingRequest")
      .map((m) => {
        if (m.content === "storageInfoRequest")
          return `storageInfoRequest(${m.storageInfoRequest.path})`;
        if (m.content === "storageListRequest")
          return `storageListRequest(${m.storageListRequest.path})`;
        return m.content;
      });

  // Normal connect: exactly 3 RPCs before readInstalledManifests starts listing MANIFESTS_DIR
  {
    const { $, flipper } = await openPage();
    await until(() => $("packs-grid").querySelectorAll(".pack-card").length === 2, "catalog cards");

    $("connect").click();
    await until(() => $("connect-status").textContent === "Connected.", "connect");

    const rpcs = summarize(flipper.received);
    const manifestsIdx = rpcs.indexOf(`storageListRequest(${MANIFESTS_DIR})`);
    assert.ok(manifestsIdx >= 0, "expected readInstalledManifests to list manifests dir");
    assert.deepEqual(rpcs.slice(0, manifestsIdx), [
      "systemDeviceInfoRequest",
      "systemProtobufVersionRequest",
      "storageInfoRequest(/ext)",
    ]);
  }

  // Ancient firmware returning ERROR_NOT_IMPLEMENTED for protobufVersion connects safely with supportsTar = false
  {
    const { window, $ } = await openPage({ flipperOpts: { protobufVersion: null } });
    await until(() => $("packs-grid").querySelectorAll(".pack-card").length === 2, "catalog cards");

    $("connect").click();
    await until(() => $("connect-status").textContent === "Connected.", "ancient connect");
    assert.equal(window.document.querySelector('[data-action="install"]'), null);
    assert.ok(window.document.querySelectorAll('a[href="/update/"]').length >= 2);
  }

  // Transient RpcError (ERROR_BUSY = 4) propagates and fails connect
  {
    const { $ } = await openPage({ flipperOpts: { protobufVersion: 4 } });
    await until(() => $("packs-grid").querySelectorAll(".pack-card").length === 2, "catalog cards");

    $("connect").click();
    await until(() => $("connect-status").className.includes("bad"), "busy error status");
    assert.match($("connect-status").textContent, /Connecting failed:/);
  }
});

test("/asset-packs/ live modal closes native dialog before focus() and moves focus to #connect on disconnect", async () => {
  const { window, $, flipper, getPort } = await openPage();
  window.HTMLCanvasElement.prototype.getContext = () => ({
    createImageData: (w, h) => ({ width: w, height: h, data: new Uint8ClampedArray(w * h * 4) }),
    putImageData: () => {},
    clearRect: () => {},
    fillRect: () => {},
    drawImage: () => {},
  });

  await until(() => $("packs-grid").querySelectorAll(".pack-card").length === 2, "catalog cards");
  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");

  const liveBtn = $("live-screen-btn");
  liveBtn.click();
  await until(() => flipper.streaming, "stream started on modal open");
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
  const origFocus = liveBtn.focus.bind(liveBtn);
  liveBtn.focus = () => {
    order.push("focus");
    origFocus();
  };
  dialog.querySelector(".live-modal-close").click();
  await until(() => !flipper.streaming, "stream stopped on modal close");
  assert.deepEqual(order, ["close", "focus"], "dialog.close() must run before opener.focus()");
  assert.equal(window.document.activeElement, liveBtn);

  // Reopen modal, then unplug Flipper -> dialog closes and focus moves to #connect fallback.
  dialog.showModal = () => {
    dialog.open = true;
    dialog.setAttribute("open", "");
  };
  liveBtn.click();
  await until(() => flipper.streaming, "stream restarted");
  assert.equal(dialog.hasAttribute("open"), true);
  getPort().disconnect();
  await until(
    () => !dialog.hasAttribute("open") && !$("connect").hidden,
    "modal closed on disconnect",
  );
  assert.equal(
    window.document.activeElement,
    $("connect"),
    "disconnect while modal open moves focus to #connect",
  );
});

test("/asset-packs/ announces queued state, throttled progress, and completion for update, install, reflash, and remove", async () => {
  let releaseAlpha;
  const alphaGate = new Promise((r) => (releaseAlpha = r));
  let gateFirstDownload = true;

  const { window, $ } = await openPage({
    seedFlipper: (f) => {
      f.dirs.add(PACKS_DIR);
      f.dirs.add(MANIFESTS_DIR);
      f.dirs.add(`${PACKS_DIR}/AlphaOld`);
      f.files.set(
        `${MANIFESTS_DIR}/alpha.pack`,
        enc.encode(JSON.stringify({ sha256: "0".repeat(64), folders: ["AlphaOld"] })),
      );
    },
    fetchHook: async (url, cat) => {
      if (!url.startsWith("/api/asset-packs/download?")) return null;
      const target = new URL(url, "https://flipware-fw.dev").searchParams.get("url");
      const bytes = cat.bytes.get(target);
      if (!bytes || !gateFirstDownload || !target.includes("alpha.tar.gz")) return null;
      gateFirstDownload = false;
      const mid = Math.max(1, Math.floor(bytes.length / 2));
      const stream = new ReadableStream({
        async start(controller) {
          controller.enqueue(bytes.subarray(0, mid));
          await alphaGate;
          controller.enqueue(bytes.subarray(mid));
          controller.close();
        },
      });
      return new Response(stream, { headers: { "content-length": String(bytes.length) } });
    },
  });
  await until(() => $("packs-grid").querySelectorAll(".pack-card").length === 2, "catalog cards");

  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");

  const searchInput = $("pack-search");
  searchInput.focus();
  assert.equal(window.document.activeElement, searchInput);

  // Start Update on alpha (gated mid-download)
  window.document.querySelector('[data-pack-id="alpha"] [data-action="update"]').click();
  await until(() => $("a11y-announce-polite") !== null, "polite region mounted");

  const polite = $("a11y-announce-polite");
  assert.equal(polite.getAttribute("role"), "status");
  assert.equal(polite.getAttribute("aria-live"), "polite");
  assert.equal(polite.getAttribute("aria-atomic"), "true");

  const announcements = [polite.textContent];
  const observer = new window.MutationObserver(() => {
    if (polite.textContent) announcements.push(polite.textContent);
  });
  observer.observe(polite, { childList: true, characterData: true, subtree: true });

  try {
    // Queue Beta Pack while Alpha Pack is active
    window.document.querySelector('[data-pack-id="beta"] [data-action="install"]').click();
    await until(() => polite.textContent === "Beta Pack queued", "Beta Pack queued announced");

    // Wait for throttled progress update (throttleMs: 1000) to flush for Alpha Pack
    await until(
      () => announcements.some((msg) => msg.startsWith("Alpha Pack: Downloading")),
      "throttled Alpha Pack progress",
      3000,
    );

    // Release Alpha Pack download and wait for Alpha update + Beta install to finish
    releaseAlpha();
    await until(
      () =>
        window.document.querySelector('[data-pack-id="alpha"] [data-action="reflash"]') &&
        window.document.querySelector('[data-pack-id="beta"] [data-action="reflash"]'),
      "alpha updated and beta installed",
    );

    assert.ok(
      announcements.includes("Alpha Pack updated"),
      `expected Alpha Pack updated in ${JSON.stringify(announcements)}`,
    );
    assert.ok(
      announcements.includes("Beta Pack installed"),
      `expected Beta Pack installed in ${JSON.stringify(announcements)}`,
    );

    // Reflash Beta Pack
    window.document.querySelector('[data-pack-id="beta"] [data-action="reflash"]').click();
    await until(
      () =>
        announcements.includes("Beta Pack reflashed") &&
        window.document.querySelector('[data-pack-id="beta"] [data-action="remove"]'),
      "beta reflashed announcement and remove button",
    );

    // Remove Beta Pack. The card is redrawn after the announcement, so wait for
    // its Remove button instead of assuming it is already there.
    await until(
      () => window.document.querySelector('[data-pack-id="beta"] [data-action="remove"]'),
      "beta remove button",
    );
    window.document.querySelector('[data-pack-id="beta"] [data-action="remove"]').click();
    window.document.getElementById("confirm-ok").click();
    searchInput.focus();
    await until(
      () => window.document.querySelector('[data-pack-id="beta"] [data-action="install"]'),
      "beta removed",
    );
    assert.ok(
      announcements.includes("Beta Pack removed"),
      `expected Beta Pack removed in ${JSON.stringify(announcements)}`,
    );

    // Focus must not be stolen by live-region updates
    assert.equal(window.document.activeElement, searchInput);
  } finally {
    releaseAlpha?.();
    observer.disconnect();
  }
});

test("/asset-packs/ moves focus to neighbor card or toolbar when single-preview or zero-preview installed card swaps to progress", async () => {
  let releaseBeta;
  const betaGate = new Promise((r) => (releaseBeta = r));

  // Case 1: Two cards; beta has 1 preview image and is installed (no carousel buttons, no source link)
  const { window, $ } = await openPage({
    seedFlipper: (f, cat) => {
      f.dirs.add(PACKS_DIR);
      f.dirs.add(MANIFESTS_DIR);
      f.dirs.add(`${PACKS_DIR}/Beta`);
      f.files.set(
        `${MANIFESTS_DIR}/beta.pack`,
        enc.encode(JSON.stringify({ sha256: cat.shaB, folders: ["Beta"] })),
      );
    },
    fetchHook: async (url, cat) => {
      if (!url.startsWith("/api/asset-packs/download?")) return null;
      const target = new URL(url, "https://flipware-fw.dev").searchParams.get("url");
      const bytes = cat.bytes.get(target);
      if (!bytes || !target.includes("beta.tar.gz")) return null;
      const mid = Math.max(1, Math.floor(bytes.length / 2));
      const stream = new ReadableStream({
        async start(controller) {
          controller.enqueue(bytes.subarray(0, mid));
          await betaGate;
          controller.enqueue(bytes.subarray(mid));
          controller.close();
        },
      });
      return new Response(stream, { headers: { "content-length": String(bytes.length) } });
    },
  });
  await until(() => $("packs-grid").querySelectorAll(".pack-card").length === 2, "catalog cards");

  // Verify deterministic data-focus-key attributes on card controls
  assert.equal(
    window.document.querySelector('[data-pack-id="alpha"] .carousel-prev')?.dataset.focusKey,
    "pack:alpha:preview-prev",
  );
  assert.equal(
    window.document.querySelector('[data-pack-id="alpha"] .carousel-next')?.dataset.focusKey,
    "pack:alpha:preview-next",
  );
  assert.equal(
    window.document.querySelector('[data-pack-id="alpha"] .pack-dot')?.dataset.focusKey,
    "pack:alpha:preview-dot:0",
  );
  assert.equal(
    window.document.querySelector('[data-pack-id="alpha"] .pack-source')?.dataset.focusKey,
    "pack:alpha:source",
  );
  assert.equal(
    window.document.querySelector('[data-pack-id="alpha"] [data-action="connect"]')?.dataset
      .focusKey,
    "pack:alpha:connect",
  );

  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connected");

  const reflashBtn = window.document.querySelector('[data-pack-id="beta"] [data-action="reflash"]');
  assert.equal(reflashBtn.dataset.focusKey, "pack:beta:reflash");
  reflashBtn.focus();
  assert.equal(window.document.activeElement, reflashBtn);

  try {
    reflashBtn.click();
    await until(
      () => window.document.querySelector('[data-pack-id="beta"] .pack-progress') !== null,
      "beta progress shown",
    );

    assert.notEqual(
      window.document.activeElement,
      window.document.body,
      "progress swap on single-preview installed card must not drop focus to document.body",
    );
    assert.equal(
      window.document.activeElement,
      window.document.querySelector('[data-pack-id="beta"] [data-action="cancel"]'),
      "focus should move to the active card's enabled Cancel button",
    );
  } finally {
    releaseBeta();
  }
  await until(
    () => window.document.querySelector('[data-pack-id="beta"] [data-action="reflash"]') !== null,
    "beta reflash done",
  );

  // Case 2: Single card with 0 preview images and installed -> falls back to active .filter-btn
  let releaseSolo;
  const soloGate = new Promise((r) => (releaseSolo = r));
  const soloPack = {
    ...sampleCatalog().packs[1],
    preview_urls: [],
  };
  const solo = await openPage({
    packs: [soloPack],
    seedFlipper: (f, cat) => {
      f.dirs.add(PACKS_DIR);
      f.dirs.add(MANIFESTS_DIR);
      f.dirs.add(`${PACKS_DIR}/Beta`);
      f.files.set(
        `${MANIFESTS_DIR}/beta.pack`,
        enc.encode(JSON.stringify({ sha256: cat.shaB, folders: ["Beta"] })),
      );
    },
    fetchHook: async (url, cat) => {
      if (!url.startsWith("/api/asset-packs/download?")) return null;
      const target = new URL(url, "https://flipware-fw.dev").searchParams.get("url");
      const bytes = cat.bytes.get(target);
      if (!bytes || !target.includes("beta.tar.gz")) return null;
      const mid = Math.max(1, Math.floor(bytes.length / 2));
      const stream = new ReadableStream({
        async start(controller) {
          controller.enqueue(bytes.subarray(0, mid));
          await soloGate;
          controller.enqueue(bytes.subarray(mid));
          controller.close();
        },
      });
      return new Response(stream, { headers: { "content-length": String(bytes.length) } });
    },
  });
  await until(
    () => solo.$("packs-grid").querySelectorAll(".pack-card").length === 1,
    "solo card rendered",
  );
  solo.$("connect").click();
  await until(() => solo.$("connect-status").textContent === "Connected.", "solo connected");

  const soloReflash = solo.window.document.querySelector(
    '[data-pack-id="beta"] [data-action="reflash"]',
  );
  soloReflash.focus();
  try {
    soloReflash.click();
    await until(
      () => solo.window.document.querySelector('[data-pack-id="beta"] .pack-progress') !== null,
      "solo progress shown",
    );
    assert.notEqual(
      solo.window.document.activeElement,
      solo.window.document.body,
      "progress swap on sole zero-preview card must not drop focus to document.body",
    );
    assert.equal(
      solo.window.document.activeElement,
      solo.window.document.querySelector('[data-pack-id="beta"] [data-action="cancel"]'),
      "focus should move to the solo card's enabled Cancel button",
    );
  } finally {
    releaseSolo();
  }
  await until(
    () =>
      solo.window.document.querySelector('[data-pack-id="beta"] [data-action="reflash"]') !== null,
    "solo reflash done",
  );
});

test("/asset-packs/ renderCards restores focus on filtered action completion and connection changes without stealing toolbar focus", async () => {
  const { window, $ } = await openPage({
    seedFlipper: (f, cat) => {
      f.dirs.add(PACKS_DIR);
      f.dirs.add(MANIFESTS_DIR);
      f.dirs.add(`${PACKS_DIR}/AlphaOld`);
      f.files.set(
        `${MANIFESTS_DIR}/alpha.pack`,
        enc.encode(JSON.stringify({ sha256: "0".repeat(64), folders: ["AlphaOld"] })),
      );
      f.dirs.add(`${PACKS_DIR}/Beta`);
      f.files.set(
        `${MANIFESTS_DIR}/beta.pack`,
        enc.encode(JSON.stringify({ sha256: cat.shaB, folders: ["Beta"] })),
      );
    },
  });
  await until(() => $("packs-grid").querySelectorAll(".pack-card").length === 2, "catalog cards");

  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connected");

  // 1. Switch to "Updates available" filter (only alpha is visible)
  const updatesFilterBtn = window.document.querySelector('.filter-btn[data-filter="updates"]');
  updatesFilterBtn.focus();
  updatesFilterBtn.click();
  assert.equal(
    window.document.activeElement,
    updatesFilterBtn,
    "clicking filter button must keep focus on it",
  );
  assert.equal($("packs-grid").querySelectorAll(".pack-card").length, 1);

  // Focus alpha's carousel-next and trigger Update -> when finished, reconcilePackCardAfterAction removes alpha (0 cards left)
  const alphaNext = window.document.querySelector('[data-pack-id="alpha"] .carousel-next');
  alphaNext.focus();
  assert.equal(window.document.activeElement, alphaNext);
  window.document.querySelector('[data-pack-id="alpha"] [data-action="update"]').click();

  await until(
    () => $("packs-grid").querySelectorAll(".pack-card").length === 0,
    "updated pack removed from updates filter",
  );
  assert.notEqual(
    window.document.activeElement,
    window.document.body,
    "filtered rebuild must not drop focus to body",
  );
  assert.equal(
    window.document.activeElement,
    updatesFilterBtn,
    "empty filtered rebuild should restore focus to active .filter-btn",
  );

  // 2. Switch back to "All packs", focus pack:alpha:preview-next, and disconnect -> restores exact key
  const allFilterBtn = window.document.querySelector('.filter-btn[data-filter="all"]');
  allFilterBtn.click();
  assert.equal($("packs-grid").querySelectorAll(".pack-card").length, 2);

  const previewNext = window.document.querySelector('[data-pack-id="alpha"] .carousel-next');
  previewNext.focus();
  assert.equal(window.document.activeElement, previewNext);

  $("disconnect").click();
  await until(() => !$("connect").hidden, "disconnected");

  assert.notEqual(
    window.document.activeElement,
    window.document.body,
    "disconnect rebuild must not drop focus to body",
  );
  assert.equal(
    window.document.activeElement.dataset.focusKey,
    "pack:alpha:preview-next",
    "disconnect rebuild should restore focus to matching data-focus-key",
  );

  // 3. Typing in #pack-search keeps focus on #pack-search during debounced renderCards()
  const searchInput = $("pack-search");
  searchInput.focus();
  searchInput.value = "alpha";
  searchInput.dispatchEvent(new window.Event("input", { bubbles: true }));
  await until(() => $("packs-grid").querySelectorAll(".pack-card").length === 1, "search rendered");
  assert.equal(
    window.document.activeElement,
    searchInput,
    "typing in #pack-search must keep focus on #pack-search",
  );
});

test("connect and disconnect update pack cards in place without rebuilding #packs-grid or recreating preview images", async () => {
  const { window, $ } = await openPage({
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

  const alphaCard = window.document.querySelector('[data-pack-id="alpha"]');
  const alphaImg = alphaCard.querySelector(".pack-img");
  const betaCard = window.document.querySelector('[data-pack-id="beta"]');
  const betaImg = betaCard.querySelector(".pack-img");

  const gridMutations = [];
  const observer = new window.MutationObserver((records) => {
    gridMutations.push(...records);
  });
  observer.observe($("packs-grid"), { childList: true });

  try {
    $("connect").click();
    await until(() => $("connect-status").textContent === "Connected.", "connect");

    assert.equal(gridMutations.length, 0, "connect must not add/remove cards in #packs-grid");
    assert.equal(
      window.document.querySelector('[data-pack-id="alpha"]'),
      alphaCard,
      "alpha card identity preserved on connect",
    );
    assert.equal(
      alphaCard.querySelector(".pack-img"),
      alphaImg,
      "alpha preview img identity preserved on connect",
    );
    assert.equal(
      window.document.querySelector('[data-pack-id="beta"]'),
      betaCard,
      "beta card identity preserved on connect",
    );
    assert.equal(
      betaCard.querySelector(".pack-img"),
      betaImg,
      "beta preview img identity preserved on connect",
    );
    assert.ok(alphaCard.querySelector('[data-action="update"]'), "alpha card patched to Update");
    assert.ok(betaCard.querySelector('[data-action="install"]'), "beta card patched to Install");

    $("disconnect").click();
    await until(() => $("connect-status").textContent === "Disconnected.", "disconnect");

    assert.equal(gridMutations.length, 0, "disconnect must not add/remove cards in #packs-grid");
    assert.equal(
      window.document.querySelector('[data-pack-id="alpha"]'),
      alphaCard,
      "alpha card identity preserved on disconnect",
    );
    assert.equal(
      alphaCard.querySelector(".pack-img"),
      alphaImg,
      "alpha preview img identity preserved on disconnect",
    );
    assert.equal(
      window.document.querySelector('[data-pack-id="beta"]'),
      betaCard,
      "beta card identity preserved on disconnect",
    );
    assert.equal(
      betaCard.querySelector(".pack-img"),
      betaImg,
      "beta preview img identity preserved on disconnect",
    );
    assert.equal(alphaCard.querySelector('[data-action="connect"]')?.textContent, "Connect");
    assert.equal(betaCard.querySelector('[data-action="connect"]')?.textContent, "Connect");
  } finally {
    observer.disconnect();
  }
});

test("search typing and sort reuse cached card and preview nodes without recreating surviving cards", async () => {
  const { window, $ } = await openPage({ serial: false });
  await until(() => $("packs-grid").querySelectorAll(".pack-card").length === 2, "catalog cards");

  const alphaCard = window.document.querySelector('[data-pack-id="alpha"]');
  const alphaImg = alphaCard.querySelector(".pack-img");
  const betaCard = window.document.querySelector('[data-pack-id="beta"]');
  const betaImg = betaCard.querySelector(".pack-img");

  const addedNodes = [];
  const removedNodes = [];
  const observer = new window.MutationObserver((records) => {
    for (const r of records) {
      addedNodes.push(...r.addedNodes);
      removedNodes.push(...r.removedNodes);
    }
  });
  observer.observe($("packs-grid"), { childList: true });

  try {
    const search = $("pack-search");
    for (const q of ["a", "al", "alp", "alpha"]) {
      search.value = q;
      search.dispatchEvent(new window.Event("input"));
    }
    await until(
      () => $("packs-grid").querySelectorAll(".pack-card").length === 1,
      "debounced search filtered to alpha",
    );
    for (const r of observer.takeRecords()) {
      addedNodes.push(...r.addedNodes);
      removedNodes.push(...r.removedNodes);
    }

    assert.equal($("packs-grid").querySelectorAll(".pack-card").length, 1);
    assert.equal(
      window.document.querySelector('[data-pack-id="alpha"]'),
      alphaCard,
      "surviving alpha card keeps identity",
    );
    assert.equal(
      alphaCard.querySelector(".pack-img"),
      alphaImg,
      "surviving alpha img keeps identity",
    );
    assert.equal(
      removedNodes.includes(alphaCard),
      false,
      "surviving alpha card must never be detached during search typing",
    );
    assert.equal(
      addedNodes.includes(alphaCard),
      false,
      "surviving alpha card must never be re-added during search typing",
    );
    assert.equal(
      removedNodes.filter((n) => n === betaCard).length,
      1,
      "non-matching beta card detached once",
    );

    // Clear search -> beta re-enters from cache without touching alpha
    search.value = "";
    search.dispatchEvent(new window.Event("input"));
    await until(
      () => $("packs-grid").querySelectorAll(".pack-card").length === 2,
      "debounced search cleared",
    );
    for (const r of observer.takeRecords()) {
      addedNodes.push(...r.addedNodes);
      removedNodes.push(...r.removedNodes);
    }
    assert.equal($("packs-grid").querySelectorAll(".pack-card").length, 2);
    assert.equal(window.document.querySelector('[data-pack-id="alpha"]'), alphaCard);
    assert.equal(
      window.document.querySelector('[data-pack-id="beta"]'),
      betaCard,
      "beta card reused from cache",
    );
    assert.equal(
      betaCard.querySelector(".pack-img"),
      betaImg,
      "beta preview img reused from cache",
    );
    assert.equal(
      removedNodes.includes(alphaCard),
      false,
      "alpha card stayed mounted when clearing search",
    );

    // Sort order change reuses existing card and preview nodes
    $("pack-sort").value = "new-packs";
    $("pack-sort").dispatchEvent(new window.Event("change"));
    const ids = [...$("packs-grid").querySelectorAll(".pack-card")].map((el) => el.dataset.packId);
    assert.deepEqual(ids, ["beta", "alpha"]);
    assert.equal(window.document.querySelector('[data-pack-id="alpha"]'), alphaCard);
    assert.equal(alphaCard.querySelector(".pack-img"), alphaImg);
    assert.equal(window.document.querySelector('[data-pack-id="beta"]'), betaCard);
    assert.equal(betaCard.querySelector(".pack-img"), betaImg);
  } finally {
    observer.disconnect();
  }
});

test("filtered pack removal reconciles in place, preserves sibling nodes, and transfers focus", async () => {
  const { window, $ } = await openPage({
    seedFlipper: (f, cat) => {
      f.dirs.add(PACKS_DIR);
      f.dirs.add(MANIFESTS_DIR);
      f.dirs.add(`${PACKS_DIR}/Alpha`);
      f.dirs.add(`${PACKS_DIR}/Beta`);
      f.files.set(
        `${MANIFESTS_DIR}/alpha.pack`,
        enc.encode(JSON.stringify({ sha256: cat.shaA, folders: ["Alpha"] })),
      );
      f.files.set(
        `${MANIFESTS_DIR}/beta.pack`,
        enc.encode(JSON.stringify({ sha256: cat.shaB, folders: ["Beta"] })),
      );
    },
  });
  await until(() => $("packs-grid").querySelectorAll(".pack-card").length === 2, "catalog cards");

  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");

  const installedFilterBtn = window.document.querySelector('.filter-btn[data-filter="installed"]');
  installedFilterBtn.click();
  assert.equal($("packs-grid").querySelectorAll(".pack-card").length, 2);

  const alphaCard = window.document.querySelector('[data-pack-id="alpha"]');
  const betaCard = window.document.querySelector('[data-pack-id="beta"]');
  const betaImg = betaCard.querySelector(".pack-img");

  const addedNodes = [];
  const removedNodes = [];
  const observer = new window.MutationObserver((records) => {
    for (const r of records) {
      addedNodes.push(...r.addedNodes);
      removedNodes.push(...r.removedNodes);
    }
  });
  observer.observe($("packs-grid"), { childList: true });

  try {
    // Focus Remove on alpha and remove it while under "installed" filter
    const alphaRemove = alphaCard.querySelector('[data-action="remove"]');
    alphaRemove.focus();
    alphaRemove.click();
    window.document.getElementById("confirm-ok").click();
    await until(
      () => window.document.querySelector('[data-pack-id="alpha"]') === null,
      "alpha removed from installed grid",
    );

    assert.equal(
      window.document.querySelector('[data-pack-id="beta"]'),
      betaCard,
      "sibling beta card keeps identity",
    );
    assert.equal(betaCard.querySelector(".pack-img"), betaImg, "sibling beta img keeps identity");
    assert.equal(removedNodes.includes(betaCard), false, "sibling beta card must not be detached");
    assert.equal(addedNodes.length, 0, "no cards should be re-added when removing alpha");
    assert.equal(
      betaCard.contains(window.document.activeElement),
      true,
      "focus transfers to neighbor card control",
    );

    // Remove the last remaining installed card -> grid empties and focus moves to active filter button
    const betaRemove = betaCard.querySelector('[data-action="remove"]');
    betaRemove.focus();
    betaRemove.click();
    window.document.getElementById("confirm-ok").click();
    await until(() => $("packs-grid").children.length === 0, "beta removed and grid empty");

    assert.match(
      $("catalog-status").textContent,
      /No asset packs from this catalog are installed/i,
    );
    assert.equal(
      window.document.activeElement,
      installedFilterBtn,
      "focus moves to active .filter-btn when last card is removed",
    );
  } finally {
    observer.disconnect();
  }
});

test("cached card re-entering #packs-grid mid-transfer preserves node identity and updates progress bar attributes", async () => {
  const largeBytes = new Uint8Array(16 * 1024);
  for (let i = 0; i < largeBytes.length; i++) largeBytes[i] = (i * 5) & 0xff;
  const largeSha = sha(largeBytes);
  const urlA = "https://up.momentum-fw.dev/builds/asset-packs/alpha/download/alpha.tar.gz";

  const cat = sampleCatalog();
  cat.packs[0].files[1].sha256 = largeSha;

  let releaseSecondChunk;
  const secondChunkGate = new Promise((r) => (releaseSecondChunk = r));
  let releaseThirdChunk;
  const thirdChunkGate = new Promise((r) => (releaseThirdChunk = r));
  let chunkIndex = 0;

  const { window, $ } = await openPage({
    packs: cat.packs,
    fetchHook: async (url) => {
      if (!url.startsWith("/api/asset-packs/download?")) return null;
      const target = new URL(url, "https://flipware-fw.dev").searchParams.get("url");
      if (target !== urlA) return null;
      let offset = 0;
      const stream = new ReadableStream({
        async pull(controller) {
          if (offset >= largeBytes.length) {
            controller.close();
            return;
          }
          if (chunkIndex === 1) await secondChunkGate;
          if (chunkIndex === 2) await thirdChunkGate;
          const end = Math.min(largeBytes.length, offset + 4096);
          controller.enqueue(largeBytes.subarray(offset, end));
          offset = end;
          chunkIndex++;
        },
      });
      return new Response(stream, { headers: { "content-length": String(largeBytes.length) } });
    },
  });

  await until(() => $("packs-grid").querySelectorAll(".pack-card").length === 2, "catalog cards");
  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connect");

  const alphaCard = window.document.querySelector('[data-pack-id="alpha"]');
  const alphaImg = alphaCard.querySelector(".pack-img");

  alphaCard.querySelector('[data-action="install"]').click();
  await until(
    () => alphaCard.querySelector(".pack-progress-label")?.textContent.includes("25%"),
    "25% progress",
  );

  // Detach alpha via search filter
  $("pack-search").value = "minimal";
  $("pack-search").dispatchEvent(new window.Event("input"));
  await until(
    () => window.document.querySelector('[data-pack-id="alpha"]') === null,
    "alpha detached via search",
  );
  assert.equal(window.document.querySelector('[data-pack-id="alpha"]'), null);

  // Advance to 50% while detached
  releaseSecondChunk();
  await until(() => chunkIndex >= 2, "second chunk streamed while detached");
  await new Promise((r) => setTimeout(r, 20));

  // Clear filter -> cached alpha card re-enters and patches label, bar width, and aria-valuenow
  $("pack-search").value = "";
  $("pack-search").dispatchEvent(new window.Event("input"));
  await until(
    () => window.document.querySelector('[data-pack-id="alpha"]') !== null,
    "alpha restored via search clear",
  );

  const restoredCard = window.document.querySelector('[data-pack-id="alpha"]');
  assert.equal(restoredCard, alphaCard, "cached alpha card node reused on re-entry");
  assert.equal(
    restoredCard.querySelector(".pack-img"),
    alphaImg,
    "cached alpha preview img reused on re-entry",
  );
  assert.match(restoredCard.querySelector(".pack-progress-label").textContent, /50%/);
  assert.equal(restoredCard.querySelector(".bar").getAttribute("aria-valuenow"), "50");
  assert.equal(restoredCard.querySelector(".bar span").style.width, "50%");

  releaseThirdChunk();
  await until(() => restoredCard.querySelector('[data-action="reflash"]'), "alpha installed");
});

test("/asset-packs/ cancels queued and active downloads cleanly and supports batch Cancel queue", async () => {
  let activeFetchSignal = null;
  let abortedCount = 0;

  const { window, $ } = await openPage({
    fetchHook: async (url, _cat, init = {}) => {
      if (String(url).endsWith(".tar.gz")) {
        activeFetchSignal = init.signal || null;
        return new Promise((_resolve, reject) => {
          const onAbort = () => {
            abortedCount++;
            const err = new Error("Aborted");
            err.name = "AbortError";
            reject(err);
          };
          if (init.signal?.aborted) return onAbort();
          init.signal?.addEventListener("abort", onAbort, { once: true });
        });
      }
      return null;
    },
  });

  await until(() => $("packs-grid").querySelectorAll(".pack-card").length === 2, "catalog cards");
  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connected");

  // Enqueue alpha (active) and beta (queued)
  window.document.querySelector('[data-pack-id="alpha"] [data-action="install"]').click();
  await until(
    () => window.document.querySelector('[data-pack-id="alpha"] [data-action="cancel"]'),
    "alpha cancel button",
  );
  window.document.querySelector('[data-pack-id="beta"] [data-action="install"]').click();
  await until(
    () => window.document.querySelector('[data-pack-id="beta"] [data-action="cancel"]'),
    "beta queued cancel button",
  );

  const cancelQueueBtn = $("cancel-queue-btn");
  assert.equal(cancelQueueBtn.hidden, false, "#cancel-queue-btn visible for multi-job queue");

  // 1. Cancel queued beta -> alpha fetch stays active
  window.document.querySelector('[data-pack-id="beta"] [data-action="cancel"]').click();
  await until(
    () => window.document.querySelector('[data-pack-id="beta"] [data-action="install"]'),
    "beta restored to Install",
  );
  assert.equal(
    activeFetchSignal?.aborted,
    false,
    "cancelling queued pack must not abort active download",
  );

  // 2. Cancel active alpha -> aborts fetch immediately with neutral status (no .bad)
  window.document.querySelector('[data-pack-id="alpha"] [data-action="cancel"]').click();
  await until(
    () => window.document.querySelector('[data-pack-id="alpha"] [data-action="install"]'),
    "alpha restored to Install",
  );
  assert.equal(abortedCount, 1);
  assert.equal(
    $("connect-status").classList.contains("bad"),
    false,
    "cancelled pack must not show red error banner",
  );

  // 3. Batch Cancel queue clears active + queued packs
  window.document.querySelector('[data-pack-id="alpha"] [data-action="install"]').click();
  await until(
    () => window.document.querySelector('[data-pack-id="alpha"] [data-action="cancel"]'),
    "alpha active again",
  );
  window.document.querySelector('[data-pack-id="beta"] [data-action="install"]').click();
  await until(() => !cancelQueueBtn.hidden, "cancel-queue-btn visible again");
  cancelQueueBtn.click();
  await until(
    () =>
      cancelQueueBtn.hidden &&
      window.document.querySelector('[data-pack-id="alpha"] [data-action="install"]') &&
      window.document.querySelector('[data-pack-id="beta"] [data-action="install"]'),
    "batch cancel cleared all pack jobs",
  );
  assert.equal($("connect-status").classList.contains("bad"), false);
});

test("/asset-packs/ Remove opens accessible #confirm-dialog, supports Cancel/Escape, and deletes only on confirm", async () => {
  const { window, $, flipper } = await openPage({
    seedFlipper: (f, cat) => {
      f.dirs.add(PACKS_DIR);
      f.dirs.add(MANIFESTS_DIR);
      f.dirs.add(`${PACKS_DIR}/Beta`);
      f.files.set(
        `${MANIFESTS_DIR}/beta.pack`,
        enc.encode(JSON.stringify({ sha256: cat.shaB, folders: ["Beta"] })),
      );
    },
  });

  await until(() => $("packs-grid").querySelectorAll(".pack-card").length === 2, "catalog cards");
  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connected");

  const dialog = $("confirm-dialog");
  const cancelBtn = $("confirm-cancel");
  const okBtn = $("confirm-ok");
  const removeBtn = window.document.querySelector('[data-pack-id="beta"] [data-action="remove"]');

  // 1. Click Remove -> opens modal naming pack, focuses Cancel, does not delete yet
  removeBtn.focus();
  removeBtn.click();
  assert.equal(dialog.hasAttribute("open"), true);
  assert.match($("confirm-title").textContent, /Remove Beta Pack/i);
  assert.equal(window.document.activeElement, cancelBtn);
  assert.equal(flipper.dirs.has(`${PACKS_DIR}/Beta`), true);

  // Cancel closes without deleting and restores focus
  cancelBtn.click();
  assert.equal(dialog.hasAttribute("open"), false);
  assert.equal(flipper.dirs.has(`${PACKS_DIR}/Beta`), true);
  assert.equal(window.document.activeElement, removeBtn);

  // 2. Escape closes without deleting and restores focus
  removeBtn.click();
  dialog.dispatchEvent(
    new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true, cancelable: true }),
  );
  assert.equal(dialog.hasAttribute("open"), false);
  assert.equal(flipper.dirs.has(`${PACKS_DIR}/Beta`), true);
  assert.equal(window.document.activeElement, removeBtn);

  // 3. Confirming deletes the pack
  removeBtn.click();
  okBtn.click();
  await until(() => !flipper.dirs.has(`${PACKS_DIR}/Beta`), "beta pack deleted after confirm");
});

test("pack card Connect buttons use aria-disabled='true' and keep keyboard focus during connection", async () => {
  let releaseOpen;
  const openGate = new Promise((resolve) => {
    releaseOpen = resolve;
  });
  let requestPortCalls = 0;

  const cat = sampleCatalog();
  const dom = new JSDOM(html, { url: "https://flipware-fw.dev/asset-packs/" });
  const { window } = dom;

  const fetchMock = async (url) => {
    if (String(url) === "/api/asset-packs") return Response.json(cat);
    return new Response("{}", { status: 404 });
  };

  Object.defineProperty(window, "isSecureContext", { value: true });
  const nav = {
    serial: {
      requestPort: async () => {
        requestPortCalls++;
        return {
          getInfo: () => USB_FILTER,
          async open() {
            await openGate;
            const err = new Error("Port open cancelled");
            err.name = "SecurityError";
            throw err;
          },
          async close() {},
        };
      },
      getPorts: async () => [],
    },
  };
  Object.assign(globalThis, {
    window,
    document: window.document,
    fetch: fetchMock,
    HTMLElement: window.HTMLElement,
  });
  Object.defineProperty(globalThis, "navigator", { value: nav, configurable: true });
  window.gtag = () => {};

  await import(`../public/js/packs-page.js?${Math.random()}`);
  const $ = (id) => window.document.getElementById(id);
  await until(() => $("packs-grid").querySelectorAll(".pack-card").length === 2, "catalog cards");

  const alphaConnect = window.document.querySelector(
    '[data-pack-id="alpha"] [data-action="connect"]',
  );
  assert.ok(alphaConnect);
  alphaConnect.focus();
  assert.equal(window.document.activeElement, alphaConnect);

  alphaConnect.click();
  await until(() => alphaConnect.textContent === "Connecting…", "card connect enters Connecting…");
  assert.equal(alphaConnect.disabled, false, "card Connect stays enabled to preserve focus");
  assert.equal(
    alphaConnect.getAttribute("aria-disabled"),
    "true",
    "card Connect exposes aria-disabled='true'",
  );
  assert.equal(window.document.activeElement, alphaConnect, "focus remains on card Connect button");

  // Re-activating while connecting is a no-op
  alphaConnect.click();
  assert.equal(requestPortCalls, 1, "aria-disabled card Connect ignores duplicate clicks");

  releaseOpen();
  await until(
    () =>
      window.document.querySelector('[data-pack-id="alpha"] [data-action="connect"]')
        ?.textContent === "Connect",
    "card connect returns to Connect",
  );
  const settledConnect = window.document.querySelector(
    '[data-pack-id="alpha"] [data-action="connect"]',
  );
  assert.equal(settledConnect.disabled, false);
  assert.equal(
    settledConnect.getAttribute("aria-disabled"),
    null,
    "aria-disabled cleared after connection settles",
  );
  assert.equal(
    window.document.activeElement,
    settledConnect,
    "focus stays on alpha card Connect button after settle",
  );
});

test("catalog load failure renders inline Retry button that re-fetches /api/asset-packs without dropping USB session", async () => {
  let failCatalog = true;
  const { window, $ } = await openPage({
    fetchHook: async (url) => {
      if (failCatalog && url === "/api/asset-packs") {
        return new Response(JSON.stringify({ error: "Catalog upstream unavailable" }), {
          status: 503,
        });
      }
      return null;
    },
  });

  await until(() => $("catalog-status").classList.contains("bad"), "catalog error rendered");
  const retryBtn = $("catalog-status").querySelector("button.btn-inline");
  assert.ok(retryBtn, "inline Retry button rendered");
  assert.equal(retryBtn.textContent, "Retry");
  assert.equal(retryBtn.dataset.focusKey, "status:catalog-status:retry");

  $("connect").click();
  await until(
    () => $("connect-status").textContent === "Connected.",
    "connected before catalog retry",
  );

  failCatalog = false;
  retryBtn.focus();
  retryBtn.click();
  await until(
    () => $("packs-grid").querySelectorAll(".pack-card").length === 2,
    "packs loaded on Retry",
  );
  assert.equal($("catalog-status").textContent, "");
  assert.equal($("connect-status").textContent, "Connected.");
  assert.notEqual(window.document.activeElement, window.document.body);
});

test("USB connect failure on /asset-packs/ renders inline Retry and Troubleshooting FAQ link", async () => {
  const { window, $, flipper } = await openPage({ flipperOpts: { locked: true } });
  await until(() => $("packs-grid").querySelectorAll(".pack-card").length === 2, "catalog loaded");

  $("connect").click();
  await until(() => $("connect-status").classList.contains("bad"), "NoCliError rendered", 15000);
  assert.match($("connect-status").textContent, /If it has a PIN, unlock it/);
  const retryBtn = $("connect-status").querySelector("button.btn-inline");
  assert.ok(retryBtn, "inline Retry button rendered");
  assert.equal(retryBtn.textContent, "Retry");
  const faqLink = $("connect-status").querySelector('a.status-link[href="/faq/#no-answer"]');
  assert.ok(faqLink, "Troubleshooting FAQ link rendered");
  assert.equal(faqLink.textContent, "Troubleshooting FAQ");

  flipper.opts.locked = false;
  retryBtn.focus();
  retryBtn.click();
  await until(() => $("connect-status").textContent === "Connected.", "connected via Retry");
  assert.equal(window.document.activeElement, $("disconnect"));
});

test("per-item pack transfer error renders Retry and Dismiss buttons with action re-run and focus restoration", async () => {
  let failDownload = true;
  const { window, $ } = await openPage({
    fetchHook: async (url) => {
      if (failDownload && url.startsWith("/api/asset-packs/download?")) {
        return new Response(JSON.stringify({ error: "Temporary archive error" }), { status: 502 });
      }
      return null;
    },
  });

  await until(() => $("packs-grid").querySelectorAll(".pack-card").length === 2, "catalog loaded");
  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connected");

  const alphaCard = window.document.querySelector('[data-pack-id="alpha"]');
  alphaCard.querySelector('[data-action="install"]').click();
  await until(() => alphaCard.querySelector(".pack-error"), "pack error rendered");

  const retryBtn = alphaCard.querySelector('[data-focus-key="pack:alpha:error:retry"]');
  const dismissBtn = alphaCard.querySelector('[data-focus-key="pack:alpha:error:dismiss"]');
  assert.ok(retryBtn, "pack error has Retry button");
  assert.equal(retryBtn.textContent, "Retry");
  assert.ok(dismissBtn, "pack error has Dismiss button");
  assert.equal(dismissBtn.textContent, "Dismiss");

  // Dismiss clears the error and moves focus to a valid control in the card
  dismissBtn.focus();
  dismissBtn.click();
  assert.equal(alphaCard.querySelector(".pack-error"), null, "pack error cleared on Dismiss");
  assert.ok(
    alphaCard.contains(window.document.activeElement),
    "focus moved to a valid control inside pack card",
  );

  // Trigger failure again, then click Retry -> installs cleanly
  alphaCard.querySelector('[data-action="install"]').click();
  await until(() => alphaCard.querySelector(".pack-error"), "second pack error rendered");
  failDownload = false;
  alphaCard.querySelector('[data-focus-key="pack:alpha:error:retry"]').click();
  await until(() => alphaCard.querySelector('[data-action="reflash"]'), "alpha installed on Retry");
  assert.equal(alphaCard.querySelector(".pack-error"), null);
});

test("/asset-packs/ connected without SD card keeps card layout with visible Insert SD card hint and usable Download ZIP", async () => {
  const { window, $ } = await openPage({
    flipperOpts: { sd: false },
  });

  await until(() => $("packs-grid").querySelectorAll(".pack-card").length === 2, "catalog loaded");
  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connected");

  assert.equal($("proto-warning").hidden, false, "top warning banner should be visible");
  assert.match($("proto-warning-text").textContent, /No SD card detected/i);

  const cards = [...window.document.querySelectorAll(".pack-card")];
  assert.equal(cards.length, 2);
  for (const card of cards) {
    const hint = card.querySelector(".catalog-action-hint");
    assert.ok(hint, "card should display visible Insert SD card inline hint");
    assert.equal(hint.textContent, "Insert SD card");

    const installBtn = card.querySelector('[data-action="install"]');
    assert.ok(installBtn, "disabled Install button should remain visible");
    assert.equal(installBtn.disabled, true);
    assert.equal(installBtn.getAttribute("title"), null, "no hover-only title attribute");

    const downloadLink = card.querySelector("a.btn");
    assert.ok(
      downloadLink && downloadLink.getAttribute("href"),
      "Download ZIP link remains usable",
    );
  }
});

test("/asset-packs/ #cancel-queue-btn keeps focus with aria-disabled/aria-busy while cancelling, blocks duplicate clicks, and transfers focus when hidden", async () => {
  let releaseAbort = null;
  let abortTriggered = false;
  const { window, $ } = await openPage({
    fetchHook: async (url, _cat, init = {}) => {
      if (String(url).endsWith(".tar.gz")) {
        return await new Promise((_resolve, reject) => {
          const onAbort = () => {
            abortTriggered = true;
            releaseAbort = () =>
              reject(Object.assign(new Error("Aborted"), { name: "AbortError" }));
          };
          if (init?.signal?.aborted) onAbort();
          else init?.signal?.addEventListener("abort", onAbort, { once: true });
        });
      }
      return null;
    },
  });
  const doc = window.document;

  await until(() => $("packs-grid").querySelectorAll(".pack-card").length === 2, "catalog loaded");
  $("connect").click();
  await until(() => $("connect-status").textContent === "Connected.", "connected");

  // Enqueue alpha (active) and beta (queued) so #cancel-queue-btn is shown
  doc.querySelector('[data-pack-id="alpha"] [data-action="install"]').click();
  await until(
    () => doc.querySelector('[data-pack-id="alpha"] [data-action="cancel"]'),
    "alpha active",
  );
  doc.querySelector('[data-pack-id="beta"] [data-action="install"]').click();
  const cancelQueueBtn = $("cancel-queue-btn");
  await until(() => !cancelQueueBtn.hidden, "cancel-queue-btn visible");

  // Focus and activate #cancel-queue-btn -> stays focused with aria-disabled="true" & aria-busy="true" while unwinding
  cancelQueueBtn.focus();
  assert.equal(doc.activeElement, cancelQueueBtn);
  cancelQueueBtn.click();
  await until(() => abortTriggered && releaseAbort !== null, "active pack abort triggered");

  assert.equal(cancelQueueBtn.hidden, false, "#cancel-queue-btn stays visible while cancelling");
  assert.equal(cancelQueueBtn.textContent, "Cancelling…");
  assert.equal(cancelQueueBtn.disabled, false);
  assert.equal(cancelQueueBtn.getAttribute("aria-disabled"), "true");
  assert.equal(cancelQueueBtn.getAttribute("aria-busy"), "true");
  assert.equal(
    doc.activeElement,
    cancelQueueBtn,
    "focus stays on #cancel-queue-btn while cancelling instead of dropping to document.body",
  );

  // Duplicate click while cancelling must be ignored
  const livePolite = doc.getElementById("a11y-live-polite");
  const prevAnnouncement = livePolite?.textContent || "";
  cancelQueueBtn.click();
  assert.equal(cancelQueueBtn.getAttribute("aria-disabled"), "true");
  assert.equal(cancelQueueBtn.getAttribute("aria-busy"), "true");
  assert.equal(livePolite?.textContent || "", prevAnnouncement);

  // Release abort unwinding -> button hides and transfers focus to active filter button or #pack-search
  releaseAbort();
  await until(() => cancelQueueBtn.hidden, "cancel-queue-btn hidden after queue drains");
  assert.equal(cancelQueueBtn.getAttribute("aria-disabled"), null);
  assert.equal(cancelQueueBtn.getAttribute("aria-busy"), null);
  const expectedFallback = doc.querySelector(".filter-btn.active") || $("pack-search");
  assert.equal(
    doc.activeElement,
    expectedFallback,
    "focus moves to active filter button or #pack-search when #cancel-queue-btn hides",
  );
  assert.notEqual(doc.activeElement, doc.body);
});

test("cached card patching uses O(1) cardCache lookup and preserves unchanged .pack-footer nodes across renderCards({ patchMounted: true })", async () => {
  const { window, $ } = await openPage({
    serial: true,
    flipperOpts: { locked: true },
  });
  await until(() => $("packs-grid").querySelectorAll(".pack-card").length === 2, "catalog loaded");

  const grid = $("packs-grid");
  const alphaCard = window.document.querySelector('[data-pack-id="alpha"]');
  const alphaFooter = alphaCard.querySelector(".pack-footer");
  const alphaConnectBtn = alphaFooter.querySelector('[data-action="connect"]');
  const alphaZipLink = alphaFooter.querySelector("a.btn");
  const betaCard = window.document.querySelector('[data-pack-id="beta"]');
  const betaFooter = betaCard.querySelector(".pack-footer");
  const betaConnectBtn = betaFooter.querySelector('[data-action="connect"]');
  assert.ok(alphaConnectBtn && alphaZipLink && betaConnectBtn);
  assert.ok(alphaFooter.dataset.footerKey, "initial render sets footerKey");

  // Track .pack-footer childList mutations while connect() fails and calls renderCards({ patchMounted: true })
  let alphaFooterMutations = 0;
  let betaFooterMutations = 0;
  const alphaObs = new window.MutationObserver(() => alphaFooterMutations++);
  const betaObs = new window.MutationObserver(() => betaFooterMutations++);
  alphaObs.observe(alphaFooter, { childList: true });
  betaObs.observe(betaFooter, { childList: true });

  // Spy on grid.children reads during renderCards({ patchMounted: true }):
  // findPackCard must hit cardCache without scanning grid.children per patched card.
  const protoDesc = Object.getOwnPropertyDescriptor(window.Element.prototype, "children");
  let childrenReads = 0;
  Object.defineProperty(grid, "children", {
    configurable: true,
    get() {
      childrenReads++;
      return protoDesc.get.call(this);
    },
  });

  // Override requestPort to throw an open error so connect() fails immediately
  // and runs renderCards({ patchMounted: true }) with unchanged disconnected footer state.
  const origRequestPort = globalThis.navigator.serial.requestPort;
  globalThis.navigator.serial.requestPort = async () => ({
    getInfo: () => USB_FILTER,
    async open() {
      throw new DOMException("Port busy", "NetworkError");
    },
    async close() {},
  });

  try {
    $("connect").click();
    await until(
      () => $("connect-status").querySelector("button.btn-inline") !== null,
      "connect error rendered",
    );

    await Promise.resolve();
    assert.equal(
      alphaFooter.querySelector('[data-action="connect"]'),
      alphaConnectBtn,
      "unchanged alpha Connect button keeps DOM node identity",
    );
    assert.equal(
      alphaFooter.querySelector("a.btn"),
      alphaZipLink,
      "unchanged alpha ZIP link keeps DOM node identity",
    );
    assert.equal(
      betaFooter.querySelector('[data-action="connect"]'),
      betaConnectBtn,
      "unchanged beta Connect button keeps DOM node identity",
    );
    assert.equal(
      alphaFooterMutations,
      0,
      "alpha .pack-footer must not be torn down when unchanged",
    );
    assert.equal(betaFooterMutations, 0, "beta .pack-footer must not be torn down when unchanged");
    // renderCards reads grid.children twice (removal loop + length === 0 check),
    // never once per patched card inside findPackCard.
    assert.ok(
      childrenReads <= 2,
      `expected O(1) cardCache lookup without per-card grid.children scans (got ${childrenReads} reads)`,
    );

    // Re-entering a cached card via search filter when footer inputs did not change also skips teardown
    const search = $("pack-search");
    search.value = "minimal";
    search.dispatchEvent(new window.Event("input"));
    await until(() => grid.querySelectorAll(".pack-card").length === 1, "alpha filtered out");
    search.value = "";
    search.dispatchEvent(new window.Event("input"));
    await until(() => grid.querySelectorAll(".pack-card").length === 2, "alpha restored");
    await Promise.resolve();
    assert.equal(
      alphaFooter.querySelector('[data-action="connect"]'),
      alphaConnectBtn,
      "re-mounted alpha card preserves unchanged Connect button node identity",
    );
    assert.equal(alphaFooterMutations, 0, "re-mounted alpha card skips unchanged footer rebuild");
  } finally {
    alphaObs.disconnect();
    betaObs.disconnect();
    delete grid.children;
    globalThis.navigator.serial.requestPort = origRequestPort;
  }
});

test("/asset-packs/ debounces #pack-search input, cancels pending timer on immediate sort or filter click, and keeps 300ms polite announcement delay", async () => {
  const { window, $ } = await openPage({ serial: false });
  await until(() => $("packs-grid").querySelectorAll(".pack-card").length === 2, "catalog loaded");

  const grid = $("packs-grid");
  let gridMutations = 0;
  const observer = new window.MutationObserver(() => {
    gridMutations++;
  });
  observer.observe(grid, { childList: true });

  try {
    // Rapid typing must coalesce into a single debounced DOM update after ~100ms
    const search = $("pack-search");
    search.focus();
    for (const q of ["c", "cy", "cyb", "cyberpunk"]) {
      search.value = q;
      search.dispatchEvent(new window.Event("input", { bubbles: true }));
    }

    // Immediately after typing, grid has not yet re-rendered and focus remains in search
    assert.equal(
      grid.querySelectorAll(".pack-card").length,
      2,
      "debounced search must not render synchronously",
    );
    assert.equal(gridMutations, 0);
    assert.equal(window.document.activeElement, search);

    // Wait for 100ms search debounce; grid updates once, polite announcement still pending (~200ms remaining)
    await until(
      () => grid.querySelectorAll(".pack-card").length === 1,
      "coalesced search rendered",
    );
    await Promise.resolve();
    assert.equal(gridMutations, 1, "rapid keystrokes must coalesce into a single grid mutation");
    assert.equal(grid.querySelector(".pack-card")?.dataset.packId, "alpha");

    const polite = $("a11y-announce-polite");
    assert.ok(polite);
    assert.equal(
      polite.textContent,
      "",
      "polite announcement must still wait for total ~300ms delay",
    );

    await new Promise((r) => setTimeout(r, 250));
    await until(() => /Showing 1 asset pack.*cyberpunk/i.test(polite.textContent), "announcement");
    assert.match(polite.textContent, /Showing 1 asset pack.*cyberpunk/i);

    // Typing and immediately changing #pack-sort must cancel the pending timer and render immediately
    gridMutations = 0;
    search.value = "";
    search.dispatchEvent(new window.Event("input", { bubbles: true }));
    $("pack-sort").value = "new-packs";
    $("pack-sort").dispatchEvent(new window.Event("change", { bubbles: true }));
    assert.deepEqual(
      [...grid.querySelectorAll(".pack-card")].map((el) => el.dataset.packId),
      ["beta", "alpha"],
      "immediate sort change must render immediately using latest state.query",
    );
    await Promise.resolve();
    const mutationsAfterSort = gridMutations;
    assert.ok(mutationsAfterSort >= 1, "immediate sort change updated grid");

    await new Promise((r) => setTimeout(r, 150));
    assert.equal(
      gridMutations,
      mutationsAfterSort,
      "cancelled search timer after sort change must not trigger a second render",
    );

    // Typing and immediately clicking a .filter-btn must cancel the pending timer and render immediately
    gridMutations = 0;
    search.value = "minimal";
    search.dispatchEvent(new window.Event("input", { bubbles: true }));
    window.document.querySelector('.filter-btn[data-filter="all"]').click();
    assert.deepEqual(
      [...grid.querySelectorAll(".pack-card")].map((el) => el.dataset.packId),
      ["beta"],
      "immediate filter click must render immediately using latest state.query",
    );
    await Promise.resolve();
    const mutationsAfterFilter = gridMutations;
    assert.equal(
      mutationsAfterFilter,
      1,
      "immediate filter click should produce one grid mutation",
    );

    await new Promise((r) => setTimeout(r, 150));
    assert.equal(
      gridMutations,
      mutationsAfterFilter,
      "cancelled search timer after filter click must not trigger a second render",
    );
  } finally {
    observer.disconnect();
  }
});
