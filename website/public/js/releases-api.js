// Loads the list of Flipware releases for the /update/ and /releases/ pages.
// SPDX-License-Identifier: GPL-3.0-or-later
//
// First choice is the site's own /api/releases, which the Worker caches. If
// that fails (GitHub can refuse the Worker's shared Cloudflare address once
// its unauthenticated rate limit is used up), the page asks GitHub's API
// directly: it sends CORS headers, and the limit then counts against the
// visitor's own address. A package's SHA-256 is fetched on demand during
// install from the release's SHA256SUMS through /api/download because
// github.com downloads have no CORS headers.

import {
  REPO,
  selectAsset,
  parseSums,
  classifyChannel,
  trimRelease,
  toInstallerRelease,
} from "./releases-shared.js";

export { REPO, selectAsset, parseSums, classifyChannel, trimRelease, toInstallerRelease };
export const SITE_ORIGIN = "https://flipware-fw.dev";
export const DIRECTORY_URL = `${SITE_ORIGIN}/firmware/directory.json`;

/** Map a release to the directory.json / Flipper Lab channel name. */
export function directoryChannel(release) {
  const channel = release?.channel || classifyChannel(release);
  if (channel === "dev") return "development";
  if (channel === "rc" || release?.prerelease) return "release-candidate";
  return "release";
}

/** Build the Worker CORS-enabled download URL for a release asset. */
export function buildDownloadUrl(tag, fileName, origin = SITE_ORIGIN) {
  const base = origin && /^https?:\/\//i.test(origin) ? origin.replace(/\/$/, "") : SITE_ORIGIN;
  return `${base}/api/download/${encodeURIComponent(tag)}/${encodeURIComponent(fileName)}`;
}

/** Build the Flipper Lab / Mobile App universal link for a release's .tgz package. */
export function buildMobileInstallUrl(release, origin = SITE_ORIGIN) {
  if (!release?.tag || !release?.package?.name) return "";
  const downloadUrl = buildDownloadUrl(release.tag, release.package.name, origin);
  const channel = directoryChannel(release);
  return `https://lab.flipper.net/?url=${encodeURIComponent(downloadUrl)}&channel=${encodeURIComponent(channel)}&version=${encodeURIComponent(release.tag)}`;
}

const SITE_VIEWS = new Set(["installer", "releases", "vgm"]);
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

/** Release shape used by /releases/ (matches /api/releases?view=releases). */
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

/** Slim release shape used by /vgm/ (matches /api/releases?view=vgm), or null if no .uf2 asset exists. */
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

function toVgmReleases(list) {
  for (const r of list || []) {
    const vgm = toVgmRelease(r);
    if (vgm) return [vgm];
  }
  return [];
}
/** Whether the release is known to include a SHA256SUMS asset (or null if unknown). */
export function releaseHasSums(release) {
  if (typeof release?.hasSums === "boolean") return release.hasSums;
  if (Array.isArray(release?.assets)) return release.assets.some((a) => a.name === "SHA256SUMS");
  return null;
}

async function fromSite(fetchFn, view) {
  const url = SITE_VIEWS.has(view) ? `/api/releases?view=${view}` : "/api/releases";
  const res = await fetchFn(url);
  if (!res.ok) {
    const why = (await res.json().catch(() => ({}))).error;
    throw new Error(why || `HTTP ${res.status}`);
  }
  return (await res.json()).releases;
}

async function fromGitHub(fetchFn, view) {
  const res = await fetchFn(`https://api.github.com/repos/${REPO}/releases?per_page=30`, {
    headers: { accept: "application/vnd.github+json" },
  });
  if (!res.ok) throw new Error(`GitHub answered ${res.status}`);
  const out = (await res.json()).filter((r) => !r.draft).map(trimRelease);
  if (view === "installer") return out.map(toInstallerRelease);
  if (view === "releases") return out.map(toReleasesPageRelease).filter(Boolean);
  if (view === "vgm") return toVgmReleases(out);
  return out;
}

/**
 * Resolves the SHA-256 hex digest for a release's update package on demand.
 * Caches the resolved digest on release.package.sha256 in memory so repeated
 * install attempts skip redundant SHA256SUMS fetches. Returns null when the
 * release has no SHA256SUMS asset or the file doesn't list this package;
 * throws if SHA256SUMS is listed but can't be fetched.
 */
export async function loadPackageSha256(release, fetchFn = (...a) => fetch(...a)) {
  if (!release?.package) return null;
  if (release.package.sha256) return release.package.sha256;
  if (releaseHasSums(release) === false) return null;
  const res = await fetchFn(`/api/download/${encodeURIComponent(release.tag)}/SHA256SUMS`);
  if (!res.ok) {
    const why = (await res.json().catch(() => ({}))).error;
    throw new Error(why || `HTTP ${res.status}`);
  }
  const sha = parseSums(await res.text())[release.package.name] || null;
  if (sha) release.package.sha256 = sha;
  return sha;
}

async function releaseNotesFromSite(tag, fetchFn) {
  const res = await fetchFn(`/api/releases/${encodeURIComponent(tag)}/notes`);
  if (!res.ok) {
    const why = (await res.json().catch(() => ({}))).error;
    throw new Error(why || `HTTP ${res.status}`);
  }
  const data = await res.json();
  return {
    tag: data?.tag || tag,
    url: typeof data?.url === "string" ? data.url : "",
    notes: typeof data?.notes === "string" ? data.notes.slice(0, 20000) : "",
  };
}

async function releaseNotesFromGitHub(tag, fetchFn) {
  const res = await fetchFn(
    `https://api.github.com/repos/${REPO}/releases/tags/${encodeURIComponent(tag)}`,
    {
      headers: { accept: "application/vnd.github+json" },
    },
  );
  if (!res.ok) throw new Error(`GitHub answered ${res.status}`);
  const r = await res.json();
  if (r?.draft) throw new Error("GitHub answered 404");
  return {
    tag: r.tag_name || tag,
    url: typeof r.html_url === "string" ? r.html_url : "",
    notes: (r.body || "").slice(0, 20000),
  };
}

/**
 * Loads release notes for a single release tag on demand.
 * Caches resolved notes and url on the release object when one is passed,
 * requests /api/releases/<tag>/notes first, and falls back to GitHub's
 * single-release tag endpoint on site failure.
 */
export async function loadReleaseNotes(releaseOrTag, fetchFn = (...a) => fetch(...a)) {
  const release = typeof releaseOrTag === "string" ? null : releaseOrTag;
  const tag = typeof releaseOrTag === "string" ? releaseOrTag : release?.tag;
  if (!tag) return null;
  if (release && typeof release.notes === "string") {
    return { tag, url: release.url || "", notes: release.notes, source: "cache" };
  }
  let first;
  try {
    const data = await releaseNotesFromSite(tag, fetchFn);
    if (release) {
      release.notes = data.notes;
      if (data.url) release.url = data.url;
    }
    return { ...data, url: data.url || release?.url || "", source: "site" };
  } catch (e) {
    first = e;
  }
  try {
    const data = await releaseNotesFromGitHub(tag, fetchFn);
    if (release) {
      release.notes = data.notes;
      if (data.url) release.url = data.url;
    }
    return { ...data, url: data.url || release?.url || "", source: "github" };
  } catch (e) {
    throw new Error(`${first.message}; asking GitHub directly: ${e.message}`);
  }
}

/**
 * Returns { releases, source } where source is "site" or "github".
 * Throws only when both ways fail; the message names both causes.
 */
export async function loadReleases(fetchFnOrOpts, opts) {
  let fetchFn = (...a) => fetch(...a);
  let view = opts?.view;
  if (typeof fetchFnOrOpts === "function") {
    fetchFn = fetchFnOrOpts;
  } else if (fetchFnOrOpts && typeof fetchFnOrOpts === "object") {
    if (typeof fetchFnOrOpts.fetchFn === "function") fetchFn = fetchFnOrOpts.fetchFn;
    if (fetchFnOrOpts.view !== undefined) view = fetchFnOrOpts.view;
  }
  let first;
  try {
    return { releases: await fromSite(fetchFn, view), source: "site" };
  } catch (e) {
    first = e;
  }
  try {
    return { releases: await fromGitHub(fetchFn, view), source: "github" };
  } catch (e) {
    throw new Error(`${first.message}; asking GitHub directly: ${e.message}`);
  }
}
