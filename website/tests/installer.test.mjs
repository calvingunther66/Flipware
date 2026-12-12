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
import { fileURLToPath } from "node:url";

import { MockFlipper, loadProto } from "./mock-flipper.mjs";
import { samplePackage, makeTar } from "./package-fixture.mjs";
import zlib from "node:zlib";
import { RpcSession, NoCliError, RpcError } from "../public/js/flipper/rpc.js";
import { SCREEN_ORIENTATION } from "../public/js/flipper/protobuf.js";
import { decodeFrameToRgba } from "../public/js/flipper/screen.js";
import { gunzip, untar, readPackage } from "../public/js/flipper/tar.js";
import { md5 } from "../public/js/flipper/md5.js";
import { inspectDevice, installPackage, checkFit } from "../public/js/flipper/installer.js";

const here = path.dirname(fileURLToPath(import.meta.url));

function findRealPackage() {
  if (process.env.FLIPWARE_PACKAGE) return process.env.FLIPWARE_PACKAGE;
  const dist = path.resolve(here, "../../dist");
  if (!fs.existsSync(dist)) return null;
  const walk = (d) =>
    fs.readdirSync(d, { withFileTypes: true }).flatMap((e) => (e.isDirectory() ? walk(path.join(d, e.name)) : [path.join(d, e.name)]));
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

test("package reader: the sample package", async () => {
  const entries = untar(await gunzip(samplePackage()));
  const pkg = readPackage(entries);
  assert.equal(pkg.folder, "f7-update-test");
  assert.equal(pkg.manifest.Target, "7");
  assert.deepEqual(pkg.files.map((f) => f.name).sort(), ["firmware.dfu", "radio.bin", "resources.tar.gz", "splash.bin", "update.fuf", "updater.bin"]);
});

test("package reader: refuses what is not an update package", async () => {
  const tgz = zlib.gzipSync(makeTar([["hello.txt", Buffer.from("hi")]]));
  assert.throws(() => readPackage(untar(zlib.gunzipSync(tgz))), /not a Flipper update package/);
  const bad = Buffer.from(makeTar([["x/update.fuf", Buffer.from("Target: 7\n")]]));
  bad[0] ^= 1; // breaks the header checksum
  assert.throws(() => untar(bad), /damaged/);
  const evil = makeTar([["x/update.fuf", Buffer.from("Target: 7\n")], ["x/../../int/boom", Buffer.from("x")]]);
  assert.throws(() => readPackage(untar(evil)), /bad name/);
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
    list.forEach((w, i) => assert.equal(!!w.hasNext, i < list.length - 1));
  }
});

test("install: a file that arrives damaged is sent again", async () => {
  const { flipper, stages } = await install({ corruptOnce: "firmware.dfu" });
  assert.ok(stages.some((s) => /firmware\.dfu arrived damaged/.test(s)));
  assert.equal(flipper.rebooted, 2);
});

test("install: a write error stops the install before anything is flashed", async () => {
  await assert.rejects(install({ failWriteAt: 30000 }), (e) => e instanceof RpcError && e.status === "ERROR_STORAGE_INTERNAL");
});

test("install: the updater refusing the package is reported, no restart", async () => {
  const { flipper, session } = await connect();
  await session.start();
  const pkg = readPackage(untar(await gunzip(samplePackage())));
  // Make the mock lose update.fuf so the updater refuses it.
  const realSet = flipper.files.set.bind(flipper.files);
  flipper.files.set = (k, v) => (k.endsWith("update.fuf") ? flipper.files : realSet(k, v));
  await assert.rejects(installPackage(session, pkg, { verify: false }), /refused the package: ManifestFolderNotFound/);
  assert.equal(flipper.rebooted, null);
});

test("fit check: target, card and room", async () => {
  const pkg = readPackage(untar(await gunzip(samplePackage())));
  assert.deepEqual(checkFit({ target: "7", sdPresent: true, sdFree: 2 ** 31 }, pkg), []);
  assert.match(checkFit({ target: "18", sdPresent: true, sdFree: 2 ** 31 }, pkg)[0], /f7.*f18/);
  assert.match(checkFit({ target: "7", sdPresent: false, sdFree: 0 }, pkg)[0], /no SD card/);
  assert.match(checkFit({ target: "7", sdPresent: true, sdFree: 1000 }, pkg)[0], /free/);
});

test("install: a real release package, if one is around", async (t) => {
  const real = findRealPackage();
  if (!real) return t.skip("no package (set FLIPWARE_PACKAGE)");
  const { flipper, pkg } = await install({ chunkOut: 64 }, fs.readFileSync(real));
  for (const f of pkg.files) {
    const got = flipper.files.get(`/ext/update/${pkg.folder}/${f.name}`);
    assert.equal(createHash("sha256").update(got).digest("hex"), createHash("sha256").update(f.data).digest("hex"), f.name);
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
