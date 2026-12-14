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
import { gunzip, untar, createTgz } from "../public/js/flipper/tar.js";

const here = path.dirname(fileURLToPath(import.meta.url));
const html = fs.readFileSync(path.join(here, "../public/files/index.html"), "utf8");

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

const until = async (check, what, ms = 10000) => {
  const end = Date.now() + ms;
  while (!check()) {
    if (Date.now() > end) throw new Error("timed out waiting for " + what);
    await new Promise((r) => setTimeout(r, 10));
  }
};

async function openFilesPage({ flipperOpts = {}, serial = true, seed = null } = {}) {
  const dom = new JSDOM(html, { url: "https://flipware-fw.dev/files/" });
  const { window } = dom;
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
  const nav = serial ? { serial: { requestPort: async () => fakePort(flipper) } } : {};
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
  return { window, $, flipper, downloads };
}

function seedSampleSd(flipper) {
  flipper.dirs.add("/ext/subghz");
  flipper.dirs.add("/ext/subghz/captured");
  flipper.files.set("/ext/subghz/garage_door.sub", new TextEncoder().encode("Filetype: SubGhz\nData: 1234\n"));
  flipper.files.set("/ext/subghz/gate_remote.sub", new TextEncoder().encode("Filetype: SubGhz\nData: 567890\n"));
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
  await until(() => !$("explorer").hidden && $("file-list").children.length > 0, "connected listing");

  assert.equal($("d-name").textContent, "Testy");
  assert.match($("d-storage").textContent, /SD card: .* free/);
  assert.equal($("empty-state").hidden, true);

  // Navigate into subghz/
  const subghzBtn = [...window.document.querySelectorAll(".entry-link")].find((b) => b.textContent === "subghz/");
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

  // Switch root to /int
  $("root-int").click();
  await until(() => $("root-int").getAttribute("aria-pressed") === "true" && $("file-list").textContent.includes(".bt.settings"), "switch to /int");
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
  await until(() => $("files-status").textContent.includes("Created folder infrared/"), "mkdir /ext/infrared");
  assert.equal(flipper.dirs.has("/ext/infrared"), true);

  // 2. Upload file via #upload-input
  const uploadBytes = new TextEncoder().encode("ir-capture-payload");
  const fakeFile = { name: "tv.ir", size: uploadBytes.length, arrayBuffer: async () => uploadBytes.buffer };
  Object.defineProperty($("upload-input"), "files", { value: [fakeFile], configurable: true });
  $("upload-input").dispatchEvent(new window.Event("change"));
  await until(() => $("files-status").textContent.includes("Uploaded 1 file"), "upload /ext/tv.ir");
  assert.equal(new TextDecoder().decode(flipper.files.get("/ext/tv.ir")), "ir-capture-payload");

  // 3. Download file and verify matching bytes
  const tvRow = [...$("file-list").querySelectorAll("tr")].find((tr) => tr.textContent.includes("tv.ir"));
  const dlBtn = [...tvRow.querySelectorAll(".action-link")].find((b) => b.textContent === "Download");
  dlBtn.click();
  await until(() => downloads.length === 1 && $("files-status").textContent.includes("Downloaded tv.ir"), "download tv.ir");
  assert.equal(downloads[0].filename, "tv.ir");
  assert.equal(await downloads[0].blob.text(), "ir-capture-payload");

  // 4. Rename file
  const tvRowAfter = [...$("file-list").querySelectorAll("tr")].find((tr) => tr.textContent.includes("tv.ir"));
  const renBtn = [...tvRowAfter.querySelectorAll(".action-link")].find((b) => b.textContent === "Rename");
  renBtn.click();
  $("rename-name").value = "living_room_tv.ir";
  $("rename-form").dispatchEvent(new window.Event("submit", { cancelable: true }));
  await until(() => $("files-status").textContent.includes("Renamed tv.ir to living_room_tv.ir"), "rename to living_room_tv.ir");
  assert.equal(flipper.files.has("/ext/living_room_tv.ir"), true);
  assert.equal(flipper.files.has("/ext/tv.ir"), false);

  // 5. Delete non-empty folder (subghz) with explicit confirmation dialog
  const subRow = [...$("file-list").querySelectorAll("tr")].find((tr) => tr.textContent.includes("subghz/"));
  const delBtn = [...subRow.querySelectorAll(".action-link")].find((b) => b.textContent === "Delete");
  delBtn.click();
  assert.equal($("confirm-dialog").hasAttribute("open"), true);
  assert.match($("confirm-message").textContent, /permanently delete "\/ext\/subghz"/);
  $("confirm-ok").click();
  await until(() => $("files-status").textContent.includes("Deleted subghz/"), "recursive delete /ext/subghz");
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
  const names = unpacked.filter((e) => e.type === "file").map((e) => e.name).sort();
  assert.deepEqual(names, ["readme.txt", "subghz/garage_door.sub", "subghz/gate_remote.sub"]);

  // Restore a new .tgz into /ext
  const restoreArchive = await createTgz([
    { name: "restored", type: "dir" },
    { name: "restored/card.nfc", type: "file", data: new TextEncoder().encode("nfc-data") },
  ]);
  const fakeTgz = { name: "my-backup.tgz", size: restoreArchive.length, arrayBuffer: async () => restoreArchive.buffer };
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
  await until(() => $("root-int").getAttribute("aria-pressed") === "true" && $("file-list").textContent.includes(".bt.settings"), "on /int");

  // Back up /int
  $("backup-btn").click();
  $("backup-form").dispatchEvent(new window.Event("submit", { cancelable: true }));
  await until(() => downloads.length === 1, "int backup download");
  assert.match(downloads[0].filename, /Testy-int-backup-.*\.tgz$/);
  // Temp file cleaned up
  assert.equal(flipper.files.has("/ext/.flipware-int-backup.tar"), false);

  // Wipe /int/.bt.settings and restore from the downloaded backup
  flipper.files.delete("/int/.bt.settings");
  const intBackupBytes = new Uint8Array(await downloads[0].blob.arrayBuffer());
  const fakeIntTgz = { name: downloads[0].filename, size: intBackupBytes.length, arrayBuffer: async () => intBackupBytes.buffer };

  $("restore-btn").click();
  Object.defineProperty($("restore-input"), "files", { value: [fakeIntTgz], configurable: true });
  $("restore-input").dispatchEvent(new window.Event("change"));
  await until(() => !$("restore-start").disabled, "int restore parsed");
  $("restore-form").dispatchEvent(new window.Event("submit", { cancelable: true }));
  await until(() => $("confirm-dialog").hasAttribute("open"), "int restore confirm");
  $("confirm-ok").click();
  await until(() => flipper.files.has("/int/.bt.settings"), "int restore finished");
  assert.equal(new TextDecoder().decode(flipper.files.get("/int/.bt.settings")), "bt-int-data");
  assert.equal(flipper.files.has("/ext/.flipware-int-restore.tar"), false);
});

test("PIN-locked Flipper shows actionable NoCliError message", async () => {
  const { $ } = await openFilesPage({ flipperOpts: { locked: true } });
  $("connect").click();
  await until(() => $("connect-status").className.includes("bad"), "NoCliError status", 15000);
  assert.match($("connect-status").textContent, /If it has a PIN, unlock it/);
  assert.equal($("explorer").hidden, true);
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
  window.document.body.dispatchEvent(new window.KeyboardEvent("keydown", { key: "ArrowUp", bubbles: true }));
  window.document.body.dispatchEvent(new window.KeyboardEvent("keyup", { key: "ArrowUp", bubbles: true }));
  await new Promise((r) => setTimeout(r, 25));
  assert.equal(flipper.inputEvents.length, 0, "shortcuts ignored when modal closed");

  const liveBtn = $("live-screen-btn");
  assert.equal(liveBtn.disabled, false);
  liveBtn.click();

  await until(() => flipper.streaming && canvasOps.putImageData.length >= 1, "stream started on modal open");
  const dialog = $("live-screen-dialog");
  assert.equal(dialog.hasAttribute("open"), true);

  // Keyboard shortcut works while modal is open.
  dialog.dispatchEvent(new window.KeyboardEvent("keydown", { key: "Backspace", bubbles: true, cancelable: true }));
  dialog.dispatchEvent(new window.KeyboardEvent("keyup", { key: "Backspace", bubbles: true }));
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
  assert.equal(downloaded?.download, "flipper-screen.png");
  assert.ok(canvasOps.drawImage.some((d) => d.w === 256 && d.h === 512));

  // Closing the modal stops screen stream and restores focus to Live screen button.
  dialog.querySelector(".live-modal-close").click();
  await until(() => !flipper.streaming, "stream stopped on modal close");
  assert.equal(dialog.hasAttribute("open"), false);
  assert.equal(window.document.activeElement, liveBtn, "focus returns to Live screen button");
  assert.ok(flipper.received.some((m) => m.content === "guiStopScreenStreamRequest"));
});
