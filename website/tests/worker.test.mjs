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
      assert.deepEqual(body.releases.map((r) => r.tag), ["flpw-002", "v1.0.0"]);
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
        { name: pkg, size: 13000000, browser_download_url: `https://github.com/${REPO}/releases/download/${tag}/${pkg}` },
        { name: "SHA256SUMS", size: 200, browser_download_url: `https://github.com/${REPO}/releases/download/${tag}/SHA256SUMS` },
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

test("/api/download proxies only this repo's update packages and SHA256SUMS with 24h cache TTL", async () => {
  await withFetch(
    (url) => {
      if (url.endsWith("/SHA256SUMS")) return new Response(`${SHA}  flipper-z-f7-update-flpw-002.tgz\n`);
      return new Response(new Uint8Array([1, 2, 3]), { headers: { "content-length": "3" } });
    },
    async (seen) => {
      const ok = await call("/api/download/flpw-002/flipper-z-f7-update-flpw-002.tgz");
      assert.equal(ok.status, 200);
      assert.equal(ok.headers.get("cache-control"), "public, max-age=86400");
      assert.deepEqual(new Uint8Array(await ok.arrayBuffer()), new Uint8Array([1, 2, 3]));
      assert.equal(seen[0], `https://github.com/${REPO}/releases/download/flpw-002/flipper-z-f7-update-flpw-002.tgz`);

      const sums = await call("/api/download/flpw-002/SHA256SUMS");
      assert.equal(sums.status, 200);
      assert.equal(sums.headers.get("cache-control"), "public, max-age=86400");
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

test("other paths go to the static files", async () => {
  const res = await call("/update/");
  assert.equal(await res.text(), "static");
  assert.equal((await call("/api/nothing")).status, 404);
});
