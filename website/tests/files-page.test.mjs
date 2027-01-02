// End-to-end JSDOM tests for /files/: Web Serial connect, browsing /ext & /int,
// breadcrumbs, sorting, upload, download, mkdir, rename, delete with confirm,
// /int protection warnings, and .tgz backup/restore flows.
import { test } from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { JSDOM } from "jsdom";

import { MockFlipper, loadProto } from "./mock-flipper.mjs";
import { gunzip, untar, tar, createTgz } from "../public/js/flipper/tar.js";
import { USB_FILTER } from "../public/js/flipper/rpc.js";
import { MANUAL_DISCONNECT_KEY } from "../public/js/flipper/connection.js";
import { PLOTTER_HANDOFF_KEY } from "../public/js/flipper/pulse-slicer.js";

const here = path.dirname(fileURLToPath(import.meta.url));
const html = fs.readFileSync(path.join(here, "../public/files/index.html"), "utf8");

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

const until = async (check, what, ms = 10000) => {
  const end = Date.now() + ms;
  while (!check()) {
    if (Date.now() > end) throw new Error("timed out waiting for " + what);
    await new Promise((r) => setTimeout(r, 10));
  }
};

async function openFilesPage({
  flipperOpts = {},
  serial = true,
  seed = null,
  getPorts = null,
  manualDisconnected = false,
  beforeInit = null,
} = {}) {
  const dom = new JSDOM(html, { url: "https://flipware-fw.dev/files/" });
  const { window } = dom;
  if (manualDisconnected) window.sessionStorage.setItem(MANUAL_DISCONNECT_KEY, "1");
  if (beforeInit) beforeInit(window);
  const flipper = new MockFlipper(await loadProto(), { extFiles: null, ...flipperOpts });
  if (seed) seed(flipper);

  const downloads = [];
  const blobMap = new Map();
  let blobSeq = 0;
  window.URL.createObjectURL = (blob) => {
    const u = `blob:test-${++blobSeq}`;
    blobMap.set(u, blob);
    return u;
  };
  window.URL.revokeObjectURL = () => {};

  const origClick = window.HTMLAnchorElement.prototype.click;
  window.HTMLAnchorElement.prototype.click = function () {
    if (this.download && blobMap.has(this.href)) {
      downloads.push({ filename: this.download, blob: blobMap.get(this.href) });
      return;
    }
    return origClick.call(this);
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
    HTMLElement: window.HTMLElement,
    URL: window.URL,
  });
  Object.defineProperty(globalThis, "navigator", { value: nav, configurable: true });
  window.gtag = () => {};

  await import(`../public/js/files-page.js?${Math.random()}`);
  const $ = (id) => window.document.getElementById(id);
  return {
    window,
    $,
    flipper,
    downloads,
    getRequestCount: () => requestCount,
    getPort: () => lastPort,
  };
}

function seedSampleSd(flipper) {
  flipper.dirs.add("/ext/subghz");
  flipper.dirs.add("/ext/subghz/captured");
  flipper.files.set(
    "/ext/subghz/garage_door.sub",
    new TextEncoder().encode("Filetype: SubGhz\nData: 1234\n"),
  );
  flipper.files.set(
    "/ext/subghz/gate_remote.sub",
    new TextEncoder().encode("Filetype: SubGhz\nData: 567890\n"),
  );
  flipper.files.set("/ext/readme.txt", new TextEncoder().encode("hello flipware"));
  flipper.files.set("/int/.bt.settings", new TextEncoder().encode("bt-int-data"));
}

test("unsupported browser hides file manager and displays alert", async () => {
  const { $ } = await openFilesPage({ serial: false });
  assert.equal($("unsupported").hidden, false);
  assert.equal($("unsupported").getAttribute("role"), "alert");
  assert.equal($("file-manager").hidden, true);
});

test("connects, lists /ext, navigates into nested folder and back via breadcrumbs, and switches to /int", async () => {
  const { window, $ } = await openFilesPage({ seed: seedSampleSd });
  assert.equal($("empty-state").hidden, false);
  assert.equal($("explorer").hidden, true);

  $("connect").click();
  await until(
    () => !$("explorer").hidden && $("file-list").children.length > 0,
    "connected listing",
  );

  assert.equal($("d-name").textContent, "Testy");
  assert.match($("d-storage").textContent, /SD card: .* free/);
  assert.equal($("empty-state").hidden, true);

  // Navigate into subghz/
  const subghzBtn = [...window.document.querySelectorAll(".entry-link")].find(
    (b) => b.textContent === "subghz/",
  );
  assert.ok(subghzBtn, "subghz/ folder link rendered");
  subghzBtn.click();
  await until(() => $("dropzone").textContent.includes("/ext/subghz"), "navigate into /ext/subghz");

  const rowsText = $("file-list").textContent;
  assert.match(rowsText, /\.\./);
  assert.match(rowsText, /captured\//);
  assert.match(rowsText, /garage_door\.sub/);

  // Navigate back to /ext via breadcrumb
  const rootCrumb = window.document.querySelector(".crumb-btn");
  assert.equal(rootCrumb.textContent, "/ext");
  rootCrumb.click();
  await until(() => $("dropzone").textContent.endsWith("to /ext"), "breadcrumb back to /ext");

  // Switch root to /int (dotfiles hidden by default, then revealed via Hidden files toggle)
  $("root-int").click();
  await until(
    () =>
      $("root-int").getAttribute("aria-pressed") === "true" &&
      $("dropzone").textContent.endsWith("to /int") &&
      !$("toggle-hidden-btn").disabled,
    "switch to /int",
  );
  assert.match($("file-list").textContent, /1 hidden item/);
  $("toggle-hidden-btn").click();
  assert.equal($("toggle-hidden-btn").getAttribute("aria-pressed"), "true");
  assert.ok(
    $("file-list").textContent.includes(".bt.settings"),
    ".bt.settings shown when Hidden files enabled",
  );
  assert.match($("d-storage").textContent, /Internal: .* free/);
});

test("creates folder, rejects non-ASCII names, uploads file, downloads file, renames, and deletes with confirmation", async () => {
  const { window, $, flipper, downloads } = await openFilesPage({ seed: seedSampleSd });
  $("connect").click();
  await until(() => !$("explorer").hidden && $("file-list").children.length > 0, "connected");

  // 1. Create folder: reject non-ASCII first, then valid ASCII
  $("mkdir-btn").click();
  $("mkdir-name").value = "caf\u00e9";
  $("mkdir-form").dispatchEvent(new window.Event("submit", { cancelable: true }));
  assert.match($("mkdir-error").textContent, /ASCII/);

  $("mkdir-name").value = "infrared";
  $("mkdir-form").dispatchEvent(new window.Event("submit", { cancelable: true }));
  await until(
    () => $("files-status").textContent.includes("Created folder infrared/"),
    "mkdir /ext/infrared",
  );
  assert.equal(flipper.dirs.has("/ext/infrared"), true);

  // 2. Upload file via #upload-input
  const uploadBytes = new TextEncoder().encode("ir-capture-payload");
  const fakeFile = {
    name: "tv.ir",
    size: uploadBytes.length,
    arrayBuffer: async () => uploadBytes.buffer,
  };
  Object.defineProperty($("upload-input"), "files", { value: [fakeFile], configurable: true });
  $("upload-input").dispatchEvent(new window.Event("change"));
  await until(() => $("files-status").textContent.includes("Uploaded 1 file"), "upload /ext/tv.ir");
  assert.equal(new TextDecoder().decode(flipper.files.get("/ext/tv.ir")), "ir-capture-payload");

  // 3. Download file and verify matching bytes
  const tvRow = [...$("file-list").querySelectorAll("tr")].find((tr) =>
    tr.textContent.includes("tv.ir"),
  );
  const dlBtn = [...tvRow.querySelectorAll(".action-link")].find(
    (b) => b.textContent === "Download",
  );
  dlBtn.click();
  await until(
    () => downloads.length === 1 && $("files-status").textContent.includes("Downloaded tv.ir"),
    "download tv.ir",
  );
  assert.equal(downloads[0].filename, "tv.ir");
  assert.equal(await downloads[0].blob.text(), "ir-capture-payload");

  // 4. Rename file
  const tvRowAfter = [...$("file-list").querySelectorAll("tr")].find((tr) =>
    tr.textContent.includes("tv.ir"),
  );
  const renBtn = [...tvRowAfter.querySelectorAll(".action-link")].find(
    (b) => b.textContent === "Rename",
  );
  renBtn.click();
  $("rename-name").value = "living_room_tv.ir";
  $("rename-form").dispatchEvent(new window.Event("submit", { cancelable: true }));
  await until(
    () => $("files-status").textContent.includes("Renamed tv.ir to living_room_tv.ir"),
    "rename to living_room_tv.ir",
  );
  assert.equal(flipper.files.has("/ext/living_room_tv.ir"), true);
  assert.equal(flipper.files.has("/ext/tv.ir"), false);

  // 5. Delete non-empty folder (subghz) with explicit confirmation dialog
  const subRow = [...$("file-list").querySelectorAll("tr")].find((tr) =>
    tr.textContent.includes("subghz/"),
  );
  const delBtn = [...subRow.querySelectorAll(".action-link")].find(
    (b) => b.textContent === "Delete",
  );
  delBtn.click();
  assert.equal($("confirm-dialog").hasAttribute("open"), true);
  assert.match($("confirm-message").textContent, /permanently delete "\/ext\/subghz"/);
  $("confirm-ok").click();
  await until(
    () => $("files-status").textContent.includes("Deleted subghz/"),
    "recursive delete /ext/subghz",
  );
  assert.equal(flipper.dirs.has("/ext/subghz"), false);
  assert.equal(flipper.files.has("/ext/subghz/garage_door.sub"), false);
});

test("backs up SD card to a valid .tgz archive and restores a .tgz archive onto /ext", async () => {
  const { window, $, flipper, downloads } = await openFilesPage({ seed: seedSampleSd });
  $("connect").click();
  await until(() => !$("explorer").hidden && $("file-list").children.length > 0, "connected");

  // Full SD backup
  $("backup-btn").click();
  window.document.querySelector('input[name="backup-scope"][value="full"]').checked = true;
  $("backup-form").dispatchEvent(new window.Event("submit", { cancelable: true }));
  await until(() => downloads.length === 1, "sd backup download");
  assert.match(downloads[0].filename, /Testy-ext-backup-.*\.tgz$/);

  const tgzBytes = new Uint8Array(await downloads[0].blob.arrayBuffer());
  const unpacked = untar(await gunzip(tgzBytes));
  const names = unpacked
    .filter((e) => e.type === "file")
    .map((e) => e.name)
    .sort();
  assert.deepEqual(names, ["readme.txt", "subghz/garage_door.sub", "subghz/gate_remote.sub"]);

  // Restore a new .tgz into /ext
  const restoreArchive = await createTgz([
    { name: "restored", type: "dir" },
    { name: "restored/card.nfc", type: "file", data: new TextEncoder().encode("nfc-data") },
  ]);
  const fakeTgz = {
    name: "my-backup.tgz",
    size: restoreArchive.length,
    arrayBuffer: async () => restoreArchive.buffer,
  };
  $("restore-btn").click();
  Object.defineProperty($("restore-input"), "files", { value: [fakeTgz], configurable: true });
  $("restore-input").dispatchEvent(new window.Event("change"));
  await until(() => !$("restore-start").disabled, "restore archive parsed");
  $("restore-form").dispatchEvent(new window.Event("submit", { cancelable: true }));
  await until(() => $("confirm-dialog").hasAttribute("open"), "restore confirmation dialog");
  $("confirm-ok").click();
  await until(() => flipper.files.has("/ext/restored/card.nfc"), "restore completed");
  assert.equal(new TextDecoder().decode(flipper.files.get("/ext/restored/card.nfc")), "nfc-data");
});

test("backs up and restores /int using storageBackupCreate and storageBackupRestore", async () => {
  const { window, $, flipper, downloads } = await openFilesPage({ seed: seedSampleSd });
  $("connect").click();
  await until(() => !$("explorer").hidden, "connected");

  $("root-int").click();
  await until(
    () =>
      $("root-int").getAttribute("aria-pressed") === "true" &&
      $("dropzone").textContent.endsWith("to /int") &&
      !$("backup-btn").disabled,
    "on /int",
  );

  // Back up /int
  $("backup-btn").click();
  $("backup-form").dispatchEvent(new window.Event("submit", { cancelable: true }));
  await until(() => downloads.length === 1 && !$("backup-btn").disabled, "int backup download");
  assert.match(downloads[0].filename, /Testy-int-backup-.*\.tgz$/);
  // Temp file cleaned up (the page deletes it after starting the download)
  await until(
    () => !flipper.files.has("/ext/.flipware-int-backup.tar"),
    "int backup temp file removed",
  );

  // Wipe /int/.bt.settings and restore from the downloaded backup
  flipper.files.delete("/int/.bt.settings");
  const intBackupBytes = new Uint8Array(await downloads[0].blob.arrayBuffer());
  const fakeIntTgz = {
    name: downloads[0].filename,
    size: intBackupBytes.length,
    arrayBuffer: async () => intBackupBytes.buffer,
  };

  $("restore-btn").click();
  Object.defineProperty($("restore-input"), "files", { value: [fakeIntTgz], configurable: true });
  $("restore-input").dispatchEvent(new window.Event("change"));
  await until(() => !$("restore-start").disabled, "int restore parsed");
  $("restore-form").dispatchEvent(new window.Event("submit", { cancelable: true }));
  await until(() => $("confirm-dialog").hasAttribute("open"), "int restore confirm");
  $("confirm-ok").click();
  await until(
    () => flipper.files.has("/int/.bt.settings") && !$("restore-btn").disabled,
    "int restore finished",
  );
  assert.equal(new TextDecoder().decode(flipper.files.get("/int/.bt.settings")), "bt-int-data");
  await until(
    () => !flipper.files.has("/ext/.flipware-int-restore.tar"),
    "int restore temp file removed",
  );
});

test("PIN-locked Flipper shows actionable NoCliError message with inline Retry and Troubleshooting FAQ", async () => {
  const { window, $, flipper } = await openFilesPage({ flipperOpts: { locked: true } });
  $("connect").click();
  await until(() => $("connect-status").className.includes("bad"), "NoCliError status", 15000);
  assert.match($("connect-status").textContent, /If it has a PIN, unlock it/);
  assert.equal($("explorer").hidden, true);

  const retryBtn = $("connect-status").querySelector("button.btn-inline");
  assert.ok(retryBtn, "inline Retry button rendered");
  assert.equal(retryBtn.textContent, "Retry");
  assert.equal(retryBtn.dataset.focusKey, "status:connect-status:retry");
  const faqLink = $("connect-status").querySelector('a.status-link[href="/faq/#no-answer"]');
  assert.ok(faqLink, "Troubleshooting FAQ link rendered");
  assert.equal(faqLink.textContent, "Troubleshooting FAQ");

  // Unlock Flipper and click Retry -> connects cleanly and moves focus to a valid control
  flipper.opts.locked = false;
  retryBtn.focus();
  retryBtn.click();
  await until(
    () => !$("explorer").hidden && $("connect-status").textContent === "Connected.",
    "connected via Retry",
  );
  assert.equal(window.document.activeElement, $("disconnect"));
});

test("USB request and port-open failures on /files/ render inline Retry and Troubleshooting FAQ link", async () => {
  const { $ } = await openFilesPage();
  const origRequestPort = globalThis.navigator.serial.requestPort;
  let mode = "request";
  globalThis.navigator.serial.requestPort = async () => {
    if (mode === "request") {
      throw new DOMException("No permission", "SecurityError");
    }
    const port = await origRequestPort();
    if (mode === "open") {
      port.open = async () => {
        throw new DOMException("Port busy", "InvalidStateError");
      };
    }
    return port;
  };

  $("connect").click();
  await until(() => $("connect-status").className.includes("bad"), "request stage error");
  assert.match($("connect-status").textContent, /Couldn't open the list of USB devices:/);
  assert.equal($("connect-status").querySelector("button.btn-inline")?.textContent, "Retry");
  assert.equal(
    $("connect-status").querySelector('a.status-link[href="/faq/#no-answer"]')?.textContent,
    "Troubleshooting FAQ",
  );

  mode = "open";
  $("connect-status").querySelector("button.btn-inline").click();
  await until(
    () => /already in use|another app|tab/i.test($("connect-status").textContent),
    "open stage error",
  );
  assert.equal($("connect-status").querySelector("button.btn-inline")?.textContent, "Retry");
  assert.equal(
    $("connect-status").querySelector('a.status-link[href="/faq/#no-answer"]')?.textContent,
    "Troubleshooting FAQ",
  );

  mode = "ok";
  $("connect-status").querySelector("button.btn-inline").click();
  await until(
    () => !$("explorer").hidden && $("connect-status").textContent === "Connected.",
    "recovered on Retry",
  );
});

test("exposes accessible labels, hidden separators, select-all indeterminate state, and modal error semantics", async () => {
  const { window, $ } = await openFilesPage({ seed: seedSampleSd });

  // Static modal aria-describedby bindings
  assert.equal($("confirm-dialog").getAttribute("aria-describedby"), "confirm-message");
  assert.equal($("mkdir-name").getAttribute("aria-describedby"), "mkdir-error");
  assert.equal($("rename-name").getAttribute("aria-describedby"), "rename-error");
  assert.equal($("restore-input").getAttribute("aria-describedby"), "restore-error");

  $("connect").click();
  await until(
    () => !$("explorer").hidden && $("file-list").children.length > 0,
    "connected listing",
  );

  // Navigate into subghz/ to inspect parent button, breadcrumb separators, and row actions
  const subghzBtn = [...window.document.querySelectorAll(".entry-link")].find(
    (b) => b.textContent === "subghz/",
  );
  subghzBtn.click();
  await until(() => $("dropzone").textContent.includes("/ext/subghz"), "navigate into /ext/subghz");

  // Breadcrumb separators hidden from assistive tech
  const crumbSeps = [...window.document.querySelectorAll("#breadcrumbs .crumb-sep")];
  assert.ok(crumbSeps.length >= 1, "breadcrumb separator rendered");
  for (const sep of crumbSeps) {
    assert.equal(sep.getAttribute("aria-hidden"), "true");
  }

  // Parent folder ".." button has contextual aria-label
  const parentBtn = [...window.document.querySelectorAll("#file-list .entry-link")].find(
    (b) => b.textContent === "..",
  );
  assert.ok(parentBtn, "parent folder button rendered");
  assert.equal(parentBtn.getAttribute("aria-label"), "Go to parent folder");

  // Row actions preserve compact textContent while exposing item-scoped aria-label and hidden separators
  const garageRow = [...$("file-list").querySelectorAll("tr")].find((tr) =>
    tr.textContent.includes("garage_door.sub"),
  );
  const garageActions = [...garageRow.querySelectorAll(".action-link")];
  assert.deepEqual(
    garageActions.map((b) => [b.textContent, b.getAttribute("aria-label")]),
    [
      ["Inspect", "Inspect garage_door.sub"],
      ["Open in Pulse Plotter", "Open in Pulse Plotter garage_door.sub"],
      ["Edit", "Edit garage_door.sub"],
      ["Download", "Download garage_door.sub"],
      ["Rename", "Rename garage_door.sub"],
      ["Delete", "Delete garage_door.sub"],
    ],
  );
  const actionSeps = [...garageRow.querySelectorAll(".action-sep")];
  assert.equal(actionSeps.length, 5);
  for (const sep of actionSeps) {
    assert.equal(sep.getAttribute("aria-hidden"), "true");
  }

  const capturedRow = [...$("file-list").querySelectorAll("tr")].find((tr) =>
    tr.textContent.includes("captured/"),
  );
  const capturedActions = [...capturedRow.querySelectorAll(".action-link")];
  assert.deepEqual(
    capturedActions.map((b) => [b.textContent, b.getAttribute("aria-label")]),
    [
      ["Download", "Download captured"],
      ["Rename", "Rename captured"],
      ["Delete", "Delete captured"],
    ],
  );

  // #select-all indeterminate state on partial selection
  const selectAll = $("select-all");
  const rowChecks = [...$("file-list").querySelectorAll('input[type="checkbox"]')];
  assert.equal(rowChecks.length, 3);
  assert.equal(selectAll.checked, false);
  assert.equal(selectAll.indeterminate, false);

  rowChecks[0].checked = true;
  rowChecks[0].dispatchEvent(new window.Event("change"));
  assert.equal(selectAll.checked, false);
  assert.equal(selectAll.indeterminate, true);

  rowChecks[1].checked = true;
  rowChecks[1].dispatchEvent(new window.Event("change"));
  rowChecks[2].checked = true;
  rowChecks[2].dispatchEvent(new window.Event("change"));
  assert.equal(selectAll.checked, true);
  assert.equal(selectAll.indeterminate, false);

  rowChecks[0].checked = false;
  rowChecks[0].dispatchEvent(new window.Event("change"));
  assert.equal(selectAll.checked, false);
  assert.equal(selectAll.indeterminate, true);

  // #mkdir-name aria-invalid toggling on error, valid input, and dialog reopen
  $("mkdir-btn").click();
  assert.equal($("mkdir-name").getAttribute("aria-invalid"), null);
  $("mkdir-name").value = "caf\u00e9";
  $("mkdir-form").dispatchEvent(new window.Event("submit", { cancelable: true }));
  assert.equal($("mkdir-name").getAttribute("aria-invalid"), "true");

  $("mkdir-name").value = "valid_dir";
  $("mkdir-name").dispatchEvent(new window.Event("input"));
  assert.equal($("mkdir-name").getAttribute("aria-invalid"), null);

  $("mkdir-name").value = "bad/name";
  $("mkdir-form").dispatchEvent(new window.Event("submit", { cancelable: true }));
  assert.equal($("mkdir-name").getAttribute("aria-invalid"), "true");
  $("mkdir-btn").click();
  assert.equal($("mkdir-name").getAttribute("aria-invalid"), null);

  // #rename-name aria-invalid toggling on error, valid input, and dialog reopen
  const renameBtn = garageActions.find((b) => b.textContent === "Rename");
  renameBtn.click();
  assert.equal($("rename-name").getAttribute("aria-invalid"), null);
  $("rename-name").value = "bad/name";
  $("rename-form").dispatchEvent(new window.Event("submit", { cancelable: true }));
  assert.equal($("rename-name").getAttribute("aria-invalid"), "true");

  $("rename-name").value = "garage_door_2.sub";
  $("rename-name").dispatchEvent(new window.Event("input"));
  assert.equal($("rename-name").getAttribute("aria-invalid"), null);

  $("rename-name").value = "..";
  $("rename-form").dispatchEvent(new window.Event("submit", { cancelable: true }));
  assert.equal($("rename-name").getAttribute("aria-invalid"), "true");
  renameBtn.click();
  assert.equal($("rename-name").getAttribute("aria-invalid"), null);

  // #restore-input aria-invalid toggling on corrupt archive, valid archive, and dialog reopen
  $("restore-btn").click();
  assert.equal($("restore-input").getAttribute("aria-invalid"), null);
  const badBytes = new Uint8Array([0x1f, 0x8b, 0x00, 0x01, 0x02]);
  const badFile = {
    name: "corrupt.tgz",
    size: badBytes.length,
    arrayBuffer: async () => badBytes.buffer,
  };
  Object.defineProperty($("restore-input"), "files", { value: [badFile], configurable: true });
  $("restore-input").dispatchEvent(new window.Event("change"));
  await until(
    () => $("restore-error").textContent.includes("Couldn't read archive"),
    "restore error",
  );
  assert.equal($("restore-input").getAttribute("aria-invalid"), "true");

  const validArchive = await createTgz([
    { name: "ok.txt", type: "file", data: new TextEncoder().encode("ok") },
  ]);
  const goodFile = {
    name: "good.tgz",
    size: validArchive.length,
    arrayBuffer: async () => validArchive.buffer,
  };
  Object.defineProperty($("restore-input"), "files", { value: [goodFile], configurable: true });
  $("restore-input").dispatchEvent(new window.Event("change"));
  await until(() => !$("restore-start").disabled, "valid restore archive parsed");
  assert.equal($("restore-input").getAttribute("aria-invalid"), null);

  Object.defineProperty($("restore-input"), "files", { value: [badFile], configurable: true });
  $("restore-input").dispatchEvent(new window.Event("change"));
  await until(
    () => $("restore-error").textContent.includes("Couldn't read archive"),
    "restore error again",
  );
  assert.equal($("restore-input").getAttribute("aria-invalid"), "true");
  $("restore-btn").click();
  assert.equal($("restore-input").getAttribute("aria-invalid"), null);
});

test("auto-reconnects to granted Flipper on load, tears down on pagehide, and honors manual disconnect opt-out", async () => {
  let port;
  const { window, $, flipper, getRequestCount } = await openFilesPage({
    seed: seedSampleSd,
    getPorts: (f) => {
      port = fakePort(f);
      return [port];
    },
  });

  await until(
    () => !$("explorer").hidden && $("connect-status").textContent === "Auto-connected via USB.",
    "files auto-reconnect",
  );
  assert.equal(getRequestCount(), 0, "requestPort must not be called for auto-reconnect");
  assert.equal($("d-name").textContent, "Testy");
  assert.match($("file-list").textContent, /subghz\//);

  // Leaving page triggers pagehide teardown without setting manual disconnect opt-out
  window.dispatchEvent(new window.Event("pagehide"));
  await until(() => port.closed === true, "pagehide port close");
  assert.ok(
    flipper.received.some((m) => m.content === "stopSession"),
    "pagehide should stop RPC session",
  );
  assert.equal(window.sessionStorage.getItem(MANUAL_DISCONNECT_KEY), null);

  // Manual Disconnect sets sessionStorage opt-out flag
  const { window: w2, $: $2 } = await openFilesPage({
    seed: seedSampleSd,
    getPorts: (f) => [fakePort(f)],
  });
  await until(() => !$2("explorer").hidden, "second page auto-reconnect");
  $2("disconnect").click();
  await until(() => $2("connect-status").textContent === "Disconnected.", "manual disconnect");
  assert.equal(w2.sessionStorage.getItem(MANUAL_DISCONNECT_KEY), "1");

  // Subsequent page load with opt-out flag stays disconnected
  const { $: $3, getRequestCount: req3 } = await openFilesPage({
    seed: seedSampleSd,
    getPorts: (f) => [fakePort(f)],
    manualDisconnected: true,
  });
  await new Promise((r) => setTimeout(r, 40));
  assert.equal($3("explorer").hidden, true);
  assert.equal(req3(), 0);
});

test("maintains keyboard focus across connect, navigateTo, switchRoot, sorting, runBusy actions, and disconnect", async () => {
  const { window, $, downloads } = await openFilesPage({ seed: seedSampleSd });
  const doc = window.document;

  // 1. Connect transfers focus from #connect to #disconnect
  $("connect").focus();
  $("connect").click();
  await until(() => !$("explorer").hidden && $("file-list").children.length > 0, "connected");
  assert.equal(doc.activeElement, $("disconnect"), "connect moves focus to #disconnect");

  // 2. Navigate into subghz/ moves focus to first interactive row control ('..' button)
  const subghzBtn = [...doc.querySelectorAll(".entry-link")].find(
    (b) => b.textContent === "subghz/",
  );
  assert.equal(subghzBtn.dataset.focusKey, "entry:/ext/subghz:open");
  subghzBtn.focus();
  subghzBtn.click();
  await until(() => $("dropzone").textContent.includes("/ext/subghz"), "navigated to /ext/subghz");
  assert.notEqual(doc.activeElement, doc.body, "focus does not drop to body after navigateTo");
  assert.equal(
    doc.activeElement.dataset.focusKey,
    "entry:..:open",
    "focus lands on first interactive row control",
  );

  // 3. Breadcrumb navigation back to /ext moves focus to first interactive row control
  const rootCrumb = doc.querySelector('.crumb-btn[data-focus-key="crumb:/ext"]');
  assert.ok(rootCrumb, "breadcrumb has deterministic data-focus-key");
  rootCrumb.focus();
  rootCrumb.click();
  await until(() => $("dropzone").textContent.endsWith("to /ext"), "breadcrumb back to /ext");
  assert.notEqual(doc.activeElement, doc.body);
  assert.ok(
    $("file-list").contains(doc.activeElement),
    "focus lands inside #file-list after breadcrumb navigation",
  );

  // 4. Sorting keeps focus on the clicked .sort-btn
  const sizeSortBtn = doc.querySelector('.sort-btn[data-sort="size"]');
  sizeSortBtn.focus();
  sizeSortBtn.click();
  assert.equal(doc.activeElement, sizeSortBtn, "sorting keeps focus on .sort-btn");

  // 5. runBusy download restores focus to the exact Download button
  const readmeDl = doc.querySelector('[data-focus-key="entry:/ext/readme.txt:download"]');
  assert.ok(readmeDl, "download button has deterministic data-focus-key");
  readmeDl.focus();
  readmeDl.click();
  await until(
    () => downloads.length === 1 && $("files-status").textContent.includes("Downloaded readme.txt"),
    "download finished",
  );
  assert.equal(
    doc.activeElement.dataset.focusKey,
    "entry:/ext/readme.txt:download",
    "runBusy restores focus to triggering control",
  );

  // 6. runBusy delete falls back to nearest surviving row (never document.body)
  const delReadme = doc.querySelector('[data-focus-key="entry:/ext/readme.txt:delete"]');
  delReadme.focus();
  delReadme.click();
  assert.equal($("confirm-dialog").hasAttribute("open"), true);
  $("confirm-ok").focus();
  $("confirm-ok").click();
  await until(
    () => $("files-status").textContent.includes("Deleted readme.txt"),
    "delete finished",
  );
  assert.notEqual(doc.activeElement, doc.body, "delete never drops focus to document.body");
  assert.ok(
    $("file-list").contains(doc.activeElement),
    "delete falls back to nearest surviving row",
  );

  // 7. switchRoot to /int moves focus to first interactive row control when hidden files are shown
  $("toggle-hidden-btn").click();
  $("root-int").focus();
  $("root-int").click();
  await until(
    () =>
      $("root-int").getAttribute("aria-pressed") === "true" &&
      $("file-list").textContent.includes(".bt.settings"),
    "switched to /int",
  );
  assert.notEqual(doc.activeElement, doc.body);
  assert.ok(
    $("file-list").contains(doc.activeElement),
    "switchRoot focuses first interactive row control",
  );

  // 8. Disconnect transfers focus from #disconnect back to #connect
  $("disconnect").focus();
  $("disconnect").click();
  await until(() => !$("connect-bar").hidden, "disconnected");
  assert.equal(doc.activeElement, $("connect"), "disconnect moves focus back to #connect");
});

test("connect() sends exactly 3 RPCs after session.start() with no redundant probes", async () => {
  const { $, flipper } = await openFilesPage({ seed: seedSampleSd });
  $("connect").click();
  await until(
    () => !$("explorer").hidden && $("file-list").children.length > 0,
    "connected listing",
  );

  const rpcs = flipper.received
    .filter((m) => m.content !== "systemPingRequest")
    .map((m) => {
      if (m.content === "storageInfoRequest")
        return `storageInfoRequest(${m.storageInfoRequest.path})`;
      if (m.content === "storageListRequest")
        return `storageListRequest(${m.storageListRequest.path})`;
      return m.content;
    });

  assert.deepEqual(rpcs, [
    "systemDeviceInfoRequest",
    "storageInfoRequest(/ext)",
    "storageListRequest(/ext)",
  ]);
  assert.equal($("d-name").textContent, "Testy");
  assert.equal($("d-firmware").textContent, "Momentum mntm-012");
  assert.match($("d-storage").textContent, /SD card: .* free/);
});

test("Live screen modal on /files/ streams only while open, rotates, exports PNG, scopes keyboard shortcuts, and restores focus", async () => {
  const { window, $, flipper } = await openFilesPage({ seed: seedSampleSd });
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

  $("connect").click();
  await until(() => !$("explorer").hidden, "connected");
  assert.equal(flipper.streaming, false, "must not start screen stream on connect");

  // Keyboard shortcuts must be ignored while the modal is closed.
  window.document.body.dispatchEvent(
    new window.KeyboardEvent("keydown", { key: "ArrowUp", bubbles: true }),
  );
  window.document.body.dispatchEvent(
    new window.KeyboardEvent("keyup", { key: "ArrowUp", bubbles: true }),
  );
  await new Promise((r) => setTimeout(r, 25));
  assert.equal(flipper.inputEvents.length, 0, "shortcuts ignored when modal closed");

  const liveBtn = $("live-screen-btn");
  assert.equal(liveBtn.disabled, false);
  liveBtn.click();

  await until(
    () => flipper.streaming && canvasOps.putImageData.length >= 1,
    "stream started on modal open",
  );
  const dialog = $("live-screen-dialog");
  assert.equal(dialog.hasAttribute("open"), true);

  // Keyboard shortcuts are ignored outside .live-modal-bezel and work when the bezel is focused.
  const dialogKd = new window.KeyboardEvent("keydown", {
    key: "Backspace",
    bubbles: true,
    cancelable: true,
  });
  dialog.dispatchEvent(dialogKd);
  assert.equal(
    dialogKd.defaultPrevented,
    false,
    "dialog target outside bezel must not capture shortcuts",
  );
  assert.equal(flipper.inputEvents.length, 0, "no input sent when bezel is not focused");

  const bezel = dialog.querySelector(".live-modal-bezel");
  bezel.focus();
  bezel.dispatchEvent(
    new window.KeyboardEvent("keydown", { key: "Backspace", bubbles: true, cancelable: true }),
  );
  bezel.dispatchEvent(new window.KeyboardEvent("keyup", { key: "Backspace", bubbles: true }));
  await until(() => flipper.inputEvents.length === 3, "modal Backspace input");
  assert.deepEqual(flipper.inputEvents, [
    { key: 5, type: 0 },
    { key: 5, type: 2 },
    { key: 5, type: 1 },
  ]);

  // Rotate 90 degrees and save 4x PNG.
  const modalCanvas = dialog.querySelector(".live-modal-canvas");
  dialog.querySelector(".live-modal-rotate").click();
  assert.equal(modalCanvas.width, 64);
  assert.equal(modalCanvas.height, 128);
  assert.equal(modalCanvas.dataset.orientation, "vertical");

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
  assert.match(downloaded?.download || "", /^flipper-screen-\d{8}-\d{6}\.png$/);
  assert.ok(canvasOps.drawImage.some((d) => d.w === 256 && d.h === 512));

  // Closing the modal stops screen stream and restores focus to Live screen button.
  dialog.querySelector(".live-modal-close").click();
  await until(() => !flipper.streaming, "stream stopped on modal close");
  assert.equal(dialog.hasAttribute("open"), false);
  assert.equal(window.document.activeElement, liveBtn, "focus returns to Live screen button");
  assert.ok(flipper.received.some((m) => m.content === "guiStopScreenStreamRequest"));
});

test("/files/ keeps #stage outside #progress[hidden] without aria-live and announces transfer stages and #restore-summary via shared announcer", async () => {
  const { window, $ } = await openFilesPage({ seed: seedSampleSd });

  const progress = $("progress");
  const stage = $("stage");
  assert.equal(progress.hidden, true);
  assert.equal(progress.contains(stage), false, "#stage must be outside #progress[hidden]");
  assert.equal(stage.getAttribute("aria-live"), null, "#stage must not duplicate aria-live");
  assert.equal($("restore-summary").getAttribute("aria-live"), null);
  assert.equal($("restore-summary").getAttribute("role"), null);

  $("connect").click();
  await until(() => !$("explorer").hidden && $("file-list").children.length > 0, "connected");

  // Selecting a restore archive announces #restore-summary via the shared polite region.
  const restoreArchive = await createTgz([
    { name: "demo", type: "dir" },
    { name: "demo/test.sub", type: "file", data: new TextEncoder().encode("sub-data") },
  ]);
  const fakeTgz = {
    name: "demo.tgz",
    size: restoreArchive.length,
    arrayBuffer: async () => restoreArchive.buffer,
  };
  $("restore-btn").click();
  Object.defineProperty($("restore-input"), "files", { value: [fakeTgz], configurable: true });
  $("restore-input").dispatchEvent(new window.Event("change"));
  await until(() => !$("restore-start").disabled, "restore parsed");

  const restoreDialog = $("restore-dialog");
  const modalPolite = restoreDialog.querySelector('[role="status"][aria-live="polite"]');
  assert.ok(modalPolite, "modal polite announcer mounted inside open #restore-dialog");
  await until(
    () => modalPolite.textContent === $("restore-summary").textContent,
    "modal polite announcement flushed",
  );
  assert.match(modalPolite.textContent, /Ready: 1 file, 1 folder/);

  // Closing #restore-dialog cleans up modal regions so future announcements return to document.body.
  restoreDialog.querySelector("[data-modal-cancel]").click();
  assert.equal(restoreDialog.querySelector('[data-a11y-announce="polite"]'), null);
});

function makeFakeFile(name, content, webkitRelativePath = "") {
  const bytes = typeof content === "string" ? new TextEncoder().encode(content) : content;
  return {
    name,
    size: bytes.length,
    webkitRelativePath,
    arrayBuffer: async () =>
      bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.byteLength),
  };
}

function makeFileEntry(name, content) {
  const file = makeFakeFile(name, content);
  return {
    isFile: true,
    isDirectory: false,
    name,
    file: (cb) => cb(file),
  };
}

function makeDirEntry(name, children) {
  return {
    isFile: false,
    isDirectory: true,
    name,
    createReader() {
      // Simulate multi-batch readEntries behavior (1 item per call, then [])
      let idx = 0;
      return {
        readEntries(cb) {
          if (idx < children.length) {
            cb([children[idx++]]);
          } else {
            cb([]);
          }
        },
      };
    },
  };
}

test("uploads a nested folder via #upload-folder-input, validates paths, and prompts on top-level conflict", async () => {
  const { window, $, flipper } = await openFilesPage({ seed: seedSampleSd });
  $("connect").click();
  await until(() => !$("explorer").hidden && $("file-list").children.length > 0, "connected");

  // 1. Reject unsafe relative path segments (.. and non-ASCII)
  const badFiles = [makeFakeFile("evil.txt", "nope", "../escape/evil.txt")];
  Object.defineProperty($("upload-folder-input"), "files", { value: badFiles, configurable: true });
  $("upload-folder-input").dispatchEvent(new window.Event("change"));
  assert.match($("files-status").textContent, /Cannot upload/);
  assert.equal($("files-status").className.includes("bad"), true);

  const nonAsciiFiles = [makeFakeFile("caf\u00e9.txt", "nope", "folder/caf\u00e9.txt")];
  Object.defineProperty($("upload-folder-input"), "files", {
    value: nonAsciiFiles,
    configurable: true,
  });
  $("upload-folder-input").dispatchEvent(new window.Event("change"));
  assert.match($("files-status").textContent, /ASCII/);

  // 2. Upload valid nested folder tree
  const nestedFiles = [
    makeFakeFile("a.sub", "Filetype: SubGhz\nA", "my_captures/a.sub"),
    makeFakeFile("b.sub", "Filetype: SubGhz\nB", "my_captures/nested/deep/b.sub"),
  ];
  Object.defineProperty($("upload-folder-input"), "files", {
    value: nestedFiles,
    configurable: true,
  });
  $("upload-folder-input").dispatchEvent(new window.Event("change"));
  await until(
    () => $("files-status").textContent.includes("Uploaded 2 files"),
    "nested folder upload",
  );

  assert.equal(flipper.dirs.has("/ext/my_captures"), true);
  assert.equal(flipper.dirs.has("/ext/my_captures/nested"), true);
  assert.equal(flipper.dirs.has("/ext/my_captures/nested/deep"), true);
  assert.equal(
    new TextDecoder().decode(flipper.files.get("/ext/my_captures/a.sub")),
    "Filetype: SubGhz\nA",
  );
  assert.equal(
    new TextDecoder().decode(flipper.files.get("/ext/my_captures/nested/deep/b.sub")),
    "Filetype: SubGhz\nB",
  );

  // 3. Re-uploading conflicting top-level folder prompts for overwrite confirmation
  const conflictFiles = [makeFakeFile("a.sub", "updated-a", "my_captures/a.sub")];
  Object.defineProperty($("upload-folder-input"), "files", {
    value: conflictFiles,
    configurable: true,
  });
  $("upload-folder-input").dispatchEvent(new window.Event("change"));
  await until(() => $("confirm-dialog").hasAttribute("open"), "conflict confirm dialog");
  assert.match($("confirm-message").textContent, /my_captures/);
  $("confirm-ok").click();
  await until(
    () => new TextDecoder().decode(flipper.files.get("/ext/my_captures/a.sub")) === "updated-a",
    "overwrite completed",
  );
});

test("drag-and-drop traverses dropped FileSystemDirectoryEntry trees via webkitGetAsEntry()", async () => {
  const { window, $, flipper } = await openFilesPage({ seed: seedSampleSd });
  $("connect").click();
  await until(() => !$("explorer").hidden && $("file-list").children.length > 0, "connected");

  const droppedTree = makeDirEntry("dropped_pack", [
    makeFileEntry("readme.md", "# Dropped Pack\n"),
    makeDirEntry("ir", [makeFileEntry("ac.ir", "Filetype: IR signals file\n")]),
    makeDirEntry("empty_sub", []),
  ]);

  const dropEvent = new window.Event("drop", { bubbles: true, cancelable: true });
  Object.defineProperty(dropEvent, "dataTransfer", {
    value: {
      items: [{ webkitGetAsEntry: () => droppedTree }],
      files: [],
    },
  });
  $("dropzone").dispatchEvent(dropEvent);

  await until(
    () => $("files-status").textContent.includes("Uploaded 2 files"),
    "drag-and-drop folder upload",
  );
  assert.equal(flipper.dirs.has("/ext/dropped_pack"), true);
  assert.equal(flipper.dirs.has("/ext/dropped_pack/ir"), true);
  assert.equal(flipper.dirs.has("/ext/dropped_pack/empty_sub"), true);
  assert.equal(
    new TextDecoder().decode(flipper.files.get("/ext/dropped_pack/readme.md")),
    "# Dropped Pack\n",
  );
  assert.equal(
    new TextDecoder().decode(flipper.files.get("/ext/dropped_pack/ir/ac.ir")),
    "Filetype: IR signals file\n",
  );
});

test("batch deletes multiple selected files and folders via Delete selected toolbar button", async () => {
  const { window, $, flipper } = await openFilesPage({ seed: seedSampleSd });
  $("connect").click();
  await until(() => !$("explorer").hidden && $("file-list").children.length > 0, "connected");

  // Hidden when nothing is selected
  assert.equal($("delete-selected-btn").hidden, true);

  // Select both subghz/ and readme.txt via select-all
  $("select-all").checked = true;
  $("select-all").dispatchEvent(new window.Event("change"));
  assert.equal($("delete-selected-btn").hidden, false);
  assert.equal($("delete-selected-btn").textContent, "Delete selected (2)");

  // Click Delete selected (2) -> confirm dialog appears
  $("delete-selected-btn").click();
  assert.equal($("confirm-dialog").hasAttribute("open"), true);
  assert.match($("confirm-title").textContent, /Delete 2 selected items\?/);
  assert.match($("confirm-message").textContent, /recursively/);
  $("confirm-ok").click();

  await until(
    () => $("files-status").textContent.includes("Deleted 2 items"),
    "batch delete completed",
  );
  assert.equal(flipper.dirs.has("/ext/subghz"), false);
  assert.equal(flipper.files.has("/ext/subghz/garage_door.sub"), false);
  assert.equal(flipper.files.has("/ext/readme.txt"), false);
  assert.equal($("delete-selected-btn").hidden, true);
});

test("downloads a folder as a valid .tgz archive from the folder row Download action", async () => {
  const { $, downloads } = await openFilesPage({ seed: seedSampleSd });
  $("connect").click();
  await until(() => !$("explorer").hidden && $("file-list").children.length > 0, "connected");

  const subRow = [...$("file-list").querySelectorAll("tr")].find((tr) =>
    tr.textContent.includes("subghz/"),
  );
  const dlBtn = [...subRow.querySelectorAll(".action-link")].find(
    (b) => b.textContent === "Download",
  );
  assert.ok(dlBtn, "folder row has Download action");
  dlBtn.click();

  await until(
    () => downloads.length === 1 && $("files-status").textContent.includes("Downloaded subghz.tgz"),
    "folder download",
  );
  assert.equal(downloads[0].filename, "subghz.tgz");

  const tgzBytes = new Uint8Array(await downloads[0].blob.arrayBuffer());
  const unpacked = untar(await gunzip(tgzBytes));
  const fileNames = unpacked
    .filter((e) => e.type === "file")
    .map((e) => e.name)
    .sort();
  assert.deepEqual(fileNames, ["subghz/garage_door.sub", "subghz/gate_remote.sub"]);
  const dirNames = unpacked
    .filter((e) => e.type === "dir")
    .map((e) => e.name)
    .sort();
  assert.equal(dirNames.includes("subghz/captured"), true);
});

test("modal editor opens editable files, guards unsaved changes, saves edits, and rejects binary or >512 KB files", async () => {
  const { window, $, flipper } = await openFilesPage({
    seed: (f) => {
      seedSampleSd(f);
      f.files.set("/ext/binary.txt", new Uint8Array([0x41, 0x00, 0x42, 0x43]));
      f.files.set("/ext/huge.log", new Uint8Array(513 * 1024).fill(0x61));
      f.files.set("/ext/app.fap", new Uint8Array([0x7f, 0x45, 0x4c, 0x46]));
      f.files.set("/int/config.cfg", new TextEncoder().encode("mode=1\n"));
    },
  });
  $("connect").click();
  await until(() => !$("explorer").hidden && $("file-list").children.length > 0, "connected");

  // Non-editable .fap file has no Edit button and plain text name
  const fapRow = [...$("file-list").querySelectorAll("tr")].find((tr) =>
    tr.textContent.includes("app.fap"),
  );
  assert.equal(
    [...fapRow.querySelectorAll(".action-link")].some((b) => b.textContent === "Edit"),
    false,
  );
  assert.equal(fapRow.querySelector(".entry-file-link"), null);

  // Reject binary file (contains NUL byte)
  const binRow = [...$("file-list").querySelectorAll("tr")].find((tr) =>
    tr.textContent.includes("binary.txt"),
  );
  binRow.querySelector(".entry-file-link").click();
  await until(
    () => $("files-status").textContent.includes("binary file detected"),
    "binary rejection",
  );
  assert.equal($("editor-dialog").hasAttribute("open"), false);

  // Reject >512 KB file
  const hugeRow = [...$("file-list").querySelectorAll("tr")].find((tr) =>
    tr.textContent.includes("huge.log"),
  );
  hugeRow.querySelector(".entry-file-link").click();
  assert.match($("files-status").textContent, /larger than 512 KB/);
  assert.equal($("editor-dialog").hasAttribute("open"), false);

  // Open readme.txt by clicking its clickable file name
  const readmeRow = [...$("file-list").querySelectorAll("tr")].find((tr) =>
    tr.textContent.includes("readme.txt"),
  );
  assert.ok(
    readmeRow.querySelector(".entry-file-link"),
    "editable file name is a clickable button",
  );
  readmeRow.querySelector(".entry-file-link").click();
  await until(() => $("editor-dialog").hasAttribute("open"), "editor opened");
  assert.equal($("editor-title").textContent, "Edit readme.txt");
  assert.equal($("editor-path").textContent, "/ext/readme.txt");
  assert.equal($("editor-textarea").value, "hello flipware");
  assert.equal($("editor-dirty").hidden, true);
  assert.equal($("editor-meta").textContent, "14 B · UTF-8");

  // Edit text -> dirty badge appears immediately and byte counter updates after debounce
  $("editor-textarea").value = "hello flipware updated!";
  $("editor-textarea").dispatchEvent(new window.Event("input"));
  assert.equal($("editor-dirty").hidden, false);
  assert.equal($("editor-meta").textContent, "14 B · UTF-8");
  await until(() => $("editor-meta").textContent === "23 B · UTF-8", "debounced byte counter");

  // Attempting to close via Escape (cancel) prompts for discard; cancelling keeps editor open
  $("editor-dialog").dispatchEvent(new window.Event("cancel", { cancelable: true }));
  assert.equal($("confirm-dialog").hasAttribute("open"), true);
  assert.match($("confirm-title").textContent, /Discard unsaved changes/);
  $("confirm-cancel").click();
  await new Promise((r) => setTimeout(r, 20));
  assert.equal($("editor-dialog").hasAttribute("open"), true);

  // Save edits -> writes back via session.writeFile and closes editor
  $("editor-save").click();
  await until(
    () =>
      !$("editor-dialog").hasAttribute("open") &&
      $("files-status").textContent.includes("Saved readme.txt"),
    "editor saved",
  );
  assert.equal(
    new TextDecoder().decode(flipper.files.get("/ext/readme.txt")),
    "hello flipware updated!",
  );

  // Re-open via Edit action button, make dirty, then confirm Discard
  const readmeRowAfter = [...$("file-list").querySelectorAll("tr")].find((tr) =>
    tr.textContent.includes("readme.txt"),
  );
  const editBtn = [...readmeRowAfter.querySelectorAll(".action-link")].find(
    (b) => b.textContent === "Edit",
  );
  assert.ok(editBtn, "editable file has Edit row action");
  editBtn.click();
  await until(() => $("editor-dialog").hasAttribute("open"), "editor reopened");
  $("editor-textarea").value = "discard me";
  $("editor-textarea").dispatchEvent(new window.Event("input"));
  $("editor-close").click();
  assert.equal($("confirm-dialog").hasAttribute("open"), true);
  $("confirm-ok").click();
  await until(() => !$("editor-dialog").hasAttribute("open"), "editor discarded and closed");
  assert.equal(
    new TextDecoder().decode(flipper.files.get("/ext/readme.txt")),
    "hello flipware updated!",
  );

  // Saving an /int file prompts for /int confirmation
  $("root-int").click();
  await until(() => $("file-list").textContent.includes("config.cfg"), "switched to /int");
  const cfgRow = [...$("file-list").querySelectorAll("tr")].find((tr) =>
    tr.textContent.includes("config.cfg"),
  );
  cfgRow.querySelector(".entry-file-link").click();
  await until(() => $("editor-dialog").hasAttribute("open"), "/int editor opened");
  $("editor-textarea").value = "mode=2\n";
  $("editor-textarea").dispatchEvent(new window.Event("input"));
  $("editor-save").click();
  assert.equal($("confirm-dialog").hasAttribute("open"), true);
  assert.match($("confirm-title").textContent, /internal storage \(\/int\)/);
  $("confirm-ok").click();
  await until(
    () =>
      !$("editor-dialog").hasAttribute("open") &&
      $("files-status").textContent.includes("Saved config.cfg"),
    "/int file saved",
  );
  assert.equal(new TextDecoder().decode(flipper.files.get("/int/config.cfg")), "mode=2\n");
});

test("/files/ live modal closes native dialog before focus() and moves focus to #connect on disconnect", async () => {
  const { window, $, flipper, getPort } = await openFilesPage({ seed: seedSampleSd });
  window.HTMLCanvasElement.prototype.getContext = () => ({
    createImageData: (w, h) => ({ width: w, height: h, data: new Uint8ClampedArray(w * h * 4) }),
    putImageData: () => {},
    clearRect: () => {},
    fillRect: () => {},
    drawImage: () => {},
  });

  $("connect").click();
  await until(() => !$("explorer").hidden, "connected");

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
    () => !dialog.hasAttribute("open") && !$("connect-bar").hidden,
    "modal closed on disconnect",
  );
  assert.equal(
    window.document.activeElement,
    $("connect"),
    "disconnect while modal open moves focus to #connect",
  );
});

test("editor save, folder upload, and batch delete restore focus without dropping to document.body", async () => {
  const { window, $ } = await openFilesPage({ seed: seedSampleSd });
  const doc = window.document;

  $("connect").focus();
  $("connect").click();
  await until(() => !$("explorer").hidden && $("file-list").children.length > 0, "connected");

  // 1. Verify deterministic data-focus-key attributes on toolbar and file link controls
  assert.equal($("upload-folder-btn").dataset.focusKey, "toolbar:upload-folder-btn");
  assert.equal($("delete-selected-btn").dataset.focusKey, "toolbar:delete-selected-btn");
  const fileLink = doc.querySelector(
    '.entry-file-link[data-focus-key="entry:/ext/readme.txt:open"]',
  );
  assert.ok(fileLink, ".entry-file-link has distinct deterministic data-focus-key");

  // 2. Saving in #editor-dialog opened from .entry-file-link restores focus to matching .entry-file-link in rebuilt tbody
  fileLink.focus();
  fileLink.click();
  await until(() => $("editor-dialog").hasAttribute("open"), "editor opened from file link");
  assert.equal(doc.activeElement, $("editor-textarea"));
  $("editor-textarea").value = "updated via file link";
  $("editor-textarea").dispatchEvent(new window.Event("input"));
  $("editor-save").focus();
  $("editor-save").click();
  await until(
    () =>
      !$("editor-dialog").hasAttribute("open") &&
      $("files-status").textContent.includes("Saved readme.txt"),
    "saved from file link",
  );
  assert.notEqual(doc.activeElement, doc.body, "editor save does not drop focus to body");
  assert.equal(
    doc.activeElement.dataset.focusKey,
    "entry:/ext/readme.txt:open",
    "focus returns to rebuilt .entry-file-link",
  );
  assert.notEqual(doc.activeElement, fileLink, "restored element is the rebuilt DOM node");

  // 3. Saving in #editor-dialog opened from Edit button restores focus to matching Edit button in rebuilt tbody
  const editBtn = doc.querySelector('[data-focus-key="entry:/ext/readme.txt:edit"]');
  assert.ok(editBtn);
  editBtn.focus();
  editBtn.click();
  await until(() => $("editor-dialog").hasAttribute("open"), "editor opened from Edit button");
  $("editor-textarea").value = "updated via edit btn";
  $("editor-textarea").dispatchEvent(new window.Event("input"));
  $("editor-save").focus();
  $("editor-save").click();
  await until(
    () =>
      !$("editor-dialog").hasAttribute("open") &&
      $("files-status").textContent.includes("Saved readme.txt"),
    "saved from Edit button",
  );
  assert.notEqual(doc.activeElement, doc.body);
  assert.equal(
    doc.activeElement.dataset.focusKey,
    "entry:/ext/readme.txt:edit",
    "focus returns to rebuilt Edit button",
  );
  assert.notEqual(doc.activeElement, editBtn, "restored Edit button is the rebuilt DOM node");

  // 4. Folder upload keeps focus on #upload-folder-btn
  $("upload-folder-btn").focus();
  const folderFile = makeFakeFile("hello.txt", "note", "docs/hello.txt");
  Object.defineProperty($("upload-folder-input"), "files", {
    value: [folderFile],
    configurable: true,
  });
  $("upload-folder-input").dispatchEvent(new window.Event("change"));
  await until(
    () => $("files-status").textContent.includes("Uploaded 1 file"),
    "folder upload finished",
  );
  assert.equal(
    doc.activeElement,
    $("upload-folder-btn"),
    "focus returns to #upload-folder-btn after folder upload",
  );

  // 5. Batch delete moves focus to nearest row control when rows remain
  const readmeCb = doc.querySelector('[data-focus-key="entry:/ext/readme.txt:select"]');
  readmeCb.checked = true;
  readmeCb.dispatchEvent(new window.Event("change"));
  assert.equal($("delete-selected-btn").hidden, false);
  $("delete-selected-btn").focus();
  $("delete-selected-btn").click();
  assert.equal($("confirm-dialog").hasAttribute("open"), true);
  $("confirm-ok").focus();
  $("confirm-ok").click();
  await until(
    () => $("files-status").textContent.includes("Deleted 1 item"),
    "partial batch delete finished",
  );
  assert.equal($("delete-selected-btn").hidden, true);
  assert.notEqual(doc.activeElement, doc.body, "partial batch delete never drops focus to body");
  assert.ok(
    $("file-list").contains(doc.activeElement),
    "partial batch delete moves focus to surviving row control",
  );

  // 6. Batch delete moves focus to #mkdir-btn when all rows are deleted
  $("select-all").checked = true;
  $("select-all").dispatchEvent(new window.Event("change"));
  assert.equal($("delete-selected-btn").hidden, false);
  $("delete-selected-btn").focus();
  $("delete-selected-btn").click();
  assert.equal($("confirm-dialog").hasAttribute("open"), true);
  $("confirm-ok").focus();
  $("confirm-ok").click();
  await until(
    () => $("file-list").textContent.includes("This folder is empty."),
    "all items deleted",
  );
  assert.equal(
    doc.activeElement,
    $("mkdir-btn"),
    "emptying folder via batch delete moves focus to #mkdir-btn",
  );
});

async function runRestoreFlow(window, $, fileName, bytes) {
  const fakeArchive = {
    name: fileName,
    size: bytes.length,
    arrayBuffer: async () =>
      bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.byteLength),
  };
  $("restore-btn").click();
  Object.defineProperty($("restore-input"), "files", { value: [fakeArchive], configurable: true });
  $("restore-input").dispatchEvent(new window.Event("change"));
  await until(() => !$("restore-start").disabled, `restore archive ${fileName} parsed`);
  $("restore-form").dispatchEvent(new window.Event("submit", { cancelable: true }));
  await until(
    () => $("confirm-dialog").hasAttribute("open"),
    `restore confirm dialog for ${fileName}`,
  );
  $("confirm-ok").click();
}

function summarizeRestoreRpcs(messages) {
  const writeIds = new Set();
  let protobufVersionCalls = 0;
  let mkdirCalls = 0;
  let tarExtractCalls = 0;
  let deleteCalls = 0;
  let writePayloadBytes = 0;
  for (const m of messages) {
    if (m.content === "systemProtobufVersionRequest") protobufVersionCalls++;
    else if (m.content === "storageMkdirRequest") mkdirCalls++;
    else if (m.content === "storageTarExtractRequest") tarExtractCalls++;
    else if (m.content === "storageDeleteRequest") deleteCalls++;
    else if (m.content === "storageWriteRequest") {
      writeIds.add(m.commandId);
      const data = m.storageWriteRequest?.file?.data;
      if (data) writePayloadBytes += data.length;
    }
  }
  const writeCalls = writeIds.size;
  return {
    protobufVersionCalls,
    writeCalls,
    mkdirCalls,
    tarExtractCalls,
    deleteCalls,
    total: protobufVersionCalls + writeCalls + mkdirCalls + tarExtractCalls + deleteCalls,
    writePayloadBytes,
  };
}

test("benchmark: /ext .tgz restore uses tarExtract with O(1) RPCs and compressed payload instead of per-file loop", async () => {
  const enc = new TextEncoder();
  const entries = [];
  const expectedFiles = new Map();
  let uncompressedTotal = 0;
  for (let d = 0; d < 5; d++) {
    const parent = `pack_${d}`;
    const nested = `${parent}/sub_${d}`;
    entries.push({ name: parent, type: "dir" });
    entries.push({ name: nested, type: "dir" });
    for (let f = 0; f < 10; f++) {
      const rel = `${nested}/signal_${f}.sub`;
      const text =
        `Filetype: Flipper SubGhz RAW File\nVersion: 1\nFrequency: 433920000\n# dir=${d} file=${f}\n` +
        "RAW_Data: 500 -500 1000 -1000 500 -500\n".repeat(100);
      const data = enc.encode(text);
      entries.push({ name: rel, type: "file", data });
      expectedFiles.set(`/ext/${rel}`, text);
      uncompressedTotal += data.length;
    }
  }
  assert.equal(entries.filter((e) => e.type === "dir").length, 10);
  assert.equal(entries.filter((e) => e.type === "file").length, 50);
  assert.ok(
    uncompressedTotal >= 190 * 1024,
    `expected ~200 KB uncompressed, got ${uncompressedTotal}`,
  );

  const archiveBytes = await createTgz(entries);
  assert.ok(
    archiveBytes.length < uncompressedTotal / 10,
    "fixture archive should be highly compressible",
  );

  // Modern firmware (protobuf 0.25): O(1) RPCs via tarExtract
  const { window, $, flipper } = await openFilesPage({
    seed: seedSampleSd,
    flipperOpts: { protoMajor: 0, protoMinor: 25 },
  });
  $("connect").click();
  await until(() => !$("explorer").hidden && $("file-list").children.length > 0, "connected");

  const startIdx1 = flipper.received.length;
  await runRestoreFlow(window, $, "big-backup.tgz", archiveBytes);
  await until(
    () => $("files-status").textContent.includes("Restored 50 files to /ext"),
    "first tarExtract restore complete",
  );

  const firstStats = summarizeRestoreRpcs(flipper.received.slice(startIdx1));
  assert.equal(firstStats.protobufVersionCalls, 1, "probes protobufVersion once on first restore");
  assert.equal(firstStats.writeCalls, 1, "uploads archive in 1 storageWriteRequest");
  assert.equal(firstStats.mkdirCalls, 0, "no mkdir needed when archive includes dir entries");
  assert.equal(firstStats.tarExtractCalls, 1, "extracts archive in 1 storageTarExtractRequest");
  assert.equal(firstStats.deleteCalls, 1, "deletes temp archive in 1 storageDeleteRequest");
  assert.ok(
    firstStats.total <= 4,
    `expected <= 4 restore RPCs on first restore, got ${firstStats.total}`,
  );
  assert.equal(
    firstStats.writePayloadBytes,
    archiveBytes.length,
    "transfers compressed .tgz bytes",
  );
  assert.equal(flipper.files.has("/ext/.flipware-ext-restore.tgz"), false, "temp .tgz removed");
  assert.deepEqual(flipper.extracted, [
    { tarPath: "/ext/.flipware-ext-restore.tgz", outPath: "/ext" },
  ]);
  for (const [fullPath, expectedText] of expectedFiles) {
    assert.equal(new TextDecoder().decode(flipper.files.get(fullPath)), expectedText);
  }

  // Second restore in same session reuses cached protobuf version (3 RPCs)
  const startIdx2 = flipper.received.length;
  await runRestoreFlow(window, $, "big-backup-2.tgz", archiveBytes);
  await until(
    () => !$("restore-btn").disabled && flipper.extracted.length === 2,
    "second tarExtract restore complete",
  );
  const secondStats = summarizeRestoreRpcs(flipper.received.slice(startIdx2));
  assert.equal(secondStats.protobufVersionCalls, 0, "protobufVersion cached across restores");
  assert.equal(
    secondStats.total,
    3,
    "subsequent restore uses 3 RPCs (write + tarExtract + delete)",
  );

  // Baseline comparison on older firmware (protobuf 0.22): sequential O(D + F) loop
  const legacy = await openFilesPage({
    seed: seedSampleSd,
    flipperOpts: { protoMajor: 0, protoMinor: 22 },
  });
  legacy.$("connect").click();
  await until(
    () => !legacy.$("explorer").hidden && legacy.$("file-list").children.length > 0,
    "legacy connected",
  );
  const legacyStart = legacy.flipper.received.length;
  await runRestoreFlow(legacy.window, legacy.$, "big-backup.tgz", archiveBytes);
  await until(
    () => legacy.$("files-status").textContent.includes("Restored 50 files to /ext"),
    "legacy sequential restore complete",
    20000,
  );
  const legacyStats = summarizeRestoreRpcs(legacy.flipper.received.slice(legacyStart));
  assert.equal(legacyStats.mkdirCalls, 10, "legacy restore sends 10 mkdir RPCs");
  assert.equal(legacyStats.writeCalls, 50, "legacy restore sends 50 writeFile RPCs");
  assert.equal(legacyStats.tarExtractCalls, 0, "legacy restore does not call tarExtract");
  assert.equal(
    legacyStats.writePayloadBytes,
    uncompressedTotal,
    "legacy restore transfers uncompressed bytes",
  );
});

test("restores uncompressed .tar archive to /ext via /ext/.flipware-ext-restore.tar and creates missing parent dirs", async () => {
  const tarBytes = tar([
    {
      name: "implicit/nested/note.txt",
      type: "file",
      data: new TextEncoder().encode("plain-tar-body"),
    },
  ]);
  const { window, $, flipper } = await openFilesPage({
    seed: seedSampleSd,
    flipperOpts: { protoMajor: 0, protoMinor: 25 },
  });
  $("connect").click();
  await until(() => !$("explorer").hidden && $("file-list").children.length > 0, "connected");

  const startIdx = flipper.received.length;
  await runRestoreFlow(window, $, "plain-backup.tar", tarBytes);
  await until(
    () => $("files-status").textContent.includes("Restored 1 file to /ext"),
    "uncompressed tar restore complete",
  );

  const slice = flipper.received.slice(startIdx);
  const mkdirPaths = slice
    .filter((m) => m.content === "storageMkdirRequest")
    .map((m) => m.storageMkdirRequest.path);
  assert.deepEqual(mkdirPaths, ["/ext/implicit", "/ext/implicit/nested"]);
  assert.deepEqual(flipper.extracted, [
    { tarPath: "/ext/.flipware-ext-restore.tar", outPath: "/ext" },
  ]);
  assert.equal(flipper.files.has("/ext/.flipware-ext-restore.tar"), false, "temp .tar removed");
  assert.equal(
    new TextDecoder().decode(flipper.files.get("/ext/implicit/nested/note.txt")),
    "plain-tar-body",
  );
});

test("falls back to sequential mkdir and writeFile on protobuf < 0.23, unimplemented protobufVersion, or ERROR_NOT_IMPLEMENTED", async () => {
  const archive = await createTgz([
    { name: "fallback_dir", type: "dir" },
    { name: "fallback_dir/a.txt", type: "file", data: new TextEncoder().encode("alpha") },
    { name: "fallback_dir/b.txt", type: "file", data: new TextEncoder().encode("beta") },
  ]);

  // 1. protobufVersion returns ERROR_NOT_IMPLEMENTED (protobufVersion: null)
  const noProto = await openFilesPage({
    seed: seedSampleSd,
    flipperOpts: { protobufVersion: null },
  });
  noProto.$("connect").click();
  await until(
    () => !noProto.$("explorer").hidden && noProto.$("file-list").children.length > 0,
    "noProto connected",
  );
  await runRestoreFlow(noProto.window, noProto.$, "fallback.tgz", archive);
  await until(
    () => noProto.$("files-status").textContent.includes("Restored 2 files to /ext"),
    "noProto fallback complete",
  );
  assert.equal(noProto.flipper.extracted.length, 0);
  assert.equal(
    new TextDecoder().decode(noProto.flipper.files.get("/ext/fallback_dir/a.txt")),
    "alpha",
  );
  assert.equal(
    new TextDecoder().decode(noProto.flipper.files.get("/ext/fallback_dir/b.txt")),
    "beta",
  );

  // 2. protobuf >= 0.23, but storageTarExtractRequest returns ERROR_NOT_IMPLEMENTED
  const notImpl = await openFilesPage({
    seed: seedSampleSd,
    flipperOpts: { protoMajor: 0, protoMinor: 25, tarExtractError: "ERROR_NOT_IMPLEMENTED" },
  });
  notImpl.$("connect").click();
  await until(
    () => !notImpl.$("explorer").hidden && notImpl.$("file-list").children.length > 0,
    "notImpl connected",
  );
  const startIdx = notImpl.flipper.received.length;
  await runRestoreFlow(notImpl.window, notImpl.$, "fallback.tgz", archive);
  await until(
    () => notImpl.$("files-status").textContent.includes("Restored 2 files to /ext"),
    "notImpl fallback complete",
  );

  const stats = summarizeRestoreRpcs(notImpl.flipper.received.slice(startIdx));
  assert.equal(stats.tarExtractCalls, 1, "attempted tarExtract once");
  assert.equal(stats.deleteCalls, 1, "cleaned up temp archive before sequential fallback");
  assert.equal(stats.writeCalls, 3, "1 temp archive write + 2 sequential file writes");
  assert.equal(
    notImpl.flipper.files.has("/ext/.flipware-ext-restore.tgz"),
    false,
    "temp archive deleted",
  );
  assert.equal(
    new TextDecoder().decode(notImpl.flipper.files.get("/ext/fallback_dir/a.txt")),
    "alpha",
  );
  assert.equal(
    new TextDecoder().decode(notImpl.flipper.files.get("/ext/fallback_dir/b.txt")),
    "beta",
  );
});

test("cleans up temp archive on tarExtract ERROR_STORAGE_INTERNAL and blocks unsafe paths before upload", async () => {
  const { window, $, flipper } = await openFilesPage({
    seed: seedSampleSd,
    flipperOpts: { protoMajor: 0, protoMinor: 25, tarExtractError: "ERROR_STORAGE_INTERNAL" },
  });
  $("connect").click();
  await until(() => !$("explorer").hidden && $("file-list").children.length > 0, "connected");

  // 1. Unsafe path (..) rejected before any upload RPCs
  const startUnsafe = flipper.received.length;
  const traversalArchive = await createTgz([
    { name: "../escape.txt", type: "file", data: new TextEncoder().encode("bad") },
  ]);
  $("restore-btn").click();
  Object.defineProperty($("restore-input"), "files", {
    value: [
      {
        name: "traversal.tgz",
        size: traversalArchive.length,
        arrayBuffer: async () => traversalArchive.buffer,
      },
    ],
    configurable: true,
  });
  $("restore-input").dispatchEvent(new window.Event("change"));
  await until(() => $("restore-error").textContent.includes("unsafe path"), "unsafe path rejected");
  assert.equal($("restore-start").disabled, true);
  assert.equal(flipper.received.length, startUnsafe, "no RPCs sent for unsafe path");

  // 2. Non-ASCII path rejected before any upload RPCs
  const nonAsciiArchive = await createTgz([
    { name: "caf\u00e9/file.txt", type: "file", data: new TextEncoder().encode("bad") },
  ]);
  Object.defineProperty($("restore-input"), "files", {
    value: [
      {
        name: "nonascii.tgz",
        size: nonAsciiArchive.length,
        arrayBuffer: async () => nonAsciiArchive.buffer,
      },
    ],
    configurable: true,
  });
  $("restore-input").dispatchEvent(new window.Event("change"));
  await until(
    () => $("restore-error").textContent.includes("non-ASCII"),
    "non-ASCII path rejected",
  );
  assert.equal($("restore-start").disabled, true);
  assert.equal(flipper.received.length, startUnsafe, "no RPCs sent for non-ASCII path");

  // 3. Extraction failure (ERROR_STORAGE_INTERNAL) cleans up temp archive and reports error
  const validArchive = await createTgz([
    { name: "ok", type: "dir" },
    { name: "ok/data.txt", type: "file", data: new TextEncoder().encode("hello") },
  ]);
  const startErr = flipper.received.length;
  await runRestoreFlow(window, $, "fail-extract.tgz", validArchive);
  await until(
    () => $("files-status").className.includes("bad") && !$("restore-btn").disabled,
    "extract failure reported",
  );

  const stats = summarizeRestoreRpcs(flipper.received.slice(startErr));
  assert.equal(stats.tarExtractCalls, 1);
  assert.equal(stats.deleteCalls, 1, "temp archive deleted in finally block on error");
  assert.equal(
    flipper.files.has("/ext/.flipware-ext-restore.tgz"),
    false,
    "temp archive must not remain on /ext",
  );
});

test("row actions expose Open for .fap on /ext, Inspect+Edit for .sub/.ir, and Inspect for .ask.raw/.psk.raw", async () => {
  const { $, flipper } = await openFilesPage({
    seed: (f) => {
      f.files.set("/ext/demo_app.fap", new Uint8Array([0x7f, 0x45, 0x4c, 0x46]));
      f.files.set(
        "/ext/garage_door.sub",
        new TextEncoder().encode("Filetype: Flipper SubGhz RAW File\nRAW_Data: 512 -504\n"),
      );
      f.files.set(
        "/ext/tv.ir",
        new TextEncoder().encode(
          "Filetype: IR signals file\nname: Power\ntype: raw\nfrequency: 38000\ndata: 9000 4500\n",
        ),
      );
      f.files.set("/ext/raw1.ask.raw", new TextEncoder().encode("500 -500 1000 -500"));
      f.files.set("/ext/raw2.psk.raw", new TextEncoder().encode("400 800 400 800"));
      f.files.set("/ext/readme.txt", new TextEncoder().encode("plain text"));
    },
  });
  $("connect").click();
  await until(
    () => !$("explorer").hidden && $("file-list").children.length === 6,
    "connected with seeded files",
  );

  const actionsFor = (name) => {
    const row = [...$("file-list").querySelectorAll("tr")].find((tr) =>
      tr.textContent.includes(name),
    );
    assert.ok(row, `row rendered for ${name}`);
    return [...row.querySelectorAll(".action-link")].map((b) => b.textContent);
  };

  assert.deepEqual(actionsFor("demo_app.fap"), ["Open", "Download", "Rename", "Delete"]);
  assert.deepEqual(actionsFor("garage_door.sub"), [
    "Inspect",
    "Open in Pulse Plotter",
    "Edit",
    "Download",
    "Rename",
    "Delete",
  ]);
  assert.deepEqual(actionsFor("tv.ir"), [
    "Inspect",
    "Open in Pulse Plotter",
    "Edit",
    "Download",
    "Rename",
    "Delete",
  ]);
  assert.deepEqual(actionsFor("raw1.ask.raw"), [
    "Inspect",
    "Open in Pulse Plotter",
    "Download",
    "Rename",
    "Delete",
  ]);
  assert.deepEqual(actionsFor("raw2.psk.raw"), [
    "Inspect",
    "Open in Pulse Plotter",
    "Download",
    "Rename",
    "Delete",
  ]);
  assert.deepEqual(actionsFor("readme.txt"), ["Edit", "Download", "Rename", "Delete"]);
  assert.equal(flipper.startedApps.length, 0);
});

test("clicking Open on a .fap file sends appStartRequest and opens the Live screen modal", async () => {
  const { window, $, flipper } = await openFilesPage({
    seed: (f) => {
      f.files.set("/ext/subghz_remote.fap", new Uint8Array([0x7f, 0x45, 0x4c, 0x46]));
    },
  });
  $("connect").click();
  await until(() => !$("explorer").hidden && $("file-list").children.length === 1, "connected");

  const openBtn = [...$("file-list").querySelectorAll(".action-link")].find(
    (b) => b.textContent === "Open",
  );
  assert.ok(openBtn, "Open button rendered for .fap");
  openBtn.click();

  await until(
    () =>
      flipper.startedApps.length === 1 && window.document.querySelector(".live-screen-modal[open]"),
    "app launched and live screen modal opened",
  );
  assert.deepEqual(flipper.startedApps[0], { name: "/ext/subghz_remote.fap", args: "" });
  assert.match($("files-status").textContent, /Launched subghz_remote\.fap/);
  assert.equal($("upload-btn").disabled, false, "UI is not stuck in busy state");
});

test("launching a .fap when another app is running shows ERROR_APP_SYSTEM_LOCKED message and clears busy state", async () => {
  const { window, $, flipper } = await openFilesPage({
    flipperOpts: { appStartError: "ERROR_APP_SYSTEM_LOCKED" },
    seed: (f) => {
      f.files.set("/ext/subghz_remote.fap", new Uint8Array([0x7f, 0x45, 0x4c, 0x46]));
    },
  });
  $("connect").click();
  await until(() => !$("explorer").hidden && $("file-list").children.length === 1, "connected");

  const openBtn = [...$("file-list").querySelectorAll(".action-link")].find(
    (b) => b.textContent === "Open",
  );
  openBtn.click();

  await until(
    () => $("files-status").className.includes("bad") && !$("upload-btn").disabled,
    "error shown and busy cleared",
  );
  assert.match($("files-status").textContent, /Another app is already running/i);
  assert.equal(
    window.document.querySelector(".live-screen-modal[open]"),
    null,
    "live screen modal does not open on error",
  );
  assert.equal(flipper.startedApps.length, 1);
});

test("Inspect and Edit on raw .sub and .ir files render waveform preview, syntax highlighting, and save exact UTF-8", async () => {
  const rawSub = [
    "# Flipper SubGhz RAW capture",
    "Filetype: Flipper SubGhz RAW File",
    "Version: 1",
    "Frequency: 433920000",
    "Preset: FuriHalSubGhzPresetOok650Async",
    "Protocol: RAW",
    "RAW_Data: 512 -504 1024 -512",
  ].join("\n");
  const rawIr = [
    "Filetype: IR signals file",
    "Version: 1",
    "name: Power",
    "type: raw",
    "frequency: 38000",
    "duty_cycle: 0.330000",
    "data: 9000 4500 560 560",
  ].join("\n");

  const { window, $, flipper } = await openFilesPage({
    seed: (f) => {
      f.files.set("/ext/garage_door.sub", new TextEncoder().encode(rawSub));
      f.files.set("/ext/tv.ir", new TextEncoder().encode(rawIr));
    },
  });
  $("connect").click();
  await until(() => !$("explorer").hidden && $("file-list").children.length === 2, "connected");

  // Click Inspect on garage_door.sub
  const subRow = [...$("file-list").querySelectorAll("tr")].find((tr) =>
    tr.textContent.includes("garage_door.sub"),
  );
  const inspectSubBtn = [...subRow.querySelectorAll(".action-link")].find(
    (b) => b.textContent === "Inspect",
  );
  inspectSubBtn.click();

  await until(() => $("editor-dialog").hasAttribute("open"), "sub editor opened");
  assert.equal($("editor-waveform-section").hidden, false, "waveform section shown for raw .sub");
  assert.equal($("waveform-meta").textContent, "RAW · 433.92 MHz · OOK 650 · 4 pulses");
  assert.equal(
    window.document.activeElement,
    $("waveform-canvas"),
    "Inspect focuses waveform canvas",
  );
  assert.equal(
    $("editor-code-wrap").dataset.highlighted,
    "true",
    "syntax highlighting enabled for .sub",
  );
  assert.match($("editor-highlight-code").innerHTML, /syn-key/);
  assert.match($("editor-highlight-code").innerHTML, /syn-number/);

  // Zoom in and reset controls work
  assert.equal($("waveform-zoom-out").disabled, true);
  assert.equal($("waveform-reset").disabled, true);
  $("waveform-zoom-in").click();
  assert.equal($("waveform-zoom-out").disabled, false);
  assert.equal($("waveform-reset").disabled, false);
  $("waveform-reset").click();
  assert.equal($("waveform-zoom-out").disabled, true);

  // Edit text and save exact UTF-8 bytes back to Flipper
  const updatedSub = rawSub + "\nRAW_Data: 256 -256";
  $("editor-textarea").value = updatedSub;
  $("editor-textarea").dispatchEvent(new window.Event("input"));
  assert.equal($("editor-dirty").hidden, false);
  assert.equal($("editor-code-wrap").dataset.highlightPending, "true");
  await until(
    () => $("waveform-meta").textContent === "RAW · 433.92 MHz · OOK 650 · 6 pulses",
    "waveform updates live after debounce",
  );
  assert.equal($("editor-code-wrap").dataset.highlightPending, undefined);

  $("editor-save").click();
  await until(
    () =>
      !$("editor-dialog").hasAttribute("open") &&
      $("files-status").textContent.includes("Saved garage_door.sub"),
    "saved updated .sub",
  );
  assert.equal(new TextDecoder().decode(flipper.files.get("/ext/garage_door.sub")), updatedSub);

  // Open tv.ir via Inspect
  const irRow = [...$("file-list").querySelectorAll("tr")].find((tr) =>
    tr.textContent.includes("tv.ir"),
  );
  const inspectIrBtn = [...irRow.querySelectorAll(".action-link")].find(
    (b) => b.textContent === "Inspect",
  );
  inspectIrBtn.click();
  await until(() => $("editor-dialog").hasAttribute("open"), "ir editor opened");
  assert.equal($("editor-waveform-section").hidden, false);
  assert.match($("waveform-meta").textContent, /Power · IR RAW · 38 kHz · 33% duty · 4 pulses/);
  assert.equal($("editor-code-wrap").dataset.highlighted, "true");
});

test("coalesces multi-chunk download and upload progress per animation frame and cancels pending frames on finish, error, and disconnect", async () => {
  const prevRaf = globalThis.requestAnimationFrame;
  const prevCaf = globalThis.cancelAnimationFrame;
  const frames = new Map();
  let nextHandle = 1;
  let rafRequests = 0;
  let rafCancels = 0;

  globalThis.requestAnimationFrame = (cb) => {
    rafRequests++;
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
    // 64 KB file -> 128 x 512-byte storageReadResponse chunks on download
    const payload = new Uint8Array(64 * 1024);
    for (let i = 0; i < payload.length; i++) payload[i] = i & 0xff;

    const { window, $, flipper, downloads, getPort } = await openFilesPage({
      seed: (f) => {
        f.files.set("/ext/large.bin", payload);
      },
    });

    // Instrument progress DOM writes
    let ariaWrites = 0;
    const progressBar = $("progress-bar");
    const origSetAttribute = progressBar.setAttribute.bind(progressBar);
    progressBar.setAttribute = (name, value) => {
      if (name === "aria-valuenow") ariaWrites++;
      return origSetAttribute(name, value);
    };

    $("connect").click();
    await until(() => !$("explorer").hidden && $("file-list").children.length > 0, "connected");

    // 1. Multi-chunk download: 128 raw 512-byte RPC chunks coalesce to <= 1 DOM flush per animation frame
    const row = [...$("file-list").querySelectorAll("tr")].find((tr) =>
      tr.textContent.includes("large.bin"),
    );
    const dlBtn = [...row.querySelectorAll(".action-link")].find(
      (b) => b.textContent === "Download",
    );

    // Pause mid-read after 64 chunks to flush exactly one animation frame during the transfer
    const origHandle = flipper._handle.bind(flipper);
    let flushedMidDownload = false;
    flipper._handle = (m) => {
      if (m.content === "storageReadRequest" && !flushedMidDownload) {
        flushedMidDownload = true;
        // Flush the scheduled initial frame once the read request arrives
        flushOneFrame();
      }
      return origHandle(m);
    };

    const cancelsBeforeDl = rafCancels;
    dlBtn.click();
    await until(
      () =>
        downloads.length === 1 && $("files-status").textContent.includes("Downloaded large.bin"),
      "large download finished",
    );

    assert.equal(downloads[0].blob.size, payload.length);
    assert.ok(
      ariaWrites <= 2,
      `expected <= 2 coalesced progress DOM writes for 128 chunks, got ${ariaWrites}`,
    );
    assert.ok(ariaWrites >= 1, "expected at least 1 flushed progress DOM write");
    assert.equal(frames.size, 0, "no pending animation frame after runBusy finishes");
    assert.ok(
      rafCancels > cancelsBeforeDl,
      "setProgress(null) should cancel pending animation frame",
    );
    assert.equal($("progress").hidden, true, "#progress hidden after download completes");
    assert.equal($("stage").textContent, "", "#stage cleared after download completes");

    // 2. Multi-chunk upload: 64 KB -> 8 x 8 KB writeFile batches coalesce per frame
    ariaWrites = 0;
    const cancelsBeforeUl = rafCancels;
    const uploadBytes = new Uint8Array(64 * 1024);
    uploadBytes.fill(0x5a);
    const fakeFile = {
      name: "upload.bin",
      size: uploadBytes.length,
      arrayBuffer: async () => uploadBytes.buffer,
    };
    Object.defineProperty($("upload-input"), "files", { value: [fakeFile], configurable: true });
    $("upload-input").dispatchEvent(new window.Event("change"));
    await until(
      () => $("files-status").textContent.includes("Uploaded 1 file"),
      "large upload finished",
    );

    assert.equal(flipper.files.get("/ext/upload.bin").length, uploadBytes.length);
    assert.equal(
      ariaWrites,
      0,
      "without frame tick before completion, all 8 write batches coalesce and cancel cleanly",
    );
    assert.equal(frames.size, 0, "no pending animation frame after upload finishes");
    assert.ok(rafCancels > cancelsBeforeUl, "pending upload frame cancelled on completion");
    assert.equal($("progress").hidden, true);

    // 3. RPC error mid-transfer cancels pending frame and keeps #progress hidden
    flipper._handle = (m) => {
      if (m.content === "storageReadRequest") {
        flipper._reply(m.commandId, undefined, { status: 6 }); // ERROR_STORAGE_INTERNAL
        return;
      }
      return origHandle(m);
    };
    const cancelsBeforeErr = rafCancels;
    const row2 = [...$("file-list").querySelectorAll("tr")].find((tr) =>
      tr.textContent.includes("large.bin"),
    );
    const dlBtn2 = [...row2.querySelectorAll(".action-link")].find(
      (b) => b.textContent === "Download",
    );
    dlBtn2.click();
    await until(() => $("files-status").classList.contains("bad"), "download error shown");
    assert.equal(frames.size, 0, "no pending animation frame after RPC error");
    assert.ok(rafCancels > cancelsBeforeErr, "pending frame cancelled on RPC error");
    assert.equal($("progress").hidden, true, "#progress remains hidden after RPC error");
    assert.equal($("stage").textContent, "");

    // 4. Unexpected disconnect mid-transfer cancels pending frame via clearSessionState
    let holdReadCommandId = null;
    flipper._handle = (m) => {
      if (m.content === "storageReadRequest") {
        holdReadCommandId = m.commandId;
        return; // hang until disconnect
      }
      return origHandle(m);
    };
    const cancelsBeforeDisc = rafCancels;
    const row3 = [...$("file-list").querySelectorAll("tr")].find((tr) =>
      tr.textContent.includes("large.bin"),
    );
    const dlBtn3 = [...row3.querySelectorAll(".action-link")].find(
      (b) => b.textContent === "Download",
    );
    dlBtn3.click();
    await until(
      () => holdReadCommandId !== null && frames.size === 1,
      "transfer active with pending frame",
    );

    getPort().disconnect();
    await until(() => $("explorer").hidden, "disconnected");
    assert.equal(frames.size, 0, "no pending animation frame after unexpected disconnect");
    assert.ok(rafCancels > cancelsBeforeDisc, "pending frame cancelled on disconnect");
    assert.equal($("progress").hidden, true, "#progress stays hidden after disconnect");
    assert.equal($("stage").textContent, "");
    assert.ok(rafRequests >= 4, "expected scheduler to use requestAnimationFrame across transfers");
  } finally {
    if (prevRaf !== undefined) globalThis.requestAnimationFrame = prevRaf;
    else delete globalThis.requestAnimationFrame;
    if (prevCaf !== undefined) globalThis.cancelAnimationFrame = prevCaf;
    else delete globalThis.cancelAnimationFrame;
  }
});

test("benchmark: /ext multi-item folder upload packs .tgz and uses tarExtract with O(1) RPCs and compressed payload", async () => {
  const enc = new TextEncoder();
  const buildFolderFiles = (prefix) => {
    const files = [];
    const expectedFiles = new Map();
    let uncompressedTotal = 0;
    for (let d = 0; d < 5; d++) {
      const nested = `${prefix}_${d}/sub_${d}`;
      for (let f = 0; f < 10; f++) {
        const rel = `${nested}/signal_${f}.sub`;
        const text =
          `Filetype: Flipper SubGhz RAW File\nVersion: 1\nFrequency: 433920000\n# dir=${d} file=${f}\n` +
          "RAW_Data: 500 -500 1000 -1000 500 -500\n".repeat(100);
        const bytes = enc.encode(text);
        files.push(makeFakeFile(`signal_${f}.sub`, text, rel));
        expectedFiles.set(`/ext/${rel}`, text);
        uncompressedTotal += bytes.length;
      }
    }
    return { files, expectedFiles, uncompressedTotal };
  };

  const batch1 = buildFolderFiles("pack");
  assert.equal(batch1.files.length, 50);
  assert.ok(
    batch1.uncompressedTotal >= 190 * 1024,
    `expected ~200 KB uncompressed, got ${batch1.uncompressedTotal}`,
  );

  // Modern firmware (protobuf 0.25): O(1) RPCs via tarExtract
  const { window, $, flipper } = await openFilesPage({
    seed: seedSampleSd,
    flipperOpts: { protoMajor: 0, protoMinor: 25 },
  });
  $("connect").click();
  await until(() => !$("explorer").hidden && $("file-list").children.length > 0, "connected");

  const startIdx1 = flipper.received.length;
  Object.defineProperty($("upload-folder-input"), "files", {
    value: batch1.files,
    configurable: true,
  });
  $("upload-folder-input").dispatchEvent(new window.Event("change"));
  await until(
    () =>
      $("files-status").textContent.includes("Uploaded 50 files to /ext") &&
      !$("upload-folder-btn").disabled,
    "first tarExtract upload complete",
  );

  const firstStats = summarizeRestoreRpcs(flipper.received.slice(startIdx1));
  assert.equal(firstStats.protobufVersionCalls, 1, "probes protobufVersion once on first upload");
  assert.equal(firstStats.writeCalls, 1, "uploads archive in 1 storageWriteRequest");
  assert.equal(firstStats.mkdirCalls, 0, "no mkdir needed when archive includes dir entries");
  assert.equal(firstStats.tarExtractCalls, 1, "extracts archive in 1 storageTarExtractRequest");
  assert.equal(firstStats.deleteCalls, 1, "deletes temp archive in 1 storageDeleteRequest");
  assert.ok(
    firstStats.total <= 4,
    `expected <= 4 upload RPCs on first upload, got ${firstStats.total}`,
  );
  assert.ok(
    firstStats.writePayloadBytes < batch1.uncompressedTotal / 10,
    `expected compressed payload < 10% of uncompressed (${firstStats.writePayloadBytes} vs ${batch1.uncompressedTotal})`,
  );
  assert.equal(
    flipper.files.has("/ext/.flipware-ext-upload.tgz"),
    false,
    "temp upload .tgz removed",
  );
  assert.deepEqual(flipper.extracted, [
    { tarPath: "/ext/.flipware-ext-upload.tgz", outPath: "/ext" },
  ]);
  for (const [fullPath, expectedText] of batch1.expectedFiles) {
    assert.equal(new TextDecoder().decode(flipper.files.get(fullPath)), expectedText);
  }

  // Second upload in same session reuses cached protobuf version (3 RPCs)
  const batch2 = buildFolderFiles("pack2");
  const startIdx2 = flipper.received.length;
  Object.defineProperty($("upload-folder-input"), "files", {
    value: batch2.files,
    configurable: true,
  });
  $("upload-folder-input").dispatchEvent(new window.Event("change"));
  await until(
    () => !$("upload-folder-btn").disabled && flipper.extracted.length === 2,
    "second tarExtract upload complete",
  );

  const secondStats = summarizeRestoreRpcs(flipper.received.slice(startIdx2));
  assert.equal(secondStats.protobufVersionCalls, 0, "protobufVersion cached across uploads");
  assert.equal(secondStats.writeCalls, 1);
  assert.equal(secondStats.mkdirCalls, 0);
  assert.equal(secondStats.tarExtractCalls, 1);
  assert.equal(secondStats.deleteCalls, 1);
  assert.equal(secondStats.total, 3, "subsequent upload uses 3 RPCs (write + tarExtract + delete)");

  // Baseline comparison on older firmware (protobuf 0.22): sequential O(D + F) loop
  const legacy = await openFilesPage({
    seed: seedSampleSd,
    flipperOpts: { protoMajor: 0, protoMinor: 22 },
  });
  legacy.$("connect").click();
  await until(
    () => !legacy.$("explorer").hidden && legacy.$("file-list").children.length > 0,
    "legacy connected",
  );
  const legacyStart = legacy.flipper.received.length;
  Object.defineProperty(legacy.$("upload-folder-input"), "files", {
    value: batch1.files,
    configurable: true,
  });
  legacy.$("upload-folder-input").dispatchEvent(new legacy.window.Event("change"));
  await until(
    () => legacy.$("files-status").textContent.includes("Uploaded 50 files to /ext"),
    "legacy sequential upload complete",
    20000,
  );

  const legacyStats = summarizeRestoreRpcs(legacy.flipper.received.slice(legacyStart));
  assert.equal(legacyStats.mkdirCalls, 10, "legacy upload sends 10 mkdir RPCs");
  assert.equal(legacyStats.writeCalls, 50, "legacy upload sends 50 writeFile RPCs");
  assert.equal(legacyStats.tarExtractCalls, 0, "legacy upload does not call tarExtract");
  assert.equal(
    legacyStats.writePayloadBytes,
    batch1.uncompressedTotal,
    "legacy upload transfers uncompressed bytes",
  );
});

test("packed /ext upload archive emits explicit top-down dir entries before files (including empty dirs) with zero mkdir RPCs", async () => {
  let capturedArchive = null;
  const { window, $, flipper } = await openFilesPage({
    seed: seedSampleSd,
    flipperOpts: {
      protoMajor: 0,
      protoMinor: 25,
      onTarExtract({ tarPath, outPath, flipper: f }) {
        capturedArchive = Uint8Array.from(f.files.get(tarPath));
        // Emulate strict firmware behavior: fail if a file's parent dir was not already created by a prior dir entry
        return;
      },
    },
  });
  $("connect").click();
  await until(() => !$("explorer").hidden && $("file-list").children.length > 0, "connected");

  // Navigate into /ext/subghz to verify non-root /ext extraction target
  const subghzBtn = [...window.document.querySelectorAll(".entry-link")].find(
    (b) => b.textContent === "subghz/",
  );
  subghzBtn.click();
  await until(
    () => $("dropzone").textContent.includes("/ext/subghz") && !$("upload-btn").disabled,
    "navigated to /ext/subghz",
  );

  const droppedTree = makeDirEntry("signals", [
    makeFileEntry("top.sub", "top-body"),
    makeDirEntry("nested", [makeDirEntry("deep", [makeFileEntry("leaf.sub", "leaf-body")])]),
    makeDirEntry("empty_folder", []),
  ]);

  const startIdx = flipper.received.length;
  const dropEvent = new window.Event("drop", { bubbles: true, cancelable: true });
  Object.defineProperty(dropEvent, "dataTransfer", {
    value: {
      items: [{ webkitGetAsEntry: () => droppedTree }],
      files: [],
    },
  });
  $("dropzone").dispatchEvent(dropEvent);
  await until(
    () => $("files-status").textContent.includes("Uploaded 2 files to /ext/subghz"),
    "dropped folder uploaded",
  );

  const stats = summarizeRestoreRpcs(flipper.received.slice(startIdx));
  assert.equal(stats.mkdirCalls, 0, "zero storageMkdirRequest calls");
  assert.equal(stats.tarExtractCalls, 1);
  assert.deepEqual(flipper.extracted, [
    { tarPath: "/ext/.flipware-ext-upload.tgz", outPath: "/ext/subghz" },
  ]);
  assert.equal(flipper.files.has("/ext/.flipware-ext-upload.tgz"), false, "temp archive deleted");
  assert.ok(capturedArchive, "archive bytes captured before cleanup");

  const entries = untar(await gunzip(capturedArchive));
  const dirEntries = entries.filter((e) => e.type === "dir").map((e) => e.name);
  const fileEntries = entries.filter((e) => e.type === "file").map((e) => e.name);
  const firstFileIdx = entries.findIndex((e) => e.type === "file");
  const lastDirIdx = entries.map((e) => e.type).lastIndexOf("dir");
  assert.ok(lastDirIdx < firstFileIdx, "all dir entries must appear before any file entry");
  assert.deepEqual(dirEntries, [
    "signals",
    "signals/empty_folder",
    "signals/nested",
    "signals/nested/deep",
  ]);
  assert.deepEqual(fileEntries, ["signals/top.sub", "signals/nested/deep/leaf.sub"]);
});

test("keeps 1-3 item /ext uploads and all /int uploads on sequential path with zero tarExtract RPCs", async () => {
  const { window, $, flipper } = await openFilesPage({
    seed: seedSampleSd,
    flipperOpts: { protoMajor: 0, protoMinor: 25 },
  });
  $("connect").click();
  await until(() => !$("explorer").hidden && $("file-list").children.length > 0, "connected");

  // 1. Single-file upload to /ext stays 1 RPC (no protobufVersion or tarExtract)
  const startSingle = flipper.received.length;
  Object.defineProperty($("upload-input"), "files", {
    value: [makeFakeFile("one.txt", "1")],
    configurable: true,
  });
  $("upload-input").dispatchEvent(new window.Event("change"));
  await until(
    () =>
      $("files-status").textContent.includes("Uploaded 1 file to /ext") &&
      !$("upload-btn").disabled,
    "single file upload",
  );
  const singleStats = summarizeRestoreRpcs(flipper.received.slice(startSingle));
  assert.equal(singleStats.writeCalls, 1);
  assert.equal(singleStats.protobufVersionCalls, 0);
  assert.equal(singleStats.tarExtractCalls, 0);
  assert.equal(singleStats.deleteCalls, 0);

  // 2. Three-file upload to /ext stays sequential
  const startThree = flipper.received.length;
  Object.defineProperty($("upload-input"), "files", {
    value: [makeFakeFile("a.txt", "a"), makeFakeFile("b.txt", "b"), makeFakeFile("c.txt", "c")],
    configurable: true,
  });
  $("upload-input").dispatchEvent(new window.Event("change"));
  await until(
    () =>
      $("files-status").textContent.includes("Uploaded 3 files to /ext") &&
      !$("upload-btn").disabled,
    "3-file upload",
  );
  const threeStats = summarizeRestoreRpcs(flipper.received.slice(startThree));
  assert.equal(threeStats.writeCalls, 3);
  assert.equal(threeStats.protobufVersionCalls, 0);
  assert.equal(threeStats.tarExtractCalls, 0);

  // 3. Multi-item upload (4 files) to /int prompts confirmation and stays sequential
  await until(() => !$("root-int").disabled, "ready to switch root");
  $("root-int").click();
  await until(
    () =>
      $("root-int").getAttribute("aria-pressed") === "true" &&
      !$("upload-btn").disabled &&
      $("dropzone").textContent.endsWith("to /int"),
    "switched to /int",
  );
  const startInt = flipper.received.length;
  Object.defineProperty($("upload-input"), "files", {
    value: [
      makeFakeFile("i1.txt", "1"),
      makeFakeFile("i2.txt", "2"),
      makeFakeFile("i3.txt", "3"),
      makeFakeFile("i4.txt", "4"),
    ],
    configurable: true,
  });
  $("upload-input").dispatchEvent(new window.Event("change"));
  await until(() => $("confirm-dialog").hasAttribute("open"), "/int confirm dialog");
  $("confirm-ok").click();
  await until(
    () => $("files-status").textContent.includes("Uploaded 4 files to /int"),
    "/int upload complete",
  );
  const intStats = summarizeRestoreRpcs(flipper.received.slice(startInt));
  assert.equal(intStats.writeCalls, 4);
  assert.equal(intStats.tarExtractCalls, 0);
  assert.equal(intStats.protobufVersionCalls, 0);
  assert.equal(new TextDecoder().decode(flipper.files.get("/int/i4.txt")), "4");
});

test("upload falls back on unimplemented protobufVersion, tarExtract ERROR_NOT_IMPLEMENTED, or low freeSpace and cleans up on ERROR_STORAGE_INTERNAL", async () => {
  const fourFiles = [
    makeFakeFile("f1.txt", "one", "fb/f1.txt"),
    makeFakeFile("f2.txt", "two", "fb/f2.txt"),
    makeFakeFile("f3.txt", "three", "fb/f3.txt"),
    makeFakeFile("f4.txt", "four", "fb/f4.txt"),
  ];

  // 1. protobufVersion returns ERROR_NOT_IMPLEMENTED (protobufVersion: null)
  const noProto = await openFilesPage({
    seed: seedSampleSd,
    flipperOpts: { protobufVersion: null },
  });
  noProto.$("connect").click();
  await until(
    () => !noProto.$("explorer").hidden && noProto.$("file-list").children.length > 0,
    "noProto connected",
  );
  Object.defineProperty(noProto.$("upload-folder-input"), "files", {
    value: fourFiles,
    configurable: true,
  });
  noProto.$("upload-folder-input").dispatchEvent(new noProto.window.Event("change"));
  await until(
    () => noProto.$("files-status").textContent.includes("Uploaded 4 files to /ext"),
    "noProto fallback complete",
  );
  assert.equal(noProto.flipper.extracted.length, 0);
  assert.equal(noProto.flipper.files.has("/ext/.flipware-ext-upload.tgz"), false);
  assert.equal(new TextDecoder().decode(noProto.flipper.files.get("/ext/fb/f4.txt")), "four");

  // 2. protobuf >= 0.23, but storageTarExtractRequest returns ERROR_NOT_IMPLEMENTED
  const notImpl = await openFilesPage({
    seed: seedSampleSd,
    flipperOpts: { protoMajor: 0, protoMinor: 25, tarExtractError: "ERROR_NOT_IMPLEMENTED" },
  });
  notImpl.$("connect").click();
  await until(
    () => !notImpl.$("explorer").hidden && notImpl.$("file-list").children.length > 0,
    "notImpl connected",
  );
  const startNotImpl = notImpl.flipper.received.length;
  Object.defineProperty(notImpl.$("upload-folder-input"), "files", {
    value: fourFiles,
    configurable: true,
  });
  notImpl.$("upload-folder-input").dispatchEvent(new notImpl.window.Event("change"));
  await until(
    () => notImpl.$("files-status").textContent.includes("Uploaded 4 files to /ext"),
    "notImpl fallback complete",
  );

  const notImplStats = summarizeRestoreRpcs(notImpl.flipper.received.slice(startNotImpl));
  assert.equal(notImplStats.tarExtractCalls, 1, "attempted tarExtract once");
  assert.equal(notImplStats.deleteCalls, 1, "cleaned up temp archive before sequential fallback");
  assert.equal(notImplStats.writeCalls, 5, "1 temp archive write + 4 sequential file writes");
  assert.equal(
    notImpl.flipper.files.has("/ext/.flipware-ext-upload.tgz"),
    false,
    "temp archive deleted",
  );
  assert.equal(new TextDecoder().decode(notImpl.flipper.files.get("/ext/fb/f1.txt")), "one");
  assert.equal(new TextDecoder().decode(notImpl.flipper.files.get("/ext/fb/f4.txt")), "four");

  // 3. tarExtract fails with ERROR_STORAGE_INTERNAL: cleans up temp archive and shows error status
  const storageErr = await openFilesPage({
    seed: seedSampleSd,
    flipperOpts: { protoMajor: 0, protoMinor: 25, tarExtractError: "ERROR_STORAGE_INTERNAL" },
  });
  storageErr.$("connect").click();
  await until(
    () => !storageErr.$("explorer").hidden && storageErr.$("file-list").children.length > 0,
    "storageErr connected",
  );
  const startErr = storageErr.flipper.received.length;
  Object.defineProperty(storageErr.$("upload-folder-input"), "files", {
    value: fourFiles,
    configurable: true,
  });
  storageErr.$("upload-folder-input").dispatchEvent(new storageErr.window.Event("change"));
  await until(
    () =>
      storageErr.$("files-status").className.includes("bad") &&
      !storageErr.$("upload-folder-btn").disabled,
    "storage error reported",
  );
  const errStats = summarizeRestoreRpcs(storageErr.flipper.received.slice(startErr));
  assert.equal(errStats.tarExtractCalls, 1);
  assert.equal(errStats.deleteCalls, 1, "temp archive deleted in finally block on error");
  assert.equal(
    storageErr.flipper.files.has("/ext/.flipware-ext-upload.tgz"),
    false,
    "temp archive must not remain on /ext",
  );

  // 4. Low SD freeSpace (< archive + uncompressed bytes) falls back to sequential without tarExtract
  const lowSpace = await openFilesPage({
    seed: seedSampleSd,
    flipperOpts: { protoMajor: 0, protoMinor: 25, freeSpace: 50 },
  });
  lowSpace.$("connect").click();
  await until(
    () => !lowSpace.$("explorer").hidden && lowSpace.$("file-list").children.length > 0,
    "lowSpace connected",
  );
  const startLow = lowSpace.flipper.received.length;
  Object.defineProperty(lowSpace.$("upload-folder-input"), "files", {
    value: fourFiles,
    configurable: true,
  });
  lowSpace.$("upload-folder-input").dispatchEvent(new lowSpace.window.Event("change"));
  await until(
    () => lowSpace.$("files-status").textContent.includes("Uploaded 4 files to /ext"),
    "lowSpace fallback complete",
  );
  const lowStats = summarizeRestoreRpcs(lowSpace.flipper.received.slice(startLow));
  assert.equal(lowStats.tarExtractCalls, 0, "low freeSpace skips tarExtract");
  assert.equal(lowStats.deleteCalls, 0, "no temp archive written when freeSpace is too low");
  assert.equal(lowStats.writeCalls, 4, "4 sequential writes");
  assert.equal(new TextDecoder().decode(lowSpace.flipper.files.get("/ext/fb/f4.txt")), "four");
});

test("Open in Pulse Plotter hands off device signal from file row and #editor-dialog via sessionStorage", async () => {
  const rawSub = [
    "Filetype: Flipper SubGhz RAW File",
    "Version: 1",
    "Frequency: 433920000",
    "Preset: FuriHalSubGhzPresetOok650Async",
    "Protocol: RAW",
    "RAW_Data: 350 -1050 1050 -350",
  ].join("\n");

  const page = await openFilesPage({
    seed: (flipper) => {
      flipper.dirs.add("/ext/subghz");
      flipper.files.set("/ext/subghz/gate.sub", new TextEncoder().encode(rawSub));
    },
  });

  const navigated = [];
  page.window.__navigateToPlotter = (url) => navigated.push(url);

  page.$("connect").click();
  await until(
    () => !page.$("explorer").hidden && page.$("file-list").children.length > 0,
    "connected",
  );

  // Navigate into /ext/subghz
  const folderBtn = [...page.$("file-list").querySelectorAll("button.entry-link")].find((b) =>
    b.textContent.includes("subghz"),
  );
  assert.ok(folderBtn, "subghz folder button exists");
  folderBtn.click();
  await until(
    () =>
      [...page.$("file-list").querySelectorAll("button.action-link")].some(
        (b) => b.textContent === "Open in Pulse Plotter",
      ),
    "gate.sub listed with Open in Pulse Plotter action",
  );

  // 1. Click row action "Open in Pulse Plotter"
  const rowPlotterBtn = [...page.$("file-list").querySelectorAll("button.action-link")].find(
    (b) => b.textContent === "Open in Pulse Plotter",
  );
  rowPlotterBtn.click();
  await until(() => navigated.length === 1, "navigated to /pulse-plotter/ from row");
  assert.equal(navigated[0], "/pulse-plotter/");
  const rowPayload = JSON.parse(page.window.sessionStorage.getItem(PLOTTER_HANDOFF_KEY));
  assert.equal(rowPayload.filename, "gate.sub");
  assert.equal(rowPayload.path, "/ext/subghz/gate.sub");
  assert.equal(rowPayload.text, rawSub);
  assert.equal(rowPayload.source, "files");
  page.window.sessionStorage.removeItem(PLOTTER_HANDOFF_KEY);

  // 2. Open #editor-dialog via Inspect and click #waveform-open-plotter
  const inspectBtn = [...page.$("file-list").querySelectorAll("button.action-link")].find(
    (b) => b.textContent === "Inspect",
  );
  inspectBtn.click();
  await until(
    () => page.$("editor-dialog").open && !page.$("waveform-open-plotter").hidden,
    "editor opened with waveform",
  );
  page.$("waveform-open-plotter").click();
  assert.equal(navigated.length, 2);
  assert.equal(navigated[1], "/pulse-plotter/");
  const editorPayload = JSON.parse(page.window.sessionStorage.getItem(PLOTTER_HANDOFF_KEY));
  assert.equal(editorPayload.filename, "gate.sub");
  assert.equal(editorPayload.path, "/ext/subghz/gate.sub");
  assert.equal(editorPayload.text, rawSub);
});

test("debounces editor highlight, gutter, byte-count, and waveform updates while preserving zoom and cancelling timers on save/close", async () => {
  const rawSub = [
    "Filetype: Flipper SubGhz RAW File",
    "Version: 1",
    "Frequency: 433920000",
    "Preset: FuriHalSubGhzPresetOok650Async",
    "Protocol: RAW",
    "RAW_Data: 512 -504 1024 -512",
  ].join("\n");

  const { window, $, flipper } = await openFilesPage({
    seed: (f) => {
      f.files.set("/ext/garage_door.sub", new TextEncoder().encode(rawSub));
    },
  });
  $("connect").click();
  await until(() => !$("explorer").hidden && $("file-list").children.length === 1, "connected");

  const openInspect = async () => {
    const subRow = [...$("file-list").querySelectorAll("tr")].find((tr) =>
      tr.textContent.includes("garage_door.sub"),
    );
    const inspectBtn = [...subRow.querySelectorAll(".action-link")].find(
      (b) => b.textContent === "Inspect",
    );
    inspectBtn.click();
    await until(() => $("editor-dialog").hasAttribute("open"), "sub editor opened");
  };

  await openInspect();
  assert.equal($("editor-code-wrap").dataset.highlighted, "true");
  assert.equal($("editor-code-wrap").dataset.highlightPending, undefined);

  // Zoom in before editing
  $("waveform-zoom-in").click();
  assert.equal($("waveform-zoom-out").disabled, false);
  assert.equal($("waveform-reset").disabled, false);

  // Spy on highlight innerHTML and gutter textContent mutations
  const codeEl = $("editor-highlight-code");
  const gutterEl = $("editor-gutter");
  const innerHtmlDesc = Object.getOwnPropertyDescriptor(window.Element.prototype, "innerHTML");
  const textContentDesc = Object.getOwnPropertyDescriptor(window.Node.prototype, "textContent");
  let highlightRenders = 0;
  let gutterUpdates = 0;

  Object.defineProperty(codeEl, "innerHTML", {
    configurable: true,
    get() {
      return innerHtmlDesc.get.call(this);
    },
    set(v) {
      highlightRenders++;
      return innerHtmlDesc.set.call(this, v);
    },
  });
  Object.defineProperty(gutterEl, "textContent", {
    configurable: true,
    get() {
      return textContentDesc.get.call(this);
    },
    set(v) {
      gutterUpdates++;
      return textContentDesc.set.call(this, v);
    },
  });

  // Burst of 5 same-line input events -> synchronous dirty + pending flag, single coalesced recomputation
  const initialMeta = $("editor-meta").textContent;
  for (let i = 1; i <= 5; i++) {
    $("editor-textarea").value = rawSub + ` ${100 * i} -${100 * i}`;
    $("editor-textarea").dispatchEvent(new window.Event("input"));
  }
  assert.equal($("editor-dirty").hidden, false, "dirty badge updates synchronously");
  assert.equal(
    $("editor-code-wrap").dataset.highlightPending,
    "true",
    "highlight pending during debounce",
  );
  assert.equal($("editor-meta").textContent, initialMeta, "byte count deferred until debounce");
  assert.equal(highlightRenders, 0, "no synchronous highlight rebuild on burst");
  assert.equal(gutterUpdates, 0, "no synchronous gutter rebuild on burst");

  await until(
    () => $("editor-code-wrap").dataset.highlightPending === undefined,
    "debounced flush completed",
  );
  assert.equal(highlightRenders, 1, "burst coalesced into a single highlight render");
  assert.equal(gutterUpdates, 0, "gutter rebuild skipped when line count is unchanged");
  assert.equal($("waveform-meta").textContent, "RAW · 433.92 MHz · OOK 650 · 6 pulses");
  assert.equal($("waveform-zoom-out").disabled, false, "waveform zoom preserved across live edit");
  assert.equal($("waveform-reset").disabled, false, "waveform reset stays enabled when zoomed");

  // Adding a line updates the gutter once
  const multiLineSub = rawSub + "\nRAW_Data: 256 -256";
  $("editor-textarea").value = multiLineSub;
  $("editor-textarea").dispatchEvent(new window.Event("input"));
  await until(
    () => $("editor-code-wrap").dataset.highlightPending === undefined,
    "multiline debounced flush",
  );
  assert.equal(highlightRenders, 2);
  assert.equal(gutterUpdates, 1, "gutter rebuilt when line count changed");
  assert.equal(gutterEl.textContent, "1\n2\n3\n4\n5\n6\n7");

  // Switching from valid RAW capture to empty pulse text hides stage and shows empty message even with preserveView
  const noPulseSub = [
    "Filetype: Flipper SubGhz RAW File",
    "Version: 1",
    "Frequency: 433920000",
    "Preset: FuriHalSubGhzPresetOok650Async",
    "Protocol: RAW",
  ].join("\n");
  $("editor-textarea").value = noPulseSub;
  $("editor-textarea").dispatchEvent(new window.Event("input"));
  await until(
    () => $("waveform-stage").hidden === true && $("waveform-empty").hidden === false,
    "empty waveform shown",
  );

  // Saving during a pending debounce writes latest text and cancels pending timer
  const savedSub = rawSub + "\nRAW_Data: 300 -300";
  const rendersBeforeSave = highlightRenders;
  $("editor-textarea").value = savedSub;
  $("editor-textarea").dispatchEvent(new window.Event("input"));
  assert.equal($("editor-code-wrap").dataset.highlightPending, "true");
  $("editor-save").click();
  await until(
    () =>
      !$("editor-dialog").hasAttribute("open") &&
      $("files-status").textContent.includes("Saved garage_door.sub"),
    "saved during debounce",
  );
  assert.equal(new TextDecoder().decode(flipper.files.get("/ext/garage_door.sub")), savedSub);
  assert.equal($("editor-code-wrap").dataset.highlightPending, undefined);
  await new Promise((r) => setTimeout(r, 220));
  assert.equal(highlightRenders, rendersBeforeSave, "pending debounce timer cancelled on save");

  // Re-opening resets waveform zoom to default, and closing cancels pending debounce timer
  await openInspect();
  assert.equal($("waveform-zoom-out").disabled, true, "openEditor resets waveform zoom to default");
  const rendersBeforeClose = highlightRenders;
  $("editor-textarea").value = savedSub + " 128 -128";
  $("editor-textarea").dispatchEvent(new window.Event("input"));
  assert.equal($("editor-code-wrap").dataset.highlightPending, "true");
  $("editor-close").click();
  assert.equal($("confirm-dialog").hasAttribute("open"), true);
  $("confirm-ok").click();
  await until(() => !$("editor-dialog").hasAttribute("open"), "closed after discard");
  assert.equal($("editor-code-wrap").dataset.highlightPending, undefined);
  await new Promise((r) => setTimeout(r, 220));
  assert.equal(highlightRenders, rendersBeforeClose, "pending debounce timer cancelled on close");
});

test("saveEditor flushes pending highlight, byte-count, and waveform updates when save aborts within debounce window", async () => {
  const rawSub = [
    "Filetype: Flipper SubGhz RAW File",
    "Version: 1",
    "Frequency: 433920000",
    "Preset: FuriHalSubGhzPresetOok650Async",
    "Protocol: RAW",
    "RAW_Data: 512 -504 1024 -512",
  ].join("\n");

  const { window, $, flipper } = await openFilesPage({
    seed: (f) => {
      f.files.set("/ext/abort_test.sub", new TextEncoder().encode(rawSub));
      f.files.set("/int/abort_int.sub", new TextEncoder().encode(rawSub));
    },
  });
  $("connect").click();
  await until(() => !$("explorer").hidden && $("file-list").children.length === 1, "connected");

  const openEditRow = async (name) => {
    const row = [...$("file-list").querySelectorAll("tr")].find((tr) =>
      tr.textContent.includes(name),
    );
    const editBtn = [...row.querySelectorAll(".action-link")].find((b) => b.textContent === "Edit");
    editBtn.click();
    await until(() => $("editor-dialog").hasAttribute("open"), `${name} editor opened`);
  };

  // 1. Over-512 KB early exit within debounce window flushes pending highlight and byte count
  await openEditRow("abort_test.sub");
  const initialMeta = $("editor-meta").textContent;
  const oversizedText = rawSub + "\n# " + "A".repeat(512 * 1024);
  $("editor-textarea").value = oversizedText;
  $("editor-textarea").dispatchEvent(new window.Event("input"));
  assert.equal($("editor-code-wrap").dataset.highlightPending, "true");
  assert.equal($("editor-meta").textContent, initialMeta);
  $("editor-save").click();
  await until(() => $("editor-error").textContent.includes("512 KB"), "oversized error shown");
  assert.equal($("editor-dialog").hasAttribute("open"), true, "editor remains open on size error");
  assert.equal(
    $("editor-code-wrap").dataset.highlightPending,
    undefined,
    "highlightPending cleared on size error",
  );
  assert.notEqual($("editor-meta").textContent, initialMeta, "byte count flushed on size error");
  assert.ok(
    $("editor-highlight-code").textContent.includes("AAAA"),
    "highlight HTML refreshed on size error",
  );

  // 2. writeFile failure within debounce window flushes pending highlight, byte count, and waveform
  const origHandle = flipper._handle.bind(flipper);
  flipper._handle = (m) => {
    if (m.content === "storageWriteRequest") {
      flipper._reply(m.commandId, undefined, { status: 6 }); // ERROR_STORAGE_INTERNAL
      return;
    }
    return origHandle(m);
  };
  const writeFailText = rawSub + " 222 -222";
  $("editor-textarea").value = writeFailText;
  $("editor-textarea").dispatchEvent(new window.Event("input"));
  assert.equal($("editor-code-wrap").dataset.highlightPending, "true");
  $("editor-save").click();
  await until(
    () =>
      $("editor-error").classList.contains("bad") &&
      !$("editor-error").textContent.includes("512 KB"),
    "write error shown",
  );
  assert.equal(
    $("editor-dialog").hasAttribute("open"),
    true,
    "editor remains open on write failure",
  );
  assert.equal(
    $("editor-code-wrap").dataset.highlightPending,
    undefined,
    "highlightPending cleared on write failure",
  );
  assert.equal(
    $("editor-meta").textContent,
    `${new TextEncoder().encode(writeFailText).length} B · UTF-8`,
    "byte count flushed on write failure",
  );
  assert.ok(
    $("editor-highlight-code").textContent.includes("222 -222"),
    "highlight HTML refreshed on write failure",
  );
  assert.equal(
    $("waveform-meta").textContent,
    "RAW · 433.92 MHz · OOK 650 · 6 pulses",
    "waveform flushed on write failure",
  );

  // Restore normal write handling and close /ext editor
  flipper._handle = origHandle;
  $("editor-close").click();
  assert.equal($("confirm-dialog").hasAttribute("open"), true);
  $("confirm-ok").click();
  await until(() => !$("editor-dialog").hasAttribute("open"), "closed /ext editor");

  // 3. /int save confirmation cancelled within debounce window flushes pending highlight, byte count, and waveform
  $("root-int").click();
  await until(
    () =>
      $("root-int").getAttribute("aria-pressed") === "true" &&
      $("file-list").textContent.includes("abort_int.sub"),
    "switched to /int",
  );
  await openEditRow("abort_int.sub");
  const intInitialMeta = $("editor-meta").textContent;
  const intEditedText = rawSub + " 333 -333";
  $("editor-textarea").value = intEditedText;
  $("editor-textarea").dispatchEvent(new window.Event("input"));
  assert.equal($("editor-code-wrap").dataset.highlightPending, "true");
  assert.equal($("editor-meta").textContent, intInitialMeta);
  $("editor-save").click();
  await until(() => $("confirm-dialog").hasAttribute("open"), "/int confirm dialog opened");
  $("confirm-cancel").click();
  await until(() => !$("confirm-dialog").hasAttribute("open"), "/int confirm dialog cancelled");
  assert.equal(
    $("editor-dialog").hasAttribute("open"),
    true,
    "editor remains open after cancelling /int confirm",
  );
  assert.equal(
    $("editor-code-wrap").dataset.highlightPending,
    undefined,
    "highlightPending cleared on /int cancel",
  );
  assert.equal(
    $("editor-meta").textContent,
    `${new TextEncoder().encode(intEditedText).length} B · UTF-8`,
    "byte count flushed on /int cancel",
  );
  assert.ok(
    $("editor-highlight-code").textContent.includes("333 -333"),
    "highlight HTML refreshed on /int cancel",
  );
  assert.equal(
    $("waveform-meta").textContent,
    "RAW · 433.92 MHz · OOK 650 · 6 pulses",
    "waveform flushed on /int cancel",
  );
});

test("waveform preview exposes WCAG 2.2 pan buttons, keyboard pulse stepping, Escape dismissal, ARIA, and polite status", async () => {
  const askRaw = "500 -500 1000 -500 250 -750 600 -400 800 -200 300 -700";
  const { window, $ } = await openFilesPage({
    seed: (f) => {
      f.files.set("/ext/capture.ask.raw", new TextEncoder().encode(askRaw));
    },
  });

  $("connect").click();
  await until(() => !$("explorer").hidden && $("file-list").children.length === 1, "connected");

  // Open inspect-only .ask.raw file
  const row = [...$("file-list").querySelectorAll("tr")].find((tr) =>
    tr.textContent.includes("capture.ask.raw"),
  );
  const inspectBtn = [...row.querySelectorAll(".action-link")].find(
    (b) => b.textContent === "Inspect",
  );
  inspectBtn.click();

  await until(() => $("editor-dialog").hasAttribute("open"), "ask.raw dialog opened");
  assert.equal($("editor-code-wrap").hidden, true, "inspect-only .ask.raw hides text editor");
  assert.equal($("editor-waveform-section").hidden, false, "waveform section is visible");

  // ARIA markup checks (SC 4.1.2, SC 4.1.3, SC 1.4.13)
  const canvas = $("waveform-canvas");
  assert.equal(canvas.getAttribute("role"), "group");
  assert.equal(canvas.getAttribute("aria-roledescription"), "interactive waveform viewer");
  assert.equal(canvas.getAttribute("aria-describedby"), "waveform-hint");
  assert.ok($("waveform-hint").classList.contains("sr-only"));

  const tooltip = $("waveform-tooltip");
  assert.equal(
    $("waveform-stage").contains(tooltip),
    false,
    "readout bar sits outside waveform-stage",
  );
  assert.equal(tooltip.getAttribute("role"), null, "readout bar avoids hover live-region spam");
  assert.equal(tooltip.getAttribute("aria-live"), null);

  const statusEl = $("waveform-status");
  assert.equal(
    $("editor-dialog").contains(statusEl),
    true,
    "status live region lives inside editor-dialog",
  );
  assert.equal(statusEl.getAttribute("role"), "status");
  assert.equal(statusEl.getAttribute("aria-live"), "polite");
  assert.equal(statusEl.getAttribute("aria-atomic"), "true");

  // Pan buttons (SC 2.5.7)
  const panLeft = $("waveform-pan-left");
  const panRight = $("waveform-pan-right");
  assert.equal(panLeft.disabled, true, "pan left disabled at 1x");
  assert.equal(panRight.disabled, true, "pan right disabled at 1x");

  $("waveform-zoom-in").click();
  assert.equal(statusEl.textContent, "Zoom 2x");
  assert.equal(panLeft.disabled, false, "pan left enabled when zoomed in around center");
  assert.equal(panRight.disabled, false, "pan right enabled when zoomed in around center");

  panRight.click();
  assert.match(statusEl.textContent, /^Panned to \d+%$/);

  panLeft.click();
  assert.match(statusEl.textContent, /^Panned to \d+%$/);

  // Keyboard pulse stepping on inspect-only file (SC 2.1.1)
  canvas.dispatchEvent(
    new window.KeyboardEvent("keydown", { key: "]", bubbles: true, cancelable: true }),
  );
  assert.equal(tooltip.hidden, false, "readout visible after stepping to first pulse");
  assert.equal($("waveform-tooltip-text").textContent, "Pulse 1 of 12 · High +500 µs");
  assert.equal($("waveform-tooltip-dot").classList.contains("is-high"), true);
  assert.equal(statusEl.textContent, "Pulse 1 of 12, high, +500 µs");

  canvas.dispatchEvent(
    new window.KeyboardEvent("keydown", { key: "]", bubbles: true, cancelable: true }),
  );
  assert.equal($("waveform-tooltip-text").textContent, "Pulse 2 of 12 · Low -500 µs");
  assert.equal($("waveform-tooltip-dot").classList.contains("is-low"), true);

  canvas.dispatchEvent(
    new window.KeyboardEvent("keydown", { key: "End", bubbles: true, cancelable: true }),
  );
  assert.equal($("waveform-tooltip-text").textContent, "Pulse 12 of 12 · Low -700 µs");

  // Debounced announcePolite routes to the active modal polite live region inside #editor-dialog
  await until(
    () =>
      $("editor-dialog").querySelector('[data-a11y-announce="polite"]')?.textContent ===
      "Pulse 12 of 12, low, -700 µs",
    "debounced polite announcement",
  );

  // First Escape dismisses pulse readout without closing #editor-dialog (SC 1.4.13)
  const firstEsc = new window.KeyboardEvent("keydown", {
    key: "Escape",
    bubbles: true,
    cancelable: true,
  });
  canvas.dispatchEvent(firstEsc);
  assert.equal(firstEsc.defaultPrevented, true, "first Escape is consumed to dismiss readout");
  assert.equal(tooltip.hidden, true, "readout hidden after first Escape");
  assert.equal(
    $("editor-dialog").hasAttribute("open"),
    true,
    "editor dialog stays open on first Escape",
  );

  // Second Escape is not consumed so dialog cancel closes the modal
  const secondEsc = new window.KeyboardEvent("keydown", {
    key: "Escape",
    bubbles: true,
    cancelable: true,
  });
  canvas.dispatchEvent(secondEsc);
  assert.equal(secondEsc.defaultPrevented, false, "second Escape bubbles to close dialog");
  $("editor-dialog").dispatchEvent(new window.Event("cancel", { cancelable: true }));
  assert.equal($("editor-dialog").hasAttribute("open"), false, "editor dialog closes on cancel");
});

test("Refresh button reloads current directory and storage info while preserving focus", async () => {
  const { window, $, flipper } = await openFilesPage({ seed: seedSampleSd });
  const doc = window.document;

  assert.equal($("refresh-btn").disabled, true, "refresh disabled while disconnected");
  assert.equal($("refresh-btn").dataset.focusKey, "toolbar:refresh-btn");

  $("connect").click();
  await until(() => !$("explorer").hidden && $("file-list").children.length > 0, "connected");
  assert.equal($("refresh-btn").disabled, false, "refresh enabled while connected");

  // Simulate an external file appearing on the Flipper SD card
  flipper.files.set("/ext/added_externally.txt", new TextEncoder().encode("from flipper"));
  const beforeRpcCount = flipper.received.length;

  $("refresh-btn").focus();
  $("refresh-btn").click();
  await until(
    () => $("file-list").textContent.includes("added_externally.txt") && !$("refresh-btn").disabled,
    "refreshed listing",
  );

  const rpcs = flipper.received.slice(beforeRpcCount).map((m) => m.content);
  assert.ok(rpcs.includes("storageInfoRequest"), "refresh requests updated storage info");
  assert.ok(rpcs.includes("storageListRequest"), "refresh requests updated directory listing");
  assert.equal(doc.activeElement, $("refresh-btn"), "preserveFocus keeps focus on #refresh-btn");
});

test("Hidden files toggle filters dotfiles, scopes select-all, prunes selection, persists, and tolerates restricted localStorage", async () => {
  const seedWithDotfiles = (flipper) => {
    seedSampleSd(flipper);
    flipper.files.set("/ext/.secret.txt", new TextEncoder().encode("hidden-secret"));
    flipper.dirs.add("/ext/.hidden_dir");
  };

  const { window, $ } = await openFilesPage({ seed: seedWithDotfiles });
  $("connect").click();
  await until(() => !$("explorer").hidden && $("file-list").children.length > 0, "connected");

  const toggleBtn = $("toggle-hidden-btn");
  assert.equal(toggleBtn.dataset.focusKey, "toolbar:toggle-hidden-btn");
  assert.equal(toggleBtn.getAttribute("aria-pressed"), "false");
  assert.equal(
    $("file-list").textContent.includes(".secret.txt"),
    false,
    "dotfiles hidden by default",
  );
  assert.equal(
    $("file-list").textContent.includes(".hidden_dir"),
    false,
    "dotdirs hidden by default",
  );

  // #select-all selects only visible items (subghz/ and readme.txt)
  $("select-all").checked = true;
  $("select-all").dispatchEvent(new window.Event("change"));
  assert.equal($("delete-selected-btn").textContent, "Delete selected (2)");

  // Enable Hidden files: reveals dotfiles, persists, and updates select-all to indeterminate
  toggleBtn.click();
  assert.equal(toggleBtn.getAttribute("aria-pressed"), "true");
  assert.equal(window.localStorage.getItem("flipware.files.showHidden"), "true");
  assert.equal(
    $("file-list").textContent.includes(".secret.txt"),
    true,
    "hidden file visible when enabled",
  );
  assert.equal(
    $("file-list").textContent.includes(".hidden_dir/"),
    true,
    "hidden dir visible when enabled",
  );
  assert.equal($("select-all").checked, false);
  assert.equal($("select-all").indeterminate, true);

  // Select all now includes hidden items (4 total)
  $("select-all").checked = true;
  $("select-all").dispatchEvent(new window.Event("change"));
  assert.equal($("delete-selected-btn").textContent, "Delete selected (4)");

  // Disabling Hidden files prunes hidden items from selection so invisible items cannot be deleted
  toggleBtn.click();
  assert.equal(toggleBtn.getAttribute("aria-pressed"), "false");
  assert.equal(window.localStorage.getItem("flipware.files.showHidden"), "false");
  assert.equal($("delete-selected-btn").textContent, "Delete selected (2)");
  assert.equal($("select-all").checked, true);
  assert.equal($("select-all").indeterminate, false);

  // Folder containing only dotfiles shows a hidden-items hint rather than claiming empty
  $("root-int").click();
  await until(
    () =>
      $("root-int").getAttribute("aria-pressed") === "true" &&
      $("dropzone").textContent.endsWith("to /int") &&
      !$("toggle-hidden-btn").disabled,
    "on /int",
  );
  const emptyRow = $("file-list").querySelector("tr.empty-row");
  assert.ok(emptyRow, "empty-row rendered on /int with only dotfiles");
  assert.match(
    emptyRow.textContent,
    /No visible items \(1 hidden item\)\. Enable Hidden files to view them\./,
  );
  assert.equal($("select-all").disabled, true);

  // Reloading with localStorage showHidden="true" restores pressed state and shows dotfiles immediately
  const page2 = await openFilesPage({
    seed: seedWithDotfiles,
    beforeInit: (w) => w.localStorage.setItem("flipware.files.showHidden", "true"),
  });
  page2.$("connect").click();
  await until(
    () => !page2.$("explorer").hidden && page2.$("file-list").children.length > 0,
    "page2 connected",
  );
  assert.equal(page2.$("toggle-hidden-btn").getAttribute("aria-pressed"), "true");
  assert.equal(page2.$("file-list").textContent.includes(".secret.txt"), true);

  // Restricted localStorage (throwing on access) must not throw or break connect/toggle
  const page3 = await openFilesPage({
    seed: seedWithDotfiles,
    beforeInit: (w) => {
      Object.defineProperty(w, "localStorage", {
        get() {
          throw new Error("SecurityError: storage blocked");
        },
        configurable: true,
      });
    },
  });
  page3.$("connect").click();
  await until(
    () => !page3.$("explorer").hidden && page3.$("file-list").children.length > 0,
    "page3 connected with blocked storage",
  );
  assert.equal(page3.$("toggle-hidden-btn").getAttribute("aria-pressed"), "false");
  page3.$("toggle-hidden-btn").click();
  assert.equal(page3.$("toggle-hidden-btn").getAttribute("aria-pressed"), "true");
});

test("persists last directory in localStorage and safely falls back to /ext when stale or invalid", async () => {
  // 1. Navigating saves path to localStorage
  const page1 = await openFilesPage({ seed: seedSampleSd });
  page1.$("connect").click();
  await until(
    () => !page1.$("explorer").hidden && page1.$("file-list").children.length > 0,
    "page1 connected",
  );
  assert.equal(page1.window.localStorage.getItem("flipware.files.lastPath"), "/ext");

  const subghzBtn = [...page1.window.document.querySelectorAll(".entry-link")].find(
    (b) => b.textContent === "subghz/",
  );
  subghzBtn.click();
  await until(
    () => page1.$("dropzone").textContent.includes("/ext/subghz"),
    "navigated to /ext/subghz",
  );
  assert.equal(page1.window.localStorage.getItem("flipware.files.lastPath"), "/ext/subghz");

  // 2. Reconnecting restores saved /ext/subghz path
  const page2 = await openFilesPage({
    seed: seedSampleSd,
    beforeInit: (w) => w.localStorage.setItem("flipware.files.lastPath", "/ext/subghz"),
  });
  page2.$("connect").click();
  await until(
    () => !page2.$("explorer").hidden && page2.$("dropzone").textContent.endsWith("to /ext/subghz"),
    "restored /ext/subghz",
  );
  assert.equal(page2.$("root-ext").getAttribute("aria-pressed"), "true");
  assert.ok(page2.$("file-list").textContent.includes("garage_door.sub"));

  // 3. Reconnecting restores saved /int path and derives root="/int"
  const pageInt = await openFilesPage({
    seed: seedSampleSd,
    beforeInit: (w) => w.localStorage.setItem("flipware.files.lastPath", "/int"),
  });
  pageInt.$("connect").click();
  await until(
    () => !pageInt.$("explorer").hidden && pageInt.$("dropzone").textContent.endsWith("to /int"),
    "restored /int",
  );
  assert.equal(pageInt.$("root-int").getAttribute("aria-pressed"), "true");
  assert.match(pageInt.$("d-storage").textContent, /Internal: .* free/);

  // 4. Stale saved path that returns ERROR_STORAGE_NOT_EXIST falls back to /ext without disconnecting
  const pageStale = await openFilesPage({
    seed: seedSampleSd,
    beforeInit: (w) => w.localStorage.setItem("flipware.files.lastPath", "/ext/does_not_exist"),
  });
  pageStale.$("connect").click();
  await until(
    () =>
      !pageStale.$("explorer").hidden &&
      pageStale.$("file-list").textContent.includes("readme.txt"),
    "fallback to /ext",
  );
  assert.equal(pageStale.$("explorer").hidden, false, "stays connected after stale path fallback");
  assert.equal(pageStale.$("connect-status").textContent, "Connected.");
  assert.equal(pageStale.$("dropzone").textContent, "Drop files or folders here to upload to /ext");
  assert.equal(pageStale.window.localStorage.getItem("flipware.files.lastPath"), "/ext");

  // 5. Invalid saved path (traversal or unknown root) is ignored and defaults to /ext
  const pageInvalid = await openFilesPage({
    seed: seedSampleSd,
    beforeInit: (w) => w.localStorage.setItem("flipware.files.lastPath", "/ext/../int"),
  });
  pageInvalid.$("connect").click();
  await until(
    () =>
      !pageInvalid.$("explorer").hidden &&
      pageInvalid.$("file-list").textContent.includes("readme.txt"),
    "invalid path defaults to /ext",
  );
  assert.equal(pageInvalid.$("root-ext").getAttribute("aria-pressed"), "true");
  assert.equal(
    pageInvalid.$("dropzone").textContent,
    "Drop files or folders here to upload to /ext",
  );
});

test("supports scoped ArrowUp, ArrowDown, Enter, and Backspace table navigation without hijacking open dialogs or action buttons", async () => {
  const { window, $ } = await openFilesPage({ seed: seedSampleSd });
  const doc = window.document;
  const table = $("file-explorer-table");

  $("connect").click();
  await until(() => !$("explorer").hidden && $("file-list").children.length > 0, "connected");

  const rows = () => [...$("file-list").querySelectorAll("tr:not(.empty-row)")];
  assert.equal(rows().length, 2, "subghz/ and readme.txt");

  // Focus first row control and step down/up with ArrowDown / ArrowUp
  const firstCb = rows()[0].querySelector('input[type="checkbox"]');
  const secondCb = rows()[1].querySelector('input[type="checkbox"]');
  firstCb.focus();
  assert.equal(doc.activeElement, firstCb);

  const downEvt = new window.KeyboardEvent("keydown", {
    key: "ArrowDown",
    bubbles: true,
    cancelable: true,
  });
  firstCb.dispatchEvent(downEvt);
  assert.equal(downEvt.defaultPrevented, true);
  assert.equal(doc.activeElement, secondCb, "ArrowDown moves focus to next row");

  const upEvt = new window.KeyboardEvent("keydown", {
    key: "ArrowUp",
    bubbles: true,
    cancelable: true,
  });
  secondCb.dispatchEvent(upEvt);
  assert.equal(upEvt.defaultPrevented, true);
  assert.equal(doc.activeElement, firstCb, "ArrowUp moves focus to previous row");

  // Enter on an action button must NOT hijack it to activate .entry-link
  const subghzRenameBtn = doc.querySelector('[data-focus-key="entry:/ext/subghz:rename"]');
  subghzRenameBtn.focus();
  const actionEnterEvt = new window.KeyboardEvent("keydown", {
    key: "Enter",
    bubbles: true,
    cancelable: true,
  });
  subghzRenameBtn.dispatchEvent(actionEnterEvt);
  assert.equal(actionEnterEvt.defaultPrevented, false, "Enter on action button is not hijacked");
  assert.equal($("dropzone").textContent, "Drop files or folders here to upload to /ext");

  // Enter on row checkbox activates primary .entry-link and navigates into /ext/subghz
  firstCb.focus();
  const enterDirEvt = new window.KeyboardEvent("keydown", {
    key: "Enter",
    bubbles: true,
    cancelable: true,
  });
  firstCb.dispatchEvent(enterDirEvt);
  assert.equal(enterDirEvt.defaultPrevented, true);
  await until(() => $("dropzone").textContent.endsWith("to /ext/subghz"), "Enter opened subghz/");

  // Open a dialog: Backspace and ArrowDown must be ignored while <dialog open> is active
  $("mkdir-btn").click();
  assert.equal($("mkdir-dialog").hasAttribute("open"), true);
  const dialogBackEvt = new window.KeyboardEvent("keydown", {
    key: "Backspace",
    bubbles: true,
    cancelable: true,
  });
  table.dispatchEvent(dialogBackEvt);
  assert.equal(dialogBackEvt.defaultPrevented, false, "Backspace ignored when dialog is open");
  assert.equal($("dropzone").textContent, "Drop files or folders here to upload to /ext/subghz");
  $("mkdir-dialog").querySelector("[data-modal-cancel]").click();
  assert.equal($("mkdir-dialog").hasAttribute("open"), false);

  // Backspace while focused inside #file-list navigates to parent folder /ext
  const parentLink = doc.querySelector('[data-focus-key="entry:..:open"]');
  parentLink.focus();
  const backEvt = new window.KeyboardEvent("keydown", {
    key: "Backspace",
    bubbles: true,
    cancelable: true,
  });
  parentLink.dispatchEvent(backEvt);
  assert.equal(backEvt.defaultPrevented, true);
  await until(
    () => $("dropzone").textContent.endsWith("to /ext"),
    "Backspace navigated to parent /ext",
  );

  // Backspace at root /ext does nothing
  const rootFirstCb = rows()[0].querySelector('input[type="checkbox"]');
  rootFirstCb.focus();
  const rootBackEvt = new window.KeyboardEvent("keydown", {
    key: "Backspace",
    bubbles: true,
    cancelable: true,
  });
  rootFirstCb.dispatchEvent(rootBackEvt);
  assert.equal(rootBackEvt.defaultPrevented, false, "Backspace at root is a no-op");
});

test("select-all toggles update checkboxes and row-selected in place without rebuilding rows", async () => {
  const { window, $ } = await openFilesPage({ seed: seedSampleSd });
  const doc = window.document;

  $("connect").click();
  await until(() => !$("explorer").hidden && $("file-list").children.length > 0, "connected");

  // Navigate into /ext/subghz so a parent ".." row (without checkbox) is present
  const subghzBtn = [...doc.querySelectorAll(".entry-link")].find(
    (b) => b.textContent === "subghz/",
  );
  subghzBtn.click();
  await until(
    () => $("dropzone").textContent.endsWith("to /ext/subghz"),
    "navigated to /ext/subghz",
  );

  const initialRows = [...$("file-list").querySelectorAll("tr")];
  const initialCbs = [...$("file-list").querySelectorAll('input[type="checkbox"]')];
  assert.equal(initialRows.length, 4, "parent .. row + 3 entries");
  assert.equal(initialCbs.length, 3, "3 entry checkboxes (parent row has none)");
  assert.equal(initialRows[0].querySelector('input[type="checkbox"]'), null);

  // Select all
  $("select-all").checked = true;
  $("select-all").dispatchEvent(new window.Event("change"));

  const rowsAfterSelect = [...$("file-list").querySelectorAll("tr")];
  const cbsAfterSelect = [...$("file-list").querySelectorAll('input[type="checkbox"]')];
  assert.equal(rowsAfterSelect.length, initialRows.length);
  for (let i = 0; i < initialRows.length; i++) {
    assert.strictEqual(
      rowsAfterSelect[i],
      initialRows[i],
      `row ${i} element reference preserved on select-all`,
    );
  }
  for (let i = 0; i < initialCbs.length; i++) {
    assert.strictEqual(
      cbsAfterSelect[i],
      initialCbs[i],
      `checkbox ${i} element reference preserved on select-all`,
    );
    assert.equal(cbsAfterSelect[i].checked, true);
    assert.equal(cbsAfterSelect[i].closest("tr").classList.contains("row-selected"), true);
  }
  assert.equal(
    initialRows[0].classList.contains("row-selected"),
    false,
    "parent .. row is skipped",
  );
  assert.equal($("delete-selected-btn").hidden, false);
  assert.equal($("delete-selected-btn").textContent, "Delete selected (3)");

  // Deselect all
  $("select-all").checked = false;
  $("select-all").dispatchEvent(new window.Event("change"));

  const rowsAfterDeselect = [...$("file-list").querySelectorAll("tr")];
  const cbsAfterDeselect = [...$("file-list").querySelectorAll('input[type="checkbox"]')];
  for (let i = 0; i < initialRows.length; i++) {
    assert.strictEqual(
      rowsAfterDeselect[i],
      initialRows[i],
      `row ${i} element reference preserved on deselect-all`,
    );
  }
  for (let i = 0; i < initialCbs.length; i++) {
    assert.strictEqual(
      cbsAfterDeselect[i],
      initialCbs[i],
      `checkbox ${i} element reference preserved on deselect-all`,
    );
    assert.equal(cbsAfterDeselect[i].checked, false);
    assert.equal(cbsAfterDeselect[i].closest("tr").classList.contains("row-selected"), false);
  }
  assert.equal($("delete-selected-btn").hidden, true);
});

test("read-only runBusy download disables controls in place and preserves row element references", async () => {
  const { window, $, flipper, downloads } = await openFilesPage({ seed: seedSampleSd });
  const doc = window.document;

  $("connect").click();
  await until(() => !$("explorer").hidden && $("file-list").children.length > 0, "connected");

  const initialRows = [...$("file-list").querySelectorAll("tr")];
  const initialCbs = [...$("file-list").querySelectorAll('input[type="checkbox"]')];
  const dlBtn = doc.querySelector('[data-focus-key="entry:/ext/readme.txt:download"]');
  assert.ok(dlBtn);

  // Hold storageReadRequest to inspect DOM mid-flight while busy
  const origHandle = flipper._handle.bind(flipper);
  let releaseRead = null;
  flipper._handle = (m) => {
    if (m.content === "storageReadRequest" && !releaseRead) {
      releaseRead = () => origHandle(m);
      return;
    }
    return origHandle(m);
  };

  dlBtn.focus();
  dlBtn.click();
  await until(() => releaseRead !== null, "storageReadRequest intercepted");

  // While busy: same row/input references, all controls disabled in place
  const busyRows = [...$("file-list").querySelectorAll("tr")];
  const busyCbs = [...$("file-list").querySelectorAll('input[type="checkbox"]')];
  assert.equal(busyRows.length, initialRows.length);
  for (let i = 0; i < initialRows.length; i++) {
    assert.strictEqual(busyRows[i], initialRows[i], `row ${i} preserved while download is busy`);
  }
  for (let i = 0; i < initialCbs.length; i++) {
    assert.strictEqual(busyCbs[i], initialCbs[i], `checkbox ${i} preserved while download is busy`);
  }
  for (const el of $("file-list").querySelectorAll("button, input")) {
    assert.equal(el.disabled, true, "row controls disabled while busy");
  }
  assert.equal(doc.querySelector('.crumb-btn[aria-current="location"]').disabled, true);

  // Release download and verify completion preserves exact references and focus
  releaseRead();
  await until(() => downloads.length === 1 && !dlBtn.disabled, "download finished");

  const afterRows = [...$("file-list").querySelectorAll("tr")];
  const afterCbs = [...$("file-list").querySelectorAll('input[type="checkbox"]')];
  for (let i = 0; i < initialRows.length; i++) {
    assert.strictEqual(afterRows[i], initialRows[i], `row ${i} preserved after read-only download`);
  }
  for (let i = 0; i < initialCbs.length; i++) {
    assert.strictEqual(
      afterCbs[i],
      initialCbs[i],
      `checkbox ${i} preserved after read-only download`,
    );
  }
  for (const el of $("file-list").querySelectorAll("button, input")) {
    assert.equal(el.disabled, false, "row controls re-enabled after download");
  }
  assert.equal(
    doc.querySelector('.crumb-btn[aria-current="location"]').disabled,
    true,
    "current breadcrumb stays disabled",
  );
  assert.strictEqual(doc.activeElement, dlBtn, "focus restored to exact same download button node");
});

test("navigateTo and switchRoot disable controls in place while busy, rebuild once on success, and recover in place on error", async () => {
  const { window, $, flipper } = await openFilesPage({ seed: seedSampleSd });
  const doc = window.document;

  $("connect").click();
  await until(() => !$("explorer").hidden && $("file-list").children.length > 0, "connected");

  // Navigate into /ext/subghz first so we have both ancestor and current breadcrumbs
  const subghzBtn = [...doc.querySelectorAll(".entry-link")].find(
    (b) => b.textContent === "subghz/",
  );
  subghzBtn.click();
  await until(() => $("dropzone").textContent.endsWith("to /ext/subghz"), "in /ext/subghz");

  const origHandle = flipper._handle.bind(flipper);
  let mode = "passthrough";
  let releasePending = null;
  let listBuildCount = 0;
  const origReplaceChildren = window.Element.prototype.replaceChildren;
  $("file-list").replaceChildren = function (...args) {
    listBuildCount++;
    return origReplaceChildren.apply(this, args);
  };

  flipper._handle = (m) => {
    if (m.content === "storageListRequest") {
      if (mode === "hold") {
        releasePending = () => origHandle(m);
        return;
      }
      if (mode === "fail") {
        flipper._reply(m.commandId, { empty: {} }, { status: 1 });
        return;
      }
    }
    return origHandle(m);
  };

  // 1. navigateTo success: disables in place while loading, rebuilds exactly once after loadDirectory resolves
  const rowsBeforeNav = [...$("file-list").querySelectorAll("tr")];
  const extCrumb = doc.querySelector('.crumb-btn[data-focus-key="crumb:/ext"]');
  const subghzCrumb = doc.querySelector('.crumb-btn[aria-current="location"]');
  assert.equal(extCrumb.disabled, false);
  assert.equal(subghzCrumb.disabled, true);

  listBuildCount = 0;
  mode = "hold";
  releasePending = null;
  const capturedBtn = [...doc.querySelectorAll(".entry-link")].find(
    (b) => b.textContent === "captured/",
  );
  capturedBtn.click();
  await until(() => releasePending !== null, "navigateTo list request held");

  assert.equal(listBuildCount, 0, "navigateTo does not rebuild table while busy");
  const rowsWhileNavBusy = [...$("file-list").querySelectorAll("tr")];
  assert.equal(rowsWhileNavBusy.length, rowsBeforeNav.length);
  for (let i = 0; i < rowsBeforeNav.length; i++) {
    assert.strictEqual(
      rowsWhileNavBusy[i],
      rowsBeforeNav[i],
      `row ${i} preserved while navigateTo is busy`,
    );
  }
  assert.equal(extCrumb.disabled, true, "ancestor breadcrumb disabled while navigateTo is busy");
  assert.equal(subghzCrumb.disabled, true, "current breadcrumb stays disabled while busy");
  for (const el of $("file-list").querySelectorAll("button, input")) {
    assert.equal(el.disabled, true, "row controls disabled while navigateTo is busy");
  }

  mode = "passthrough";
  releasePending();
  await until(
    () =>
      $("dropzone").textContent.endsWith("to /ext/subghz/captured") && !$("refresh-btn").disabled,
    "navigated to /ext/subghz/captured",
  );
  assert.equal(
    listBuildCount,
    1,
    "navigateTo rebuilds table exactly once after loadDirectory resolves",
  );
  assert.equal(doc.querySelector('.crumb-btn[data-focus-key="crumb:/ext"]').disabled, false);
  assert.equal(doc.querySelector('.crumb-btn[data-focus-key="crumb:/ext/subghz"]').disabled, false);
  assert.equal(doc.querySelector('.crumb-btn[aria-current="location"]').disabled, true);

  // 2. navigateTo error: re-enables existing controls in place without rebuilding table
  const rowsBeforeNavErr = [...$("file-list").querySelectorAll("tr")];
  listBuildCount = 0;
  mode = "fail";
  doc.querySelector('.crumb-btn[data-focus-key="crumb:/ext/subghz"]').click();
  await until(
    () => $("files-status").classList.contains("bad") && !$("refresh-btn").disabled,
    "navigateTo error handled",
  );

  assert.equal(listBuildCount, 0, "failed navigateTo does not rebuild table");
  const rowsAfterNavErr = [...$("file-list").querySelectorAll("tr")];
  for (let i = 0; i < rowsBeforeNavErr.length; i++) {
    assert.strictEqual(
      rowsAfterNavErr[i],
      rowsBeforeNavErr[i],
      `row ${i} preserved after failed navigateTo`,
    );
  }
  assert.equal(
    doc.querySelector('.crumb-btn[data-focus-key="crumb:/ext/subghz"]').disabled,
    false,
    "ancestor breadcrumb re-enabled after failed navigateTo",
  );
  assert.equal(
    doc.querySelector('.crumb-btn[aria-current="location"]').disabled,
    true,
    "current breadcrumb stays disabled after failed navigateTo",
  );
  for (const el of $("file-list").querySelectorAll("button, input")) {
    assert.equal(el.disabled, false, "row controls re-enabled after failed navigateTo");
  }

  // 3. switchRoot error: restores state.root and re-enables controls in place without rebuilding table
  listBuildCount = 0;
  mode = "fail";
  $("root-int").click();
  await until(
    () => $("files-status").classList.contains("bad") && !$("root-ext").disabled,
    "switchRoot error handled",
  );

  assert.equal(listBuildCount, 0, "failed switchRoot does not rebuild table");
  assert.equal(
    $("root-ext").getAttribute("aria-pressed"),
    "true",
    "root restored to /ext after failed switchRoot",
  );
  assert.equal($("root-int").getAttribute("aria-pressed"), "false");
  const rowsAfterRootErr = [...$("file-list").querySelectorAll("tr")];
  for (let i = 0; i < rowsBeforeNavErr.length; i++) {
    assert.strictEqual(
      rowsAfterRootErr[i],
      rowsBeforeNavErr[i],
      `row ${i} preserved after failed switchRoot`,
    );
  }
  assert.equal(
    doc.querySelector('.crumb-btn[data-focus-key="crumb:/ext"]').disabled,
    false,
    "ancestor breadcrumb re-enabled after failed switchRoot",
  );
  assert.equal(
    doc.querySelector('.crumb-btn[aria-current="location"]').disabled,
    true,
    "current breadcrumb stays disabled after failed switchRoot",
  );

  // 4. switchRoot success: disables controls in place while busy, then rebuilds once
  listBuildCount = 0;
  mode = "hold";
  releasePending = null;
  $("root-int").click();
  await until(() => releasePending !== null, "switchRoot list request held");

  assert.equal(listBuildCount, 0, "switchRoot does not rebuild table while busy");
  for (let i = 0; i < rowsBeforeNavErr.length; i++) {
    assert.strictEqual(
      $("file-list").querySelectorAll("tr")[i],
      rowsBeforeNavErr[i],
      `row ${i} preserved while switchRoot is busy`,
    );
  }
  assert.equal(doc.querySelector('.crumb-btn[data-focus-key="crumb:/ext"]').disabled, true);
  assert.equal(doc.querySelector('.crumb-btn[aria-current="location"]').disabled, true);
  for (const el of $("file-list").querySelectorAll("button, input")) {
    assert.equal(el.disabled, true, "row controls disabled while switchRoot is busy");
  }

  mode = "passthrough";
  releasePending();
  await until(
    () => $("dropzone").textContent.endsWith("to /int") && !$("refresh-btn").disabled,
    "switched to /int",
  );
  assert.equal(
    listBuildCount,
    1,
    "switchRoot rebuilds table exactly once after loadDirectory resolves",
  );
  assert.equal($("root-int").getAttribute("aria-pressed"), "true");
  assert.equal(doc.querySelector('.crumb-btn[aria-current="location"]').disabled, true);
});

test("announces polite directory status for refresh, repeated refresh, hidden toggle, navigation, Backspace, and root switches", async () => {
  const seedDirectoryStates = (flipper) => {
    seedSampleSd(flipper);
    flipper.dirs.add("/ext/empty_dir");
    flipper.dirs.add("/ext/single_dir");
    flipper.files.set("/ext/single_dir/one.txt", new TextEncoder().encode("one"));
    flipper.dirs.add("/ext/hidden_only");
    flipper.files.set("/ext/hidden_only/.dot1", new TextEncoder().encode("1"));
    flipper.files.set("/ext/hidden_only/.dot2", new TextEncoder().encode("2"));
    flipper.files.set("/ext/.secret.txt", new TextEncoder().encode("hidden"));
    flipper.dirs.add("/ext/.hidden_dir");
  };

  const { window, $ } = await openFilesPage({ seed: seedDirectoryStates });
  const doc = window.document;

  $("connect").click();
  await until(() => !$("explorer").hidden && $("file-list").children.length > 0, "connected");

  // Initial connection must not emit a polite directory announcement
  const initialPolite = $("a11y-announce-polite");
  assert.equal(
    initialPolite ? initialPolite.textContent : "",
    "",
    "no polite directory announcement on initial connect",
  );

  // 1. Refresh announces current path and visible item count while preserving focus
  $("refresh-btn").focus();
  $("refresh-btn").click();
  await until(
    () =>
      !$("refresh-btn").disabled &&
      $("a11y-announce-polite")?.textContent === "Refreshed /ext. 5 items.",
    "first refresh announced",
  );
  const politeEl = $("a11y-announce-polite");
  assert.equal(politeEl.getAttribute("role"), "status");
  assert.equal(politeEl.getAttribute("aria-live"), "polite");
  assert.equal(politeEl.getAttribute("aria-atomic"), "true");
  assert.equal(doc.activeElement, $("refresh-btn"), "focus preserved on #refresh-btn");

  // Repeated refresh with unchanged contents still forces a clear-and-rewrite announcement
  const refreshMutations = [];
  const refreshObserver = new window.MutationObserver(() => {
    refreshMutations.push(politeEl.textContent);
  });
  refreshObserver.observe(politeEl, { childList: true, characterData: true, subtree: true });
  $("refresh-btn").click();
  await until(
    () =>
      !$("refresh-btn").disabled &&
      refreshMutations.includes("") &&
      politeEl.textContent === "Refreshed /ext. 5 items.",
    "repeated refresh forced re-announcement",
  );
  refreshObserver.disconnect();
  assert.deepEqual(
    refreshMutations.slice(-2),
    ["", "Refreshed /ext. 5 items."],
    "forced refresh clears then rewrites status text",
  );
  assert.equal(
    doc.activeElement,
    $("refresh-btn"),
    "focus remains on #refresh-btn after second refresh",
  );

  // 2. Hidden files toggle announces shown/hidden state, visible count, and deselected hidden items
  $("toggle-hidden-btn").click();
  assert.equal(politeEl.textContent, "Hidden files shown. 7 items.");

  // Select 1 hidden item and hide hidden files -> singular deselected count
  const secretCb = doc.querySelector('[data-focus-key="entry:/ext/.secret.txt:select"]');
  secretCb.checked = true;
  secretCb.dispatchEvent(new window.Event("change"));
  $("toggle-hidden-btn").click();
  assert.equal(politeEl.textContent, "Hidden files hidden. 5 items. 1 hidden item deselected.");

  // Show hidden files again, select 2 hidden items + 1 visible item, then hide -> plural deselected count
  $("toggle-hidden-btn").click();
  assert.equal(politeEl.textContent, "Hidden files shown. 7 items.");
  for (const key of [
    "entry:/ext/.secret.txt:select",
    "entry:/ext/.hidden_dir:select",
    "entry:/ext/readme.txt:select",
  ]) {
    const cb = doc.querySelector(`[data-focus-key="${key}"]`);
    cb.checked = true;
    cb.dispatchEvent(new window.Event("change"));
  }
  $("toggle-hidden-btn").click();
  assert.equal(politeEl.textContent, "Hidden files hidden. 5 items. 2 hidden items deselected.");

  // 3. Navigating into a subfolder, pressing Backspace, opening singular/empty/hidden-only folders, and clicking breadcrumb
  doc.querySelector('[data-focus-key="entry:/ext/subghz:open"]').click();
  await until(
    () => $("dropzone").textContent.endsWith("to /ext/subghz") && !$("refresh-btn").disabled,
    "opened /ext/subghz",
  );
  assert.equal(politeEl.textContent, "Opened /ext/subghz. 3 items.");

  // Backspace navigates back to parent folder and announces it
  const parentLink = doc.querySelector('[data-focus-key="entry:..:open"]');
  parentLink.focus();
  parentLink.dispatchEvent(
    new window.KeyboardEvent("keydown", { key: "Backspace", bubbles: true, cancelable: true }),
  );
  await until(
    () => $("dropzone").textContent.endsWith("to /ext") && !$("refresh-btn").disabled,
    "Backspace to /ext",
  );
  assert.equal(politeEl.textContent, "Opened /ext. 5 items.");

  // Single-item folder uses singular "1 item."
  doc.querySelector('[data-focus-key="entry:/ext/single_dir:open"]').click();
  await until(
    () => $("dropzone").textContent.endsWith("to /ext/single_dir") && !$("refresh-btn").disabled,
    "opened /ext/single_dir",
  );
  assert.equal(politeEl.textContent, "Opened /ext/single_dir. 1 item.");
  doc.querySelector('[data-focus-key="entry:..:open"]').click();
  await until(
    () => $("dropzone").textContent.endsWith("to /ext") && !$("refresh-btn").disabled,
    "parent row from single_dir to /ext",
  );
  assert.equal(politeEl.textContent, "Opened /ext. 5 items.");

  // Empty folder announcement matches visible tr.empty-row text
  doc.querySelector('[data-focus-key="entry:/ext/empty_dir:open"]').click();
  await until(
    () => $("dropzone").textContent.endsWith("to /ext/empty_dir") && !$("refresh-btn").disabled,
    "opened /ext/empty_dir",
  );
  const emptyRowText = $("file-list").querySelector("tr.empty-row").textContent;
  assert.equal(emptyRowText, "This folder is empty.");
  assert.equal(politeEl.textContent, `Opened /ext/empty_dir. ${emptyRowText}`);

  // Parent row ".." navigates back to /ext
  doc.querySelector('[data-focus-key="entry:..:open"]').click();
  await until(
    () => $("dropzone").textContent.endsWith("to /ext") && !$("refresh-btn").disabled,
    "parent row to /ext",
  );
  assert.equal(politeEl.textContent, "Opened /ext. 5 items.");

  // Hidden-only folder announcement matches visible tr.empty-row text
  doc.querySelector('[data-focus-key="entry:/ext/hidden_only:open"]').click();
  await until(
    () => $("dropzone").textContent.endsWith("to /ext/hidden_only") && !$("refresh-btn").disabled,
    "opened /ext/hidden_only",
  );
  const hiddenOnlyRowText = $("file-list").querySelector("tr.empty-row").textContent;
  assert.equal(
    hiddenOnlyRowText,
    "No visible items (2 hidden items). Enable Hidden files to view them.",
  );
  assert.equal(politeEl.textContent, `Opened /ext/hidden_only. ${hiddenOnlyRowText}`);

  // Toggling hidden files inside hidden-only folder reveals items and then restores hidden hint
  $("toggle-hidden-btn").click();
  assert.equal(politeEl.textContent, "Hidden files shown. 2 items.");
  $("toggle-hidden-btn").click();
  assert.equal(politeEl.textContent, `Hidden files hidden. ${hiddenOnlyRowText}`);

  // Breadcrumb click navigates to /ext and announces it
  doc.querySelector('[data-focus-key="crumb:/ext"]').click();
  await until(
    () => $("dropzone").textContent.endsWith("to /ext") && !$("refresh-btn").disabled,
    "breadcrumb to /ext",
  );
  assert.equal(politeEl.textContent, "Opened /ext. 5 items.");

  // 4. Switching storage roots announces root name and item summary
  $("root-int").click();
  await until(
    () => $("root-int").getAttribute("aria-pressed") === "true" && !$("refresh-btn").disabled,
    "switched to /int",
  );
  assert.equal(
    politeEl.textContent,
    "Switched to Internal (/int). No visible items (1 hidden item). Enable Hidden files to view them.",
  );

  $("root-ext").click();
  await until(
    () => $("root-ext").getAttribute("aria-pressed") === "true" && !$("refresh-btn").disabled,
    "switched back to /ext",
  );
  assert.equal(politeEl.textContent, "Switched to SD card (/ext). 5 items.");
});

test("does not emit polite success announcements when refresh, navigation, or root switch fails with an RPC error", async () => {
  const { window, $, flipper } = await openFilesPage({ seed: seedSampleSd });
  const doc = window.document;

  $("connect").click();
  await until(() => !$("explorer").hidden && $("file-list").children.length > 0, "connected");

  // Perform one successful refresh to ensure #a11y-announce-polite is mounted
  $("refresh-btn").click();
  await until(
    () =>
      !$("refresh-btn").disabled &&
      $("a11y-announce-polite")?.textContent === "Refreshed /ext. 2 items.",
    "baseline refresh",
  );
  const politeEl = $("a11y-announce-polite");

  const errorPhaseMutations = [];
  const observer = new window.MutationObserver(() => {
    errorPhaseMutations.push(politeEl.textContent);
  });
  observer.observe(politeEl, { childList: true, characterData: true, subtree: true });

  // Inject ERROR_STORAGE_INTERNAL for all subsequent storageListRequest RPCs
  const origHandle = flipper._handle.bind(flipper);
  flipper._handle = (m) => {
    if (m.content === "storageListRequest") {
      flipper._reply(m.commandId, undefined, { status: 6 }); // ERROR_STORAGE_INTERNAL
      return;
    }
    return origHandle(m);
  };

  // 1. Refresh RPC error
  $("refresh-btn").click();
  await until(
    () => !$("refresh-btn").disabled && $("files-status").classList.contains("bad"),
    "refresh error shown",
  );
  assert.equal(
    errorPhaseMutations.length,
    0,
    "refresh error must not emit polite success announcement",
  );

  // 2. Folder navigation RPC error
  doc.querySelector('[data-focus-key="entry:/ext/subghz:open"]').click();
  await until(
    () => !$("refresh-btn").disabled && $("files-status").classList.contains("bad"),
    "navigate error shown",
  );
  assert.equal(
    errorPhaseMutations.length,
    0,
    "navigate error must not emit polite success announcement",
  );

  // 3. Storage root switch RPC error
  $("root-int").click();
  await until(
    () => !$("refresh-btn").disabled && $("files-status").classList.contains("bad"),
    "switchRoot error shown",
  );
  assert.equal(
    $("root-ext").getAttribute("aria-pressed"),
    "true",
    "root reverted to /ext after error",
  );
  assert.equal(
    errorPhaseMutations.length,
    0,
    "switchRoot error must not emit polite success announcement",
  );

  observer.disconnect();
});

test("unexpected USB disconnect keeps dirty editor open with Download copy, Copy text, and Reconnect-to-save recovery", async () => {
  const { window, $, flipper, downloads, getPort } = await openFilesPage({ seed: seedSampleSd });
  const copiedTexts = [];
  globalThis.navigator.clipboard = {
    writeText: async (text) => {
      copiedTexts.push(text);
    },
  };

  $("connect").click();
  await until(() => !$("explorer").hidden && $("file-list").children.length > 0, "connected");

  // Open /ext/readme.txt and make unsaved edits
  const readmeRow = [...$("file-list").querySelectorAll("tr")].find((tr) =>
    tr.textContent.includes("readme.txt"),
  );
  readmeRow.querySelector(".entry-file-link").click();
  await until(() => $("editor-dialog").hasAttribute("open"), "editor opened");
  assert.equal($("editor-disconnect-banner").hidden, true);

  const editedText = "hello flipware — edited before cable bump";
  $("editor-textarea").value = editedText;
  $("editor-textarea").dispatchEvent(new window.Event("input"));
  $("editor-textarea").focus();
  assert.equal($("editor-dirty").hidden, false);

  // Trigger unexpected USB disconnect (simulates USB cable loss / device reset to CLI mode)
  getPort().disconnect();
  flipper.mode = "text";
  await until(
    () => !$("empty-state").hidden && !$("editor-disconnect-banner").hidden,
    "unexpected disconnect banner shown",
  );

  // Editor stays open with unsaved text intact, Save disabled, and beforeunload guard still active
  assert.equal($("editor-dialog").hasAttribute("open"), true);
  assert.equal($("editor-textarea").value, editedText);
  assert.equal($("editor-save").disabled, true);
  assert.equal($("editor-close").disabled, false);
  assert.equal(
    $("editor-dialog").contains(window.document.activeElement),
    true,
    "focus stays inside editor dialog on disconnect",
  );

  const unloadEvt = new window.Event("beforeunload", { cancelable: true });
  window.dispatchEvent(unloadEvt);
  assert.equal(
    unloadEvt.defaultPrevented,
    true,
    "beforeunload guard stays active while disconnected dirty editor is open",
  );

  // Download copy exports exact UTF-8 text using original filename
  $("editor-download-copy").click();
  assert.equal(downloads.length, 1);
  assert.equal(downloads[0].filename, "readme.txt");
  assert.equal(await downloads[0].blob.text(), editedText);
  assert.match($("editor-status").textContent, /Downloaded local copy as readme\.txt/);

  // Copy text copies textarea content and shows visible confirmation
  $("editor-copy-text").click();
  await until(() => copiedTexts.length === 1, "clipboard writeText called");
  assert.equal(copiedTexts[0], editedText);
  assert.match($("editor-status").textContent, /Copied editor text to clipboard/);

  // Reconnect from banner keeps editor open, hides banner, re-enables Save, keeps focus inside dialog
  $("editor-reconnect").focus();
  $("editor-reconnect").click();
  await until(
    () => $("editor-disconnect-banner").hidden && !$("editor-save").disabled,
    "reconnected from editor banner",
  );
  assert.equal($("editor-dialog").hasAttribute("open"), true);
  assert.equal($("editor-textarea").value, editedText);
  assert.equal(
    $("editor-dialog").contains(window.document.activeElement),
    true,
    "focus remains inside editor dialog after reconnect",
  );

  // Save now writes directly to original fullPath (/ext/readme.txt)
  $("editor-save").click();
  await until(
    () =>
      !$("editor-dialog").hasAttribute("open") &&
      $("files-status").textContent.includes("Saved readme.txt"),
    "saved after reconnect",
  );
  assert.equal(new TextDecoder().decode(flipper.files.get("/ext/readme.txt")), editedText);
});

test("manual disconnect keeps dirty editor open and closes clean or read-only editors", async () => {
  const { window, $, flipper, getPort } = await openFilesPage({
    seed: (f) => {
      seedSampleSd(f);
      f.files.set("/ext/raw.ask.raw", new Uint8Array([0x00, 0x01, 0x02, 0x03]));
    },
  });

  // 1. Clean editor closes on disconnect
  $("connect").click();
  await until(() => !$("explorer").hidden && $("file-list").children.length > 0, "connected 1");
  const readmeRow = [...$("file-list").querySelectorAll("tr")].find((tr) =>
    tr.textContent.includes("readme.txt"),
  );
  readmeRow.querySelector(".entry-file-link").click();
  await until(() => $("editor-dialog").hasAttribute("open"), "clean editor opened");
  getPort().disconnect();
  flipper.mode = "text";
  await until(
    () => !$("empty-state").hidden && !$("editor-dialog").hasAttribute("open"),
    "clean editor closed on disconnect",
  );

  // 2. Read-only binary signal inspector closes on disconnect
  $("connect").click();
  await until(() => !$("explorer").hidden && $("file-list").children.length > 0, "connected 2");
  const rawRow = [...$("file-list").querySelectorAll("tr")].find((tr) =>
    tr.textContent.includes("raw.ask.raw"),
  );
  const inspectBtn = [...rawRow.querySelectorAll(".action-link")].find(
    (b) => b.textContent === "Inspect",
  );
  inspectBtn.click();
  await until(() => $("editor-dialog").hasAttribute("open"), "read-only inspector opened");
  getPort().disconnect();
  flipper.mode = "text";
  await until(
    () => !$("empty-state").hidden && !$("editor-dialog").hasAttribute("open"),
    "read-only editor closed on disconnect",
  );

  // 3. Manual disconnect keeps dirty editor open; discarding while disconnected restores focus to #connect
  $("connect").click();
  await until(() => !$("explorer").hidden && $("file-list").children.length > 0, "connected 3");
  const readmeRow2 = [...$("file-list").querySelectorAll("tr")].find((tr) =>
    tr.textContent.includes("readme.txt"),
  );
  readmeRow2.querySelector(".entry-file-link").click();
  await until(() => $("editor-dialog").hasAttribute("open"), "dirty editor opened");
  $("editor-textarea").value = "unsaved manual disconnect edit";
  $("editor-textarea").dispatchEvent(new window.Event("input"));

  $("disconnect").click();
  await until(
    () => !$("empty-state").hidden && !$("editor-disconnect-banner").hidden,
    "manual disconnect kept dirty editor open",
  );
  assert.equal($("editor-dialog").hasAttribute("open"), true);
  assert.equal($("editor-textarea").value, "unsaved manual disconnect edit");
  assert.equal($("editor-save").disabled, true);

  // Closing via #editor-close still prompts to discard; confirming closes and focuses #connect
  $("editor-close").click();
  assert.equal($("confirm-dialog").hasAttribute("open"), true);
  $("confirm-ok").click();
  await until(() => !$("editor-dialog").hasAttribute("open"), "discarded disconnected editor");
  assert.equal(
    window.document.activeElement,
    $("connect"),
    "focus falls back to #connect after closing disconnected editor",
  );
  assert.equal(new TextDecoder().decode(flipper.files.get("/ext/readme.txt")), "hello flipware");
});

test("Open in Pulse Plotter from dirty editor prompts Save and open, Open without saving, and Cancel", async () => {
  const rawSub = [
    "Filetype: Flipper SubGhz RAW File",
    "Version: 1",
    "Frequency: 433920000",
    "Preset: FuriHalSubGhzPresetOok650Async",
    "Protocol: RAW",
    "RAW_Data: 350 -1050 1050 -350",
  ].join("\n");
  const editedSub = rawSub.replace("350 -1050 1050 -350", "500 -1000 1000 -500");
  const unsavedSub = rawSub.replace("350 -1050 1050 -350", "700 -700 700 -700");

  const page = await openFilesPage({
    seed: (flipper) => {
      flipper.dirs.add("/ext/subghz");
      flipper.files.set("/ext/subghz/gate.sub", new TextEncoder().encode(rawSub));
    },
  });
  const { window, $, flipper } = page;
  const navigated = [];
  window.__navigateToPlotter = (url) => navigated.push(url);

  $("connect").click();
  await until(() => !$("explorer").hidden && $("file-list").children.length > 0, "connected");
  const folderBtn = [...$("file-list").querySelectorAll("button.entry-link")].find((b) =>
    b.textContent.includes("subghz"),
  );
  folderBtn.click();
  await until(() => $("file-list").textContent.includes("gate.sub"), "listed gate.sub");

  const editBtn = [...$("file-list").querySelectorAll("button.action-link")].find(
    (b) => b.textContent === "Edit",
  );
  editBtn.click();
  await until(
    () => $("editor-dialog").hasAttribute("open") && !$("waveform-open-plotter").hidden,
    "opened gate.sub editor",
  );

  // Make editor dirty
  $("editor-textarea").value = editedSub;
  $("editor-textarea").dispatchEvent(new window.Event("input"));
  assert.equal($("editor-dirty").hidden, false);

  // Clicking #waveform-open-plotter opens inline 3-choice prompt without navigating
  $("waveform-open-plotter").click();
  assert.equal($("waveform-plotter-prompt").hidden, false);
  assert.equal(navigated.length, 0);

  // 1. Cancel hides prompt, keeps dirty & beforeunload active, does not navigate
  $("waveform-plotter-cancel").click();
  assert.equal($("waveform-plotter-prompt").hidden, true);
  assert.equal(navigated.length, 0);
  const cancelUnload = new window.Event("beforeunload", { cancelable: true });
  window.dispatchEvent(cancelUnload);
  assert.equal(cancelUnload.defaultPrevented, true, "beforeunload still active after Cancel");

  // 2. Save and open aborts navigation when save fails (>512 KB limit)
  $("editor-textarea").value = "A".repeat(513 * 1024);
  $("editor-textarea").dispatchEvent(new window.Event("input"));
  $("waveform-open-plotter").click();
  assert.equal($("waveform-plotter-prompt").hidden, false);
  $("waveform-plotter-save-open").click();
  await until(() => $("editor-error").textContent.includes("512 KB"), "512 KB error shown");
  assert.equal(navigated.length, 0, "did not navigate when save failed");

  // 3. Save and open writes to Flipper first and navigates cleanly without beforeunload warning
  $("editor-textarea").value = editedSub;
  $("editor-textarea").dispatchEvent(new window.Event("input"));
  $("waveform-open-plotter").click();
  $("waveform-plotter-save-open").click();
  await until(() => navigated.length === 1, "saved and navigated to Pulse Plotter");
  assert.equal(navigated[0], "/pulse-plotter/");
  assert.equal(new TextDecoder().decode(flipper.files.get("/ext/subghz/gate.sub")), editedSub);
  const savedPayload = JSON.parse(window.sessionStorage.getItem(PLOTTER_HANDOFF_KEY));
  assert.equal(savedPayload.text, editedSub);
  const afterSaveUnload = new window.Event("beforeunload", { cancelable: true });
  window.dispatchEvent(afterSaveUnload);
  assert.equal(
    afterSaveUnload.defaultPrevented,
    false,
    "no beforeunload warning after Save and open",
  );

  // 4. Open without saving clears beforeunload dirty block and hands off unsaved text without writing to Flipper
  $("editor-textarea").value = unsavedSub;
  $("editor-textarea").dispatchEvent(new window.Event("input"));
  assert.equal($("editor-dirty").hidden, false);
  $("waveform-open-plotter").click();
  assert.equal($("waveform-plotter-prompt").hidden, false);
  $("waveform-plotter-open-unsaved").click();
  assert.equal(navigated.length, 2);
  assert.equal(navigated[1], "/pulse-plotter/");
  assert.equal(
    new TextDecoder().decode(flipper.files.get("/ext/subghz/gate.sub")),
    editedSub,
    "Flipper file unchanged on Open without saving",
  );
  const unsavedPayload = JSON.parse(window.sessionStorage.getItem(PLOTTER_HANDOFF_KEY));
  assert.equal(unsavedPayload.text, unsavedSub);
  const afterBypassUnload = new window.Event("beforeunload", { cancelable: true });
  window.dispatchEvent(afterBypassUnload);
  assert.equal(
    afterBypassUnload.defaultPrevented,
    false,
    "beforeunload cleared on explicit Open without saving",
  );
});

test("cancelling a full SD backup via #cancel-transfer-btn waits for in-flight RPC, stops cleanly, and leaves session usable", async () => {
  const { window, $, flipper } = await openFilesPage({ seed: seedSampleSd });
  $("connect").click();
  await until(() => !$("explorer").hidden && $("file-list").children.length > 0, "connected");

  // Gate the first storageReadRequest during backup so we can click Cancel mid-RPC
  let releaseRead;
  let readPaused = false;
  let readCount = 0;
  const origHandle = flipper._handle.bind(flipper);
  flipper._handle = (msg) => {
    if (msg.content === "storageReadRequest") {
      readCount++;
      if (readCount === 1) {
        readPaused = true;
        new Promise((r) => {
          releaseRead = r;
        }).then(() => origHandle(msg));
        return;
      }
    }
    return origHandle(msg);
  };

  // Start full SD backup
  $("backup-btn").click();
  await until(() => $("backup-dialog").hasAttribute("open"), "backup dialog open");
  $("backup-dialog").querySelector("button[type='submit']").click();

  await until(
    () => readPaused && !$("cancel-transfer-btn").hidden,
    "backup read paused with cancel button visible",
  );
  assert.equal($("cancel-transfer-btn").disabled, false);
  assert.equal($("disconnect").disabled, true, "Disconnect locked while transfer is active");

  // Click Cancel while RPC is in flight -> shows Cancelling… and waits for reply
  $("cancel-transfer-btn").focus();
  assert.equal(window.document.activeElement, $("cancel-transfer-btn"));
  $("cancel-transfer-btn").click();
  assert.equal($("cancel-transfer-btn").disabled, true);
  assert.equal($("cancel-transfer-btn").textContent, "Cancelling…");
  assert.match($("stage").textContent, /Cancelling/);
  assert.notEqual(
    window.document.activeElement,
    window.document.body,
    "disabling #cancel-transfer-btn must not drop focus to document.body",
  );
  assert.equal(
    window.document.activeElement,
    window.document.querySelector(".file-table-wrap"),
    "focus moves to .file-table-wrap inside #explorer during abort cleanup",
  );
  assert.equal(
    $("explorer").contains(window.document.activeElement),
    true,
    "focus stays inside #explorer during abort cleanup",
  );
  assert.equal(
    $("disconnect").disabled,
    true,
    "Disconnect stays locked until in-flight RPC replies",
  );

  // Release the in-flight RPC reply -> backup stops at next boundary without reading remaining files
  releaseRead();
  await until(
    () => $("cancel-transfer-btn").hidden && !$("disconnect").disabled,
    "backup cancelled cleanly",
  );

  assert.equal(readCount, 1, "must stop after the in-flight RPC without reading additional files");
  assert.equal($("files-status").textContent, "Transfer cancelled.");
  assert.equal(
    $("files-status").classList.contains("bad"),
    false,
    "cancelled status must not be a red error banner",
  );
  assert.equal($("disconnect").disabled, false);
  assert.equal($("backup-btn").disabled, false);
  assert.notEqual(
    window.document.activeElement,
    window.document.body,
    "focus must not drop to document.body after cancel completes",
  );
  assert.equal(
    $("explorer").contains(window.document.activeElement),
    true,
    "focus stays inside #explorer after cancel completes",
  );
  assert.notEqual(
    window.document.activeElement.disabled,
    true,
    "focused control after cancel must be enabled",
  );

  // Verify RPC session is still healthy by navigating into subghz/
  const subghzBtn = [...window.document.querySelectorAll(".entry-link")].find(
    (b) => b.textContent === "subghz/",
  );
  subghzBtn.click();
  await until(
    () => $("dropzone").textContent.endsWith("to /ext/subghz"),
    "session remains usable after cancel",
  );
});

test("transfer completion moves focus off #cancel-transfer-btn into #explorer and leaves external focus untouched", async () => {
  // 1) Transfer completes while #cancel-transfer-btn is focused -> moves focus inside #explorer
  {
    const { window, $, flipper } = await openFilesPage({ seed: seedSampleSd });
    $("connect").click();
    await until(() => !$("explorer").hidden && $("file-list").children.length > 0, "connected");

    let releaseRead;
    let readPaused = false;
    const origHandle = flipper._handle.bind(flipper);
    flipper._handle = (msg) => {
      if (msg.content === "storageReadRequest" && !readPaused) {
        readPaused = true;
        new Promise((r) => {
          releaseRead = r;
        }).then(() => origHandle(msg));
        return;
      }
      return origHandle(msg);
    };

    $("backup-btn").focus();
    $("backup-btn").click();
    await until(() => $("backup-dialog").hasAttribute("open"), "backup dialog open");
    $("backup-dialog").querySelector("button[type='submit']").click();

    await until(
      () => readPaused && !$("cancel-transfer-btn").hidden,
      "backup paused with cancel visible",
    );
    $("cancel-transfer-btn").focus();
    assert.equal(window.document.activeElement, $("cancel-transfer-btn"));

    releaseRead();
    await until(
      () => $("progress").hidden && !$("disconnect").disabled,
      "backup completed cleanly",
    );

    assert.notEqual(
      window.document.activeElement,
      window.document.body,
      "hiding #progress on completion must not drop focus to document.body",
    );
    assert.equal(
      $("explorer").contains(window.document.activeElement),
      true,
      "focus remains on an element inside #explorer after transfer completes",
    );
    assert.notEqual(
      window.document.activeElement.disabled,
      true,
      "focused control after transfer completion must be enabled",
    );
  }

  // 2) Focus elsewhere (outside #progress and #explorer) is not stolen on cancel or completion
  {
    const { window, $, flipper } = await openFilesPage({ seed: seedSampleSd });
    $("connect").click();
    await until(() => !$("explorer").hidden && $("file-list").children.length > 0, "connected");

    let releaseRead;
    let readPaused = false;
    const origHandle = flipper._handle.bind(flipper);
    flipper._handle = (msg) => {
      if (msg.content === "storageReadRequest" && !readPaused) {
        readPaused = true;
        new Promise((r) => {
          releaseRead = r;
        }).then(() => origHandle(msg));
        return;
      }
      return origHandle(msg);
    };

    $("backup-btn").click();
    await until(() => $("backup-dialog").hasAttribute("open"), "backup dialog open");
    $("backup-dialog").querySelector("button[type='submit']").click();

    await until(
      () => readPaused && !$("cancel-transfer-btn").hidden,
      "backup paused with cancel visible",
    );

    const logDetails = window.document.querySelector("details.log");
    logDetails.open = true;
    const copyLogBtn = $("copy-log");
    copyLogBtn.focus();
    assert.equal(window.document.activeElement, copyLogBtn);

    releaseRead();
    await until(
      () => $("progress").hidden && !$("disconnect").disabled,
      "backup completed while focus was on #copy-log",
    );

    assert.equal(
      window.document.activeElement,
      copyLogBtn,
      "focus outside #progress must remain untouched when #progress hides",
    );
  }
});

test("clicking Cancel during deleteSelected stops remaining deletes, refreshes directory, and reports partial count", async () => {
  const { window, $, flipper } = await openFilesPage({
    seed: (f) => {
      f.files.set("/ext/a.txt", new TextEncoder().encode("a"));
      f.files.set("/ext/b.txt", new TextEncoder().encode("b"));
      f.files.set("/ext/c.txt", new TextEncoder().encode("c"));
    },
  });
  $("connect").click();
  await until(() => !$("explorer").hidden && $("file-list").children.length === 3, "connected");

  // Select all 3 files
  $("select-all").checked = true;
  $("select-all").dispatchEvent(new window.Event("change"));

  let releaseFirstDelete;
  let deleteCount = 0;
  const origHandle = flipper._handle.bind(flipper);
  flipper._handle = (msg) => {
    if (msg.content === "storageDeleteRequest") {
      deleteCount++;
      if (deleteCount === 1) {
        new Promise((r) => {
          releaseFirstDelete = r;
        }).then(() => origHandle(msg));
        return;
      }
    }
    return origHandle(msg);
  };

  $("delete-selected-btn").click();
  await until(() => $("confirm-dialog").hasAttribute("open"), "confirm dialog open");
  $("confirm-ok").click();

  await until(
    () => Boolean(releaseFirstDelete) && !$("cancel-transfer-btn").hidden,
    "first delete paused with cancel button visible",
  );

  $("cancel-transfer-btn").click();
  assert.equal($("cancel-transfer-btn").disabled, true);
  assert.match($("stage").textContent, /Cancelling/);

  releaseFirstDelete();
  await until(
    () => $("cancel-transfer-btn").hidden && !$("disconnect").disabled,
    "batch delete cancelled cleanly",
  );

  assert.equal(deleteCount, 1, "remaining delete RPC calls must not run after Cancel");
  assert.equal(flipper.files.size, 2, "only 1 of 3 files should be deleted on Flipper");
  assert.equal(
    $("file-list").children.length,
    2,
    "directory listing refreshed after partial delete",
  );
  assert.equal($("files-status").textContent, "Cancelled after deleting 1 of 3 items.");
  assert.equal($("files-status").classList.contains("bad"), false);
});

test("clicking Cancel during uploadEntries stops remaining uploads, cleans up temp archive, and reports partial count", async () => {
  const makeFakeFile = (name, bytes) => ({
    name,
    size: bytes.length,
    arrayBuffer: async () =>
      bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.byteLength),
  });

  // 1) Tar-archive upload (>= 3 items on /ext): cancel mid-writeFile cleans up /ext/.flipware-upload.tgz
  {
    const { window, $, flipper } = await openFilesPage();
    $("connect").click();
    await until(() => !$("explorer").hidden, "connected");

    const origHandle = flipper._handle.bind(flipper);
    const origWrite = flipper.write.bind(flipper);
    let tarExtractCalled = false;
    let releaseBatch;
    let pausedWrite = false;
    flipper._handle = (msg) => {
      if (msg.content === "storageTarExtractRequest") tarExtractCalled = true;
      return origHandle(msg);
    };
    flipper.write = async (chunk) => {
      await origWrite(chunk);
      if (!pausedWrite && flipper.writing?.path === "/ext/.flipware-ext-upload.tgz") {
        pausedWrite = true;
        await new Promise((r) => {
          releaseBatch = r;
        });
      }
    };

    // 4 pseudo-random incompressible files (>= TAR_UPLOAD_MIN_ITEMS) so the .tgz exceeds 8192 bytes
    const mkFile = (name, seedByte) => {
      const buf = new Uint8Array(4000);
      let x = seedByte;
      for (let i = 0; i < buf.length; i++) {
        x = (x * 1664525 + 1013904223) >>> 0;
        buf[i] = (x >>> 24) & 255;
      }
      return makeFakeFile(name, buf);
    };
    const input = $("upload-input");
    Object.defineProperty(input, "files", {
      value: [mkFile("f1.bin", 1), mkFile("f2.bin", 2), mkFile("f3.bin", 3), mkFile("f4.bin", 4)],
      configurable: true,
    });
    input.dispatchEvent(new window.Event("change"));

    await until(
      () => Boolean(releaseBatch) && !$("cancel-transfer-btn").hidden,
      "tar upload paused with cancel button visible",
    );
    $("cancel-transfer-btn").click();
    releaseBatch();

    await until(
      () => $("cancel-transfer-btn").hidden && !$("disconnect").disabled,
      "tar upload cancelled cleanly",
    );
    assert.equal(tarExtractCalled, false, "tarExtract must not run after cancelling upload");
    assert.equal(
      flipper.files.has("/ext/.flipware-ext-upload.tgz"),
      false,
      "temporary upload archive must be cleaned up on /ext",
    );
    assert.equal($("files-status").textContent, "Transfer cancelled.");
  }

  // 2) Sequential upload (2 files, below TAR_UPLOAD_MIN_ITEMS): cancel after 1st file stops 2nd & refreshes
  {
    const { window, $, flipper } = await openFilesPage();
    $("connect").click();
    await until(() => !$("explorer").hidden, "connected");

    const origHandle = flipper._handle.bind(flipper);
    let releaseFirstWrite;
    const writtenPaths = new Set();
    flipper._handle = (msg) => {
      if (msg.content === "storageWriteRequest") {
        writtenPaths.add(msg.storageWriteRequest.path);
        if (msg.storageWriteRequest.path === "/ext/one.txt" && !msg.hasNext) {
          new Promise((r) => {
            releaseFirstWrite = r;
          }).then(() => origHandle(msg));
          return;
        }
      }
      return origHandle(msg);
    };

    const input = $("upload-input");
    Object.defineProperty(input, "files", {
      value: [
        makeFakeFile("one.txt", new TextEncoder().encode("first")),
        makeFakeFile("two.txt", new TextEncoder().encode("second")),
      ],
      configurable: true,
    });
    input.dispatchEvent(new window.Event("change"));

    await until(
      () => Boolean(releaseFirstWrite) && !$("cancel-transfer-btn").hidden,
      "first sequential upload paused",
    );
    $("cancel-transfer-btn").click();
    releaseFirstWrite();

    await until(
      () => $("cancel-transfer-btn").hidden && !$("disconnect").disabled,
      "sequential upload cancelled cleanly",
    );
    assert.equal(writtenPaths.has("/ext/one.txt"), true);
    assert.equal(writtenPaths.has("/ext/two.txt"), false, "second file must not be uploaded");
    assert.equal(flipper.files.has("/ext/one.txt"), true);
    assert.equal(flipper.files.has("/ext/two.txt"), false);
    assert.equal($("files-status").textContent, "Cancelled after uploading 1 of 2 files.");
    assert.equal(
      $("file-list").children.length,
      1,
      "directory listing refreshed after partial upload",
    );
  }
});

test("clicking Cancel during submitRestore stops restore, cleans up temp archive, and hides cancel during tarExtract", async () => {
  // Build an incompressible .tgz archive > 8192 bytes so writeFile takes multiple batches
  const bigBuf = new Uint8Array(12000);
  let x = 42;
  for (let i = 0; i < bigBuf.length; i++) {
    x = (x * 1664525 + 1013904223) >>> 0;
    bigBuf[i] = (x >>> 24) & 255;
  }
  const archiveBytes = await createTgz([{ name: "restored.bin", type: "file", data: bigBuf }]);
  const makeArchiveFile = () => ({
    name: "backup.tgz",
    size: archiveBytes.length,
    arrayBuffer: async () =>
      archiveBytes.buffer.slice(
        archiveBytes.byteOffset,
        archiveBytes.byteOffset + archiveBytes.byteLength,
      ),
  });

  // 1) Cancel mid-upload during /ext tar restore -> cleans up /ext/.flipware-restore.tgz and skips tarExtract
  {
    const { window, $, flipper } = await openFilesPage();
    $("connect").click();
    await until(() => !$("explorer").hidden, "connected");

    const origHandle = flipper._handle.bind(flipper);
    const origWrite = flipper.write.bind(flipper);
    let tarExtractCalled = false;
    let releaseBatch;
    let pausedWrite = false;
    flipper._handle = (msg) => {
      if (msg.content === "storageTarExtractRequest") tarExtractCalled = true;
      return origHandle(msg);
    };
    flipper.write = async (chunk) => {
      await origWrite(chunk);
      if (!pausedWrite && flipper.writing?.path === "/ext/.flipware-ext-restore.tgz") {
        pausedWrite = true;
        await new Promise((r) => {
          releaseBatch = r;
        });
      }
    };

    $("restore-btn").click();
    await until(() => $("restore-dialog").hasAttribute("open"), "restore dialog open");
    const input = $("restore-input");
    Object.defineProperty(input, "files", {
      value: [makeArchiveFile()],
      configurable: true,
    });
    input.dispatchEvent(new window.Event("change"));
    await until(() => !$("restore-start").disabled, "restore ready");
    $("restore-form").dispatchEvent(new window.Event("submit", { cancelable: true }));
    await until(() => $("confirm-dialog").hasAttribute("open"), "confirm restore open");
    $("confirm-ok").click();

    await until(
      () => Boolean(releaseBatch) && !$("cancel-transfer-btn").hidden,
      "restore upload paused with cancel visible",
    );
    $("cancel-transfer-btn").click();
    releaseBatch();

    await until(
      () => $("cancel-transfer-btn").hidden && !$("disconnect").disabled,
      "restore cancelled cleanly",
    );
    assert.equal(tarExtractCalled, false, "tarExtract must not run after cancel");
    assert.equal(
      flipper.files.has("/ext/.flipware-ext-restore.tgz"),
      false,
      "temporary restore archive must be cleaned up on /ext",
    );
    assert.equal($("files-status").textContent, "Transfer cancelled.");
  }

  // 2) Cancel button is hidden once /ext restore enters non-interruptible tarExtract phase
  {
    const { window, $, flipper } = await openFilesPage();
    $("connect").click();
    await until(() => !$("explorer").hidden, "connected");

    const origHandle = flipper._handle.bind(flipper);
    const origWrite = flipper.write.bind(flipper);
    let releaseBatch;
    let pausedWrite = false;
    let releaseExtract;
    flipper._handle = (msg) => {
      if (msg.content === "storageTarExtractRequest") {
        new Promise((r) => {
          releaseExtract = r;
        }).then(() => origHandle(msg));
        return;
      }
      return origHandle(msg);
    };
    flipper.write = async (chunk) => {
      await origWrite(chunk);
      if (!pausedWrite && flipper.writing?.path === "/ext/.flipware-ext-restore.tgz") {
        pausedWrite = true;
        await new Promise((r) => {
          releaseBatch = r;
        });
      }
    };

    $("restore-btn").click();
    await until(() => $("restore-dialog").hasAttribute("open"), "restore dialog open");
    const input = $("restore-input");
    Object.defineProperty(input, "files", {
      value: [makeArchiveFile()],
      configurable: true,
    });
    input.dispatchEvent(new window.Event("change"));
    await until(() => !$("restore-start").disabled, "restore ready");
    $("restore-form").dispatchEvent(new window.Event("submit", { cancelable: true }));
    await until(() => $("confirm-dialog").hasAttribute("open"), "confirm restore open");
    $("confirm-ok").click();

    await until(
      () => Boolean(releaseBatch) && !$("cancel-transfer-btn").hidden,
      "restore upload paused with cancel visible",
    );
    $("cancel-transfer-btn").focus();
    assert.equal(window.document.activeElement, $("cancel-transfer-btn"));
    releaseBatch();

    await until(() => Boolean(releaseExtract), "entered tarExtract phase");
    assert.equal(
      $("cancel-transfer-btn").hidden,
      true,
      "#cancel-transfer-btn must be hidden during non-interruptible tarExtract",
    );
    assert.notEqual(
      window.document.activeElement,
      window.document.body,
      "hiding #cancel-transfer-btn for tarExtract must not drop focus to document.body",
    );
    assert.equal(
      window.document.activeElement,
      window.document.querySelector(".file-table-wrap"),
      "focus moves to .file-table-wrap inside #explorer when tarExtract locks Cancel",
    );
    assert.equal(
      $("explorer").contains(window.document.activeElement),
      true,
      "focus stays inside #explorer during tarExtract",
    );
    releaseExtract();
    await until(() => !$("disconnect").disabled, "restore finished");
    assert.equal(flipper.files.has("/ext/restored.bin"), true);
    assert.notEqual(
      window.document.activeElement,
      window.document.body,
      "focus must not drop to document.body after restore finishes",
    );
    assert.equal(
      $("explorer").contains(window.document.activeElement),
      true,
      "focus stays inside #explorer after restore finishes",
    );
  }
});

test("#cancel-transfer-btn stays hidden during non-cancellable operations (launchApp, saveEditor, submitMkdir, submitRename, deleteEntry, refreshCurrentDirectory)", async () => {
  const { window, $, flipper } = await openFilesPage({
    seed: (f) => {
      f.files.set("/ext/demo.fap", new Uint8Array([0x7f, 0x45, 0x4c, 0x46]));
      f.files.set("/ext/note.txt", new TextEncoder().encode("hello"));
      f.files.set("/ext/trash.txt", new TextEncoder().encode("bye"));
    },
  });
  $("connect").click();
  await until(() => !$("explorer").hidden && $("file-list").children.length === 3, "connected");

  const origHandle = flipper._handle.bind(flipper);
  let gateType = null;
  let releaseGate = null;
  flipper._handle = (msg) => {
    if (gateType && msg.content === gateType) {
      gateType = null;
      new Promise((r) => {
        releaseGate = r;
      }).then(() => origHandle(msg));
      return;
    }
    return origHandle(msg);
  };

  const waitGateAndAssertHidden = async (label) => {
    await until(() => Boolean(releaseGate), `${label} RPC paused`);
    assert.equal(
      $("cancel-transfer-btn").hidden,
      true,
      `#cancel-transfer-btn must stay hidden during ${label}`,
    );
    const r = releaseGate;
    releaseGate = null;
    r();
    await until(() => !$("disconnect").disabled, `${label} finished`);
  };

  // 1. launchApp (.fap row has "Open" action)
  gateType = "appStartRequest";
  const fapRow = [...$("file-list").querySelectorAll("tr")].find((tr) =>
    tr.textContent.includes("demo.fap"),
  );
  const launchBtn = [...fapRow.querySelectorAll("button")].find((b) => b.textContent === "Open");
  launchBtn.click();
  await waitGateAndAssertHidden("launchApp");
  if ($("live-screen-dialog")?.hasAttribute("open")) {
    $("live-screen-dialog").querySelector(".live-modal-close")?.click();
  }

  // 2. saveEditor
  const noteRow = [...$("file-list").querySelectorAll("tr")].find((tr) =>
    tr.textContent.includes("note.txt"),
  );
  const editBtn = [...noteRow.querySelectorAll("button")].find((b) => b.textContent === "Edit");
  editBtn.click();
  await until(() => $("editor-dialog").hasAttribute("open"), "editor open");
  $("editor-textarea").value = "hello updated";
  gateType = "storageWriteRequest";
  $("editor-save").click();
  await waitGateAndAssertHidden("saveEditor");

  // 3. submitMkdir
  $("mkdir-btn").click();
  await until(() => $("mkdir-dialog").hasAttribute("open"), "mkdir dialog open");
  $("mkdir-name").value = "newdir";
  gateType = "storageMkdirRequest";
  $("mkdir-form").dispatchEvent(new window.Event("submit", { cancelable: true }));
  await waitGateAndAssertHidden("submitMkdir");

  // 4. submitRename
  const renameRow = [...$("file-list").querySelectorAll("tr")].find((tr) =>
    tr.textContent.includes("note.txt"),
  );
  const rnBtn = [...renameRow.querySelectorAll("button")].find((b) => b.textContent === "Rename");
  rnBtn.click();
  await until(() => $("rename-dialog").hasAttribute("open"), "rename dialog open");
  $("rename-name").value = "note2.txt";
  gateType = "storageRenameRequest";
  $("rename-form").dispatchEvent(new window.Event("submit", { cancelable: true }));
  await waitGateAndAssertHidden("submitRename");

  // 5. deleteEntry
  const delRow = [...$("file-list").querySelectorAll("tr")].find((tr) =>
    tr.textContent.includes("trash.txt"),
  );
  [...delRow.querySelectorAll("button")].find((b) => b.textContent === "Delete").click();
  await until(() => $("confirm-dialog").hasAttribute("open"), "delete confirm open");
  gateType = "storageDeleteRequest";
  $("confirm-ok").click();
  await waitGateAndAssertHidden("deleteEntry");

  // 6. refreshCurrentDirectory
  gateType = "storageListRequest";
  $("refresh-btn").click();
  await waitGateAndAssertHidden("refreshCurrentDirectory");
});

test("binary RIFL .ask.raw previews inline and hands off base64 to Pulse Plotter while non-RIFL binary is still rejected", async () => {
  const encodeVarint = (value) => {
    const out = [];
    let v = value >>> 0;
    while (v >= 0x80) {
      out.push((v & 0x7f) | 0x80);
      v >>>= 7;
    }
    out.push(v);
    return out;
  };
  const payload = [
    // Pairs are (pulse, period): 350 high / 1050 low, then 1050 high / 350 low
    ...encodeVarint(350),
    ...encodeVarint(1400),
    ...encodeVarint(1050),
    ...encodeVarint(1400),
  ];
  const riflBytes = new Uint8Array(20 + 4 + payload.length);
  const view = new DataView(riflBytes.buffer);
  view.setUint32(0, 0x4c464952, true); // RIFL
  view.setUint32(4, 1, true);
  view.setFloat32(8, 125000, true);
  view.setFloat32(12, 0.5, true);
  view.setUint32(16, 512, true);
  view.setUint32(20, payload.length, true);
  riflBytes.set(payload, 24);

  const nonRiflBytes = new Uint8Array([0x01, 0x00, 0x02, 0x03]);
  const navigated = [];

  const page = await openFilesPage({
    seed: (f) => {
      f.files.set("/ext/card.ask.raw", riflBytes);
      f.files.set("/ext/junk.ask.raw", nonRiflBytes);
    },
  });
  page.window.__navigateToPlotter = (url) => navigated.push(url);

  const { $, window } = page;
  $("connect").click();
  await until(() => !$("explorer").hidden && $("file-list").children.length === 2, "connected");

  const rowFor = (name) =>
    [...$("file-list").querySelectorAll("tr")].find((tr) => tr.textContent.includes(name));
  const actionBtn = (row, label) =>
    [...row.querySelectorAll("button.action-link")].find((b) => b.textContent === label);

  // 1. Row action "Open in Pulse Plotter" on binary RIFL encodes base64 and navigates
  actionBtn(rowFor("card.ask.raw"), "Open in Pulse Plotter").click();
  await until(() => navigated.length === 1, "navigated to /pulse-plotter/ for RIFL row");
  assert.equal(navigated[0], "/pulse-plotter/");
  const rowPayload = JSON.parse(window.sessionStorage.getItem(PLOTTER_HANDOFF_KEY));
  assert.equal(rowPayload.filename, "card.ask.raw");
  assert.equal(rowPayload.path, "/ext/card.ask.raw");
  assert.equal(rowPayload.encoding, "base64");
  assert.deepEqual(new Uint8Array(Buffer.from(rowPayload.base64, "base64")), riflBytes);
  window.sessionStorage.removeItem(PLOTTER_HANDOFF_KEY);
  await until(() => !$("refresh-btn").disabled, "idle after the handoff");

  // 2. Row action "Open in Pulse Plotter" on non-RIFL binary still rejects with NUL-byte error
  actionBtn(rowFor("junk.ask.raw"), "Open in Pulse Plotter").click();
  await until(
    () => $("files-status").textContent.includes("binary file detected"),
    "non-RIFL binary rejected from Pulse Plotter handoff",
  );
  assert.equal(navigated.length, 1);
  await until(() => !$("refresh-btn").disabled, "idle after the rejected handoff");

  // 3. Inspecting binary RIFL renders waveform with hidden text editor and hands off via #waveform-open-plotter
  actionBtn(rowFor("card.ask.raw"), "Inspect").click();
  await until(
    () => $("editor-dialog").hasAttribute("open") && !$("editor-waveform-section").hidden,
    "RIFL inspect dialog opened with waveform",
  );
  assert.equal($("editor-code-wrap").hidden, true, "text editor stays hidden for binary RIFL");
  assert.match($("editor-meta").textContent, /Binary RIFL/);
  assert.match($("waveform-meta").textContent, /ASK RAW · RIFL · 125 kHz · 50% duty · 4 pulses/);
  assert.equal($("waveform-open-plotter").hidden, false);

  $("waveform-open-plotter").click();
  assert.equal(navigated.length, 2);
  const editorPayload = JSON.parse(window.sessionStorage.getItem(PLOTTER_HANDOFF_KEY));
  assert.equal(editorPayload.encoding, "base64");
  assert.deepEqual(new Uint8Array(Buffer.from(editorPayload.base64, "base64")), riflBytes);
  window.sessionStorage.removeItem(PLOTTER_HANDOFF_KEY);

  // 4. Graceful fallback if sessionStorage quota rejects the base64 handoff
  const origStorageDesc = Object.getOwnPropertyDescriptor(window, "sessionStorage");
  Object.defineProperty(window, "sessionStorage", {
    configurable: true,
    value: {
      setItem() {
        throw new Error("QuotaExceededError");
      },
      getItem: () => null,
      removeItem: () => {},
    },
  });
  try {
    $("waveform-open-plotter").click();
    assert.equal(navigated.length, 2, "must not navigate when sessionStorage fails");
    assert.match($("editor-error").textContent, /QuotaExceededError/);
  } finally {
    if (origStorageDesc) Object.defineProperty(window, "sessionStorage", origStorageDesc);
  }
});

test("/files/ #confirm-dialog focuses Cancel, traps Tab/Shift+Tab, and dismisses on Escape and backdrop click", async () => {
  const { window, $, flipper } = await openFilesPage({ seed: seedSampleSd });
  const doc = window.document;
  $("connect").click();
  await until(() => !$("explorer").hidden && $("file-list").textContent.includes("readme.txt"));

  const readmeRow = [...$("file-list").querySelectorAll("tr")].find((tr) =>
    tr.textContent.includes("readme.txt"),
  );
  const deleteBtn = [...readmeRow.querySelectorAll(".action-link")].find(
    (b) => b.textContent === "Delete",
  );
  assert.ok(deleteBtn, "readme.txt has Delete action");

  // 1. Open via trigger -> focuses Cancel, wraps Shift+Tab / Tab, Escape closes & restores focus
  deleteBtn.focus();
  deleteBtn.click();
  assert.equal($("confirm-dialog").hasAttribute("open"), true);
  assert.equal(doc.activeElement, $("confirm-cancel"), "Cancel receives initial focus");

  const shiftTab = new window.KeyboardEvent("keydown", {
    key: "Tab",
    shiftKey: true,
    bubbles: true,
    cancelable: true,
  });
  $("confirm-dialog").dispatchEvent(shiftTab);
  assert.equal(shiftTab.defaultPrevented, true);
  assert.equal(doc.activeElement, $("confirm-ok"), "Shift+Tab wraps from Cancel to OK");

  const fwdTab = new window.KeyboardEvent("keydown", {
    key: "Tab",
    bubbles: true,
    cancelable: true,
  });
  $("confirm-dialog").dispatchEvent(fwdTab);
  assert.equal(fwdTab.defaultPrevented, true);
  assert.equal(doc.activeElement, $("confirm-cancel"), "Tab wraps from OK to Cancel");

  const esc = new window.KeyboardEvent("keydown", {
    key: "Escape",
    bubbles: true,
    cancelable: true,
  });
  $("confirm-dialog").dispatchEvent(esc);
  assert.equal($("confirm-dialog").hasAttribute("open"), false);
  assert.equal(doc.activeElement, deleteBtn, "focus restored to Delete trigger on Escape");
  assert.equal(flipper.files.has("/ext/readme.txt"), true, "file not deleted on Escape");

  // 2. Backdrop click dismisses and restores focus
  deleteBtn.focus();
  deleteBtn.click();
  assert.equal($("confirm-dialog").hasAttribute("open"), true);
  $("confirm-dialog").dispatchEvent(new window.MouseEvent("click", { bubbles: true }));
  assert.equal($("confirm-dialog").hasAttribute("open"), false);
  assert.equal(doc.activeElement, deleteBtn, "focus restored to Delete trigger on backdrop click");
  assert.equal(flipper.files.has("/ext/readme.txt"), true, "file not deleted on backdrop click");
});

test("editor disconnect banner uses named region role and announces unexpected disconnect inside modal assertive live region", async () => {
  const { window, $, flipper, getPort } = await openFilesPage({ seed: seedSampleSd });

  const banner = $("editor-disconnect-banner");
  assert.equal(banner.getAttribute("role"), "region");
  assert.equal(banner.getAttribute("aria-labelledby"), "editor-disconnect-title");
  assert.equal($("editor-disconnect-title").textContent.trim(), "Flipper disconnected");
  for (const id of ["editor-download-copy", "editor-copy-text", "editor-reconnect"]) {
    assert.equal(
      $(id).closest('[role="alert"]'),
      null,
      `#${id} must not be nested inside a role="alert" container`,
    );
  }

  $("connect").click();
  await until(() => !$("explorer").hidden && $("file-list").children.length > 0, "connected");

  const readmeRow = [...$("file-list").querySelectorAll("tr")].find((tr) =>
    tr.textContent.includes("readme.txt"),
  );
  readmeRow.querySelector(".entry-file-link").click();
  await until(() => $("editor-dialog").hasAttribute("open"), "editor opened");

  const dialog = $("editor-dialog");
  const modalAssertive = dialog.querySelector(':scope > [data-a11y-announce="assertive"]');
  assert.ok(modalAssertive, "modal assertive live region is pre-mounted inside #editor-dialog");
  assert.equal(modalAssertive.textContent, "");

  $("editor-textarea").value = "unsaved edits for disconnect announcement";
  $("editor-textarea").dispatchEvent(new window.Event("input"));

  const mutations = [];
  const observer = new window.MutationObserver(() => {
    mutations.push(modalAssertive.textContent);
  });
  observer.observe(modalAssertive, { childList: true, characterData: true, subtree: true });

  // Unexpected USB disconnect announces once in the modal assertive region
  getPort().disconnect();
  flipper.mode = "text";
  await until(
    () => !banner.hidden && modalAssertive.textContent.length > 0,
    "disconnect banner shown and announced inside modal",
  );
  assert.match(modalAssertive.textContent, /Flipper disconnected/i);
  const firstCount = mutations.filter((t) => t.trim().length > 0).length;
  assert.equal(firstCount, 1, "disconnect must be announced once per transition");

  // Reconnect and trigger a second unexpected disconnect -> re-announces inside modal
  $("editor-reconnect").click();
  await until(() => banner.hidden && !$("editor-save").disabled, "reconnected from editor");
  getPort().disconnect();
  flipper.mode = "text";
  await until(() => !banner.hidden, "second disconnect banner shown");
  await new Promise((r) => setTimeout(r, 20));
  assert.match(modalAssertive.textContent, /Flipper disconnected/i);
  assert.ok(
    mutations.filter((t) => t.trim().length > 0).length >= 2,
    "subsequent disconnect transition re-announces inside modal",
  );

  observer.disconnect();
});

test("failed reconnect inside editor writes clean text to #editor-error and renders separate Troubleshooting FAQ link", async () => {
  const { window, $, flipper, getPort } = await openFilesPage({ seed: seedSampleSd });
  const origRequestPort = globalThis.navigator.serial.requestPort;
  const copiedTexts = [];
  globalThis.navigator.clipboard = {
    writeText: async (text) => {
      copiedTexts.push(text);
    },
  };

  $("connect").click();
  await until(() => !$("explorer").hidden && $("file-list").children.length > 0, "connected");

  const readmeRow = [...$("file-list").querySelectorAll("tr")].find((tr) =>
    tr.textContent.includes("readme.txt"),
  );
  readmeRow.querySelector(".entry-file-link").click();
  await until(() => $("editor-dialog").hasAttribute("open"), "editor opened");

  $("editor-textarea").value = "unsaved edits for reconnect error test";
  $("editor-textarea").dispatchEvent(new window.Event("input"));

  getPort().disconnect();
  flipper.mode = "text";
  await until(() => !$("editor-disconnect-banner").hidden, "disconnect banner shown");

  // Simulate failed reconnect (device busy / port open failure)
  globalThis.navigator.serial.requestPort = async () => ({
    getInfo: () => USB_FILTER,
    async open() {
      const err = new Error("Failed to open serial port.");
      err.name = "NetworkError";
      throw err;
    },
    async close() {},
  });

  $("editor-reconnect").click();
  await until(() => $("editor-error").textContent.length > 0, "editor-error populated");

  const errEl = $("editor-error");
  const actionsEl = $("editor-error-actions");
  assert.equal(errEl.getAttribute("role"), "alert");
  assert.equal(
    errEl.querySelectorAll("button, a").length,
    0,
    "#editor-error must not contain interactive buttons or links",
  );
  assert.equal(
    errEl.textContent.includes("Retry"),
    false,
    "#editor-error must not have flattened Retry label",
  );
  assert.equal(
    errEl.textContent.includes("Troubleshooting FAQ"),
    false,
    "#editor-error must not have flattened Troubleshooting FAQ label",
  );

  assert.equal(actionsEl.hidden, false, "#editor-error-actions shown on reconnect failure");
  assert.equal(
    actionsEl.closest('[role="alert"]'),
    null,
    "#editor-error-actions must sit outside role=alert",
  );
  const faqLink = actionsEl.querySelector("a");
  assert.ok(faqLink, "Troubleshooting FAQ link rendered in #editor-error-actions");
  assert.equal(faqLink.textContent, "Troubleshooting FAQ");
  assert.equal(faqLink.getAttribute("href"), "/faq/#no-answer");

  // Download copy clears both #editor-error and #editor-error-actions
  $("editor-download-copy").click();
  assert.equal(errEl.textContent, "");
  assert.equal(actionsEl.hidden, true);
  assert.equal(actionsEl.querySelector("a"), null);

  // Trigger reconnect failure again, then verify Copy text clears both
  $("editor-reconnect").click();
  await until(() => errEl.textContent.length > 0 && !actionsEl.hidden, "second reconnect error");
  $("editor-copy-text").click();
  await until(() => copiedTexts.length === 1, "copied editor text");
  assert.equal(errEl.textContent, "");
  assert.equal(actionsEl.hidden, true);

  // Trigger reconnect failure again, then verify successful reconnect clears both
  $("editor-reconnect").click();
  await until(() => errEl.textContent.length > 0 && !actionsEl.hidden, "third reconnect error");
  globalThis.navigator.serial.requestPort = origRequestPort;
  $("editor-reconnect").click();
  await until(
    () => $("editor-disconnect-banner").hidden && !$("editor-save").disabled,
    "reconnected successfully",
  );
  assert.equal(errEl.textContent, "");
  assert.equal(actionsEl.hidden, true);
  assert.equal(actionsEl.querySelector("a"), null);

  // Disconnect and fail reconnect once more, then verify closing editor clears both
  getPort().disconnect();
  flipper.mode = "text";
  await until(() => !$("editor-disconnect-banner").hidden, "disconnected again");
  globalThis.navigator.serial.requestPort = async () => {
    throw new Error("USB chooser failed");
  };
  $("editor-reconnect").click();
  await until(() => errEl.textContent.length > 0 && !actionsEl.hidden, "fourth reconnect error");

  $("editor-close").click();
  assert.equal($("confirm-dialog").hasAttribute("open"), true);
  $("confirm-ok").click();
  await until(() => !$("editor-dialog").hasAttribute("open"), "editor closed");
  assert.equal(errEl.textContent, "");
  assert.equal(actionsEl.hidden, true);
  assert.equal(actionsEl.querySelector("a"), null);
});

test("editor-copy-text sets editor-error when navigator.clipboard.writeText rejects or clipboard is absent", async () => {
  const { window, $ } = await openFilesPage({ seed: seedSampleSd });
  const prevClipboard = globalThis.navigator.clipboard;
  let execCommandCalls = 0;
  window.document.execCommand = () => {
    execCommandCalls++;
    return true;
  };

  try {
    $("connect").click();
    await until(() => !$("explorer").hidden && $("file-list").children.length > 0, "connected");

    const readmeRow = [...$("file-list").querySelectorAll("tr")].find((tr) =>
      tr.textContent.includes("readme.txt"),
    );
    readmeRow.querySelector(".entry-file-link").click();
    await until(() => $("editor-dialog").hasAttribute("open"), "editor opened");

    // 1. writeText rejects -> clears editor-status, sets editor-error, never calls execCommand
    $("editor-download-copy").click();
    assert.match($("editor-status").textContent, /Downloaded local copy as readme\.txt/);

    let rejectCalled = false;
    globalThis.navigator.clipboard = {
      writeText: async () => {
        rejectCalled = true;
        throw new Error("NotAllowedError");
      },
    };
    $("editor-copy-text").click();
    await until(
      () => rejectCalled && $("editor-error").textContent.includes("Download copy"),
      "editor-error set when writeText rejects",
    );
    assert.equal($("editor-status").textContent, "");
    assert.equal(
      $("editor-error").textContent,
      "Could not copy text to clipboard. Use Download copy instead.",
    );
    assert.equal($("editor-error").classList.contains("bad"), true);
    assert.equal(execCommandCalls, 0, "must not fall back to deprecated document.execCommand");

    // 2. navigator.clipboard absent -> clears editor-status, sets editor-error, never calls execCommand
    $("editor-download-copy").click();
    assert.match($("editor-status").textContent, /Downloaded local copy as readme\.txt/);

    globalThis.navigator.clipboard = undefined;
    $("editor-copy-text").click();
    await until(
      () => $("editor-error").textContent.includes("Download copy"),
      "editor-error set when clipboard is absent",
    );
    assert.equal($("editor-status").textContent, "");
    assert.equal(
      $("editor-error").textContent,
      "Could not copy text to clipboard. Use Download copy instead.",
    );
    assert.equal($("editor-error").classList.contains("bad"), true);
    assert.equal(execCommandCalls, 0, "must not fall back to deprecated document.execCommand");
  } finally {
    globalThis.navigator.clipboard = prevClipboard;
  }
});

test("cancelling partway through a file deletes the truncated copy and says so", async () => {
  const { window, $, flipper } = await openFilesPage();
  $("connect").click();
  await until(() => !$("explorer").hidden, "connected");

  const origWrite = flipper.write.bind(flipper);
  let release;
  let paused = false;
  flipper.write = async (chunk) => {
    await origWrite(chunk);
    if (!paused && flipper.writing?.path === "/ext/big.bin") {
      paused = true;
      await new Promise((r) => {
        release = r;
      });
    }
  };

  const bytes = new Uint8Array(64 * 1024).fill(7);
  const input = $("upload-input");
  Object.defineProperty(input, "files", {
    value: [{ name: "big.bin", size: bytes.length, arrayBuffer: async () => bytes.buffer }],
    configurable: true,
  });
  input.dispatchEvent(new window.Event("change"));
  await until(() => Boolean(release) && !$("cancel-transfer-btn").hidden, "upload paused mid-file");
  $("cancel-transfer-btn").click();
  release();
  await until(
    () => $("cancel-transfer-btn").hidden && !$("disconnect").disabled,
    "upload cancelled cleanly",
  );

  assert.equal(flipper.files.has("/ext/big.bin"), false, "no truncated file is left behind");
  assert.equal(
    $("files-status").textContent,
    'Transfer cancelled. Deleted the incomplete "big.bin".',
  );
});

test("/files/ keeps focus off document.body during busy toolbar, breadcrumb, row, delete-selected, and plotter-save-open transitions", async () => {
  const { window, $, flipper } = await openFilesPage({
    seed: (f) => {
      seedSampleSd(f);
      f.files.set(
        "/ext/subghz/gate.sub",
        new TextEncoder().encode(
          "Filetype: Flipper SubGhz RAW File\nVersion: 1\nFrequency: 433920000\nPreset: FuriHalSubGhzPresetOok650Async\nProtocol: RAW\nRAW_Data: 500 -500 500 -500\n",
        ),
      );
    },
  });
  const doc = window.document;
  $("connect").click();
  await until(() => !$("explorer").hidden && $("file-list").children.length > 0, "connected");

  const origHandle = flipper._handle.bind(flipper);
  let holdList = false;
  let releaseList = null;
  let holdRead = false;
  let releaseRead = null;
  let holdWrite = false;
  let writeCount = 0;
  let releaseWrite = null;

  flipper._handle = (m) => {
    if (holdList && m.content === "storageListRequest") {
      if (!releaseList) {
        releaseList = () => origHandle(m);
        return;
      }
    }
    if (holdRead && m.content === "storageReadRequest") {
      if (!releaseRead) {
        releaseRead = () => origHandle(m);
        return;
      }
    }
    if (holdWrite && m.content === "storageWriteRequest") {
      writeCount++;
      if (!releaseWrite) {
        releaseWrite = () => origHandle(m);
        return;
      }
    }
    return origHandle(m);
  };

  // 1. Toolbar button (#refresh-btn): focus transfers to live fallback inside #explorer while busy, then restores
  holdList = true;
  releaseList = null;
  $("refresh-btn").focus();
  assert.equal(doc.activeElement, $("refresh-btn"));
  $("refresh-btn").click();
  await until(() => releaseList !== null, "refresh list held");
  assert.notEqual(
    doc.activeElement,
    doc.body,
    "focus must not drop to document.body while #refresh-btn is busy",
  );
  assert.equal(
    $("explorer").contains(doc.activeElement),
    true,
    "focus remains inside #explorer while #refresh-btn is busy",
  );
  holdList = false;
  releaseList();
  await until(() => !$("refresh-btn").disabled, "refresh finished");
  assert.equal(doc.activeElement, $("refresh-btn"), "focus restored to #refresh-btn after refresh");

  // 2. Breadcrumb button: navigate into subghz/, then click /ext breadcrumb while busy
  const subghzBtn = [...doc.querySelectorAll(".entry-link")].find(
    (b) => b.textContent === "subghz/",
  );
  subghzBtn.click();
  await until(
    () => $("dropzone").textContent.endsWith("to /ext/subghz") && !$("refresh-btn").disabled,
    "entered subghz",
  );

  holdList = true;
  releaseList = null;
  const extCrumb = doc.querySelector('.crumb-btn[data-focus-key="crumb:/ext"]');
  extCrumb.focus();
  assert.equal(doc.activeElement, extCrumb);
  extCrumb.click();
  await until(() => releaseList !== null, "breadcrumb navigateTo held");
  assert.notEqual(
    doc.activeElement,
    doc.body,
    "focus must not drop to document.body when focused breadcrumb disables",
  );
  assert.equal($("explorer").contains(doc.activeElement), true);
  holdList = false;
  releaseList();
  await until(
    () => $("dropzone").textContent.endsWith("to /ext") && !$("refresh-btn").disabled,
    "back in /ext",
  );
  assert.notEqual(doc.activeElement, doc.body);

  // 3. File row button (Download): focus stays off document.body during busy read and restores
  const origCreate = URL.createObjectURL;
  const origRevoke = URL.revokeObjectURL;
  const origAnchorClick = window.HTMLAnchorElement.prototype.click;
  URL.createObjectURL = () => "blob:row-focus-test";
  URL.revokeObjectURL = () => {};
  window.HTMLAnchorElement.prototype.click = () => {};
  try {
    holdRead = true;
    releaseRead = null;
    const readmeRow = [...$("file-list").querySelectorAll("tr")].find((tr) =>
      tr.textContent.includes("readme.txt"),
    );
    const dlBtn = readmeRow.querySelector(
      'button[data-focus-key="entry:/ext/readme.txt:download"]',
    );
    dlBtn.focus();
    dlBtn.click();
    await until(() => releaseRead !== null, "row download held");
    assert.notEqual(
      doc.activeElement,
      doc.body,
      "focus must not drop to document.body when focused row button disables",
    );
    assert.equal($("explorer").contains(doc.activeElement), true);
    holdRead = false;
    releaseRead();
    await until(() => !dlBtn.disabled, "row download finished");
    assert.strictEqual(doc.activeElement, dlBtn, "focus returns to row download button");
  } finally {
    URL.createObjectURL = origCreate;
    URL.revokeObjectURL = origRevoke;
    window.HTMLAnchorElement.prototype.click = origAnchorClick;
  }

  // 4. #delete-selected-btn: transfers focus to a valid control before hiding when selection clears
  const firstCb = $("file-list").querySelector('input[type="checkbox"]');
  firstCb.checked = true;
  firstCb.dispatchEvent(new window.Event("change", { bubbles: true }));
  assert.equal($("delete-selected-btn").hidden, false);
  $("delete-selected-btn").focus();
  assert.equal(doc.activeElement, $("delete-selected-btn"));
  firstCb.checked = false;
  firstCb.dispatchEvent(new window.Event("change", { bubbles: true }));
  assert.equal($("delete-selected-btn").hidden, true);
  assert.notEqual(
    doc.activeElement,
    doc.body,
    "hiding #delete-selected-btn must move focus to a live fallback",
  );
  assert.equal($("explorer").contains(doc.activeElement), true);

  // 5. #waveform-plotter-save-open: keeps focus with aria-disabled/aria-busy while saving and blocks duplicate clicks
  const subghzBtn2 = [...doc.querySelectorAll(".entry-link")].find(
    (b) => b.textContent === "subghz/",
  );
  subghzBtn2.click();
  await until(
    () => $("dropzone").textContent.endsWith("to /ext/subghz") && !$("refresh-btn").disabled,
    "entered subghz for plotter test",
  );
  const signalRow = [...$("file-list").querySelectorAll("tr")].find((tr) =>
    tr.textContent.includes("gate.sub"),
  );
  signalRow.querySelector(".entry-file-link").click();
  await until(() => $("editor-dialog").hasAttribute("open"), "signal editor opened");
  $("editor-textarea").value += "\n# edit";
  $("editor-textarea").dispatchEvent(new window.Event("input", { bubbles: true }));
  $("waveform-open-plotter").click();
  await until(() => !$("waveform-plotter-prompt").hidden, "plotter prompt shown");

  holdWrite = true;
  writeCount = 0;
  releaseWrite = null;
  const saveOpenBtn = $("waveform-plotter-save-open");
  saveOpenBtn.focus();
  assert.equal(doc.activeElement, saveOpenBtn);
  saveOpenBtn.click();
  await until(() => releaseWrite !== null, "plotter save-open write held");
  assert.equal(
    doc.activeElement,
    saveOpenBtn,
    "focus stays on #waveform-plotter-save-open while saving",
  );
  assert.equal(saveOpenBtn.disabled, false);
  assert.equal(saveOpenBtn.getAttribute("aria-disabled"), "true");
  assert.equal(saveOpenBtn.getAttribute("aria-busy"), "true");

  const writesBeforeDup = writeCount;
  saveOpenBtn.click();
  await new Promise((r) => setTimeout(r, 15));
  assert.equal(
    writeCount,
    writesBeforeDup,
    "re-entrant #waveform-plotter-save-open click while busy must be ignored",
  );

  holdWrite = false;
  releaseWrite();
  await until(() => saveOpenBtn.getAttribute("aria-busy") === null, "plotter save-open finished");
  assert.equal(saveOpenBtn.getAttribute("aria-disabled"), null);
});
