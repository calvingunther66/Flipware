// Unit and MockFlipper RPC tests for website/public/js/flipper/apps.js.
import { test } from "node:test";
import assert from "node:assert/strict";
import { createHash } from "node:crypto";

import { MockFlipper, loadProto } from "./mock-flipper.mjs";
import { RpcSession, RpcError } from "../public/js/flipper/rpc.js";
import { encodeMain, MAIN } from "../public/js/flipper/protobuf.js";
import {
  APPS_DIR,
  SD_FREE_SPACE_MARGIN,
  CATEGORIES,
  AppInstallError,
  checkApiCompatibility,
  filterApps,
  sortApps,
  getAppStatus,
  scanInstalledApps,
  installApp,
  uninstallApp,
} from "../public/js/flipper/apps.js";
import { isAbortError } from "../public/js/flipper/packs.js";

const enc = new TextEncoder();
const sha256 = (buf) => createHash("sha256").update(buf).digest("hex");
const md5 = (buf) => createHash("md5").update(buf).digest("hex");

async function connectMock(opts = {}) {
  const flipper = new MockFlipper(await loadProto(), opts);
  const session = new RpcSession(flipper);
  await session.start();
  return { flipper, session };
}

test("checkApiCompatibility distinguishes match, minor warning, and major mismatch", () => {
  assert.equal(checkApiCompatibility("88.3", "88.3").level, "ok");
  assert.equal(checkApiCompatibility("88.4", "88.3").level, "ok");

  const minor = checkApiCompatibility("88.2", "88.3");
  assert.equal(minor.level, "warn");
  assert.equal(minor.compatible, true);

  const major = checkApiCompatibility("87.1", "88.3");
  assert.equal(major.level, "mismatch");
  assert.equal(major.compatible, false);
  assert.match(major.message, /87\.1/);
  assert.match(major.message, /88\.3/);
});

test("filterApps filters by category and search query", () => {
  const apps = [
    {
      id: "a",
      name: "Sub-GHz Remote",
      category: "Sub-GHz",
      description: "Custom remote",
      file: "subghz_remote.fap",
    },
    {
      id: "b",
      name: "NFC Magic",
      category: "NFC",
      description: "Write magic cards",
      file: "nfc_magic.fap",
    },
    {
      id: "c",
      name: "UART Terminal",
      category: "GPIO",
      description: "Serial terminal",
      file: "uart_terminal.fap",
    },
  ];
  assert.equal(filterApps(apps, { category: "All" }).length, 3);
  assert.deepEqual(
    filterApps(apps, { category: "NFC" }).map((a) => a.id),
    ["b"],
  );
  assert.deepEqual(
    filterApps(apps, { query: "serial" }).map((a) => a.id),
    ["c"],
  );
  assert.deepEqual(filterApps(apps, { category: "Sub-GHz", query: "magic" }).length, 0);
});

test("installApp verifies SHA-256 before writing, writes to /ext/apps/<cat>/<file>, and verifies MD5", async () => {
  const { flipper, session } = await connectMock({
    firmwareOrigin: "Flipware",
    firmwareVersion: "flpw-003",
    firmwareApiMajor: "88",
    firmwareApiMinor: "3",
  });
  const bytes = enc.encode("\x7fELF-fake-fap-binary-v1");
  const app = {
    id: "nfc_magic",
    name: "NFC Magic",
    category: "NFC",
    sd_category: "NFC",
    file: "nfc_magic.fap",
    sha256: sha256(bytes),
    md5: md5(bytes),
  };

  const stages = [];
  const res = await installApp(session, app, {
    fetchBinary: async () => bytes,
    onProgress: (p) => stages.push(p.stage),
  });

  assert.equal(res.path, `${APPS_DIR}/NFC/nfc_magic.fap`);
  assert.equal(res.md5, md5(bytes));
  assert.deepEqual(flipper.files.get(`${APPS_DIR}/NFC/nfc_magic.fap`), bytes);
  assert.ok(stages.some((s) => s.includes("SHA-256")));
  assert.ok(stages.some((s) => s.includes("MD5")));

  const installed = await scanInstalledApps(session, [app]);
  assert.ok(installed.has("nfc_magic"));
  assert.equal(installed.get("nfc_magic").md5, md5(bytes));
  await session.stop();
});

test("installApp aborts before touching the Flipper on SHA-256 mismatch", async () => {
  const { flipper, session } = await connectMock();
  const bytes = enc.encode("tampered-binary");
  const app = {
    id: "nfc_magic",
    name: "NFC Magic",
    category: "NFC",
    sd_category: "NFC",
    file: "nfc_magic.fap",
    sha256: "f".repeat(64),
  };

  await assert.rejects(
    () => installApp(session, app, { fetchBinary: async () => bytes }),
    (err) => err instanceof AppInstallError && /SHA-256 mismatch/.test(err.message),
  );
  assert.equal(flipper.files.size, 0, "Flipper SD must not be written when SHA-256 fails");
  await session.stop();
});

test("installApp deletes file and throws on Flipper MD5 mismatch", async () => {
  const targetPath = `${APPS_DIR}/GPIO/uart_terminal.fap`;
  const { flipper, session } = await connectMock({ corruptOnce: "uart_terminal.fap" });
  const bytes = enc.encode("\x7fELF-uart-terminal");
  const app = {
    id: "uart_terminal",
    name: "UART Terminal",
    category: "GPIO",
    sd_category: "GPIO",
    file: "uart_terminal.fap",
    sha256: sha256(bytes),
    md5: md5(bytes),
  };

  await assert.rejects(
    () => installApp(session, app, { fetchBinary: async () => bytes }),
    (err) => err instanceof AppInstallError && /MD5 verification failed/.test(err.message),
  );
  assert.equal(
    flipper.files.has(targetPath),
    false,
    "Corrupt .fap must be removed on MD5 mismatch",
  );
  await session.stop();
});

test("scanInstalledApps requests inline includeMd5 and avoids storageMd5sumRequest when inline hashes are present", async () => {
  const { flipper, session } = await connectMock();
  flipper.dirs.add(APPS_DIR);
  flipper.dirs.add(`${APPS_DIR}/Tools`);

  const matchedBytes = enc.encode("\x7fELF-matched-catalog-app");
  const mismatchedOnSd = enc.encode("\x7fELF-stale-on-device");
  const mismatchedCatalog = enc.encode("\x7fELF-newer-in-catalog");
  const noMd5Bytes = enc.encode("\x7fELF-no-md5-catalog-app");

  flipper.files.set(`${APPS_DIR}/Tools/matched_app.fap`, matchedBytes);
  flipper.files.set(`${APPS_DIR}/Tools/mismatched_app.fap`, mismatchedOnSd);
  flipper.files.set(`${APPS_DIR}/Tools/no_md5_app.fap`, noMd5Bytes);
  for (let i = 0; i < 25; i++) {
    flipper.files.set(
      `${APPS_DIR}/Tools/third_party_${i}.fap`,
      enc.encode(`\x7fELF-third-party-${i}`),
    );
  }

  const catalog = [
    {
      id: "matched_app",
      category: "Tools",
      sd_category: "Tools",
      file: "matched_app.fap",
      md5: md5(matchedBytes),
    },
    {
      id: "mismatched_app",
      category: "Tools",
      sd_category: "Tools",
      file: "mismatched_app.fap",
      md5: md5(mismatchedCatalog),
    },
    { id: "no_md5_app", category: "Tools", sd_category: "Tools", file: "no_md5_app.fap" },
    {
      id: "not_installed",
      category: "Tools",
      sd_category: "Tools",
      file: "not_installed.fap",
      md5: md5(enc.encode("absent")),
    },
  ];

  flipper.received.length = 0;
  const installed = await scanInstalledApps(session, catalog);

  const listReqs = flipper.received.filter((m) => m.content === "storageListRequest");
  assert.equal(listReqs.length, 2);
  assert.equal(listReqs[0].storageListRequest.path, APPS_DIR);
  assert.equal(Boolean(listReqs[0].storageListRequest.includeMd5), false);
  assert.equal(listReqs[1].storageListRequest.path, `${APPS_DIR}/Tools`);
  assert.equal(
    Boolean(listReqs[1].storageListRequest.includeMd5),
    true,
    "storageListRequest must set includeMd5 when any category app defines app.md5",
  );

  const md5Reqs = flipper.received.filter((m) => m.content === "storageMd5sumRequest");
  assert.equal(
    md5Reqs.length,
    0,
    "storageMd5sumRequest must not run when inline md5sum values are returned",
  );

  assert.equal(installed.size, 3);
  assert.deepEqual(installed.get("matched_app"), {
    path: `${APPS_DIR}/Tools/matched_app.fap`,
    md5: md5(matchedBytes),
    status: "installed",
  });
  assert.deepEqual(installed.get("mismatched_app"), {
    path: `${APPS_DIR}/Tools/mismatched_app.fap`,
    md5: md5(mismatchedOnSd),
    status: "outdated",
  });
  assert.deepEqual(installed.get("no_md5_app"), {
    path: `${APPS_DIR}/Tools/no_md5_app.fap`,
    md5: "",
    status: "installed",
  });
  assert.equal(installed.has("not_installed"), false);
  await session.stop();
});

test("scanInstalledApps sets includeMd5 to false when no app in category defines app.md5", async () => {
  const { flipper, session } = await connectMock();
  flipper.dirs.add(APPS_DIR);
  flipper.dirs.add(`${APPS_DIR}/Games`);
  flipper.files.set(`${APPS_DIR}/Games/snake.fap`, enc.encode("\x7fELF-snake"));
  flipper.files.set(`${APPS_DIR}/Games/tetris.fap`, enc.encode("\x7fELF-tetris"));

  const catalog = [
    { id: "snake", category: "Games", sd_category: "Games", file: "snake.fap" },
    { id: "tetris", category: "Games", sd_category: "Games", file: "tetris.fap", md5: "" },
  ];

  flipper.received.length = 0;
  const installed = await scanInstalledApps(session, catalog);

  const listReqs = flipper.received.filter((m) => m.content === "storageListRequest");
  assert.equal(listReqs.length, 2);
  assert.equal(listReqs[0].storageListRequest.path, APPS_DIR);
  assert.equal(Boolean(listReqs[0].storageListRequest.includeMd5), false);
  assert.equal(listReqs[1].storageListRequest.path, `${APPS_DIR}/Games`);
  assert.equal(
    Boolean(listReqs[1].storageListRequest.includeMd5),
    false,
    "storageListRequest must keep includeMd5 false when no category app defines app.md5",
  );
  assert.equal(flipper.received.filter((m) => m.content === "storageMd5sumRequest").length, 0);
  assert.equal(installed.size, 2);
  assert.deepEqual(installed.get("snake"), {
    path: `${APPS_DIR}/Games/snake.fap`,
    md5: "",
    status: "installed",
  });
  assert.deepEqual(installed.get("tetris"), {
    path: `${APPS_DIR}/Games/tetris.fap`,
    md5: "",
    status: "installed",
  });
  await session.stop();
});

test("scanInstalledApps falls back to session.md5 when inline md5sum is omitted", async () => {
  const { flipper, session } = await connectMock();
  flipper.dirs.add(APPS_DIR);
  flipper.dirs.add(`${APPS_DIR}/NFC`);

  const upToDateBytes = enc.encode("\x7fELF-nfc-current");
  const staleOnSd = enc.encode("\x7fELF-nfc-stale");
  const newerCatalog = enc.encode("\x7fELF-nfc-newer");

  flipper.files.set(`${APPS_DIR}/NFC/nfc_ok.fap`, upToDateBytes);
  flipper.files.set(`${APPS_DIR}/NFC/nfc_old.fap`, staleOnSd);

  // Simulate older firmware that ignores includeMd5 and omits md5sum on list entries.
  const origListDir = session.listDir.bind(session);
  const listDirCalls = [];
  session.listDir = async (dirPath, opts) => {
    listDirCalls.push({ dirPath, opts });
    const entries = await origListDir(dirPath, { ...opts, includeMd5: false });
    return entries ? entries.map(({ md5sum: _omitted, ...rest }) => rest) : entries;
  };

  const catalog = [
    {
      id: "nfc_ok",
      category: "NFC",
      sd_category: "NFC",
      file: "nfc_ok.fap",
      md5: md5(upToDateBytes),
    },
    {
      id: "nfc_old",
      category: "NFC",
      sd_category: "NFC",
      file: "nfc_old.fap",
      md5: md5(newerCatalog),
    },
  ];

  flipper.received.length = 0;
  const installed = await scanInstalledApps(session, catalog);

  assert.deepEqual(listDirCalls, [
    { dirPath: APPS_DIR, opts: { includeMd5: false } },
    { dirPath: `${APPS_DIR}/NFC`, opts: { includeMd5: true } },
  ]);
  const md5Paths = flipper.received
    .filter((m) => m.content === "storageMd5sumRequest")
    .map((m) => m.storageMd5sumRequest.path)
    .sort();
  assert.deepEqual(md5Paths, [`${APPS_DIR}/NFC/nfc_ok.fap`, `${APPS_DIR}/NFC/nfc_old.fap`]);
  assert.deepEqual(installed.get("nfc_ok"), {
    path: `${APPS_DIR}/NFC/nfc_ok.fap`,
    md5: md5(upToDateBytes),
    status: "installed",
  });
  assert.deepEqual(installed.get("nfc_old"), {
    path: `${APPS_DIR}/NFC/nfc_old.fap`,
    md5: md5(staleOnSd),
    status: "outdated",
  });
  await session.stop();
});

test("scanInstalledApps skips missing category folders while scanning existing ones", async () => {
  const { flipper, session } = await connectMock();
  flipper.dirs.add(APPS_DIR);
  flipper.dirs.add(`${APPS_DIR}/Tools`);
  // /ext/apps/RFID intentionally does not exist on SD.

  const toolBytes = enc.encode("\x7fELF-tool");
  flipper.files.set(`${APPS_DIR}/Tools/tool.fap`, toolBytes);

  const catalog = [
    {
      id: "rfid_missing_dir",
      category: "RFID",
      sd_category: "RFID",
      file: "rfid.fap",
      md5: md5(enc.encode("rfid")),
    },
    {
      id: "tool_present",
      category: "Tools",
      sd_category: "Tools",
      file: "tool.fap",
      md5: md5(toolBytes),
    },
  ];

  flipper.received.length = 0;
  const installed = await scanInstalledApps(session, catalog);

  const listPaths = flipper.received
    .filter((m) => m.content === "storageListRequest")
    .map((m) => m.storageListRequest.path)
    .sort();
  assert.deepEqual(listPaths, [APPS_DIR, `${APPS_DIR}/Tools`]);
  assert.equal(flipper.received.filter((m) => m.content === "storageMd5sumRequest").length, 0);
  assert.equal(installed.size, 1);
  assert.deepEqual(installed.get("tool_present"), {
    path: `${APPS_DIR}/Tools/tool.fap`,
    md5: md5(toolBytes),
    status: "installed",
  });
  assert.equal(installed.has("rfid_missing_dir"), false);
  await session.stop();
});

test("getAppStatus and filterApps combine status, category, and search filters", () => {
  const apps = [
    {
      id: "a",
      name: "Sub-GHz Remote",
      category: "Sub-GHz",
      description: "Custom remote",
      file: "subghz_remote.fap",
      md5: "aaa",
    },
    {
      id: "b",
      name: "NFC Magic",
      category: "NFC",
      description: "Write magic cards",
      file: "nfc_magic.fap",
      md5: "bbb",
    },
    {
      id: "c",
      name: "UART Terminal",
      category: "GPIO",
      description: "Serial terminal",
      file: "uart_terminal.fap",
      md5: "ccc",
    },
  ];
  const installedMap = new Map([
    ["a", { path: `${APPS_DIR}/Sub-GHz/subghz_remote.fap`, md5: "old", status: "outdated" }],
    ["b", { path: `${APPS_DIR}/NFC/nfc_magic.fap`, md5: "bbb", status: "installed" }],
  ]);

  assert.equal(getAppStatus(apps[0], installedMap), "outdated");
  assert.equal(getAppStatus(apps[1], installedMap), "installed");
  assert.equal(getAppStatus(apps[2], installedMap), "available");

  assert.deepEqual(
    filterApps(apps, { status: "all", installedMap }).map((a) => a.id),
    ["a", "b", "c"],
  );
  assert.deepEqual(
    filterApps(apps, { status: "installed", installedMap }).map((a) => a.id),
    ["a", "b"],
  );
  assert.deepEqual(
    filterApps(apps, { status: "updates", installedMap }).map((a) => a.id),
    ["a"],
  );
  assert.deepEqual(
    filterApps(apps, { status: "installed", category: "NFC", installedMap }).map((a) => a.id),
    ["b"],
  );
  assert.deepEqual(
    filterApps(apps, { status: "updates", query: "remote", installedMap }).map((a) => a.id),
    ["a"],
  );
  assert.deepEqual(filterApps(apps, { status: "updates", query: "magic", installedMap }).length, 0);
});

test("uninstallApp deletes only the single .fap file and preserves /ext/apps_data/", async () => {
  const { flipper, session } = await connectMock();
  const fapPath = `${APPS_DIR}/NFC/nfc_magic.fap`;
  const userDataPath = "/ext/apps_data/nfc_magic/settings.txt";
  flipper.dirs.add(APPS_DIR);
  flipper.dirs.add(`${APPS_DIR}/NFC`);
  flipper.dirs.add("/ext/apps_data");
  flipper.dirs.add("/ext/apps_data/nfc_magic");
  flipper.files.set(fapPath, enc.encode("\x7fELF-nfc-magic"));
  flipper.files.set(userDataPath, enc.encode("keep-my-data"));

  const app = {
    id: "nfc_magic",
    name: "NFC Magic",
    category: "NFC",
    sd_category: "NFC",
    file: "nfc_magic.fap",
  };
  const stages = [];
  flipper.received.length = 0;

  const res = await uninstallApp(session, app, {
    onProgress: (p) => stages.push(p.stage),
  });

  assert.equal(res.path, fapPath);
  assert.equal(flipper.files.has(fapPath), false, ".fap file must be deleted");
  assert.equal(flipper.files.has(userDataPath), true, "/ext/apps_data/ must never be deleted");
  assert.ok(stages.includes("Uninstalling…"));
  assert.ok(stages.includes("Uninstalled"));

  const deletes = flipper.received.filter((m) => m.content === "storageDeleteRequest");
  assert.equal(deletes.length, 1);
  assert.equal(deletes[0].storageDeleteRequest.path, fapPath);
  assert.equal(Boolean(deletes[0].storageDeleteRequest.recursive), false);

  await assert.rejects(
    () => uninstallApp(session, { id: "bad", category: "../apps_data", file: "nfc_magic.fap" }),
    (err) => err instanceof AppInstallError,
  );
  await session.stop();
});

test("CATEGORIES covers all 11 Flipper categories and sortApps sorts by popular, updated, and name", () => {
  assert.deepEqual(CATEGORIES, [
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
  ]);

  const apps = [
    { id: "z", name: "Zebra Tool", downloads: 50, updated_at: 200 },
    { id: "a", name: "Alpha Game", downloads: 500, updated_at: 100 },
    { id: "m", name: "Mid App", downloads: 150, updated_at: 300 },
  ];
  assert.deepEqual(
    sortApps(apps, "popular").map((a) => a.id),
    ["a", "m", "z"],
  );
  assert.deepEqual(
    sortApps(apps, "updated").map((a) => a.id),
    ["m", "z", "a"],
  );
  assert.deepEqual(
    sortApps(apps, "name").map((a) => a.id),
    ["a", "m", "z"],
  );
});

test("encodeMain encodes appStartRequest matching flipper.proto and RpcSession.startApp launches apps", async () => {
  assert.equal(MAIN.appStartRequest, 16);
  const encoded = encodeMain({
    commandId: 7,
    type: "appStartRequest",
    args: { name: "/ext/apps/Sub-GHz/subghz_remote.fap", args: "" },
  });
  const root = await loadProto();
  const Main = root.lookupType("PB.Main");
  const decoded = Main.decodeDelimited(encoded);
  assert.equal(decoded.commandId, 7);
  assert.equal(decoded.content, "appStartRequest");
  assert.equal(decoded.appStartRequest.name, "/ext/apps/Sub-GHz/subghz_remote.fap");
  assert.equal(decoded.appStartRequest.args, "");

  const { flipper, session } = await connectMock();
  await session.startApp("/ext/apps/Sub-GHz/subghz_remote.fap", "--test");
  assert.deepEqual(flipper.startedApps, [
    { name: "/ext/apps/Sub-GHz/subghz_remote.fap", args: "--test" },
  ]);
  await session.stop();

  const locked = await connectMock({ appStartError: "ERROR_APP_SYSTEM_LOCKED" });
  await assert.rejects(
    () => locked.session.startApp("/ext/apps/Sub-GHz/subghz_remote.fap"),
    (err) => err instanceof RpcError && err.status === "ERROR_APP_SYSTEM_LOCKED",
  );
  await locked.session.stop();
});

test("filterApps caches haystacks across repeated calls without mutating app objects", () => {
  const app1 = Object.freeze({
    id: "a",
    name: "Sub-GHz Remote",
    category: "Sub-GHz",
    description: "Replay saved captures",
    file: "subghz_remote.fap",
    author: "AliceDev",
    alias: "sub_rem",
  });
  const app2 = Object.freeze({
    id: "b",
    name: "NFC Magic",
    category: "NFC",
    description: "Write magic cards",
    file: "nfc_magic.fap",
    author: "BobMaker",
    alias: "magic_uid",
  });
  const apps = [app1, app2];

  // Repeated queries across all six indexed fields must succeed on frozen objects
  assert.deepEqual(
    filterApps(apps, { query: "alicedev" }).map((a) => a.id),
    ["a"],
  );
  assert.deepEqual(
    filterApps(apps, { query: "magic_uid" }).map((a) => a.id),
    ["b"],
  );
  assert.deepEqual(
    filterApps(apps, { query: "subghz_remote.fap" }).map((a) => a.id),
    ["a"],
  );
  assert.deepEqual(
    filterApps(apps, { query: "replay" }).map((a) => a.id),
    ["a"],
  );
  assert.deepEqual(
    filterApps(apps, { query: "NFC" }).map((a) => a.id),
    ["b"],
  );
  assert.deepEqual(
    filterApps(apps, { query: "  SUB_REM  " }).map((a) => a.id),
    ["a"],
  );
  assert.deepEqual(filterApps(apps, { query: "nonexistent" }), []);
  assert.deepEqual(Object.keys(app1), [
    "id",
    "name",
    "category",
    "description",
    "file",
    "author",
    "alias",
  ]);
});

test("sortApps('name') performs locale-aware base-sensitivity stable sorting", () => {
  const apps = [
    { id: "e2", name: "éclair", downloads: 10 },
    { id: "z", name: "Zebra", downloads: 20 },
    { id: "e1", name: "Eclair", downloads: 30 },
    { id: "a_upper", name: "Alpha", downloads: 40 },
    { id: "a_lower", name: "alpha", downloads: 50 },
    { id: "b", name: "beta", downloads: 60 },
  ];

  const sorted = sortApps(apps, "name");
  assert.notEqual(sorted, apps, "sortApps must return a new array");
  assert.deepEqual(
    sorted.map((a) => a.id),
    ["a_upper", "a_lower", "b", "e2", "e1", "z"],
    "case- and diacritic-equivalent names must sort together stably in original order",
  );
  // Original array must remain untouched
  assert.deepEqual(
    apps.map((a) => a.id),
    ["e2", "z", "e1", "a_upper", "a_lower", "b"],
  );
});

test("installApp rejects with NO_FREE_SPACE before calling mkdir or writeFile when sdFree is below size + 32 KiB", async () => {
  const { flipper, session } = await connectMock();
  const bytes = new Uint8Array(8 * 1024);
  bytes.fill(0x42);
  const app = {
    id: "nfc_magic",
    name: "NFC Magic",
    category: "NFC",
    sd_category: "NFC",
    file: "nfc_magic.fap",
    sha256: sha256(bytes),
    md5: md5(bytes),
  };

  assert.equal(SD_FREE_SPACE_MARGIN, 32 * 1024);
  const required = bytes.length + SD_FREE_SPACE_MARGIN;
  flipper.received.length = 0;

  await assert.rejects(
    () => installApp(session, app, { fetchBinary: async () => bytes, sdFree: required - 1 }),
    (err) =>
      err instanceof AppInstallError &&
      err.code === "NO_FREE_SPACE" &&
      err.required === required &&
      err.available === required - 1 &&
      /Not enough free space/i.test(err.message),
  );

  const storageRpcs = flipper.received.filter(
    (m) => m.content === "storageMkdirRequest" || m.content === "storageWriteRequest",
  );
  assert.equal(
    storageRpcs.length,
    0,
    "must not call mkdir or writeFile when free space is insufficient",
  );
  assert.equal(flipper.files.size, 0);

  // Also supports async getFreeSpace() callback and succeeds at exact boundary
  let queried = 0;
  const res = await installApp(session, app, {
    fetchBinary: async () => bytes,
    getFreeSpace: async () => {
      queried++;
      return required;
    },
  });
  assert.equal(queried, 1);
  assert.equal(res.path, `${APPS_DIR}/NFC/nfc_magic.fap`);
  assert.deepEqual(flipper.files.get(`${APPS_DIR}/NFC/nfc_magic.fap`), bytes);
  await session.stop();
});

test("installApp leaves existing installed .fap untouched when update fails pre-write free-space check", async () => {
  const { flipper, session } = await connectMock();
  const targetPath = `${APPS_DIR}/NFC/nfc_magic.fap`;
  const oldBytes = enc.encode("\x7fELF-old-version");
  const newBytes = new Uint8Array(16 * 1024);
  newBytes.fill(0x99);
  flipper.dirs.add(APPS_DIR);
  flipper.dirs.add(`${APPS_DIR}/NFC`);
  flipper.files.set(targetPath, oldBytes);

  const app = {
    id: "nfc_magic",
    name: "NFC Magic",
    category: "NFC",
    sd_category: "NFC",
    file: "nfc_magic.fap",
    sha256: sha256(newBytes),
    md5: md5(newBytes),
  };

  await assert.rejects(
    () => installApp(session, app, { fetchBinary: async () => newBytes, sdFree: 10 * 1024 }),
    (err) => err instanceof AppInstallError && err.code === "NO_FREE_SPACE",
  );
  assert.deepEqual(
    flipper.files.get(targetPath),
    oldBytes,
    "existing .fap must remain intact on NO_FREE_SPACE",
  );
  await session.stop();
});

test("installApp and uninstallApp honor AbortSignal without partial SD writes or unwanted deletes", async () => {
  const { flipper, session } = await connectMock();
  const bytes = enc.encode("\x7fELF-abort-test");
  const app = {
    id: "nfc_magic",
    name: "NFC Magic",
    category: "NFC",
    sd_category: "NFC",
    file: "nfc_magic.fap",
    sha256: sha256(bytes),
    md5: md5(bytes),
  };

  // 1. Abort during fetchBinary -> zero SD writes
  const ac1 = new AbortController();
  await assert.rejects(
    () =>
      installApp(session, app, {
        signal: ac1.signal,
        fetchBinary: async (_app, signal) => {
          ac1.abort();
          assert.equal(signal.aborted, true);
          const err = new Error("Aborted");
          err.name = "AbortError";
          throw err;
        },
      }),
    (err) => isAbortError(err),
  );
  assert.equal(flipper.files.size, 0);

  // 2. Abort after mkdir before writeFile -> no .fap written
  const ac2 = new AbortController();
  const origMkdir = session.mkdir.bind(session);
  session.mkdir = async (...args) => {
    const res = await origMkdir(...args);
    ac2.abort();
    return res;
  };
  await assert.rejects(
    () => installApp(session, app, { signal: ac2.signal, fetchBinary: async () => bytes }),
    (err) => isAbortError(err),
  );
  assert.equal(flipper.files.has(`${APPS_DIR}/NFC/nfc_magic.fap`), false);

  // 3. Pre-aborted uninstallApp does not delete existing .fap
  const target = `${APPS_DIR}/NFC/nfc_magic.fap`;
  flipper.files.set(target, bytes);
  const ac3 = new AbortController();
  ac3.abort();
  await assert.rejects(
    () => uninstallApp(session, app, { signal: ac3.signal }),
    (err) => isAbortError(err),
  );
  assert.equal(flipper.files.has(target), true);
  await session.stop();
});

test("scanInstalledApps enumerates all /ext/apps subdirectories, discovers unlisted .fap files, and skips MD5 for unlisted-only folders", async () => {
  const { flipper, session } = await connectMock();
  flipper.dirs.add(APPS_DIR);
  flipper.dirs.add(`${APPS_DIR}/Tools`);
  flipper.dirs.add(`${APPS_DIR}/CustomLab`);
  flipper.dirs.add(`${APPS_DIR}/EmptyDir`);

  const catalogBytes = enc.encode("\x7fELF-catalog-tool");
  const sideloadedBytes = enc.encode("\x7fELF-sideloaded-tool");
  const customBytes = enc.encode("\x7fELF-custom-lab-app");

  flipper.files.set(`${APPS_DIR}/Tools/catalog_tool.fap`, catalogBytes);
  flipper.files.set(`${APPS_DIR}/Tools/my_sideloaded.fap`, sideloadedBytes);
  flipper.files.set(`${APPS_DIR}/Tools/readme.txt`, enc.encode("ignore me"));
  flipper.files.set(`${APPS_DIR}/CustomLab/lab_helper.fap`, customBytes);

  const catalog = [
    {
      id: "catalog_tool",
      name: "Catalog Tool",
      category: "Tools",
      sd_category: "Tools",
      file: "catalog_tool.fap",
      md5: md5(catalogBytes),
    },
  ];

  flipper.received.length = 0;
  const { installed, unlisted } = await scanInstalledApps(session, catalog, {
    includeUnlisted: true,
  });

  const listReqs = flipper.received.filter((m) => m.content === "storageListRequest");
  const byPath = new Map(listReqs.map((m) => [m.storageListRequest.path, m.storageListRequest]));
  assert.equal(Boolean(byPath.get(APPS_DIR)?.includeMd5), false);
  assert.equal(Boolean(byPath.get(`${APPS_DIR}/Tools`)?.includeMd5), true);
  assert.equal(
    Boolean(byPath.get(`${APPS_DIR}/CustomLab`)?.includeMd5),
    false,
    "unlisted-only folders must not request inline MD5",
  );
  assert.equal(
    flipper.received.filter((m) => m.content === "storageMd5sumRequest").length,
    0,
    "must not call storageMd5sumRequest for unlisted apps",
  );

  assert.equal(installed.size, 1);
  assert.equal(installed.get("catalog_tool").status, "installed");

  assert.equal(unlisted.length, 2);
  assert.deepEqual(
    unlisted.map((a) => ({
      id: a.id,
      name: a.name,
      category: a.category,
      sd_category: a.sd_category,
      file: a.file,
      path: a.path,
      size: a.size,
      unlisted: a.unlisted,
    })),
    [
      {
        id: "unlisted:CustomLab/lab_helper.fap",
        name: "Lab Helper",
        category: "CustomLab",
        sd_category: "CustomLab",
        file: "lab_helper.fap",
        path: `${APPS_DIR}/CustomLab/lab_helper.fap`,
        size: customBytes.length,
        unlisted: true,
      },
      {
        id: "unlisted:Tools/my_sideloaded.fap",
        name: "My Sideloaded",
        category: "Tools",
        sd_category: "Tools",
        file: "my_sideloaded.fap",
        path: `${APPS_DIR}/Tools/my_sideloaded.fap`,
        size: sideloadedBytes.length,
        unlisted: true,
      },
    ],
  );

  // Unlisted apps are always "installed" (never "outdated") and searchable by folder/filename
  assert.equal(getAppStatus(unlisted[0], installed), "installed");
  assert.deepEqual(
    filterApps([...catalog, ...unlisted], { status: "updates", installedMap: installed }),
    [],
  );
  assert.deepEqual(
    filterApps([...catalog, ...unlisted], {
      status: "installed",
      query: "CustomLab",
      installedMap: installed,
    }).map((a) => a.id),
    ["unlisted:CustomLab/lab_helper.fap"],
  );
  await session.stop();
});

test("scanInstalledApps works offline with empty catalog and sends zero MD5 requests", async () => {
  const { flipper, session } = await connectMock();
  flipper.dirs.add(APPS_DIR);
  flipper.dirs.add(`${APPS_DIR}/NFC`);
  flipper.files.set(`${APPS_DIR}/NFC/custom_nfc.fap`, enc.encode("\x7fELF-custom-nfc"));

  flipper.received.length = 0;
  const { installed, unlisted } = await scanInstalledApps(session, [], { includeUnlisted: true });

  assert.equal(installed.size, 0);
  assert.equal(unlisted.length, 1);
  assert.equal(unlisted[0].path, `${APPS_DIR}/NFC/custom_nfc.fap`);
  assert.equal(unlisted[0].category, "NFC");

  const listReqs = flipper.received.filter((m) => m.content === "storageListRequest");
  assert.equal(listReqs.length, 2);
  assert.ok(listReqs.every((m) => !m.storageListRequest.includeMd5));
  assert.equal(flipper.received.filter((m) => m.content === "storageMd5sumRequest").length, 0);
  await session.stop();
});
