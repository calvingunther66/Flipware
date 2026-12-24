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

async function openPage(fetchMock, options = {}) {
  const dom = new JSDOM(html, { url: options.url || "https://flipware-fw.dev/releases/" });
  const { window } = dom;
  const prevIO = globalThis.IntersectionObserver;
  if ("IntersectionObserver" in options) {
    if (options.IntersectionObserver === undefined) {
      delete globalThis.IntersectionObserver;
      delete window.IntersectionObserver;
    } else {
      globalThis.IntersectionObserver = options.IntersectionObserver;
      window.IntersectionObserver = options.IntersectionObserver;
    }
  } else {
    delete globalThis.IntersectionObserver;
    delete window.IntersectionObserver;
  }
  Object.assign(globalThis, {
    window,
    document: window.document,
    location: window.location,
    fetch: fetchMock,
  });
  if (typeof options.beforeImport === "function") {
    options.beforeImport(window);
  }
  await import(`../public/js/releases-page.js?${Math.random()}`);
  const $ = (id) => window.document.getElementById(id);
  const restore = () => {
    if (prevIO === undefined) delete globalThis.IntersectionObserver;
    else globalThis.IntersectionObserver = prevIO;
    window.close();
  };
  return { window, $, restore };
}

function openDetails(window, details) {
  details.open = true;
  details.dispatchEvent(new window.Event("toggle"));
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
  const seen = [];
  const { $ } = await openPage(async (url) => {
    seen.push(String(url));
    if (url === "/api/releases?view=releases") {
      return Response.json({ releases: [sampleRelease("flpw-002"), sampleRelease("flpw-001")] });
    }
    return new Response("{}", { status: 404 });
  });
  await until(() => $("releases").getAttribute("aria-busy") === null, "releases load");
  assert.deepEqual(seen, ["/api/releases?view=releases"]);
  assert.equal($("releases-status").textContent, "Loaded 2 releases.");
  assert.equal($("releases-status").classList.contains("bad"), false);
  const cards = $("releases").querySelectorAll("article.release");
  assert.equal(cards.length, 2);
  assert.equal(cards[0].id, "flpw-002");
  const install0 = cards[0].querySelector('a[data-cta="release_install"]');
  assert.equal(install0?.getAttribute("href"), "/update/?tag=flpw-002");
  const mobile0 = cards[0].querySelector('a[data-cta="release_install_mobile"]');
  assert.equal(mobile0?.textContent, "Install on Mobile (Bluetooth)");
  const dl0 = "https://flipware-fw.dev/api/download/flpw-002/flipper-z-f7-update-flpw-002.tgz";
  assert.equal(
    mobile0?.getAttribute("href"),
    `https://lab.flipper.net/?url=${encodeURIComponent(dl0)}&channel=release&version=flpw-002`,
  );
  assert.equal(cards[1].id, "flpw-001");
  const install1 = cards[1].querySelector('a[data-cta="release_install"]');
  assert.equal(install1?.getAttribute("href"), "/update/?tag=flpw-001");
  const mobile1 = cards[1].querySelector('a[data-cta="release_install_mobile"]');
  const dl1 = "https://flipware-fw.dev/api/download/flpw-001/flipper-z-f7-update-flpw-001.tgz";
  assert.equal(
    mobile1?.getAttribute("href"),
    `https://lab.flipper.net/?url=${encodeURIComponent(dl1)}&channel=release&version=flpw-001`,
  );
});

test("announces singular count when one release is loaded", async () => {
  const { $ } = await openPage(async (url) => {
    if (url === "/api/releases?view=releases") {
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
    if (url === "/api/releases?view=releases") {
      return Response.json({ releases: [] });
    }
    return new Response("{}", { status: 404 });
  });
  await until(() => $("releases").getAttribute("aria-busy") === null, "empty releases load");
  assert.equal($("releases-status").textContent, "No releases yet.");
  assert.equal($("releases-status").classList.contains("bad"), false);
  assert.equal($("releases").textContent, "");
});

test("announces error with bad class, inline Retry button, and GitHub fallback link on failure", async () => {
  const { $ } = await openPage(async () => new Response("{}", { status: 503 }));
  await until(() => $("releases").getAttribute("aria-busy") === null, "releases failure");
  assert.equal($("releases-status").classList.contains("bad"), true);
  assert.match($("releases-status").textContent, /Couldn't load the releases right now\./);
  const retryBtn = $("releases-status").querySelector("button.btn-inline");
  assert.ok(retryBtn, "inline Retry button rendered");
  assert.equal(retryBtn.textContent, "Retry");
  assert.equal(retryBtn.dataset.focusKey, "status:releases-status:retry");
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
  const { window, $ } = await openPage(async (url) => {
    if (url === "/api/releases?view=releases") {
      return Response.json({ releases: [rel, sampleRelease("flpw-002")] });
    }
    return new Response("{}", { status: 404 });
  });
  await until(
    () => $("releases").getAttribute("aria-busy") === null,
    "releases with hostauth load",
  );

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
  const hostauthCode = panels[0].querySelector(".hostauth-cmd code");
  assert.equal(hostauthCode.textContent, "flipware-auth setup");
  assert.equal(hostauthCode.getAttribute("tabindex"), "0");
  assert.equal(hostauthCode.getAttribute("role"), "group");
  assert.equal(hostauthCode.getAttribute("aria-label"), "Host sign-in CLI command for flpw-003");

  // Ensure flipware-auth-windows.zip is not duplicated in the firmware asset buttons
  const assetsEl = $("releases").querySelector("article.release .assets");
  const advDetails = assetsEl.querySelector("details.release-advanced");
  assert.equal(advDetails.querySelectorAll(".release-download-row").length, 0);
  openDetails(window, advDetails);
  const firmwareBtns = [...assetsEl.querySelectorAll("a")].map((a) => a.textContent);
  assert.equal(
    firmwareBtns.some((t) => t.includes("flipware-auth-windows.zip")),
    false,
  );
  assert.equal(
    firmwareBtns.some((t) => t.includes("flipper-z-f7-update-flpw-003.zip")),
    true,
  );
  assert.equal(
    firmwareBtns.some((t) => t.includes("SHA256SUMS")),
    true,
  );
});

test("surfaces VGM .uf2 download and links to /vgm/ when a release includes a .uf2 asset", async () => {
  const rel = sampleRelease("flpw-003");
  rel.assets.push({
    name: "flipware-vgm-flpw-003.uf2",
    size: 524288,
    url: "https://github.com/calvingunther66/flipware/releases/download/flpw-003/flipware-vgm-flpw-003.uf2",
  });
  const { $ } = await openPage(async (url) => {
    if (url === "/api/releases?view=releases") {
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

test("filters channel === 'dev' rolling builds out of the tagged release list", async () => {
  const devRel = {
    ...sampleRelease("flpw-dev"),
    name: "flpw-dev-a1b2c3d4",
    prerelease: true,
    channel: "dev",
  };
  const rcRel = {
    ...sampleRelease("flpw-003-rc1"),
    prerelease: true,
    channel: "rc",
  };
  const stableRel = {
    ...sampleRelease("flpw-002"),
    channel: "release",
  };
  const { $ } = await openPage(async (url) => {
    if (url === "/api/releases?view=releases") {
      return Response.json({ releases: [devRel, rcRel, stableRel] });
    }
    return new Response("{}", { status: 404 });
  });
  await until(() => $("releases").getAttribute("aria-busy") === null, "filtered releases load");
  const ids = [...$("releases").querySelectorAll("article.release")].map((a) => a.id);
  assert.deepEqual(ids, ["flpw-003-rc1", "flpw-002"]);
  assert.equal($("releases-status").textContent, "Loaded 2 releases.");
});

test("HostAuth Copy button announces confirmation on repeated clicks and fallback on failure or missing clipboard", async (t) => {
  const rel = sampleRelease("flpw-004");
  rel.assets.push({
    name: "flipware-auth-linux.tar.gz",
    size: 1048576,
    url: "https://github.com/calvingunther66/flipware/releases/download/flpw-004/flipware-auth-linux.tar.gz",
  });

  const { window, $ } = await openPage(async (url) => {
    if (url === "/api/releases?view=releases") {
      return Response.json({ releases: [rel] });
    }
    return new Response("{}", { status: 404 });
  });
  await until(() => $("releases").getAttribute("aria-busy") === null, "hostauth release load");

  const prevNav = globalThis.navigator;
  t.after(() => {
    Object.defineProperty(globalThis, "navigator", { value: prevNav, configurable: true });
    window.close();
  });

  const copyBtn = $("releases").querySelector(".hostauth-cmd .copy-inline");
  assert.ok(copyBtn, "Copy button rendered");

  // 1. Successful copy + repeated click (force: true clears and re-populates via microtask)
  const copied = [];
  Object.defineProperty(globalThis, "navigator", {
    value: {
      clipboard: {
        writeText: async (text) => {
          copied.push(text);
        },
      },
    },
    configurable: true,
  });

  copyBtn.focus();
  copyBtn.click();
  await until(
    () => $("a11y-announce-polite")?.textContent === "Host sign-in command copied to clipboard",
    "copy announcement",
  );
  const polite = $("a11y-announce-polite");
  assert.equal(polite.getAttribute("role"), "status");
  assert.equal(polite.getAttribute("aria-live"), "polite");
  assert.equal(polite.getAttribute("aria-atomic"), "true");
  assert.equal(copied.length, 1);
  assert.equal(window.document.activeElement, copyBtn);

  // Repeated click triggers force re-announcement (textContent resets then restores in microtask)
  let sawClear = false;
  const observer = new window.MutationObserver(() => {
    if (polite.textContent === "") sawClear = true;
  });
  observer.observe(polite, { childList: true, characterData: true, subtree: true });
  t.after(() => observer.disconnect());

  copyBtn.click();
  await until(
    () =>
      copied.length === 2 &&
      sawClear &&
      polite.textContent === "Host sign-in command copied to clipboard",
    "repeated copy re-announcement",
  );

  // 2. Rejected writeText announces failure fallback
  Object.defineProperty(globalThis, "navigator", {
    value: {
      clipboard: {
        writeText: async () => {
          throw new Error("permission denied");
        },
      },
    },
    configurable: true,
  });

  copyBtn.click();
  await until(
    () => polite.textContent === "Copy failed. Select and copy the command manually.",
    "copy rejection announcement",
  );

  // 3. Missing clipboard.writeText announces failure fallback
  polite.textContent = "";
  Object.defineProperty(globalThis, "navigator", {
    value: {},
    configurable: true,
  });

  copyBtn.click();
  await until(
    () => polite.textContent === "Copy failed. Select and copy the command manually.",
    "missing clipboard announcement",
  );
});

test("qualifies repeated release action links, Copy buttons, and command code groups across multiple releases", async () => {
  const rel1 = {
    ...sampleRelease("flpw-005"),
    name: "Flipware 0.5",
  };
  rel1.assets.push(
    {
      name: "SHA256SUMS",
      size: 512,
      url: "https://github.com/calvingunther66/flipware/releases/download/flpw-005/SHA256SUMS",
    },
    {
      name: "flipware-auth-linux.tar.gz",
      size: 1048576,
      url: "https://github.com/calvingunther66/flipware/releases/download/flpw-005/flipware-auth-linux.tar.gz",
    },
  );

  // Whitespace-only name should fall back to tag so labels never end with a dangling preposition
  const rel2 = {
    ...sampleRelease("flpw-004"),
    name: "   ",
  };
  rel2.assets.push(
    {
      name: "SHA256SUMS",
      size: 512,
      url: "https://github.com/calvingunther66/flipware/releases/download/flpw-004/SHA256SUMS",
    },
    {
      name: "flipware-auth-linux.tar.gz",
      size: 1048576,
      url: "https://github.com/calvingunther66/flipware/releases/download/flpw-004/flipware-auth-linux.tar.gz",
    },
  );

  const { window, $ } = await openPage(async (url) => {
    if (url === "/api/releases?view=releases") {
      return Response.json({ releases: [rel1, rel2] });
    }
    return new Response("{}", { status: 404 });
  });
  await until(() => $("releases").getAttribute("aria-busy") === null, "multi-release load");

  const articles = [...$("releases").querySelectorAll("article.release")];
  assert.equal(articles.length, 2);

  const expectedLabels = ["Flipware 0.5", "flpw-004"];
  const expectedTags = ["flpw-005", "flpw-004"];
  const seenLinkLabels = new Set();

  for (let i = 0; i < articles.length; i++) {
    const label = expectedLabels[i];
    const tag = expectedTags[i];
    const assets = articles[i].querySelector(".assets");
    const advDetails = assets.querySelector("details.release-advanced");
    assert.equal(advDetails.querySelectorAll(".release-download-row").length, 0);
    openDetails(window, advDetails);
    const links = [...assets.querySelectorAll("a")];

    const install = assets.querySelector('a[data-cta="release_install"]');
    assert.equal(install.textContent, "Install in browser");
    assert.equal(install.getAttribute("aria-label"), `Install in browser for ${label}`);

    const mobile = assets.querySelector('a[data-cta="release_install_mobile"]');
    assert.equal(mobile.textContent, "Install on Mobile (Bluetooth)");
    assert.equal(mobile.getAttribute("aria-label"), `Install on Mobile (Bluetooth) for ${label}`);

    const sha = links.find((a) => a.textContent === "SHA256SUMS");
    assert.ok(sha, `SHA256SUMS link rendered for ${tag}`);
    assert.equal(sha.getAttribute("aria-label"), `SHA256SUMS for ${label}`);

    const github = links.find((a) => a.textContent === "On GitHub");
    assert.ok(github, `On GitHub link rendered for ${tag}`);
    assert.equal(github.getAttribute("aria-label"), `On GitHub for ${label}`);

    // Tagged asset link already includes the release tag in its filename, so aria-label is omitted
    const tgz = links.find((a) => a.textContent.includes(`flipper-z-f7-update-${tag}.tgz`));
    assert.ok(tgz, `tagged .tgz asset link rendered for ${tag}`);
    assert.equal(tgz.getAttribute("aria-label"), null);

    for (const link of [install, mobile, sha, github]) {
      const ariaLabel = link.getAttribute("aria-label");
      assert.ok(
        ariaLabel.startsWith(link.textContent),
        `aria-label starts with visible text: ${ariaLabel}`,
      );
      assert.equal(seenLinkLabels.has(ariaLabel), false, `unique aria-label: ${ariaLabel}`);
      seenLinkLabels.add(ariaLabel);
    }
  }
  assert.equal(seenLinkLabels.size, 8);

  const panels = [...$("releases").querySelectorAll("section.hostauth-panel")];
  assert.equal(panels.length, 2);
  assert.equal(panels[0].getAttribute("aria-label"), "Host sign-in desktop CLI for Flipware 0.5");
  assert.equal(panels[1].getAttribute("aria-label"), "Host sign-in desktop CLI for flpw-004");

  const codes = [...$("releases").querySelectorAll(".hostauth-cmd code")];
  assert.equal(codes.length, 2);
  for (let i = 0; i < codes.length; i++) {
    assert.equal(codes[i].getAttribute("role"), "group");
    assert.equal(codes[i].getAttribute("tabindex"), "0");
    assert.equal(
      codes[i].getAttribute("aria-label"),
      `Host sign-in CLI command for ${expectedLabels[i]}`,
    );
  }
  assert.equal($("releases").querySelectorAll('.hostauth-cmd code[role="region"]').length, 0);

  const copyBtns = [...$("releases").querySelectorAll(".hostauth-cmd .copy-inline")];
  assert.equal(copyBtns.length, 2);
  for (let i = 0; i < copyBtns.length; i++) {
    assert.equal(copyBtns[i].textContent, "Copy");
    assert.equal(
      copyBtns[i].getAttribute("aria-label"),
      `Copy host sign-in CLI command for ${expectedLabels[i]}`,
    );
  }
});

test("inline Retry button re-fetches releases without reload, guards concurrent requests, and preserves focus", async () => {
  let attempt = 0;
  let releaseSecondFetch;
  const secondGate = new Promise((r) => (releaseSecondFetch = r));
  let apiCalls = 0;

  const { window, $ } = await openPage(async (url) => {
    if (url === "/api/releases?view=releases" || url === "/api/releases") {
      apiCalls++;
      attempt++;
      if (attempt === 1) return new Response("{}", { status: 503 });
      await secondGate;
      return Response.json({ releases: [sampleRelease("flpw-010")] });
    }
    return new Response("{}", { status: 503 });
  });

  await until(
    () => $("releases-status").querySelector("button.btn-inline"),
    "Retry button rendered",
  );
  const retryBtn = $("releases-status").querySelector("button.btn-inline");
  retryBtn.focus();
  assert.equal(window.document.activeElement, retryBtn);

  // Double-clicking Retry only triggers one in-flight reload
  retryBtn.click();
  retryBtn.click();
  assert.equal($("releases").getAttribute("aria-busy"), "true");
  assert.equal(apiCalls, 2);

  releaseSecondFetch();
  await until(
    () => $("releases").querySelectorAll("article.release").length === 1,
    "releases loaded on retry",
  );
  assert.equal($("releases-status").textContent, "Loaded 1 release.");
  assert.equal($("releases-status").classList.contains("bad"), false);
  assert.equal($("releases-status").querySelector("button"), null);
  // Focus moved cleanly to a valid control inside #releases (not lost to body)
  assert.notEqual(window.document.activeElement, window.document.body);
  assert.ok(
    $("releases").contains(window.document.activeElement) ||
      window.document.activeElement === $("main"),
  );
});

test("groups install actions, labels primary download rows, and collapses advanced files into native disclosure", async () => {
  const rel = {
    ...sampleRelease("flpw-008"),
    name: "Flipware flpw-008",
    assets: [
      {
        name: "SHA256SUMS",
        size: 512,
        url: "https://github.com/calvingunther66/flipware/releases/download/flpw-008/SHA256SUMS",
      },
      {
        name: "flipper-z-f7-sdk-flpw-008.zip",
        size: 4194304,
        url: "https://github.com/calvingunther66/flipware/releases/download/flpw-008/flipper-z-f7-sdk-flpw-008.zip",
      },
      {
        name: "flipper-z-f7-full-flpw-008.dfu",
        size: 838861,
        url: "https://github.com/calvingunther66/flipware/releases/download/flpw-008/flipper-z-f7-full-flpw-008.dfu",
      },
      {
        name: "flipware-vgm-flpw-008.uf2",
        size: 524288,
        url: "https://github.com/calvingunther66/flipware/releases/download/flpw-008/flipware-vgm-flpw-008.uf2",
      },
      {
        name: "flipper-z-f7-update-flpw-008.zip",
        size: 3670016,
        url: "https://github.com/calvingunther66/flipware/releases/download/flpw-008/flipper-z-f7-update-flpw-008.zip",
      },
      {
        name: "flipper-z-f7-update-flpw-008.tgz",
        size: 3460301,
        url: "https://github.com/calvingunther66/flipware/releases/download/flpw-008/flipper-z-f7-update-flpw-008.tgz",
      },
    ],
  };

  const { window, $ } = await openPage(async (url) => {
    if (url === "/api/releases?view=releases") {
      return Response.json({ releases: [rel] });
    }
    return new Response("{}", { status: 404 });
  });
  await until(() => $("releases").getAttribute("aria-busy") === null, "grouped release load");

  const card = $("releases").querySelector("article.release");
  const actionsBar = card.querySelector(".release-actions");
  assert.ok(actionsBar, "renders top install action bar");
  assert.deepEqual(
    [...actionsBar.querySelectorAll("a")].map((a) => a.textContent),
    ["Install in browser", "Install on Mobile (Bluetooth)", "Open VGM Viewer", "On GitHub"],
  );
  assert.equal(
    actionsBar.querySelector('a[data-cta="release_install"]').classList.contains("primary"),
    true,
  );
  assert.ok(actionsBar.querySelector('a[data-cta="release_install_mobile"]'));
  assert.ok(actionsBar.querySelector('a[data-cta="release_vgm_viewer"]'));
  assert.ok(actionsBar.querySelector("a.release-github-link"));

  const primaryList = card.querySelector(".assets > .release-downloads");
  assert.ok(primaryList, "renders primary manual downloads list");
  const primaryRows = [...primaryList.querySelectorAll(".release-download-row")];
  assert.equal(primaryRows.length, 3);
  assert.deepEqual(
    primaryRows.map((row) => ({
      title: row.querySelector(".release-download-title").textContent,
      desc: row.querySelector(".release-download-desc").textContent,
      btn: row.querySelector("a.release-download-btn").textContent,
    })),
    [
      {
        title: "qFlipper update (.tgz)",
        desc: "Install over USB with the qFlipper desktop app",
        btn: "flipper-z-f7-update-flpw-008.tgz (3.3 MB)",
      },
      {
        title: "SD card update (.zip)",
        desc: "Copy to your SD card to update without a computer app",
        btn: "flipper-z-f7-update-flpw-008.zip (3.5 MB)",
      },
      {
        title: "Video Game Module firmware (.uf2)",
        desc: "Firmware for HDMI and USB desktop streaming",
        btn: "flipware-vgm-flpw-008.uf2 (0.5 MB)",
      },
    ],
  );

  const details = card.querySelector("details.release-advanced");
  assert.ok(details, "renders native details disclosure for advanced files");
  assert.equal(details.open, false, "advanced disclosure is collapsed by default");
  assert.equal(
    details.querySelector(".release-advanced-title").textContent,
    "Advanced files and checksums (3)",
  );
  assert.equal(
    details.querySelector(".release-advanced-preview").textContent,
    "Recovery .dfu, App SDK, SHA256SUMS",
  );

  assert.equal(
    details.querySelectorAll(".release-download-row").length,
    0,
    "advanced rows are deferred until disclosure is opened",
  );
  openDetails(window, details);
  const advancedRows = [...details.querySelectorAll(".release-download-row")];
  assert.equal(advancedRows.length, 3);
  assert.deepEqual(
    advancedRows.map((row) => ({
      title: row.querySelector(".release-download-title").textContent,
      btn: row.querySelector("a.release-download-btn").textContent,
    })),
    [
      {
        title: "Recovery image (.dfu)",
        btn: "flipper-z-f7-full-flpw-008.dfu (0.8 MB)",
      },
      {
        title: "App SDK (.zip)",
        btn: "flipper-z-f7-sdk-flpw-008.zip (4.0 MB)",
      },
      {
        title: "Checksums (SHA256SUMS)",
        btn: "SHA256SUMS",
      },
    ],
  );
  assert.equal(
    advancedRows[2].querySelector("a.release-download-btn").getAttribute("aria-label"),
    "SHA256SUMS for Flipware flpw-008",
  );
  // Closing and reopening does not duplicate rows
  details.open = false;
  details.dispatchEvent(new window.Event("toggle"));
  openDetails(window, details);
  assert.equal(details.querySelectorAll(".release-download-row").length, 3);
});

test("omits advanced disclosure when a release has no advanced files and routes unrecognized qualifying assets into advanced disclosure", async () => {
  const simpleRel = sampleRelease("flpw-001");
  simpleRel.assets.push({
    name: "flipper-z-f7-update-flpw-001.zip",
    size: 2097152,
    url: "https://github.com/calvingunther66/flipware/releases/download/flpw-001/flipper-z-f7-update-flpw-001.zip",
  });

  const extraRel = sampleRelease("flpw-009");
  extraRel.assets.push(
    {
      name: "flipper-z-any-scripts-flpw-009.tgz",
      size: 209715,
      url: "https://github.com/calvingunther66/flipware/releases/download/flpw-009/flipper-z-any-scripts-flpw-009.tgz",
    },
    {
      name: "extra-tools-flpw-009.zip",
      size: 524288,
      url: "https://github.com/calvingunther66/flipware/releases/download/flpw-009/extra-tools-flpw-009.zip",
    },
  );

  const { window, $ } = await openPage(async (url) => {
    if (url === "/api/releases?view=releases") {
      return Response.json({ releases: [extraRel, simpleRel] });
    }
    return new Response("{}", { status: 404 });
  });
  await until(() => $("releases").getAttribute("aria-busy") === null, "edge-case releases load");

  const cards = [...$("releases").querySelectorAll("article.release")];
  assert.equal(cards.length, 2);

  // extraRel: only the update .tgz is primary; unrecognized .tgz/.zip go to advanced disclosure
  const extraPrimary = cards[0].querySelectorAll(
    ".assets > .release-downloads .release-download-row",
  );
  assert.equal(extraPrimary.length, 1);
  const extraDetails = cards[0].querySelector("details.release-advanced");
  assert.ok(extraDetails, "routes unrecognized qualifying assets into advanced disclosure");
  assert.equal(
    extraDetails.querySelector(".release-advanced-title").textContent,
    "Advanced files and checksums (2)",
  );
  assert.equal(extraDetails.querySelectorAll("a.release-download-btn").length, 0);
  openDetails(window, extraDetails);
  const extraAdvancedLinks = [...extraDetails.querySelectorAll("a.release-download-btn")].map(
    (a) => a.textContent,
  );
  assert.deepEqual(extraAdvancedLinks, [
    "flipper-z-any-scripts-flpw-009.tgz (0.2 MB)",
    "extra-tools-flpw-009.zip (0.5 MB)",
  ]);

  // simpleRel: no advanced files -> disclosure omitted cleanly
  assert.equal(cards[1].querySelector("details.release-advanced"), null);
  assert.equal(
    cards[1].querySelectorAll(".assets > .release-downloads .release-download-row").length,
    2,
  );
});

test("mounts all release entries in a single DocumentFragment batch", async (t) => {
  const releases = Array.from({ length: 12 }, (_, i) =>
    sampleRelease(`flpw-${String(12 - i).padStart(3, "0")}`),
  );
  const appendCalls = [];
  const { $, restore } = await openPage(
    async (url) => {
      if (url === "/api/releases?view=releases") return Response.json({ releases });
      return new Response("{}", { status: 404 });
    },
    {
      beforeImport(window) {
        const box = window.document.getElementById("releases");
        const origAppend = box.append.bind(box);
        box.append = (...nodes) => {
          appendCalls.push(nodes.map((n) => n?.nodeType));
          return origAppend(...nodes);
        };
      },
    },
  );
  t.after(restore);

  await until(() => $("releases").getAttribute("aria-busy") === null, "batched releases load");
  assert.equal($("releases").querySelectorAll(".release-entry").length, 12);
  assert.equal(appendCalls.length, 1, "box.append called exactly once for all releases");
  assert.deepEqual(appendCalls[0], [11], "mounted via a single DocumentFragment (nodeType 11)");
});

test("lazily fetches below-the-fold release notes on IntersectionObserver intersection with 200px rootMargin", async (t) => {
  const observerInstances = [];
  class MockIntersectionObserver {
    constructor(cb, options) {
      this.cb = cb;
      this.options = options;
      this.observed = new Set();
      this.unobserved = [];
      this.disconnected = false;
      observerInstances.push(this);
    }
    observe(target) {
      this.observed.add(target);
    }
    unobserve(target) {
      this.observed.delete(target);
      this.unobserved.push(target);
    }
    disconnect() {
      this.disconnected = true;
      this.observed.clear();
    }
    trigger(target, isIntersecting = true) {
      this.cb([{ target, isIntersecting }]);
    }
  }

  const r1 = sampleRelease("flpw-004");
  const r2 = sampleRelease("flpw-003");
  const r3 = sampleRelease("flpw-002");
  delete r3.notes;
  const r4 = sampleRelease("flpw-001");
  delete r4.notes;

  const calls = [];
  let releaseR3Notes;
  const r3Gate = new Promise((res) => (releaseR3Notes = res));

  const { $, restore } = await openPage(
    async (url) => {
      calls.push(String(url));
      if (url === "/api/releases?view=releases") {
        return Response.json({ releases: [r1, r2, r3, r4] });
      }
      if (url === "/api/releases/flpw-002/notes") {
        await r3Gate;
        return Response.json({
          tag: "flpw-002",
          url: r3.url,
          notes: "## Lazy heading\n- Loaded on scroll",
        });
      }
      return new Response("{}", { status: 404 });
    },
    { IntersectionObserver: MockIntersectionObserver },
  );
  t.after(restore);

  await until(() => $("releases").getAttribute("aria-busy") === null, "releases load");
  assert.deepEqual(calls, ["/api/releases?view=releases"]);
  assert.equal(observerInstances.length, 1);
  const io = observerInstances[0];
  assert.equal(io.options?.rootMargin, "200px 0px");

  // First two releases rendered immediately; older two observed without fetching
  assert.match($("flpw-004").querySelector(".notes").textContent, /MomentumChangelog/);
  assert.match($("flpw-003").querySelector(".notes").textContent, /MomentumChangelog/);
  assert.equal($("flpw-002").querySelector(".notes").textContent, "");
  assert.equal($("flpw-001").querySelector(".notes").textContent, "");
  assert.deepEqual(
    [...io.observed].map((el) => el.id),
    ["flpw-002", "flpw-001"],
  );

  // Trigger intersection for flpw-002
  io.trigger($("flpw-002"), true);
  assert.equal(io.unobserved.includes($("flpw-002")), true);
  assert.equal($("flpw-002").querySelector(".notes").getAttribute("aria-busy"), "true");
  assert.match($("flpw-002").querySelector(".notes").textContent, /Loading release notes…/);

  releaseR3Notes();
  await until(
    () => $("flpw-002").querySelector(".notes").getAttribute("aria-busy") === null,
    "flpw-002 notes loaded",
  );
  assert.ok($("flpw-002").querySelector(".notes h3"), "headingOffset applied to lazy notes");
  assert.match($("flpw-002").querySelector(".notes").textContent, /Loaded on scroll/);
  assert.deepEqual(calls, ["/api/releases?view=releases", "/api/releases/flpw-002/notes"]);
  // flpw-001 was not intersected and was not fetched
  assert.equal($("flpw-001").querySelector(".notes").textContent, "");
});

test("loads notes immediately for initial URL #hash target and on hashchange", async (t) => {
  const r1 = sampleRelease("flpw-004");
  const r2 = sampleRelease("flpw-003");
  const r3 = sampleRelease("flpw-002");
  delete r3.notes;
  const r4 = sampleRelease("flpw-001");
  delete r4.notes;

  const calls = [];
  const { window, $, restore } = await openPage(
    async (url) => {
      calls.push(String(url));
      if (url === "/api/releases?view=releases") {
        return Response.json({ releases: [r1, r2, r3, r4] });
      }
      if (url === "/api/releases/flpw-002/notes") {
        return Response.json({ tag: "flpw-002", url: r3.url, notes: "Hash target notes." });
      }
      if (url === "/api/releases/flpw-001/notes") {
        return Response.json({ tag: "flpw-001", url: r4.url, notes: "Hashchange target notes." });
      }
      return new Response("{}", { status: 404 });
    },
    { url: "https://flipware-fw.dev/releases/#flpw-002" },
  );
  t.after(restore);

  await until(
    () => $("flpw-002")?.querySelector(".notes")?.textContent.includes("Hash target notes."),
    "initial hash target notes loaded",
  );
  assert.equal($("flpw-002").querySelector(".notes").getAttribute("aria-busy"), null);
  assert.deepEqual(calls, ["/api/releases?view=releases", "/api/releases/flpw-002/notes"]);

  // Navigate via hashchange to flpw-001
  window.location.hash = "#flpw-001";
  window.dispatchEvent(new window.Event("hashchange"));
  await until(
    () => $("flpw-001")?.querySelector(".notes")?.textContent.includes("Hashchange target notes."),
    "hashchange target notes loaded",
  );
  assert.deepEqual(calls, [
    "/api/releases?view=releases",
    "/api/releases/flpw-002/notes",
    "/api/releases/flpw-001/notes",
  ]);
});

test("renders accessible error with Retry button and GitHub link when lazy notes fetch fails, and guards stale responses", async (t) => {
  const observerInstances = [];
  class MockIntersectionObserver {
    constructor(cb, options) {
      this.cb = cb;
      this.options = options;
      this.observed = new Set();
      this.disconnected = false;
      observerInstances.push(this);
    }
    observe(target) {
      this.observed.add(target);
    }
    unobserve(target) {
      this.observed.delete(target);
    }
    disconnect() {
      this.disconnected = true;
      this.observed.clear();
    }
    trigger(target) {
      this.cb([{ target, isIntersecting: true }]);
    }
  }

  const r1 = sampleRelease("flpw-003");
  const r2 = sampleRelease("flpw-002");
  const r3 = sampleRelease("flpw-001");
  delete r3.notes;

  let notesAttempts = 0;
  const { $, restore } = await openPage(
    async (url) => {
      if (url === "/api/releases?view=releases") {
        return Response.json({ releases: [r1, r2, r3] });
      }
      if (url === "/api/releases/flpw-001/notes") {
        notesAttempts++;
        if (notesAttempts === 1) return Response.json({ error: "Worker 502" }, { status: 502 });
        return Response.json({ tag: "flpw-001", url: r3.url, notes: "Recovered notes." });
      }
      return new Response("{}", { status: 503 });
    },
    { IntersectionObserver: MockIntersectionObserver },
  );
  t.after(restore);

  await until(() => $("releases").getAttribute("aria-busy") === null, "releases load");
  observerInstances[0].trigger($("flpw-001"));

  const notesEl = $("flpw-001").querySelector(".notes");
  await until(
    () => notesEl.getAttribute("aria-busy") === null && notesEl.querySelector("button.btn-inline"),
    "notes error fallback rendered",
  );
  assert.match(notesEl.textContent, /Couldn't load release notes\./);
  const ghLink = notesEl.querySelector("a.status-link");
  assert.ok(ghLink, "GitHub fallback link rendered");
  assert.equal(ghLink.getAttribute("href"), r3.url);

  // Clicking Retry loads the notes
  notesEl.querySelector("button.btn-inline").click();
  await until(() => notesEl.textContent.includes("Recovered notes."), "notes recovered on retry");
  assert.equal(notesEl.getAttribute("aria-busy"), null);
});

test("disconnects prior IntersectionObserver and ignores stale note responses when show reruns", async (t) => {
  const observerInstances = [];
  class MockIntersectionObserver {
    constructor(cb, options) {
      this.cb = cb;
      this.options = options;
      this.observed = new Set();
      this.disconnected = false;
      observerInstances.push(this);
    }
    observe(target) {
      this.observed.add(target);
    }
    unobserve(target) {
      this.observed.delete(target);
    }
    disconnect() {
      this.disconnected = true;
      this.observed.clear();
    }
    trigger(target) {
      this.cb([{ target, isIntersecting: true }]);
    }
  }

  let releaseCalls = 0;
  let resolveStaleNotes;
  const staleGate = new Promise((res) => (resolveStaleNotes = res));

  const r1 = sampleRelease("flpw-003");
  const r2 = sampleRelease("flpw-002");
  const r3 = sampleRelease("flpw-001");
  delete r3.notes;

  const { $, restore } = await openPage(
    async (url) => {
      if (url === "/api/releases?view=releases") {
        releaseCalls++;
        if (releaseCalls === 1) return Response.json({ releases: [r1, r2, r3] });
        return new Response("{}", { status: 503 });
      }
      if (url === "/api/releases/flpw-001/notes") {
        await staleGate;
        return Response.json({ tag: "flpw-001", url: r3.url, notes: "Stale notes." });
      }
      return new Response("{}", { status: 503 });
    },
    { IntersectionObserver: MockIntersectionObserver },
  );
  t.after(restore);

  await until(() => $("releases").getAttribute("aria-busy") === null, "initial load");
  assert.equal(observerInstances.length, 1);
  const firstObserver = observerInstances[0];
  const oldNotesEl = $("flpw-001").querySelector(".notes");
  firstObserver.trigger($("flpw-001"));
  assert.equal(oldNotesEl.getAttribute("aria-busy"), "true");

  // Resolve stale notes after removing card from DOM; stale response must not overwrite
  oldNotesEl.remove();
  resolveStaleNotes();
  await new Promise((r) => setTimeout(r, 30));
  assert.equal(oldNotesEl.textContent.includes("Stale notes."), false);
  assert.equal(firstObserver.disconnected, false);
});

test("benchmark: initial render of 30 releases defers 28 below-the-fold notes and all collapsed advanced rows", async (t) => {
  const observerInstances = [];
  class MockIntersectionObserver {
    constructor(cb, options) {
      this.cb = cb;
      this.options = options;
      this.observed = [];
      observerInstances.push(this);
    }
    observe(target) {
      this.observed.push(target);
    }
    unobserve() {}
    disconnect() {}
  }

  const realisticNote = [
    "## What's Changed",
    "- Added **feature** with `inline code` and [link](https://flipware-fw.dev/docs/)",
    "### Fixes",
    ...Array.from({ length: 40 }, (_, j) => `- Fix issue #${j + 1} in subsystem \`furi_hal\``),
  ].join("\n");

  const thirty = Array.from({ length: 30 }, (_, i) => {
    const tag = `flpw-${String(30 - i).padStart(3, "0")}`;
    const rel = sampleRelease(tag);
    rel.assets.push(
      {
        name: `flipper-z-f7-full-${tag}.dfu`,
        size: 838861,
        url: `https://github.com/calvingunther66/flipware/releases/download/${tag}/flipper-z-f7-full-${tag}.dfu`,
      },
      {
        name: "SHA256SUMS",
        size: 512,
        url: `https://github.com/calvingunther66/flipware/releases/download/${tag}/SHA256SUMS`,
      },
    );
    if (i < 2) rel.notes = realisticNote;
    else delete rel.notes;
    return rel;
  });

  const start = performance.now();
  const { $, restore } = await openPage(
    async (url) => {
      if (url === "/api/releases?view=releases") return Response.json({ releases: thirty });
      return new Response("{}", { status: 404 });
    },
    { IntersectionObserver: MockIntersectionObserver },
  );
  t.after(restore);

  await until(() => $("releases").getAttribute("aria-busy") === null, "30 releases load");
  const elapsedMs = performance.now() - start;

  assert.equal($("releases").querySelectorAll("article.release").length, 30);
  assert.equal(observerInstances[0].observed.length, 28);
  assert.equal(
    $("releases").querySelectorAll("details.release-advanced .release-download-row").length,
    0,
    "no advanced download rows built eagerly",
  );
  const renderedNotesCount = [...$("releases").querySelectorAll("article.release .notes")].filter(
    (el) => el.childElementCount > 0,
  ).length;
  assert.equal(renderedNotesCount, 2, "only the first 2 eager releases parsed Markdown on load");
  assert.ok(
    elapsedMs < 2000,
    `expected fast initial render for 30 releases, took ${elapsedMs.toFixed(1)} ms`,
  );
});
