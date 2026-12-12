// Flipware asset packs: manifest detection, protobuf version check, SHA-256
// verification, and queued install / update / reflash / remove over Flipper
// RPC. Page-agnostic so tests can run it directly against MockFlipper.
//
// Manifests live at /ext/asset_packs/.manifests/<pack.id>.pack as JSON
// `{ "sha256": "...", "folders": [...] }`, matching Momentum's Packs.vue so
// packs installed on either site stay interoperable.
//
// SPDX-License-Identifier: GPL-3.0-or-later

export const PACKS_DIR = "/ext/asset_packs";
export const MANIFESTS_DIR = "/ext/asset_packs/.manifests";
export const TMP_DIR = "/ext/.tmp/flipware";
export const MIN_PROTOBUF = { major: 0, minor: 23 };

export class PackError extends Error {}

const utf8Enc = new TextEncoder();
const utf8Dec = new TextDecoder();

function isSafeSegment(name) {
  return typeof name === "string" && name.length > 0 && !name.includes("/") && !name.includes("\\") && name !== "." && name !== "..";
}

function isSafeFolderPath(folder) {
  if (typeof folder !== "string" || !folder.length || folder.startsWith("/") || folder.includes("\\")) return false;
  return folder.split("/").every((seg) => seg.length > 0 && seg !== "." && seg !== "..");
}

/** True when the Flipper's RPC protobuf version supports storage_tar_extract (>= 0.23). */
export function supportsTarExtract(version) {
  if (!version) return false;
  const major = Number(version.major) || 0;
  const minor = Number(version.minor) || 0;
  return major > MIN_PROTOBUF.major || (major === MIN_PROTOBUF.major && minor >= MIN_PROTOBUF.minor);
}

/** Lowercase hex SHA-256 digest of a Uint8Array. */
export async function sha256Hex(bytes) {
  const digest = await crypto.subtle.digest("SHA-256", bytes);
  return [...new Uint8Array(digest)].map((b) => b.toString(16).padStart(2, "0")).join("");
}

export function getPackTarFile(pack) {
  return (pack?.files || []).find((f) => f && f.type === "pack_targz" && f.url) || null;
}

export function getPackZipFile(pack) {
  return (pack?.files || []).find((f) => f && f.type === "pack_zip" && f.url) || null;
}

/**
 * Read installed pack manifests from /ext/asset_packs/.manifests/*.pack.
 * Returns a Map<packId, { sha256: string, folders: string[] }>.
 */
export async function readInstalledManifests(session) {
  const installed = new Map();
  const entries = await session.listDir(MANIFESTS_DIR);
  if (!entries) return installed;
  for (const entry of entries) {
    if (entry.type !== "FILE" || !entry.name.endsWith(".pack")) continue;
    const packId = entry.name.slice(0, -5);
    if (!isSafeSegment(packId)) continue;
    try {
      const raw = await session.readFile(`${MANIFESTS_DIR}/${entry.name}`);
      const parsed = JSON.parse(utf8Dec.decode(raw));
      if (parsed && typeof parsed.sha256 === "string") {
        installed.set(packId, {
          sha256: parsed.sha256.toLowerCase(),
          folders: Array.isArray(parsed.folders) ? parsed.folders.filter((f) => typeof f === "string") : [],
        });
      }
    } catch {
      // Ignore unreadable or malformed manifest files so one bad file doesn't block others.
    }
  }
  return installed;
}

/**
 * Determine pack status against the installed manifest map:
 *   "available" | "installed" | "update"
 */
export function getPackStatus(pack, installedMap) {
  const manifest = installedMap?.get(pack.id);
  if (!manifest) return "available";
  const tar = getPackTarFile(pack);
  if (tar?.sha256 && manifest.sha256.toLowerCase() !== tar.sha256.toLowerCase()) {
    return "update";
  }
  return "installed";
}

async function ensureDirs(session) {
  await session.mkdir("/ext/.tmp");
  await session.mkdir(TMP_DIR);
  await session.mkdir(PACKS_DIR);
  await session.mkdir(MANIFESTS_DIR);
}

async function deletePackFolders(session, folders) {
  for (const folder of folders || []) {
    if (!isSafeFolderPath(folder)) continue;
    await session.deletePath(`${PACKS_DIR}/${folder}`, { recursive: true });
  }
}

/**
 * Install, update, or reflash an asset pack on the connected Flipper.
 *
 * Steps:
 * 1. Download .tar.gz archive via fetchArchive(url, onDownloadProgress).
 * 2. Verify SHA-256 against catalog entry before touching the Flipper.
 * 3. If updating/reflashing, remove previous folders listed in installedManifest.
 * 4. Upload archive to /ext/.tmp/flipware/<pack.id>.tar.gz.
 * 5. Extract archive to /ext/asset_packs via storageTarExtractRequest.
 * 6. Remove temporary archive from /ext/.tmp/flipware/.
 * 7. Write Momentum-compatible manifest to /ext/asset_packs/.manifests/<pack.id>.pack.
 */
export async function installPack(
  session,
  pack,
  {
    fetchArchive,
    installedManifest = null,
    onStage = () => {},
    onProgress = () => {},
  } = {},
) {
  if (!pack || !isSafeSegment(pack.id)) {
    throw new PackError("Invalid asset pack identifier.");
  }
  const tarFile = getPackTarFile(pack);
  if (!tarFile) {
    throw new PackError(`"${pack.name || pack.id}" has no .tar.gz archive available for USB install.`);
  }
  if (typeof fetchArchive !== "function") {
    throw new PackError("No archive fetcher configured.");
  }

  onStage("Downloading archive…", 0);
  const bytes = await fetchArchive(tarFile.url, (got, total) => {
    const pct = total ? Math.min(100, Math.round((got / total) * 100)) : 0;
    onProgress("download", got, total, pct);
  });

  if (tarFile.sha256) {
    onStage("Verifying checksum…", 0);
    const gotSha = await sha256Hex(bytes);
    const expectedSha = tarFile.sha256.toLowerCase();
    if (gotSha !== expectedSha) {
      throw new PackError(
        `Archive checksum mismatch (got ${gotSha.slice(0, 12)}…, expected ${expectedSha.slice(0, 12)}…). Nothing was written to your Flipper.`,
      );
    }
  }

  if (installedManifest?.folders?.length) {
    onStage("Removing previous version…", 0);
    await deletePackFolders(session, installedManifest.folders);
  }

  await ensureDirs(session);
  const tmpPath = `${TMP_DIR}/${pack.id}.tar.gz`;
  let uploaded = false;
  try {
    onStage("Uploading to Flipper…", 0);
    await session.writeFile(tmpPath, bytes, (sent, total) => {
      const pct = total ? Math.min(100, Math.round((sent / total) * 100)) : 100;
      onProgress("upload", sent, total, pct);
    });
    uploaded = true;

    onStage("Extracting on Flipper…", 100);
    await session.tarExtract(tmpPath, PACKS_DIR);
  } finally {
    if (uploaded) {
      try {
        await session.deletePath(tmpPath);
      } catch {
        // Ignore cleanup failure if the Flipper disconnected mid-operation.
      }
    }
  }

  onStage("Writing manifest…", 100);
  const manifest = {
    sha256: (tarFile.sha256 || (await sha256Hex(bytes))).toLowerCase(),
    folders: Array.isArray(pack.stats?.folders) ? [...pack.stats.folders] : [],
  };
  const manifestBytes = utf8Enc.encode(JSON.stringify(manifest));
  await session.writeFile(`${MANIFESTS_DIR}/${pack.id}.pack`, manifestBytes);
  return manifest;
}

/**
 * Remove an installed asset pack's folders and manifest from the Flipper.
 */
export async function removePack(session, pack, { installedManifest = null, onStage = () => {} } = {}) {
  if (!pack || !isSafeSegment(pack.id)) {
    throw new PackError("Invalid asset pack identifier.");
  }
  onStage("Removing pack…", 0);
  const folders = installedManifest?.folders?.length ? installedManifest.folders : pack.stats?.folders || [];
  await deletePackFolders(session, folders);
  await session.deletePath(`${MANIFESTS_DIR}/${pack.id}.pack`);
}

/**
 * Sequential FIFO action queue for pack operations (install, update, reflash, remove).
 */
export class PackQueue {
  constructor({ onChange = () => {} } = {}) {
    this.onChange = onChange;
    this.active = null; // { packId, action }
    this.pending = []; // [{ packId, action, run, resolve, reject }]
    this.running = false;
  }

  isActive(packId) {
    return !!this.active && this.active.packId === packId;
  }

  isQueued(packId) {
    return this.pending.some((j) => j.packId === packId);
  }

  has(packId) {
    return this.isActive(packId) || this.isQueued(packId);
  }

  get busy() {
    return this.running;
  }

  enqueue(packId, action, run) {
    if (this.has(packId)) return Promise.resolve();
    return new Promise((resolve, reject) => {
      this.pending.push({ packId, action, run, resolve, reject });
      this.onChange();
      this._drain();
    });
  }

  clearPending(reason = new Error("Queue cleared")) {
    const dropped = this.pending.splice(0, this.pending.length);
    for (const j of dropped) j.reject(reason);
    if (dropped.length) this.onChange();
  }

  async _drain() {
    if (this.running) return;
    this.running = true;
    while (this.pending.length) {
      const job = this.pending.shift();
      this.active = { packId: job.packId, action: job.action };
      this.onChange();
      try {
        const res = await job.run();
        job.resolve(res);
      } catch (e) {
        job.reject(e);
      } finally {
        this.active = null;
        this.onChange();
      }
    }
    this.running = false;
    this.onChange();
  }
}

/**
 * Sort catalog packs by one of the 5 supported modes:
 *   "new-updates" | "alphabetic" | "new-packs" | "old-updates" | "old-packs"
 */
export function sortPacks(packs, mode = "new-updates") {
  const list = [...(packs || [])];
  const num = (v) => (typeof v === "number" && Number.isFinite(v) ? v : 0);
  switch (mode) {
    case "alphabetic":
      return list.sort((a, b) => (a.name || a.id || "").localeCompare(b.name || b.id || "", undefined, { sensitivity: "base" }));
    case "new-packs":
      return list.sort((a, b) => num(b.stats?.added) - num(a.stats?.added));
    case "old-updates":
      return list.sort((a, b) => num(a.stats?.updated) - num(b.stats?.updated));
    case "old-packs":
      return list.sort((a, b) => num(a.stats?.added) - num(b.stats?.added));
    case "new-updates":
    default:
      return list.sort((a, b) => num(b.stats?.updated) - num(a.stats?.updated));
  }
}

/**
 * Filter catalog packs by search query and installed/updates status tab.
 */
export function filterPacks(packs, { query = "", filter = "all", installedMap = null } = {}) {
  const q = query.trim().toLowerCase();
  return (packs || []).filter((pack) => {
    if (filter === "installed" || filter === "updates") {
      const status = getPackStatus(pack, installedMap);
      if (filter === "installed" && status === "available") return false;
      if (filter === "updates" && status !== "update") return false;
    }
    if (!q) return true;
    const hay = [pack.name, pack.author, pack.description, pack.id].filter(Boolean).join(" ").toLowerCase();
    return hay.includes(q);
  });
}
