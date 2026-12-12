// The release-list loader shared by /update/ and /releases/.
import { test } from "node:test";
import assert from "node:assert/strict";

import { loadReleases, REPO } from "../public/js/releases-api.js";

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

test("falls back to GitHub's API when the site's copy fails, keeping the checksum", async () => {
  const { fn, calls } = mock({
    "/api/releases": () => Response.json({ error: "Couldn't reach GitHub: GitHub answered 403" }, { status: 502 }),
    [`https://api.github.com/repos/${REPO}/releases?per_page=30`]: () => Response.json([ghRelease, draft]),
    "/api/download/flpw-test/SHA256SUMS": () => new Response(`${SUM}  ${PKG}\n${"b".repeat(64)}  other.zip\n`),
  });
  const got = await loadReleases(fn);
  assert.equal(got.source, "github");
  assert.equal(got.releases.length, 1, "drafts are left out");
  const r = got.releases[0];
  assert.equal(r.tag, "flpw-test");
  assert.deepEqual(r.package, { name: PKG, size: 123, sha256: SUM });
  assert.equal(r.assets.length, 2);
  assert.ok(!("hasSums" in r));
  assert.ok(calls.includes("/api/download/flpw-test/SHA256SUMS"));
});

test("when both fail, the error names both causes", async () => {
  const { fn } = mock({
    "/api/releases": () => Response.json({ error: "Couldn't reach GitHub: GitHub answered 403" }, { status: 502 }),
    [`https://api.github.com/repos/${REPO}/releases?per_page=30`]: () => new Response("{}", { status: 403 }),
  });
  await assert.rejects(loadReleases(fn), /GitHub answered 403.*asking GitHub directly: GitHub answered 403/);
});

test("a missing SHA256SUMS leaves the checksum out rather than failing", async () => {
  const noSums = { ...ghRelease, assets: [ghRelease.assets[0]] };
  const { fn } = mock({
    "/api/releases": () => new Response("oops", { status: 500 }),
    [`https://api.github.com/repos/${REPO}/releases?per_page=30`]: () => Response.json([noSums]),
  });
  const got = await loadReleases(fn);
  assert.equal(got.releases[0].package.sha256, undefined);
});

test("view=installer requests /api/releases?view=installer", async () => {
  const slim = [{ tag: "flpw-test", name: "flpw-test", prerelease: false, date: "2026-12-07T00:00:00Z", package: { name: PKG, size: 123, sha256: SUM } }];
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

test("view=installer falls back to GitHub and trims to installer fields with checksum", async () => {
  const noPkg = { ...ghRelease, tag_name: "flpw-empty", name: "flpw-empty", assets: [] };
  const { fn, calls } = mock({
    "/api/releases?view=installer": () => Response.json({ error: "Couldn't reach GitHub: GitHub answered 403" }, { status: 502 }),
    [`https://api.github.com/repos/${REPO}/releases?per_page=30`]: () => Response.json([ghRelease, draft, noPkg]),
    "/api/download/flpw-test/SHA256SUMS": () => new Response(`${SUM}  ${PKG}\n`),
  });
  const got = await loadReleases(fn, { view: "installer" });
  assert.equal(got.source, "github");
  assert.deepEqual(got.releases, [
    {
      tag: "flpw-test",
      name: "flpw-test",
      prerelease: false,
      date: "2026-12-07T00:00:00Z",
      package: { name: PKG, size: 123, sha256: SUM },
    },
    {
      tag: "flpw-empty",
      name: "flpw-empty",
      prerelease: false,
      date: "2026-12-07T00:00:00Z",
      package: null,
    },
  ]);
  assert.ok(calls.includes("/api/releases?view=installer"));
  assert.ok(calls.includes("/api/download/flpw-test/SHA256SUMS"));
});
