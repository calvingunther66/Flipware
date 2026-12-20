// Unit tests for the shared FlipperConnection manager:
// auto-reconnect via findKnown(), bounded port-busy retries, pagehide teardown,
// sessionStorage manual disconnect opt-out, and Web Serial connect events.
import { test } from "node:test";
import assert from "node:assert/strict";

import {
  FlipperConnection,
  MANUAL_DISCONNECT_KEY,
  DEVICE_NAME_KEY,
  RECONNECTING_STATUS,
  isManualDisconnect,
  setManualDisconnect,
  getCachedDeviceName,
  setCachedDeviceName,
  isPortBusyError,
  describePortOpenError,
  describeConnectError,
  clearStaleReconnectStatus,
} from "../public/js/flipper/connection.js";
import { NoCliError } from "../public/js/flipper/rpc.js";

function memoryStorage() {
  const map = new Map();
  return {
    getItem: (k) => (map.has(k) ? map.get(k) : null),
    setItem: (k, v) => map.set(k, String(v)),
    removeItem: (k) => map.delete(k),
  };
}

function makeFakeTransport({ openErrors = [] } = {}) {
  const closeListeners = [];
  let openCalls = 0;
  let closeCalls = 0;
  return {
    openCalls: () => openCalls,
    closeCalls: () => closeCalls,
    async open() {
      openCalls++;
      if (openErrors.length) {
        const err = openErrors.shift();
        if (err) throw err;
      }
    },
    async close() {
      closeCalls++;
    },
    onClose(cb) {
      closeListeners.push(cb);
    },
    triggerUnexpectedClose() {
      for (const cb of closeListeners) cb();
    },
  };
}

function makeFakeSessionClass(events = []) {
  return class FakeSession {
    constructor(transport) {
      this.transport = transport;
      this.closed = false;
    }
    async start() {
      events.push("session:start");
    }
    async stop() {
      events.push("session:stop");
      this.closed = true;
    }
  };
}

function makeEventTarget() {
  const listeners = new Map();
  return {
    addEventListener(type, fn) {
      if (!listeners.has(type)) listeners.set(type, new Set());
      listeners.get(type).add(fn);
    },
    removeEventListener(type, fn) {
      listeners.get(type)?.delete(fn);
    },
    dispatch(type, event = {}) {
      for (const fn of listeners.get(type) || []) fn(event);
    },
  };
}

test("tryAutoReconnect uses findKnown() and never calls request()", async () => {
  const storage = memoryStorage();
  const events = [];
  const transport = makeFakeTransport();
  let requestCalls = 0;
  const states = [];

  const FakeTransportClass = {
    supported: () => true,
    findKnown: async () => [transport],
    request: async () => {
      requestCalls++;
      return transport;
    },
  };

  const conn = new FlipperConnection({
    storage,
    transportClass: FakeTransportClass,
    sessionClass: makeFakeSessionClass(events),
    onStateChange: (s) => states.push(s),
    onConnected: async ({ auto }) => {
      events.push(`connected:${auto}`);
    },
  });

  const res = await conn.tryAutoReconnect();
  assert.equal(res.ok, true);
  assert.equal(res.auto, true);
  assert.equal(requestCalls, 0);
  assert.equal(transport.openCalls(), 1);
  assert.deepEqual(states, ["reconnecting", "connected"]);
  assert.deepEqual(events, ["session:start", "connected:true"]);
});

test("tryAutoReconnect retries port-busy errors up to 3 attempts and succeeds on attempt 3", async () => {
  const storage = memoryStorage();
  const busy1 = Object.assign(new Error("Port busy 1"), { name: "NetworkError" });
  const busy2 = Object.assign(new Error("Port open 2"), { name: "InvalidStateError" });
  assert.equal(isPortBusyError(busy1), true);
  assert.equal(isPortBusyError(busy2), true);

  const openErrors = [busy1, busy2, null];
  let totalOpenCalls = 0;
  const makeTransport = () => ({
    async open() {
      totalOpenCalls++;
      const err = openErrors.shift();
      if (err) throw err;
    },
    async close() {},
    onClose() {},
  });

  const FakeTransportClass = {
    supported: () => true,
    findKnown: async () => [makeTransport()],
    request: async () => {
      throw new Error("request must not be called");
    },
  };

  const conn = new FlipperConnection({
    storage,
    transportClass: FakeTransportClass,
    sessionClass: makeFakeSessionClass(),
    retryDelaysMs: [10, 15],
    maxRetryMs: 1500,
  });

  const res = await conn.tryAutoReconnect();
  assert.equal(res.ok, true);
  assert.equal(totalOpenCalls, 3);
  assert.equal(conn.status, "connected");
});

test("tryAutoReconnect stops after 3 bounded attempts on persistent port-busy errors", async () => {
  const storage = memoryStorage();
  let totalOpenCalls = 0;
  const FakeTransportClass = {
    supported: () => true,
    findKnown: async () => [
      {
        async open() {
          totalOpenCalls++;
          throw Object.assign(new Error("Still busy"), { name: "NetworkError" });
        },
        async close() {},
        onClose() {},
      },
    ],
    request: async () => {
      throw new Error("request must not be called");
    },
  };

  const conn = new FlipperConnection({
    storage,
    transportClass: FakeTransportClass,
    sessionClass: makeFakeSessionClass(),
    retryDelaysMs: [10, 15],
    maxRetryMs: 1500,
  });

  const res = await conn.tryAutoReconnect();
  assert.equal(res.ok, false);
  assert.equal(totalOpenCalls, 3);
  assert.equal(conn.status, "disconnected");
});

test("pagehide teardown runs onBeforeDisconnect, session.stop(), and transport.close() without setting manual opt-out", async () => {
  const storage = memoryStorage();
  const events = [];
  const transport = makeFakeTransport();
  const win = makeEventTarget();
  const serial = makeEventTarget();

  const FakeTransportClass = {
    supported: () => true,
    findKnown: async () => [transport],
    request: async () => transport,
  };

  const conn = new FlipperConnection({
    storage,
    transportClass: FakeTransportClass,
    sessionClass: makeFakeSessionClass(events),
    onBeforeDisconnect: async ({ reason }) => {
      events.push(`before:${reason}`);
    },
    onDisconnected: ({ reason, manual }) => {
      events.push(`disconnected:${reason}:${manual}`);
    },
  });

  const unbind = conn.bindLifecycle(win, { serial });
  await conn.tryAutoReconnect();
  assert.equal(conn.connected, true);

  win.dispatch("pagehide");
  await new Promise((r) => setTimeout(r, 20));

  assert.equal(conn.connected, false);
  assert.equal(transport.closeCalls(), 1);
  assert.equal(isManualDisconnect(storage), false);
  assert.deepEqual(events, [
    "session:start",
    "before:teardown",
    "session:stop",
    "disconnected:teardown:false",
  ]);
  unbind();
});

test("manual disconnect persists sessionStorage opt-out until manual connect() or Web Serial connect event", async () => {
  const storage = memoryStorage();
  const transport = makeFakeTransport();
  const win = makeEventTarget();
  const serial = makeEventTarget();
  let findKnownCalls = 0;

  const FakeTransportClass = {
    supported: () => true,
    findKnown: async () => {
      findKnownCalls++;
      return [transport];
    },
    request: async () => transport,
  };

  const conn = new FlipperConnection({
    storage,
    transportClass: FakeTransportClass,
    sessionClass: makeFakeSessionClass(),
  });
  const unbind = conn.bindLifecycle(win, { serial });

  await conn.tryAutoReconnect();
  assert.equal(conn.connected, true);

  // Manual disconnect sets opt-out flag
  await conn.disconnect({ manual: true });
  assert.equal(storage.getItem(MANUAL_DISCONNECT_KEY), "1");
  assert.equal(isManualDisconnect(storage), true);

  // Auto-reconnect on next page load is skipped while flag is set
  const callsBefore = findKnownCalls;
  const skipped = await conn.tryAutoReconnect();
  assert.equal(skipped.ok, false);
  assert.equal(skipped.skipped, "manual-disconnect");
  assert.equal(findKnownCalls, callsBefore);

  // Web Serial connect event (device plugged back in) clears opt-out and reconnects
  serial.dispatch("connect");
  await new Promise((r) => setTimeout(r, 20));
  assert.equal(isManualDisconnect(storage), false);
  assert.equal(conn.connected, true);

  // Manual disconnect again, then explicit manual connect() clears opt-out
  await conn.disconnect({ manual: true });
  assert.equal(isManualDisconnect(storage), true);
  const manualRes = await conn.connect();
  assert.equal(manualRes.ok, true);
  assert.equal(isManualDisconnect(storage), false);

  setManualDisconnect(false, storage);
  unbind();
});

test("onSessionCreated runs before session.start() and onConnected, and cleans up if it throws", async () => {
  const storage = memoryStorage();
  const events = [];
  const transport = makeFakeTransport();
  const FakeTransportClass = {
    supported: () => true,
    findKnown: async () => [transport],
    request: async () => transport,
  };

  let createdSession = null;
  const conn = new FlipperConnection({
    storage,
    transportClass: FakeTransportClass,
    sessionClass: makeFakeSessionClass(events),
    onSessionCreated: ({ session, transport: t, auto }) => {
      createdSession = session;
      assert.equal(t, transport);
      assert.equal(auto, true);
      events.push("session:created");
    },
    onConnected: ({ session, auto }) => {
      assert.equal(session, createdSession);
      events.push(`connected:${auto}`);
    },
  });

  const res = await conn.tryAutoReconnect();
  assert.equal(res.ok, true);
  assert.deepEqual(events, ["session:created", "session:start", "connected:true"]);

  // If onSessionCreated throws, session.stop() and transport.close() still run.
  const failEvents = [];
  const failTransport = makeFakeTransport();
  const failingConn = new FlipperConnection({
    storage,
    transportClass: {
      supported: () => true,
      findKnown: async () => [failTransport],
      request: async () => failTransport,
    },
    sessionClass: makeFakeSessionClass(failEvents),
    onSessionCreated: () => {
      failEvents.push("session:created:throw");
      throw new Error("init failed");
    },
  });

  const failRes = await failingConn.connect();
  assert.equal(failRes.ok, false);
  assert.equal(failRes.stage, "session");
  assert.equal(failTransport.closeCalls(), 1);
  assert.deepEqual(failEvents, ["session:created:throw", "session:stop"]);
});

test("getCachedDeviceName and setCachedDeviceName persist trimmed name and handle storage errors safely", () => {
  const storage = memoryStorage();
  assert.equal(getCachedDeviceName(storage), "");

  setCachedDeviceName("  Mochi  ", storage);
  assert.equal(storage.getItem(DEVICE_NAME_KEY), "Mochi");
  assert.equal(getCachedDeviceName(storage), "Mochi");

  setCachedDeviceName("   ", storage);
  assert.equal(storage.getItem(DEVICE_NAME_KEY), null);
  assert.equal(getCachedDeviceName(storage), "");

  const brokenStorage = {
    getItem() {
      throw new Error("SecurityError");
    },
    setItem() {
      throw new Error("QuotaExceededError");
    },
    removeItem() {
      throw new Error("SecurityError");
    },
  };
  assert.equal(getCachedDeviceName(brokenStorage), "");
  assert.doesNotThrow(() => setCachedDeviceName("Mochi", brokenStorage));
  assert.doesNotThrow(() => setCachedDeviceName("", brokenStorage));
});

test("describeConnectError maps request, open, NoCliError, custom formatError, and missing errors safely", () => {
  // request stage
  assert.equal(
    describeConnectError({
      ok: false,
      stage: "request",
      error: new Error("User gesture required"),
    }),
    "Couldn't open the list of USB devices: User gesture required",
  );
  assert.equal(
    describeConnectError({ ok: false, stage: "request", error: "Permission denied" }),
    "Couldn't open the list of USB devices: Permission denied",
  );
  assert.equal(
    describeConnectError({ ok: false, stage: "request" }),
    "Couldn't open the list of USB devices: unknown error",
  );

  // open stage delegates to describePortOpenError
  const busyErr = Object.assign(new Error("Port busy"), { name: "NetworkError" });
  assert.equal(
    describeConnectError({ ok: false, stage: "open", error: busyErr }),
    describePortOpenError(busyErr),
  );
  assert.equal(
    describeConnectError({ ok: false, stage: "open" }),
    describePortOpenError(undefined),
  );

  // NoCliError returns full PIN + Bad USB / U2F recovery guidance
  const noCli = new NoCliError("no answer");
  const expectedNoCli =
    "The Flipper didn't answer. If it has a PIN, unlock it, then connect again. If it's on a screen that uses USB (like Bad USB or U2F), go back to the desktop first.";
  assert.equal(describeConnectError({ ok: false, stage: "session", error: noCli }), expectedNoCli);
  assert.equal(
    describeConnectError(
      { ok: false, stage: "session", error: noCli },
      { formatError: () => "custom" },
    ),
    expectedNoCli,
  );

  // Custom formatError callback handles non-NoCliError session failures
  const customErr = new Error("ERROR_BUSY");
  assert.equal(
    describeConnectError(
      { ok: false, stage: "session", error: customErr },
      { formatError: (e) => `RPC: ${e.message}` },
    ),
    "RPC: ERROR_BUSY",
  );

  // Default fallback and missing/empty error objects
  assert.equal(
    describeConnectError({ ok: false, stage: "session", error: new Error("timeout") }),
    "Connecting failed: timeout",
  );
  assert.equal(
    describeConnectError({ ok: false, stage: "session", error: {} }),
    "Connecting failed: unknown error",
  );
  assert.equal(
    describeConnectError({ ok: false, stage: "session" }, null),
    "Connecting failed: unknown error",
  );
  assert.equal(describeConnectError(null), "Connecting failed: unknown error");
});

test("clearStaleReconnectStatus clears stale banner only when auto-reconnect failed and status element matches", () => {
  let cleared = 0;
  const clearStatus = () => {
    cleared++;
  };

  // Clears when not ok, not connected, and element text matches RECONNECTING_STATUS
  const staleEl = { textContent: RECONNECTING_STATUS };
  assert.equal(
    clearStaleReconnectStatus({ ok: false }, { connected: false }, staleEl, clearStatus),
    true,
  );
  assert.equal(cleared, 1);

  // Safely handles null / undefined statusEl without throwing
  assert.equal(
    clearStaleReconnectStatus({ ok: false }, { connected: false }, null, clearStatus),
    false,
  );
  assert.equal(
    clearStaleReconnectStatus({ ok: false }, { connected: false }, undefined, clearStatus),
    false,
  );
  assert.equal(cleared, 1);

  // Does not clear when reconnect succeeded or connection is already connected
  assert.equal(
    clearStaleReconnectStatus({ ok: true }, { connected: false }, staleEl, clearStatus),
    false,
  );
  assert.equal(
    clearStaleReconnectStatus({ ok: false }, { connected: true }, staleEl, clearStatus),
    false,
  );
  assert.equal(cleared, 1);

  // Does not clear when status element shows a different message
  const otherEl = { textContent: "Disconnected." };
  assert.equal(
    clearStaleReconnectStatus({ ok: false }, { connected: false }, otherEl, clearStatus),
    false,
  );
  assert.equal(cleared, 1);
});
