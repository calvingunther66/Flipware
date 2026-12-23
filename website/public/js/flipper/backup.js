// Shared internal storage (/int) backup and restore helpers for /update/ and /files/.
// Uses Flipper RPC storageBackupCreate / storageBackupRestore, staging temporary
// .tar archives on /ext and always cleaning them up in a finally block.
// SPDX-License-Identifier: GPL-3.0-or-later

import { RpcError } from "./rpc.js";
import { gzip, gunzip, untar } from "./tar.js";
import { throwIfAborted } from "./packs.js";

export const INT_BACKUP_TEMP = "/ext/.flipware-int-backup.tar";
export const INT_RESTORE_TEMP = "/ext/.flipware-int-restore.tar";

export function formatBytes(n) {
  if (!Number.isFinite(n) || n < 0) return "0 B";
  if (n < 1024) return `${n} B`;
  if (n < 1048576) return `${Math.round(n / 1024)} KB`;
  if (n < 1073741824) return `${(n / 1048576).toFixed(1)} MB`;
  return `${(n / 1073741824).toFixed(1)} GB`;
}

export function isAsciiPath(p) {
  return typeof p === "string" && p.length > 0 && /^[\x20-\x7e]+$/.test(p);
}

export function isGzip(bytes) {
  return bytes instanceof Uint8Array && bytes.length >= 2 && bytes[0] === 0x1f && bytes[1] === 0x8b;
}

export function parseRestoreEntries(entries) {
  const dirs = [];
  const files = [];
  for (const e of entries) {
    const clean = e.name.replace(/^\.\//, "").replace(/^\/+/, "").replace(/\/+$/, "");
    if (!clean) continue;
    const parts = clean.split("/");
    if (parts.some((p) => p === "" || p === "." || p === "..")) {
      throw new Error("The archive contains an unsafe path: " + e.name);
    }
    if (!isAsciiPath(clean)) {
      throw new Error("The archive contains a non-ASCII path the Flipper cannot store: " + clean);
    }
    if (e.type === "dir") dirs.push(clean);
    else if (e.type === "file") files.push({ name: clean, data: e.data });
  }
  return { dirs, files };
}

export async function readRestoreArchive(rawBytes) {
  const bytes = rawBytes instanceof Uint8Array ? rawBytes : new Uint8Array(rawBytes);
  const compressed = isGzip(bytes);
  const tarBytes = compressed ? await gunzip(bytes) : bytes;
  const parsed = parseRestoreEntries(untar(tarBytes));
  const totalBytes = parsed.files.reduce((sum, f) => sum + f.data.length, 0);
  return { rawBytes: bytes, compressed, tarBytes, ...parsed, totalBytes };
}

export function buildIntBackupFilename(deviceName = "flipper", date = new Date()) {
  const stamp = date.toISOString().slice(0, 10);
  const devName =
    (deviceName ? String(deviceName) : "flipper").replace(/[^A-Za-z0-9_-]+/g, "_") || "flipper";
  return `${devName}-int-backup-${stamp}.tgz`;
}

export function triggerDownload(bytes, filename, mime = "application/octet-stream") {
  const blob = new Blob([bytes], { type: mime });
  const url = URL.createObjectURL(blob);
  const a = document.createElement("a");
  a.href = url;
  a.download = filename;
  document.body.append(a);
  a.click();
  a.remove();
  const timer = setTimeout(() => URL.revokeObjectURL(url), 1000);
  if (timer && typeof timer.unref === "function") timer.unref();
}

export async function backupInternalStorage(
  session,
  {
    deviceName = "flipper",
    date = new Date(),
    onProgress = () => {},
    onLog = () => {},
    signal = null,
    onCancellableChange = () => {},
  } = {},
) {
  let created = false;
  try {
    throwIfAborted(signal);
    onCancellableChange(false);
    onProgress(10, "Creating internal storage backup on Flipper…");
    await session.backupCreate(INT_BACKUP_TEMP);
    created = true;
    onCancellableChange(true);
    throwIfAborted(signal);
    onProgress(35, "Downloading internal backup archive…");
    const tarBytes = await session.readFile(
      INT_BACKUP_TEMP,
      (got) => {
        onProgress(35, `Downloading internal backup (${formatBytes(got)})…`, got);
      },
      { signal },
    );
    throwIfAborted(signal);
    onProgress(85, "Compressing backup (.tgz)…");
    const tgz = await gzip(tarBytes);
    throwIfAborted(signal);
    const filename = buildIntBackupFilename(deviceName, date);
    return { tgz, tarBytes, filename };
  } finally {
    if (created && !session.closed) {
      try {
        await session.delete(INT_BACKUP_TEMP, false);
      } catch (err) {
        if (!(err instanceof RpcError && err.status === "ERROR_STORAGE_NOT_EXIST")) {
          onLog("warn", `cleanup ${INT_BACKUP_TEMP}: ${err.message}`);
        }
      }
    }
  }
}

export async function restoreInternalStorage(
  session,
  tarBytes,
  { onProgress = () => {}, onLog = () => {}, signal = null, onCancellableChange = () => {} } = {},
) {
  let writeStarted = false;
  try {
    throwIfAborted(signal);
    onProgress(0, "Uploading internal backup archive to Flipper…");
    writeStarted = true;
    await session.writeFile(
      INT_RESTORE_TEMP,
      tarBytes,
      (sent, total) => {
        onProgress(
          total > 0 ? (sent / total) * 80 : 50,
          `Uploading archive (${formatBytes(sent)} / ${formatBytes(total)})`,
          sent,
          total,
        );
      },
      { signal },
    );
    throwIfAborted(signal);
    onCancellableChange(false);
    onProgress(85, "Restoring internal storage on Flipper…");
    await session.backupRestore(INT_RESTORE_TEMP);
  } finally {
    if (writeStarted && !session.closed) {
      try {
        await session.delete(INT_RESTORE_TEMP, false);
      } catch (err) {
        if (!(err instanceof RpcError && err.status === "ERROR_STORAGE_NOT_EXIST")) {
          onLog("warn", `cleanup ${INT_RESTORE_TEMP}: ${err.message}`);
        }
      }
    }
  }
}
