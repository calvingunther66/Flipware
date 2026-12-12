// Tests for the site Worker (src/worker.js) with GitHub mocked out.
import test from "node:test";
import assert from "node:assert/strict";
import worker, { parseSums, trimRelease, REPO, ASSET_PACKS_URL } from "../src/worker.js";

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
const call = (path) => worker.fetch(new Request(`https://flipware-fw.dev${path}`), env, { waitUntil() {} });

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
      assert.equal(body.packs.length, 1);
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
      if (url === tarUrl) return new Response(payload, { headers: { "content-length": String(payload.length) } });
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
      assert.equal((await call(`/api/asset-packs/download?url=${encodeURIComponent("https://evil.example/payload.tar.gz")}`)).status, 400);
      // Non-targz URL (zip is not allowlisted for the tar.gz proxy)
      assert.equal((await call(`/api/asset-packs/download?url=${encodeURIComponent(zipUrl)}`)).status, 400);

      assert.ok(!seen.includes("https://evil.example/payload.tar.gz"));
      assert.ok(!seen.includes(zipUrl));
    },
  );
});
