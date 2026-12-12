// Loads the list of Flipware releases for the /update/ and /releases/ pages.
// SPDX-License-Identifier: GPL-3.0-or-later
//
// First choice is the site's own /api/releases, which the Worker caches. If
// that fails (GitHub can refuse the Worker's shared Cloudflare address once
// its unauthenticated rate limit is used up), the page asks GitHub's API
// directly: it sends CORS headers, and the limit then counts against the
// visitor's own address. Each package's SHA-256 still comes from the
// release's SHA256SUMS, fetched through /api/download because github.com
// downloads have no CORS headers.

export const REPO = "calvingunther66/flipware";
const PACKAGE_RE = /^flipper-z-f7-update-[A-Za-z0-9._-]+\.tgz$/;

/** Parse a SHA256SUMS file ("<hex>  <name>" per line) into a map. */
export function parseSums(text) {
  const out = {};
  for (const line of text.split(/\r?\n/)) {
    const m = /^([0-9a-fA-F]{64})\s+\*?(.+?)\s*$/.exec(line);
    if (m) out[m[2]] = m[1].toLowerCase();
  }
  return out;
}

/** The same shape /api/releases returns, made from GitHub's own JSON. */
export function trimRelease(r) {
  const assets = r.assets || [];
  const pkg = assets.find((a) => PACKAGE_RE.test(a.name));
  return {
    tag: r.tag_name,
    name: r.name || r.tag_name,
    prerelease: !!r.prerelease,
    date: r.published_at || r.created_at,
    url: r.html_url,
    notes: (r.body || "").slice(0, 20000),
    package: pkg ? { name: pkg.name, size: pkg.size } : null,
    hasSums: assets.some((a) => a.name === "SHA256SUMS"),
    assets: assets.map((a) => ({ name: a.name, size: a.size, url: a.browser_download_url })),
  };
}

/** Slim release shape used by /update/ (matches /api/releases?view=installer). */
export function toInstallerRelease(r) {
  return {
    tag: r.tag,
    name: r.name,
    prerelease: r.prerelease,
    date: r.date,
    package: r.package,
  };
}

async function fromSite(fetchFn, view) {
  const url = view === "installer" ? "/api/releases?view=installer" : "/api/releases";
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
  await Promise.all(
    out.map(async (r) => {
      if (r.package && r.hasSums) {
        try {
          const s = await fetchFn(`/api/download/${encodeURIComponent(r.tag)}/SHA256SUMS`);
          if (s.ok) r.package.sha256 = parseSums(await s.text())[r.package.name] || null;
        } catch {
          /* leave it out; the installer says it couldn't check */
        }
      }
      delete r.hasSums;
    }),
  );
  return view === "installer" ? out.map(toInstallerRelease) : out;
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
