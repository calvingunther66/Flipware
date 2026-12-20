// Unit and benchmark regression tests for opt-in probe flags on inspectDevice().
// Verifies RPC counts, safe defaults, error propagation, and UI-state parity
// across /files/, /asset-packs/, /apps/, and /update/ connect profiles.
import { test } from "node:test";
import assert from "node:assert/strict";

import { MockFlipper, loadProto } from "./mock-flipper.mjs";
import { RpcSession, RpcError } from "../public/js/flipper/rpc.js";
import { inspectDevice, checkFit } from "../public/js/flipper/installer.js";
import { supportsTarExtract } from "../public/js/flipper/packs.js";
import { checkApiCompatibility } from "../public/js/flipper/apps.js";

async function connect(opts) {
  const root = await loadProto();
  const flipper = new MockFlipper(root, opts);
  const session = new RpcSession(flipper, { timeout: 3000 });
  await session.start();
  return { flipper, session };
}

function summarizeRpcs(messages) {
  return messages
    .filter((m) => m.content !== "systemPingRequest")
    .map((m) => {
      if (m.content === "storageInfoRequest")
        return `storageInfoRequest(${m.storageInfoRequest.path})`;
      if (m.content === "storageListRequest")
        return `storageListRequest(${m.storageListRequest.path})`;
      return m.content;
    });
}

test("inspectDevice(session) with default options executes all 6 diagnostic RPCs", async () => {
  const { flipper, session } = await connect();
  const dev = await inspectDevice(session);

  assert.deepEqual(summarizeRpcs(flipper.received), [
    "systemDeviceInfoRequest",
    "systemProtobufVersionRequest",
    "storageInfoRequest(/ext)",
    "storageInfoRequest(/int)",
    "systemPowerInfoRequest",
    "storageListRequest(/ext)",
  ]);
  assert.equal(dev.protobufMajor, 0);
  assert.equal(dev.protobufMinor, 25);
  assert.equal(dev.sdPresent, true);
  assert.equal(dev.intPresent, true);
  assert.equal(dev.batteryLevel, 85);
  assert.equal(dev.databasesPresent, true);
});

test("inspectDevice(session, options) skips disabled probes and preserves object shape with safe defaults", async () => {
  const { session: fullSession } = await connect();
  const fullDev = await inspectDevice(fullSession);

  const { flipper, session } = await connect();
  const minimalDev = await inspectDevice(session, {
    protobuf: false,
    extStorage: false,
    intStorage: false,
    power: false,
    extFiles: false,
  });

  assert.deepEqual(summarizeRpcs(flipper.received), ["systemDeviceInfoRequest"]);
  assert.deepEqual(Object.keys(minimalDev).sort(), Object.keys(fullDev).sort());

  // Device info fields remain populated
  assert.equal(minimalDev.name, fullDev.name);
  assert.equal(minimalDev.firmware, fullDev.firmware);
  assert.equal(minimalDev.target, fullDev.target);
  assert.equal(minimalDev.region, fullDev.region);
  assert.equal(minimalDev.api, fullDev.api);
  assert.equal(minimalDev.radioAlive, fullDev.radioAlive);

  // Skipped probe fields have safe defaults
  assert.equal(minimalDev.protobufMajor, null);
  assert.equal(minimalDev.protobufMinor, null);
  assert.equal(minimalDev.sdPresent, false);
  assert.equal(minimalDev.sdTotal, 0);
  assert.equal(minimalDev.sdFree, 0);
  assert.equal(minimalDev.intPresent, false);
  assert.equal(minimalDev.intTotal, 0);
  assert.equal(minimalDev.intFree, 0);
  assert.equal(minimalDev.power, null);
  assert.equal(minimalDev.batteryLevel, null);
  assert.equal(minimalDev.chargeState, "");
  assert.equal(minimalDev.databasesPresent, null);
});

test("inspectDevice(session, options) skips extFiles when extStorage is disabled and preserves protobuf error semantics", async () => {
  // extStorage: false skips listOrEmpty("/ext") even if extFiles defaults to true
  {
    const { flipper, session } = await connect();
    const dev = await inspectDevice(session, {
      protobuf: false,
      extStorage: false,
      intStorage: false,
      power: false,
      extFiles: true,
    });
    assert.deepEqual(summarizeRpcs(flipper.received), ["systemDeviceInfoRequest"]);
    assert.equal(dev.sdPresent, false);
    assert.equal(dev.databasesPresent, null);
  }

  // protobuf: false does not trigger protobufVersion() even when the device would return ERROR_BUSY (4)
  {
    const { flipper, session } = await connect({ protobufVersion: 4 });
    const dev = await inspectDevice(session, {
      protobuf: false,
      extStorage: true,
      intStorage: false,
      power: false,
      extFiles: false,
    });
    assert.deepEqual(summarizeRpcs(flipper.received), [
      "systemDeviceInfoRequest",
      "storageInfoRequest(/ext)",
    ]);
    assert.equal(dev.protobufMajor, null);
    assert.equal(dev.protobufMinor, null);
  }

  // protobuf: true still propagates transient RpcError (ERROR_BUSY)
  {
    const { session } = await connect({ protobufVersion: 4 });
    await assert.rejects(
      inspectDevice(session, {
        protobuf: true,
        extStorage: true,
        intStorage: false,
        power: false,
        extFiles: false,
      }),
      (e) => e instanceof RpcError && e.status === "ERROR_BUSY",
    );
  }

  // protobuf: true still swallows ERROR_NOT_IMPLEMENTED on old firmware
  {
    const { flipper, session } = await connect({ protobufVersion: null });
    const dev = await inspectDevice(session, {
      protobuf: true,
      extStorage: true,
      intStorage: false,
      power: false,
      extFiles: false,
    });
    assert.deepEqual(summarizeRpcs(flipper.received), [
      "systemDeviceInfoRequest",
      "systemProtobufVersionRequest",
      "storageInfoRequest(/ext)",
    ]);
    assert.equal(dev.protobufMajor, null);
    assert.equal(dev.protobufMinor, null);
    assert.equal(supportsTarExtract(null), false);
  }
});

test("benchmark: opt-in probe flags reduce connect RPC round-trips while preserving all UI state fields", async () => {
  const flipperOpts = {
    firmwareOrigin: "Flipware",
    firmwareVersion: "flpw-003",
    firmwareApiMajor: "88",
    firmwareApiMinor: "3",
    protoMajor: 0,
    protoMinor: 25,
  };

  // --- /files/ ---
  // Before: inspectDevice(session) [6] + storageInfo("/ext") [1] + list("/ext") [1] = 8 RPCs
  const filesBefore = await connect(flipperOpts);
  const filesDevBefore = await inspectDevice(filesBefore.session);
  const filesStorageBefore = await filesBefore.session.storageInfo("/ext");
  const filesEntriesBefore = await filesBefore.session.list("/ext");
  const filesBeforeCount = summarizeRpcs(filesBefore.flipper.received).length;

  // After: inspectDevice(session, all false) [1] + storageInfo("/ext") [1] + list("/ext") [1] = 3 RPCs
  const filesAfter = await connect(flipperOpts);
  const filesDevAfter = await inspectDevice(filesAfter.session, {
    protobuf: false,
    extStorage: false,
    intStorage: false,
    power: false,
    extFiles: false,
  });
  const filesStorageAfter = await filesAfter.session.storageInfo("/ext");
  const filesEntriesAfter = await filesAfter.session.list("/ext");
  const filesAfterCount = summarizeRpcs(filesAfter.flipper.received).length;

  assert.equal(filesBeforeCount, 8);
  assert.equal(filesAfterCount, 3);
  assert.deepEqual(
    {
      name: filesDevAfter.name,
      firmware: filesDevAfter.firmware,
      storage: filesStorageAfter,
      entries: filesEntriesAfter,
    },
    {
      name: filesDevBefore.name,
      firmware: filesDevBefore.firmware,
      storage: filesStorageBefore,
      entries: filesEntriesBefore,
    },
  );

  // --- /asset-packs/ ---
  // Before: inspectDevice(session) [6] + protobufVersion() [1] = 7 RPCs
  const packsBefore = await connect(flipperOpts);
  const packsDevBefore = await inspectDevice(packsBefore.session);
  const packsProtoBefore = await packsBefore.session.protobufVersion();
  const packsBeforeCount = summarizeRpcs(packsBefore.flipper.received).length;

  // After: inspectDevice(session, { protobuf: true, extStorage: true, ...false }) = 3 RPCs
  const packsAfter = await connect(flipperOpts);
  const packsDevAfter = await inspectDevice(packsAfter.session, {
    protobuf: true,
    extStorage: true,
    intStorage: false,
    power: false,
    extFiles: false,
  });
  const packsProtoAfter = {
    major: packsDevAfter.protobufMajor,
    minor: packsDevAfter.protobufMinor,
  };
  const packsAfterCount = summarizeRpcs(packsAfter.flipper.received).length;

  assert.equal(packsBeforeCount, 7);
  assert.equal(packsAfterCount, 3);
  assert.deepEqual(
    {
      name: packsDevAfter.name,
      firmware: packsDevAfter.firmware,
      sdPresent: packsDevAfter.sdPresent,
      sdFree: packsDevAfter.sdFree,
      protoVersion: packsProtoAfter,
      supportsTar: supportsTarExtract(packsProtoAfter),
    },
    {
      name: packsDevBefore.name,
      firmware: packsDevBefore.firmware,
      sdPresent: packsDevBefore.sdPresent,
      sdFree: packsDevBefore.sdFree,
      protoVersion: packsProtoBefore,
      supportsTar: supportsTarExtract(packsProtoBefore),
    },
  );

  // --- /apps/ ---
  // Before: inspectDevice(session) = 6 RPCs
  const appsBefore = await connect(flipperOpts);
  const appsDevBefore = await inspectDevice(appsBefore.session);
  const appsBeforeCount = summarizeRpcs(appsBefore.flipper.received).length;

  // After: inspectDevice(session, { extStorage: true, ...false }) = 2 RPCs
  const appsAfter = await connect(flipperOpts);
  const appsDevAfter = await inspectDevice(appsAfter.session, {
    protobuf: false,
    extStorage: true,
    intStorage: false,
    power: false,
    extFiles: false,
  });
  const appsAfterCount = summarizeRpcs(appsAfter.flipper.received).length;

  assert.equal(appsBeforeCount, 6);
  assert.equal(appsAfterCount, 2);
  assert.deepEqual(
    {
      name: appsDevAfter.name,
      firmware: appsDevAfter.firmware,
      api: appsDevAfter.api,
      sdPresent: appsDevAfter.sdPresent,
      sdFree: appsDevAfter.sdFree,
      compat: checkApiCompatibility(appsDevAfter.api, "88.3"),
    },
    {
      name: appsDevBefore.name,
      firmware: appsDevBefore.firmware,
      api: appsDevBefore.api,
      sdPresent: appsDevBefore.sdPresent,
      sdFree: appsDevBefore.sdFree,
      compat: checkApiCompatibility(appsDevBefore.api, "88.3"),
    },
  );

  // --- /update/ ---
  // Unchanged: inspectDevice(session) = 6 RPCs and checkFit works identically
  const updateConn = await connect(flipperOpts);
  const updateDev = await inspectDevice(updateConn.session);
  assert.equal(summarizeRpcs(updateConn.flipper.received).length, 6);
  assert.deepEqual(checkFit(updateDev, null), []);
});
