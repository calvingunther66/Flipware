// Flipware website Worker.
//
// Everything is served from ./public as static files, except /api/* and the
// firmware update directory feeds:
//   GET /firmware/directory.json   qFlipper / Flipper Lab update channel feed
//   GET /directory.json            alias for /firmware/directory.json
//   GET /api/releases[?view=full|installer|releases|vgm]
//                                  trimmed list of GitHub releases (full view
//                                  includes all assets; installer view includes
//                                  only what /update/ needs, plus hasSums;
//                                  releases view excludes flpw-dev and keeps
//                                  only downloadable firmware/hostauth assets;
//                                  vgm view returns at most one release with
//                                  the latest .uf2 asset)
//   GET /api/releases/<tag>/notes  single release { tag, url, notes } derived
//                                  from cached fullReleases()
//   GET /api/download/<tag>/<file> the update package (.tgz/.zip/.dfu), SDK
//                                  archive (.zip), or SHA256SUMS of a release,
//                                  fetched from GitHub
//   GET /api/asset-packs           cached Momentum asset-packs catalog
//   GET /api/asset-packs/download  allowlisted .tar.gz pack archive proxy
//   GET /api/apps[?tag=<tag>]      cached signed Flipware .fap catalog.json
//   GET /api/apps/download/<tag>/<file>
//                                  signed .fap binary from a Flipware release
//
// The proxy exists because github.com release downloads send no CORS
// headers, so the web installer can't fetch them from the browser directly.
// It only ever fetches this repository's own release assets or allowlisted
// asset pack archives from the cached catalog.

export const REPO = "calvingunther66/flipware";
export const ASSET_PACKS_URL = "https://up.momentum-fw.dev/asset-packs/directory.json";
export const ASSET_PACKS_ORIGIN = new URL(ASSET_PACKS_URL).origin;
export const FLIPPER_CATALOG_ORIGIN = "https://catalog.flipperzero.one";
export const FLIPPER_CATALOG_TARGET = "f7";
export const FLIPPER_CATALOG_API = "88.3";
export const FLIPPER_CATEGORIES = [
  "Sub-GHz",
  "RFID",
  "NFC",
  "Infrared",
  "GPIO",
  "iButton",
  "USB",
  "Games",
  "Media",
  "Tools",
  "Bluetooth",
];
const GITHUB_API = "https://api.github.com";
const UA = "flipware-site (+https://flipware-fw.dev)";

const PACKAGE_RE = /^flipper-z-f7-update-[A-Za-z0-9._-]+\.tgz$/;
const UPDATE_ZIP_RE = /^flipper-z-f7-update-[A-Za-z0-9._-]+\.zip$/;
const FULL_DFU_RE = /^flipper-z-f7-full-[A-Za-z0-9._-]+\.dfu$/;
const SDK_RE = /^flipper-z-f7-sdk-[A-Za-z0-9._-]+\.zip$/;
const CORE2_FIRMWARE_RE = /^flipper-z-any-core2_firmware-[A-Za-z0-9._-]+\.tgz$/;
const SCRIPTS_RE = /^flipper-z-any-scripts-[A-Za-z0-9._-]+\.tgz$/;
const RESOURCES_RE = /^flipper-z-f7-resources-[A-Za-z0-9._-]+\.tgz$/;
const FAP_RE = /^[A-Za-z0-9._-]+\.fap$/;
const TAG_RE = /^[A-Za-z0-9._-]{1,64}$/;
const OBJECT_ID_RE = /^[0-9a-fA-F]{24}$/;
const ALIAS_RE = /^[A-Za-z0-9._-]{1,128}$/;
const FLIPPER_CATEGORY_SET = new Set(FLIPPER_CATEGORIES);
const UPSTREAM_PAGE_LIMIT = 500;
const UPSTREAM_MAX_PAGES = 5;
const UPSTREAM_TIMEOUT_MS = 8000;
const DEGRADED_TTL = 60;
const LIST_TTL = 300; // seconds
const FILE_TTL = 3600;
const CORS_HEADERS = { "access-control-allow-origin": "*" };
const PREFLIGHT_HEADERS = {
  ...CORS_HEADERS,
  "access-control-allow-methods": "GET, HEAD, OPTIONS",
  "access-control-allow-headers": "Content-Type, Range",
  "access-control-max-age": "86400",
};
const DEV_SUMS_TTL = 60;
const SHA256_DIGEST_RE = /^sha256:([0-9a-fA-F]{64})$/;
const SHA256_HEX_RE = /^[0-9a-fA-F]{64}$/;
const MAX_SUMS_CONCURRENCY = 6;
const MAX_UNCACHED_SUMS_FETCHES = 20;

const inFlight = new Map();

function isValidSha256(value) {
  return typeof value === "string" && SHA256_HEX_RE.test(value);
}

function parseAssetDigest(digest) {
  if (typeof digest !== "string") return null;
  const m = SHA256_DIGEST_RE.exec(digest);
  return m ? m[1].toLowerCase() : null;
}

function matchedDirectoryAssets(release) {
  const assets = Array.isArray(release?.assets) ? release.assets : [];
  const matched = [];
  for (const { re } of DIRECTORY_FILE_TYPES) {
    const asset = selectAsset(assets, re);
    if (asset) matched.push(asset);
  }
  return matched;
}

const DIRECTORY_FILE_TYPES = [
  { re: PACKAGE_RE, type: "update_tgz", target: "f7" },
  { re: UPDATE_ZIP_RE, type: "update_zip", target: "f7" },
  { re: FULL_DFU_RE, type: "full_dfu", target: "f7" },
  { re: SDK_RE, type: "sdk_zip", target: "f7" },
  { re: CORE2_FIRMWARE_RE, type: "core2_firmware_tgz", target: "any" },
  { re: SCRIPTS_RE, type: "scripts_tgz", target: "any" },
  { re: RESOURCES_RE, type: "resources_tgz", target: "f7" },
];

function downloadContentType(file) {
  if (
    PACKAGE_RE.test(file) ||
    CORE2_FIRMWARE_RE.test(file) ||
    SCRIPTS_RE.test(file) ||
    RESOURCES_RE.test(file)
  ) {
    return "application/gzip";
  }
  if (UPDATE_ZIP_RE.test(file) || SDK_RE.test(file)) return "application/zip";
  if (FULL_DFU_RE.test(file)) return "application/octet-stream";
  if (file === "SHA256SUMS") return "text/plain; charset=utf-8";
  return null;
}

function assetTimestamp(asset) {
  const raw = asset?.updated_at || asset?.created_at || "";
  const ts = raw ? Date.parse(raw) : NaN;
  return Number.isFinite(ts) ? ts : -Infinity;
}

/** Deterministically pick a matching asset: prefer one listed in sums, else newest by timestamp. */
export function selectAsset(assets, re, sums = null) {
  if (!Array.isArray(assets)) return null;
  const matches = assets.filter((a) => a && typeof a.name === "string" && re.test(a.name));
  if (!matches.length) return null;
  const checksummed = sums
    ? matches.filter((a) => Object.prototype.hasOwnProperty.call(sums, a.name) && Boolean(sums[a.name]))
    : [];
  const candidates = checksummed.length ? checksummed : matches;
  let best = candidates[0];
  let bestTs = assetTimestamp(best);
  for (let i = 1; i < candidates.length; i++) {
    const ts = assetTimestamp(candidates[i]);
    if (ts > bestTs) {
      best = candidates[i];
      bestTs = ts;
    }
  }
  return best;
}

function isDirectoryPath(pathname) {
  return pathname === "/firmware/directory.json" || pathname === "/directory.json";
}

function isCorsPath(pathname) {
  return (
    isDirectoryPath(pathname) ||
    pathname.startsWith("/api/download/") ||
    pathname === "/api/apps" ||
    pathname.startsWith("/api/apps/download/") ||
    pathname.startsWith("/api/apps/upstream/") ||
    pathname.startsWith("/api/apps/detail/")
  );
}

function pickNewestVersion(current, candidate) {
  if (!current) return candidate;
  return candidate.timestamp > current.timestamp ? candidate : current;
}

/** Build a Momentum / Official Firmware compatible directory.json object. */
export function buildDirectory(releases, origin, sumsByTag = {}) {
  let latestStable = null;
  let latestRc = null;
  let latestDev = null;

  for (const r of releases || []) {
    const assets = Array.isArray(r.assets) ? r.assets : [];
    const sums = sumsByTag[r.tag] || {};
    const files = [];

    for (const { re, type, target } of DIRECTORY_FILE_TYPES) {
      const asset = selectAsset(assets, re, sums);
      if (!asset) continue;
      const assetSha = isValidSha256(asset.sha256) ? asset.sha256.toLowerCase() : "";
      files.push({
        url: `${origin}/api/download/${encodeURIComponent(r.tag)}/${encodeURIComponent(asset.name)}`,
        target,
        type,
        sha256: sums[asset.name] || assetSha || "",
      });
    }

    if (!files.length) continue;

    const parsedDate = r.date ? Math.floor(Date.parse(r.date) / 1000) : 0;
    const entry = {
      version: r.tag,
      changelog: r.notes || "",
      timestamp: Number.isFinite(parsedDate) ? parsedDate : 0,
      files,
    };

    const channel = r.channel || classifyChannel(r);
    if (channel === "release" && !r.prerelease) {
      latestStable = pickNewestVersion(latestStable, entry);
    } else if (channel === "rc" || (channel === "release" && r.prerelease)) {
      latestRc = pickNewestVersion(latestRc, entry);
    } else {
      latestDev = pickNewestVersion(latestDev, entry);
    }
  }

  const channels = [
    {
      id: "release",
      title: "Release",
      description: "Stable Flipware releases",
      versions: latestStable ? [latestStable] : [],
    },
    {
      id: "release-candidate",
      title: "Release-Candidate",
      description: "Pre-release candidates for the next Flipware release",
      versions: latestRc ? [latestRc] : [],
    },
    {
      id: "development",
      title: "Development",
      description: "Rolling development builds from dev",
      versions: latestDev ? [latestDev] : [],
    },
  ].filter((ch) => ch.versions.length > 0);

  return { channels };
}

function json(data, status = 200, extra = {}) {
  return new Response(JSON.stringify(data), {
    status,
    headers: {
      "content-type": "application/json; charset=utf-8",
      "cache-control": `public, max-age=${status === 200 ? LIST_TTL : 0}`,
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

/** Classify a release into "dev", "rc", or "release". */
export function classifyChannel(r) {
  const tag = r?.tag_name ?? r?.tag ?? "";
  if (tag === "flpw-dev") return "dev";
  if (r?.prerelease || /-rc\d+$/.test(tag)) return "rc";
  return "release";
}

/** Keep what the site needs from one GitHub release. */
export function trimRelease(r) {
  const assets = r.assets || [];
  const pkg = selectAsset(assets, PACKAGE_RE);
  return {
    tag: r.tag_name,
    name: r.name || r.tag_name,
    prerelease: !!r.prerelease,
    channel: classifyChannel(r),
    date: r.published_at || r.created_at,
    url: r.html_url,
    notes: (r.body || "").slice(0, 20000),
    package: pkg ? { name: pkg.name, size: pkg.size } : null,
    assets: assets.map((a) => {
      const sha256 = parseAssetDigest(a.digest);
      return {
        name: a.name,
        size: a.size,
        url: a.browser_download_url,
        ...(sha256 ? { sha256 } : {}),
        ...(a.updated_at ? { updated_at: a.updated_at } : {}),
        ...(a.created_at ? { created_at: a.created_at } : {}),
      };
    }),
  };
}

const RELEASE_VIEWS = new Set(["full", "installer", "releases", "vgm"]);
const RELEASES_PAGE_ASSET_RES = [
  /\.tgz$/,
  /\.zip$/,
  /\.uf2$/i,
  /\.dfu$/,
  /^SHA256SUMS$/,
  /^flipware-auth-macos(?:-[A-Za-z0-9._-]+)?\.tar\.gz$/,
  /^flipware-auth-windows(?:-[A-Za-z0-9._-]+)?\.zip$/,
  /^flipware-auth-linux(?:-[A-Za-z0-9._-]+)?\.tar\.gz$/,
];

function isReleasesPageAsset(name) {
  return typeof name === "string" && RELEASES_PAGE_ASSET_RES.some((re) => re.test(name));
}

/** Keep only what the /update/ web installer reads from a trimmed release. */
export function toInstallerRelease(r) {
  return {
    tag: r.tag,
    name: r.name,
    prerelease: r.prerelease,
    channel: r.channel || classifyChannel(r),
    date: r.date,
    package: r.package,
    hasSums: Array.isArray(r.assets) ? r.assets.some((a) => a.name === "SHA256SUMS") : !!r.hasSums,
  };
}

/** Keep only tagged releases and downloadable firmware/hostauth assets for /releases/. */
export function toReleasesPageRelease(r) {
  const channel = r?.channel || classifyChannel(r);
  if (channel === "dev") return null;
  const assets = Array.isArray(r?.assets)
    ? r.assets
        .filter((a) => a && isReleasesPageAsset(a.name))
        .map((a) => ({ name: a.name, size: a.size, url: a.url }))
    : [];
  return {
    tag: r.tag,
    name: r.name,
    prerelease: r.prerelease,
    channel,
    date: r.date,
    url: r.url,
    notes: r.notes,
    package: r.package,
    assets,
  };
}

/** Keep only the first .uf2 asset link from a trimmed release for /vgm/, or null if absent. */
export function toVgmRelease(r) {
  const uf2 = (r?.assets || []).find(
    (a) => a && typeof a.name === "string" && /\.uf2$/i.test(a.name) && typeof a.url === "string" && a.url.length > 0,
  );
  if (!uf2) return null;
  return {
    tag: r.tag,
    name: r.name,
    assets: [{ name: uf2.name, url: uf2.url }],
  };
}

function toVgmReleases(list) {
  for (const r of list || []) {
    const vgm = toVgmRelease(r);
    if (vgm) return [vgm];
  }
  return [];
}

function canonicalCacheUrl(requestOrUrl) {
  const u = new URL(typeof requestOrUrl === "string" ? requestOrUrl : requestOrUrl.url);
  const clean = new URL(u.pathname, u.origin);
  if (u.pathname === "/api/releases") {
    const view = u.searchParams.get("view");
    if (view && view !== "full" && RELEASE_VIEWS.has(view)) {
      clean.searchParams.set("view", view);
    }
  } else if (u.pathname === "/api/apps" && u.searchParams.has("tag")) {
    clean.searchParams.set("tag", u.searchParams.get("tag"));
  } else if (u.pathname === "/api/asset-packs/download" && u.searchParams.has("url")) {
    clean.searchParams.set("url", u.searchParams.get("url"));
  }
  return clean.href;
}

async function cached(request, ctx, ttl, make) {
  const cache = typeof caches !== "undefined" ? caches.default : null;
  const cacheUrl = canonicalCacheUrl(request);
  const key = new Request(cacheUrl, { method: "GET" });
  if (cache) {
    const hit = await cache.match(key);
    if (hit) return hit;
  }
  let entry = inFlight.get(cacheUrl);
  if (!entry) {
    entry = { promise: null, waiters: 0 };
    entry.promise = (async () => {
      try {
        const res = await make();
        if (cache && res.status === 200 && !/\bno-store\b/i.test(res.headers.get("cache-control") || "")) {
          const copy = new Response(res.clone().body, res);
          const cc = res.headers.get("cache-control") || "";
          const maxAgeMatch = /\bmax-age=(\d+)\b/i.exec(cc);
          const effectiveTtl = maxAgeMatch ? Math.min(ttl, Number(maxAgeMatch[1])) : ttl;
          copy.headers.set("cache-control", `public, max-age=${effectiveTtl}`);
          ctx?.waitUntil?.(cache.put(key, copy));
        }
        return res;
      } finally {
        if (inFlight.get(cacheUrl) === entry) inFlight.delete(cacheUrl);
      }
    })();
    inFlight.set(cacheUrl, entry);
  }
  entry.waiters++;
  try {
    const res = await entry.promise;
    entry.waiters--;
    return entry.waiters > 0 ? res.clone() : res;
  } catch (err) {
    entry.waiters--;
    throw err;
  }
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

async function fullReleases(origin, env, ctx) {
  return cached(`${origin}/api/releases`, ctx, LIST_TTL, async () => {
    let list;
    try {
      list = await ghJson(`/repos/${REPO}/releases?per_page=30`, env);
    } catch (e) {
      return json({ error: `Couldn't reach GitHub: ${e.message}` }, 502);
    }
    const out = list.filter((r) => !r.draft).map(trimRelease);
    return json({ repo: REPO, releases: out });
  });
}

async function releases(request, env, ctx) {
  const url = new URL(request.url);
  const views = url.searchParams.getAll("view");
  if (views.length > 1) {
    return json({ error: "Unsupported view parameter. Use 'full', 'installer', 'releases', or 'vgm'." }, 400);
  }
  const view = views.length === 0 ? "full" : views[0];
  if (!RELEASE_VIEWS.has(view)) {
    return json({ error: "Unsupported view parameter. Use 'full', 'installer', 'releases', or 'vgm'." }, 400);
  }
  if (view === "full") return fullReleases(url.origin, env, ctx);
  return cached(`${url.origin}/api/releases?view=${view}`, ctx, LIST_TTL, async () => {
    const full = await fullReleases(url.origin, env, ctx);
    if (full.status !== 200) return full;
    const data = await full.json();
    if (view === "installer") {
      return json({ repo: data.repo, releases: data.releases.map(toInstallerRelease) });
    }
    if (view === "releases") {
      return json({ repo: data.repo, releases: data.releases.map(toReleasesPageRelease).filter(Boolean) });
    }
    return json({ repo: data.repo, releases: toVgmReleases(data.releases) });
  });
}

async function releaseNotes(request, env, ctx, tag) {
  if (!TAG_RE.test(tag) || tag === "." || tag === "..") {
    return json({ error: "Invalid release tag." }, 400);
  }
  const url = new URL(request.url);
  return cached(`${url.origin}/api/releases/${encodeURIComponent(tag)}/notes`, ctx, LIST_TTL, async () => {
    const full = await fullReleases(url.origin, env, ctx);
    if (full.status !== 200) return full;
    const data = await full.json();
    const rel = (data.releases || []).find((r) => r.tag === tag);
    if (!rel) return json({ error: `Release '${tag}' not found.` }, 404);
    return json({ tag: rel.tag, url: rel.url || "", notes: rel.notes ?? "" });
  });
}

async function download(request, env, ctx, tag, file) {
  const contentType = downloadContentType(file);
  if (!TAG_RE.test(tag) || !contentType) {
    return json(
      { error: "Only update packages (.tgz, .zip), repair archives (.tgz), full .dfu images, SDK archives (.zip), and SHA256SUMS of flipware releases can be downloaded here." },
      400,
      CORS_HEADERS,
    );
  }
  const ttl = tag === "flpw-dev" && file === "SHA256SUMS" ? DEV_SUMS_TTL : FILE_TTL;
  return cached(request, ctx, ttl, async () => {
    const url = `https://github.com/${REPO}/releases/download/${encodeURIComponent(tag)}/${encodeURIComponent(file)}`;
    const res = await fetch(url, { headers: { "user-agent": UA }, redirect: "follow" });
    if (!res.ok) {
      return json({ error: `GitHub answered ${res.status} for ${file}` }, res.status === 404 ? 404 : 502, CORS_HEADERS);
    }
    const headers = new Headers({
      "content-type": contentType,
      "cache-control": `public, max-age=${ttl}`,
      "content-disposition": `attachment; filename="${file}"`,
      ...CORS_HEADERS,
    });
    const len = res.headers.get("content-length");
    if (len) headers.set("content-length", len);
    return new Response(res.body, { status: 200, headers });
  });
}

async function firmwareDirectory(request, env, ctx) {
  const url = new URL(request.url);
  return cached(`${url.origin}/firmware/directory.json`, ctx, LIST_TTL, async () => {
    const full = await fullReleases(url.origin, env, ctx);
    if (full.status !== 200) {
      const err = await full.json().catch(() => ({ error: "Couldn't load releases." }));
      return json(err, full.status, CORS_HEADERS);
    }
    const { releases: list } = await full.json();
    const sumsByTag = {};
    const needsSums = list.filter((r) => {
      if (!Array.isArray(r.assets)) return false;
      if (!r.assets.some((a) => a && a.name === "SHA256SUMS")) return false;
      const matched = matchedDirectoryAssets(r);
      return matched.length > 0 && matched.some((a) => !isValidSha256(a.sha256));
    });
    const cache = typeof caches !== "undefined" ? caches.default : null;
    let nextIndex = 0;
    let uncachedFetches = 0;
    let incomplete = false;
    const workerCount = Math.min(MAX_SUMS_CONCURRENCY, needsSums.length);
    await Promise.all(
      Array.from({ length: workerCount }, async () => {
        while (nextIndex < needsSums.length) {
          const r = needsSums[nextIndex++];
          const sumsReq = new Request(
            `${url.origin}/api/download/${encodeURIComponent(r.tag)}/SHA256SUMS`,
            { method: "GET" },
          );
          try {
            let sumsRes = null;
            if (cache && TAG_RE.test(r.tag)) {
              const key = new Request(canonicalCacheUrl(sumsReq), { method: "GET" });
              sumsRes = (await cache.match(key)) || null;
            }
            if (!sumsRes) {
              if (uncachedFetches >= MAX_UNCACHED_SUMS_FETCHES) {
                incomplete = true;
                continue;
              }
              uncachedFetches++;
              sumsRes = await download(sumsReq, env, ctx, r.tag, "SHA256SUMS");
            }
            if (sumsRes.status === 200) {
              sumsByTag[r.tag] = parseSums(await sumsRes.text());
            } else {
              incomplete = true;
            }
          } catch {
            // Leave checksums empty for this release and avoid caching an incomplete directory.
            incomplete = true;
          }
        }
      }),
    );
    const directory = buildDirectory(list, url.origin, sumsByTag);
    return json(directory, 200, {
      "cache-control": incomplete ? "no-store" : `public, max-age=${LIST_TTL}`,
      ...CORS_HEADERS,
    });
  });
}

/** Validate that a candidate value is an absolute http: or https: URL. */
export function safeHttpUrl(value) {
  if (typeof value !== "string") return null;
  try {
    const url = new URL(value);
    return url.protocol === "https:" || url.protocol === "http:" ? url.href : null;
  } catch {
    return null;
  }
}

function sanitizeAssetPack(pack) {
  if (!pack || typeof pack !== "object") return pack;
  const out = { ...pack };
  if ("source_url" in out) {
    out.source_url = safeHttpUrl(out.source_url);
  }
  if (Array.isArray(out.preview_urls)) {
    out.preview_urls = out.preview_urls.map(safeHttpUrl).filter(Boolean);
  }
  if (Array.isArray(out.files)) {
    out.files = out.files.map((file) =>
      file && typeof file === "object" ? { ...file, url: safeHttpUrl(file.url) } : file,
    );
  }
  return out;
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
    return json({ ...data, packs: data.packs.map(sanitizeAssetPack) });
  });
}

function isAllowedPackOrigin(url) {
  try {
    return new URL(url).origin === ASSET_PACKS_ORIGIN;
  } catch {
    return false;
  }
}

async function fetchPackArchive(target) {
  let url = target;
  for (let hops = 0; hops <= 3; hops++) {
    if (!isAllowedPackOrigin(url)) return null;
    const res = await fetch(url, { headers: { "user-agent": UA }, redirect: "manual" });
    if (res.status >= 300 && res.status < 400) {
      const loc = res.headers.get("location");
      if (!loc) return res;
      url = new URL(loc, url).href;
      continue;
    }
    return res;
  }
  return null;
}

async function downloadAssetPack(request, ctx) {
  const target = new URL(request.url).searchParams.get("url");
  if (!target) {
    return json({ error: "Missing url query parameter." }, 400);
  }
  if (!isAllowedPackOrigin(target)) {
    return json({ error: `Only asset packs hosted on ${ASSET_PACKS_ORIGIN} can be downloaded here.` }, 400);
  }
  return cached(request, ctx, FILE_TTL, async () => {
    const catalogRes = await assetPacksCatalog(request, ctx);
    if (catalogRes.status !== 200) {
      return catalogRes;
    }
    const catalog = await catalogRes.json();
    const allowed = new Set();
    for (const pack of catalog.packs || []) {
      for (const file of pack.files || []) {
        if (file && file.type === "pack_targz" && typeof file.url === "string" && isAllowedPackOrigin(file.url)) {
          allowed.add(file.url);
        }
      }
    }
    if (!allowed.has(target)) {
      return json({ error: "Only allowlisted .tar.gz asset packs from the catalog can be downloaded here." }, 400);
    }
    let res;
    try {
      res = await fetchPackArchive(target);
    } catch (e) {
      return json({ error: `Couldn't reach asset pack host: ${e.message}` }, 502);
    }
    if (!res) {
      return json({ error: `Asset pack download redirected outside ${ASSET_PACKS_ORIGIN}` }, 502);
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

function isAllowedFlipperCatalogOrigin(url) {
  try {
    return new URL(url).origin === FLIPPER_CATALOG_ORIGIN;
  } catch {
    return false;
  }
}

function safeCatalogAssetUrl(value) {
  const safe = safeHttpUrl(value);
  return safe && isAllowedFlipperCatalogOrigin(safe) ? safe : null;
}

async function fetchFlipperCatalog(target, { accept } = {}) {
  let url = target;
  const controller = new AbortController();
  const timer = setTimeout(() => controller.abort(new Error("Flipper Lab catalog request timed out")), UPSTREAM_TIMEOUT_MS);
  timer?.unref?.();
  try {
    for (let hops = 0; hops <= 3; hops++) {
      if (!isAllowedFlipperCatalogOrigin(url)) return null;
      const headers = { "user-agent": UA };
      if (accept) headers.accept = accept;
      const res = await fetch(url, { headers, redirect: "manual", signal: controller.signal });
      if (res.status >= 300 && res.status < 400) {
        const loc = res.headers.get("location");
        if (!loc) return res;
        url = new URL(loc, url).href;
        continue;
      }
      return res;
    }
    return null;
  } finally {
    clearTimeout(timer);
  }
}

async function fetchUpstreamCategories(qs) {
  const catRes = await fetchFlipperCatalog(`${FLIPPER_CATALOG_ORIGIN}/api/v0/category?${qs}`, {
    accept: "application/json",
  });
  if (!catRes || !catRes.ok) {
    throw new Error(`Flipper Lab category API answered ${catRes ? catRes.status : "invalid redirect"}`);
  }
  const rawCategories = await catRes.json();
  if (!Array.isArray(rawCategories)) {
    throw new Error("Flipper Lab category API returned unexpected format");
  }
  return rawCategories;
}

async function fetchUpstreamAppsPage(qs, page) {
  const offset = page * UPSTREAM_PAGE_LIMIT;
  const appRes = await fetchFlipperCatalog(
    `${FLIPPER_CATALOG_ORIGIN}/api/v0/0/application?limit=${UPSTREAM_PAGE_LIMIT}&offset=${offset}&${qs}`,
    { accept: "application/json" },
  );
  if (!appRes || !appRes.ok) {
    throw new Error(`Flipper Lab application API answered ${appRes ? appRes.status : "invalid redirect"}`);
  }
  const batch = await appRes.json();
  if (!Array.isArray(batch)) {
    throw new Error("Flipper Lab application API returned unexpected format");
  }
  return batch;
}

async function fetchUpstreamCatalog() {
  const qs = `target=${encodeURIComponent(FLIPPER_CATALOG_TARGET)}&api=${encodeURIComponent(FLIPPER_CATALOG_API)}`;
  const categoriesPromise = fetchUpstreamCategories(qs);
  const page0Promise = fetchUpstreamAppsPage(qs, 0);
  page0Promise.catch(() => {});
  const pagePromises = [page0Promise];

  let rawCategories;
  try {
    rawCategories = await categoriesPromise;
  } catch (err) {
    await Promise.allSettled(pagePromises);
    throw err;
  }

  const categoryById = new Map();
  let expectedAppCount = 0;
  for (const cat of rawCategories) {
    if (!cat || typeof cat !== "object") continue;
    if (typeof cat._id === "string" && typeof cat.name === "string" && FLIPPER_CATEGORY_SET.has(cat.name)) {
      categoryById.set(cat._id, cat.name);
    }
    if (typeof cat.applications === "number" && Number.isFinite(cat.applications) && cat.applications > 0) {
      expectedAppCount += cat.applications;
    }
  }

  const expectedPages = Math.min(
    UPSTREAM_MAX_PAGES,
    Math.max(1, Math.ceil(expectedAppCount / UPSTREAM_PAGE_LIMIT)),
  );
  for (let page = 1; page < expectedPages; page++) {
    const pagePromise = fetchUpstreamAppsPage(qs, page);
    pagePromise.catch(() => {});
    pagePromises.push(pagePromise);
  }

  const pageResults = await Promise.allSettled(pagePromises);
  const rawApps = [];
  let lastBatch = [];
  for (const result of pageResults) {
    if (result.status === "rejected") {
      throw result.reason;
    }
    lastBatch = result.value;
    rawApps.push(...lastBatch);
  }

  for (let page = pagePromises.length; lastBatch.length === UPSTREAM_PAGE_LIMIT && page < UPSTREAM_MAX_PAGES; page++) {
    lastBatch = await fetchUpstreamAppsPage(qs, page);
    rawApps.push(...lastBatch);
  }

  const apps = [];
  for (const item of rawApps) {
    if (!item || typeof item !== "object") continue;
    const cv = item.current_version;
    if (!cv || typeof cv !== "object" || cv.status !== "READY") continue;
    const alias = typeof item.alias === "string" ? item.alias.trim() : "";
    if (!ALIAS_RE.test(alias)) continue;
    const file = `${alias}.fap`;
    if (!FAP_RE.test(file)) continue;
    const category = categoryById.get(item.category_id);
    if (!category) continue;
    const versionId = typeof cv._id === "string" ? cv._id : "";
    if (!OBJECT_ID_RE.test(versionId)) continue;
    const fapHash = cv.current_build?.fap_hash;
    if (!isValidSha256(fapHash)) continue;

    const uid = typeof item._id === "string" && OBJECT_ID_RE.test(item._id) ? item._id : null;

    apps.push({
      id: alias,
      alias,
      uid,
      name: typeof cv.name === "string" && cv.name.trim() ? cv.name.trim() : alias,
      category,
      version: typeof cv.version === "string" ? cv.version : "",
      api_version: typeof cv.current_build?.sdk?.api === "string" ? cv.current_build.sdk.api : FLIPPER_CATALOG_API,
      description: typeof cv.short_description === "string" ? cv.short_description : "",
      author: typeof item.author === "string" ? item.author : "",
      downloads: Number(item.downloads) || 0,
      updated_at: Number(item.updated_at) || 0,
      file,
      size: Number(cv.current_build?.metadata?.length) || 0,
      sha256: fapHash.toLowerCase(),
      icon_uri: safeCatalogAssetUrl(cv.icon_uri),
      source: "flipper-lab",
      curated: false,
      download_path: `/api/apps/upstream/${encodeURIComponent(versionId)}/${encodeURIComponent(file)}`,
    });
  }

  return apps;
}

export function mergeCatalogApps(curatedApps, upstreamApps) {
  const upstreamByAlias = new Map();
  for (const app of upstreamApps || []) {
    const key = String(app.alias || app.id || "").toLowerCase();
    if (key && !upstreamByAlias.has(key)) upstreamByAlias.set(key, app);
  }

  const merged = [];
  const seenAliases = new Set();

  for (const raw of curatedApps || []) {
    if (!raw || typeof raw !== "object") continue;
    const alias = String(raw.alias || raw.id || "").trim();
    const key = alias.toLowerCase();
    const match = key ? upstreamByAlias.get(key) : null;
    if (key) seenAliases.add(key);

    const { screenshots: rawScreenshots, ...rest } = raw;
    const screenshots = Array.isArray(rawScreenshots)
      ? rawScreenshots.map(safeCatalogAssetUrl).filter(Boolean)
      : [];

    merged.push({
      ...rest,
      alias: alias || raw.id,
      source: "flipware",
      curated: true,
      icon_uri: safeCatalogAssetUrl(raw.icon_uri) || match?.icon_uri || null,
      ...(screenshots.length ? { screenshots } : {}),
      author: raw.author || match?.author || "Flipware",
      downloads: Number(raw.downloads) || match?.downloads || 0,
      updated_at: Number(raw.updated_at) || match?.updated_at || 0,
      uid: raw.uid || match?.uid || null,
    });
  }

  for (const app of upstreamApps || []) {
    const key = String(app.alias || app.id || "").toLowerCase();
    if (key && seenAliases.has(key)) continue;
    if (key) seenAliases.add(key);
    merged.push(app);
  }

  return merged;
}

function buildCategoryCounts(apps) {
  const counts = new Map(FLIPPER_CATEGORIES.map((name) => [name, 0]));
  for (const app of apps || []) {
    if (counts.has(app.category)) {
      counts.set(app.category, counts.get(app.category) + 1);
    }
  }
  return FLIPPER_CATEGORIES.map((name) => ({ name, count: counts.get(name) || 0 }));
}

async function fetchReleaseCatalog(rel) {
  const catalogUrl = `https://github.com/${REPO}/releases/download/${encodeURIComponent(rel.tag)}/catalog.json`;
  const res = await fetch(catalogUrl, { headers: { "user-agent": UA, accept: "application/json" }, redirect: "follow" });
  if (!res.ok) {
    const err = new Error(`GitHub answered ${res.status} for catalog.json`);
    err.status = res.status === 404 ? 404 : 502;
    throw err;
  }
  let catalog;
  try {
    catalog = await res.json();
  } catch {
    const err = new Error("Release catalog.json contained invalid JSON.");
    err.status = 502;
    throw err;
  }
  if (!catalog || !Array.isArray(catalog.apps)) {
    const err = new Error("Release catalog.json had an unexpected format.");
    err.status = 502;
    throw err;
  }
  return catalog;
}

async function fetchLatestReleaseCatalog(origin, env, ctx) {
  let full;
  try {
    full = await fullReleases(origin, env, ctx);
  } catch (err) {
    return {
      releaseList: [],
      rel: null,
      curatedCatalog: null,
      githubError: err?.message || "Couldn't load releases.",
    };
  }

  if (full.status !== 200) {
    const errBody = await full.json().catch(() => ({}));
    return {
      releaseList: [],
      rel: null,
      curatedCatalog: null,
      githubError: errBody.error || "Couldn't load releases.",
    };
  }

  const data = await full.json();
  const releaseList = Array.isArray(data.releases) ? data.releases : [];
  const rel = releaseList.find((r) => Array.isArray(r.assets) && r.assets.some((a) => a.name === "catalog.json")) || null;
  let curatedCatalog = null;
  if (rel) {
    try {
      curatedCatalog = await fetchReleaseCatalog(rel);
    } catch {
      curatedCatalog = null;
    }
  }
  return { releaseList, rel, curatedCatalog, githubError: null };
}

async function appsCatalog(request, env, ctx) {
  const url = new URL(request.url);
  const requestedTag = url.searchParams.get("tag");
  if (requestedTag !== null && !TAG_RE.test(requestedTag)) {
    return json({ error: "Invalid release tag." }, 400, CORS_HEADERS);
  }
  return cached(request, ctx, LIST_TTL, async () => {
    if (requestedTag !== null) {
      const full = await fullReleases(url.origin, env, ctx);
      if (full.status !== 200) {
        const err = await full.json().catch(() => ({ error: "Couldn't load releases." }));
        return json(err, full.status, CORS_HEADERS);
      }
      const { releases: list } = await full.json();
      const rel = list.find((r) => r.tag === requestedTag);
      if (!rel) return json({ error: `Release '${requestedTag}' not found.` }, 404, CORS_HEADERS);
      if (!rel.assets?.some((a) => a.name === "catalog.json")) {
        return json({ error: `Release '${requestedTag}' does not include catalog.json.` }, 404, CORS_HEADERS);
      }
      let catalog;
      try {
        catalog = await fetchReleaseCatalog(rel);
      } catch (e) {
        return json({ error: e.message }, e.status || 502, CORS_HEADERS);
      }
      const sdk = selectAsset(rel.assets, SDK_RE);
      const apps = mergeCatalogApps(catalog.apps, []);
      return json(
        {
          ...catalog,
          tag: catalog.tag || rel.tag,
          sdk_asset: catalog.sdk_asset || (sdk ? sdk.name : null),
          sdk_url: safeHttpUrl(sdk?.url) || safeHttpUrl(catalog.sdk_url),
          categories: buildCategoryCounts(apps),
          apps,
        },
        200,
        CORS_HEADERS,
      );
    }

    const [githubResult, upstreamResult] = await Promise.allSettled([
      fetchLatestReleaseCatalog(url.origin, env, ctx),
      fetchUpstreamCatalog(),
    ]);

    const { releaseList, rel, curatedCatalog, githubError } =
      githubResult.status === "fulfilled"
        ? githubResult.value
        : {
            releaseList: [],
            rel: null,
            curatedCatalog: null,
            githubError: githubResult.reason?.message || "Couldn't load releases.",
          };

    const latest = rel || releaseList[0] || null;
    const sdk = selectAsset(latest?.assets, SDK_RE);

    let upstreamApps = [];
    let upstreamDegraded = false;
    let upstreamNotice = null;
    if (upstreamResult.status === "fulfilled") {
      upstreamApps = upstreamResult.value;
    } else {
      upstreamDegraded = true;
      upstreamNotice = curatedCatalog?.apps?.length
        ? "Official Flipper Lab catalog is temporarily unavailable. Showing Flipware-curated apps."
        : "Official Flipper Lab catalog is temporarily unavailable.";
    }

    if (githubError && upstreamDegraded) {
      return json({ error: githubError }, 502, CORS_HEADERS);
    }

    const apps = mergeCatalogApps(curatedCatalog?.apps || [], upstreamApps);
    const cacheHeaders = {
      ...CORS_HEADERS,
      "cache-control": `public, max-age=${upstreamDegraded ? DEGRADED_TTL : LIST_TTL}`,
    };

    return json(
      {
        schema_version: curatedCatalog?.schema_version || 1,
        tag: curatedCatalog?.tag || (latest ? latest.tag : null),
        api_version: curatedCatalog?.api_version || FLIPPER_CATALOG_API,
        sdk_asset: curatedCatalog?.sdk_asset || (sdk ? sdk.name : null),
        sdk_url: safeHttpUrl(sdk?.url) || safeHttpUrl(curatedCatalog?.sdk_url),
        categories: buildCategoryCounts(apps),
        upstream_degraded: upstreamDegraded,
        ...(upstreamNotice ? { upstream_notice: upstreamNotice } : {}),
        apps,
      },
      200,
      cacheHeaders,
    );
  });
}

async function downloadUpstreamApp(request, env, ctx, versionId, file) {
  if (!OBJECT_ID_RE.test(versionId) || !FAP_RE.test(file)) {
    return json({ error: "Invalid upstream app version or .fap filename." }, 400, CORS_HEADERS);
  }
  return cached(request, ctx, FILE_TTL, async () => {
    const qs = `target=${encodeURIComponent(FLIPPER_CATALOG_TARGET)}&api=${encodeURIComponent(FLIPPER_CATALOG_API)}`;
    const targetUrl = `${FLIPPER_CATALOG_ORIGIN}/api/v0/application/version/${encodeURIComponent(versionId)}/build/compatible?${qs}`;
    let res;
    try {
      res = await fetchFlipperCatalog(targetUrl);
    } catch (e) {
      return json({ error: `Couldn't reach Flipper Lab catalog: ${e.message}` }, 502, CORS_HEADERS);
    }
    if (!res) {
      return json({ error: `Upstream app download redirected outside ${FLIPPER_CATALOG_ORIGIN}` }, 502, CORS_HEADERS);
    }
    if (!res.ok) {
      return json(
        { error: `Flipper Lab catalog answered ${res.status} for ${file}` },
        res.status === 404 ? 404 : 502,
        CORS_HEADERS,
      );
    }
    const headers = new Headers({
      "content-type": "application/octet-stream",
      "cache-control": `public, max-age=${FILE_TTL}`,
      "content-disposition": `attachment; filename="${file}"`,
      ...CORS_HEADERS,
    });
    const len = res.headers.get("content-length");
    if (len) headers.set("content-length", len);
    return new Response(res.body, { status: 200, headers });
  });
}

async function appDetail(request, env, ctx, uid) {
  if (!OBJECT_ID_RE.test(uid)) {
    return json({ error: "Invalid application id." }, 400, CORS_HEADERS);
  }
  return cached(request, ctx, LIST_TTL, async () => {
    const qs = `target=${encodeURIComponent(FLIPPER_CATALOG_TARGET)}&api=${encodeURIComponent(FLIPPER_CATALOG_API)}`;
    const targetUrl = `${FLIPPER_CATALOG_ORIGIN}/api/v0/application/${encodeURIComponent(uid)}?${qs}`;
    let res;
    try {
      res = await fetchFlipperCatalog(targetUrl, { accept: "application/json" });
    } catch (e) {
      return json({ error: `Couldn't reach Flipper Lab catalog: ${e.message}` }, 502, CORS_HEADERS);
    }
    if (!res) {
      return json({ error: `Upstream app detail redirected outside ${FLIPPER_CATALOG_ORIGIN}` }, 502, CORS_HEADERS);
    }
    if (!res.ok) {
      return json({ error: `Flipper Lab catalog answered ${res.status}` }, res.status === 404 ? 404 : 502, CORS_HEADERS);
    }
    let data;
    try {
      data = await res.json();
    } catch {
      return json({ error: "Flipper Lab catalog returned invalid JSON." }, 502, CORS_HEADERS);
    }
    const cv = data?.current_version || {};
    const screenshots = Array.isArray(cv.screenshots)
      ? cv.screenshots.map(safeCatalogAssetUrl).filter(Boolean)
      : [];
    return json(
      {
        uid,
        description: typeof cv.description === "string" ? cv.description : "",
        changelog: typeof cv.changelog === "string" ? cv.changelog : "",
        source_url: safeHttpUrl(cv.links?.source_code?.uri) || safeHttpUrl(cv.links?.manifest_uri) || null,
        size: Number(cv.current_build?.metadata?.length) || 0,
        screenshots,
      },
      200,
      CORS_HEADERS,
    );
  });
}

async function downloadApp(request, env, ctx, tag, file) {
  if (!TAG_RE.test(tag) || !FAP_RE.test(file)) {
    return json({ error: "Only signed .fap assets of Flipware releases can be downloaded here." }, 400, CORS_HEADERS);
  }
  return cached(request, ctx, FILE_TTL, async () => {
    const url = new URL(request.url);
    const sumsReq = new Request(`${url.origin}/api/download/${encodeURIComponent(tag)}/SHA256SUMS`, { method: "GET" });
    const sumsRes = await download(sumsReq, env, ctx, tag, "SHA256SUMS");
    if (sumsRes.status !== 200) {
      return json(
        { error: `Release '${tag}' has no signed SHA256SUMS file.` },
        sumsRes.status === 404 ? 404 : 502,
        CORS_HEADERS,
      );
    }
    const sums = parseSums(await sumsRes.text());
    if (!Object.prototype.hasOwnProperty.call(sums, file)) {
      return json(
        { error: "Only signed .fap assets listed in SHA256SUMS for this Flipware release can be downloaded here." },
        400,
        CORS_HEADERS,
      );
    }
    const assetUrl = `https://github.com/${REPO}/releases/download/${encodeURIComponent(tag)}/${encodeURIComponent(file)}`;
    const res = await fetch(assetUrl, { headers: { "user-agent": UA }, redirect: "follow" });
    if (!res.ok) {
      return json({ error: `GitHub answered ${res.status} for ${file}` }, res.status === 404 ? 404 : 502, CORS_HEADERS);
    }
    const headers = new Headers({
      "content-type": "application/octet-stream",
      "cache-control": `public, max-age=${FILE_TTL}`,
      "content-disposition": `attachment; filename="${file}"`,
      ...CORS_HEADERS,
    });
    const len = res.headers.get("content-length");
    if (len) headers.set("content-length", len);
    return new Response(res.body, { status: 200, headers });
  });
}

export async function handleApi(request, env, ctx) {
  const url = new URL(request.url);
  if (request.method === "OPTIONS" && isCorsPath(url.pathname)) {
    return new Response(null, { status: 204, headers: PREFLIGHT_HEADERS });
  }
  if (request.method !== "GET" && request.method !== "HEAD") {
    const allow = isCorsPath(url.pathname) ? "GET, HEAD, OPTIONS" : "GET, HEAD";
    return json({ error: "Method not allowed" }, 405, { allow, ...(isCorsPath(url.pathname) ? CORS_HEADERS : {}) });
  }
  if (isDirectoryPath(url.pathname)) return firmwareDirectory(request, env, ctx);
  if (url.pathname === "/api/releases") return releases(request, env, ctx);
  const notesMatch = /^\/api\/releases\/([^/]+)\/notes$/.exec(url.pathname);
  if (notesMatch) {
    let tag;
    try {
      tag = decodeURIComponent(notesMatch[1]);
    } catch {
      return json({ error: "Invalid release tag." }, 400);
    }
    return releaseNotes(request, env, ctx, tag);
  }
  if (url.pathname === "/api/apps") return appsCatalog(request, env, ctx);
  const appDl = /^\/api\/apps\/download\/([^/]+)\/([^/]+)$/.exec(url.pathname);
  if (appDl) return downloadApp(request, env, ctx, decodeURIComponent(appDl[1]), decodeURIComponent(appDl[2]));
  const upstreamDl = /^\/api\/apps\/upstream\/([^/]+)\/([^/]+)$/.exec(url.pathname);
  if (upstreamDl) {
    return downloadUpstreamApp(request, env, ctx, decodeURIComponent(upstreamDl[1]), decodeURIComponent(upstreamDl[2]));
  }
  const detailMatch = /^\/api\/apps\/detail\/([^/]+)$/.exec(url.pathname);
  if (detailMatch) return appDetail(request, env, ctx, decodeURIComponent(detailMatch[1]));
  if (url.pathname === "/api/asset-packs") return assetPacksCatalog(request, ctx);
  if (url.pathname === "/api/asset-packs/download") return downloadAssetPack(request, ctx);
  const m = /^\/api\/download\/([^/]+)\/([^/]+)$/.exec(url.pathname);
  if (m) return download(request, env, ctx, decodeURIComponent(m[1]), decodeURIComponent(m[2]));
  return json({ error: "Not found" }, 404);
}

export default {
  async fetch(request, env, ctx) {
    const url = new URL(request.url);
    if (url.pathname.startsWith("/api/") || isDirectoryPath(url.pathname)) return handleApi(request, env, ctx);
    return env.ASSETS.fetch(request);
  },
};
