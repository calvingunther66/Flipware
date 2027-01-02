// Flipware web app catalog: ABI compatibility checks, installed .fap detection,
// SHA-256 verification before transfer, and SD card install + MD5 verification
// over Flipper RPC. Page-agnostic so tests can run directly against MockFlipper.
//
// SPDX-License-Identifier: GPL-3.0-or-later

import { md5Async } from "./md5.js";
import { isAbortError, sha256Hex, throwIfAborted } from "./packs.js";

export const APPS_DIR = "/ext/apps";
export const SD_FREE_SPACE_MARGIN = 32 * 1024; // 32 KiB FAT cluster margin
export const CATEGORIES = [
  "All",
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

const FAP_FILE_RE = /^[A-Za-z0-9._-]+\.fap$/;
const SAFE_CATEGORY_RE = /^[A-Za-z0-9 _-]+$/;
const SHA256_RE = /^[0-9a-f]{64}$/i;

export class AppInstallError extends Error {
  constructor(message, { code = null, required = null, available = null } = {}) {
    super(message);
    this.name = "AppInstallError";
    this.code = code;
    if (required !== null) this.required = required;
    if (available !== null) this.available = available;
  }
}

function formatSpaceBytes(n, { round = "ceil" } = {}) {
  if (!Number.isFinite(n) || n <= 0) return "0 KB";
  if (n >= 1048576) return `${(n / 1048576).toFixed(1)} MB`;
  if (round === "floor") {
    const kb = Math.floor(n / 1024);
    return kb > 0 ? `${kb} KB` : `${Math.floor(n)} B`;
  }
  return `${Math.max(1, Math.ceil(n / 1024))} KB`;
}

export function isValidFapFile(name) {
  return typeof name === "string" && FAP_FILE_RE.test(name);
}

export function isValidCategory(name) {
  return typeof name === "string" && SAFE_CATEGORY_RE.test(name) && name !== "." && name !== "..";
}

export function appSdCategory(app) {
  return app?.sd_category || app?.category || "";
}

export function appSdPath(app) {
  const cat = appSdCategory(app);
  const file = app?.file;
  if (!isValidCategory(cat)) throw new AppInstallError(`Invalid app category: ${cat}`);
  if (!isValidFapFile(file)) throw new AppInstallError(`Invalid .fap filename: ${file}`);
  return `${APPS_DIR}/${cat}/${file}`;
}

export function parseApiVersion(api) {
  if (typeof api !== "string") return null;
  const m = /^(\d+)\.(\d+)$/.exec(api.trim());
  if (!m) return null;
  return { major: Number(m[1]), minor: Number(m[2]) };
}

/**
 * Compare connected device API version against catalog API version.
 * Returns { compatible, level: "ok" | "warn" | "mismatch", message }.
 */
export function checkApiCompatibility(deviceApi, catalogApi) {
  const dev = parseApiVersion(deviceApi);
  const cat = parseApiVersion(catalogApi);
  if (!dev || !cat) {
    return { compatible: true, level: "ok", message: "" };
  }
  if (dev.major !== cat.major) {
    return {
      compatible: false,
      level: "mismatch",
      message: `This Flipper reports API ${dev.major}.${dev.minor}, while catalog apps are built for Flipware API ${cat.major}.${cat.minor}. Update to Flipware to avoid "App Too New" or load errors.`,
    };
  }
  if (dev.minor < cat.minor) {
    return {
      compatible: true,
      level: "warn",
      message: `This Flipper reports API ${dev.major}.${dev.minor}; catalog apps target API ${cat.major}.${cat.minor}. Apps using newer API exports may require updating Flipware.`,
    };
  }
  return { compatible: true, level: "ok", message: "" };
}

export function formatFapDisplayName(fileName) {
  return String(fileName || "")
    .replace(/\.fap$/i, "")
    .replace(/[_-]+/g, " ")
    .replace(/\b\w/g, (c) => c.toUpperCase());
}

function canonicalCategoryForFolder(folder) {
  if (typeof folder !== "string") return "";
  const lower = folder.toLowerCase();
  const matched = CATEGORIES.find((c) => c !== "All" && c.toLowerCase() === lower);
  return matched || folder;
}

export function createUnlistedApp(folder, fileName, { size = 0 } = {}) {
  if (!isValidCategory(folder)) throw new AppInstallError(`Invalid app category: ${folder}`);
  if (!isValidFapFile(fileName)) throw new AppInstallError(`Invalid .fap filename: ${fileName}`);
  const path = `${APPS_DIR}/${folder}/${fileName}`;
  return {
    id: `unlisted:${folder}/${fileName}`,
    name: formatFapDisplayName(fileName),
    category: canonicalCategoryForFolder(folder),
    sd_category: folder,
    file: fileName,
    path,
    size: Number.isFinite(Number(size)) && Number(size) > 0 ? Number(size) : 0,
    unlisted: true,
    source: "sd",
  };
}

/**
 * Determine catalog or unlisted app status against the installed map:
 *   "available" | "installed" | "outdated"
 */
export function getAppStatus(app, installedMap) {
  if (app?.unlisted) return "installed";
  const entry = installedMap?.get(app?.id);
  if (!entry) return "available";
  if (entry.status === "outdated") return "outdated";
  if (entry.status === "installed") return "installed";
  if (app?.md5 && entry.md5 && entry.md5.toLowerCase() !== app.md5.toLowerCase()) {
    return "outdated";
  }
  return "installed";
}

const searchHaystackCache = new WeakMap();
const nameCollator = new Intl.Collator(undefined, { sensitivity: "base" });

function getSearchHaystack(app) {
  if (!app || typeof app !== "object") return "";
  let hay = searchHaystackCache.get(app);
  if (hay === undefined) {
    hay =
      `${app.name || ""} ${app.description || ""} ${app.category || ""} ${app.sd_category || ""} ${app.file || ""} ${app.path || ""} ${app.author || ""} ${app.alias || ""} ${app.unlisted ? "unlisted" : ""}`.toLowerCase();
    searchHaystackCache.set(app, hay);
  }
  return hay;
}

/**
 * Filter catalog apps by category, install status, and search query.
 */
export function filterApps(
  apps,
  { query = "", category = "All", status = "all", installedMap = null } = {},
) {
  const q = String(query || "")
    .trim()
    .toLowerCase();
  const cat = category || "All";
  const st = status || "all";
  return (apps || []).filter((app) => {
    if (cat !== "All" && app.category !== cat) return false;
    if (st === "installed" || st === "updates") {
      const appStatus = getAppStatus(app, installedMap);
      if (st === "installed" && appStatus === "available") return false;
      if (st === "updates" && appStatus !== "outdated") return false;
    }
    if (!q) return true;
    return getSearchHaystack(app).includes(q);
  });
}

/**
 * Sort catalog apps by "popular" (downloads desc), "updated" (updated_at desc), or "name" (A-Z).
 * Uses stable sort so ties preserve original catalog order.
 */
export function sortApps(apps, sortBy = "popular") {
  const list = Array.isArray(apps) ? [...apps] : [];
  if (sortBy === "updated") {
    return list.sort((a, b) => (Number(b?.updated_at) || 0) - (Number(a?.updated_at) || 0));
  }
  if (sortBy === "name") {
    return list.sort((a, b) => nameCollator.compare(String(a?.name || ""), String(b?.name || "")));
  }
  return list.sort((a, b) => (Number(b?.downloads) || 0) - (Number(a?.downloads) || 0));
}

/**
 * Scan all subdirectories under /ext/apps on the connected Flipper to discover
 * installed catalog apps (with MD5 update detection) and unlisted .fap binaries.
 *
 * When `includeUnlisted` is true, returns `{ installed, unlisted }` where
 * `installed` is Map<app.id, { path, md5, status: "installed" | "outdated" }>
 * and `unlisted` is an array of unlisted app objects. Otherwise returns `installed`.
 */
export async function scanInstalledApps(session, apps = [], { includeUnlisted = false } = {}) {
  const installed = new Map();
  const unlisted = [];

  const byCategory = new Map();
  if (Array.isArray(apps)) {
    for (const app of apps) {
      const cat = appSdCategory(app);
      if (!isValidCategory(cat) || !isValidFapFile(app.file)) continue;
      const key = cat.toLowerCase();
      if (!byCategory.has(key)) byCategory.set(key, []);
      byCategory.get(key).push(app);
    }
  }

  let rootEntries;
  try {
    rootEntries = await session.listDir(APPS_DIR, { includeMd5: false });
  } catch {
    rootEntries = null;
  }
  if (!rootEntries) {
    return includeUnlisted ? { installed, unlisted } : installed;
  }

  const folders = [];
  const seenFolders = new Set();
  for (const entry of rootEntries) {
    if (entry && entry.type === "DIR" && isValidCategory(entry.name)) {
      if (!seenFolders.has(entry.name)) {
        seenFolders.add(entry.name);
        folders.push(entry.name);
      }
    }
  }

  for (const folder of folders) {
    const dirPath = `${APPS_DIR}/${folder}`;
    const catApps = byCategory.get(folder.toLowerCase()) || [];
    const needsMd5 = catApps.some((app) => Boolean(app.md5));
    let entries;
    try {
      entries = await session.listDir(dirPath, { includeMd5: needsMd5 });
    } catch {
      entries = null;
    }
    if (!entries) continue;

    const byName = new Map();
    for (const entry of entries) {
      if (entry && entry.type === "FILE" && isValidFapFile(entry.name)) {
        byName.set(entry.name, entry);
      }
    }

    const matchedFiles = new Set();
    for (const app of catApps) {
      const hit = byName.get(app.file);
      if (!hit) continue;
      matchedFiles.add(app.file);
      const path = `${dirPath}/${app.file}`;
      let deviceMd5 = "";
      if (app.md5) {
        deviceMd5 = typeof hit.md5sum === "string" && hit.md5sum ? hit.md5sum.toLowerCase() : "";
        if (!deviceMd5) {
          try {
            deviceMd5 = (await session.md5(path)).toLowerCase();
          } catch {
            deviceMd5 = "";
          }
        }
      }
      const status =
        app.md5 && deviceMd5 && deviceMd5 !== app.md5.toLowerCase() ? "outdated" : "installed";
      installed.set(app.id, { path, md5: deviceMd5, status });
    }

    for (const [fileName, entry] of byName.entries()) {
      if (matchedFiles.has(fileName)) continue;
      unlisted.push(createUnlistedApp(folder, fileName, { size: entry.size }));
    }
  }

  unlisted.sort((a, b) => nameCollator.compare(a.name, b.name) || a.path.localeCompare(b.path));
  return includeUnlisted ? { installed, unlisted } : installed;
}

/**
 * Remove a single catalog .fap file at /ext/apps/<sd_category>/<file> over RPC.
 * Never touches user data directories under /ext/apps_data/.
 */
export async function uninstallApp(
  session,
  app,
  { onProgress = () => {}, log = () => {}, signal = null } = {},
) {
  const path = appSdPath(app);
  throwIfAborted(signal);
  onProgress({ stage: "Uninstalling…", percent: 50 });
  await session.deletePath(path);
  log("info", `${app.file}: uninstalled from ${path}`);
  onProgress({ stage: "Uninstalled", percent: 100 });
  return { path };
}

/**
 * Download a .fap binary, verify its SHA-256 before touching the Flipper,
 * write it to /ext/apps/<category>/<file>, and verify its MD5 on the Flipper.
 */
export async function installApp(
  session,
  app,
  {
    fetchBinary,
    sdFree = null,
    getFreeSpace = null,
    onProgress = () => {},
    log = () => {},
    signal = null,
  } = {},
) {
  const cat = appSdCategory(app);
  const path = appSdPath(app);
  if (!app?.sha256 || !SHA256_RE.test(app.sha256)) {
    throw new AppInstallError(
      `Catalog entry for ${app?.name || "app"} is missing a valid SHA-256 checksum.`,
    );
  }
  if (typeof fetchBinary !== "function") {
    throw new AppInstallError("Missing fetchBinary implementation.");
  }

  throwIfAborted(signal);
  onProgress({ stage: "Downloading…", percent: 10 });
  const bytes = await fetchBinary(app, signal);
  throwIfAborted(signal);
  if (!(bytes instanceof Uint8Array) || bytes.length === 0) {
    throw new AppInstallError(`Downloaded ${app.file} was empty.`);
  }

  onProgress({ stage: "Verifying SHA-256…", percent: 30 });
  const actualSha = await sha256Hex(bytes);
  throwIfAborted(signal);
  const expectedSha = app.sha256.toLowerCase();
  if (actualSha !== expectedSha) {
    throw new AppInstallError(
      `SHA-256 mismatch for ${app.file}: expected ${expectedSha.slice(0, 12)}…, got ${actualSha.slice(0, 12)}….`,
    );
  }
  log("info", `${app.file}: SHA-256 verified (${actualSha.slice(0, 12)}…)`);

  const expectedMd5 = (await md5Async(bytes)).toLowerCase();
  throwIfAborted(signal);
  if (app.md5 && app.md5.toLowerCase() !== expectedMd5) {
    throw new AppInstallError(`MD5 mismatch against catalog for ${app.file}.`);
  }

  const resolvedSdFree = typeof getFreeSpace === "function" ? await getFreeSpace() : sdFree;
  throwIfAborted(signal);
  if (typeof resolvedSdFree === "number" && Number.isFinite(resolvedSdFree)) {
    const required = bytes.length + SD_FREE_SPACE_MARGIN;
    if (resolvedSdFree < required) {
      throw new AppInstallError(
        `Not enough free space on the SD card to install ${app.name || app.file} (needs about ${formatSpaceBytes(required, { round: "ceil" })}, ${formatSpaceBytes(resolvedSdFree, { round: "floor" })} free).`,
        { code: "NO_FREE_SPACE", required, available: resolvedSdFree },
      );
    }
  }

  onProgress({ stage: "Preparing SD folder…", percent: 40 });
  await session.mkdir(APPS_DIR);
  throwIfAborted(signal);
  await session.mkdir(`${APPS_DIR}/${cat}`);
  throwIfAborted(signal);

  onProgress({ stage: "Writing to SD…", percent: 50 });
  try {
    await session.writeFile(
      path,
      bytes,
      (written, total) => {
        const pct = total > 0 ? 50 + Math.round((written / total) * 35) : 70;
        onProgress({
          stage: `Writing (${Math.min(100, Math.round((written / Math.max(1, total)) * 100))}%)…`,
          percent: pct,
        });
      },
      { signal },
    );
  } catch (err) {
    if (isAbortError(err) && !session.closed) {
      try {
        await session.deletePath(path);
      } catch {
        /* best effort cleanup */
      }
    }
    throw err;
  }

  onProgress({ stage: "Verifying MD5 on Flipper…", percent: 90 });
  const deviceMd5 = (await session.md5(path)).toLowerCase();
  if (deviceMd5 !== expectedMd5) {
    try {
      await session.deletePath(path);
    } catch {
      /* best effort cleanup */
    }
    throw new AppInstallError(
      `MD5 verification failed on Flipper for ${app.file}: expected ${expectedMd5}, got ${deviceMd5}.`,
    );
  }
  log("info", `${app.file}: installed to ${path} (MD5 ${deviceMd5})`);
  onProgress({ stage: "Installed", percent: 100 });
  return { path, md5: deviceMd5, sha256: actualSha, size: bytes.length };
}
