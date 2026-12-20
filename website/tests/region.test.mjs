// Unit and integration tests for automatic Sub-GHz region provisioning.
import { test } from "node:test";
import assert from "node:assert/strict";

import { MockFlipper, loadProto } from "./mock-flipper.mjs";
import { samplePackage } from "./package-fixture.mjs";
import { RpcSession } from "../public/js/flipper/rpc.js";
import { encodeRegion } from "../public/js/flipper/protobuf.js";
import {
  fetchRegions,
  resolveRegion,
  REGION_API_URL,
  REGION_FILE_PATH,
} from "../public/js/flipper/region.js";
import { gunzip, untar, readPackage } from "../public/js/flipper/tar.js";
import { inspectDevice, installPackage, InstallError } from "../public/js/flipper/installer.js";

const SAMPLE_BUNDLE = {
  bands: {
    F_US_CA_304: { start: 304100000, end: 321950000, max_power: -6, duty_cycle: 50 },
    F_US_CA_AU_NZ_433: { start: 433050000, end: 434790000, max_power: 12, duty_cycle: 50 },
    F_ZERO_POWER: { start: 902000000, end: 928000000, max_power: 0, duty_cycle: 100 },
    F_JP_312: { start: 312000000, end: 315250000, max_power: 12, duty_cycle: 50 },
    F_JP_920: { start: 920500000, end: 923500000, max_power: 12, duty_cycle: 50 },
  },
  countries: {
    US: ["F_US_CA_304", "F_US_CA_AU_NZ_433", "F_ZERO_POWER"],
  },
  country: "US",
  default: ["F_JP_312", "F_JP_920"],
};

async function connect(opts) {
  const root = await loadProto();
  const flipper = new MockFlipper(root, opts);
  const session = new RpcSession(flipper, { timeout: 3000 });
  return { root, flipper, session };
}

test("encodeRegion produces raw PB.Region bytes matching protobufjs, including negative power_limit", async () => {
  const root = await loadProto();
  const PBRegion = root.lookupType("PB.Region");

  const input = {
    countryCode: "US",
    bands: [
      { start: 304100000, end: 321950000, powerLimit: -6, dutyCycle: 50 },
      { start: 433050000, end: 434790000, powerLimit: 12, dutyCycle: 50 },
      { start: 902000000, end: 928000000, powerLimit: 0, dutyCycle: 100 },
      { start: 868150000, end: 868550000, powerLimit: -20, dutyCycle: 10 },
    ],
  };

  const encoded = encodeRegion(input);
  const decoded = PBRegion.decode(encoded);
  assert.equal(Buffer.from(decoded.countryCode).toString("utf8"), "US");
  assert.equal(decoded.bands.length, 4);
  assert.deepEqual(
    decoded.bands.map((b) => ({
      start: b.start,
      end: b.end,
      powerLimit: b.powerLimit,
      dutyCycle: b.dutyCycle,
    })),
    input.bands,
  );

  // Compare byte-for-byte with protobufjs's own encoder (omitting proto3 default 0,
  // since protobufjs's create() emits explicit own-property 0s).
  const canonicalBands = input.bands.map(({ powerLimit, ...rest }) =>
    powerLimit ? { ...rest, powerLimit } : rest,
  );
  const expected = PBRegion.encode(
    PBRegion.create({
      countryCode: Buffer.from("US"),
      bands: canonicalBands,
    }),
  ).finish();
  assert.deepEqual(Buffer.from(encoded), Buffer.from(expected));
});

test("fetchRegions fetches Flipper region bundle and surfaces HTTP/API errors", async () => {
  const calls = [];
  const data = await fetchRegions(async (url) => {
    calls.push(url);
    return Response.json({ success: SAMPLE_BUNDLE });
  });
  assert.deepEqual(calls, [REGION_API_URL]);
  assert.deepEqual(data, SAMPLE_BUNDLE);

  await assert.rejects(
    fetchRegions(async () => new Response("unavailable", { status: 503 })),
    /HTTP 503/,
  );
  await assert.rejects(
    fetchRegions(async () => Response.json({ error: { text: "geo lookup failed" } })),
    /geo lookup failed/,
  );
  await assert.rejects(
    fetchRegions(async () => Response.json({})),
    /unexpected response/,
  );
});

test("resolveRegion resolves detected country and falls back to JP default bands for unknown country", () => {
  const us = resolveRegion(SAMPLE_BUNDLE);
  assert.equal(us.countryCode, "US");
  assert.deepEqual(us.bands, [
    { start: 304100000, end: 321950000, powerLimit: -6, dutyCycle: 50 },
    { start: 433050000, end: 434790000, powerLimit: 12, dutyCycle: 50 },
    { start: 902000000, end: 928000000, powerLimit: 0, dutyCycle: 100 },
  ]);

  const unknown = resolveRegion({ ...SAMPLE_BUNDLE, country: "ZZ" });
  assert.equal(unknown.countryCode, "JP");
  assert.deepEqual(unknown.bands, [
    { start: 312000000, end: 315250000, powerLimit: 12, dutyCycle: 50 },
    { start: 920500000, end: 923500000, powerLimit: 12, dutyCycle: 50 },
  ]);

  const missing = resolveRegion({ ...SAMPLE_BUNDLE, country: "" });
  assert.equal(missing.countryCode, "JP");
  assert.equal(missing.bands.length, 2);

  assert.throws(
    () => resolveRegion({ ...SAMPLE_BUNDLE, countries: { US: ["NO_SUCH_BAND"] } }),
    /missing band "NO_SUCH_BAND"/,
  );
});

test("inspectDevice exposes hardware_region as device.region", async () => {
  const { session: s1 } = await connect({ region: "1" });
  await s1.start();
  assert.equal((await inspectDevice(s1)).region, "1");

  const { session: s0 } = await connect({ region: "0" });
  await s0.start();
  assert.equal((await inspectDevice(s0)).region, "0");
});

test("installPackage with hardware_region '1' writes /int/.region_data before creating /ext/update/<folder>", async () => {
  const { root, flipper, session } = await connect({ region: "1" });
  await session.start();
  const device = await inspectDevice(session);
  const pkg = readPackage(untar(await gunzip(samplePackage())));
  const stages = [];

  await installPackage(session, pkg, {
    hardwareRegion: device.region,
    fetchRegions: async () => SAMPLE_BUNDLE,
    onStage: (s) => stages.push(s),
  });

  const written = flipper.files.get(REGION_FILE_PATH);
  assert.ok(written, "expected /int/.region_data to be written");

  const PBRegion = root.lookupType("PB.Region");
  const decoded = PBRegion.decode(written);
  assert.equal(Buffer.from(decoded.countryCode).toString("utf8"), "US");
  assert.equal(decoded.bands.length, 3);
  assert.equal(decoded.bands[0].powerLimit, -6);

  const regionWriteIdx = flipper.received.findIndex(
    (m) => m.content === "storageWriteRequest" && m.storageWriteRequest.path === REGION_FILE_PATH,
  );
  const firstMkdirIdx = flipper.received.findIndex(
    (m) =>
      m.content === "storageMkdirRequest" && m.storageMkdirRequest.path.startsWith("/ext/update"),
  );
  assert.ok(regionWriteIdx >= 0, "expected storageWriteRequest for /int/.region_data");
  assert.ok(
    firstMkdirIdx > regionWriteIdx,
    "expected /int/.region_data write before creating /ext/update",
  );
  assert.ok(stages.some((s) => /Provisioning Sub-GHz region/.test(s)));
  assert.ok(stages.some((s) => /Writing Sub-GHz region \(US\)/.test(s)));
  assert.equal(flipper.rebooted, 2);
});

test("installPackage with unknown country falls back to default bands and country code 'JP'", async () => {
  const { root, flipper, session } = await connect({ region: "2" });
  await session.start();
  const device = await inspectDevice(session);
  const pkg = readPackage(untar(await gunzip(samplePackage())));

  await installPackage(session, pkg, {
    hardwareRegion: device.region,
    fetchRegions: async () => ({ ...SAMPLE_BUNDLE, country: "AQ" }),
  });

  const PBRegion = root.lookupType("PB.Region");
  const decoded = PBRegion.decode(flipper.files.get(REGION_FILE_PATH));
  assert.equal(Buffer.from(decoded.countryCode).toString("utf8"), "JP");
  assert.deepEqual(
    decoded.bands.map((b) => [b.start, b.end, b.powerLimit, b.dutyCycle]),
    [
      [312000000, 315250000, 12, 50],
      [920500000, 923500000, 12, 50],
    ],
  );
  assert.equal(flipper.rebooted, 2);
});

test("installPackage with hardware_region '0' skips region API and does not write /int/.region_data", async () => {
  const { flipper, session } = await connect({ region: "0" });
  await session.start();
  const device = await inspectDevice(session);
  const pkg = readPackage(untar(await gunzip(samplePackage())));
  let called = false;

  await installPackage(session, pkg, {
    hardwareRegion: device.region,
    fetchRegions: async () => {
      called = true;
      return SAMPLE_BUNDLE;
    },
  });

  assert.equal(called, false);
  assert.equal(flipper.files.has(REGION_FILE_PATH), false);
  assert.equal(flipper.rebooted, 2);
});

test("installPackage logs a warning and continues on region API failure when /int/.region_data exists", async () => {
  const { flipper, session } = await connect({ region: "1" });
  const existingBytes = encodeRegion({
    countryCode: "JP",
    bands: [{ start: 312000000, end: 315250000, powerLimit: 12, dutyCycle: 50 }],
  });
  flipper.files.set(REGION_FILE_PATH, existingBytes);
  await session.start();
  const device = await inspectDevice(session);
  const pkg = readPackage(untar(await gunzip(samplePackage())));
  const logs = [];

  await installPackage(session, pkg, {
    hardwareRegion: device.region,
    fetchRegions: async () => {
      throw new Error("network offline");
    },
    onLog: (level, msg) => logs.push({ level, msg }),
  });

  assert.ok(
    logs.some((l) => l.level === "warn" && /keeping existing \/int\/\.region_data/.test(l.msg)),
  );
  assert.deepEqual(Buffer.from(flipper.files.get(REGION_FILE_PATH)), Buffer.from(existingBytes));
  assert.equal(flipper.rebooted, 2);
});

test("installPackage throws InstallError without rebooting on region API failure when /int/.region_data is missing or empty", async () => {
  for (const existing of [null, new Uint8Array(0)]) {
    const { flipper, session } = await connect({ region: "1" });
    if (existing) flipper.files.set(REGION_FILE_PATH, existing);
    await session.start();
    const device = await inspectDevice(session);
    const pkg = readPackage(untar(await gunzip(samplePackage())));

    await assert.rejects(
      installPackage(session, pkg, {
        hardwareRegion: device.region,
        fetchRegions: async () => {
          throw new Error("network offline");
        },
      }),
      (err) => err instanceof InstallError && /no existing \/int\/\.region_data/.test(err.message),
    );

    assert.equal(flipper.rebooted, null);
    assert.equal(flipper.updateRequested, null);
    assert.equal(flipper.dirs.has("/ext/update"), false);
  }
});

test("installPackage throws InstallError without flashing or rebooting when writing /int/.region_data fails", async () => {
  const { flipper, session } = await connect({ region: "1", failWritePath: REGION_FILE_PATH });
  await session.start();
  const device = await inspectDevice(session);
  const pkg = readPackage(untar(await gunzip(samplePackage())));

  await assert.rejects(
    installPackage(session, pkg, {
      hardwareRegion: device.region,
      fetchRegions: async () => SAMPLE_BUNDLE,
    }),
    (err) =>
      err instanceof InstallError && /Could not write \/int\/\.region_data/.test(err.message),
  );

  assert.equal(flipper.rebooted, null);
  assert.equal(flipper.updateRequested, null);
  assert.equal(flipper.dirs.has("/ext/update"), false);
});
