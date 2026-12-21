// The web installer's code against a mock Flipper (mock-flipper.mjs) and a
// real update package. Run with `npm test` in website/.
//
// A real package is used when one is found: FLIPWARE_PACKAGE=path/to.tgz, or
// any flipper-z-f7-update-*.tgz under ../dist. Otherwise a small package is
// made here with the same layout.
import { test } from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { createHash } from "node:crypto";
import { performance } from "node:perf_hooks";
import { fileURLToPath } from "node:url";

import { MockFlipper, loadProto } from "./mock-flipper.mjs";
import { samplePackage, makeTar } from "./package-fixture.mjs";
import zlib from "node:zlib";
import { RpcSession, NoCliError, RpcError } from "../public/js/flipper/rpc.js";
import { SCREEN_ORIENTATION, INPUT_KEY, INPUT_TYPE } from "../public/js/flipper/protobuf.js";
import { decodeFrameToRgba, renderScreenFrame, clearScreen } from "../public/js/flipper/screen.js";
import { gunzip, untar, readPackage } from "../public/js/flipper/tar.js";
import { md5, md5Async } from "../public/js/flipper/md5.js";
import {
  inspectDevice,
  installPackage,
  checkFit,
  InstallError,
  removeUpdateFolder,
  describeUpdateResult,
  describeStatus,
} from "../public/js/flipper/installer.js";

const here = path.dirname(fileURLToPath(import.meta.url));

function findRealPackage() {
  if (process.env.FLIPWARE_PACKAGE) return process.env.FLIPWARE_PACKAGE;
  const dist = path.resolve(here, "../../dist");
  if (!fs.existsSync(dist)) return null;
  const walk = (d) =>
    fs
      .readdirSync(d, { withFileTypes: true })
      .flatMap((e) => (e.isDirectory() ? walk(path.join(d, e.name)) : [path.join(d, e.name)]));
  return walk(dist).find((f) => /flipper-z-f7-update-.*\.tgz$/.test(f)) || null;
}

async function connect(opts) {
  const root = await loadProto();
  const flipper = new MockFlipper(root, opts);
  const session = new RpcSession(flipper, { timeout: 3000 });
  return { flipper, session };
}

test("md5 matches node's", () => {
  for (const n of [0, 1, 55, 56, 63, 64, 65, 1000, 70001]) {
    const b = Buffer.alloc(n, 0).map((_, i) => (i * 31 + n) & 255);
    assert.equal(md5(new Uint8Array(b)), createHash("md5").update(b).digest("hex"), "length " + n);
  }
});

test("md5 and md5Async match node's across boundary lengths and non-zero byteOffset subarrays", async () => {
  const lengths = [
    0, 1, 55, 56, 63, 64, 65, 119, 120, 127, 128, 129, 1000, 70001, 262143, 262144, 262145,
  ];
  for (const n of lengths) {
    const pad = 7;
    const backing = new Uint8Array(n + pad * 2);
    backing.fill(0xa5);
    for (let i = 0; i < n; i++) backing[pad + i] = (i * 31 + n) & 255;
    const view = backing.subarray(pad, pad + n);
    const expected = createHash("md5").update(view).digest("hex");
    assert.equal(md5(view), expected, `sync subarray length ${n}`);
    assert.equal(await md5Async(view), expected, `async subarray length ${n}`);
  }
  const small = new Uint8Array(5000).map((_, i) => (i * 17) & 255);
  assert.equal(
    await md5Async(small, { chunkSize: 1024 }),
    createHash("md5").update(small).digest("hex"),
  );
});

test("md5Async aborts cleanly via AbortSignal", async () => {
  const preAborted = new AbortController();
  preAborted.abort(new Error("already cancelled"));
  await assert.rejects(
    md5Async(new Uint8Array(1024), { signal: preAborted.signal }),
    /already cancelled/,
  );

  const ac = new AbortController();
  const data = new Uint8Array(2 * 1024 * 1024);
  const timer = setTimeout(() => ac.abort(new Error("cancelled mid-hash")), 0);
  try {
    await assert.rejects(
      md5Async(data, { chunkSize: 64 * 1024, signal: ac.signal }),
      /cancelled mid-hash/,
    );
  } finally {
    clearTimeout(timer);
  }
});

test("md5Async bounds event-loop timer latency and ArrayBuffer allocation on 10 MB input", async () => {
  const size = 10 * 1024 * 1024;
  const data = new Uint8Array(size);
  for (let i = 0; i < size; i += 4096) data[i] = (i >>> 12) & 255;
  const expected = createHash("md5").update(data).digest("hex");

  // Warm up JIT before measuring timer latency.
  await md5Async(new Uint8Array(512 * 1024));

  const abBefore = process.memoryUsage().arrayBuffers;
  let maxDelay = 0;
  let ticks = 0;
  let running = true;
  let activeTimer = null;
  const scheduleTick = () => {
    const start = performance.now();
    activeTimer = setTimeout(() => {
      const delay = performance.now() - start - 1;
      if (delay > maxDelay) maxDelay = delay;
      ticks++;
      if (running) scheduleTick();
    }, 1);
  };
  scheduleTick();
  let digest;
  try {
    digest = await md5Async(data);
  } finally {
    running = false;
    clearTimeout(activeTimer);
  }
  const abAfter = process.memoryUsage().arrayBuffers;

  assert.equal(digest, expected);
  assert.ok(ticks > 0, "expected timer ticks to run during md5Async");
  assert.ok(maxDelay < 15, `expected max 1 ms timer delay < 15 ms, got ${maxDelay.toFixed(2)} ms`);
  assert.ok(
    abAfter - abBefore < 1024,
    `expected arrayBuffers delta < 1024 bytes, got ${abAfter - abBefore}`,
  );
});

test("package reader: the sample package", async () => {
  const entries = untar(await gunzip(samplePackage()));
  const pkg = readPackage(entries);
  assert.equal(pkg.folder, "f7-update-test");
  assert.equal(pkg.manifest.Target, "7");
  assert.deepEqual(pkg.files.map((f) => f.name).sort(), [
    "firmware.dfu",
    "radio.bin",
    "resources.tar.gz",
    "splash.bin",
    "update.fuf",
    "updater.bin",
  ]);
});

test("package reader: refuses what is not an update package", async () => {
  const tgz = zlib.gzipSync(makeTar([["hello.txt", Buffer.from("hi")]]));
  assert.throws(() => readPackage(untar(zlib.gunzipSync(tgz))), /not a Flipper update package/);
  const bad = Buffer.from(makeTar([["x/update.fuf", Buffer.from("Target: 7\n")]]));
  bad[0] ^= 1; // breaks the header checksum
  assert.throws(() => untar(bad), /damaged/);
  const evil = makeTar([
    ["x/update.fuf", Buffer.from("Target: 7\n")],
    ["x/../../int/boom", Buffer.from("x")],
  ]);
  assert.throws(() => readPackage(untar(evil)), /bad name/);
  const dotDotSlash = makeTar([["././update.fuf", Buffer.from("Target: 7\n")]]);
  assert.throws(() => readPackage(untar(dotDotSlash)), /unsafe folder name/);
  const parentFolder = makeTar([["../update.fuf", Buffer.from("Target: 7\n")]]);
  assert.throws(() => readPackage(untar(parentFolder)), /unsafe folder name/);
  const backslashFolder = makeTar([["a\\b/update.fuf", Buffer.from("Target: 7\n")]]);
  assert.throws(() => readPackage(untar(backslashFolder)), /unsafe folder name/);
  assert.throws(
    () =>
      readPackage([
        { name: "./update.fuf", type: "file", size: 10, data: Buffer.from("Target: 7\n") },
      ]),
    /unsafe folder name/,
  );
});

test("package reader: rejects traversal, dot, backslash, and unsafe folder or entry paths", async () => {
  const fuf = Buffer.from(
    "Filetype: Flipper firmware upgrade configuration\nVersion: 2\nTarget: 7\n",
  );

  // Crafted .tgz with ../update.fuf and ../canary.txt (parent traversal via folder)
  const parentTraversalTgz = new Uint8Array(
    zlib.gzipSync(
      makeTar([
        ["../update.fuf", fuf],
        ["../canary.txt", Buffer.from("CANARY_TRAVERSAL_TEST\n")],
      ]),
    ),
  );
  const parentEntries = untar(await gunzip(parentTraversalTgz));
  assert.throws(() => readPackage(parentEntries), /unsafe folder name/);

  // Direct ./update.fuf entry (or ././update.fuf through untar) produces folder "."
  assert.throws(
    () => readPackage([{ name: "./update.fuf", type: "file", size: fuf.length, data: fuf }]),
    /unsafe folder name/,
  );
  const doubleDotSlash = makeTar([["././update.fuf", fuf]]);
  assert.throws(() => readPackage(untar(doubleDotSlash)), /unsafe folder name/);

  // Backslash folder name such as a\..\b/update.fuf
  const backslashFolder = makeTar([
    ["a\\..\\b/update.fuf", fuf],
    ["a\\..\\b/canary.txt", Buffer.from("x")],
  ]);
  assert.throws(() => readPackage(untar(backslashFolder)), /unsafe folder name/);

  // Non-allowlisted characters in folder name
  const spaceFolder = makeTar([["bad folder/update.fuf", fuf]]);
  assert.throws(() => readPackage(untar(spaceFolder)), /unsafe folder name/);

  // Dot segments and backslashes in relative entry paths
  const dotRel = makeTar([
    ["f7-update-0.105.0/update.fuf", fuf],
    ["f7-update-0.105.0/./firmware.dfu", Buffer.from("x")],
  ]);
  assert.throws(() => readPackage(untar(dotRel)), /bad name/);

  const nestedDotRel = makeTar([
    ["f7-update-0.105.0/update.fuf", fuf],
    ["f7-update-0.105.0/sub/./firmware.dfu", Buffer.from("x")],
  ]);
  assert.throws(() => readPackage(untar(nestedDotRel)), /bad name/);

  const backslashRel = makeTar([
    ["f7-update-0.105.0/update.fuf", fuf],
    ["f7-update-0.105.0/sub\\..\\canary.txt", Buffer.from("x")],
  ]);
  assert.throws(() => readPackage(untar(backslashRel)), /bad name/);

  // Valid flat archive (update.fuf at root) and leading ./ stripped by untar() remain supported
  const flatPkg = readPackage(
    untar(
      makeTar([
        ["update.fuf", fuf],
        ["firmware.dfu", Buffer.from("fw")],
      ]),
    ),
  );
  assert.equal(flatPkg.folder, "update");
  assert.deepEqual(flatPkg.files.map((f) => f.name).sort(), ["firmware.dfu", "update.fuf"]);

  const dotSlashRootPkg = readPackage(
    untar(
      makeTar([
        ["./update.fuf", fuf],
        ["./firmware.dfu", Buffer.from("fw")],
      ]),
    ),
  );
  assert.equal(dotSlashRootPkg.folder, "update");
  assert.deepEqual(dotSlashRootPkg.files.map((f) => f.name).sort(), ["firmware.dfu", "update.fuf"]);

  const dotSlashFolderPkg = readPackage(
    untar(
      makeTar([
        ["./f7-update-0.105.0/update.fuf", fuf],
        ["./f7-update-0.105.0/firmware.dfu", Buffer.from("fw")],
      ]),
    ),
  );
  assert.equal(dotSlashFolderPkg.folder, "f7-update-0.105.0");
  assert.deepEqual(dotSlashFolderPkg.files.map((f) => f.name).sort(), [
    "firmware.dfu",
    "update.fuf",
  ]);
});

test("install: rejects unsafe package folder or file names before any RPC storage calls", async () => {
  const { flipper, session } = await connect();
  await session.start();
  const baseReceived = flipper.received.length;
  const fufData = new TextEncoder().encode("Target: 7\n");

  for (const folder of ["", ".", "..", "a/b", "a\\b", "bad folder", "../escape"]) {
    await assert.rejects(
      installPackage(session, {
        folder,
        manifest: { Target: "7" },
        files: [{ name: "update.fuf", data: fufData }],
      }),
      (err) => err instanceof InstallError && /unsafe folder name/.test(err.message),
      `expected folder ${JSON.stringify(folder)} to be rejected`,
    );
  }

  for (const name of [
    "",
    ".",
    "..",
    "../canary.txt",
    "sub/./a.bin",
    "sub\\..\\a.bin",
    "/abs.bin",
    "a//b.bin",
  ]) {
    await assert.rejects(
      installPackage(session, {
        folder: "f7-update-safe",
        manifest: { Target: "7" },
        files: [{ name, data: fufData }],
      }),
      (err) => err instanceof InstallError && /bad name/.test(err.message),
      `expected file name ${JSON.stringify(name)} to be rejected`,
    );
  }

  assert.equal(
    flipper.received.length,
    baseReceived,
    "expected no RPC calls when package paths are unsafe",
  );
  assert.equal(flipper.files.size, 0);
  assert.equal(flipper.rebooted, null);
});

test("package reader: a real release package, if one is around", async (t) => {
  const real = findRealPackage();
  if (!real) return t.skip("no package (set FLIPWARE_PACKAGE)");
  const pkg = readPackage(untar(await gunzip(fs.readFileSync(real))));
  // Compare with the system tar.
  const z = zlib.gunzipSync(fs.readFileSync(real));
  assert.ok(pkg.files.some((f) => f.name === "firmware.dfu"));
  assert.ok(pkg.files.some((f) => f.name === "update.fuf"));
  assert.equal(pkg.manifest.Target, "7");
  const total = pkg.files.reduce((n, f) => n + f.data.length, 0);
  assert.ok(total > 1e6 && total < z.length);
});

test("RPC session: start, device info, storage", async () => {
  const { session } = await connect();
  await session.start();
  const dev = await inspectDevice(session);
  assert.equal(dev.name, "Testy");
  assert.equal(dev.target, "7");
  assert.equal(dev.firmware, "Momentum mntm-012");
  assert.equal(dev.api, "87.4");
  assert.equal(dev.sdPresent, true);
  assert.equal(dev.sdFree, 2 ** 31);
  assert.deepEqual(await session.protobufVersion(), { major: 0, minor: 25 });
  assert.equal(await session.stat("/ext/nothing"), null);
  assert.equal((await session.stat("/ext")).type, "DIR");
  await session.mkdir("/ext/a");
  await session.mkdir("/ext/a"); // already there: fine
  await assert.rejects(session.mkdir("/ext/no/such"), RpcError);
});

test("RPC session: a PIN-locked Flipper (no CLI) gives NoCliError", async () => {
  const { session } = await connect({ locked: true });
  await assert.rejects(session.start(), NoCliError);
});

async function install(opts, tgz = samplePackage()) {
  const { flipper, session } = await connect(opts);
  await session.start();
  const device = await inspectDevice(session);
  const pkg = readPackage(untar(await gunzip(tgz)));
  const stages = [];
  let last = 0;
  const result = await installPackage(session, pkg, {
    onStage: (s) => stages.push(s),
    onProgress: (sent, total) => {
      assert.ok(sent >= last && sent <= total);
      last = sent;
    },
  });
  return { flipper, device, pkg, stages, result };
}

test("install: copies every file intact, checks the manifest and restarts into the updater", async () => {
  const { flipper, pkg } = await install();
  for (const f of pkg.files) {
    const got = flipper.files.get(`/ext/update/f7-update-test/${f.name}`);
    assert.ok(got, f.name + " missing");
    assert.deepEqual(Buffer.from(got), Buffer.from(f.data), f.name + " differs");
  }
  assert.equal(flipper.updateRequested, "/ext/update/f7-update-test/update.fuf");
  assert.equal(flipper.rebooted, 2); // RebootMode.UPDATE
  // Chunks: never over 512 bytes, has_next on all but the last of each file.
  const writes = flipper.received.filter((m) => m.content === "storageWriteRequest");
  const byId = new Map();
  for (const w of writes) byId.set(w.commandId, [...(byId.get(w.commandId) || []), w]);
  assert.equal(byId.size, pkg.files.length);
  for (const list of byId.values()) {
    list.forEach((w, i) => {
      assert.equal(!!w.hasNext, i < list.length - 1);
    });
  }
});

test("install: a file that arrives damaged is sent again", async () => {
  const { flipper, stages } = await install({ corruptOnce: "firmware.dfu" });
  assert.ok(stages.some((s) => /firmware\.dfu arrived damaged/.test(s)));
  assert.equal(flipper.rebooted, 2);
});

test("install: a write error stops the install before anything is flashed", async () => {
  await assert.rejects(
    install({ failWriteAt: 30000 }),
    (e) => e instanceof RpcError && e.status === "ERROR_STORAGE_INTERNAL",
  );
});

test("install: the updater refusing the package is reported, no restart", async () => {
  const { flipper, session } = await connect();
  await session.start();
  const pkg = readPackage(untar(await gunzip(samplePackage())));
  // Make the mock lose update.fuf so the updater refuses it.
  const realSet = flipper.files.set.bind(flipper.files);
  flipper.files.set = (k, v) => (k.endsWith("update.fuf") ? flipper.files : realSet(k, v));
  await assert.rejects(
    installPackage(session, pkg, { verify: false }),
    (e) =>
      e instanceof InstallError &&
      /refused the package \(manifest folder not found\)/.test(e.message) &&
      e.code === "ManifestFolderNotFound" &&
      e.staleFolder === "f7-update-test",
  );
  assert.equal(flipper.rebooted, null);
});

test("RPC session: remove deletes files and directories recursively and ignores missing paths", async () => {
  const { flipper, session } = await connect();
  await session.start();
  await session.mkdir("/ext/update");
  await session.mkdir("/ext/update/stale");
  await session.writeFile("/ext/update/stale/a.bin", new Uint8Array([1, 2, 3]));
  // Non-recursive delete of non-empty dir fails with ERROR_STORAGE_DIR_NOT_EMPTY
  await assert.rejects(
    session.remove("/ext/update/stale"),
    (e) => e instanceof RpcError && e.status === "ERROR_STORAGE_DIR_NOT_EMPTY",
  );
  // Recursive cleanup via removeUpdateFolder succeeds and removes children
  await removeUpdateFolder(session, "stale");
  assert.equal(flipper.dirs.has("/ext/update/stale"), false);
  assert.equal(flipper.files.has("/ext/update/stale/a.bin"), false);
  // Repeated cleanup ignores ERROR_STORAGE_NOT_EXIST
  await removeUpdateFolder(session, "stale");
  // Rejects path traversal, dot folders, and non-single-segment folder names
  await session.mkdir("/ext/update/keep");
  await session.writeFile("/ext/update/keep/a.bin", new Uint8Array([9]));
  for (const bad of [
    "",
    ".",
    "..",
    "...",
    "../int",
    "a/b",
    "a\\b",
    " stale",
    "stale ",
    "a\x00b",
    null,
  ]) {
    await assert.rejects(
      removeUpdateFolder(session, bad),
      InstallError,
      `expected removeUpdateFolder to reject ${JSON.stringify(bad)}`,
    );
  }
  assert.equal(flipper.dirs.has("/ext/update/keep"), true);
  assert.equal(flipper.files.has("/ext/update/keep/a.bin"), true);
  await assert.rejects(
    installPackage(session, {
      folder: ".",
      manifest: { Target: "7" },
      files: [{ name: "update.fuf", data: new Uint8Array([1]) }],
    }),
    InstallError,
  );
});

test("protobuf pre-flight: inspectDevice records version and checkFit gates below 0.6 or unknown", async () => {
  const pkg = readPackage(untar(await gunzip(samplePackage())));

  const { session: okSession } = await connect({ protobufVersion: { major: 0, minor: 6 } });
  await okSession.start();
  const okDev = await inspectDevice(okSession);
  assert.equal(okDev.protobufMajor, 0);
  assert.equal(okDev.protobufMinor, 6);
  assert.deepEqual(checkFit(okDev, pkg), []);

  const { session: oldSession } = await connect({ protobufVersion: { major: 0, minor: 5 } });
  await oldSession.start();
  const oldDev = await inspectDevice(oldSession);
  assert.equal(oldDev.protobufMajor, 0);
  assert.equal(oldDev.protobufMinor, 5);
  const oldProblems = checkFit(oldDev, pkg);
  assert.equal(oldProblems.length, 1);
  assert.match(oldProblems[0], /0\.5.*qFlipper/);

  const { session: ancientSession } = await connect({ protobufVersion: null });
  await ancientSession.start();
  const ancientDev = await inspectDevice(ancientSession);
  assert.equal(ancientDev.protobufMajor, null);
  assert.equal(ancientDev.protobufMinor, null);
  const ancientProblems = checkFit(ancientDev, pkg);
  assert.equal(ancientProblems.length, 1);
  assert.match(ancientProblems[0], /qFlipper/);

  const { session: emptySession } = await connect({ protobufVersion: "empty" });
  await emptySession.start();
  const emptyDev = await inspectDevice(emptySession);
  assert.equal(emptyDev.protobufMajor, null);
  assert.equal(emptyDev.protobufMinor, null);
  assert.match(checkFit(emptyDev, pkg)[0], /qFlipper/);

  // Transient RPC errors (e.g. ERROR_BUSY = 4) propagate instead of being misreported as firmware too old.
  const { session: busySession } = await connect({ protobufVersion: 4 });
  await busySession.start();
  await assert.rejects(
    inspectDevice(busySession),
    (e) => e instanceof RpcError && e.status === "ERROR_BUSY",
  );
});

test("error descriptions map UPDATE_RESULT and STATUS codes to plain sentences", () => {
  assert.equal(
    describeUpdateResult("TargetMismatch"),
    "package is for a different hardware target",
  );
  assert.equal(describeUpdateResult("IntFull"), "internal storage is full");
  assert.equal(
    describeStatus("ERROR_STORAGE_NOT_READY"),
    "the SD card is not ready or was removed",
  );
  assert.equal(describeStatus("ERROR_STORAGE_INTERNAL"), "an SD card read/write error occurred");
});

test("fit check: target, card and room", async () => {
  const pkg = readPackage(untar(await gunzip(samplePackage())));
  assert.deepEqual(checkFit({ target: "7", sdPresent: true, sdFree: 2 ** 31 }, pkg), []);
  assert.match(checkFit({ target: "18", sdPresent: true, sdFree: 2 ** 31 }, pkg)[0], /f7.*f18/);
  assert.match(checkFit({ target: "7", sdPresent: false, sdFree: 0 }, pkg)[0], /no SD card/);
  assert.match(checkFit({ target: "7", sdPresent: true, sdFree: 1000 }, pkg)[0], /free/);
});

test("diagnostics: healthy device reports power, radio, SD, internal storage, and databases", async () => {
  const { session } = await connect();
  await session.start();
  const dev = await inspectDevice(session);
  assert.equal(dev.firmwareBuildDate, "2026-11-18");
  assert.equal(dev.batteryLevel, 85);
  assert.equal(dev.chargeState, "discharging");
  assert.equal(dev.radioAlive, true);
  assert.equal(dev.radioVersion, "1.20.0");
  assert.equal(dev.radioStackType, "BLE Full");
  assert.equal(dev.sdPresent, true);
  assert.equal(dev.sdTotal, 2 ** 34);
  assert.equal(dev.sdFree, 2 ** 31);
  assert.equal(dev.intPresent, true);
  assert.equal(dev.intTotal, 256 * 1024);
  assert.equal(dev.intFree, 128 * 1024);
  assert.equal(dev.databasesPresent, true);

  const files = await session.listOrEmpty("/ext");
  assert.deepEqual(
    files.map((f) => [f.type, f.name]),
    [
      ["DIR", "apps"],
      ["FILE", "Manifest"],
      ["DIR", "subghz"],
    ],
  );
  assert.deepEqual(await session.listOrEmpty("/ext/does-not-exist"), []);
});

test("fit check: blocks battery below 50% and allows 50% or unavailable", async () => {
  const pkg = readPackage(untar(await gunzip(samplePackage())));
  assert.deepEqual(
    checkFit({ target: "7", sdPresent: true, sdFree: 2 ** 31, batteryLevel: 50 }, pkg),
    [],
  );
  assert.deepEqual(
    checkFit({ target: "7", sdPresent: true, sdFree: 2 ** 31, batteryLevel: null }, pkg),
    [],
  );
  const low = checkFit({ target: "7", sdPresent: true, sdFree: 2 ** 31, batteryLevel: 49 }, pkg);
  assert.equal(low.length, 1);
  assert.match(low[0], /Battery is at 49%\. Charge the Flipper to at least 50% before updating\./);
  const lowNoPkg = checkFit(
    { target: "7", sdPresent: true, sdFree: 2 ** 31, batteryLevel: 0 },
    null,
  );
  assert.match(lowNoPkg[0], /Battery is at 0%/);
});

test("diagnostics: corrupt radio, missing Manifest, no SD, and ERROR_NOT_IMPLEMENTED fallbacks", async () => {
  {
    const { session } = await connect({ radioAlive: false, extFiles: [{ type: 1, name: "apps" }] });
    await session.start();
    const dev = await inspectDevice(session);
    assert.equal(dev.radioAlive, false);
    assert.equal(dev.radioVersion, "");
    assert.equal(dev.databasesPresent, false);
  }
  {
    const { session } = await connect({ sd: false });
    await session.start();
    const dev = await inspectDevice(session);
    assert.equal(dev.sdPresent, false);
    assert.equal(dev.intPresent, true);
    assert.equal(dev.databasesPresent, null);
    assert.deepEqual(await session.listOrEmpty("/ext"), []);
  }
  {
    const { session } = await connect({ powerInfoNotImplemented: true, radioAlive: null });
    await session.start();
    const dev = await inspectDevice(session);
    assert.equal(dev.batteryLevel, null);
    assert.equal(dev.chargeState, "");
    assert.equal(dev.radioAlive, null);
    assert.deepEqual(checkFit(dev, null), []);
  }
});

test("install: dispatches session.md5 before md5Async completes", async () => {
  const { flipper, session } = await connect();
  await session.start();
  const large = new Uint8Array(2 * 1024 * 1024);
  for (let i = 0; i < large.length; i += 4096) large[i] = (i >>> 12) & 255;
  const pkg = {
    folder: "f7-update-concurrent",
    manifest: { Target: "7" },
    files: [
      { name: "firmware.dfu", data: large },
      { name: "update.fuf", data: new TextEncoder().encode("Target: 7\n") },
    ],
  };

  let checkingStartedAt = 0;
  let microtaskRan = false;
  let dispatchedBeforeMicrotask = false;
  let dispatchDelayMs = Infinity;
  const realMd5 = session.md5.bind(session);
  session.md5 = (p) => {
    if (p.endsWith("/firmware.dfu")) {
      dispatchedBeforeMicrotask = !microtaskRan;
      dispatchDelayMs = performance.now() - checkingStartedAt;
    }
    return realMd5(p);
  };

  await installPackage(session, pkg, {
    onStage: (s) => {
      if (s === "Checking firmware.dfu") {
        checkingStartedAt = performance.now();
        microtaskRan = false;
        queueMicrotask(() => {
          microtaskRan = true;
        });
      }
    },
  });

  assert.equal(
    dispatchedBeforeMicrotask,
    true,
    "expected session.md5 to dispatch synchronously before awaiting md5Async",
  );
  assert.ok(
    dispatchDelayMs < 15,
    `expected session.md5 to dispatch immediately (< 15 ms), got ${dispatchDelayMs.toFixed(2)} ms`,
  );
  assert.equal(flipper.rebooted, 2);
});

test("install: corrupted file retry caches host digest and keeps f.data intact", async () => {
  const { flipper, session } = await connect();
  await session.start();
  const fwData = new Uint8Array(512 * 1024);
  for (let i = 0; i < fwData.length; i += 257) fwData[i] = i & 255;
  const snapshot = Uint8Array.from(fwData);
  const originalBuffer = fwData.buffer;
  const expectedDigest = createHash("md5").update(fwData).digest("hex");

  const pkg = {
    folder: "f7-update-retry-cache",
    manifest: { Target: "7" },
    files: [
      { name: "firmware.dfu", data: fwData },
      { name: "update.fuf", data: new TextEncoder().encode("Target: 7\n") },
    ],
  };

  let fwMd5Calls = 0;
  let retryTimerFired = false;
  let timerFiredBeforeNextFile = null;
  let retryTimer = null;
  const realMd5 = session.md5.bind(session);
  session.md5 = (p) => {
    if (p.endsWith("/firmware.dfu")) {
      fwMd5Calls++;
      if (fwMd5Calls === 1) return Promise.resolve("0".repeat(32));
      retryTimer = setTimeout(() => {
        retryTimerFired = true;
      }, 0);
      return Promise.resolve(expectedDigest);
    }
    return realMd5(p);
  };

  const stages = [];
  try {
    await installPackage(session, pkg, {
      onStage: (s) => {
        stages.push(s);
        if (s === "Copying update.fuf") {
          timerFiredBeforeNextFile = retryTimerFired;
          clearTimeout(retryTimer);
        }
      },
    });
  } finally {
    clearTimeout(retryTimer);
  }

  assert.equal(fwMd5Calls, 2);
  assert.ok(stages.some((s) => /firmware\.dfu arrived damaged/.test(s)));
  assert.equal(
    timerFiredBeforeNextFile,
    false,
    "expected retry to reuse cached host MD5 without rehashing f.data",
  );
  assert.equal(fwData.buffer, originalBuffer);
  assert.equal(fwData.byteLength, snapshot.length);
  assert.deepEqual(Buffer.from(fwData), Buffer.from(snapshot));
  assert.equal(flipper.rebooted, 2);
});

test("install: device md5 error aborts host md5 and surfaces original error without unhandled rejections", async () => {
  const unhandled = [];
  const onUnhandled = (reason) => unhandled.push(reason);
  process.on("unhandledRejection", onUnhandled);
  try {
    const { flipper, session } = await connect();
    await session.start();
    const large = new Uint8Array(4 * 1024 * 1024);
    const pkg = {
      folder: "f7-update-md5-fail",
      manifest: { Target: "7" },
      files: [
        { name: "firmware.dfu", data: large },
        { name: "update.fuf", data: new TextEncoder().encode("Target: 7\n") },
      ],
    };

    const rpcErr = new RpcError("storageMd5sumRequest", 11);
    session.md5 = () =>
      new Promise((_, reject) => {
        setTimeout(() => reject(rpcErr), 0);
      });

    await assert.rejects(installPackage(session, pkg), (err) => err === rpcErr);
    assert.equal(flipper.rebooted, null);

    // Give any stray timers/promises a turn to settle.
    await new Promise((r) => setTimeout(r, 20));
    assert.deepEqual(unhandled, []);
  } finally {
    process.off("unhandledRejection", onUnhandled);
  }
});

test("install: a real release package, if one is around", async (t) => {
  const real = findRealPackage();
  if (!real) return t.skip("no package (set FLIPWARE_PACKAGE)");
  const { flipper, pkg } = await install({ chunkOut: 64 }, fs.readFileSync(real));
  for (const f of pkg.files) {
    const got = flipper.files.get(`/ext/update/${pkg.folder}/${f.name}`);
    assert.equal(
      createHash("sha256").update(got).digest("hex"),
      createHash("sha256").update(f.data).digest("hex"),
      f.name,
    );
  }
  assert.equal(flipper.rebooted, 2);
});

test("RPC session: screen stream start, unsolicited frame dispatch, and stop", async () => {
  const { flipper, session } = await connect({ initialFrame: false });
  await session.start();
  const frames = [];
  const off = session.onScreenFrame((f) => frames.push(f));

  await session.startScreenStream();
  assert.equal(flipper.streaming, true);

  const raw = new Uint8Array(1024);
  raw[0] = 0b00000001; // (x=0, y=0)
  raw[127] = 0b00000010; // (x=127, y=1)
  flipper.sendScreenFrame(raw, SCREEN_ORIENTATION.VERTICAL);

  // An intervening RPC request still gets its own reply while unsolicited frames arrive.
  await session.ping();
  assert.equal(frames.length, 1);
  assert.equal(frames[0].orientation, SCREEN_ORIENTATION.VERTICAL);
  assert.deepEqual(Array.from(frames[0].data.subarray(0, 128)), Array.from(raw.subarray(0, 128)));

  off();
  await session.stopScreenStream();
  assert.equal(flipper.streaming, false);
  const types = flipper.received.map((m) => m.content);
  assert.ok(types.includes("guiStartScreenStreamRequest"));
  assert.ok(types.includes("guiStopScreenStreamRequest"));
});

test("screen renderer: decodes all four Flipper orientations to exact pixel coordinates", () => {
  // Put a single lit pixel at raw (x=2, y=1).
  const raw = new Uint8Array(1024);
  raw[2] = 1 << 1;

  const pixelAlpha = (img, x, y) => img.rgba[(y * img.width + x) * 4 + 3];

  const h = decodeFrameToRgba(raw, SCREEN_ORIENTATION.HORIZONTAL);
  assert.equal(h.width, 128);
  assert.equal(h.height, 64);
  assert.equal(pixelAlpha(h, 2, 1), 255);
  assert.equal(pixelAlpha(h, 0, 0), 0);

  const hf = decodeFrameToRgba(raw, SCREEN_ORIENTATION.HORIZONTAL_FLIP);
  assert.equal(hf.width, 128);
  assert.equal(hf.height, 64);
  assert.equal(pixelAlpha(hf, 125, 62), 255);
  assert.equal(pixelAlpha(hf, 2, 1), 0);

  const v = decodeFrameToRgba(raw, SCREEN_ORIENTATION.VERTICAL);
  assert.equal(v.width, 64);
  assert.equal(v.height, 128);
  assert.equal(pixelAlpha(v, 62, 2), 255);
  assert.equal(pixelAlpha(v, 2, 1), 0);

  const vf = decodeFrameToRgba(raw, SCREEN_ORIENTATION.VERTICAL_FLIP);
  assert.equal(vf.width, 64);
  assert.equal(vf.height, 128);
  assert.equal(pixelAlpha(vf, 1, 125), 255);
  assert.equal(pixelAlpha(vf, 2, 1), 0);
});

test("screen renderer: reuses cached ImageData per canvas and reallocates on orientation change or clearScreen", () => {
  const created = [];
  const drawn = [];
  let cleared = 0;
  // Return a fresh 2D context object on every getContext("2d") call (like jsdom mocks).
  const canvas = {
    width: 0,
    height: 0,
    dataset: {},
    getContext(kind) {
      if (kind !== "2d") return null;
      return {
        createImageData(w, h) {
          const img = { width: w, height: h, data: new Uint8ClampedArray(w * h * 4) };
          created.push(img);
          return img;
        },
        putImageData(img, x, y) {
          drawn.push({ img, x, y });
        },
        clearRect() {
          cleared++;
        },
      };
    },
  };

  // Invalid / short frame returns false without allocating.
  assert.equal(renderScreenFrame(canvas, new Uint8Array(10), SCREEN_ORIENTATION.HORIZONTAL), false);
  assert.equal(created.length, 0);

  const frameA = new Uint8Array(1024);
  frameA[0] = 1; // (x=0, y=0)
  const frameB = new Uint8Array(1024);
  frameB[1] = 1; // (x=1, y=0)

  // First horizontal draw allocates once.
  assert.equal(renderScreenFrame(canvas, frameA, SCREEN_ORIENTATION.HORIZONTAL), true);
  assert.equal(created.length, 1);
  assert.equal(drawn[0].img, created[0]);
  assert.equal(created[0].data[3], 255);

  // Subsequent horizontal draws (including HORIZONTAL_FLIP) reuse the same ImageData and clear prior pixels.
  assert.equal(renderScreenFrame(canvas, frameB, SCREEN_ORIENTATION.HORIZONTAL), true);
  assert.equal(created.length, 1);
  assert.equal(drawn[1].img, created[0]);
  assert.equal(created[0].data[3], 0, "stale pixel at (0,0) must be cleared");
  assert.equal(created[0].data[7], 255, "new pixel at (1,0) must be lit");

  assert.equal(renderScreenFrame(canvas, frameA, SCREEN_ORIENTATION.HORIZONTAL_FLIP), true);
  assert.equal(created.length, 1);
  assert.equal(drawn[2].img, created[0]);

  // Switching to vertical (64x128) reallocates ImageData; VERTICAL_FLIP reuses it.
  assert.equal(renderScreenFrame(canvas, frameA, SCREEN_ORIENTATION.VERTICAL), true);
  assert.equal(created.length, 2);
  assert.equal(created[1].width, 64);
  assert.equal(created[1].height, 128);
  assert.equal(drawn[3].img, created[1]);

  assert.equal(renderScreenFrame(canvas, frameB, SCREEN_ORIENTATION.VERTICAL_FLIP), true);
  assert.equal(created.length, 2);
  assert.equal(drawn[4].img, created[1]);

  // Switching back to horizontal (128x64) reallocates.
  assert.equal(renderScreenFrame(canvas, frameA, SCREEN_ORIENTATION.HORIZONTAL), true);
  assert.equal(created.length, 3);
  assert.equal(drawn[5].img, created[2]);

  // clearScreen evicts the cache so the next render allocates a fresh buffer.
  clearScreen(canvas);
  assert.equal(cleared, 1);
  assert.equal(renderScreenFrame(canvas, frameA, SCREEN_ORIENTATION.HORIZONTAL), true);
  assert.equal(created.length, 4);
  assert.notEqual(created[3], created[2]);
});

test("RPC session: sendInputEvent encodes guiSendInputEventRequest against gui.proto", async () => {
  const { flipper, session } = await connect({ initialFrame: false });
  await session.start();
  await session.sendInputEvent("OK", INPUT_TYPE.PRESS);
  await session.sendInputEvent(INPUT_KEY.OK, "SHORT");
  await session.sendInputEvent("OK", "RELEASE");
  await session.sendInputEvent("BACK", INPUT_TYPE.PRESS);
  assert.deepEqual(flipper.inputEvents, [
    { key: INPUT_KEY.OK, type: INPUT_TYPE.PRESS },
    { key: INPUT_KEY.OK, type: INPUT_TYPE.SHORT },
    { key: INPUT_KEY.OK, type: INPUT_TYPE.RELEASE },
    { key: INPUT_KEY.BACK, type: INPUT_TYPE.PRESS },
  ]);
  await assert.rejects(session.sendInputEvent("NOPE", INPUT_TYPE.PRESS), /Unknown input key/);
  await assert.rejects(session.sendInputEvent("OK", "NOPE"), /Unknown input type/);
});
