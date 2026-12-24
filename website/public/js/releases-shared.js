// Shared Flipware release-shaping helpers and constants.
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Pure ES module with no browser-only or Cloudflare Worker-only globals so
// browsers, Node unit tests, and Wrangler can all load it directly.

export const REPO = "calvingunther66/flipware";
export const PACKAGE_RE = /^flipper-z-f7-update-[A-Za-z0-9._-]+\.tgz$/;
export const FULL_DFU_RE = /^flipper-z-f7-full-[A-Za-z0-9._-]+\.dfu$/;
export const SHA256_DIGEST_RE = /^sha256:([0-9a-fA-F]{64})$/;

/** Parse a GitHub release asset digest ("sha256:<64 hex>") into lowercase hex. */
export function parseAssetDigest(digest) {
  if (typeof digest !== "string") return null;
  const m = SHA256_DIGEST_RE.exec(digest);
  return m ? m[1].toLowerCase() : null;
}

export function assetTimestamp(asset) {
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
    ? matches.filter((a) => Object.hasOwn(sums, a.name) && Boolean(sums[a.name]))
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
  const dfu = selectAsset(assets, FULL_DFU_RE);
  return {
    tag: r.tag_name,
    name: r.name || r.tag_name,
    prerelease: !!r.prerelease,
    channel: classifyChannel(r),
    date: r.published_at || r.created_at,
    url: r.html_url,
    notes: (r.body || "").slice(0, 20000),
    package: pkg ? { name: pkg.name, size: pkg.size } : null,
    dfu: dfu ? { name: dfu.name, size: dfu.size } : null,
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

/** Keep only what the /update/ web installer reads from a trimmed release. */
export function toInstallerRelease(r) {
  const dfu =
    r.dfu !== undefined
      ? r.dfu
      : Array.isArray(r.assets)
        ? (() => {
            const match = selectAsset(r.assets, FULL_DFU_RE);
            return match ? { name: match.name, size: match.size } : null;
          })()
        : null;
  return {
    tag: r.tag,
    name: r.name,
    prerelease: r.prerelease,
    channel: r.channel || classifyChannel(r),
    date: r.date,
    package: r.package,
    ...(dfu ? { dfu } : {}),
    hasSums: Array.isArray(r.assets) ? r.assets.some((a) => a.name === "SHA256SUMS") : !!r.hasSums,
  };
}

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

/** Keep only tagged releases and downloadable firmware/hostauth assets for /releases/. */
export function toReleasesPageRelease(r, { includeNotes = true } = {}) {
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
    ...(includeNotes ? { notes: r.notes } : {}),
    package: r.package,
    assets,
  };
}

/** Shape a list of trimmed releases for /releases/, keeping inline notes only for the newest entries. */
export function toReleasesPageReleases(list, { eagerNotesCount = 2 } = {}) {
  const out = [];
  for (const r of list || []) {
    const rel = toReleasesPageRelease(r, { includeNotes: out.length < eagerNotesCount });
    if (rel) out.push(rel);
  }
  return out;
}

/** Keep only the first .uf2 asset link from a trimmed release for /vgm/, or null if absent. */
export function toVgmRelease(r) {
  const uf2 = (r?.assets || []).find(
    (a) =>
      a &&
      typeof a.name === "string" &&
      /\.uf2$/i.test(a.name) &&
      typeof a.url === "string" &&
      a.url.length > 0,
  );
  if (!uf2) return null;
  return {
    tag: r.tag,
    name: r.name,
    assets: [{ name: uf2.name, url: uf2.url }],
  };
}

export function toVgmReleases(list) {
  for (const r of list || []) {
    const vgm = toVgmRelease(r);
    if (vgm) return [vgm];
  }
  return [];
}
