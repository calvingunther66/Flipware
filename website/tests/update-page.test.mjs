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
      flipper.onData((d) => controller.enqueue(d));
      const write = flipper.write.bind(flipper);
      flipper.write = async (d) => {
        await write(d);
        if (flipper.rebooted !== null) setTimeout(() => controller.error(new Error("device lost")), 5);
      };
    },
    async setSignals() {},
    async close() {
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
  query = "",
  releases = null,
  fullReleases = null,
  savedRelease = null,
  brokenStorage = false,
} = {}) {
  const tgz = samplePackage();
  const sum = sha ?? createHash("sha256").update(tgz).digest("hex");
  const url = "https://flipware-fw.dev/update/" + (query ? (query.startsWith("?") ? query : "?" + query) : "");
  const dom = new JSDOM(html, { url });
  const { window } = dom;
  if (brokenStorage) {
    Object.defineProperty(window, "localStorage", {
      get() {
        throw new Error("storage disabled");
      },
      configurable: true,
    });
  } else if (savedRelease !== null) {
    window.localStorage.setItem("flipware_selected_release", savedRelease);
  }
  const flipper = new MockFlipper(await loadProto(), flipperOpts);
  const fetches = [];
  const pkgName = "flipper-z-f7-update-flpw-test.tgz";
  const defaultRelease = {
    tag: "flpw-test",
    name: "flpw-test",
    prerelease: false,
    date: "2026-12-07T00:00:00Z",
    package: inlineSha ? { name: pkgName, size: tgz.length, sha256: sum } : { name: pkgName, size: tgz.length },
    hasSums,
  };
  const releaseList = releases ?? [defaultRelease];
  const fullReleaseList = fullReleases ?? releaseList;
  let tgzAttempts = 0;
  const fetchMock = async (reqUrl) => {
    fetches.push(String(reqUrl));
    if (reqUrl === "/api/releases?view=installer") return Response.json({ releases: releaseList });
    if (reqUrl === "/api/releases") return Response.json({ releases: fullReleaseList });
    const match = releaseList.find(
      (r) => r.package && reqUrl === `/api/download/${encodeURIComponent(r.tag)}/${encodeURIComponent(r.package.name)}`,
    );
    if (match) {
      tgzAttempts += 1;
      if (failTgzOnce && tgzAttempts === 1) return Response.json({ error: "transient error" }, { status: 502 });
      return new Response(tgz, { headers: { "content-length": String(tgz.length) } });
    }
    if (reqUrl === "/api/download/flpw-test/SHA256SUMS" && hasSums) {
      if (failSums === "network") throw new TypeError("Failed to fetch");
      if (failSums) return Response.json({ error: "GitHub answered 502 for SHA256SUMS" }, { status: 502 });
      return new Response(`${sum}  ${pkgName}\n`);
    }
    return new Response("{}", { status: 404 });
  };
  Object.defineProperty(window, "isSecureContext", { value: true });
  const nav = serial ? { serial: { requestPort: async () => fakePort(flipper) } } : {};
  // The page module reads these as globals.
  Object.assign(globalThis, { window, document: window.document, fetch: fetchMock, HTMLElement: window.HTMLElement });
  Object.defineProperty(globalThis, "navigator", { value: nav, configurable: true });
  window.gtag = () => {};
  await import(`../public/js/update-page.js?${Math.random()}`);
  const $ = (id) => window.document.getElementById(id);
  return { window, $, flipper, fetches };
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
  assert.equal(link.getAttribute("href"), "https://github.com/calvingunther66/flipware/releases/tag/flpw-002");
  assert.equal(link.getAttribute("target"), "_blank");
  assert.equal(link.getAttribute("rel"), "noopener");

  assert.equal($("release-notes").hidden, false);
  const body = $("release-notes-body");
  assert.ok(body.querySelector("h4"), "markdown heading is offset inside release notes");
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

test("requests /api/releases?view=installer and preserves empty-state message when releases lack packages", async () => {
  const { $, fetches } = await openPage({
    releases: [{ tag: "v1.0.0", name: "First", prerelease: false, date: "2026-11-01T00:00:00Z", package: null, hasSums: false }],
  });
  await until(() => $("release").textContent.includes("No release with an update package yet"), "empty package message");
  assert.deepEqual(fetches, ["/api/releases?view=installer"]);
});

test("slim view=installer payload constructs View on GitHub link and lazily loads release notes on expand", async () => {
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
  assert.equal(link?.getAttribute("href"), "https://github.com/calvingunther66/flipware/releases/tag/flpw-002");

  const notesBox = $("release-notes");
  assert.equal(notesBox.hidden, false);
  notesBox.open = true;
  notesBox.dispatchEvent(new window.Event("toggle"));
  await until(() => $("release-notes-body").querySelector("code")?.textContent === "Sub-GHz", "lazy notes rendered");
  assert.deepEqual(fetches, ["/api/releases?view=installer", "/api/releases"]);

  // Switching releases reuses the already-fetched notes without refetching /api/releases.
  $("release").value = "flpw-001";
  $("release").dispatchEvent(new window.Event("change"));
  assert.equal($("release-notes-body").textContent.trim(), "No release notes provided.");
  assert.deepEqual(fetches, ["/api/releases?view=installer", "/api/releases"]);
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
