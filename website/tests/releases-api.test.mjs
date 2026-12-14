// The release-list loader shared by /update/ and /releases/.
import { test } from "node:test";
import assert from "node:assert/strict";

import { loadReleases, loadPackageSha256, classifyChannel, REPO } from "../public/js/releases-api.js";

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
    { name: PKG, size: 123, browser_download_url: `https://github.com/${REPO}/releases/download/flpw-test/${PKG}` },
    { name: "SHA256SUMS", size: 99, browser_download_url: `https://github.com/${REPO}/releases/download/flpw-test/SHA256SUMS` },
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
    "/api/releases": () => Response.json({ error: "Couldn't reach GitHub: GitHub answered 403" }, { status: 502 }),
    [`https://api.github.com/repos/${REPO}/releases?per_page=30`]: () => Response.json([ghRelease, draft]),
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
  assert.deepEqual(calls, ["/api/releases", `https://api.github.com/repos/${REPO}/releases?per_page=30`]);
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
        { name: pkg, size: 123, browser_download_url: `https://github.com/${REPO}/releases/download/${tag}/${pkg}` },
        { name: "SHA256SUMS", size: 99, browser_download_url: `https://github.com/${REPO}/releases/download/${tag}/SHA256SUMS` },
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
    "/api/releases": () => Response.json({ error: "Couldn't reach GitHub: GitHub answered 403" }, { status: 502 }),
    [`https://api.github.com/repos/${REPO}/releases?per_page=30`]: () => new Response("{}", { status: 403 }),
  });
  await assert.rejects(loadReleases(fn), /GitHub answered 403.*asking GitHub directly: GitHub answered 403/);
});

test("loadPackageSha256 resolves and caches checksum on demand", async () => {
  const { fn, calls } = mock({
    "/api/download/flpw-test/SHA256SUMS": () => new Response(`${SUM}  ${PKG}\n${"b".repeat(64)}  other.zip\n`),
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
    "/api/download/flpw-test/SHA256SUMS": () => Response.json({ error: "GitHub answered 502 for SHA256SUMS" }, { status: 502 }),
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
  const slim = [{ tag: "flpw-test", name: "flpw-test", prerelease: false, date: "2026-12-07T00:00:00Z", package: { name: PKG, size: 123 }, hasSums: true }];
  const { fn, calls } = mock({ "/api/releases?view=installer": () => Response.json({ releases: slim }) });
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
    "/api/releases?view=installer": () => Response.json({ error: "Couldn't reach GitHub: GitHub answered 403" }, { status: 502 }),
    [`https://api.github.com/repos/${REPO}/releases?per_page=30`]: () => Response.json([ghRelease, draft, noPkg]),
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
  assert.deepEqual(calls, ["/api/releases?view=installer", `https://api.github.com/repos/${REPO}/releases?per_page=30`]);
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
      { name: devPkg, size: 456, browser_download_url: `https://github.com/${REPO}/releases/download/flpw-dev/${devPkg}` },
      { name: "SHA256SUMS", size: 99, browser_download_url: `https://github.com/${REPO}/releases/download/flpw-dev/SHA256SUMS` },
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
    [`https://api.github.com/repos/${REPO}/releases?per_page=30`]: () => Response.json([devGh, rcGh, ghRelease]),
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
