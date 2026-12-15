// Unit tests for storage RPC methods (list, readFile, delete, rename,
// backupCreate, backupRestore), protobuf encoding/decoding against the
// firmware .proto files, and tar/gzip/createTgz archive creation.
import { test } from "node:test";
import assert from "node:assert/strict";
import { createHash } from "node:crypto";

import { MockFlipper, loadProto } from "./mock-flipper.mjs";
import { RpcSession, RpcError } from "../public/js/flipper/rpc.js";
import { tar, untar, gzip, gunzip, createTgz } from "../public/js/flipper/tar.js";

async function connect(opts) {
  const root = await loadProto();
  const flipper = new MockFlipper(root, { extFiles: null, ...opts });
  const session = new RpcSession(flipper, { timeout: 3000 });
  await session.start();
  return { flipper, session };
}

test("tar + gzip + createTgz round-trip cleanly with gunzip + untar (including long paths and empty files)", async () => {
  const longDir = "a".repeat(60) + "/" + "b".repeat(60);
  const longFile = `${longDir}/deep_${"c".repeat(40)}.sub`;
  const payload = new Uint8Array(2049).map((_, i) => (i * 37) & 255);
  const entries = [
    { name: "subghz", type: "dir" },
    { name: "subghz/empty.txt", type: "file", data: new Uint8Array(0) },
    { name: "subghz/gate.sub", type: "file", data: payload },
    { name: longDir, type: "dir" },
    { name: longFile, type: "file", data: new TextEncoder().encode("Filetype: Flipper SubGhz Key File\n") },
  ];

  const tgz = await createTgz(entries);
  assert.equal(tgz[0], 0x1f, "gzip magic byte 0");
  assert.equal(tgz[1], 0x8b, "gzip magic byte 1");

  const unpacked = untar(await gunzip(tgz));
  assert.equal(unpacked.length, entries.length);
  assert.equal(unpacked[0].type, "dir");
  assert.equal(unpacked[0].name, "subghz");
  assert.equal(unpacked[1].name, "subghz/empty.txt");
  assert.equal(unpacked[1].size, 0);
  assert.equal(unpacked[2].name, "subghz/gate.sub");
  assert.deepEqual(Buffer.from(unpacked[2].data), Buffer.from(payload));
  assert.equal(unpacked[3].type, "dir");
  assert.equal(unpacked[3].name, longDir);
  assert.equal(unpacked[4].name, longFile);
  assert.equal(new TextDecoder().decode(unpacked[4].data), "Filetype: Flipper SubGhz Key File\n");

  // Also test raw tar + gzip individually
  const rawTar = tar([{ name: "note.txt", type: "file", data: new TextEncoder().encode("hello") }]);
  const gz = await gzip(rawTar);
  const out = untar(await gunzip(gz));
  assert.equal(out.length, 1);
  assert.equal(out[0].name, "note.txt");
  assert.equal(new TextDecoder().decode(out[0].data), "hello");
});

test("RPC list: supports empty directories, multi-part hasNext pagination, and includeMd5", async () => {
  const { flipper, session } = await connect();

  // Empty /ext initially
  assert.deepEqual(await session.list("/ext"), []);

  // Populate 6 items so MockFlipper (PAGE=4) splits across multiple hasNext responses
  flipper.dirs.add("/ext/subghz");
  flipper.dirs.add("/ext/nfc");
  for (let i = 1; i <= 4; i++) {
    flipper.files.set(`/ext/file${i}.txt`, new TextEncoder().encode(`content-${i}`));
  }

  const items = await session.list("/ext", { includeMd5: true });
  assert.equal(items.length, 6);
  const byName = new Map(items.map((x) => [x.name, x]));
  assert.equal(byName.get("subghz").type, "DIR");
  assert.equal(byName.get("nfc").type, "DIR");
  assert.equal(byName.get("file1.txt").type, "FILE");
  assert.equal(byName.get("file1.txt").size, 9);
  assert.equal(byName.get("file1.txt").md5sum, createHash("md5").update("content-1").digest("hex"));

  await assert.rejects(session.list("/ext/does-not-exist"), (e) => e instanceof RpcError && e.status === "ERROR_STORAGE_NOT_EXIST");
});

test("RPC readFile: reads multi-chunk (>512 B) files, 0-byte files, and reports progress", async () => {
  const { flipper, session } = await connect();
  const big = new Uint8Array(2500).map((_, i) => (i * 13 + 7) & 255);
  flipper.files.set("/ext/big.bin", big);
  flipper.files.set("/ext/zero.bin", new Uint8Array(0));

  const progress = [];
  const gotBig = await session.readFile("/ext/big.bin", (n) => progress.push(n));
  assert.deepEqual(Buffer.from(gotBig), Buffer.from(big));
  assert.ok(progress.length >= 5, "expected multiple 512-byte chunk callbacks");
  assert.equal(progress[progress.length - 1], big.length);

  const gotZero = await session.readFile("/ext/zero.bin");
  assert.equal(gotZero.length, 0);

  await assert.rejects(session.readFile("/ext/missing.bin"), (e) => e instanceof RpcError && e.status === "ERROR_STORAGE_NOT_EXIST");
});

test("RPC rename: renames files and folders with children, and rejects non-ASCII names", async () => {
  const { flipper, session } = await connect();
  flipper.dirs.add("/ext/subghz");
  flipper.files.set("/ext/subghz/a.sub", new TextEncoder().encode("alpha"));

  await session.rename("/ext/subghz/a.sub", "/ext/subghz/b.sub");
  assert.equal(flipper.files.has("/ext/subghz/a.sub"), false);
  assert.equal(new TextDecoder().decode(flipper.files.get("/ext/subghz/b.sub")), "alpha");

  await session.rename("/ext/subghz", "/ext/radio");
  assert.equal(flipper.dirs.has("/ext/subghz"), false);
  assert.equal(flipper.dirs.has("/ext/radio"), true);
  assert.equal(flipper.files.has("/ext/radio/b.sub"), true);

  await assert.rejects(
    session.rename("/ext/radio/b.sub", "/ext/radio/caf\u00e9.sub"),
    (e) => e instanceof RpcError && e.status === "ERROR_STORAGE_INVALID_NAME",
  );
});

test("RPC delete: deletes files, refuses non-empty dir without recursive, deletes recursively when requested", async () => {
  const { flipper, session } = await connect();
  flipper.dirs.add("/ext/folder");
  flipper.files.set("/ext/folder/inside.txt", new TextEncoder().encode("hi"));
  flipper.files.set("/ext/single.txt", new TextEncoder().encode("one"));

  await session.delete("/ext/single.txt", false);
  assert.equal(flipper.files.has("/ext/single.txt"), false);

  await assert.rejects(
    session.delete("/ext/folder", false),
    (e) => e instanceof RpcError && e.status === "ERROR_STORAGE_DIR_NOT_EMPTY",
  );
  assert.equal(flipper.dirs.has("/ext/folder"), true);

  await session.delete("/ext/folder", true);
  assert.equal(flipper.dirs.has("/ext/folder"), false);
  assert.equal(flipper.files.has("/ext/folder/inside.txt"), false);
});

test("RPC backupCreate and backupRestore: round-trip /int files via archive on /ext", async () => {
  const { flipper, session } = await connect();
  flipper.files.set("/int/.bt.settings", new TextEncoder().encode("bt-config-v1"));
  flipper.dirs.add("/int/custom");
  flipper.files.set("/int/custom/key.txt", new TextEncoder().encode("secret-key"));

  await session.backupCreate("/ext/.int-backup.tar");
  assert.equal(flipper.files.has("/ext/.int-backup.tar"), true);

  // Wipe /int files, then restore from backup archive
  flipper.files.delete("/int/.bt.settings");
  flipper.files.delete("/int/custom/key.txt");
  flipper.dirs.delete("/int/custom");

  await session.backupRestore("/ext/.int-backup.tar");
  assert.equal(new TextDecoder().decode(flipper.files.get("/int/.bt.settings")), "bt-config-v1");
  assert.equal(new TextDecoder().decode(flipper.files.get("/int/custom/key.txt")), "secret-key");
});

test("RPC appStart: encodes PB_App.StartRequest against flipper.proto and surfaces app errors", async () => {
  const { flipper, session } = await connect();
  await session.appStart("/ext/apps/Sub-GHz/subghz_remote.fap", "arg1");
  assert.deepEqual(flipper.startedApps, [
    { name: "/ext/apps/Sub-GHz/subghz_remote.fap", args: "arg1" },
  ]);

  const locked = await connect({ appStartError: "ERROR_APP_SYSTEM_LOCKED" });
  await assert.rejects(
    locked.session.appStart("/ext/apps/Sub-GHz/subghz_remote.fap"),
    (e) => e instanceof RpcError && e.status === "ERROR_APP_SYSTEM_LOCKED",
  );

  const cantStart = await connect({ appStartError: "ERROR_APP_CANT_START" });
  await assert.rejects(
    cantStart.session.appStart("/ext/apps/Tools/broken.fap"),
    (e) => e instanceof RpcError && e.status === "ERROR_APP_CANT_START",
  );
});

