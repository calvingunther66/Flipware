// Tests for the site Worker (src/worker.js) with GitHub mocked out.
import test from "node:test";
import assert from "node:assert/strict";
import { selectAsset } from "../public/js/releases-shared.js";
import worker, {
  parseSums,
  trimRelease,
  toReleasesPageRelease,
  toVgmRelease,
  classifyChannel,
  buildDirectory,
  mergeCatalogApps,
  REPO,
  ASSET_PACKS_URL,
  FLIPPER_CATALOG_ORIGIN,
  FLIPPER_CATEGORIES,
} from "../src/worker.js";

const SHA = "a".repeat(64);
const RELEASES = [
  {
    tag_name: "flpw-002",
    name: "flpw-002",
    prerelease: false,
    draft: false,
    published_at: "2026-12-07T00:00:00Z",
    html_url: `https://github.com/${REPO}/releases/tag/flpw-002`,
    body: "Notes",
    assets: [
      {
        name: "flipper-z-f7-update-flpw-002.tgz",
        size: 13000000,
        browser_download_url: `https://github.com/${REPO}/releases/download/flpw-002/flipper-z-f7-update-flpw-002.tgz`,
      },
      {
        name: "SHA256SUMS",
        size: 200,
        browser_download_url: `https://github.com/${REPO}/releases/download/flpw-002/SHA256SUMS`,
      },
    ],
  },
  { tag_name: "secret", draft: true, assets: [] },
  {
    tag_name: "v1.0.0",
    name: "First",
    prerelease: true,
    draft: false,
    published_at: "2026-11-01T00:00:00Z",
    html_url: "x",
    body: "",
    assets: [],
  },
];

function withFetch(handler, fn) {
  const real = globalThis.fetch;
  const seen = [];
  globalThis.fetch = async (url, init) => {
    seen.push(String(url));
    return handler(String(url), init);
  };
  return fn(seen).finally(() => (globalThis.fetch = real));
}

const env = { ASSETS: { fetch: async () => new Response("static") } };
const call = (path, init) =>
  worker.fetch(new Request(`https://flipware-fw.dev${path}`, init), env, { waitUntil() {} });

function withCache(fn) {
  const real = globalThis.caches;
  const store = new Map();
  const pending = [];
  globalThis.caches = {
    default: {
      async match(req) {
        const hit = store.get(req.url);
        return hit ? hit.clone() : undefined;
      },
      async put(req, res) {
        store.set(req.url, res.clone());
      },
    },
  };
  const callCached = async (path, init) => {
    const res = await worker.fetch(new Request(`https://flipware-fw.dev${path}`, init), env, {
      waitUntil(p) {
        pending.push(Promise.resolve(p));
      },
    });
    await Promise.all(pending.splice(0));
    return res;
  };
  return fn(callCached, store).finally(() => {
    if (real === undefined) delete globalThis.caches;
    else globalThis.caches = real;
  });
}

test("parseSums reads sha256sum output", () => {
  const s = parseSums(
    `${SHA}  flipper-z-f7-update-flpw-002.tgz\n${"b".repeat(64)} *other.bin\njunk\n`,
  );
  assert.equal(s["flipper-z-f7-update-flpw-002.tgz"], SHA);
  assert.equal(s["other.bin"], "b".repeat(64));
});

test("trimRelease finds the update package and classifies channels", () => {
  const r = trimRelease(RELEASES[0]);
  assert.equal(r.package.name, "flipper-z-f7-update-flpw-002.tgz");
  assert.equal(r.tag, "flpw-002");
  assert.equal(r.channel, "release");

  assert.equal(classifyChannel({ tag_name: "flpw-dev", prerelease: true }), "dev");
  assert.equal(classifyChannel({ tag_name: "flpw-003-rc1", prerelease: true }), "rc");
  assert.equal(classifyChannel({ tag_name: "flpw-003-rc2", prerelease: false }), "rc");
  assert.equal(classifyChannel({ tag_name: "flpw-003", prerelease: false }), "release");
});

test("/api/releases lists releases without fetching SHA256SUMS, drafts left out", async () => {
  await withFetch(
    (url) => {
      if (url.startsWith("https://api.github.com/")) return Response.json(RELEASES);
      return new Response("unexpected fetch", { status: 500 });
    },
    async (seen) => {
      const res = await call("/api/releases");
      assert.equal(res.status, 200);
      const body = await res.json();
      assert.deepEqual(
        body.releases.map((r) => r.tag),
        ["flpw-002", "v1.0.0"],
      );
      assert.equal(body.releases[0].package.sha256, undefined);
      assert.ok(body.releases[0].assets.some((a) => a.name === "SHA256SUMS"));
      assert.equal(body.releases[1].package, null);
      assert.equal(seen.length, 1);
      assert.ok(seen[0].startsWith("https://api.github.com/"));
      assert.ok(!seen.some((u) => u.endsWith("/SHA256SUMS")));
    },
  );
});

test("/api/releases makes exactly 1 outbound fetch even with 30 releases (regression)", async () => {
  const thirty = Array.from({ length: 30 }, (_, i) => {
    const tag = `flpw-${String(i + 1).padStart(3, "0")}`;
    const pkg = `flipper-z-f7-update-${tag}.tgz`;
    return {
      tag_name: tag,
      name: tag,
      prerelease: false,
      draft: false,
      published_at: "2026-12-07T00:00:00Z",
      html_url: `https://github.com/${REPO}/releases/tag/${tag}`,
      body: "Notes",
      assets: [
        {
          name: pkg,
          size: 13000000,
          browser_download_url: `https://github.com/${REPO}/releases/download/${tag}/${pkg}`,
        },
        {
          name: "SHA256SUMS",
          size: 200,
          browser_download_url: `https://github.com/${REPO}/releases/download/${tag}/SHA256SUMS`,
        },
      ],
    };
  });
  await withFetch(
    (url) => {
      if (url.startsWith("https://api.github.com/")) return Response.json(thirty);
      throw new Error(`Unexpected eager fetch: ${url}`);
    },
    async (seen) => {
      const res = await call("/api/releases");
      assert.equal(res.status, 200);
      const body = await res.json();
      assert.equal(body.releases.length, 30);
      assert.equal(seen.length, 1);
      assert.ok(!seen.some((u) => u.includes("SHA256SUMS")));
    },
  );
});

test("/api/download proxies only this repo's update packages and SHA256SUMS with 1h cache TTL", async () => {
  await withFetch(
    (url) => {
      if (url.endsWith("/SHA256SUMS"))
        return new Response(`${SHA}  flipper-z-f7-update-flpw-002.tgz\n`);
      return new Response(new Uint8Array([1, 2, 3]), { headers: { "content-length": "3" } });
    },
    async (seen) => {
      const ok = await call("/api/download/flpw-002/flipper-z-f7-update-flpw-002.tgz");
      assert.equal(ok.status, 200);
      assert.equal(ok.headers.get("cache-control"), "public, max-age=3600");
      assert.deepEqual(new Uint8Array(await ok.arrayBuffer()), new Uint8Array([1, 2, 3]));
      assert.equal(
        seen[0],
        `https://github.com/${REPO}/releases/download/flpw-002/flipper-z-f7-update-flpw-002.tgz`,
      );

      const sums = await call("/api/download/flpw-002/SHA256SUMS");
      assert.equal(sums.status, 200);
      assert.equal(sums.headers.get("cache-control"), "public, max-age=3600");
      assert.match(await sums.text(), new RegExp(SHA));
      assert.equal(seen[1], `https://github.com/${REPO}/releases/download/flpw-002/SHA256SUMS`);

      for (const bad of [
        "/api/download/flpw-002/evil.sh",
        "/api/download/..%2F..%2Fx/flipper-z-f7-update-a.tgz",
        "/api/download/flpw-002/flipper-z-f7-update-a.tgz%2F..%2F..",
      ]) {
        const res = await call(bad);
        assert.equal(res.status, 400, bad);
      }
      assert.equal(seen.length, 2);
    },
  );
});

test("/api/download caches flpw-dev/SHA256SUMS for 60s while keeping 1h TTL for dev .tgz and tagged releases", async () => {
  await withCache(async (callCached, store) => {
    await withFetch(
      (url) => {
        if (url.endsWith("/SHA256SUMS"))
          return new Response(`${SHA}  flipper-z-f7-update-flpw-dev-a1b2c3d4.tgz\n`);
        return new Response(new Uint8Array([9, 8, 7]), { headers: { "content-length": "3" } });
      },
      async () => {
        const devSums = await callCached("/api/download/flpw-dev/SHA256SUMS");
        assert.equal(devSums.status, 200);
        assert.equal(devSums.headers.get("cache-control"), "public, max-age=60");
        assert.equal(
          store
            .get("https://flipware-fw.dev/api/download/flpw-dev/SHA256SUMS")
            .headers.get("cache-control"),
          "public, max-age=60",
        );

        const devPkg = await callCached(
          "/api/download/flpw-dev/flipper-z-f7-update-flpw-dev-a1b2c3d4.tgz",
        );
        assert.equal(devPkg.status, 200);
        assert.equal(devPkg.headers.get("cache-control"), "public, max-age=3600");

        const taggedSums = await callCached("/api/download/flpw-002/SHA256SUMS");
        assert.equal(taggedSums.status, 200);
        assert.equal(taggedSums.headers.get("cache-control"), "public, max-age=3600");
      },
    );
  });
});

test("other paths go to the static files", async () => {
  const res = await call("/update/");
  assert.equal(await res.text(), "static");
  assert.equal((await call("/api/nothing")).status, 404);
});

test("/api/releases?view=installer returns only installer fields without fetching SHA256SUMS and keeps releases with package: null", async () => {
  await withFetch(
    (url) => {
      if (url.startsWith("https://api.github.com/")) return Response.json(RELEASES);
      return new Response("unexpected fetch", { status: 500 });
    },
    async (seen) => {
      const res = await call("/api/releases?view=installer");
      assert.equal(res.status, 200);
      const body = await res.json();
      assert.equal(body.repo, REPO);
      assert.deepEqual(body.releases, [
        {
          tag: "flpw-002",
          name: "flpw-002",
          prerelease: false,
          channel: "release",
          date: "2026-12-07T00:00:00Z",
          package: { name: "flipper-z-f7-update-flpw-002.tgz", size: 13000000 },
          hasSums: true,
        },
        {
          tag: "v1.0.0",
          name: "First",
          prerelease: true,
          channel: "rc",
          date: "2026-11-01T00:00:00Z",
          package: null,
          hasSums: false,
        },
      ]);
      for (const r of body.releases) {
        assert.deepEqual(Object.keys(r).sort(), [
          "channel",
          "date",
          "hasSums",
          "name",
          "package",
          "prerelease",
          "tag",
        ]);
      }
      assert.equal(seen.length, 1);
      assert.ok(!seen.some((u) => u.includes("SHA256SUMS")));

      const head = await call("/api/releases?view=installer", { method: "HEAD" });
      assert.equal(head.status, 200);
    },
  );
});

test("/api/releases?view=full matches default /api/releases schema", async () => {
  await withFetch(
    (url) => {
      if (url.startsWith("https://api.github.com/")) return Response.json(RELEASES);
      if (url.endsWith("/SHA256SUMS"))
        return new Response(`${SHA}  flipper-z-f7-update-flpw-002.tgz\n`);
      return new Response("nope", { status: 404 });
    },
    async () => {
      const def = await (await call("/api/releases")).json();
      const full = await (await call("/api/releases?view=full")).json();
      assert.deepEqual(full, def);
    },
  );
});

test("/api/releases rejects unrecognized view values with HTTP 400 without calling GitHub", async () => {
  await withFetch(
    () => {
      throw new Error("should not call upstream");
    },
    async (seen) => {
      for (const path of [
        "/api/releases?view=unknown",
        "/api/releases?view=",
        "/api/releases?view=installer&view=full",
      ]) {
        const res = await call(path);
        assert.equal(res.status, 400, path);
        const body = await res.json();
        assert.equal(typeof body.error, "string");
      }
      assert.equal(seen.length, 0);
    },
  );
});

test("/api/releases?view=installer and /api/releases share one upstream GitHub fetch and canonical cache keys", async () => {
  await withCache(async (callCached, store) => {
    await withFetch(
      (url) => {
        if (url.startsWith("https://api.github.com/")) return Response.json(RELEASES);
        if (url.endsWith("/SHA256SUMS"))
          return new Response(`${SHA}  flipper-z-f7-update-flpw-002.tgz\n`);
        return new Response("nope", { status: 404 });
      },
      async (seen) => {
        const r1 = await callCached("/api/releases?view=installer");
        assert.equal(r1.status, 200);
        const r2 = await callCached("/api/releases");
        assert.equal(r2.status, 200);
        const r3 = await callCached("/api/releases?view=full&utm_source=test");
        assert.equal(r3.status, 200);
        const r4 = await callCached("/api/releases?view=installer&cachebust=123");
        assert.equal(r4.status, 200);

        const ghCalls = seen.filter((u) => u.startsWith("https://api.github.com/"));
        assert.equal(ghCalls.length, 1, "only one upstream GitHub releases fetch");
        assert.deepEqual([...store.keys()].sort(), [
          "https://flipware-fw.dev/api/releases",
          "https://flipware-fw.dev/api/releases?view=installer",
        ]);
      },
    );
  });
});

test("/api/releases?view=installer reduces uncompressed payload size by >95% on 2-release baseline", async () => {
  const richReleases = [
    {
      ...RELEASES[0],
      body: "Release notes for flpw-002.\n".repeat(300),
      assets: [
        ...RELEASES[0].assets,
        {
          name: "flipper-z-f7-full-flpw-002.dfu",
          size: 900000,
          browser_download_url: `https://github.com/${REPO}/releases/download/flpw-002/flipper-z-f7-full-flpw-002.dfu`,
        },
        {
          name: "flipper-z-f7-update-flpw-002.zip",
          size: 13500000,
          browser_download_url: `https://github.com/${REPO}/releases/download/flpw-002/flipper-z-f7-update-flpw-002.zip`,
        },
      ],
    },
    {
      ...RELEASES[0],
      tag_name: "flpw-001",
      name: "flpw-001",
      published_at: "2026-11-15T00:00:00Z",
      html_url: `https://github.com/${REPO}/releases/tag/flpw-001`,
      body: "Release notes for flpw-001.\n".repeat(300),
      assets: [
        {
          name: "flipper-z-f7-update-flpw-001.tgz",
          size: 12900000,
          browser_download_url: `https://github.com/${REPO}/releases/download/flpw-001/flipper-z-f7-update-flpw-001.tgz`,
        },
      ],
    },
  ];
  await withFetch(
    (url) => {
      if (url.startsWith("https://api.github.com/")) return Response.json(richReleases);
      if (url.endsWith("/SHA256SUMS")) {
        return new Response(`${SHA}  flipper-z-f7-update-flpw-002.tgz\n`);
      }
      return new Response("nope", { status: 404 });
    },
    async () => {
      const fullBytes = Buffer.byteLength(await (await call("/api/releases")).text(), "utf8");
      const slimBytes = Buffer.byteLength(
        await (await call("/api/releases?view=installer")).text(),
        "utf8",
      );
      assert.ok(slimBytes < 500, `expected slim payload < 500 B, got ${slimBytes} B`);
      const reduction = 1 - slimBytes / fullBytes;
      assert.ok(
        reduction >= 0.95,
        `expected >=95% reduction, got ${(reduction * 100).toFixed(2)}%`,
      );
    },
  );
});

test("/api/releases?view=vgm returns at most one release with only the first .uf2 asset, or empty when absent, for GET and HEAD", async () => {
  const withUf2 = [
    RELEASES[0],
    {
      ...RELEASES[0],
      tag_name: "flpw-003",
      name: "Flipware 0.3",
      assets: [
        ...RELEASES[0].assets,
        {
          name: "flipware-vgm-flpw-003.uf2",
          size: 524288,
          digest: `sha256:${SHA}`,
          created_at: "2026-12-10T00:00:00Z",
          updated_at: "2026-12-10T00:00:00Z",
          browser_download_url: `https://github.com/${REPO}/releases/download/flpw-003/flipware-vgm-flpw-003.uf2`,
        },
      ],
    },
    {
      ...RELEASES[0],
      tag_name: "flpw-001",
      name: "Flipware 0.1",
      assets: [
        {
          name: "flipware-vgm-flpw-001.uf2",
          size: 500000,
          browser_download_url: `https://github.com/${REPO}/releases/download/flpw-001/flipware-vgm-flpw-001.uf2`,
        },
      ],
    },
  ];
  await withFetch(
    (url) => {
      if (url.startsWith("https://api.github.com/")) return Response.json(withUf2);
      return new Response("unexpected fetch", { status: 500 });
    },
    async (seen) => {
      const res = await call("/api/releases?view=vgm");
      assert.equal(res.status, 200);
      const body = await res.json();
      assert.deepEqual(body, {
        repo: REPO,
        releases: [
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
        ],
      });
      assert.equal(seen.length, 1);

      const head = await call("/api/releases?view=vgm", { method: "HEAD" });
      assert.equal(head.status, 200);
    },
  );

  // When no .uf2 asset exists in any release, returns an empty releases array.
  await withFetch(
    (url) => {
      if (url.startsWith("https://api.github.com/")) return Response.json(RELEASES);
      return new Response("unexpected fetch", { status: 500 });
    },
    async () => {
      const res = await call("/api/releases?view=vgm");
      assert.equal(res.status, 200);
      assert.deepEqual(await res.json(), { repo: REPO, releases: [] });
    },
  );

  assert.equal(
    toVgmRelease({ tag: "x", name: "x", assets: [{ name: "broken.uf2", url: "" }] }),
    null,
  );
});

test("/api/releases?view=releases excludes flpw-dev, keeps firmware and flipware-auth assets with only {name, size, url}, for GET and HEAD", async () => {
  const fixture = [
    {
      tag_name: "flpw-dev",
      name: "flpw-dev-deadbeef",
      prerelease: true,
      draft: false,
      published_at: "2026-12-19T00:00:00Z",
      html_url: `https://github.com/${REPO}/releases/tag/flpw-dev`,
      body: "Dev build notes",
      assets: [
        {
          name: "flipper-z-f7-update-flpw-dev-deadbeef.tgz",
          size: 13000000,
          digest: `sha256:${SHA}`,
          created_at: "2026-12-19T00:00:00Z",
          updated_at: "2026-12-19T00:00:00Z",
          browser_download_url: `https://github.com/${REPO}/releases/download/flpw-dev/flipper-z-f7-update-flpw-dev-deadbeef.tgz`,
        },
      ],
    },
    {
      tag_name: "flpw-003",
      name: "Flipware 0.3",
      prerelease: false,
      draft: false,
      published_at: "2026-12-15T00:00:00Z",
      html_url: `https://github.com/${REPO}/releases/tag/flpw-003`,
      body: "## Highlights\n- New features",
      assets: [
        {
          name: "flipper-z-f7-update-flpw-003.tgz",
          size: 13000000,
          digest: `sha256:${SHA}`,
          created_at: "2026-12-15T00:00:00Z",
          updated_at: "2026-12-15T00:00:00Z",
          browser_download_url: `https://github.com/${REPO}/releases/download/flpw-003/flipper-z-f7-update-flpw-003.tgz`,
        },
        {
          name: "flipper-z-f7-update-flpw-003.zip",
          size: 13500000,
          digest: `sha256:${SHA}`,
          browser_download_url: `https://github.com/${REPO}/releases/download/flpw-003/flipper-z-f7-update-flpw-003.zip`,
        },
        {
          name: "flipper-z-f7-full-flpw-003.dfu",
          size: 900000,
          browser_download_url: `https://github.com/${REPO}/releases/download/flpw-003/flipper-z-f7-full-flpw-003.dfu`,
        },
        {
          name: "flipware-vgm-flpw-003.uf2",
          size: 524288,
          browser_download_url: `https://github.com/${REPO}/releases/download/flpw-003/flipware-vgm-flpw-003.uf2`,
        },
        {
          name: "SHA256SUMS",
          size: 512,
          browser_download_url: `https://github.com/${REPO}/releases/download/flpw-003/SHA256SUMS`,
        },
        {
          name: "flipware-auth-macos-universal.tar.gz",
          size: 1048576,
          digest: `sha256:${SHA}`,
          browser_download_url: `https://github.com/${REPO}/releases/download/flpw-003/flipware-auth-macos-universal.tar.gz`,
        },
        {
          name: "flipware-auth-windows-x64.zip",
          size: 2048576,
          browser_download_url: `https://github.com/${REPO}/releases/download/flpw-003/flipware-auth-windows-x64.zip`,
        },
        {
          name: "flipware-auth-linux-x86_64.tar.gz",
          size: 1548576,
          browser_download_url: `https://github.com/${REPO}/releases/download/flpw-003/flipware-auth-linux-x86_64.tar.gz`,
        },
        {
          name: "catalog.json",
          size: 4096,
          digest: `sha256:${SHA}`,
          browser_download_url: `https://github.com/${REPO}/releases/download/flpw-003/catalog.json`,
        },
        {
          name: "some_app.fap",
          size: 20480,
          digest: `sha256:${SHA}`,
          browser_download_url: `https://github.com/${REPO}/releases/download/flpw-003/some_app.fap`,
        },
      ],
    },
  ];
  await withFetch(
    (url) => {
      if (url.startsWith("https://api.github.com/")) return Response.json(fixture);
      return new Response("unexpected fetch", { status: 500 });
    },
    async () => {
      const res = await call("/api/releases?view=releases");
      assert.equal(res.status, 200);
      const body = await res.json();
      assert.equal(body.repo, REPO);
      assert.equal(body.releases.length, 1);
      const rel = body.releases[0];
      assert.deepEqual(Object.keys(rel).sort(), [
        "assets",
        "channel",
        "date",
        "name",
        "notes",
        "package",
        "prerelease",
        "tag",
        "url",
      ]);
      assert.equal(rel.tag, "flpw-003");
      assert.equal(rel.channel, "release");
      assert.deepEqual(
        rel.assets.map((a) => a.name),
        [
          "flipper-z-f7-update-flpw-003.tgz",
          "flipper-z-f7-update-flpw-003.zip",
          "flipper-z-f7-full-flpw-003.dfu",
          "flipware-vgm-flpw-003.uf2",
          "SHA256SUMS",
          "flipware-auth-macos-universal.tar.gz",
          "flipware-auth-windows-x64.zip",
          "flipware-auth-linux-x86_64.tar.gz",
        ],
      );
      for (const asset of rel.assets) {
        assert.deepEqual(Object.keys(asset).sort(), ["name", "size", "url"]);
      }

      const head = await call("/api/releases?view=releases", { method: "HEAD" });
      assert.equal(head.status, 200);
    },
  );

  assert.equal(toReleasesPageRelease({ tag: "flpw-dev", channel: "dev", assets: [] }), null);
  assert.equal(
    "notes" in
      toReleasesPageRelease(
        { tag: "flpw-001", notes: "Body", assets: [] },
        { includeNotes: false },
      ),
    false,
  );
});

test("/api/releases?view=releases keeps inline notes only for the first 2 tagged releases while /api/releases/<tag>/notes serves older tags", async () => {
  const mkRel = (tag, body, extra = {}) => ({
    tag_name: tag,
    name: tag,
    prerelease: false,
    draft: false,
    published_at: "2026-12-10T00:00:00Z",
    html_url: `https://github.com/${REPO}/releases/tag/${tag}`,
    body,
    assets: [
      {
        name: `flipper-z-f7-update-${tag}.tgz`,
        size: 1000,
        browser_download_url: `https://github.com/${REPO}/releases/download/${tag}/flipper-z-f7-update-${tag}.tgz`,
      },
    ],
    ...extra,
  });
  const fixture = [
    mkRel("flpw-dev", "Dev rolling notes", { prerelease: true }),
    mkRel("flpw-004", "Notes 4"),
    mkRel("flpw-003", "Notes 3"),
    mkRel("flpw-002", "Notes 2"),
    mkRel("flpw-001", "Notes 1"),
  ];
  await withFetch(
    (url) => {
      if (url.startsWith("https://api.github.com/")) return Response.json(fixture);
      return new Response("unexpected fetch", { status: 500 });
    },
    async () => {
      const res = await call("/api/releases?view=releases");
      assert.equal(res.status, 200);
      const body = await res.json();
      assert.deepEqual(
        body.releases.map((r) => r.tag),
        ["flpw-004", "flpw-003", "flpw-002", "flpw-001"],
      );
      assert.equal(body.releases[0].notes, "Notes 4");
      assert.equal(body.releases[1].notes, "Notes 3");
      assert.equal("notes" in body.releases[2], false);
      assert.equal("notes" in body.releases[3], false);

      // Older release notes remain available via /api/releases/<tag>/notes
      const older = await call("/api/releases/flpw-002/notes");
      assert.equal(older.status, 200);
      assert.deepEqual(await older.json(), {
        tag: "flpw-002",
        url: `https://github.com/${REPO}/releases/tag/flpw-002`,
        notes: "Notes 2",
      });
    },
  );
});

test("/api/releases serves full, installer, releases, and vgm from 1 upstream GitHub fetch and 4 canonical cache entries", async () => {
  await withCache(async (callCached, store) => {
    await withFetch(
      (url) => {
        if (url.startsWith("https://api.github.com/")) return Response.json(RELEASES);
        return new Response("unexpected fetch", { status: 500 });
      },
      async (seen) => {
        for (const path of [
          "/api/releases?view=vgm",
          "/api/releases?view=vgm&cachebust=1",
          "/api/releases?view=releases",
          "/api/releases?view=releases&utm_source=test",
          "/api/releases?view=installer",
          "/api/releases?view=installer&cachebust=2",
          "/api/releases",
          "/api/releases?view=full&utm_source=test",
        ]) {
          const res = await callCached(path);
          assert.equal(res.status, 200, path);
        }

        const ghCalls = seen.filter((u) => u.startsWith("https://api.github.com/"));
        assert.equal(ghCalls.length, 1, "all four views must share one upstream GitHub fetch");
        assert.deepEqual([...store.keys()].sort(), [
          "https://flipware-fw.dev/api/releases",
          "https://flipware-fw.dev/api/releases?view=installer",
          "https://flipware-fw.dev/api/releases?view=releases",
          "https://flipware-fw.dev/api/releases?view=vgm",
        ]);
      },
    );
  });
});

test("/api/releases?view=vgm (>95%, <300 B) and view=releases (>=40%) shrink payload on realistic multi-release fixture (regression)", async () => {
  const mkAsset = (tag, name, size) => ({
    name,
    size,
    digest: `sha256:${SHA}`,
    created_at: "2026-12-19T01:02:03Z",
    updated_at: "2026-12-19T01:02:03Z",
    browser_download_url: `https://github.com/${REPO}/releases/download/${tag}/${name}`,
  });
  const mkFaps = (tag, count) =>
    Array.from({ length: count }, (_, i) =>
      mkAsset(tag, `flipware_app_${String(i + 1).padStart(2, "0")}.fap`, 25000 + i),
    );

  const fixture = [
    {
      tag_name: "flpw-dev",
      name: "flpw-dev-1fb7d83f",
      prerelease: true,
      draft: false,
      published_at: "2026-12-19T00:00:00Z",
      html_url: `https://github.com/${REPO}/releases/tag/flpw-dev`,
      body: "Rolling dev build changelog entry.\n".repeat(40),
      assets: [
        mkAsset("flpw-dev", "flipper-z-f7-update-flpw-dev-1fb7d83f.tgz", 13000000),
        mkAsset("flpw-dev", "flipper-z-f7-update-flpw-dev-1fb7d83f.zip", 13500000),
        mkAsset("flpw-dev", "flipper-z-f7-full-flpw-dev-1fb7d83f.dfu", 900000),
        mkAsset("flpw-dev", "SHA256SUMS", 1200),
        mkAsset("flpw-dev", "catalog.json", 4096),
        ...mkFaps("flpw-dev", 16),
      ],
    },
    {
      tag_name: "flpw-002",
      name: "flpw-002",
      prerelease: false,
      draft: false,
      published_at: "2026-12-10T00:00:00Z",
      html_url: `https://github.com/${REPO}/releases/tag/flpw-002`,
      body: "Tagged release flpw-002 notes.\n".repeat(30),
      assets: [
        mkAsset("flpw-002", "flipper-z-f7-update-flpw-002.tgz", 13000000),
        mkAsset("flpw-002", "flipper-z-f7-update-flpw-002.zip", 13500000),
        mkAsset("flpw-002", "flipware-vgm-flpw-002.uf2", 524288),
        mkAsset("flpw-002", "SHA256SUMS", 1200),
        mkAsset("flpw-002", "catalog.json", 4096),
        ...mkFaps("flpw-002", 14),
      ],
    },
    {
      tag_name: "flpw-001",
      name: "flpw-001",
      prerelease: false,
      draft: false,
      published_at: "2026-11-20T00:00:00Z",
      html_url: `https://github.com/${REPO}/releases/tag/flpw-001`,
      body: "Tagged release flpw-001 notes.\n".repeat(30),
      assets: [
        mkAsset("flpw-001", "flipper-z-f7-update-flpw-001.tgz", 12800000),
        mkAsset("flpw-001", "SHA256SUMS", 1000),
        mkAsset("flpw-001", "catalog.json", 4096),
        ...mkFaps("flpw-001", 12),
      ],
    },
  ];

  await withFetch(
    (url) => {
      if (url.startsWith("https://api.github.com/")) return Response.json(fixture);
      return new Response("unexpected fetch", { status: 500 });
    },
    async () => {
      const fullText = await (await call("/api/releases")).text();
      const fullViewText = await (await call("/api/releases?view=full")).text();
      assert.equal(
        fullViewText,
        fullText,
        "default /api/releases and ?view=full must be byte-identical",
      );

      const fullBytes = Buffer.byteLength(fullText, "utf8");
      const releasesBytes = Buffer.byteLength(
        await (await call("/api/releases?view=releases")).text(),
        "utf8",
      );
      const vgmBytes = Buffer.byteLength(
        await (await call("/api/releases?view=vgm")).text(),
        "utf8",
      );

      const releasesReduction = 1 - releasesBytes / fullBytes;
      const vgmReduction = 1 - vgmBytes / fullBytes;

      assert.ok(vgmBytes < 300, `expected view=vgm < 300 B, got ${vgmBytes} B`);
      assert.ok(
        vgmReduction >= 0.95,
        `expected view=vgm >= 95% reduction, got ${(vgmReduction * 100).toFixed(2)}%`,
      );
      assert.ok(
        releasesReduction >= 0.4,
        `expected view=releases >= 40% reduction, got ${(releasesReduction * 100).toFixed(2)}%`,
      );
    },
  );
});

test("/api/releases/<tag>/notes returns { tag, url, notes } for GET/HEAD, truncates at 20,000 chars, and rejects invalid/unknown/draft tags", async () => {
  const longBody = "x".repeat(25000);
  const fixture = [
    { ...RELEASES[0], body: longBody },
    RELEASES[1], // draft: "secret"
    RELEASES[2], // v1.0.0 with empty body
  ];
  await withFetch(
    (url) => {
      if (url.startsWith("https://api.github.com/")) return Response.json(fixture);
      return new Response("unexpected fetch", { status: 500 });
    },
    async (seen) => {
      // Invalid tags return 400 without calling GitHub.
      for (const badPath of [
        "/api/releases/bad%20tag/notes",
        "/api/releases/" + "a".repeat(65) + "/notes",
        "/api/releases/bad$tag/notes",
        "/api/releases/a%2Fb/notes",
        "/api/releases/%E0%A4%A/notes",
      ]) {
        const res = await call(badPath);
        assert.equal(res.status, 400, badPath);
        const body = await res.json();
        assert.equal(typeof body.error, "string");
      }
      assert.equal(seen.length, 0, "invalid tags must not hit GitHub");

      // Known non-draft tag returns 200 with { tag, url, notes } truncated to 20,000 chars.
      const res = await call("/api/releases/flpw-002/notes");
      assert.equal(res.status, 200);
      const data = await res.json();
      assert.deepEqual(Object.keys(data).sort(), ["notes", "tag", "url"]);
      assert.equal(data.tag, "flpw-002");
      assert.equal(data.url, `https://github.com/${REPO}/releases/tag/flpw-002`);
      assert.equal(data.notes.length, 20000);

      // HEAD is supported.
      const head = await call("/api/releases/flpw-002/notes", { method: "HEAD" });
      assert.equal(head.status, 200);

      // Empty notes still return 200 with empty string.
      const empty = await call("/api/releases/v1.0.0/notes");
      assert.equal(empty.status, 200);
      assert.deepEqual(await empty.json(), { tag: "v1.0.0", url: "x", notes: "" });

      // Draft and unknown tags return 404.
      const draftRes = await call("/api/releases/secret/notes");
      assert.equal(draftRes.status, 404);
      const missingRes = await call("/api/releases/does-not-exist/notes");
      assert.equal(missingRes.status, 404);
    },
  );
});

test("/api/releases?view=installer followed by /api/releases/<tag>/notes makes at most 1 upstream GitHub call and caches per-tag notes", async () => {
  await withCache(async (callCached, store) => {
    await withFetch(
      (url) => {
        if (url.startsWith("https://api.github.com/")) return Response.json(RELEASES);
        return new Response("unexpected fetch", { status: 500 });
      },
      async (seen) => {
        const r1 = await callCached("/api/releases?view=installer");
        assert.equal(r1.status, 200);
        const r2 = await callCached("/api/releases/flpw-002/notes");
        assert.equal(r2.status, 200);
        assert.deepEqual(await r2.json(), {
          tag: "flpw-002",
          url: `https://github.com/${REPO}/releases/tag/flpw-002`,
          notes: "Notes",
        });
        const r3 = await callCached("/api/releases/flpw-002/notes?utm_source=test");
        assert.equal(r3.status, 200);
        const r4 = await callCached("/api/releases/v1.0.0/notes");
        assert.equal(r4.status, 200);

        const ghCalls = seen.filter((u) => u.startsWith("https://api.github.com/"));
        assert.equal(ghCalls.length, 1, "warm fullReleases cache should avoid extra GitHub calls");
        assert.deepEqual([...store.keys()].sort(), [
          "https://flipware-fw.dev/api/releases",
          "https://flipware-fw.dev/api/releases/flpw-002/notes",
          "https://flipware-fw.dev/api/releases/v1.0.0/notes",
          "https://flipware-fw.dev/api/releases?view=installer",
        ]);
      },
    );
  });
});

test("/api/releases/<tag>/notes transfers only one release's notes instead of the full catalog (regression)", async () => {
  const manyReleases = Array.from({ length: 10 }, (_, i) => {
    const tag = `flpw-${String(10 - i).padStart(3, "0")}`;
    return {
      ...RELEASES[0],
      tag_name: tag,
      name: tag,
      html_url: `https://github.com/${REPO}/releases/tag/${tag}`,
      body: `Changelog for ${tag}.\n`.repeat(300),
    };
  });
  await withFetch(
    (url) => {
      if (url.startsWith("https://api.github.com/")) return Response.json(manyReleases);
      return new Response("unexpected fetch", { status: 500 });
    },
    async () => {
      const fullBytes = Buffer.byteLength(await (await call("/api/releases")).text(), "utf8");
      const oneBytes = Buffer.byteLength(
        await (await call("/api/releases/flpw-010/notes")).text(),
        "utf8",
      );
      assert.ok(
        oneBytes < fullBytes / 5,
        `expected single-tag notes (${oneBytes} B) << full catalog (${fullBytes} B)`,
      );
    },
  );
});

const SAMPLE_CATALOG = {
  packs: [
    {
      id: "akira-passport",
      name: "Akira",
      files: [
        {
          url: "https://up.momentum-fw.dev/builds/asset-packs/akira-passport/download/akira-passport.zip",
          type: "pack_zip",
          sha256: "1".repeat(64),
        },
        {
          url: "https://up.momentum-fw.dev/builds/asset-packs/akira-passport/download/akira-passport.tar.gz",
          type: "pack_targz",
          sha256: "2".repeat(64),
        },
      ],
    },
    {
      id: "cyber-pack",
      name: "Cyber",
      files: [
        {
          url: "https://up.momentum-fw.dev/builds/asset-packs/cyber-pack/download/cyber-pack.tar.gz",
          type: "pack_targz",
          sha256: "3".repeat(64),
        },
      ],
    },
  ],
};

test("/api/asset-packs returns cached upstream catalog and handles upstream errors", async () => {
  await withFetch(
    (url) => {
      if (url === ASSET_PACKS_URL) return Response.json(SAMPLE_CATALOG);
      return new Response("nope", { status: 404 });
    },
    async () => {
      const res = await call("/api/asset-packs");
      assert.equal(res.status, 200);
      const body = await res.json();
      assert.equal(body.packs.length, 2);
      assert.equal(body.packs[0].id, "akira-passport");
    },
  );

  await withFetch(
    () => new Response("down", { status: 503 }),
    async () => {
      const res = await call("/api/asset-packs");
      assert.equal(res.status, 502);
    },
  );
});

test("/api/asset-packs/download streams allowlisted .tar.gz archives and rejects non-catalog URLs with 400", async () => {
  const tarUrl = SAMPLE_CATALOG.packs[0].files[1].url;
  const zipUrl = SAMPLE_CATALOG.packs[0].files[0].url;
  const payload = new Uint8Array([0x1f, 0x8b, 0x08, 0x00]);

  await withFetch(
    (url) => {
      if (url === ASSET_PACKS_URL) return Response.json(SAMPLE_CATALOG);
      if (url === tarUrl)
        return new Response(payload, { headers: { "content-length": String(payload.length) } });
      return new Response("unexpected", { status: 500 });
    },
    async (seen) => {
      const ok = await call(`/api/asset-packs/download?url=${encodeURIComponent(tarUrl)}`);
      assert.equal(ok.status, 200);
      assert.equal(ok.headers.get("content-type"), "application/gzip");
      assert.match(ok.headers.get("content-disposition"), /akira-passport\.tar\.gz/);
      assert.deepEqual(new Uint8Array(await ok.arrayBuffer()), payload);

      // Missing url
      assert.equal((await call("/api/asset-packs/download")).status, 400);
      // Arbitrary external URL (must not act as open proxy)
      assert.equal(
        (
          await call(
            `/api/asset-packs/download?url=${encodeURIComponent("https://evil.example/payload.tar.gz")}`,
          )
        ).status,
        400,
      );
      // Non-targz URL (zip is not allowlisted for the tar.gz proxy)
      assert.equal(
        (await call(`/api/asset-packs/download?url=${encodeURIComponent(zipUrl)}`)).status,
        400,
      );

      assert.ok(!seen.includes("https://evil.example/payload.tar.gz"));
      assert.ok(!seen.includes(zipUrl));
    },
  );
});

test("/api/asset-packs/download caches different pack URLs under distinct canonical cache keys", async () => {
  const tar1 = SAMPLE_CATALOG.packs[0].files[1].url;
  const tar2 = SAMPLE_CATALOG.packs[1].files[0].url;
  const payload1 = new Uint8Array([1, 2, 3]);
  const payload2 = new Uint8Array([4, 5, 6, 7]);

  await withCache(async (callCached, store) => {
    await withFetch(
      (url) => {
        if (url === ASSET_PACKS_URL) return Response.json(SAMPLE_CATALOG);
        if (url === tar1) return new Response(payload1, { headers: { "content-length": "3" } });
        if (url === tar2) return new Response(payload2, { headers: { "content-length": "4" } });
        return new Response("unexpected", { status: 500 });
      },
      async () => {
        const r1 = await callCached(`/api/asset-packs/download?url=${encodeURIComponent(tar1)}`);
        const r2 = await callCached(`/api/asset-packs/download?url=${encodeURIComponent(tar2)}`);
        assert.deepEqual(new Uint8Array(await r1.arrayBuffer()), payload1);
        assert.deepEqual(new Uint8Array(await r2.arrayBuffer()), payload2);
        assert.equal(store.size, 3); // catalog + 2 distinct pack archives
      },
    );
  });
});

test("/api/asset-packs/download rejects off-origin URLs even if listed in catalog and refuses cross-origin redirects", async () => {
  const offOriginUrl = "https://evil.example/builds/asset-packs/bad/download/bad.tar.gz";
  const redirectUrl = "https://up.momentum-fw.dev/builds/asset-packs/redir/download/redir.tar.gz";
  const catalogWithBadHost = {
    packs: [
      {
        id: "bad-host",
        name: "Bad Host",
        files: [{ url: offOriginUrl, type: "pack_targz", sha256: "4".repeat(64) }],
      },
      {
        id: "redir-pack",
        name: "Redir Pack",
        files: [{ url: redirectUrl, type: "pack_targz", sha256: "5".repeat(64) }],
      },
    ],
  };

  await withFetch(
    (url) => {
      if (url === ASSET_PACKS_URL) return Response.json(catalogWithBadHost);
      if (url === redirectUrl) {
        return new Response(null, {
          status: 302,
          headers: { location: "https://evil.example/hijack.tar.gz" },
        });
      }
      return new Response("unexpected", { status: 500 });
    },
    async (seen) => {
      const badRes = await call(
        `/api/asset-packs/download?url=${encodeURIComponent(offOriginUrl)}`,
      );
      assert.equal(badRes.status, 400);
      assert.ok(!seen.includes(offOriginUrl), "off-origin URL must never be fetched");

      const redirRes = await call(
        `/api/asset-packs/download?url=${encodeURIComponent(redirectUrl)}`,
      );
      assert.equal(redirRes.status, 502);
      assert.ok(
        !seen.includes("https://evil.example/hijack.tar.gz"),
        "cross-origin redirect must not be followed",
      );
    },
  );
});

test("/api/apps proxies latest release catalog.json with CORS headers and caches it", async () => {
  const catalog = {
    schema_version: 1,
    tag: "flpw-003",
    api_version: "88.3",
    sdk_asset: "flipper-z-f7-sdk-flpw-003.zip",
    apps: [
      {
        id: "nfc_magic",
        name: "NFC Magic",
        category: "NFC",
        file: "nfc_magic.fap",
        sha256: SHA,
      },
    ],
  };
  const releasesWithCatalog = [
    {
      tag_name: "flpw-003",
      name: "flpw-003",
      prerelease: false,
      draft: false,
      published_at: "2026-12-10T00:00:00Z",
      html_url: `https://github.com/${REPO}/releases/tag/flpw-003`,
      body: "Notes",
      assets: [
        {
          name: "catalog.json",
          size: 512,
          browser_download_url: `https://github.com/${REPO}/releases/download/flpw-003/catalog.json`,
        },
        {
          name: "nfc_magic.fap",
          size: 42000,
          browser_download_url: `https://github.com/${REPO}/releases/download/flpw-003/nfc_magic.fap`,
        },
        {
          name: "flipper-z-f7-sdk-flpw-003.zip",
          size: 1000000,
          browser_download_url: `https://github.com/${REPO}/releases/download/flpw-003/flipper-z-f7-sdk-flpw-003.zip`,
        },
        {
          name: "SHA256SUMS",
          size: 200,
          browser_download_url: `https://github.com/${REPO}/releases/download/flpw-003/SHA256SUMS`,
        },
      ],
    },
  ];

  await withCache(async (callCached) => {
    await withFetch(
      (url) => {
        if (url.startsWith("https://api.github.com/")) return Response.json(releasesWithCatalog);
        if (url === `https://github.com/${REPO}/releases/download/flpw-003/catalog.json`) {
          return Response.json(catalog);
        }
        return new Response("unexpected", { status: 500 });
      },
      async (seen) => {
        const res1 = await callCached("/api/apps");
        assert.equal(res1.status, 200);
        assert.equal(res1.headers.get("access-control-allow-origin"), "*");
        const body = await res1.json();
        assert.equal(body.tag, "flpw-003");
        assert.equal(body.api_version, "88.3");
        assert.equal(body.apps.length, 1);
        assert.equal(body.apps[0].file, "nfc_magic.fap");
        assert.equal(
          body.sdk_url,
          `https://github.com/${REPO}/releases/download/flpw-003/flipper-z-f7-sdk-flpw-003.zip`,
        );

        const afterFirst = seen.length;
        const res2 = await callCached("/api/apps");
        assert.equal(res2.status, 200);
        assert.equal(seen.length, afterFirst); // served from cache without additional upstream fetches
      },
    );
  });
});

test("/api/apps returns empty catalog gracefully when no release has catalog.json yet", async () => {
  await withFetch(
    (url) => {
      if (url.startsWith("https://api.github.com/")) return Response.json(RELEASES);
      return new Response("unexpected", { status: 500 });
    },
    async () => {
      const res = await call("/api/apps");
      assert.equal(res.status, 200);
      assert.equal(res.headers.get("access-control-allow-origin"), "*");
      const body = await res.json();
      assert.equal(body.tag, "flpw-002");
      assert.deepEqual(body.apps, []);
    },
  );
});

test("/api/apps/download serves only signed .fap assets in SHA256SUMS with CORS headers", async () => {
  const fapBytes = new Uint8Array([0x7f, 0x45, 0x4c, 0x46, 1, 2, 3]);
  await withFetch(
    (url) => {
      if (url === `https://github.com/${REPO}/releases/download/flpw-003/SHA256SUMS`) {
        return new Response(`${SHA}  nfc_magic.fap\n`);
      }
      if (url === `https://github.com/${REPO}/releases/download/flpw-003/nfc_magic.fap`) {
        return new Response(fapBytes, { headers: { "content-length": String(fapBytes.length) } });
      }
      return new Response("not found", { status: 404 });
    },
    async (seen) => {
      const ok = await call("/api/apps/download/flpw-003/nfc_magic.fap");
      assert.equal(ok.status, 200);
      assert.equal(ok.headers.get("access-control-allow-origin"), "*");
      assert.equal(ok.headers.get("content-type"), "application/octet-stream");
      assert.equal(ok.headers.get("cache-control"), "public, max-age=3600");
      assert.deepEqual(new Uint8Array(await ok.arrayBuffer()), fapBytes);

      // Unsigned .fap not listed in SHA256SUMS must be rejected with 400
      const unsigned = await call("/api/apps/download/flpw-003/unsigned.fap");
      assert.equal(unsigned.status, 400);
      assert.equal(unsigned.headers.get("access-control-allow-origin"), "*");

      // Path traversal and non-.fap files must be rejected without touching GitHub
      const beforeBad = seen.length;
      for (const bad of [
        "/api/apps/download/flpw-003/evil.sh",
        "/api/apps/download/..%2F..%2Fx/nfc_magic.fap",
        "/api/apps/download/flpw-003/..%2Fnfc_magic.fap",
      ]) {
        const res = await call(bad);
        assert.equal(res.status, 400, bad);
      }
      assert.equal(seen.length, beforeBad);
    },
  );
});

test("/api/asset-packs strips or nulls unsafe URLs while preserving valid http/https links", async () => {
  const mixedCatalog = {
    packs: [
      {
        id: "unsafe-pack",
        name: "Unsafe Pack",
        source_url: "javascript:void(0)",
        preview_urls: [
          "javascript:void(0)",
          "  JaVaScRiPt:void(0)",
          "data:text/html,<b>x</b>",
          "/relative/preview.png",
          123,
          "https://up.momentum-fw.dev/p/ok.png",
        ],
        files: [
          { url: "javascript:void(0)", type: "pack_zip", sha256: "1".repeat(64) },
          { url: "  JaVaScRiPt:void(0)", type: "pack_targz", sha256: "2".repeat(64) },
        ],
      },
      {
        id: "data-pack",
        name: "Data Pack",
        source_url: "data:text/html,hi",
        preview_urls: ["data:image/svg+xml,<svg/>"],
        files: [
          { url: "data:application/zip;base64,UEs=", type: "pack_zip", sha256: "3".repeat(64) },
        ],
      },
      {
        id: "valid-pack",
        name: "Valid Pack",
        source_url: "https://github.com/example/valid-pack",
        preview_urls: ["http://example.com/preview.png"],
        files: [
          {
            url: "https://up.momentum-fw.dev/builds/asset-packs/valid-pack/download/valid-pack.zip",
            type: "pack_zip",
            sha256: "4".repeat(64),
          },
        ],
      },
    ],
  };

  await withFetch(
    (url) => {
      if (url === ASSET_PACKS_URL) return Response.json(mixedCatalog);
      return new Response("nope", { status: 404 });
    },
    async () => {
      const res = await call("/api/asset-packs");
      assert.equal(res.status, 200);
      const body = await res.json();

      const unsafe = body.packs.find((p) => p.id === "unsafe-pack");
      assert.equal(unsafe.source_url, null);
      assert.deepEqual(unsafe.preview_urls, ["https://up.momentum-fw.dev/p/ok.png"]);
      assert.equal(unsafe.files[0].url, null);
      assert.equal(unsafe.files[1].url, null);

      const dataPack = body.packs.find((p) => p.id === "data-pack");
      assert.equal(dataPack.source_url, null);
      assert.deepEqual(dataPack.preview_urls, []);
      assert.equal(dataPack.files[0].url, null);

      const valid = body.packs.find((p) => p.id === "valid-pack");
      assert.equal(valid.source_url, "https://github.com/example/valid-pack");
      assert.deepEqual(valid.preview_urls, ["http://example.com/preview.png"]);
      assert.equal(
        valid.files[0].url,
        "https://up.momentum-fw.dev/builds/asset-packs/valid-pack/download/valid-pack.zip",
      );
    },
  );
});

test("/api/apps nulls invalid catalog.sdk_url values and preserves valid https URLs", async () => {
  const releaseWithoutSdkAsset = [
    {
      tag_name: "flpw-003",
      name: "flpw-003",
      prerelease: false,
      draft: false,
      published_at: "2026-12-10T00:00:00Z",
      html_url: `https://github.com/${REPO}/releases/tag/flpw-003`,
      body: "Notes",
      assets: [
        {
          name: "catalog.json",
          size: 512,
          browser_download_url: `https://github.com/${REPO}/releases/download/flpw-003/catalog.json`,
        },
      ],
    },
  ];

  for (const badSdkUrl of [
    "javascript:void(0)",
    "  JaVaScRiPt:void(0)",
    "data:text/html,hi",
    "/relative/sdk.zip",
    42,
  ]) {
    await withFetch(
      (url) => {
        if (url.startsWith("https://api.github.com/")) return Response.json(releaseWithoutSdkAsset);
        if (url === `https://github.com/${REPO}/releases/download/flpw-003/catalog.json`) {
          return Response.json({
            schema_version: 1,
            tag: "flpw-003",
            api_version: "88.3",
            sdk_url: badSdkUrl,
            apps: [],
          });
        }
        return new Response("unexpected", { status: 500 });
      },
      async () => {
        const res = await call("/api/apps");
        assert.equal(res.status, 200);
        const body = await res.json();
        assert.equal(body.sdk_url, null, `expected null for ${String(badSdkUrl)}`);
      },
    );
  }

  const validUrl = `https://github.com/${REPO}/releases/download/flpw-003/flipper-z-f7-sdk-flpw-003.zip`;
  await withFetch(
    (url) => {
      if (url.startsWith("https://api.github.com/")) return Response.json(releaseWithoutSdkAsset);
      if (url === `https://github.com/${REPO}/releases/download/flpw-003/catalog.json`) {
        return Response.json({
          schema_version: 1,
          tag: "flpw-003",
          api_version: "88.3",
          sdk_url: validUrl,
          apps: [],
        });
      }
      return new Response("unexpected", { status: 500 });
    },
    async () => {
      const res = await call("/api/apps");
      assert.equal(res.status, 200);
      const body = await res.json();
      assert.equal(body.sdk_url, validUrl);
    },
  );
});

test("/firmware/directory.json and /directory.json serve release, release-candidate, and development channels with all 7 file types, per-file target, SHA-256, CORS, and 300s cache", async () => {
  const shaTgz = "1".repeat(64);
  const shaZip = "2".repeat(64);
  const shaDfu = "3".repeat(64);
  const shaSdk = "6".repeat(64);
  const shaCore2 = "b".repeat(64);
  const shaScripts = "c".repeat(64);
  const shaResources = "d".repeat(64);
  const shaRcTgz = "4".repeat(64);
  const shaRcSdk = "7".repeat(64);
  const shaDevTgz = "5".repeat(64);
  const shaDevZip = "8".repeat(64);
  const shaDevDfu = "9".repeat(64);
  const shaDevSdk = "a".repeat(64);
  const shaDevCore2 = "e".repeat(64);
  const shaDevScripts = "f".repeat(64);
  const shaDevResources = "0".repeat(64);

  const dirReleases = [
    {
      tag_name: "flpw-002",
      name: "flpw-002",
      prerelease: false,
      draft: false,
      published_at: "2026-12-07T00:00:00Z",
      html_url: `https://github.com/${REPO}/releases/tag/flpw-002`,
      body: "Stable notes",
      assets: [
        {
          name: "flipper-z-f7-update-flpw-002.tgz",
          size: 13000000,
          browser_download_url: `https://github.com/${REPO}/releases/download/flpw-002/flipper-z-f7-update-flpw-002.tgz`,
        },
        {
          name: "flipper-z-f7-update-flpw-002.zip",
          size: 13500000,
          browser_download_url: `https://github.com/${REPO}/releases/download/flpw-002/flipper-z-f7-update-flpw-002.zip`,
        },
        {
          name: "flipper-z-f7-full-flpw-002.dfu",
          size: 900000,
          browser_download_url: `https://github.com/${REPO}/releases/download/flpw-002/flipper-z-f7-full-flpw-002.dfu`,
        },
        {
          name: "flipper-z-f7-sdk-flpw-002.zip",
          size: 2000000,
          browser_download_url: `https://github.com/${REPO}/releases/download/flpw-002/flipper-z-f7-sdk-flpw-002.zip`,
        },
        {
          name: "flipper-z-any-core2_firmware-flpw-002.tgz",
          size: 350000,
          browser_download_url: `https://github.com/${REPO}/releases/download/flpw-002/flipper-z-any-core2_firmware-flpw-002.tgz`,
        },
        {
          name: "flipper-z-any-scripts-flpw-002.tgz",
          size: 180000,
          browser_download_url: `https://github.com/${REPO}/releases/download/flpw-002/flipper-z-any-scripts-flpw-002.tgz`,
        },
        {
          name: "flipper-z-f7-resources-flpw-002.tgz",
          size: 8000000,
          browser_download_url: `https://github.com/${REPO}/releases/download/flpw-002/flipper-z-f7-resources-flpw-002.tgz`,
        },
        {
          name: "SHA256SUMS",
          size: 512,
          browser_download_url: `https://github.com/${REPO}/releases/download/flpw-002/SHA256SUMS`,
        },
      ],
    },
    {
      tag_name: "flpw-001",
      name: "flpw-001",
      prerelease: false,
      draft: false,
      published_at: "2026-11-01T00:00:00Z",
      html_url: `https://github.com/${REPO}/releases/tag/flpw-001`,
      body: "Older stable notes",
      assets: [
        {
          name: "flipper-z-f7-update-flpw-001.tgz",
          size: 12900000,
          browser_download_url: `https://github.com/${REPO}/releases/download/flpw-001/flipper-z-f7-update-flpw-001.tgz`,
        },
      ],
    },
    {
      tag_name: "flpw-003-rc1",
      name: "flpw-003-rc1",
      prerelease: true,
      draft: false,
      published_at: "2026-12-10T00:00:00Z",
      html_url: `https://github.com/${REPO}/releases/tag/flpw-003-rc1`,
      body: "RC notes",
      assets: [
        {
          name: "flipper-z-f7-update-flpw-003-rc1.tgz",
          size: 13100000,
          browser_download_url: `https://github.com/${REPO}/releases/download/flpw-003-rc1/flipper-z-f7-update-flpw-003-rc1.tgz`,
        },
        {
          name: "flipper-z-f7-sdk-flpw-003-rc1.zip",
          size: 2010000,
          browser_download_url: `https://github.com/${REPO}/releases/download/flpw-003-rc1/flipper-z-f7-sdk-flpw-003-rc1.zip`,
        },
        {
          name: "SHA256SUMS",
          size: 128,
          browser_download_url: `https://github.com/${REPO}/releases/download/flpw-003-rc1/SHA256SUMS`,
        },
      ],
    },
    {
      tag_name: "flpw-dev",
      name: "flpw-dev",
      prerelease: true,
      draft: false,
      published_at: "2026-12-11T00:00:00Z",
      html_url: `https://github.com/${REPO}/releases/tag/flpw-dev`,
      body: "Dev notes",
      assets: [
        {
          name: "flipper-z-f7-update-flpw-dev-a1b2c3d4.tgz",
          size: 13200000,
          browser_download_url: `https://github.com/${REPO}/releases/download/flpw-dev/flipper-z-f7-update-flpw-dev-a1b2c3d4.tgz`,
        },
        {
          name: "flipper-z-f7-update-flpw-dev-a1b2c3d4.zip",
          size: 13600000,
          browser_download_url: `https://github.com/${REPO}/releases/download/flpw-dev/flipper-z-f7-update-flpw-dev-a1b2c3d4.zip`,
        },
        {
          name: "flipper-z-f7-full-flpw-dev-a1b2c3d4.dfu",
          size: 910000,
          browser_download_url: `https://github.com/${REPO}/releases/download/flpw-dev/flipper-z-f7-full-flpw-dev-a1b2c3d4.dfu`,
        },
        {
          name: "flipper-z-f7-sdk-flpw-dev-a1b2c3d4.zip",
          size: 2020000,
          browser_download_url: `https://github.com/${REPO}/releases/download/flpw-dev/flipper-z-f7-sdk-flpw-dev-a1b2c3d4.zip`,
        },
        {
          name: "flipper-z-any-core2_firmware-flpw-dev-a1b2c3d4.tgz",
          size: 350000,
          browser_download_url: `https://github.com/${REPO}/releases/download/flpw-dev/flipper-z-any-core2_firmware-flpw-dev-a1b2c3d4.tgz`,
        },
        {
          name: "flipper-z-any-scripts-flpw-dev-a1b2c3d4.tgz",
          size: 180000,
          browser_download_url: `https://github.com/${REPO}/releases/download/flpw-dev/flipper-z-any-scripts-flpw-dev-a1b2c3d4.tgz`,
        },
        {
          name: "flipper-z-f7-resources-flpw-dev-a1b2c3d4.tgz",
          size: 8100000,
          browser_download_url: `https://github.com/${REPO}/releases/download/flpw-dev/flipper-z-f7-resources-flpw-dev-a1b2c3d4.tgz`,
        },
        {
          name: "SHA256SUMS",
          size: 512,
          browser_download_url: `https://github.com/${REPO}/releases/download/flpw-dev/SHA256SUMS`,
        },
      ],
    },
    {
      tag_name: "empty-release",
      name: "empty-release",
      prerelease: false,
      draft: false,
      published_at: "2026-10-01T00:00:00Z",
      html_url: `https://github.com/${REPO}/releases/tag/empty-release`,
      body: "",
      assets: [],
    },
  ];

  await withCache(async (callCached, store) => {
    await withFetch(
      (url) => {
        const parsed = new URL(url);
        if (parsed.hostname === "api.github.com") return Response.json(dirReleases);
        if (parsed.pathname.endsWith("/flpw-002/SHA256SUMS")) {
          return new Response(
            [
              `${shaTgz}  flipper-z-f7-update-flpw-002.tgz`,
              `${shaZip}  flipper-z-f7-update-flpw-002.zip`,
              `${shaDfu}  flipper-z-f7-full-flpw-002.dfu`,
              `${shaSdk}  flipper-z-f7-sdk-flpw-002.zip`,
              `${shaCore2}  flipper-z-any-core2_firmware-flpw-002.tgz`,
              `${shaScripts}  flipper-z-any-scripts-flpw-002.tgz`,
              `${shaResources}  flipper-z-f7-resources-flpw-002.tgz`,
            ].join("\n") + "\n",
          );
        }
        if (parsed.pathname.endsWith("/flpw-003-rc1/SHA256SUMS")) {
          return new Response(
            `${shaRcTgz}  flipper-z-f7-update-flpw-003-rc1.tgz\n${shaRcSdk}  flipper-z-f7-sdk-flpw-003-rc1.zip\n`,
          );
        }
        if (parsed.pathname.endsWith("/flpw-dev/SHA256SUMS")) {
          return new Response(
            [
              `${shaDevTgz}  flipper-z-f7-update-flpw-dev-a1b2c3d4.tgz`,
              `${shaDevZip}  flipper-z-f7-update-flpw-dev-a1b2c3d4.zip`,
              `${shaDevDfu}  flipper-z-f7-full-flpw-dev-a1b2c3d4.dfu`,
              `${shaDevSdk}  flipper-z-f7-sdk-flpw-dev-a1b2c3d4.zip`,
              `${shaDevCore2}  flipper-z-any-core2_firmware-flpw-dev-a1b2c3d4.tgz`,
              `${shaDevScripts}  flipper-z-any-scripts-flpw-dev-a1b2c3d4.tgz`,
              `${shaDevResources}  flipper-z-f7-resources-flpw-dev-a1b2c3d4.tgz`,
            ].join("\n") + "\n",
          );
        }
        return new Response("not found", { status: 404 });
      },
      async (seen) => {
        const res = await callCached("/firmware/directory.json");
        assert.equal(res.status, 200);
        assert.equal(res.headers.get("access-control-allow-origin"), "*");
        assert.equal(res.headers.get("cache-control"), "public, max-age=300");
        const body = await res.json();
        assert.deepEqual(
          body.channels.map((c) => c.id),
          ["release", "release-candidate", "development"],
        );

        const relCh = body.channels.find((c) => c.id === "release");
        const rcCh = body.channels.find((c) => c.id === "release-candidate");
        const devCh = body.channels.find((c) => c.id === "development");
        assert.ok(relCh && rcCh && devCh);
        assert.equal(relCh.title, "Release");
        assert.equal(typeof relCh.description, "string");
        // Emits only the single newest stable release (flpw-002, not flpw-001)
        assert.equal(relCh.versions.length, 1);
        assert.equal(relCh.versions[0].version, "flpw-002");
        assert.equal(relCh.versions[0].changelog, "Stable notes");
        assert.equal(
          relCh.versions[0].timestamp,
          Math.floor(Date.parse("2026-12-07T00:00:00Z") / 1000),
        );
        assert.deepEqual(relCh.versions[0].files, [
          {
            url: "https://flipware-fw.dev/api/download/flpw-002/flipper-z-f7-update-flpw-002.tgz",
            target: "f7",
            type: "update_tgz",
            sha256: shaTgz,
          },
          {
            url: "https://flipware-fw.dev/api/download/flpw-002/flipper-z-f7-update-flpw-002.zip",
            target: "f7",
            type: "update_zip",
            sha256: shaZip,
          },
          {
            url: "https://flipware-fw.dev/api/download/flpw-002/flipper-z-f7-full-flpw-002.dfu",
            target: "f7",
            type: "full_dfu",
            sha256: shaDfu,
          },
          {
            url: "https://flipware-fw.dev/api/download/flpw-002/flipper-z-f7-sdk-flpw-002.zip",
            target: "f7",
            type: "sdk_zip",
            sha256: shaSdk,
          },
          {
            url: "https://flipware-fw.dev/api/download/flpw-002/flipper-z-any-core2_firmware-flpw-002.tgz",
            target: "any",
            type: "core2_firmware_tgz",
            sha256: shaCore2,
          },
          {
            url: "https://flipware-fw.dev/api/download/flpw-002/flipper-z-any-scripts-flpw-002.tgz",
            target: "any",
            type: "scripts_tgz",
            sha256: shaScripts,
          },
          {
            url: "https://flipware-fw.dev/api/download/flpw-002/flipper-z-f7-resources-flpw-002.tgz",
            target: "f7",
            type: "resources_tgz",
            sha256: shaResources,
          },
        ]);

        assert.deepEqual(
          rcCh.versions.map((v) => v.version),
          ["flpw-003-rc1"],
        );
        assert.deepEqual(
          rcCh.versions[0].files.map((f) => [f.type, f.target, f.sha256]),
          [
            ["update_tgz", "f7", shaRcTgz],
            ["sdk_zip", "f7", shaRcSdk],
          ],
        );

        assert.deepEqual(
          devCh.versions.map((v) => v.version),
          ["flpw-dev"],
        );
        assert.deepEqual(
          devCh.versions[0].files.map((f) => [f.type, f.target, f.sha256]),
          [
            ["update_tgz", "f7", shaDevTgz],
            ["update_zip", "f7", shaDevZip],
            ["full_dfu", "f7", shaDevDfu],
            ["sdk_zip", "f7", shaDevSdk],
            ["core2_firmware_tgz", "any", shaDevCore2],
            ["scripts_tgz", "any", shaDevScripts],
            ["resources_tgz", "f7", shaDevResources],
          ],
        );

        const fetchesAfterFirst = seen.length;
        // Alias /directory.json hits the same 300s cached entry without new upstream fetches.
        const alias = await callCached("/directory.json");
        assert.equal(alias.status, 200);
        assert.equal(alias.headers.get("access-control-allow-origin"), "*");
        assert.deepEqual(await alias.json(), body);
        assert.equal(seen.length, fetchesAfterFirst);
        assert.ok(store.has("https://flipware-fw.dev/firmware/directory.json"));
      },
    );
  });
});

test("buildDirectory emits only the single newest version per channel and omits empty channels", () => {
  const dir = buildDirectory(
    [
      {
        tag: "v1.0.0",
        prerelease: false,
        channel: "release",
        date: "2026-10-01T00:00:00Z",
        notes: "Old tag",
        assets: [{ name: "flipper-z-f7-update-v1.0.0.tgz" }],
      },
      {
        tag: "flpw-002",
        prerelease: false,
        channel: "release",
        date: "2026-12-07T00:00:00Z",
        notes: "Newest stable",
        assets: [{ name: "flipper-z-f7-update-flpw-002.tgz" }],
      },
      {
        tag: "flpw-001",
        prerelease: false,
        channel: "release",
        date: "2026-11-15T00:00:00Z",
        notes: "Middle stable",
        assets: [{ name: "flipper-z-f7-update-flpw-001.tgz" }],
      },
      {
        tag: "flpw-dev",
        prerelease: true,
        channel: "dev",
        date: "2026-12-12T00:00:00Z",
        notes: "Dev",
        assets: [{ name: "flipper-z-f7-update-flpw-dev-12345678.tgz" }],
      },
    ],
    "https://flipware-fw.dev",
  );

  // release-candidate has no releases, so it must be omitted entirely.
  assert.deepEqual(
    dir.channels.map((c) => c.id),
    ["release", "development"],
  );
  assert.deepEqual(
    dir.channels[0].versions.map((v) => v.version),
    ["flpw-002"],
  );
  assert.deepEqual(
    dir.channels[1].versions.map((v) => v.version),
    ["flpw-dev"],
  );
  assert.deepEqual(buildDirectory([], "https://flipware-fw.dev"), { channels: [] });
});

test("buildDirectory prefers SHA256SUMS-listed assets and trimRelease/appsCatalog select newest by timestamp on multi-asset flpw-dev", async () => {
  const shaNewTgz = "e".repeat(64);
  const shaNewSdk = "f".repeat(64);
  const devRelease = {
    tag_name: "flpw-dev",
    name: "flpw-dev-1fb7d83f",
    prerelease: true,
    draft: false,
    published_at: "2026-12-12T00:00:00Z",
    html_url: `https://github.com/${REPO}/releases/tag/flpw-dev`,
    body: "Dev notes",
    assets: [
      {
        name: "flipper-z-f7-update-flpw-dev-0d74f7dd.tgz",
        size: 13000000,
        created_at: "2026-12-01T00:00:00Z",
        updated_at: "2026-12-01T00:00:00Z",
        browser_download_url: `https://github.com/${REPO}/releases/download/flpw-dev/flipper-z-f7-update-flpw-dev-0d74f7dd.tgz`,
      },
      {
        name: "flipper-z-f7-update-flpw-dev-1fb7d83f.tgz",
        size: 13200000,
        created_at: "2026-12-12T00:00:00Z",
        updated_at: "2026-12-12T00:00:00Z",
        browser_download_url: `https://github.com/${REPO}/releases/download/flpw-dev/flipper-z-f7-update-flpw-dev-1fb7d83f.tgz`,
      },
      {
        name: "flipper-z-f7-sdk-flpw-dev-0d74f7dd.zip",
        size: 2000000,
        created_at: "2026-12-01T00:00:00Z",
        updated_at: "2026-12-01T00:00:00Z",
        browser_download_url: `https://github.com/${REPO}/releases/download/flpw-dev/flipper-z-f7-sdk-flpw-dev-0d74f7dd.zip`,
      },
      {
        name: "flipper-z-f7-sdk-flpw-dev-1fb7d83f.zip",
        size: 2050000,
        created_at: "2026-12-12T00:00:00Z",
        updated_at: "2026-12-12T00:00:00Z",
        browser_download_url: `https://github.com/${REPO}/releases/download/flpw-dev/flipper-z-f7-sdk-flpw-dev-1fb7d83f.zip`,
      },
      {
        name: "SHA256SUMS",
        size: 200,
        created_at: "2026-12-12T00:00:00Z",
        updated_at: "2026-12-12T00:00:00Z",
        browser_download_url: `https://github.com/${REPO}/releases/download/flpw-dev/SHA256SUMS`,
      },
    ],
  };

  const trimmed = trimRelease(devRelease);
  assert.equal(trimmed.package.name, "flipper-z-f7-update-flpw-dev-1fb7d83f.tgz");
  assert.equal(trimmed.assets[0].updated_at, "2026-12-01T00:00:00Z");
  assert.equal(trimmed.assets[1].created_at, "2026-12-12T00:00:00Z");

  // Even if SHA256SUMS hashes the older asset while a newer asset exists, buildDirectory prefers the checksummed asset.
  const shaOldTgz = "c".repeat(64);
  const dirPreferSums = buildDirectory([trimmed], "https://flipware-fw.dev", {
    "flpw-dev": {
      "flipper-z-f7-update-flpw-dev-0d74f7dd.tgz": shaOldTgz,
      "flipper-z-f7-sdk-flpw-dev-1fb7d83f.zip": shaNewSdk,
    },
  });
  const devChPreferSums = dirPreferSums.channels.find((c) => c.id === "development");
  assert.equal(
    devChPreferSums.versions[0].files[0].url,
    "https://flipware-fw.dev/api/download/flpw-dev/flipper-z-f7-update-flpw-dev-0d74f7dd.tgz",
  );
  assert.equal(devChPreferSums.versions[0].files[0].sha256, shaOldTgz);

  // When SHA256SUMS hashes the latest assets, buildDirectory selects them and emits their 64-char digests.
  const dir = buildDirectory([trimmed], "https://flipware-fw.dev", {
    "flpw-dev": {
      "flipper-z-f7-update-flpw-dev-1fb7d83f.tgz": shaNewTgz,
      "flipper-z-f7-sdk-flpw-dev-1fb7d83f.zip": shaNewSdk,
    },
  });
  const devCh = dir.channels.find((c) => c.id === "development");
  assert.equal(devCh.versions.length, 1);
  assert.deepEqual(devCh.versions[0].files, [
    {
      url: "https://flipware-fw.dev/api/download/flpw-dev/flipper-z-f7-update-flpw-dev-1fb7d83f.tgz",
      target: "f7",
      type: "update_tgz",
      sha256: shaNewTgz,
    },
    {
      url: "https://flipware-fw.dev/api/download/flpw-dev/flipper-z-f7-sdk-flpw-dev-1fb7d83f.zip",
      target: "f7",
      type: "sdk_zip",
      sha256: shaNewSdk,
    },
  ]);

  // /api/apps fallback selects the newest SDK asset by timestamp.
  await withFetch(
    (url) => {
      if (new URL(url).hostname === "api.github.com") return Response.json([devRelease]);
      return new Response("unexpected", { status: 500 });
    },
    async () => {
      const res = await call("/api/apps");
      assert.equal(res.status, 200);
      const body = await res.json();
      assert.equal(body.sdk_asset, "flipper-z-f7-sdk-flpw-dev-1fb7d83f.zip");
      assert.equal(
        body.sdk_url,
        `https://github.com/${REPO}/releases/download/flpw-dev/flipper-z-f7-sdk-flpw-dev-1fb7d83f.zip`,
      );
    },
  );
});

test("buildDirectory handles releases without SHA256SUMS gracefully", () => {
  const dir = buildDirectory(
    [
      {
        tag: "flpw-001",
        prerelease: false,
        channel: "release",
        date: "2026-11-01T00:00:00Z",
        notes: "Initial",
        assets: [{ name: "flipper-z-f7-update-flpw-001.tgz" }],
      },
    ],
    "https://flipware-fw.dev",
  );
  assert.equal(dir.channels[0].versions.length, 1);
  assert.equal(dir.channels[0].versions[0].files[0].sha256, "");
});

test("CORS headers and OPTIONS preflight work on /api/download (.tgz, .zip, .dfu, sdk.zip, repair .tgz) and directory.json routes", async () => {
  const bytes = new Uint8Array([0x50, 0x4b, 0x03, 0x04]);
  await withFetch(
    () => new Response(bytes, { headers: { "content-length": String(bytes.length) } }),
    async () => {
      for (const path of [
        "/firmware/directory.json",
        "/directory.json",
        "/api/download/flpw-002/flipper-z-f7-update-flpw-002.tgz",
        "/api/download/flpw-002/flipper-z-f7-sdk-flpw-002.zip",
        "/api/download/flpw-002/flipper-z-any-core2_firmware-flpw-002.tgz",
        "/api/download/flpw-002/flipper-z-any-scripts-flpw-002.tgz",
        "/api/download/flpw-002/flipper-z-f7-resources-flpw-002.tgz",
      ]) {
        const pre = await call(path, { method: "OPTIONS" });
        assert.equal(pre.status, 204, path);
        assert.equal(pre.headers.get("access-control-allow-origin"), "*", path);
        assert.match(pre.headers.get("access-control-allow-methods") || "", /GET/);
        assert.match(pre.headers.get("access-control-allow-methods") || "", /OPTIONS/);
      }

      for (const tgzFile of [
        "flipper-z-f7-update-flpw-002.tgz",
        "flipper-z-any-core2_firmware-flpw-002.tgz",
        "flipper-z-any-scripts-flpw-002.tgz",
        "flipper-z-f7-resources-flpw-002.tgz",
      ]) {
        const res = await call(`/api/download/flpw-002/${tgzFile}`);
        assert.equal(res.status, 200, tgzFile);
        assert.equal(res.headers.get("access-control-allow-origin"), "*", tgzFile);
        assert.equal(res.headers.get("content-type"), "application/gzip", tgzFile);
      }

      const zip = await call("/api/download/flpw-002/flipper-z-f7-update-flpw-002.zip");
      assert.equal(zip.status, 200);
      assert.equal(zip.headers.get("access-control-allow-origin"), "*");
      assert.equal(zip.headers.get("content-type"), "application/zip");

      const sdk = await call("/api/download/flpw-002/flipper-z-f7-sdk-flpw-002.zip");
      assert.equal(sdk.status, 200);
      assert.equal(sdk.headers.get("access-control-allow-origin"), "*");
      assert.equal(sdk.headers.get("content-type"), "application/zip");

      const dfu = await call("/api/download/flpw-002/flipper-z-f7-full-flpw-002.dfu");
      assert.equal(dfu.status, 200);
      assert.equal(dfu.headers.get("access-control-allow-origin"), "*");
      assert.equal(dfu.headers.get("content-type"), "application/octet-stream");

      // Disallowed files still return 400 with CORS header
      const bad = await call("/api/download/flpw-002/random.zip");
      assert.equal(bad.status, 400);
      assert.equal(bad.headers.get("access-control-allow-origin"), "*");
    },
  );
});

test("/api/asset-packs/download serves cached archives without re-fetching catalog after eviction", async () => {
  const tarUrl = SAMPLE_CATALOG.packs[0].files[1].url;
  const unlistedTarUrl =
    "https://up.momentum-fw.dev/builds/asset-packs/unlisted/download/unlisted.tar.gz";
  const offOriginUrl = "https://evil.example/payload.tar.gz";
  const payload = new Uint8Array([0x1f, 0x8b, 0x08, 0x00, 1, 2]);

  await withCache(async (callCached, store) => {
    await withFetch(
      (url) => {
        if (url === ASSET_PACKS_URL) return Response.json(SAMPLE_CATALOG);
        if (url === tarUrl)
          return new Response(payload, { headers: { "content-length": String(payload.length) } });
        return new Response("unexpected", { status: 500 });
      },
      async (seen) => {
        const first = await callCached(
          `/api/asset-packs/download?url=${encodeURIComponent(tarUrl)}`,
        );
        assert.equal(first.status, 200);
        assert.deepEqual(new Uint8Array(await first.arrayBuffer()), payload);
        assert.equal(seen.length, 2);

        // Simulate LIST_TTL expiration while the binary stays cached under FILE_TTL.
        assert.equal(store.delete("https://flipware-fw.dev/api/asset-packs"), true);
        const fetchesBeforeHit = seen.length;

        const second = await callCached(
          `/api/asset-packs/download?url=${encodeURIComponent(tarUrl)}`,
        );
        assert.equal(second.status, 200);
        assert.deepEqual(new Uint8Array(await second.arrayBuffer()), payload);
        assert.equal(seen.length, fetchesBeforeHit, "cache hit must make zero outbound fetches");
        assert.equal(
          seen.filter((u) => u === ASSET_PACKS_URL).length,
          1,
          "cache hit must not re-fetch ASSET_PACKS_URL",
        );

        // Off-origin URLs are rejected before cache lookup or catalog fetch and never cached.
        const offOriginPath = `/api/asset-packs/download?url=${encodeURIComponent(offOriginUrl)}`;
        const offOriginRes = await callCached(offOriginPath);
        assert.equal(offOriginRes.status, 400);
        assert.equal(seen.length, fetchesBeforeHit);
        assert.equal(store.has(`https://flipware-fw.dev${offOriginPath}`), false);

        // Unallowlisted same-origin pack URLs return 400 without caching or fetching the binary.
        const unlistedPath = `/api/asset-packs/download?url=${encodeURIComponent(unlistedTarUrl)}`;
        const unlistedRes = await callCached(unlistedPath);
        assert.equal(unlistedRes.status, 400);
        assert.ok(!seen.includes(unlistedTarUrl), "unallowlisted pack binary must not be fetched");
        assert.equal(store.has(`https://flipware-fw.dev${unlistedPath}`), false);
      },
    );
  });
});

function makeMockReleases(count, { withDigest = false, withSums = true } = {}) {
  return Array.from({ length: count }, (_, i) => {
    const num = String(i + 1).padStart(3, "0");
    const tag = `flpw-${num}`;
    const pkg = `flipper-z-f7-update-${tag}.tgz`;
    const sha = num.repeat(22).slice(0, 64);
    const pkgAsset = {
      name: pkg,
      size: 13000000,
      browser_download_url: `https://github.com/${REPO}/releases/download/${tag}/${pkg}`,
      ...(withDigest ? { digest: `sha256:${sha}` } : {}),
    };
    const assets = [pkgAsset];
    if (withSums) {
      assets.push({
        name: "SHA256SUMS",
        size: 200,
        browser_download_url: `https://github.com/${REPO}/releases/download/${tag}/SHA256SUMS`,
      });
    }
    return {
      tag_name: tag,
      name: tag,
      prerelease: false,
      draft: false,
      published_at: "2026-12-07T00:00:00Z",
      html_url: `https://github.com/${REPO}/releases/tag/${tag}`,
      body: `Notes for ${tag}`,
      assets,
    };
  });
}

test("trimRelease extracts lowercase sha256 from asset digest and buildDirectory prefers sumsByTag over asset.sha256", () => {
  const upper = "ABCDEF01".repeat(8);
  const lower = upper.toLowerCase();
  const sumSha = "9".repeat(64);
  const trimmed = trimRelease({
    tag_name: "flpw-010",
    name: "flpw-010",
    prerelease: false,
    draft: false,
    published_at: "2026-12-10T00:00:00Z",
    html_url: `https://github.com/${REPO}/releases/tag/flpw-010`,
    body: "Digest notes",
    assets: [
      {
        name: "flipper-z-f7-update-flpw-010.tgz",
        size: 13000000,
        browser_download_url: `https://github.com/${REPO}/releases/download/flpw-010/flipper-z-f7-update-flpw-010.tgz`,
        digest: `sha256:${upper}`,
      },
      {
        name: "flipper-z-f7-update-flpw-010.zip",
        size: 13500000,
        browser_download_url: `https://github.com/${REPO}/releases/download/flpw-010/flipper-z-f7-update-flpw-010.zip`,
        digest: "sha512:not-sha256",
      },
      {
        name: "flipper-z-f7-full-flpw-010.dfu",
        size: 900000,
        browser_download_url: `https://github.com/${REPO}/releases/download/flpw-010/flipper-z-f7-full-flpw-010.dfu`,
        digest: "sha256:short",
      },
    ],
  });

  assert.equal(trimmed.assets[0].sha256, lower);
  assert.equal("sha256" in trimmed.assets[1], false);
  assert.equal("sha256" in trimmed.assets[2], false);

  // Without sumsByTag, falls back to asset.sha256 then ""
  const fromDigest = buildDirectory([trimmed], "https://flipware-fw.dev");
  assert.equal(fromDigest.channels[0].versions[0].files[0].sha256, lower);
  assert.equal(fromDigest.channels[0].versions[0].files[1].sha256, "");
  assert.equal(fromDigest.channels[0].versions[0].files[2].sha256, "");

  // With sumsByTag, sumsByTag takes precedence over asset.sha256
  const fromSums = buildDirectory([trimmed], "https://flipware-fw.dev", {
    "flpw-010": { "flipper-z-f7-update-flpw-010.tgz": sumSha },
  });
  assert.equal(fromSums.channels[0].versions[0].files[0].sha256, sumSha);
});

test("/firmware/directory.json uses GitHub asset digests in 1 outbound fetch across 30 releases (regression)", async () => {
  const thirty = makeMockReleases(30, { withDigest: true, withSums: true });
  await withCache(async (callCached, store) => {
    await withFetch(
      (url) => {
        if (url.startsWith("https://api.github.com/")) return Response.json(thirty);
        throw new Error(`Unexpected SHA256SUMS fetch: ${url}`);
      },
      async (seen) => {
        const res = await callCached("/firmware/directory.json");
        assert.equal(res.status, 200);
        assert.equal(res.headers.get("cache-control"), "public, max-age=300");
        assert.equal(seen.length, 1);
        const body = await res.json();
        const versions = body.channels.find((c) => c.id === "release").versions;
        assert.equal(versions.length, 1);
        assert.equal(versions[0].version, "flpw-001");
        assert.equal(versions[0].files[0].sha256, "001".repeat(22).slice(0, 64));
        assert.ok(store.has("https://flipware-fw.dev/firmware/directory.json"));
      },
    );
  });
});

test("/firmware/directory.json selects channel head before SHA256SUMS fallback across 30 releases (regression)", async () => {
  const thirty = makeMockReleases(30, { withDigest: false, withSums: true });
  let inFlight = 0;
  let maxConcurrent = 0;
  let totalSubrequests = 0;

  await withCache(async (callCached, store) => {
    await withFetch(
      async (url) => {
        inFlight++;
        maxConcurrent = Math.max(maxConcurrent, inFlight);
        try {
          await new Promise((r) => setTimeout(r, 5));
          if (url.startsWith("https://api.github.com/")) {
            totalSubrequests += 1;
            return Response.json(thirty);
          }
          totalSubrequests += 2; // GitHub 302 redirect + asset response
          const m = /\/(flpw-(\d{3}))\/SHA256SUMS$/.exec(url);
          assert.ok(m, `unexpected url: ${url}`);
          const sha = m[2].repeat(22).slice(0, 64);
          return new Response(`${sha}  flipper-z-f7-update-${m[1]}.tgz\n`);
        } finally {
          inFlight--;
        }
      },
      async (seen) => {
        const res1 = await callCached("/firmware/directory.json");
        assert.equal(res1.status, 200);
        assert.equal(res1.headers.get("cache-control"), "public, max-age=300");
        assert.ok(maxConcurrent <= 6, `expected <=6 concurrent fetches, saw ${maxConcurrent}`);
        assert.equal(totalSubrequests, 1 + 2 * 1);
        assert.equal(seen.length, 2);
        assert.equal(store.has("https://flipware-fw.dev/firmware/directory.json"), true);
        assert.equal(store.has("https://flipware-fw.dev/api/download/flpw-001/SHA256SUMS"), true);
        const body1 = await res1.json();
        const versions1 = body1.channels.find((c) => c.id === "release").versions;
        assert.equal(versions1.length, 1);
        assert.equal(versions1[0].version, "flpw-001");
        assert.equal(versions1[0].files[0].sha256, "001".repeat(22).slice(0, 64));

        // Second request hits the cached directory with zero outbound fetches.
        totalSubrequests = 0;
        maxConcurrent = 0;
        const res2 = await callCached("/firmware/directory.json");
        assert.equal(res2.status, 200);
        assert.equal(res2.headers.get("cache-control"), "public, max-age=300");
        assert.equal(totalSubrequests, 0);
        assert.equal(seen.length, 2);
        const body2 = await res2.json();
        assert.deepEqual(body2, body1);
      },
    );
  });
});

test("/firmware/directory.json fetches at most 3 SHA256SUMS across 30 multi-channel releases without digests (regression)", async () => {
  const makeChannelRelease = (tag, { prerelease = false, publishedAt }) => ({
    tag_name: tag,
    name: tag,
    prerelease,
    draft: false,
    published_at: publishedAt,
    html_url: `https://github.com/${REPO}/releases/tag/${tag}`,
    body: `Notes for ${tag}`,
    assets: [
      {
        name: `flipper-z-f7-update-${tag}.tgz`,
        size: 13000000,
        browser_download_url: `https://github.com/${REPO}/releases/download/${tag}/flipper-z-f7-update-${tag}.tgz`,
      },
      {
        name: "SHA256SUMS",
        size: 200,
        browser_download_url: `https://github.com/${REPO}/releases/download/${tag}/SHA256SUMS`,
      },
    ],
  });

  // 30 releases total: 15 stable, 14 release-candidate, and 1 rolling dev.
  const thirtyMulti = [
    ...Array.from({ length: 15 }, (_, i) => {
      const day = String(15 - i).padStart(2, "0");
      return makeChannelRelease(`flpw-1.${15 - i}.0`, {
        prerelease: false,
        publishedAt: `2026-12-${day}T00:00:00Z`,
      });
    }),
    ...Array.from({ length: 14 }, (_, i) => {
      const day = String(14 - i).padStart(2, "0");
      return makeChannelRelease(`flpw-2.0.0-rc${14 - i}`, {
        prerelease: true,
        publishedAt: `2026-12-${day}T12:00:00Z`,
      });
    }),
    makeChannelRelease("flpw-dev", {
      prerelease: true,
      publishedAt: "2026-12-20T00:00:00Z",
    }),
  ];
  assert.equal(thirtyMulti.length, 30);

  const expectedSums = {
    "flpw-1.15.0": "a".repeat(64),
    "flpw-2.0.0-rc14": "b".repeat(64),
    "flpw-dev": "c".repeat(64),
  };
  let totalSubrequests = 0;

  await withCache(async (callCached, store) => {
    await withFetch(
      (url) => {
        if (url.startsWith("https://api.github.com/")) {
          totalSubrequests += 1;
          return Response.json(thirtyMulti);
        }
        totalSubrequests += 2;
        const m = /\/([^/]+)\/SHA256SUMS$/.exec(url);
        assert.ok(m, `unexpected url: ${url}`);
        const tag = decodeURIComponent(m[1]);
        assert.ok(
          Object.hasOwn(expectedSums, tag),
          `discarded release SHA256SUMS must not be fetched: ${tag}`,
        );
        return new Response(`${expectedSums[tag]}  flipper-z-f7-update-${tag}.tgz\n`);
      },
      async (seen) => {
        const res1 = await callCached("/firmware/directory.json");
        assert.equal(res1.status, 200);
        assert.equal(res1.headers.get("cache-control"), "public, max-age=300");
        assert.equal(seen.length, 4);
        assert.equal(totalSubrequests, 1 + 2 * 3);
        assert.equal(store.has("https://flipware-fw.dev/firmware/directory.json"), true);
        for (const tag of Object.keys(expectedSums)) {
          assert.equal(
            store.has(`https://flipware-fw.dev/api/download/${encodeURIComponent(tag)}/SHA256SUMS`),
            true,
          );
        }

        const body1 = await res1.json();
        const expected = buildDirectory(
          thirtyMulti.map(trimRelease),
          "https://flipware-fw.dev",
          Object.fromEntries(
            Object.entries(expectedSums).map(([tag, sha]) => [
              tag,
              { [`flipper-z-f7-update-${tag}.tgz`]: sha },
            ]),
          ),
        );
        assert.deepEqual(body1, expected);

        totalSubrequests = 0;
        const res2 = await callCached("/firmware/directory.json");
        assert.equal(res2.status, 200);
        assert.equal(totalSubrequests, 0);
        assert.equal(seen.length, 4);
      },
    );
  });
});

test("/api/apps/download serves cached .fap binaries without re-fetching SHA256SUMS after eviction", async () => {
  const fapBytes = new Uint8Array([0x7f, 0x45, 0x4c, 0x46, 9, 8, 7]);
  const sumsUrl = `https://github.com/${REPO}/releases/download/flpw-dev/SHA256SUMS`;
  const signedFapUrl = `https://github.com/${REPO}/releases/download/flpw-dev/nfc_magic.fap`;
  const unsignedFapUrl = `https://github.com/${REPO}/releases/download/flpw-dev/unsigned.fap`;

  await withCache(async (callCached, store) => {
    await withFetch(
      (url) => {
        if (url === sumsUrl) return new Response(`${SHA}  nfc_magic.fap\n`);
        if (url === signedFapUrl)
          return new Response(fapBytes, { headers: { "content-length": String(fapBytes.length) } });
        return new Response("not found", { status: 404 });
      },
      async (seen) => {
        const first = await callCached("/api/apps/download/flpw-dev/nfc_magic.fap");
        assert.equal(first.status, 200);
        assert.equal(first.headers.get("access-control-allow-origin"), "*");
        assert.deepEqual(new Uint8Array(await first.arrayBuffer()), fapBytes);
        assert.equal(seen.length, 2);

        // Simulate DEV_SUMS_TTL (60s) expiration while the .fap stays cached under FILE_TTL (3600s).
        assert.equal(
          store.delete("https://flipware-fw.dev/api/download/flpw-dev/SHA256SUMS"),
          true,
        );
        const fetchesBeforeHit = seen.length;

        const second = await callCached("/api/apps/download/flpw-dev/nfc_magic.fap");
        assert.equal(second.status, 200);
        assert.equal(second.headers.get("access-control-allow-origin"), "*");
        assert.deepEqual(new Uint8Array(await second.arrayBuffer()), fapBytes);
        assert.equal(
          seen.length,
          fetchesBeforeHit,
          "cache hit must make zero outbound fetches to GitHub",
        );

        // Unsigned .fap files return 400 with CORS headers without caching or fetching the binary.
        const unsignedRes = await callCached("/api/apps/download/flpw-dev/unsigned.fap");
        assert.equal(unsignedRes.status, 400);
        assert.equal(unsignedRes.headers.get("access-control-allow-origin"), "*");
        assert.ok(!seen.includes(unsignedFapUrl), "unsigned .fap binary must not be fetched");
        assert.equal(
          store.has("https://flipware-fw.dev/api/apps/download/flpw-dev/unsigned.fap"),
          false,
        );
      },
    );
  });
});

test("/firmware/directory.json coalesces 5 concurrent cold misses into 1 GitHub API fetch (regression)", async () => {
  const releases = makeMockReleases(5, { withDigest: true, withSums: true });
  await withCache(async (callCached) => {
    await withFetch(
      async (url) => {
        await new Promise((r) => setTimeout(r, 15));
        if (url.startsWith("https://api.github.com/")) return Response.json(releases);
        throw new Error(`Unexpected fetch: ${url}`);
      },
      async (seen) => {
        const responses = await Promise.all(
          Array.from({ length: 5 }, () => callCached("/firmware/directory.json")),
        );
        assert.equal(seen.length, 1, `expected 1 upstream fetch, got ${seen.length}`);
        const payloads = await Promise.all(
          responses.map(async (res) => {
            assert.equal(res.status, 200);
            return res.json();
          }),
        );
        for (let i = 1; i < payloads.length; i++) {
          assert.deepEqual(payloads[i], payloads[0]);
        }
      },
    );
  });
});

test("/firmware/directory.json does not cache incomplete responses when selected channel head SHA256SUMS throws or returns 502 (regression)", async () => {
  const releases = makeMockReleases(2, { withDigest: false, withSums: true });

  // Case 1: Selected channel head (flpw-001) SHA256SUMS returns HTTP 502
  await withCache(async (callCached, store) => {
    await withFetch(
      (url) => {
        if (url.startsWith("https://api.github.com/")) return Response.json(releases);
        if (url.endsWith("/flpw-001/SHA256SUMS")) {
          return new Response("bad gateway", { status: 502 });
        }
        throw new Error(`Discarded release must not be fetched: ${url}`);
      },
      async (seen) => {
        const res = await callCached("/firmware/directory.json");
        assert.equal(res.status, 200);
        assert.equal(res.headers.get("cache-control"), "no-store");
        assert.equal(seen.length, 2);
        assert.equal(store.has("https://flipware-fw.dev/firmware/directory.json"), false);
      },
    );
  });

  // Case 2: Selected channel head SHA256SUMS fetch throws a network error
  await withCache(async (callCached, store) => {
    await withFetch(
      (url) => {
        if (url.startsWith("https://api.github.com/")) return Response.json(releases);
        throw new Error("network reset");
      },
      async () => {
        const res = await callCached("/firmware/directory.json");
        assert.equal(res.status, 200);
        assert.equal(res.headers.get("cache-control"), "no-store");
        assert.equal(store.has("https://flipware-fw.dev/firmware/directory.json"), false);
      },
    );
  });
});

test("/firmware/directory.json ignores discarded release 502s and caches when selected channel head succeeds (regression)", async () => {
  const releases = makeMockReleases(2, { withDigest: false, withSums: true });

  await withCache(async (callCached, store) => {
    await withFetch(
      (url) => {
        if (url.startsWith("https://api.github.com/")) return Response.json(releases);
        if (url.endsWith("/flpw-001/SHA256SUMS")) {
          return new Response(`${"1".repeat(64)}  flipper-z-f7-update-flpw-001.tgz\n`);
        }
        return new Response("bad gateway", { status: 502 });
      },
      async (seen) => {
        const res = await callCached("/firmware/directory.json");
        assert.equal(res.status, 200);
        assert.equal(res.headers.get("cache-control"), "public, max-age=300");
        assert.equal(seen.length, 2);
        assert.ok(
          !seen.some((u) => u.includes("/flpw-002/")),
          "discarded release SHA256SUMS must not be fetched",
        );
        assert.equal(store.has("https://flipware-fw.dev/firmware/directory.json"), true);
        const body = await res.json();
        const versions = body.channels.find((c) => c.id === "release").versions;
        assert.equal(versions.length, 1);
        assert.equal(versions[0].version, "flpw-001");
        assert.equal(versions[0].files[0].sha256, "1".repeat(64));
      },
    );
  });
});

test("/firmware/directory.json benchmark: digest path drops from 31 fetches (61 subrequests) to 1 fetch and cuts cold-build wall time >80%", async () => {
  const digestReleases = makeMockReleases(30, { withDigest: true, withSums: true });
  const delay = (ms) => new Promise((r) => setTimeout(r, ms));

  // Simulate baseline (1 + 30 fetches with 20ms latency under Cloudflare's 6-connection limit)
  const measureBaseline = async () => {
    let inFlight = 0;
    const queue = [];
    const acquire = () =>
      new Promise((resolve) => {
        if (inFlight < 6) {
          inFlight++;
          resolve();
        } else {
          queue.push(resolve);
        }
      });
    const release = () => {
      inFlight--;
      if (queue.length) {
        inFlight++;
        queue.shift()();
      }
    };
    let fetches = 0;
    let subrequests = 0;
    const runFetch = async (isApi) => {
      await acquire();
      try {
        fetches++;
        subrequests += isApi ? 1 : 2;
        await delay(isApi ? 20 : 40);
      } finally {
        release();
      }
    };
    const t0 = performance.now();
    await runFetch(true);
    await Promise.all(Array.from({ length: 30 }, () => runFetch(false)));
    return { fetches, subrequests, wallMs: performance.now() - t0 };
  };

  const baseline = await measureBaseline();
  assert.equal(baseline.fetches, 31);
  assert.equal(baseline.subrequests, 61);

  let postFetches = 0;
  let postSubrequests = 0;
  let postWallMs = 0;
  await withFetch(
    async (url) => {
      postFetches++;
      postSubrequests += url.startsWith("https://api.github.com/") ? 1 : 2;
      await delay(20);
      if (url.startsWith("https://api.github.com/")) return Response.json(digestReleases);
      throw new Error(`Unexpected fetch on digest fast path: ${url}`);
    },
    async () => {
      const t0 = performance.now();
      const res = await call("/firmware/directory.json");
      assert.equal(res.status, 200);
      await res.json();
      postWallMs = performance.now() - t0;
    },
  );

  assert.equal(postFetches, 1);
  assert.equal(postSubrequests, 1);
  const reduction = 1 - postWallMs / baseline.wallMs;
  assert.ok(
    reduction > 0.8,
    `expected >80% cold-build wall time reduction (baseline=${baseline.wallMs.toFixed(1)}ms, post=${postWallMs.toFixed(1)}ms, reduction=${(reduction * 100).toFixed(1)}%)`,
  );
});

test("/firmware/directory.json checks newest asset digest via selectAsset on multi-asset flpw-dev", async () => {
  const shaOld = "a".repeat(64);
  const shaNew = "b".repeat(64);
  const devRelease = {
    tag_name: "flpw-dev",
    name: "flpw-dev",
    prerelease: true,
    draft: false,
    published_at: "2026-12-12T00:00:00Z",
    html_url: `https://github.com/${REPO}/releases/tag/flpw-dev`,
    body: "Dev notes",
    assets: [
      {
        name: "flipper-z-f7-update-flpw-dev-11111111.tgz",
        size: 13000000,
        created_at: "2026-12-01T00:00:00Z",
        updated_at: "2026-12-01T00:00:00Z",
        digest: `sha256:${shaOld}`,
        browser_download_url: `https://github.com/${REPO}/releases/download/flpw-dev/flipper-z-f7-update-flpw-dev-11111111.tgz`,
      },
      {
        name: "flipper-z-f7-update-flpw-dev-22222222.tgz",
        size: 13200000,
        created_at: "2026-12-12T00:00:00Z",
        updated_at: "2026-12-12T00:00:00Z",
        browser_download_url: `https://github.com/${REPO}/releases/download/flpw-dev/flipper-z-f7-update-flpw-dev-22222222.tgz`,
      },
      {
        name: "SHA256SUMS",
        size: 200,
        created_at: "2026-12-12T00:00:00Z",
        updated_at: "2026-12-12T00:00:00Z",
        browser_download_url: `https://github.com/${REPO}/releases/download/flpw-dev/SHA256SUMS`,
      },
    ],
  };

  const trimmed = trimRelease(devRelease);
  assert.equal(trimmed.assets[0].sha256, shaOld);
  assert.equal(trimmed.assets[0].updated_at, "2026-12-01T00:00:00Z");
  assert.equal(trimmed.assets[1].sha256, undefined);
  assert.equal(trimmed.assets[1].updated_at, "2026-12-12T00:00:00Z");

  let sumsFetched = 0;
  await withCache(async () => {
    await withFetch(
      (url) => {
        if (url.startsWith("https://api.github.com/")) return Response.json([devRelease]);
        if (url.endsWith("/flpw-dev/SHA256SUMS")) {
          sumsFetched++;
          return new Response(`${shaNew}  flipper-z-f7-update-flpw-dev-22222222.tgz\n`);
        }
        return new Response("not found", { status: 404 });
      },
      async () => {
        const res = await call("/firmware/directory.json");
        assert.equal(res.status, 200);
        assert.equal(sumsFetched, 1);
        const body = await res.json();
        const devCh = body.channels.find((c) => c.id === "development");
        assert.equal(devCh.versions[0].files[0].sha256, shaNew);
        assert.match(devCh.versions[0].files[0].url, /22222222\.tgz$/);
      },
    );
  });
});

test("/api/apps merges Flipper Lab API 88.3 catalog with Flipware curated apps, deduplicates by alias, and returns 11 categories", async () => {
  const curatedSha = "1".repeat(64);
  const upstreamSubSha = "2".repeat(64);
  const upstreamGameSha = "3".repeat(64);
  const catSubId = "64971d0f6617ba37a4bc79b3";
  const catGamesId = "64971d11be1a76c06747de2f";
  const uidSub = "64971d4d577d519190ede5c6";
  const uidGame = "64974bb6577d519190ede620";
  const verSub = "678790efd9b4ee25ba4f10a8";
  const verGame = "66705c5ab4ce289ac47422b6";

  const devReleases = [
    {
      tag_name: "flpw-dev",
      name: "flpw-dev",
      prerelease: true,
      draft: false,
      published_at: "2026-12-12T00:00:00Z",
      html_url: `https://github.com/${REPO}/releases/tag/flpw-dev`,
      body: "Dev build",
      assets: [
        {
          name: "catalog.json",
          size: 512,
          browser_download_url: `https://github.com/${REPO}/releases/download/flpw-dev/catalog.json`,
        },
        {
          name: "flipper-z-f7-sdk-flpw-dev-abc12345.zip",
          size: 2000000,
          browser_download_url: `https://github.com/${REPO}/releases/download/flpw-dev/flipper-z-f7-sdk-flpw-dev-abc12345.zip`,
        },
      ],
    },
  ];
  const curatedCatalog = {
    schema_version: 1,
    tag: "flpw-dev",
    api_version: "88.3",
    apps: [
      {
        id: "subghz_remote",
        alias: "subghz_remote",
        name: "Sub-GHz Remote",
        category: "Sub-GHz",
        sd_category: "Sub-GHz",
        version: "1.2",
        api_version: "88.3",
        description: "Curated Sub-GHz remote.",
        file: "subghz_remote.fap",
        size: 32000,
        sha256: curatedSha,
        md5: "a".repeat(32),
      },
    ],
  };

  const upstreamCategories = [
    { _id: catSubId, priority: 0, name: "Sub-GHz", applications: 1 },
    { _id: catGamesId, priority: 7, name: "Games", applications: 1 },
  ];
  const upstreamApps = [
    {
      _id: uidSub,
      created_at: 1700000000,
      updated_at: 1720000000,
      category_id: catSubId,
      alias: "subghz_remote",
      author: "DarkFlippers",
      downloads: 4200,
      current_version: {
        _id: verSub,
        status: "READY",
        name: "Sub-GHz Remote Upstream",
        version: "1.1",
        short_description: "Upstream duplicate that should be deduplicated.",
        current_build: { sdk: { target: "f7", api: "88.2" }, fap_hash: upstreamSubSha },
        icon_uri: `${FLIPPER_CATALOG_ORIGIN}/api/v0/application/version/assets/${verSub}`,
        screenshots: [
          `${FLIPPER_CATALOG_ORIGIN}/api/v0/application/version/assets/678790efd9b4ee25ba4f1065`,
        ],
      },
    },
    {
      _id: uidGame,
      created_at: 1700000100,
      updated_at: 1725000000,
      category_id: catGamesId,
      alias: "pokemon",
      author: "KBEmbedded",
      downloads: 9800,
      current_version: {
        _id: verGame,
        status: "READY",
        name: "Pokemon Trade Tool",
        version: "2.3",
        short_description: "Trade Pokemon over GPIO.",
        current_build: { sdk: { target: "f7", api: "88.2" }, fap_hash: upstreamGameSha },
        icon_uri: `${FLIPPER_CATALOG_ORIGIN}/api/v0/application/version/assets/${verGame}`,
        screenshots: [
          `${FLIPPER_CATALOG_ORIGIN}/api/v0/application/version/assets/66705c5ab4ce289ac47422ac`,
          "https://evil.example/not-allowed.png",
        ],
      },
    },
  ];

  await withCache(async (callCached, store) => {
    await withFetch(
      (url) => {
        const parsed = new URL(url);
        if (parsed.hostname === "api.github.com") return Response.json(devReleases);
        if (url === `https://github.com/${REPO}/releases/download/flpw-dev/catalog.json`) {
          return Response.json(curatedCatalog);
        }
        if (parsed.origin === FLIPPER_CATALOG_ORIGIN && parsed.pathname === "/api/v0/category") {
          assert.equal(parsed.searchParams.get("target"), "f7");
          assert.equal(parsed.searchParams.get("api"), "88.3");
          return Response.json(upstreamCategories);
        }
        if (
          parsed.origin === FLIPPER_CATALOG_ORIGIN &&
          parsed.pathname === "/api/v0/0/application"
        ) {
          assert.equal(parsed.searchParams.get("target"), "f7");
          assert.equal(parsed.searchParams.get("api"), "88.3");
          return Response.json(upstreamApps);
        }
        return new Response("unexpected", { status: 500 });
      },
      async (seen) => {
        const res = await callCached("/api/apps");
        assert.equal(res.status, 200);
        assert.equal(res.headers.get("access-control-allow-origin"), "*");
        const body = await res.json();

        assert.equal(body.upstream_degraded, false);
        assert.equal(body.categories.length, FLIPPER_CATEGORIES.length);
        assert.equal(body.apps.length, 2, "duplicate alias subghz_remote must be deduplicated");

        const sub = body.apps.find((a) => a.alias === "subghz_remote");
        assert.equal(sub.curated, true);
        assert.equal(sub.source, "flipware");
        assert.equal(sub.sha256, curatedSha, "curated binary hash takes precedence over upstream");
        assert.equal(
          sub.icon_uri,
          `${FLIPPER_CATALOG_ORIGIN}/api/v0/application/version/assets/${verSub}`,
        );
        assert.equal(
          "screenshots" in sub,
          false,
          "curated app without inline screenshots omits screenshots",
        );
        assert.equal(sub.downloads, 4200);

        const game = body.apps.find((a) => a.alias === "pokemon");
        assert.equal(game.curated, false);
        assert.equal(game.source, "flipper-lab");
        assert.equal(game.category, "Games");
        assert.equal(game.sha256, upstreamGameSha);
        assert.equal(game.download_path, `/api/apps/upstream/${verGame}/pokemon.fap`);
        assert.equal("screenshots" in game, false, "upstream catalog item omits screenshots");
        assert.equal("version_id" in game, false, "upstream catalog item omits version_id");
        assert.equal("created_at" in game, false, "upstream catalog item omits created_at");
        assert.equal(
          "sd_category" in game,
          false,
          "upstream catalog item omits duplicate sd_category",
        );
        assert.equal("md5" in game, false, "upstream catalog item omits null md5");

        const countAfterFirst = seen.length;
        const cachedRes = await callCached("/api/apps");
        assert.equal(cachedRes.status, 200);
        assert.equal(seen.length, countAfterFirst, "second request served from edge cache");
        assert.equal(
          store.get("https://flipware-fw.dev/api/apps").headers.get("cache-control"),
          "public, max-age=300",
        );
      },
    );
  });
});

test("/api/apps degrades gracefully to HTTP 200 with flpw-dev curated apps when Flipper Lab times out", async () => {
  const curatedCatalog = {
    schema_version: 1,
    tag: "flpw-dev",
    api_version: "88.3",
    apps: [
      {
        id: "nfc_magic",
        alias: "nfc_magic",
        name: "NFC Magic",
        category: "NFC",
        sd_category: "NFC",
        file: "nfc_magic.fap",
        sha256: SHA,
      },
    ],
  };
  const devReleases = [
    {
      tag_name: "flpw-dev",
      name: "flpw-dev",
      prerelease: true,
      draft: false,
      published_at: "2026-12-12T00:00:00Z",
      html_url: `https://github.com/${REPO}/releases/tag/flpw-dev`,
      body: "",
      assets: [
        {
          name: "catalog.json",
          size: 256,
          browser_download_url: `https://github.com/${REPO}/releases/download/flpw-dev/catalog.json`,
        },
      ],
    },
  ];

  await withCache(async (callCached, store) => {
    await withFetch(
      (url) => {
        const parsed = new URL(url);
        if (parsed.hostname === "api.github.com") return Response.json(devReleases);
        if (url === `https://github.com/${REPO}/releases/download/flpw-dev/catalog.json`) {
          return Response.json(curatedCatalog);
        }
        if (parsed.origin === FLIPPER_CATALOG_ORIGIN) {
          throw new Error("Simulated upstream timeout");
        }
        return new Response("unexpected", { status: 500 });
      },
      async () => {
        const res = await callCached("/api/apps");
        assert.equal(res.status, 200);
        const body = await res.json();
        assert.equal(body.upstream_degraded, true);
        assert.match(body.upstream_notice, /Flipper Lab/i);
        assert.equal(body.apps.length, 1);
        assert.equal(body.apps[0].id, "nfc_magic");
        assert.equal(body.apps[0].curated, true);
        assert.equal(
          store.get("https://flipware-fw.dev/api/apps").headers.get("cache-control"),
          "public, max-age=60",
        );
      },
    );
  });
});

test("/api/apps/upstream proxies allowlisted catalog.flipperzero.one .fap builds and blocks SSRF/invalid params", async () => {
  const verId = "678790efd9b4ee25ba4f10a8";
  const redirId = "66705c5ab4ce289ac47422b6";
  const fapBytes = new Uint8Array([0x7f, 0x45, 0x4c, 0x46, 0xaa, 0xbb]);

  await withFetch(
    (url) => {
      if (
        url ===
        `${FLIPPER_CATALOG_ORIGIN}/api/v0/application/version/${verId}/build/compatible?target=f7&api=88.3`
      ) {
        return new Response(fapBytes, { headers: { "content-length": String(fapBytes.length) } });
      }
      if (
        url ===
        `${FLIPPER_CATALOG_ORIGIN}/api/v0/application/version/${redirId}/build/compatible?target=f7&api=88.3`
      ) {
        return new Response(null, {
          status: 302,
          headers: { location: "https://evil.example/hijack.fap" },
        });
      }
      return new Response("unexpected", { status: 500 });
    },
    async (seen) => {
      const ok = await call(`/api/apps/upstream/${verId}/pokemon.fap`);
      assert.equal(ok.status, 200);
      assert.equal(ok.headers.get("access-control-allow-origin"), "*");
      assert.equal(ok.headers.get("content-type"), "application/octet-stream");
      assert.match(ok.headers.get("content-disposition"), /pokemon\.fap/);
      assert.deepEqual(new Uint8Array(await ok.arrayBuffer()), fapBytes);

      const redir = await call(`/api/apps/upstream/${redirId}/evil.fap`);
      assert.equal(redir.status, 502);
      assert.ok(
        !seen.includes("https://evil.example/hijack.fap"),
        "cross-origin redirect must not be followed",
      );

      const beforeBad = seen.length;
      for (const bad of [
        "/api/apps/upstream/not-a-hex-id/pokemon.fap",
        `/api/apps/upstream/${verId}/evil.sh`,
        `/api/apps/upstream/${verId}/..%2Fsecret.fap`,
      ]) {
        const res = await call(bad);
        assert.equal(res.status, 400, bad);
      }
      assert.equal(seen.length, beforeBad);
    },
  );
});

test("/api/apps/detail proxies sanitized Flipper Lab app details and rejects invalid ids", async () => {
  const uid = "64971d4d577d519190ede5c6";
  const validShot = `${FLIPPER_CATALOG_ORIGIN}/api/v0/application/version/assets/66705c5ab4ce289ac47422ac`;
  await withFetch(
    (url) => {
      if (url === `${FLIPPER_CATALOG_ORIGIN}/api/v0/application/${uid}?target=f7&api=88.3`) {
        return Response.json({
          _id: uid,
          current_version: {
            description: "Full description for Pokemon Trade Tool.",
            changelog: "v2.3 fixes",
            links: {
              source_code: {
                uri: "https://github.com/kbembedded/Flipper-Zero-Game-Boy-Pokemon-Trading",
              },
            },
            current_build: { metadata: { length: 189452 } },
            screenshots: [validShot, "https://evil.example/not-allowed.png"],
          },
        });
      }
      return new Response("unexpected", { status: 500 });
    },
    async () => {
      const ok = await call(`/api/apps/detail/${uid}`);
      assert.equal(ok.status, 200);
      const body = await ok.json();
      assert.equal(body.description, "Full description for Pokemon Trade Tool.");
      assert.equal(
        body.source_url,
        "https://github.com/kbembedded/Flipper-Zero-Game-Boy-Pokemon-Trading",
      );
      assert.equal(body.size, 189452);
      assert.deepEqual(body.screenshots, [validShot]);

      const bad = await call("/api/apps/detail/invalid-id");
      assert.equal(bad.status, 400);
    },
  );
});

test("mergeCatalogApps deduplicates case-insensitively by alias and preserves only explicit sanitized curated screenshots", () => {
  const validShot = `${FLIPPER_CATALOG_ORIGIN}/api/v0/application/version/assets/678790efd9b4ee25ba4f1065`;
  const merged = mergeCatalogApps(
    [
      {
        id: "subghz_remote",
        alias: "SubGHz_Remote",
        name: "Curated",
        sha256: "a".repeat(64),
        screenshots: [validShot, "https://evil.example/bad.png"],
      },
      {
        id: "nfc_magic",
        alias: "nfc_magic",
        name: "NFC Magic",
        sha256: "d".repeat(64),
        screenshots: [],
      },
    ],
    [
      {
        id: "subghz_remote",
        alias: "subghz_remote",
        name: "Upstream",
        sha256: "b".repeat(64),
        downloads: 50,
        screenshots: [
          `${FLIPPER_CATALOG_ORIGIN}/api/v0/application/version/assets/66705c5ab4ce289ac47422ac`,
        ],
      },
      { id: "snake", alias: "snake", name: "Snake", sha256: "c".repeat(64), downloads: 100 },
    ],
  );
  assert.equal(merged.length, 3);
  assert.equal(merged[0].name, "Curated");
  assert.equal(merged[0].downloads, 50);
  assert.deepEqual(merged[0].screenshots, [validShot]);
  assert.equal(
    "screenshots" in merged[1],
    false,
    "empty curated screenshots array must be omitted",
  );
  assert.equal(merged[2].id, "snake");
});

function makeUpstreamApp(index, categoryId) {
  return {
    _id: (index + 1).toString(16).padStart(24, "0"),
    created_at: 1700000000 + index,
    updated_at: 1720000000 + index,
    category_id: categoryId,
    alias: `app_${String(index).padStart(4, "0")}`,
    author: "FlipperDev",
    downloads: index,
    current_version: {
      _id: (index + 100000).toString(16).padStart(24, "0"),
      status: "READY",
      name: `App ${index}`,
      version: "1.0",
      short_description: `Description ${index}`,
      current_build: { sdk: { target: "f7", api: "88.3" }, fap_hash: SHA },
    },
  };
}

function makeCatalogRelease(tag = "flpw-dev") {
  return [
    {
      tag_name: tag,
      name: tag,
      prerelease: true,
      draft: false,
      published_at: "2026-12-12T00:00:00Z",
      html_url: `https://github.com/${REPO}/releases/tag/${tag}`,
      body: "Dev build",
      assets: [
        {
          name: "catalog.json",
          size: 512,
          browser_download_url: `https://github.com/${REPO}/releases/download/${tag}/catalog.json`,
        },
      ],
    },
  ];
}

test("/api/apps overlaps Flipper Lab category, page 0, page 1, and GitHub catalog.json in flight", async () => {
  const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));
  const catId = "64971d0f6617ba37a4bc79b3";
  const page0 = Array.from({ length: 500 }, (_, i) => makeUpstreamApp(i, catId));
  const page1 = Array.from({ length: 68 }, (_, i) => makeUpstreamApp(500 + i, catId));
  const releases = makeCatalogRelease();
  const curatedCatalog = {
    schema_version: 1,
    tag: "flpw-dev",
    api_version: "88.3",
    apps: [
      {
        id: "curated_tool",
        alias: "curated_tool",
        name: "Curated Tool",
        category: "Tools",
        sd_category: "Tools",
        file: "curated_tool.fap",
        sha256: SHA,
      },
    ],
  };

  const active = new Set();
  const overlaps = {
    page0WithCategory: false,
    page1WithPage0: false,
    catalogWithFlipperLab: false,
  };

  async function track(label, delayMs, responseFactory) {
    if (label === "page0" && active.has("category")) overlaps.page0WithCategory = true;
    if (label === "category" && active.has("page0")) overlaps.page0WithCategory = true;
    if (label === "page1" && active.has("page0")) overlaps.page1WithPage0 = true;
    if (
      label === "catalog" &&
      (active.has("category") || active.has("page0") || active.has("page1"))
    ) {
      overlaps.catalogWithFlipperLab = true;
    }
    active.add(label);
    try {
      await sleep(delayMs);
      return responseFactory();
    } finally {
      active.delete(label);
    }
  }

  await withFetch(
    (url) => {
      const parsed = new URL(url);
      if (parsed.hostname === "api.github.com") {
        return track("releases", 25, () => Response.json(releases));
      }
      if (url === `https://github.com/${REPO}/releases/download/flpw-dev/catalog.json`) {
        return track("catalog", 30, () => Response.json(curatedCatalog));
      }
      if (parsed.origin === FLIPPER_CATALOG_ORIGIN && parsed.pathname === "/api/v0/category") {
        return track("category", 20, () =>
          Response.json([{ _id: catId, name: "Sub-GHz", applications: 568 }]),
        );
      }
      if (parsed.origin === FLIPPER_CATALOG_ORIGIN && parsed.pathname === "/api/v0/0/application") {
        const offset = Number(parsed.searchParams.get("offset"));
        if (offset === 0) return track("page0", 90, () => Response.json(page0));
        if (offset === 500) return track("page1", 25, () => Response.json(page1));
        return Response.json([]);
      }
      return new Response("unexpected", { status: 500 });
    },
    async () => {
      const res = await call("/api/apps");
      assert.equal(res.status, 200);
      const body = await res.json();
      assert.equal(body.upstream_degraded, false);
      assert.equal(body.apps.length, 569);
      assert.equal(body.apps[0].alias, "curated_tool");
      assert.equal(body.apps[1].alias, "app_0000");
      assert.equal(body.apps[500].alias, "app_0499");
      assert.equal(body.apps[501].alias, "app_0500");
      assert.equal(body.apps[568].alias, "app_0567");
      assert.equal(
        overlaps.page0WithCategory,
        true,
        "page 0 should start concurrently with /api/v0/category",
      );
      assert.equal(
        overlaps.page1WithPage0,
        true,
        "page 1 should start while page 0 is still in flight",
      );
      assert.equal(
        overlaps.catalogWithFlipperLab,
        true,
        "catalog.json should overlap with Flipper Lab fetches",
      );
    },
  );
});

test("/api/apps handles missing, undercounted, and overcounted category applications totals", async () => {
  const catId = "64971d0f6617ba37a4bc79b3";
  const page0 = Array.from({ length: 500 }, (_, i) => makeUpstreamApp(i, catId));
  const page1 = Array.from({ length: 500 }, (_, i) => makeUpstreamApp(500 + i, catId));
  const page2 = Array.from({ length: 25 }, (_, i) => makeUpstreamApp(1000 + i, catId));

  // Case 1: missing applications count -> falls back sequentially after page 0
  await withFetch(
    (url) => {
      const parsed = new URL(url);
      if (parsed.hostname === "api.github.com") return Response.json(RELEASES);
      if (parsed.origin === FLIPPER_CATALOG_ORIGIN && parsed.pathname === "/api/v0/category") {
        return Response.json([{ _id: catId, name: "Sub-GHz" }]);
      }
      if (parsed.origin === FLIPPER_CATALOG_ORIGIN && parsed.pathname === "/api/v0/0/application") {
        const offset = Number(parsed.searchParams.get("offset"));
        if (offset === 0) return Response.json(page0);
        if (offset === 500) return Response.json(page2);
        return Response.json([]);
      }
      return new Response("unexpected", { status: 500 });
    },
    async (seen) => {
      const res = await call("/api/apps");
      assert.equal(res.status, 200);
      const body = await res.json();
      assert.equal(body.upstream_degraded, false);
      assert.equal(body.apps.length, 525);
      assert.equal(body.apps[0].alias, "app_0000");
      assert.equal(body.apps[500].alias, "app_1000");
      const appOffsets = seen
        .filter((u) => u.includes("/api/v0/0/application"))
        .map((u) => Number(new URL(u).searchParams.get("offset")));
      assert.deepEqual(appOffsets, [0, 500]);
    },
  );

  // Case 2: undercounted total (568 reported, 1025 actual) -> pages 0 & 1 parallel, page 2 sequential fallback
  await withFetch(
    (url) => {
      const parsed = new URL(url);
      if (parsed.hostname === "api.github.com") return Response.json(RELEASES);
      if (parsed.origin === FLIPPER_CATALOG_ORIGIN && parsed.pathname === "/api/v0/category") {
        return Response.json([{ _id: catId, name: "Sub-GHz", applications: 568 }]);
      }
      if (parsed.origin === FLIPPER_CATALOG_ORIGIN && parsed.pathname === "/api/v0/0/application") {
        const offset = Number(parsed.searchParams.get("offset"));
        if (offset === 0) return Response.json(page0);
        if (offset === 500) return Response.json(page1);
        if (offset === 1000) return Response.json(page2);
        return Response.json([]);
      }
      return new Response("unexpected", { status: 500 });
    },
    async (seen) => {
      const res = await call("/api/apps");
      assert.equal(res.status, 200);
      const body = await res.json();
      assert.equal(body.upstream_degraded, false);
      assert.equal(body.apps.length, 1025);
      assert.equal(body.apps[0].alias, "app_0000");
      assert.equal(body.apps[500].alias, "app_0500");
      assert.equal(body.apps[1000].alias, "app_1000");
      assert.equal(body.apps[1024].alias, "app_1024");
      const appOffsets = seen
        .filter((u) => u.includes("/api/v0/0/application"))
        .map((u) => Number(new URL(u).searchParams.get("offset")));
      assert.deepEqual(appOffsets, [0, 500, 1000]);
    },
  );

  // Case 3: overcounted total (1200 reported, 25 actual) -> extra empty pages handled cleanly
  await withFetch(
    (url) => {
      const parsed = new URL(url);
      if (parsed.hostname === "api.github.com") return Response.json(RELEASES);
      if (parsed.origin === FLIPPER_CATALOG_ORIGIN && parsed.pathname === "/api/v0/category") {
        return Response.json([{ _id: catId, name: "Sub-GHz", applications: 1200 }]);
      }
      if (parsed.origin === FLIPPER_CATALOG_ORIGIN && parsed.pathname === "/api/v0/0/application") {
        const offset = Number(parsed.searchParams.get("offset"));
        if (offset === 0) return Response.json(page2);
        return Response.json([]);
      }
      return new Response("unexpected", { status: 500 });
    },
    async (seen) => {
      const res = await call("/api/apps");
      assert.equal(res.status, 200);
      const body = await res.json();
      assert.equal(body.upstream_degraded, false);
      assert.equal(body.apps.length, 25);
      const appOffsets = seen
        .filter((u) => u.includes("/api/v0/0/application"))
        .map((u) => Number(new URL(u).searchParams.get("offset")));
      assert.deepEqual(appOffsets, [0, 500, 1000]);
    },
  );
});

test("/api/apps handles partial page failures, category failure with in-flight page 0, and catalog.json fallback without 502", async () => {
  const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));
  const catId = "64971d0f6617ba37a4bc79b3";
  const page0 = Array.from({ length: 500 }, (_, i) => makeUpstreamApp(i, catId));
  const releases = makeCatalogRelease();
  const curatedCatalog = {
    schema_version: 1,
    tag: "flpw-dev",
    api_version: "88.3",
    apps: [
      {
        id: "nfc_magic",
        alias: "nfc_magic",
        name: "NFC Magic",
        category: "NFC",
        file: "nfc_magic.fap",
        sha256: SHA,
      },
    ],
  };

  // Partial page failure (page 0 ok, page 1 500) -> degraded 200 with curated apps and 60s TTL
  await withCache(async (callCached, store) => {
    await withFetch(
      (url) => {
        const parsed = new URL(url);
        if (parsed.hostname === "api.github.com") return Response.json(releases);
        if (url.endsWith("/catalog.json")) return Response.json(curatedCatalog);
        if (parsed.origin === FLIPPER_CATALOG_ORIGIN && parsed.pathname === "/api/v0/category") {
          return Response.json([{ _id: catId, name: "Sub-GHz", applications: 568 }]);
        }
        if (
          parsed.origin === FLIPPER_CATALOG_ORIGIN &&
          parsed.pathname === "/api/v0/0/application"
        ) {
          const offset = Number(parsed.searchParams.get("offset"));
          if (offset === 0) return Response.json(page0);
          return new Response("upstream error", { status: 500 });
        }
        return new Response("unexpected", { status: 500 });
      },
      async () => {
        const res = await callCached("/api/apps");
        assert.equal(res.status, 200);
        const body = await res.json();
        assert.equal(body.upstream_degraded, true);
        assert.match(body.upstream_notice, /Showing Flipware-curated apps/);
        assert.equal(body.apps.length, 1);
        assert.equal(body.apps[0].id, "nfc_magic");
        assert.equal(
          store.get("https://flipware-fw.dev/api/apps").headers.get("cache-control"),
          "public, max-age=60",
        );
      },
    );
  });

  // Category fails immediately while page 0 is still running and later rejects -> settles cleanly without unhandledRejection
  let page0Settled = false;
  await withFetch(
    async (url) => {
      const parsed = new URL(url);
      if (parsed.hostname === "api.github.com") return Response.json(releases);
      if (url.endsWith("/catalog.json")) return Response.json(curatedCatalog);
      if (parsed.origin === FLIPPER_CATALOG_ORIGIN && parsed.pathname === "/api/v0/category") {
        return new Response("category down", { status: 503 });
      }
      if (parsed.origin === FLIPPER_CATALOG_ORIGIN && parsed.pathname === "/api/v0/0/application") {
        await sleep(30);
        page0Settled = true;
        throw new Error("delayed page 0 rejection");
      }
      return new Response("unexpected", { status: 500 });
    },
    async () => {
      const res = await call("/api/apps");
      assert.equal(res.status, 200);
      assert.equal(
        page0Settled,
        true,
        "in-flight page 0 must settle before fetchUpstreamCatalog rejects",
      );
      const body = await res.json();
      assert.equal(body.upstream_degraded, true);
      assert.equal(body.apps.length, 1);
    },
  );

  // GitHub catalog.json failure falls back to curatedCatalog = null without triggering HTTP 502 (even if Flipper Lab also fails)
  await withFetch(
    (url) => {
      const parsed = new URL(url);
      if (parsed.hostname === "api.github.com") return Response.json(releases);
      if (url.endsWith("/catalog.json")) return new Response("not found", { status: 500 });
      if (parsed.origin === FLIPPER_CATALOG_ORIGIN) return new Response("down", { status: 503 });
      return new Response("unexpected", { status: 500 });
    },
    async () => {
      const res = await call("/api/apps");
      assert.equal(res.status, 200);
      const body = await res.json();
      assert.equal(body.upstream_degraded, true);
      assert.equal(
        body.upstream_notice,
        "Official Flipper Lab catalog is temporarily unavailable.",
      );
      assert.deepEqual(body.apps, []);
    },
  );

  // Both GitHub releases API and Flipper Lab fail -> HTTP 502
  await withFetch(
    (url) => {
      const parsed = new URL(url);
      if (parsed.hostname === "api.github.com")
        return new Response("rate limited", { status: 503 });
      if (parsed.origin === FLIPPER_CATALOG_ORIGIN) return new Response("down", { status: 503 });
      return new Response("unexpected", { status: 500 });
    },
    async () => {
      const res = await call("/api/apps");
      assert.equal(res.status, 502);
    },
  );
});

test("/api/apps benchmark: parallel Flipper Lab and GitHub fetches complete near slowest single branch", async () => {
  const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));
  const catId = "64971d0f6617ba37a4bc79b3";
  const page0 = Array.from({ length: 500 }, (_, i) => makeUpstreamApp(i, catId));
  const page1 = Array.from({ length: 68 }, (_, i) => makeUpstreamApp(500 + i, catId));
  const releases = makeCatalogRelease();

  await withFetch(
    async (url) => {
      const parsed = new URL(url);
      if (parsed.hostname === "api.github.com") {
        await sleep(175);
        return Response.json(releases);
      }
      if (url.endsWith("/catalog.json")) {
        await sleep(175);
        return Response.json({ schema_version: 1, tag: "flpw-dev", api_version: "88.3", apps: [] });
      }
      if (parsed.origin === FLIPPER_CATALOG_ORIGIN && parsed.pathname === "/api/v0/category") {
        await sleep(129);
        return Response.json([{ _id: catId, name: "Sub-GHz", applications: 568 }]);
      }
      if (parsed.origin === FLIPPER_CATALOG_ORIGIN && parsed.pathname === "/api/v0/0/application") {
        const offset = Number(parsed.searchParams.get("offset"));
        if (offset === 0) {
          await sleep(399);
          return Response.json(page0);
        }
        if (offset === 500) {
          await sleep(160);
          return Response.json(page1);
        }
        return Response.json([]);
      }
      return new Response("unexpected", { status: 500 });
    },
    async () => {
      const start = performance.now();
      const res = await call("/api/apps");
      const elapsedMs = performance.now() - start;
      assert.equal(res.status, 200);
      const body = await res.json();
      assert.equal(body.apps.length, 568);
      // Sequential waterfall would take 129 + 399 + 160 + 175 = 863ms; parallel critical path is max(399, 129+160, 175+175) = 399ms.
      assert.ok(
        elapsedMs < 600,
        `expected parallel /api/apps to finish well under sequential 863ms, got ${Math.round(elapsedMs)}ms`,
      );
    },
  );
});

test("LIST_TTL JSON endpoints return and cache public, max-age=300", async () => {
  const uid = "64971d0f6617ba37a4bc79b3";
  const releases = makeCatalogRelease();
  const curatedCatalog = {
    schema_version: 1,
    tag: "flpw-dev",
    api_version: "88.3",
    apps: [
      {
        id: "nfc_magic",
        alias: "nfc_magic",
        name: "NFC Magic",
        category: "NFC",
        file: "nfc_magic.fap",
        sha256: SHA,
      },
    ],
  };

  await withCache(async (callCached, store) => {
    await withFetch(
      (url) => {
        const parsed = new URL(url);
        if (parsed.hostname === "api.github.com") return Response.json(releases);
        if (url === ASSET_PACKS_URL)
          return Response.json({ packs: [{ id: "pack1", name: "Pack 1", files: [] }] });
        if (url.endsWith("/catalog.json")) return Response.json(curatedCatalog);
        if (
          parsed.origin === FLIPPER_CATALOG_ORIGIN &&
          parsed.pathname === `/api/v0/application/${uid}`
        ) {
          return Response.json({
            _id: uid,
            current_version: {
              description: "Full description",
              changelog: "Initial release",
              screenshots: [],
              current_build: { metadata: { length: 1234 } },
            },
          });
        }
        return new Response("unexpected", { status: 500 });
      },
      async () => {
        const paths = [
          "/api/releases",
          "/api/releases?view=installer",
          "/api/releases?view=releases",
          "/api/releases?view=vgm",
          "/api/asset-packs",
          "/api/apps?tag=flpw-dev",
          `/api/apps/detail/${uid}`,
        ];
        for (const path of paths) {
          const res = await callCached(path);
          assert.equal(res.status, 200, path);
          assert.equal(
            res.headers.get("cache-control"),
            "public, max-age=300",
            `${path} response cache-control`,
          );
          const stored = store.get(`https://flipware-fw.dev${path}`);
          assert.ok(stored, `${path} should be stored in edge cache`);
          assert.equal(
            stored.headers.get("cache-control"),
            "public, max-age=300",
            `${path} cached cache-control`,
          );
        }
      },
    );
  });
});

test("non-200 JSON responses return public, max-age=0 and are not written to edge cache", async () => {
  await withCache(async (callCached, store) => {
    await withFetch(
      (url) => {
        if (url === ASSET_PACKS_URL) return new Response("upstream down", { status: 503 });
        if (url.startsWith("https://api.github.com/")) return Response.json(RELEASES);
        return new Response("unexpected", { status: 500 });
      },
      async () => {
        const badReq = await callCached("/api/releases?view=bogus");
        assert.equal(badReq.status, 400);
        assert.equal(badReq.headers.get("cache-control"), "public, max-age=0");
        assert.equal(store.has("https://flipware-fw.dev/api/releases?view=bogus"), false);

        const notFound = await callCached("/api/nothing");
        assert.equal(notFound.status, 404);
        assert.equal(notFound.headers.get("cache-control"), "public, max-age=0");
        assert.equal(store.has("https://flipware-fw.dev/api/nothing"), false);

        const methodNotAllowed = await callCached("/api/releases", { method: "POST" });
        assert.equal(methodNotAllowed.status, 405);
        assert.equal(methodNotAllowed.headers.get("cache-control"), "public, max-age=0");
        assert.equal(store.has("https://flipware-fw.dev/api/releases"), false);

        const badGateway = await callCached("/api/asset-packs");
        assert.equal(badGateway.status, 502);
        assert.equal(badGateway.headers.get("cache-control"), "public, max-age=0");
        assert.equal(store.has("https://flipware-fw.dev/api/asset-packs"), false);

        const missingTag = await callCached("/api/apps?tag=does-not-exist");
        assert.equal(missingTag.status, 404);
        assert.equal(missingTag.headers.get("cache-control"), "public, max-age=0");
        assert.equal(store.has("https://flipware-fw.dev/api/apps?tag=does-not-exist"), false);
      },
    );
  });
});

test("/api/releases?view=installer includes dfu metadata when flipper-z-f7-full-*.dfu is published", async () => {
  const releasesWithDfu = [
    {
      ...RELEASES[0],
      assets: [
        ...RELEASES[0].assets,
        {
          name: "flipper-z-f7-full-flpw-002.dfu",
          size: 1122334,
          browser_download_url:
            "https://github.com/calvingunther66/flipware/releases/download/flpw-002/flipper-z-f7-full-flpw-002.dfu",
        },
      ],
    },
  ];
  await withFetch(
    (url) => {
      if (url.startsWith("https://api.github.com/")) return Response.json(releasesWithDfu);
      return new Response("unexpected fetch", { status: 500 });
    },
    async () => {
      const res = await call("/api/releases?view=installer");
      assert.equal(res.status, 200);
      const body = await res.json();
      assert.deepEqual(body.releases[0].dfu, {
        name: "flipper-z-f7-full-flpw-002.dfu",
        size: 1122334,
      });
    },
  );
});

test("Object.hasOwn rejects prototype keys in selectAsset and /api/apps/download", async () => {
  const validName = "flipper-z-f7-update-flpw-003.tgz";
  const plainSums = { [validName]: SHA };
  const nullProtoSums = Object.assign(Object.create(null), { [validName]: SHA });

  for (const sums of [plainSums, nullProtoSums]) {
    for (const protoKey of ["toString", "__proto__", "constructor", "hasOwnProperty"]) {
      const picked = selectAsset(
        [
          { name: validName, updated_at: "2026-12-01T00:00:00Z" },
          { name: protoKey, updated_at: "2026-12-31T00:00:00Z" },
        ],
        /.+/,
        sums,
      );
      assert.equal(
        picked?.name,
        validName,
        `selectAsset must ignore prototype key "${protoKey}" in sums`,
      );
    }
  }

  await withFetch(
    (url) => {
      if (url === `https://github.com/${REPO}/releases/download/flpw-003/SHA256SUMS`) {
        return new Response(`${SHA}  nfc_magic.fap\n`);
      }
      return new Response("unexpected", { status: 500 });
    },
    async () => {
      for (const protoKey of ["toString", "__proto__", "constructor", "hasOwnProperty"]) {
        const res = await call(`/api/apps/download/flpw-003/${protoKey}`);
        assert.equal(res.status, 400, protoKey);
      }
      const unlistedFap = await call("/api/apps/download/flpw-003/toString.fap");
      assert.equal(unlistedFap.status, 400);
    },
  );
});

test("allowlisted redirect helper follows relative same-origin hops up to 4 fetches, rejects >4 hops, and preserves fetch signal shape", async () => {
  const startUrl = "https://up.momentum-fw.dev/builds/asset-packs/hops/download/pack.tar.gz";
  const hop1 = "https://up.momentum-fw.dev/builds/asset-packs/hops/hop1.tar.gz";
  const hop2 = "https://up.momentum-fw.dev/builds/asset-packs/hops/hop2.tar.gz";
  const hop3 = "https://up.momentum-fw.dev/builds/asset-packs/hops/hop3.tar.gz";
  const overflowUrl = "https://up.momentum-fw.dev/builds/asset-packs/overflow/download/loop.tar.gz";
  const noLocUrl = "https://up.momentum-fw.dev/builds/asset-packs/noloc/download/noloc.tar.gz";
  const catalog = {
    packs: [
      {
        id: "hops",
        name: "Hops",
        files: [
          { url: startUrl, type: "pack_targz", sha256: "1".repeat(64) },
          { url: overflowUrl, type: "pack_targz", sha256: "2".repeat(64) },
          { url: noLocUrl, type: "pack_targz", sha256: "3".repeat(64) },
        ],
      },
    ],
  };
  const payload = new Uint8Array([0x1f, 0x8b, 0x08, 0x00]);
  const packInits = [];
  const upstreamInits = [];
  const verId = "678790efd9b4ee25ba4f10a8";
  const overflowVerId = "66705c5ab4ce289ac47422b6";

  await withFetch(
    (url, init) => {
      if (url === ASSET_PACKS_URL) return Response.json(catalog);
      if (url.startsWith("https://up.momentum-fw.dev/builds/asset-packs/")) {
        packInits.push(init);
      }
      if (url === startUrl) {
        return new Response(null, { status: 302, headers: { location: "../hop1.tar.gz" } });
      }
      if (url === hop1) {
        return new Response(null, { status: 302, headers: { location: "./hop2.tar.gz" } });
      }
      if (url === hop2) {
        return new Response(null, {
          status: 302,
          headers: { location: "/builds/asset-packs/hops/hop3.tar.gz" },
        });
      }
      if (url === hop3) {
        return new Response(payload, { headers: { "content-length": String(payload.length) } });
      }
      if (url === overflowUrl) {
        return new Response(null, { status: 302, headers: { location: overflowUrl } });
      }
      if (url === noLocUrl) {
        return new Response(null, { status: 302 });
      }
      if (url.startsWith(`${FLIPPER_CATALOG_ORIGIN}/api/v0/application/version/${verId}/`)) {
        upstreamInits.push(init);
        return new Response(payload, { headers: { "content-length": String(payload.length) } });
      }
      if (
        url.startsWith(`${FLIPPER_CATALOG_ORIGIN}/api/v0/application/version/${overflowVerId}/`)
      ) {
        return new Response(null, { status: 302, headers: { location: url } });
      }
      return new Response("unexpected", { status: 500 });
    },
    async () => {
      const ok = await call(`/api/asset-packs/download?url=${encodeURIComponent(startUrl)}`);
      assert.equal(ok.status, 200);
      assert.deepEqual(new Uint8Array(await ok.arrayBuffer()), payload);
      assert.equal(packInits.length, 4);
      for (const init of packInits) {
        assert.equal("signal" in init, false, "asset pack fetch must not attach an AbortSignal");
      }

      const overflow = await call(
        `/api/asset-packs/download?url=${encodeURIComponent(overflowUrl)}`,
      );
      assert.equal(overflow.status, 502);

      const noLoc = await call(`/api/asset-packs/download?url=${encodeURIComponent(noLocUrl)}`);
      assert.equal(noLoc.status, 502);

      const upstreamOk = await call(`/api/apps/upstream/${verId}/demo.fap`);
      assert.equal(upstreamOk.status, 200);
      assert.equal(upstreamInits.length, 1);
      assert.ok(
        upstreamInits[0]?.signal instanceof AbortSignal,
        "Flipper Lab fetch must attach an AbortSignal",
      );

      const upstreamOverflow = await call(`/api/apps/upstream/${overflowVerId}/loop.fap`);
      assert.equal(upstreamOverflow.status, 502);
      assert.equal(upstreamOverflow.headers.get("access-control-allow-origin"), "*");
    },
  );
});

test("download handlers map 404/502 errors and apply CORS headers consistently (omitting CORS only on asset-packs)", async () => {
  const pack404 = "https://up.momentum-fw.dev/builds/asset-packs/missing/download/missing.tar.gz";
  const pack500 = "https://up.momentum-fw.dev/builds/asset-packs/broken/download/broken.tar.gz";
  const packOk = "https://up.momentum-fw.dev/builds/asset-packs/ok/download/ok.tar.gz";
  const catalog = {
    packs: [
      {
        id: "statuses",
        name: "Statuses",
        files: [
          { url: pack404, type: "pack_targz", sha256: "1".repeat(64) },
          { url: pack500, type: "pack_targz", sha256: "2".repeat(64) },
          { url: packOk, type: "pack_targz", sha256: "3".repeat(64) },
        ],
      },
    ],
  };
  const ver404 = "678790efd9b4ee25ba4f10a1";
  const ver500 = "678790efd9b4ee25ba4f10a2";

  await withFetch(
    (url) => {
      if (url === ASSET_PACKS_URL) return Response.json(catalog);
      if (url === pack404) return new Response("nope", { status: 404 });
      if (url === pack500) return new Response("err", { status: 500 });
      if (url === packOk) return new Response("ok", { headers: { "content-length": "2" } });
      if (url === `https://github.com/${REPO}/releases/download/flpw-003/SHA256SUMS`) {
        return new Response(`${SHA}  missing.fap\n${SHA}  broken.fap\n`);
      }
      if (
        url ===
          `https://github.com/${REPO}/releases/download/flpw-003/flipper-z-f7-update-flpw-003.tgz` ||
        url === `https://github.com/${REPO}/releases/download/flpw-003/missing.fap` ||
        url.includes(`/version/${ver404}/`)
      ) {
        return new Response("not found", { status: 404 });
      }
      if (
        url ===
          `https://github.com/${REPO}/releases/download/flpw-004/flipper-z-f7-update-flpw-004.tgz` ||
        url === `https://github.com/${REPO}/releases/download/flpw-003/broken.fap` ||
        url.includes(`/version/${ver500}/`)
      ) {
        return new Response("server error", { status: 503 });
      }
      return new Response("unexpected", { status: 500 });
    },
    async () => {
      // /api/asset-packs/download must omit CORS on 200, 404, and 502
      const pOk = await call(`/api/asset-packs/download?url=${encodeURIComponent(packOk)}`);
      assert.equal(pOk.status, 200);
      assert.equal(pOk.headers.get("access-control-allow-origin"), null);

      const p404 = await call(`/api/asset-packs/download?url=${encodeURIComponent(pack404)}`);
      assert.equal(p404.status, 404);
      assert.equal(p404.headers.get("access-control-allow-origin"), null);
      assert.deepEqual(await p404.json(), { error: "Asset pack host answered 404" });

      const p502 = await call(`/api/asset-packs/download?url=${encodeURIComponent(pack500)}`);
      assert.equal(p502.status, 502);
      assert.equal(p502.headers.get("access-control-allow-origin"), null);
      assert.deepEqual(await p502.json(), { error: "Asset pack host answered 500" });

      // /api/download, /api/apps/upstream, and /api/apps/download include CORS on 404 and 502
      const dl404 = await call("/api/download/flpw-003/flipper-z-f7-update-flpw-003.tgz");
      assert.equal(dl404.status, 404);
      assert.equal(dl404.headers.get("access-control-allow-origin"), "*");
      assert.deepEqual(await dl404.json(), {
        error: "GitHub answered 404 for flipper-z-f7-update-flpw-003.tgz",
      });

      const dl502 = await call("/api/download/flpw-004/flipper-z-f7-update-flpw-004.tgz");
      assert.equal(dl502.status, 502);
      assert.equal(dl502.headers.get("access-control-allow-origin"), "*");
      assert.deepEqual(await dl502.json(), {
        error: "GitHub answered 503 for flipper-z-f7-update-flpw-004.tgz",
      });

      const up404 = await call(`/api/apps/upstream/${ver404}/demo.fap`);
      assert.equal(up404.status, 404);
      assert.equal(up404.headers.get("access-control-allow-origin"), "*");
      assert.deepEqual(await up404.json(), {
        error: "Flipper Lab catalog answered 404 for demo.fap",
      });

      const up502 = await call(`/api/apps/upstream/${ver500}/demo.fap`);
      assert.equal(up502.status, 502);
      assert.equal(up502.headers.get("access-control-allow-origin"), "*");
      assert.deepEqual(await up502.json(), {
        error: "Flipper Lab catalog answered 503 for demo.fap",
      });

      const app404 = await call("/api/apps/download/flpw-003/missing.fap");
      assert.equal(app404.status, 404);
      assert.equal(app404.headers.get("access-control-allow-origin"), "*");
      assert.deepEqual(await app404.json(), { error: "GitHub answered 404 for missing.fap" });

      const app502 = await call("/api/apps/download/flpw-003/broken.fap");
      assert.equal(app502.status, 502);
      assert.equal(app502.headers.get("access-control-allow-origin"), "*");
      assert.deepEqual(await app502.json(), { error: "GitHub answered 503 for broken.fap" });
    },
  );
});
