// Unit tests for storage RPC extensions (listDir, readFile, deletePath,
// tarExtract) against MockFlipper (.proto-validated) and the page-agnostic
// asset packs manager (js/flipper/packs.js).
import { test } from "node:test";
import assert from "node:assert/strict";
import { createHash } from "node:crypto";

import { MockFlipper, loadProto } from "./mock-flipper.mjs";
import { RpcSession, RpcError } from "../public/js/flipper/rpc.js";
import {
  PACKS_DIR,
  MANIFESTS_DIR,
  TMP_DIR,
  PackError,
  PackQueue,
  isAbortError,
  supportsTarExtract,
  readInstalledManifests,
  getPackStatus,
  installPack,
  removePack,
  sortPacks,
  filterPacks,
} from "../public/js/flipper/packs.js";

const enc = new TextEncoder();
const dec = new TextDecoder();
const sha = (buf) => createHash("sha256").update(buf).digest("hex");

async function connect(opts = {}) {
  const root = await loadProto();
  const flipper = new MockFlipper(root, opts);
  const session = new RpcSession(flipper, { timeout: 3000 });
  await session.start();
  return { flipper, session };
}

test("RPC storage methods: listDir, readFile, deletePath, tarExtract match .proto", async () => {
  const { flipper, session } = await connect();

  // Missing dir -> null
  assert.equal(await session.listDir("/ext/nope"), null);

  await session.mkdir("/ext/demo");
  await session.mkdir("/ext/demo/sub");
  const big = new Uint8Array(1200);
  for (let i = 0; i < big.length; i++) big[i] = i & 255;
  await session.writeFile("/ext/demo/big.bin", big);
  await session.writeFile("/ext/demo/a.txt", enc.encode("hello"));
  await session.writeFile("/ext/demo/b.txt", enc.encode("world"));

  // listDir across multiple has_next chunks (MockFlipper sends 2 entries per response)
  const list = await session.listDir("/ext/demo", { includeMd5: true });
  assert.equal(list.length, 4);
  const names = list.map((e) => e.name).sort();
  assert.deepEqual(names, ["a.txt", "b.txt", "big.bin", "sub"]);
  const sub = list.find((e) => e.name === "sub");
  assert.equal(sub.type, "DIR");
  const aEntry = list.find((e) => e.name === "a.txt");
  assert.equal(aEntry.type, "FILE");
  assert.equal(aEntry.size, 5);
  assert.equal(aEntry.md5sum.length, 32);

  // readFile across multiple 512-byte chunks
  const readBack = await session.readFile("/ext/demo/big.bin");
  assert.deepEqual(Buffer.from(readBack), Buffer.from(big));

  // tarExtract & rename
  await session.tarExtract("/ext/demo/big.bin", "/ext/demo/sub");
  assert.deepEqual(flipper.extracted, [{ tarPath: "/ext/demo/big.bin", outPath: "/ext/demo/sub" }]);
  await session.rename("/ext/demo/a.txt", "/ext/demo/a-renamed.txt");
  assert.equal(await session.stat("/ext/demo/a.txt"), null);
  assert.ok(await session.stat("/ext/demo/a-renamed.txt"));

  // non-recursive delete of non-empty dir fails with ERROR_STORAGE_DIR_NOT_EMPTY
  await assert.rejects(
    session.deletePath("/ext/demo"),
    (e) => e instanceof RpcError && e.status === "ERROR_STORAGE_DIR_NOT_EMPTY",
  );

  // recursive delete removes dir and children
  await session.deletePath("/ext/demo", { recursive: true });
  assert.equal(await session.stat("/ext/demo"), null);
  assert.equal(flipper.files.has("/ext/demo/big.bin"), false);

  // deleting missing path is a no-op
  await session.deletePath("/ext/already-gone");
});

test("supportsTarExtract gates on protobuf >= 0.23", () => {
  assert.equal(supportsTarExtract(null), false);
  assert.equal(supportsTarExtract({ major: 0, minor: 22 }), false);
  assert.equal(supportsTarExtract({ major: 0, minor: 23 }), true);
  assert.equal(supportsTarExtract({ major: 0, minor: 25 }), true);
  assert.equal(supportsTarExtract({ major: 1, minor: 0 }), true);
});

test("readInstalledManifests parses Momentum-compatible .pack files and ignores corrupt ones", async () => {
  const { flipper, session } = await connect();
  // No manifests dir yet
  assert.equal((await readInstalledManifests(session)).size, 0);

  flipper.dirs.add(PACKS_DIR);
  flipper.dirs.add(MANIFESTS_DIR);
  flipper.files.set(
    `${MANIFESTS_DIR}/sfw-pack.pack`,
    enc.encode(JSON.stringify({ sha256: "AA".repeat(32), folders: ["SFW"] })),
  );
  flipper.files.set(`${MANIFESTS_DIR}/broken.pack`, enc.encode("{not json"));
  flipper.files.set(`${MANIFESTS_DIR}/notes.txt`, enc.encode("ignored"));

  const installed = await readInstalledManifests(session);
  assert.equal(installed.size, 1);
  assert.deepEqual(installed.get("sfw-pack"), { sha256: "aa".repeat(32), folders: ["SFW"] });
});

test("installPack verifies SHA-256 before writing, extracts, cleans up tmp, and writes manifest", async () => {
  const archiveBytes = enc.encode("fake-tar-gz-bytes-v1");
  const archiveSha = sha(archiveBytes);
  const pack = {
    id: "retro-pack",
    name: "Retro Pack",
    files: [
      {
        url: "https://up.momentum-fw.dev/builds/asset-packs/retro-pack/download/retro-pack.tar.gz",
        type: "pack_targz",
        sha256: archiveSha,
      },
    ],
    stats: { folders: ["Retro"] },
  };

  // Mismatched checksum aborts before touching the Flipper
  {
    const { flipper, session } = await connect();
    await assert.rejects(
      installPack(session, pack, {
        fetchArchive: async () => enc.encode("tampered-bytes"),
      }),
      (e) => e instanceof PackError && /checksum mismatch/i.test(e.message),
    );
    assert.equal(flipper.files.size, 0);
    assert.equal(flipper.extracted.length, 0);
  }

  // Successful install + update + remove lifecycle
  const { flipper, session } = await connect({
    onTarExtract: ({ outPath, flipper: f }) => {
      f.dirs.add(`${outPath}/Retro`);
      f.files.set(`${outPath}/Retro/manifest.txt`, enc.encode("v1"));
    },
  });

  const manifest1 = await installPack(session, pack, {
    fetchArchive: async () => archiveBytes,
  });
  assert.deepEqual(manifest1, { sha256: archiveSha, folders: ["Retro"] });
  // Temp archive and staging dir cleaned up
  assert.equal(flipper.files.has(`${TMP_DIR}/retro-pack.tar.gz`), false);
  assert.equal(flipper.dirs.has(`${TMP_DIR}/retro-pack.stage`), false);
  assert.equal(flipper.dirs.has(`${TMP_DIR}/retro-pack.bak`), false);
  // Extraction targeted staging directory, then moved into PACKS_DIR
  assert.deepEqual(flipper.extracted, [
    { tarPath: `${TMP_DIR}/retro-pack.tar.gz`, outPath: `${TMP_DIR}/retro-pack.stage` },
  ]);
  assert.equal(flipper.dirs.has(`${PACKS_DIR}/Retro`), true);
  assert.equal(dec.decode(flipper.files.get(`${PACKS_DIR}/Retro/manifest.txt`)), "v1");
  // Manifest written in Momentum format
  const rawManifest = JSON.parse(dec.decode(flipper.files.get(`${MANIFESTS_DIR}/retro-pack.pack`)));
  assert.deepEqual(rawManifest, { sha256: archiveSha, folders: ["Retro"] });

  // Failed extract on update: old pack folders and manifest stay intact
  const archiveV2 = enc.encode("fake-tar-gz-bytes-v2");
  const shaV2 = sha(archiveV2);
  const packV2 = {
    ...pack,
    files: [{ ...pack.files[0], sha256: shaV2 }],
    stats: { folders: ["RetroV2"] },
  };
  const installedBeforeFail = await readInstalledManifests(session);
  assert.equal(getPackStatus(packV2, installedBeforeFail), "update");

  flipper.opts.tarExtractError = 11; // ERROR_STORAGE_INTERNAL
  await assert.rejects(
    installPack(session, packV2, {
      fetchArchive: async () => archiveV2,
      installedManifest: installedBeforeFail.get("retro-pack"),
    }),
    (e) => e instanceof RpcError && e.status === "ERROR_STORAGE_INTERNAL",
  );
  flipper.opts.tarExtractError = null;
  assert.equal(
    flipper.dirs.has(`${PACKS_DIR}/Retro`),
    true,
    "old pack folder must remain intact after failed extract",
  );
  assert.equal(dec.decode(flipper.files.get(`${PACKS_DIR}/Retro/manifest.txt`)), "v1");
  assert.equal(
    flipper.files.has(`${TMP_DIR}/retro-pack.tar.gz`),
    false,
    "temp archive cleaned up after failed extract",
  );
  assert.equal(
    flipper.dirs.has(`${TMP_DIR}/retro-pack.stage`),
    false,
    "staging dir cleaned up after failed extract",
  );

  // Update: old folder stays intact during extraction, then is replaced after swap
  let oldFolderExistedAtExtract = null;
  flipper.opts.onTarExtract = ({ outPath, flipper: f }) => {
    oldFolderExistedAtExtract = f.dirs.has(`${PACKS_DIR}/Retro`);
    f.dirs.add(`${outPath}/RetroV2`);
    f.files.set(`${outPath}/RetroV2/manifest.txt`, enc.encode("v2"));
  };

  const installedMap = await readInstalledManifests(session);
  assert.equal(getPackStatus(packV2, installedMap), "update");

  const manifest2 = await installPack(session, packV2, {
    fetchArchive: async () => archiveV2,
    installedManifest: installedMap.get("retro-pack"),
  });
  assert.equal(
    oldFolderExistedAtExtract,
    true,
    "old pack folder should still exist while new archive extracts",
  );
  assert.equal(
    flipper.dirs.has(`${PACKS_DIR}/Retro`),
    false,
    "old pack folder should be removed after staged swap",
  );
  assert.equal(
    flipper.dirs.has(`${PACKS_DIR}/RetroV2`),
    true,
    "new pack folder should be moved into PACKS_DIR",
  );
  assert.equal(dec.decode(flipper.files.get(`${PACKS_DIR}/RetroV2/manifest.txt`)), "v2");
  assert.deepEqual(manifest2, { sha256: shaV2, folders: ["RetroV2"] });
  assert.equal(flipper.files.has(`${TMP_DIR}/retro-pack.tar.gz`), false);
  assert.equal(flipper.dirs.has(`${TMP_DIR}/retro-pack.stage`), false);
  assert.equal(flipper.dirs.has(`${TMP_DIR}/retro-pack.bak`), false);

  // Remove: deletes folders and manifest
  await removePack(session, packV2, { installedManifest: manifest2 });
  assert.equal(flipper.dirs.has(`${PACKS_DIR}/RetroV2`), false);
  assert.equal(flipper.files.has(`${MANIFESTS_DIR}/retro-pack.pack`), false);
});

test("sortPacks supports all 5 sort modes and filterPacks filters by search and status", () => {
  const packs = [
    {
      id: "b",
      name: "Beta",
      author: "Alice",
      description: "Neon icons",
      files: [{ type: "pack_targz", url: "u", sha256: "111" }],
      stats: { updated: 200, added: 100 },
    },
    {
      id: "a",
      name: "Alpha",
      author: "Bob",
      description: "Pixel cats",
      files: [{ type: "pack_targz", url: "u", sha256: "222" }],
      stats: { updated: 300, added: 50 },
    },
    {
      id: "c",
      name: "Gamma",
      author: "Cara",
      description: "Retro fonts",
      files: [{ type: "pack_targz", url: "u", sha256: "333" }],
      stats: { updated: 100, added: 300 },
    },
  ];
  assert.deepEqual(
    sortPacks(packs, "new-updates").map((p) => p.id),
    ["a", "b", "c"],
  );
  assert.deepEqual(
    sortPacks(packs, "alphabetic").map((p) => p.id),
    ["a", "b", "c"],
  );
  assert.deepEqual(
    sortPacks(packs, "new-packs").map((p) => p.id),
    ["c", "b", "a"],
  );
  assert.deepEqual(
    sortPacks(packs, "old-updates").map((p) => p.id),
    ["c", "b", "a"],
  );
  assert.deepEqual(
    sortPacks(packs, "old-packs").map((p) => p.id),
    ["a", "b", "c"],
  );

  const installed = new Map([
    ["a", { sha256: "222", folders: ["Alpha"] }],
    ["b", { sha256: "old", folders: ["Beta"] }],
  ]);
  assert.deepEqual(
    filterPacks(packs, { filter: "installed", installedMap: installed }).map((p) => p.id),
    ["b", "a"],
  );
  assert.deepEqual(
    filterPacks(packs, { filter: "updates", installedMap: installed }).map((p) => p.id),
    ["b"],
  );
  assert.deepEqual(
    filterPacks(packs, { query: "pixel", filter: "all", installedMap: installed }).map((p) => p.id),
    ["a"],
  );
});

test("PackQueue executes jobs sequentially in FIFO order", async () => {
  const order = [];
  const q = new PackQueue();
  const p1 = q.enqueue("one", "install", async () => {
    order.push("start-1");
    await new Promise((r) => setTimeout(r, 20));
    order.push("end-1");
  });
  const p2 = q.enqueue("two", "install", async () => {
    order.push("start-2");
    order.push("end-2");
  });
  assert.equal(q.isActive("one"), true);
  assert.equal(q.isQueued("two"), true);
  await Promise.all([p1, p2]);
  assert.deepEqual(order, ["start-1", "end-1", "start-2", "end-2"]);
  assert.equal(q.busy, false);
});

test("PackQueue.cancel removes pending jobs or aborts active job and cancelAll clears the queue", async () => {
  const q = new PackQueue();
  let release1;
  let activeSignal = null;
  let ran2 = false;
  let ran3 = false;

  const p1 = q.enqueue("one", "install", async (signal) => {
    activeSignal = signal;
    await new Promise((r) => {
      release1 = r;
      signal.addEventListener("abort", r, { once: true });
    });
    if (signal.aborted) {
      const err = new Error("Cancelled");
      err.name = "AbortError";
      throw err;
    }
  });
  const p2 = q.enqueue("two", "install", async () => {
    ran2 = true;
  });
  const p3 = q.enqueue("three", "install", async () => {
    ran3 = true;
  });

  assert.equal(q.totalCount, 3);
  assert.equal(q.cancel("two"), true);
  await assert.rejects(
    () => p2,
    (err) => isAbortError(err),
  );
  assert.equal(ran2, false);
  assert.equal(q.isQueued("two"), false);
  assert.equal(q.isActive("one"), true);
  assert.equal(activeSignal.aborted, false);
  assert.equal(q.totalCount, 2);

  // cancelAll drops pending "three" and aborts active "one"
  q.cancelAll();
  assert.equal(activeSignal.aborted, true);
  assert.equal(q.isCancelling("one"), true);
  await assert.rejects(
    () => p3,
    (err) => isAbortError(err),
  );
  await assert.rejects(
    () => p1,
    (err) => isAbortError(err),
  );
  assert.equal(ran3, false);
  assert.equal(q.busy, false);
  assert.equal(q.totalCount, 0);
  release1?.();
});

test("installPack aborts during fetch or after upload and cleans up /ext/.tmp/flipware while preserving existing pack", async () => {
  const archiveBytes = enc.encode("fake-tar-gz-bytes");
  const pack = {
    id: "retro-pack",
    name: "Retro Pack",
    folders: ["Retro"],
    files: [
      { type: "pack_targz", url: "https://example.test/retro.tar.gz", sha256: sha(archiveBytes) },
    ],
  };

  // 1. Abort during fetchArchive -> zero SD writes
  const { flipper: f1, session: s1 } = await connect();
  const ac1 = new AbortController();
  await assert.rejects(
    () =>
      installPack(s1, pack, {
        signal: ac1.signal,
        fetchArchive: async (_url, _onProg, signal) => {
          ac1.abort();
          assert.equal(signal.aborted, true);
          const err = new Error("Aborted");
          err.name = "AbortError";
          throw err;
        },
      }),
    (err) => isAbortError(err),
  );
  assert.equal(f1.files.size, 0, "no files written when aborted during fetch");

  // 2. Abort right after writeFile -> temp .tar.gz cleaned up and existing pack folder untouched
  const { flipper: f2, session: s2 } = await connect();
  f2.dirs.add(PACKS_DIR);
  f2.dirs.add(`${PACKS_DIR}/Retro`);
  f2.files.set(`${PACKS_DIR}/Retro/keep.txt`, enc.encode("existing"));
  const ac2 = new AbortController();
  const origWrite = s2.writeFile.bind(s2);
  s2.writeFile = async (...args) => {
    const res = await origWrite(...args);
    ac2.abort();
    return res;
  };

  await assert.rejects(
    () =>
      installPack(s2, pack, {
        signal: ac2.signal,
        fetchArchive: async () => archiveBytes,
        installedManifest: { sha256: "old", folders: ["Retro"] },
      }),
    (err) => isAbortError(err),
  );
  assert.equal(
    f2.files.has(`${TMP_DIR}/retro-pack.tar.gz`),
    false,
    "temp archive must be deleted in finally",
  );
  assert.equal(f2.dirs.has(`${PACKS_DIR}/Retro`), true, "existing pack folder must remain intact");
  assert.equal(dec.decode(f2.files.get(`${PACKS_DIR}/Retro/keep.txt`)), "existing");
});
