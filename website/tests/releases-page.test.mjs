// The /releases/ page in jsdom: checks live status announcements, aria-busy
// lifecycle, singular/plural counts, empty state, and error fallback.
import { test } from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { JSDOM } from "jsdom";

const here = path.dirname(fileURLToPath(import.meta.url));
const html = fs.readFileSync(path.join(here, "../public/releases/index.html"), "utf8");

const until = async (check, what, ms = 5000) => {
  const end = Date.now() + ms;
  while (!check()) {
    if (Date.now() > end) throw new Error("timed out waiting for " + what);
    await new Promise((r) => setTimeout(r, 10));
  }
};

function sampleRelease(tag) {
  return {
    tag,
    name: tag,
    prerelease: false,
    date: "2026-12-07T00:00:00Z",
    url: `https://github.com/calvingunther66/flipware/releases/tag/${tag}`,
    notes: "See `documentation/upstream/MomentumChangelog.md` for details.",
    package: { name: `flipper-z-f7-update-${tag}.tgz`, size: 2097152 },
    assets: [
      {
        name: `flipper-z-f7-update-${tag}.tgz`,
        size: 2097152,
        url: `https://github.com/calvingunther66/flipware/releases/download/${tag}/flipper-z-f7-update-${tag}.tgz`,
      },
    ],
  };
}

async function openPage(fetchMock) {
  const dom = new JSDOM(html, { url: "https://flipware-fw.dev/releases/" });
  const { window } = dom;
  Object.assign(globalThis, {
    window,
    document: window.document,
    location: window.location,
    fetch: fetchMock,
  });
  await import(`../public/js/releases-page.js?${Math.random()}`);
  const $ = (id) => window.document.getElementById(id);
  return { window, $ };
}

test("initial markup has polite live status region and busy releases container", () => {
  const dom = new JSDOM(html, { url: "https://flipware-fw.dev/releases/" });
  const status = dom.window.document.getElementById("releases-status");
  const releases = dom.window.document.getElementById("releases");
  assert.equal(status.getAttribute("role"), "status");
  assert.equal(status.getAttribute("aria-live"), "polite");
  assert.equal(status.textContent, "Loading releases…");
  assert.equal(releases.getAttribute("aria-busy"), "true");
});

test("renders multiple releases and announces plural count", async () => {
  const { $ } = await openPage(async (url) => {
    if (url === "/api/releases") {
      return Response.json({ releases: [sampleRelease("flpw-002"), sampleRelease("flpw-001")] });
    }
    return new Response("{}", { status: 404 });
  });
  await until(() => $("releases").getAttribute("aria-busy") === null, "releases load");
  assert.equal($("releases-status").textContent, "Loaded 2 releases.");
  assert.equal($("releases-status").classList.contains("bad"), false);
  assert.equal($("releases").querySelectorAll("article.release").length, 2);
});

test("announces singular count when one release is loaded", async () => {
  const { $ } = await openPage(async (url) => {
    if (url === "/api/releases") {
      return Response.json({ releases: [sampleRelease("flpw-001")] });
    }
    return new Response("{}", { status: 404 });
  });
  await until(() => $("releases").getAttribute("aria-busy") === null, "single release load");
  assert.equal($("releases-status").textContent, "Loaded 1 release.");
  assert.equal($("releases").querySelectorAll("article.release").length, 1);
});

test("announces empty state when no releases are returned", async () => {
  const { $ } = await openPage(async (url) => {
    if (url === "/api/releases") {
      return Response.json({ releases: [] });
    }
    return new Response("{}", { status: 404 });
  });
  await until(() => $("releases").getAttribute("aria-busy") === null, "empty releases load");
  assert.equal($("releases-status").textContent, "No releases yet.");
  assert.equal($("releases-status").classList.contains("bad"), false);
  assert.equal($("releases").textContent, "");
});

test("announces error with bad class and keeps GitHub fallback link on failure", async () => {
  const { $ } = await openPage(async () => new Response("{}", { status: 503 }));
  await until(() => $("releases").getAttribute("aria-busy") === null, "releases failure");
  assert.equal($("releases-status").classList.contains("bad"), true);
  assert.equal($("releases-status").textContent, "Couldn't load the releases right now.");
  const link = $("releases").querySelector("a");
  assert.ok(link);
  assert.equal(link.getAttribute("href"), "https://github.com/calvingunther66/flipware/releases");
});

test("groups flipware-auth macOS, Windows, and Linux binaries into the desktop CLI panel", async () => {
  const rel = sampleRelease("flpw-003");
  rel.assets.push(
    {
      name: "flipper-z-f7-update-flpw-003.zip",
      size: 2097152,
      url: "https://github.com/calvingunther66/flipware/releases/download/flpw-003/flipper-z-f7-update-flpw-003.zip",
    },
    {
      name: "SHA256SUMS",
      size: 512,
      url: "https://github.com/calvingunther66/flipware/releases/download/flpw-003/SHA256SUMS",
    },
    {
      name: "flipware-auth-macos.tar.gz",
      size: 1048576,
      url: "https://github.com/calvingunther66/flipware/releases/download/flpw-003/flipware-auth-macos.tar.gz",
    },
    {
      name: "flipware-auth-windows.zip",
      size: 10485760,
      url: "https://github.com/calvingunther66/flipware/releases/download/flpw-003/flipware-auth-windows.zip",
    },
    {
      name: "flipware-auth-linux.tar.gz",
      size: 10485760,
      url: "https://github.com/calvingunther66/flipware/releases/download/flpw-003/flipware-auth-linux.tar.gz",
    },
  );
  const { $ } = await openPage(async (url) => {
    if (url === "/api/releases") {
      return Response.json({ releases: [rel, sampleRelease("flpw-002")] });
    }
    return new Response("{}", { status: 404 });
  });
  await until(() => $("releases").getAttribute("aria-busy") === null, "releases with hostauth load");

  const panels = $("releases").querySelectorAll(".hostauth-panel");
  assert.equal(panels.length, 1);
  const cards = panels[0].querySelectorAll(".hostauth-card");
  assert.equal(cards.length, 3);
  assert.equal(cards[0].getAttribute("data-os"), "macos");
  assert.equal(cards[1].getAttribute("data-os"), "windows");
  assert.equal(cards[2].getAttribute("data-os"), "linux");
  assert.equal(
    cards[0].querySelector("a").getAttribute("href"),
    "https://github.com/calvingunther66/flipware/releases/download/flpw-003/flipware-auth-macos.tar.gz",
  );
  assert.equal(
    cards[1].querySelector("a").getAttribute("href"),
    "https://github.com/calvingunther66/flipware/releases/download/flpw-003/flipware-auth-windows.zip",
  );
  assert.equal(
    cards[2].querySelector("a").getAttribute("href"),
    "https://github.com/calvingunther66/flipware/releases/download/flpw-003/flipware-auth-linux.tar.gz",
  );
  assert.equal(panels[0].querySelector(".hostauth-cmd code").textContent, "flipware-auth enroll && flipware-auth watch");

  // Ensure flipware-auth-windows.zip is not duplicated in the firmware asset buttons
  const firmwareBtns = [...$("releases").querySelector("article.release .assets").querySelectorAll("a")].map(
    (a) => a.textContent,
  );
  assert.equal(firmwareBtns.some((t) => t.includes("flipware-auth-windows.zip")), false);
  assert.equal(firmwareBtns.some((t) => t.includes("flipper-z-f7-update-flpw-003.zip")), true);
  assert.equal(firmwareBtns.some((t) => t.includes("SHA256SUMS")), true);
});

test("surfaces VGM .uf2 download and links to /vgm/ when a release includes a .uf2 asset", async () => {
  const rel = sampleRelease("flpw-003");
  rel.assets.push({
    name: "flipware-vgm-flpw-003.uf2",
    size: 524288,
    url: "https://github.com/calvingunther66/flipware/releases/download/flpw-003/flipware-vgm-flpw-003.uf2",
  });
  const { $ } = await openPage(async (url) => {
    if (url === "/api/releases") {
      return Response.json({ releases: [rel] });
    }
    return new Response("{}", { status: 404 });
  });
  await until(() => $("releases").getAttribute("aria-busy") === null, "release with uf2 load");

  const links = [...$("releases").querySelector("article.release .assets").querySelectorAll("a")];
  const viewerLink = links.find((a) => a.getAttribute("href") === "/vgm/");
  const uf2Link = links.find((a) => a.textContent.includes("flipware-vgm-flpw-003.uf2"));
  assert.ok(viewerLink, "links directly to /vgm/");
  assert.ok(uf2Link, "surfaces the VGM .uf2 download");
  assert.equal(
    uf2Link.getAttribute("href"),
    "https://github.com/calvingunther66/flipware/releases/download/flpw-003/flipware-vgm-flpw-003.uf2",
  );
});
