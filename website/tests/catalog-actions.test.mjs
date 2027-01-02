import test from "node:test";
import assert from "node:assert/strict";

import {
  CATALOG_COPY,
  getCatalogBadge,
  getCatalogCardActionState,
  getCatalogConnectState,
  getCatalogQueuedCancelState,
} from "../public/js/flipper/catalog-actions.js";

test("getCatalogBadge prioritizes queued over installed and update states", () => {
  assert.deepEqual(getCatalogBadge({ connected: true, queued: true, status: "installed" }), {
    state: "queued",
    text: "Queued",
  });
  assert.deepEqual(getCatalogBadge({ connected: true, queued: true, status: "update" }), {
    state: "queued",
    text: "Queued",
  });
  assert.deepEqual(getCatalogBadge({ connected: true, queued: false, status: "outdated" }), {
    state: "update",
    text: "Update available",
  });
  assert.deepEqual(getCatalogBadge({ connected: true, queued: false, status: "update" }), {
    state: "update",
    text: "Update available",
  });
  assert.deepEqual(getCatalogBadge({ connected: true, queued: false, status: "installed" }), {
    state: "installed",
    text: "Installed",
  });
  assert.equal(getCatalogBadge({ connected: false, queued: true, status: "installed" }), null);
  assert.equal(
    getCatalogBadge({ connected: true, queued: false, status: "available", fallback: true }),
    null,
  );
  assert.deepEqual(
    getCatalogBadge({ connected: true, queued: false, status: "installed", fallback: true }),
    { state: "installed", text: "Installed" },
  );
  assert.deepEqual(
    getCatalogBadge({ connected: true, queued: false, status: "outdated", fallback: true }),
    { state: "installed", text: "Installed" },
  );
  assert.deepEqual(
    getCatalogBadge({ connected: true, queued: true, status: "installed", fallback: true }),
    { state: "queued", text: "Queued" },
  );
});

test("getCatalogConnectState maps idle, connecting, and reconnecting states", () => {
  assert.deepEqual(getCatalogConnectState({ itemName: "NFC Magic" }), {
    text: "Connect",
    ariaDisabled: false,
    ariaLabel: "Connect for NFC Magic",
  });
  assert.deepEqual(getCatalogConnectState({ connecting: true, itemName: "NFC Magic" }), {
    text: "Connecting…",
    ariaDisabled: true,
    ariaLabel: "Connecting… for NFC Magic",
  });
  assert.deepEqual(
    getCatalogConnectState({ connecting: true, reconnecting: true, itemName: "Alpha Pack" }),
    {
      text: "Reconnecting…",
      ariaDisabled: true,
      ariaLabel: "Reconnecting… for Alpha Pack",
    },
  );
  assert.deepEqual(getCatalogConnectState({ itemName: "" }), {
    text: "Connect",
    ariaDisabled: false,
    ariaLabel: null,
  });
});

test("getCatalogQueuedCancelState produces Queued · Cancel label and descriptive aria-label", () => {
  assert.deepEqual(getCatalogQueuedCancelState({ itemName: "IR Remote Pro" }), {
    text: "Queued · Cancel",
    ariaLabel: "Cancel queued IR Remote Pro",
  });
  assert.deepEqual(getCatalogQueuedCancelState({ itemName: "" }), {
    text: "Queued · Cancel",
    ariaLabel: "Cancel queued",
  });
});

test("getCatalogCardActionState covers fallback, active, queued, firmware, no-sd, ready, connect, and none", () => {
  const fb = getCatalogCardActionState({
    connected: false,
    webSerialAvailable: true,
    fallback: true,
  });
  assert.equal(fb.kind, "fallback");
  assert.equal(fb.hint, CATALOG_COPY.fallbackHint);
  assert.doesNotMatch(fb.hint, /\/api\/apps|worker proxy/i);
  assert.match(fb.hint, /Download \.fap/);

  assert.deepEqual(
    getCatalogCardActionState({
      connected: true,
      webSerialAvailable: true,
      sdPresent: true,
      fallback: true,
      status: "available",
    }),
    { kind: "fallback", hint: CATALOG_COPY.fallbackHint },
  );

  assert.deepEqual(
    getCatalogCardActionState({
      connected: true,
      webSerialAvailable: true,
      sdPresent: true,
      fallback: true,
      status: "installed",
    }),
    { kind: "ready", status: "installed" },
  );

  assert.deepEqual(
    getCatalogCardActionState({
      connected: true,
      webSerialAvailable: true,
      sdPresent: true,
      fallback: true,
      status: "outdated",
    }),
    { kind: "ready", status: "installed" },
  );

  assert.deepEqual(
    getCatalogCardActionState({
      connected: true,
      webSerialAvailable: true,
      sdPresent: true,
      active: true,
    }),
    { kind: "active" },
  );

  assert.deepEqual(
    getCatalogCardActionState({
      connected: true,
      webSerialAvailable: true,
      sdPresent: true,
      queued: true,
    }),
    { kind: "queued" },
  );

  assert.deepEqual(
    getCatalogCardActionState({
      connected: true,
      webSerialAvailable: true,
      sdPresent: true,
      supportsTar: false,
    }),
    { kind: "update-firmware" },
  );

  assert.deepEqual(
    getCatalogCardActionState({
      connected: true,
      webSerialAvailable: true,
      sdPresent: false,
      status: "available",
    }),
    { kind: "no-sd", hint: "Insert SD card", status: "available" },
  );

  assert.deepEqual(
    getCatalogCardActionState({
      connected: true,
      webSerialAvailable: true,
      sdPresent: true,
      status: "installed",
    }),
    { kind: "ready", status: "installed" },
  );

  assert.deepEqual(
    getCatalogCardActionState({
      connected: false,
      webSerialAvailable: true,
      hasTar: true,
    }),
    { kind: "connect" },
  );

  assert.deepEqual(
    getCatalogCardActionState({
      connected: false,
      webSerialAvailable: false,
      hasTar: true,
    }),
    { kind: "none" },
  );

  assert.deepEqual(
    getCatalogCardActionState({
      connected: false,
      webSerialAvailable: true,
      hasTar: false,
    }),
    { kind: "none" },
  );
});
