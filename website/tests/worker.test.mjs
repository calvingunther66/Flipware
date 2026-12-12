// Tests for the site Worker (src/worker.js) with GitHub mocked out.
import test from "node:test";
import assert from "node:assert/strict";
import worker, { parseSums, trimRelease, REPO } from "../src/worker.js";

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
      { name: "flipper-z-f7-update-flpw-002.tgz", size: 13000000, browser_download_url: `https://github.com/${REPO}/releases/download/flpw-002/flipper-z-f7-update-flpw-002.tgz` },
      { name: "SHA256SUMS", size: 200, browser_download_url: `https://github.com/${REPO}/releases/download/flpw-002/SHA256SUMS` },
    ],
  },
  { tag_name: "secret", draft: true, assets: [] },
  { tag_name: "v1.0.0", name: "First", prerelease: true, draft: false, published_at: "2026-11-01T00:00:00Z", html_url: "x", body: "", assets: [] },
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
const call = (path, init) => worker.fetch(new Request(`https://flipware-fw.dev${path}`, init), env, { waitUntil() {} });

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
  const s = parseSums(`${SHA}  flipper-z-f7-update-flpw-002.tgz\n${"b".repeat(64)} *other.bin\njunk\n`);
  assert.equal(s["flipper-z-f7-update-flpw-002.tgz"], SHA);
  assert.equal(s["other.bin"], "b".repeat(64));
});

test("trimRelease finds the update package", () => {
  const r = trimRelease(RELEASES[0]);
  assert.equal(r.package.name, "flipper-z-f7-update-flpw-002.tgz");
  assert.equal(r.tag, "flpw-002");
});

test("/api/releases lists releases with the package checksum, drafts left out", async () => {
  await withFetch(
    (url) => {
      if (url.startsWith("https://api.github.com/")) return Response.json(RELEASES);
      if (url.endsWith("/SHA256SUMS")) return new Response(`${SHA}  flipper-z-f7-update-flpw-002.tgz\n`);
      return new Response("nope", { status: 404 });
    },
    async () => {
      const res = await call("/api/releases");
      assert.equal(res.status, 200);
      const body = await res.json();
      assert.deepEqual(body.releases.map((r) => r.tag), ["flpw-002", "v1.0.0"]);
      assert.equal(body.releases[0].package.sha256, SHA);
      assert.equal(body.releases[1].package, null);
    },
  );
});

test("/api/download proxies only this repo's update packages", async () => {
  await withFetch(
    (url) => new Response(new Uint8Array([1, 2, 3]), { headers: { "content-length": "3" } }),
    async (seen) => {
      const ok = await call("/api/download/flpw-002/flipper-z-f7-update-flpw-002.tgz");
      assert.equal(ok.status, 200);
      assert.deepEqual(new Uint8Array(await ok.arrayBuffer()), new Uint8Array([1, 2, 3]));
      assert.equal(seen[0], `https://github.com/${REPO}/releases/download/flpw-002/flipper-z-f7-update-flpw-002.tgz`);

      for (const bad of [
        "/api/download/flpw-002/evil.sh",
        "/api/download/..%2F..%2Fx/flipper-z-f7-update-a.tgz",
        "/api/download/flpw-002/flipper-z-f7-update-a.tgz%2F..%2F..",
      ]) {
        const res = await call(bad);
        assert.equal(res.status, 400, bad);
      }
      assert.equal(seen.length, 1);
    },
  );
});

test("other paths go to the static files", async () => {
  const res = await call("/update/");
  assert.equal(await res.text(), "static");
  assert.equal((await call("/api/nothing")).status, 404);
});

test("/api/releases?view=installer returns only installer fields and keeps releases with package: null", async () => {
  await withFetch(
    (url) => {
      if (url.startsWith("https://api.github.com/")) return Response.json(RELEASES);
      if (url.endsWith("/SHA256SUMS")) return new Response(`${SHA}  flipper-z-f7-update-flpw-002.tgz\n`);
      return new Response("nope", { status: 404 });
    },
    async () => {
      const res = await call("/api/releases?view=installer");
      assert.equal(res.status, 200);
      const body = await res.json();
      assert.equal(body.repo, REPO);
      assert.deepEqual(body.releases, [
        {
          tag: "flpw-002",
          name: "flpw-002",
          prerelease: false,
          date: "2026-12-07T00:00:00Z",
          package: { name: "flipper-z-f7-update-flpw-002.tgz", size: 13000000, sha256: SHA },
        },
        {
          tag: "v1.0.0",
          name: "First",
          prerelease: true,
          date: "2026-11-01T00:00:00Z",
          package: null,
        },
      ]);
      for (const r of body.releases) {
        assert.deepEqual(Object.keys(r).sort(), ["date", "name", "package", "prerelease", "tag"]);
      }

      const head = await call("/api/releases?view=installer", { method: "HEAD" });
      assert.equal(head.status, 200);
    },
  );
});

test("/api/releases?view=full matches default /api/releases schema", async () => {
  await withFetch(
    (url) => {
      if (url.startsWith("https://api.github.com/")) return Response.json(RELEASES);
      if (url.endsWith("/SHA256SUMS")) return new Response(`${SHA}  flipper-z-f7-update-flpw-002.tgz\n`);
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
      for (const path of ["/api/releases?view=unknown", "/api/releases?view=", "/api/releases?view=installer&view=full"]) {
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
        if (url.endsWith("/SHA256SUMS")) return new Response(`${SHA}  flipper-z-f7-update-flpw-002.tgz\n`);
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
        { name: "flipper-z-f7-full-flpw-002.dfu", size: 900000, browser_download_url: `https://github.com/${REPO}/releases/download/flpw-002/flipper-z-f7-full-flpw-002.dfu` },
        { name: "flipper-z-f7-update-flpw-002.zip", size: 13500000, browser_download_url: `https://github.com/${REPO}/releases/download/flpw-002/flipper-z-f7-update-flpw-002.zip` },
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
        { name: "flipper-z-f7-update-flpw-001.tgz", size: 12900000, browser_download_url: `https://github.com/${REPO}/releases/download/flpw-001/flipper-z-f7-update-flpw-001.tgz` },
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
      const slimBytes = Buffer.byteLength(await (await call("/api/releases?view=installer")).text(), "utf8");
      assert.ok(slimBytes < 500, `expected slim payload < 500 B, got ${slimBytes} B`);
      const reduction = 1 - slimBytes / fullBytes;
      assert.ok(reduction >= 0.95, `expected >=95% reduction, got ${(reduction * 100).toFixed(2)}%`);
    },
  );
});
