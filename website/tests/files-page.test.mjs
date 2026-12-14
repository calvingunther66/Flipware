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

test("exposes accessible labels, hidden separators, select-all indeterminate state, and modal error semantics", async () => {
  const { window, $ } = await openFilesPage({ seed: seedSampleSd });

  // Static modal aria-describedby bindings
  assert.equal($("confirm-dialog").getAttribute("aria-describedby"), "confirm-message");
  assert.equal($("mkdir-name").getAttribute("aria-describedby"), "mkdir-error");
  assert.equal($("rename-name").getAttribute("aria-describedby"), "rename-error");
  assert.equal($("restore-input").getAttribute("aria-describedby"), "restore-error");

  $("connect").click();
  await until(() => !$("explorer").hidden && $("file-list").children.length > 0, "connected listing");

  // Navigate into subghz/ to inspect parent button, breadcrumb separators, and row actions
  const subghzBtn = [...window.document.querySelectorAll(".entry-link")].find((b) => b.textContent === "subghz/");
  subghzBtn.click();
  await until(() => $("dropzone").textContent.includes("/ext/subghz"), "navigate into /ext/subghz");

  // Breadcrumb separators hidden from assistive tech
  const crumbSeps = [...window.document.querySelectorAll("#breadcrumbs .crumb-sep")];
  assert.ok(crumbSeps.length >= 1, "breadcrumb separator rendered");
  for (const sep of crumbSeps) {
    assert.equal(sep.getAttribute("aria-hidden"), "true");
  }

  // Parent folder ".." button has contextual aria-label
  const parentBtn = [...window.document.querySelectorAll("#file-list .entry-link")].find((b) => b.textContent === "..");
  assert.ok(parentBtn, "parent folder button rendered");
  assert.equal(parentBtn.getAttribute("aria-label"), "Go to parent folder");

  // Row actions preserve compact textContent while exposing item-scoped aria-label and hidden separators
  const garageRow = [...$("file-list").querySelectorAll("tr")].find((tr) => tr.textContent.includes("garage_door.sub"));
  const garageActions = [...garageRow.querySelectorAll(".action-link")];
  assert.deepEqual(
    garageActions.map((b) => [b.textContent, b.getAttribute("aria-label")]),
    [
      ["Download", "Download garage_door.sub"],
      ["Rename", "Rename garage_door.sub"],
      ["Delete", "Delete garage_door.sub"],
    ],
  );
  const actionSeps = [...garageRow.querySelectorAll(".action-sep")];
  assert.equal(actionSeps.length, 2);
  for (const sep of actionSeps) {
    assert.equal(sep.getAttribute("aria-hidden"), "true");
  }

  const capturedRow = [...$("file-list").querySelectorAll("tr")].find((tr) => tr.textContent.includes("captured/"));
  const capturedActions = [...capturedRow.querySelectorAll(".action-link")];
  assert.deepEqual(
    capturedActions.map((b) => [b.textContent, b.getAttribute("aria-label")]),
    [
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
  const badFile = { name: "corrupt.tgz", size: badBytes.length, arrayBuffer: async () => badBytes.buffer };
  Object.defineProperty($("restore-input"), "files", { value: [badFile], configurable: true });
  $("restore-input").dispatchEvent(new window.Event("change"));
  await until(() => $("restore-error").textContent.includes("Couldn't read archive"), "restore error");
  assert.equal($("restore-input").getAttribute("aria-invalid"), "true");

  const validArchive = await createTgz([{ name: "ok.txt", type: "file", data: new TextEncoder().encode("ok") }]);
  const goodFile = { name: "good.tgz", size: validArchive.length, arrayBuffer: async () => validArchive.buffer };
  Object.defineProperty($("restore-input"), "files", { value: [goodFile], configurable: true });
  $("restore-input").dispatchEvent(new window.Event("change"));
  await until(() => !$("restore-start").disabled, "valid restore archive parsed");
  assert.equal($("restore-input").getAttribute("aria-invalid"), null);

  Object.defineProperty($("restore-input"), "files", { value: [badFile], configurable: true });
  $("restore-input").dispatchEvent(new window.Event("change"));
  await until(() => $("restore-error").textContent.includes("Couldn't read archive"), "restore error again");
  assert.equal($("restore-input").getAttribute("aria-invalid"), "true");
  $("restore-btn").click();
  assert.equal($("restore-input").getAttribute("aria-invalid"), null);
});
