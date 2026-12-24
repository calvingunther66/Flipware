// The release-list loader shared by /update/ and /releases/.
import { test } from "node:test";
import assert from "node:assert/strict";

import {
  loadReleases,
  loadReleaseNotes,
  loadPackageSha256,
  loadDfuSha256,
  classifyChannel,
  directoryChannel,
  buildMobileInstallUrl,
  buildCustomMobileInstallUrl,
  trimRelease,
  REPO,
} from "../public/js/releases-api.js";

const SUM = "a".repeat(64);
const PKG = "flipper-z-f7-update-flpw-test.tgz";
const ghRelease = {
  tag_name: "flpw-test",
  name: "flpw-test",
  draft: false,
  prerelease: false,
  published_at: "2026-12-07T00:00:00Z",
  html_url: `https://github.com/${REPO}/releases/tag/flpw-test`,
  body: "Notes",
  assets: [
    {
      name: PKG,
      size: 123,
      browser_download_url: `https://github.com/${REPO}/releases/download/flpw-test/${PKG}`,
    },
    {
      name: "SHA256SUMS",
      size: 99,
      browser_download_url: `https://github.com/${REPO}/releases/download/flpw-test/SHA256SUMS`,
    },
  ],
};
const draft = { ...ghRelease, tag_name: "draft-one", draft: true };

function mock(routes) {
  const calls = [];
  const fn = async (url) => {
    calls.push(String(url));
    const r = routes[String(url)];
    return r ? r() : new Response("{}", { status: 404 });
  };
  return { fn, calls };
}

test("uses the site's /api/releases when it works, and asks GitHub nothing", async () => {
  const site = [{ tag: "flpw-test", package: { name: PKG, sha256: SUM } }];
  const { fn, calls } = mock({ "/api/releases": () => Response.json({ releases: site }) });
  const got = await loadReleases(fn);
  assert.equal(got.source, "site");
  assert.deepEqual(got.releases, site);
  assert.deepEqual(calls, ["/api/releases"]);
});

test("falls back to GitHub's API when the site's copy fails, without eager SHA256SUMS fetches", async () => {
  const { fn, calls } = mock({
    "/api/releases": () =>
      Response.json({ error: "Couldn't reach GitHub: GitHub answered 403" }, { status: 502 }),
    [`https://api.github.com/repos/${REPO}/releases?per_page=30`]: () =>
      Response.json([ghRelease, draft]),
  });
  const got = await loadReleases(fn);
  assert.equal(got.source, "github");
  assert.equal(got.releases.length, 1, "drafts are left out");
  const r = got.releases[0];
  assert.equal(r.tag, "flpw-test");
  assert.deepEqual(r.package, { name: PKG, size: 123 });
  assert.equal(r.assets.length, 2);
  assert.ok(r.assets.some((a) => a.name === "SHA256SUMS"));
  assert.ok(!("hasSums" in r));
  assert.deepEqual(calls, [
    "/api/releases",
    `https://api.github.com/repos/${REPO}/releases?per_page=30`,
  ]);
  assert.ok(!calls.some((u) => u.includes("SHA256SUMS")));
});

test("GitHub fallback makes 0 SHA256SUMS requests even with 30 releases (regression)", async () => {
  const thirty = Array.from({ length: 30 }, (_, i) => {
    const tag = `flpw-${String(i + 1).padStart(3, "0")}`;
    const pkg = `flipper-z-f7-update-${tag}.tgz`;
    return {
      ...ghRelease,
      tag_name: tag,
      name: tag,
      assets: [
        {
          name: pkg,
          size: 123,
          browser_download_url: `https://github.com/${REPO}/releases/download/${tag}/${pkg}`,
        },
        {
          name: "SHA256SUMS",
          size: 99,
          browser_download_url: `https://github.com/${REPO}/releases/download/${tag}/SHA256SUMS`,
        },
      ],
    };
  });
  const { fn, calls } = mock({
    "/api/releases": () => Response.json({ error: "rate limited" }, { status: 502 }),
    [`https://api.github.com/repos/${REPO}/releases?per_page=30`]: () => Response.json(thirty),
  });
  const got = await loadReleases(fn);
  assert.equal(got.source, "github");
  assert.equal(got.releases.length, 30);
  assert.equal(calls.length, 2);
  assert.ok(!calls.some((u) => u.includes("SHA256SUMS")));
});

test("when both fail, the error names both causes", async () => {
  const { fn } = mock({
    "/api/releases": () =>
      Response.json({ error: "Couldn't reach GitHub: GitHub answered 403" }, { status: 502 }),
    [`https://api.github.com/repos/${REPO}/releases?per_page=30`]: () =>
      new Response("{}", { status: 403 }),
  });
  await assert.rejects(
    loadReleases(fn),
    /GitHub answered 403.*asking GitHub directly: GitHub answered 403/,
  );
});

test("loadPackageSha256 resolves and caches checksum on demand", async () => {
  const { fn, calls } = mock({
    "/api/download/flpw-test/SHA256SUMS": () =>
      new Response(`${SUM}  ${PKG}\n${"b".repeat(64)}  other.zip\n`),
  });
  const release = {
    tag: "flpw-test",
    package: { name: PKG, size: 123 },
    assets: [{ name: PKG }, { name: "SHA256SUMS" }],
  };
  const first = await loadPackageSha256(release, fn);
  assert.equal(first, SUM);
  assert.equal(release.package.sha256, SUM);
  assert.deepEqual(calls, ["/api/download/flpw-test/SHA256SUMS"]);

  // Second call uses the cached value on release.package.sha256 without refetching.
  const second = await loadPackageSha256(release, fn);
  assert.equal(second, SUM);
  assert.equal(calls.length, 1);
});

test("loadPackageSha256 skips fetch when SHA256SUMS asset is absent", async () => {
  const { fn, calls } = mock({});
  const release = {
    tag: "flpw-test",
    package: { name: PKG, size: 123 },
    assets: [{ name: PKG }],
  };
  const sha = await loadPackageSha256(release, fn);
  assert.equal(sha, null);
  assert.equal(calls.length, 0);
});

test("loadPackageSha256 throws on HTTP error or network failure when SHA256SUMS is listed", async () => {
  const { fn } = mock({
    "/api/download/flpw-test/SHA256SUMS": () =>
      Response.json({ error: "GitHub answered 502 for SHA256SUMS" }, { status: 502 }),
  });
  const release = {
    tag: "flpw-test",
    package: { name: PKG, size: 123 },
    assets: [{ name: PKG }, { name: "SHA256SUMS" }],
  };
  await assert.rejects(loadPackageSha256(release, fn), /GitHub answered 502 for SHA256SUMS/);
  assert.equal(release.package.sha256, undefined);

  const netErr = async () => {
    throw new TypeError("Failed to fetch");
  };
  await assert.rejects(loadPackageSha256(release, netErr), /Failed to fetch/);
  assert.equal(release.package.sha256, undefined);
});

test("view=installer requests /api/releases?view=installer", async () => {
  const slim = [
    {
      tag: "flpw-test",
      name: "flpw-test",
      prerelease: false,
      date: "2026-12-07T00:00:00Z",
      package: { name: PKG, size: 123 },
      hasSums: true,
    },
  ];
  const { fn, calls } = mock({
    "/api/releases?view=installer": () => Response.json({ releases: slim }),
  });
  const got = await loadReleases(fn, { view: "installer" });
  assert.equal(got.source, "site");
  assert.deepEqual(got.releases, slim);
  assert.deepEqual(calls, ["/api/releases?view=installer"]);

  const gotObj = await loadReleases({ view: "installer", fetchFn: fn });
  assert.equal(gotObj.source, "site");
  assert.deepEqual(gotObj.releases, slim);
  assert.deepEqual(calls, ["/api/releases?view=installer", "/api/releases?view=installer"]);
});

test("view=installer falls back to GitHub and trims to installer fields without eager SHA256SUMS fetches", async () => {
  const noPkg = { ...ghRelease, tag_name: "flpw-empty", name: "flpw-empty", assets: [] };
  const { fn, calls } = mock({
    "/api/releases?view=installer": () =>
      Response.json({ error: "Couldn't reach GitHub: GitHub answered 403" }, { status: 502 }),
    [`https://api.github.com/repos/${REPO}/releases?per_page=30`]: () =>
      Response.json([ghRelease, draft, noPkg]),
  });
  const got = await loadReleases(fn, { view: "installer" });
  assert.equal(got.source, "github");
  assert.deepEqual(got.releases, [
    {
      tag: "flpw-test",
      name: "flpw-test",
      prerelease: false,
      channel: "release",
      date: "2026-12-07T00:00:00Z",
      package: { name: PKG, size: 123 },
      hasSums: true,
    },
    {
      tag: "flpw-empty",
      name: "flpw-empty",
      prerelease: false,
      channel: "release",
      date: "2026-12-07T00:00:00Z",
      package: null,
      hasSums: false,
    },
  ]);
  assert.deepEqual(calls, [
    "/api/releases?view=installer",
    `https://api.github.com/repos/${REPO}/releases?per_page=30`,
  ]);
  assert.ok(!calls.some((u) => u.includes("SHA256SUMS")));
});

test("loadPackageSha256 respects hasSums on installer-view releases without assets", async () => {
  const { fn, calls } = mock({
    "/api/download/flpw-test/SHA256SUMS": () => new Response(`${SUM}  ${PKG}\n`),
  });
  const withoutSums = { tag: "flpw-no-sums", package: { name: PKG, size: 123 }, hasSums: false };
  assert.equal(await loadPackageSha256(withoutSums, fn), null);
  assert.equal(calls.length, 0);

  const withSums = { tag: "flpw-test", package: { name: PKG, size: 123 }, hasSums: true };
  assert.equal(await loadPackageSha256(withSums, fn), SUM);
  assert.equal(withSums.package.sha256, SUM);
  assert.deepEqual(calls, ["/api/download/flpw-test/SHA256SUMS"]);
});

test("GitHub fallback classifies dev, rc, and release channels and resolves flpw-dev checksum", async () => {
  const devPkg = "flipper-z-f7-update-flpw-dev-a1b2c3d4.tgz";
  const devSum = "d".repeat(64);
  const devGh = {
    tag_name: "flpw-dev",
    name: "flpw-dev-a1b2c3d4",
    draft: false,
    prerelease: true,
    published_at: "2026-12-12T00:00:00Z",
    html_url: `https://github.com/${REPO}/releases/tag/flpw-dev`,
    body: "Unreleased notes",
    assets: [
      {
        name: devPkg,
        size: 456,
        browser_download_url: `https://github.com/${REPO}/releases/download/flpw-dev/${devPkg}`,
      },
      {
        name: "SHA256SUMS",
        size: 99,
        browser_download_url: `https://github.com/${REPO}/releases/download/flpw-dev/SHA256SUMS`,
      },
    ],
  };
  const rcGh = {
    ...ghRelease,
    tag_name: "flpw-003-rc1",
    name: "flpw-003-rc1",
    prerelease: true,
  };
  const { fn } = mock({
    "/api/releases?view=installer": () => Response.json({ error: "rate limited" }, { status: 502 }),
    [`https://api.github.com/repos/${REPO}/releases?per_page=30`]: () =>
      Response.json([devGh, rcGh, ghRelease]),
    "/api/download/flpw-dev/SHA256SUMS": () => new Response(`${devSum}  ${devPkg}\n`),
  });
  const got = await loadReleases(fn, { view: "installer" });
  assert.equal(got.source, "github");
  assert.deepEqual(
    got.releases.map((r) => [r.tag, r.channel]),
    [
      ["flpw-dev", "dev"],
      ["flpw-003-rc1", "rc"],
      ["flpw-test", "release"],
    ],
  );
  assert.equal(classifyChannel({ tag_name: "flpw-dev" }), "dev");
  const devEntry = got.releases[0];
  assert.equal(await loadPackageSha256(devEntry, fn), devSum);
  assert.equal(devEntry.package.sha256, devSum);
});

test("directoryChannel maps release, rc, and dev to release, release-candidate, and development", () => {
  assert.equal(directoryChannel({ tag: "flpw-002", prerelease: false }), "release");
  assert.equal(directoryChannel({ tag: "flpw-003-rc1", prerelease: true }), "release-candidate");
  assert.equal(directoryChannel({ tag: "flpw-003-rc2", prerelease: false }), "release-candidate");
  assert.equal(directoryChannel({ tag: "flpw-dev", prerelease: true }), "development");

  const rcUrl = buildMobileInstallUrl({
    tag: "flpw-003-rc1",
    prerelease: true,
    package: { name: "flipper-z-f7-update-flpw-003-rc1.tgz" },
  });
  assert.equal(new URL(rcUrl).searchParams.get("channel"), "release-candidate");

  const devUrl = buildMobileInstallUrl({
    tag: "flpw-dev",
    prerelease: true,
    package: { name: "flipper-z-f7-update-flpw-dev-1fb7d83f.tgz" },
  });
  assert.equal(new URL(devUrl).searchParams.get("channel"), "development");
});

test("trimRelease picks newest multi-asset flpw-dev archive by timestamp and loadPackageSha256 resolves its digest", async () => {
  const oldPkg = "flipper-z-f7-update-flpw-dev-0d74f7dd.tgz";
  const newPkg = "flipper-z-f7-update-flpw-dev-1fb7d83f.tgz";
  const newSum = "e".repeat(64);
  const multiDev = {
    tag_name: "flpw-dev",
    name: "flpw-dev-1fb7d83f",
    draft: false,
    prerelease: true,
    published_at: "2026-12-12T00:00:00Z",
    html_url: `https://github.com/${REPO}/releases/tag/flpw-dev`,
    body: "Dev notes",
    assets: [
      {
        name: oldPkg,
        size: 100,
        created_at: "2026-12-01T00:00:00Z",
        updated_at: "2026-12-01T00:00:00Z",
        browser_download_url: `https://github.com/${REPO}/releases/download/flpw-dev/${oldPkg}`,
      },
      {
        name: newPkg,
        size: 200,
        created_at: "2026-12-12T00:00:00Z",
        updated_at: "2026-12-12T00:00:00Z",
        browser_download_url: `https://github.com/${REPO}/releases/download/flpw-dev/${newPkg}`,
      },
      {
        name: "SHA256SUMS",
        size: 99,
        created_at: "2026-12-12T00:00:00Z",
        updated_at: "2026-12-12T00:00:00Z",
        browser_download_url: `https://github.com/${REPO}/releases/download/flpw-dev/SHA256SUMS`,
      },
    ],
  };

  const trimmed = trimRelease(multiDev);
  assert.deepEqual(trimmed.package, { name: newPkg, size: 200 });
  assert.equal(trimmed.assets[0].updated_at, "2026-12-01T00:00:00Z");
  assert.equal(trimmed.assets[1].created_at, "2026-12-12T00:00:00Z");

  const { fn } = mock({
    "/api/download/flpw-dev/SHA256SUMS": () => new Response(`${newSum}  ${newPkg}\n`),
  });
  assert.equal(await loadPackageSha256(trimmed, fn), newSum);
  assert.equal(trimmed.package.sha256, newSum);
});

test("loadReleaseNotes fetches /api/releases/<tag>/notes, caches notes and url on release, and skips refetching", async () => {
  const { fn, calls } = mock({
    "/api/releases/flpw-test/notes": () =>
      Response.json({
        tag: "flpw-test",
        url: `https://github.com/${REPO}/releases/tag/flpw-test`,
        notes: "## Changes\n- Fixed thing",
      }),
    "/api/releases/flpw-empty/notes": () =>
      Response.json({
        tag: "flpw-empty",
        url: `https://github.com/${REPO}/releases/tag/flpw-empty`,
        notes: "",
      }),
  });

  const rel = { tag: "flpw-test", package: { name: PKG, size: 123 } };
  const first = await loadReleaseNotes(rel, fn);
  assert.deepEqual(first, {
    tag: "flpw-test",
    url: `https://github.com/${REPO}/releases/tag/flpw-test`,
    notes: "## Changes\n- Fixed thing",
    source: "site",
  });
  assert.equal(rel.notes, "## Changes\n- Fixed thing");
  assert.equal(rel.url, `https://github.com/${REPO}/releases/tag/flpw-test`);
  assert.deepEqual(calls, ["/api/releases/flpw-test/notes"]);

  // Second call returns cached notes with 0 additional fetches.
  const second = await loadReleaseNotes(rel, fn);
  assert.equal(second.source, "cache");
  assert.equal(second.notes, "## Changes\n- Fixed thing");
  assert.equal(calls.length, 1);

  // Empty notes are also cached and not refetched.
  const emptyRel = { tag: "flpw-empty" };
  const e1 = await loadReleaseNotes(emptyRel, fn);
  assert.equal(e1.notes, "");
  assert.equal(emptyRel.notes, "");
  const e2 = await loadReleaseNotes(emptyRel, fn);
  assert.equal(e2.source, "cache");
  assert.equal(calls.length, 2);
});

test("loadReleaseNotes falls back to GitHub single-release tag endpoint on HTTP 502 and truncates to 20,000 chars", async () => {
  const longBody = "A".repeat(25000);
  const { fn, calls } = mock({
    "/api/releases/flpw-test/notes": () =>
      Response.json({ error: "Couldn't reach GitHub" }, { status: 502 }),
    [`https://api.github.com/repos/${REPO}/releases/tags/flpw-test`]: () =>
      Response.json({ ...ghRelease, body: longBody }),
  });

  const rel = { tag: "flpw-test" };
  const got = await loadReleaseNotes(rel, fn);
  assert.equal(got.source, "github");
  assert.equal(got.tag, "flpw-test");
  assert.equal(got.url, `https://github.com/${REPO}/releases/tag/flpw-test`);
  assert.equal(got.notes.length, 20000);
  assert.equal(rel.notes.length, 20000);
  assert.equal(rel.url, `https://github.com/${REPO}/releases/tag/flpw-test`);
  assert.deepEqual(calls, [
    "/api/releases/flpw-test/notes",
    `https://api.github.com/repos/${REPO}/releases/tags/flpw-test`,
  ]);
});

test("loadReleaseNotes throws naming both causes when both site and GitHub fail", async () => {
  const { fn } = mock({
    "/api/releases/flpw-test/notes": () => Response.json({ error: "Worker 502" }, { status: 502 }),
    [`https://api.github.com/repos/${REPO}/releases/tags/flpw-test`]: () =>
      new Response("{}", { status: 403 }),
  });
  await assert.rejects(
    loadReleaseNotes({ tag: "flpw-test" }, fn),
    /Worker 502.*asking GitHub directly: GitHub answered 403/,
  );
});

test("GitHub fallback trimRelease parses valid sha256 asset.digest into lowercase asset.sha256", async () => {
  const upper = "ABCDEF01".repeat(8);
  const lower = upper.toLowerCase();
  const ghWithDigest = {
    ...ghRelease,
    tag_name: "flpw-digest",
    name: "flpw-digest",
    assets: [
      {
        name: PKG,
        size: 123,
        browser_download_url: `https://github.com/${REPO}/releases/download/flpw-digest/${PKG}`,
        digest: `sha256:${upper}`,
      },
      {
        name: "flipper-z-f7-update-flpw-digest.zip",
        size: 150,
        browser_download_url: `https://github.com/${REPO}/releases/download/flpw-digest/flipper-z-f7-update-flpw-digest.zip`,
        digest: "sha512:not-sha256",
      },
      {
        name: "SHA256SUMS",
        size: 99,
        browser_download_url: `https://github.com/${REPO}/releases/download/flpw-digest/SHA256SUMS`,
        digest: "sha256:short",
      },
    ],
  };
  const { fn } = mock({
    "/api/releases": () => Response.json({ error: "rate limited" }, { status: 502 }),
    [`https://api.github.com/repos/${REPO}/releases?per_page=30`]: () =>
      Response.json([ghWithDigest]),
  });

  const got = await loadReleases(fn);
  assert.equal(got.source, "github");
  assert.equal(got.releases.length, 1);
  assert.deepEqual(got.releases[0], trimRelease(ghWithDigest));
  assert.equal(got.releases[0].assets[0].sha256, lower);
  assert.equal("sha256" in got.releases[0].assets[1], false);
  assert.equal("sha256" in got.releases[0].assets[2], false);
});

test("view=vgm requests /api/releases?view=vgm and applies matching projection on GitHub fallback", async () => {
  const vgmSlim = [
    {
      tag: "flpw-003",
      name: "Flipware 0.3",
      assets: [
        {
          name: "flipware-vgm-flpw-003.uf2",
          url: `https://github.com/${REPO}/releases/download/flpw-003/flipware-vgm-flpw-003.uf2`,
        },
      ],
    },
  ];
  const { fn: siteFn, calls: siteCalls } = mock({
    "/api/releases?view=vgm": () => Response.json({ releases: vgmSlim }),
  });
  const gotSite = await loadReleases({ view: "vgm", fetchFn: siteFn });
  assert.equal(gotSite.source, "site");
  assert.deepEqual(gotSite.releases, vgmSlim);
  assert.deepEqual(siteCalls, ["/api/releases?view=vgm"]);

  // GitHub fallback finds the first .uf2 release and returns only { tag, name, assets: [{ name, url }] }
  const withUf2 = {
    ...ghRelease,
    tag_name: "flpw-003",
    name: "Flipware 0.3",
    assets: [
      ...ghRelease.assets,
      {
        name: "flipware-vgm-flpw-003.uf2",
        size: 524288,
        updated_at: "2026-12-10T00:00:00Z",
        browser_download_url: `https://github.com/${REPO}/releases/download/flpw-003/flipware-vgm-flpw-003.uf2`,
      },
    ],
  };
  const olderUf2 = {
    ...ghRelease,
    tag_name: "flpw-001",
    name: "Flipware 0.1",
    assets: [
      {
        name: "flipware-vgm-flpw-001.uf2",
        size: 500000,
        browser_download_url: `https://github.com/${REPO}/releases/download/flpw-001/flipware-vgm-flpw-001.uf2`,
      },
    ],
  };
  const { fn: fbFn, calls: fbCalls } = mock({
    "/api/releases?view=vgm": () => Response.json({ error: "rate limited" }, { status: 502 }),
    [`https://api.github.com/repos/${REPO}/releases?per_page=30`]: () =>
      Response.json([ghRelease, withUf2, olderUf2]),
  });
  const gotFb = await loadReleases(fbFn, { view: "vgm" });
  assert.equal(gotFb.source, "github");
  assert.deepEqual(gotFb.releases, vgmSlim);
  assert.deepEqual(fbCalls, [
    "/api/releases?view=vgm",
    `https://api.github.com/repos/${REPO}/releases?per_page=30`,
  ]);

  // GitHub fallback returns empty array when no .uf2 asset exists
  const { fn: emptyFn } = mock({
    "/api/releases?view=vgm": () => Response.json({ error: "rate limited" }, { status: 502 }),
    [`https://api.github.com/repos/${REPO}/releases?per_page=30`]: () => Response.json([ghRelease]),
  });
  const gotEmpty = await loadReleases(emptyFn, { view: "vgm" });
  assert.equal(gotEmpty.source, "github");
  assert.deepEqual(gotEmpty.releases, []);
});

test("view=releases requests /api/releases?view=releases and applies matching projection on GitHub fallback", async () => {
  const siteList = [
    {
      tag: "flpw-test",
      name: "flpw-test",
      prerelease: false,
      channel: "release",
      date: "2026-12-07T00:00:00Z",
      url: `https://github.com/${REPO}/releases/tag/flpw-test`,
      notes: "Notes",
      package: { name: PKG, size: 123 },
      assets: [
        {
          name: PKG,
          size: 123,
          url: `https://github.com/${REPO}/releases/download/flpw-test/${PKG}`,
        },
      ],
    },
  ];
  const { fn: siteFn, calls: siteCalls } = mock({
    "/api/releases?view=releases": () => Response.json({ releases: siteList }),
  });
  const gotSite = await loadReleases({ view: "releases", fetchFn: siteFn });
  assert.equal(gotSite.source, "site");
  assert.deepEqual(gotSite.releases, siteList);
  assert.deepEqual(siteCalls, ["/api/releases?view=releases"]);

  // GitHub fallback drops flpw-dev, .fap, catalog.json, and extra asset timestamps
  const devGh = {
    ...ghRelease,
    tag_name: "flpw-dev",
    name: "flpw-dev-1234",
    prerelease: true,
  };
  const taggedGh = {
    ...ghRelease,
    assets: [
      {
        name: PKG,
        size: 123,
        created_at: "2026-12-07T00:00:00Z",
        updated_at: "2026-12-07T00:00:00Z",
        browser_download_url: `https://github.com/${REPO}/releases/download/flpw-test/${PKG}`,
      },
      {
        name: "SHA256SUMS",
        size: 99,
        browser_download_url: `https://github.com/${REPO}/releases/download/flpw-test/SHA256SUMS`,
      },
      {
        name: "flipware-auth-macos.tar.gz",
        size: 1000,
        updated_at: "2026-12-07T00:00:00Z",
        browser_download_url: `https://github.com/${REPO}/releases/download/flpw-test/flipware-auth-macos.tar.gz`,
      },
      {
        name: "catalog.json",
        size: 500,
        browser_download_url: `https://github.com/${REPO}/releases/download/flpw-test/catalog.json`,
      },
      {
        name: "demo.fap",
        size: 2048,
        browser_download_url: `https://github.com/${REPO}/releases/download/flpw-test/demo.fap`,
      },
    ],
  };
  const { fn: fbFn, calls: fbCalls } = mock({
    "/api/releases?view=releases": () => Response.json({ error: "rate limited" }, { status: 502 }),
    [`https://api.github.com/repos/${REPO}/releases?per_page=30`]: () =>
      Response.json([devGh, draft, taggedGh]),
  });
  const gotFb = await loadReleases(fbFn, { view: "releases" });
  assert.equal(gotFb.source, "github");
  assert.equal(gotFb.releases.length, 1);
  assert.equal(gotFb.releases[0].tag, "flpw-test");
  assert.deepEqual(
    gotFb.releases[0].assets.map((a) => a.name),
    [PKG, "SHA256SUMS", "flipware-auth-macos.tar.gz"],
  );
  for (const a of gotFb.releases[0].assets) {
    assert.deepEqual(Object.keys(a).sort(), ["name", "size", "url"]);
  }
  assert.deepEqual(fbCalls, [
    "/api/releases?view=releases",
    `https://api.github.com/repos/${REPO}/releases?per_page=30`,
  ]);
});

test("view=releases GitHub fallback keeps inline notes only for the first 2 tagged releases", async () => {
  const devGh = {
    ...ghRelease,
    tag_name: "flpw-dev",
    name: "flpw-dev-1234",
    prerelease: true,
    body: "Dev body",
  };
  const tagged = ["flpw-004", "flpw-003", "flpw-002", "flpw-001"].map((tag) => ({
    ...ghRelease,
    tag_name: tag,
    name: tag,
    body: `Notes for ${tag}`,
  }));
  const { fn } = mock({
    "/api/releases?view=releases": () => Response.json({ error: "rate limited" }, { status: 502 }),
    [`https://api.github.com/repos/${REPO}/releases?per_page=30`]: () =>
      Response.json([devGh, draft, ...tagged]),
  });

  const got = await loadReleases(fn, { view: "releases" });
  assert.equal(got.source, "github");
  assert.deepEqual(
    got.releases.map((r) => r.tag),
    ["flpw-004", "flpw-003", "flpw-002", "flpw-001"],
  );
  assert.equal(got.releases[0].notes, "Notes for flpw-004");
  assert.equal(got.releases[1].notes, "Notes for flpw-003");
  assert.equal("notes" in got.releases[2], false);
  assert.equal("notes" in got.releases[3], false);
});

test("trimRelease and view=installer expose full .dfu asset metadata and loadDfuSha256 resolves and caches checksum", async () => {
  const dfuName = "flipper-z-f7-full-flpw-test.dfu";
  const dfuSum = "f".repeat(64);
  const ghWithDfu = {
    ...ghRelease,
    assets: [
      ...ghRelease.assets,
      {
        name: dfuName,
        size: 1048576,
        browser_download_url: `https://github.com/${REPO}/releases/download/flpw-test/${dfuName}`,
      },
    ],
  };

  const trimmed = trimRelease(ghWithDfu);
  assert.deepEqual(trimmed.dfu, { name: dfuName, size: 1048576 });

  const { fn, calls } = mock({
    "/api/releases?view=installer": () => Response.json({ error: "rate limited" }, { status: 502 }),
    [`https://api.github.com/repos/${REPO}/releases?per_page=30`]: () => Response.json([ghWithDfu]),
    "/api/download/flpw-test/SHA256SUMS": () =>
      new Response(`${SUM}  ${PKG}\n${dfuSum}  ${dfuName}\n`),
  });

  const got = await loadReleases(fn, { view: "installer" });
  assert.equal(got.source, "github");
  assert.deepEqual(got.releases[0].dfu, { name: dfuName, size: 1048576 });

  const sha1 = await loadDfuSha256(got.releases[0], fn);
  assert.equal(sha1, dfuSum);
  assert.equal(got.releases[0].dfu.sha256, dfuSum);

  // Cached on second call
  const callsBefore = calls.length;
  const sha2 = await loadDfuSha256(got.releases[0], fn);
  assert.equal(sha2, dfuSum);
  assert.equal(calls.length, callsBefore);

  // Returns null without fetching when release has no DFU or no SHA256SUMS
  assert.equal(await loadDfuSha256({ tag: "x", dfu: null, hasSums: true }, fn), null);
  assert.equal(
    await loadDfuSha256({ tag: "x", dfu: { name: dfuName, size: 10 }, hasSums: false }, fn),
    null,
  );
  assert.equal(calls.length, callsBefore);
});

test("buildCustomMobileInstallUrl builds Flipper Lab universal link for custom .tgz URLs", () => {
  assert.equal(buildCustomMobileInstallUrl(""), "");
  assert.equal(buildCustomMobileInstallUrl("   "), "");
  assert.equal(
    buildCustomMobileInstallUrl("https://example.com/custom.tgz"),
    `https://lab.flipper.net/?url=${encodeURIComponent("https://example.com/custom.tgz")}&channel=custom`,
  );
  assert.equal(
    buildCustomMobileInstallUrl("https://example.com/my-custom-fw.tgz", {
      version: "my-custom-fw.tgz",
    }),
    `https://lab.flipper.net/?url=${encodeURIComponent("https://example.com/my-custom-fw.tgz")}&channel=custom&version=my-custom-fw.tgz`,
  );
});
