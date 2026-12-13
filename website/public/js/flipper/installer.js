// Flipware web installer: the steps, without any page code, so the tests can
// run them against a mock Flipper.
//
// What it does is what qFlipper and Momentum's web updater do: copy the
// unpacked update package to SD/update/<folder>/, ask the Flipper's updater
// to check update.fuf, then restart into the updater, which flashes the
// firmware and radio stack and unpacks the resources on its own. If anything
// fails before the restart, nothing has been flashed and the Flipper keeps
// running what it had.
//
// SPDX-License-Identifier: GPL-3.0-or-later

import { md5Async } from "./md5.js";
import { encodeRegion } from "./protobuf.js";
import { fetchRegions, resolveRegion, REGION_FILE_PATH } from "./region.js";
import { RpcError } from "./rpc.js";
import { isValidUpdateFolder } from "./tar.js";

export class InstallError extends Error {
  constructor(message, { code = null, staleFolder = null } = {}) {
    super(message);
    this.name = "InstallError";
    this.code = code;
    this.staleFolder = staleFolder;
  }
}

export const UPDATE_RESULT_MESSAGES = {
  ManifestPathInvalid: "manifest path is invalid",
  ManifestFolderNotFound: "manifest folder not found",
  ManifestInvalid: "update manifest is invalid",
  StageMissing: "a required stage file is missing",
  StageIntegrityError: "stage file integrity check failed",
  ManifestPointerError: "manifest pointer error",
  TargetMismatch: "package is for a different hardware target",
  OutdatedManifestVersion: "manifest version is outdated",
  IntFull: "internal storage is full",
  UnspecifiedError: "unspecified updater error",
};

export const STATUS_MESSAGES = {
  ERROR: "an unexpected Flipper error occurred",
  ERROR_BUSY: "the Flipper is busy (another app or session may be using it)",
  ERROR_NOT_IMPLEMENTED: "the Flipper's firmware does not support this command",
  ERROR_STORAGE_NOT_READY: "the SD card is not ready or was removed",
  ERROR_STORAGE_DENIED: "SD card access was denied (it may be write-protected)",
  ERROR_STORAGE_INTERNAL: "an SD card read/write error occurred",
  ERROR_STORAGE_NOT_EXIST: "a file or folder on the SD card disappeared",
  ERROR_STORAGE_DIR_NOT_EMPTY: "a folder on the SD card was not empty",
  ERROR_STORAGE_INVALID_NAME: "a file name is invalid for the SD card",
  ERROR_STORAGE_INVALID_PARAMETER: "the Flipper rejected a storage parameter",
  ERROR_CONTINUOUS_COMMAND_INTERRUPTED: "the USB transfer was interrupted",
  ERROR_APP_SYSTEM_LOCKED: "another app is running on the Flipper — return to the desktop first",
};

export function describeUpdateResult(code) {
  return UPDATE_RESULT_MESSAGES[code] || code;
}

export function describeStatus(status) {
  return STATUS_MESSAGES[status] || status;
}

export async function removeUpdateFolder(session, folder) {
  if (!isValidUpdateFolder(folder)) {
    throw new InstallError("Invalid update folder name.");
  }
  await session.remove(`/ext/update/${folder}`, { recursive: true });
}

// Device info keys come back as "hardware_target", "firmware_version" and so on.
export async function inspectDevice(session) {
  const info = await session.deviceInfo();
  let protobufMajor = null;
  let protobufMinor = null;
  try {
    const proto = await session.protobufVersion();
    if (proto && typeof proto.major === "number" && typeof proto.minor === "number") {
      protobufMajor = proto.major;
      protobufMinor = proto.minor;
    }
  } catch (e) {
    if (!(e instanceof RpcError && e.status === "ERROR_NOT_IMPLEMENTED")) throw e;
  }
  let sd = null;
  try {
    sd = await session.storageInfo("/ext");
  } catch (e) {
    sd = null; // no card, or the card is not ready
  }
  return {
    info,
    name: info.hardware_name || "Flipper",
    target: info.hardware_target || "",
    region: info.hardware_region || "",
    firmware: [info.firmware_origin_fork, info.firmware_version].filter(Boolean).join(" ") || "unknown firmware",
    branch: info.firmware_branch_name || "",
    api: info.firmware_api_major ? `${info.firmware_api_major}.${info.firmware_api_minor || 0}` : "",
    protobufMajor,
    protobufMinor,
    sdPresent: !!sd,
    sdFree: sd ? sd.freeSpace : 0,
  };
}

export function packageSize(pkg) {
  return pkg.files.reduce((n, f) => n + f.data.length, 0);
}

// Room the update needs on the card: the package, plus the resources it
// unpacks (resources.tar.gz expands to roughly 3 times its size), plus slack.
export function roomNeeded(pkg) {
  const res = pkg.files.find((f) => /^resources\.tar(\.gz)?$/.test(f.name));
  return packageSize(pkg) + (res ? res.data.length * 3 : 0) + 4 * 1024 * 1024;
}

export function checkFit(device, pkg = null) {
  const problems = [];
  if (device.protobufMajor === null) {
    problems.push("This Flipper's firmware is too old for the web installer (could not read RPC version). Update it once with qFlipper first.");
  } else if (typeof device.protobufMajor === "number" && device.protobufMajor === 0 && (device.protobufMinor ?? 0) < 6) {
    problems.push(
      `This Flipper's firmware is too old for the web installer (RPC v${device.protobufMajor}.${device.protobufMinor ?? 0}; needs 0.6 or newer). Update it once with qFlipper first.`,
    );
  }
  if (pkg) {
    const target = pkg.manifest.Target;
    if (target && device.target && String(target) !== String(device.target)) {
      problems.push(`This package is for hardware target f${target}, and this Flipper is f${device.target}.`);
    }
  }
  if (!device.sdPresent) {
    problems.push("The Flipper has no SD card (or it is not ready). The update is copied to the card, so it needs one.");
  } else if (pkg && device.sdFree < roomNeeded(pkg)) {
    const mb = (n) => (n / 1048576).toFixed(0) + " MB";
    problems.push(`The SD card has ${mb(device.sdFree)} free; the update needs about ${mb(roomNeeded(pkg))}.`);
  }
  return problems;
}

async function provisionRegion(session, { onStage, onLog, fetchRegionsFn }) {
  onStage("Provisioning Sub-GHz region data");
  let region;
  try {
    const data = await fetchRegionsFn();
    region = resolveRegion(data);
  } catch (err) {
    const existing = await session.stat(REGION_FILE_PATH);
    if (existing && existing.type === "FILE" && existing.size > 0) {
      onLog("warn", `Could not refresh Sub-GHz region data (${err.message}); keeping existing ${REGION_FILE_PATH}.`);
      return;
    }
    throw new InstallError(
      `Could not fetch Sub-GHz region data (${err.message}), and this Flipper has no existing ${REGION_FILE_PATH}. Check your internet connection or firewall access to update.flipperzero.one and try again. Nothing was flashed.`,
    );
  }
  const encoded = encodeRegion(region);
  onStage(`Writing Sub-GHz region (${region.countryCode})`);
  try {
    await session.writeFile(REGION_FILE_PATH, encoded);
  } catch (err) {
    throw new InstallError(`Could not write ${REGION_FILE_PATH} (${err.message}). Nothing was flashed; try again.`);
  }
}

// onStage(text), onFile(name, index, count), onProgress(sentBytes, totalBytes), onLog(level, msg)
export async function installPackage(
  session,
  pkg,
  {
    onStage = () => {},
    onFile = () => {},
    onProgress = () => {},
    onLog = () => {},
    verify = true,
    reboot = true,
    hardwareRegion = "0",
    fetchRegions: fetchRegionsFn = fetchRegions,
  } = {},
) {
  const folder = pkg?.folder;
  if (!isValidUpdateFolder(folder)) {
    throw new InstallError(`The package has an unsafe folder name: ${folder}`);
  }
  for (const f of pkg.files) {
    if (
      typeof f?.name !== "string" ||
      !f.name ||
      f.name.includes("\\") ||
      f.name.split("/").some((p) => p === "." || p === ".." || p === "") ||
      !/^[\x20-\x7e]+$/.test(f.name)
    ) {
      throw new InstallError(`The package has a file with a bad name: ${f?.name}`);
    }
  }
  if (hardwareRegion && String(hardwareRegion) !== "0") {
    await provisionRegion(session, { onStage, onLog, fetchRegionsFn });
  }
  const base = "/ext/update";
  const dir = `${base}/${folder}`;
  onStage("Making the update folder on the SD card");
  await session.mkdir(base);
  await session.mkdir(dir);

  const total = packageSize(pkg);
  let sentBefore = 0;
  // A file sent again must not move the bar backwards.
  let shown = 0;
  const progress = (n) => {
    if (n > shown) shown = n;
    onProgress(shown, total);
  };
  const made = new Set([dir]);
  for (let i = 0; i < pkg.files.length; i++) {
    const f = pkg.files[i];
    const path = `${dir}/${f.name}`;
    // Folders inside the package (none today, but allowed).
    const parts = f.name.split("/").slice(0, -1);
    for (let j = 1; j <= parts.length; j++) {
      const sub = `${dir}/${parts.slice(0, j).join("/")}`;
      if (!made.has(sub)) {
        await session.mkdir(sub);
        made.add(sub);
      }
    }
    onFile(f.name, i, pkg.files.length);
    onStage(`Copying ${f.name}`);
    let tries = 0;
    let want = null;
    for (;;) {
      await session.writeFile(path, f.data, (sent) => progress(sentBefore + sent));
      if (!verify) break;
      onStage(`Checking ${f.name}`);
      const deviceMd5 = session.md5(path);
      let got;
      if (want === null) {
        const ac = new AbortController();
        const hostMd5 = md5Async(f.data, { signal: ac.signal });
        let deviceErr = null;
        const guardedDeviceMd5 = deviceMd5.catch((err) => {
          deviceErr = err;
          ac.abort();
          throw err;
        });
        try {
          const [rawGot, computedWant] = await Promise.all([guardedDeviceMd5, hostMd5]);
          got = rawGot.toLowerCase();
          want = computedWant;
        } catch (err) {
          ac.abort();
          hostMd5.catch(() => {});
          guardedDeviceMd5.catch(() => {});
          throw deviceErr ?? err;
        }
      } else {
        got = (await deviceMd5).toLowerCase();
      }
      if (got === want) break;
      if (++tries >= 2) {
        throw new InstallError(
          `${f.name} arrived damaged twice (MD5 ${got}, expected ${want}). Try another USB cable or port.`,
          { code: "MD5_MISMATCH", staleFolder: pkg.folder },
        );
      }
      onStage(`${f.name} arrived damaged; copying it again`);
    }
    sentBefore += f.data.length;
    progress(sentBefore);
  }

  onStage("Asking the Flipper's updater to check the package");
  const result = await session.prepareUpdate(`${dir}/update.fuf`);
  if (result !== "OK") {
    throw new InstallError(
      `The Flipper refused the package (${describeUpdateResult(result)}). Nothing was flashed.`,
      { code: result, staleFolder: pkg.folder },
    );
  }
  if (reboot) {
    onStage("Restarting into the updater");
    await session.rebootToUpdate();
  }
  return { dir };
}
