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
  toReleasesPageRelease,
  toReleasesPageReleases,
  toVgmRelease,
  toVgmReleases,
} from "./releases-shared.js";

export {
  REPO,
  selectAsset,
  parseSums,
  classifyChannel,
  trimRelease,
  toInstallerRelease,
  toReleasesPageRelease,
  toReleasesPageReleases,
  toVgmRelease,
};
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

/** Build the Flipper Lab / Mobile App universal link for a custom .tgz package URL. */
export function buildCustomMobileInstallUrl(customUrl, { channel = "custom", version = "" } = {}) {
  const trimmed = String(customUrl || "").trim();
  if (!trimmed) return "";
  let url = `https://lab.flipper.net/?url=${encodeURIComponent(trimmed)}`;
  if (channel) url += `&channel=${encodeURIComponent(channel)}`;
  if (version) url += `&version=${encodeURIComponent(version)}`;
  return url;
}

const SITE_VIEWS = new Set(["installer", "releases", "vgm"]);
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
  if (view === "releases") return toReleasesPageReleases(out);
  if (view === "vgm") return toVgmReleases(out);
  return out;
}

async function loadAssetSha256(release, asset, fetchFn) {
  if (!release || !asset?.name) return null;
  if (asset.sha256) return asset.sha256;
  if (releaseHasSums(release) === false) return null;
  const res = await fetchFn(`/api/download/${encodeURIComponent(release.tag)}/SHA256SUMS`);
  if (!res.ok) {
    const why = (await res.json().catch(() => ({}))).error;
    throw new Error(why || `HTTP ${res.status}`);
  }
  const sha = parseSums(await res.text())[asset.name] || null;
  if (sha) asset.sha256 = sha;
  return sha;
}

/**
 * Resolves the SHA-256 hex digest for a release's update package on demand.
 * Caches the resolved digest on release.package.sha256 in memory so repeated
 * install attempts skip redundant SHA256SUMS fetches. Returns null when the
 * release has no SHA256SUMS asset or the file doesn't list this package;
 * throws if SHA256SUMS is listed but can't be fetched.
 */
export async function loadPackageSha256(release, fetchFn = (...a) => fetch(...a)) {
  return loadAssetSha256(release, release?.package, fetchFn);
}

/**
 * Resolves the SHA-256 hex digest for a release's full DFU image on demand.
 * Caches the resolved digest on release.dfu.sha256 in memory so repeated
 * repair attempts skip redundant SHA256SUMS fetches. Returns null when the
 * release has no DFU asset, no SHA256SUMS asset, or the file doesn't list
 * this DFU image; throws if SHA256SUMS is listed but can't be fetched.
 */
export async function loadDfuSha256(release, fetchFn = (...a) => fetch(...a)) {
  return loadAssetSha256(release, release?.dfu, fetchFn);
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
