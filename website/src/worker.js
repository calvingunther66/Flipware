// Flipware website Worker.
//
// Everything is served from ./public as static files, except /api/*:
//   GET /api/releases              trimmed list of GitHub releases, with the
//                                  update package and its SHA-256 for each
//   GET /api/download/<tag>/<file> the update package (or SHA256SUMS) of a
//                                  release, fetched from GitHub
//   GET /api/asset-packs           cached Momentum asset-packs catalog
//   GET /api/asset-packs/download  allowlisted .tar.gz pack archive proxy
//
// The proxy exists because github.com release downloads send no CORS
// headers, so the web installer can't fetch them from the browser directly.
// It only ever fetches this repository's own release assets or allowlisted
// asset pack archives from the cached catalog.

export const REPO = "calvingunther66/flipware";
export const ASSET_PACKS_URL = "https://up.momentum-fw.dev/asset-packs/directory.json";
const GITHUB_API = "https://api.github.com";
const UA = "flipware-site (+https://flipware-fw.dev)";

const PACKAGE_RE = /^flipper-z-f7-update-[A-Za-z0-9._-]+\.tgz$/;
const TAG_RE = /^[A-Za-z0-9._-]{1,64}$/;
const LIST_TTL = 300; // seconds
const FILE_TTL = 3600;

function json(data, status = 200, extra = {}) {
  return new Response(JSON.stringify(data), {
    status,
    headers: {
      "content-type": "application/json; charset=utf-8",
      "cache-control": `public, max-age=${status === 200 ? 60 : 0}`,
      ...extra,
    },
  });
}

/** Parse a SHA256SUMS file ("<hex>  <name>" per line) into a map. */
export function parseSums(text) {
  const out = {};
  for (const line of text.split(/\r?\n/)) {
    const m = /^([0-9a-fA-F]{64})\s+\*?(.+?)\s*$/.exec(line);
    if (m) out[m[2]] = m[1].toLowerCase();
  }
  return out;
}

/** Keep what the site needs from one GitHub release. */
export function trimRelease(r) {
  const assets = r.assets || [];
  const pkg = assets.find((a) => PACKAGE_RE.test(a.name));
  const sums = assets.find((a) => a.name === "SHA256SUMS");
  return {
    tag: r.tag_name,
    name: r.name || r.tag_name,
    prerelease: !!r.prerelease,
    date: r.published_at || r.created_at,
    url: r.html_url,
    notes: (r.body || "").slice(0, 20000),
    package: pkg ? { name: pkg.name, size: pkg.size } : null,
    sums: sums ? sums.browser_download_url : null,
    assets: assets.map((a) => ({ name: a.name, size: a.size, url: a.browser_download_url })),
  };
}

async function cached(request, ctx, ttl, make) {
  const cache = typeof caches !== "undefined" ? caches.default : null;
  const key = new Request(request.url, { method: "GET" });
  if (cache) {
    const hit = await cache.match(key);
    if (hit) return hit;
  }
  const res = await make();
  if (cache && res.status === 200) {
    const copy = new Response(res.clone().body, res);
    copy.headers.set("cache-control", `public, max-age=${ttl}`);
    ctx?.waitUntil?.(cache.put(key, copy));
  }
  return res;
}

async function ghJson(path, env) {
  const headers = { "user-agent": UA, accept: "application/vnd.github+json" };
  if (env?.GITHUB_TOKEN) headers.authorization = `Bearer ${env.GITHUB_TOKEN}`;
  const res = await fetch(`${GITHUB_API}${path}`, { headers });
  if (!res.ok) {
    const limited = res.headers.get("x-ratelimit-remaining") === "0";
    throw new Error(`GitHub answered ${res.status}${limited ? " (rate limit used up; set GITHUB_TOKEN)" : ""}`);
  }
  return res.json();
}

async function releases(request, env, ctx) {
  return cached(request, ctx, LIST_TTL, async () => {
    let list;
    try {
      list = await ghJson(`/repos/${REPO}/releases?per_page=30`, env);
    } catch (e) {
      return json({ error: `Couldn't reach GitHub: ${e.message}` }, 502);
    }
    const out = list.filter((r) => !r.draft).map(trimRelease);
    // Fill in the SHA-256 of each update package from its SHA256SUMS.
    await Promise.all(
      out.map(async (r) => {
        if (!r.package || !r.sums) return;
        try {
          const res = await fetch(r.sums, { headers: { "user-agent": UA }, redirect: "follow" });
          if (res.ok) r.package.sha256 = parseSums(await res.text())[r.package.name] || null;
        } catch {
          /* leave it out; the installer says it couldn't check */
        }
      }),
    );
    for (const r of out) delete r.sums;
    return json({ repo: REPO, releases: out });
  });
}

async function download(request, env, ctx, tag, file) {
  if (!TAG_RE.test(tag) || !(PACKAGE_RE.test(file) || file === "SHA256SUMS")) {
    return json({ error: "Only update packages and SHA256SUMS of flipware releases can be downloaded here." }, 400);
  }
  return cached(request, ctx, FILE_TTL, async () => {
    const url = `https://github.com/${REPO}/releases/download/${encodeURIComponent(tag)}/${encodeURIComponent(file)}`;
    const res = await fetch(url, { headers: { "user-agent": UA }, redirect: "follow" });
    if (!res.ok) return json({ error: `GitHub answered ${res.status} for ${file}` }, res.status === 404 ? 404 : 502);
    const headers = new Headers({
      "content-type": file.endsWith(".tgz") ? "application/gzip" : "text/plain; charset=utf-8",
      "cache-control": `public, max-age=${FILE_TTL}`,
      "content-disposition": `attachment; filename="${file}"`,
    });
    const len = res.headers.get("content-length");
    if (len) headers.set("content-length", len);
    return new Response(res.body, { status: 200, headers });
  });
}

async function assetPacksCatalog(request, ctx) {
  const catalogReq = new Request(new URL("/api/asset-packs", request.url), { method: "GET" });
  return cached(catalogReq, ctx, LIST_TTL, async () => {
    let res;
    try {
      res = await fetch(ASSET_PACKS_URL, { headers: { "user-agent": UA, accept: "application/json" } });
    } catch (e) {
      return json({ error: `Couldn't reach asset packs catalog: ${e.message}` }, 502);
    }
    if (!res.ok) return json({ error: `Asset packs catalog answered ${res.status}` }, 502);
    let data;
    try {
      data = await res.json();
    } catch (e) {
      return json({ error: "Asset packs catalog returned invalid JSON" }, 502);
    }
    if (!data || !Array.isArray(data.packs)) {
      return json({ error: "Asset packs catalog had an unexpected format" }, 502);
    }
    return json(data);
  });
}

async function downloadAssetPack(request, ctx) {
  const target = new URL(request.url).searchParams.get("url");
  if (!target) {
    return json({ error: "Missing url query parameter." }, 400);
  }
  const catalogRes = await assetPacksCatalog(request, ctx);
  if (catalogRes.status !== 200) {
    return catalogRes;
  }
  const catalog = await catalogRes.json();
  const allowed = new Set();
  for (const pack of catalog.packs || []) {
    for (const file of pack.files || []) {
      if (file && file.type === "pack_targz" && typeof file.url === "string") {
        allowed.add(file.url);
      }
    }
  }
  if (!allowed.has(target)) {
    return json({ error: "Only allowlisted .tar.gz asset packs from the catalog can be downloaded here." }, 400);
  }
  return cached(request, ctx, FILE_TTL, async () => {
    let res;
    try {
      res = await fetch(target, { headers: { "user-agent": UA }, redirect: "follow" });
    } catch (e) {
      return json({ error: `Couldn't reach asset pack host: ${e.message}` }, 502);
    }
    if (!res.ok) return json({ error: `Asset pack host answered ${res.status}` }, res.status === 404 ? 404 : 502);
    const rawName = new URL(target).pathname.split("/").pop() || "pack.tar.gz";
    const safeName = rawName.replace(/[^A-Za-z0-9._-]/g, "_");
    const headers = new Headers({
      "content-type": "application/gzip",
      "cache-control": `public, max-age=${FILE_TTL}`,
      "content-disposition": `attachment; filename="${safeName}"`,
    });
    const len = res.headers.get("content-length");
    if (len) headers.set("content-length", len);
    return new Response(res.body, { status: 200, headers });
  });
}

export async function handleApi(request, env, ctx) {
  const url = new URL(request.url);
  if (request.method !== "GET" && request.method !== "HEAD") {
    return json({ error: "Method not allowed" }, 405, { allow: "GET, HEAD" });
  }
  if (url.pathname === "/api/releases") return releases(request, env, ctx);
  if (url.pathname === "/api/asset-packs") return assetPacksCatalog(request, ctx);
  if (url.pathname === "/api/asset-packs/download") return downloadAssetPack(request, ctx);
  const m = /^\/api\/download\/([^/]+)\/([^/]+)$/.exec(url.pathname);
  if (m) return download(request, env, ctx, decodeURIComponent(m[1]), decodeURIComponent(m[2]));
  return json({ error: "Not found" }, 404);
}

export default {
  async fetch(request, env, ctx) {
    const url = new URL(request.url);
    if (url.pathname.startsWith("/api/")) return handleApi(request, env, ctx);
    return env.ASSETS.fetch(request);
  },
};
