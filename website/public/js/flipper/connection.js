// Shared Web Serial + Flipper connection manager for /update/, /files/,
// /asset-packs/, /apps/, and /cli/. Handles silent auto-reconnect via
// findKnown() with bounded port-busy retries, user-gesture request(),
// pagehide teardown, session-scoped manual disconnect opt-out, and
// Web Serial connect events.
//
// SPDX-License-Identifier: GPL-3.0-or-later

import { WebSerialTransport, RpcSession, NoCliError, sleep } from "./rpc.js";

export const MANUAL_DISCONNECT_KEY = "flipware_manual_disconnect";
export const DEVICE_NAME_KEY = "flipware_device_name";
export const DEFAULT_AUTO_RECONNECT_RETRY_DELAYS = [250, 500];
export const DEFAULT_AUTO_RECONNECT_MAX_MS = 1500;

function defaultSessionStorage() {
  try {
    return typeof window !== "undefined" ? window.sessionStorage : null;
  } catch {
    return null;
  }
}

export function isManualDisconnect(storage = defaultSessionStorage()) {
  if (!storage) return false;
  try {
    return storage.getItem(MANUAL_DISCONNECT_KEY) === "1";
  } catch {
    return false;
  }
}

export function setManualDisconnect(value, storage = defaultSessionStorage()) {
  if (!storage) return;
  try {
    if (value) storage.setItem(MANUAL_DISCONNECT_KEY, "1");
    else storage.removeItem(MANUAL_DISCONNECT_KEY);
  } catch {
    // Ignore storage errors (e.g., private browsing / disabled storage).
  }
}

export function getCachedDeviceName(storage = defaultSessionStorage()) {
  if (!storage) return "";
  try {
    const raw = storage.getItem(DEVICE_NAME_KEY);
    return typeof raw === "string" ? raw.trim() : "";
  } catch {
    return "";
  }
}

export function setCachedDeviceName(name, storage = defaultSessionStorage()) {
  if (!storage) return;
  try {
    const trimmed = typeof name === "string" ? name.trim() : "";
    if (trimmed) storage.setItem(DEVICE_NAME_KEY, trimmed);
    else storage.removeItem(DEVICE_NAME_KEY);
  } catch {
    // Ignore storage errors (e.g., private browsing / disabled storage).
  }
}

export function isPortBusyError(err) {
  if (!err) return false;
  return err.name === "NetworkError" || err.name === "InvalidStateError";
}

export const RECONNECTING_STATUS = "Reconnecting to Flipper…";
const NO_CLI_RECOVERY_MESSAGE =
  "The Flipper didn't answer. If it has a PIN, unlock it, then connect again. If it's on a screen that uses USB (like Bad USB or U2F), go back to the desktop first.";

function extractErrorMessage(e) {
  if (e == null) return "unknown error";
  if (typeof e === "string") return e || "unknown error";
  if (typeof e.message === "string" && e.message) return e.message;
  const str = String(e);
  return str && str !== "[object Object]" ? str : "unknown error";
}

export function describePortOpenError(e) {
  switch (e && e.name) {
    case "NetworkError":
      return "Couldn't open the Flipper's USB port (it may be busy or disconnected). Close qFlipper, lab.flipper.net and any other tab or app using it, then try again.";
    case "InvalidStateError":
      return "The Flipper's USB port is already open in this browser. Close any other tab using it, or unplug and replug the Flipper.";
    case "SecurityError":
    case "NotAllowedError":
      return "The browser blocked access to the Flipper's USB port. Check your OS USB permissions (on Linux, check the dialout/uucp group) and try again.";
    default:
      return `Couldn't open the Flipper's USB port (${(e && e.name) || "error"}: ${(e && e.message) || "unknown error"}). Unplug and replug the Flipper, then try again.`;
  }
}

export function describeConnectError(res, opts = {}) {
  const stage = res?.stage;
  const e = res?.error;
  if (stage === "request") {
    return "Couldn't open the list of USB devices: " + extractErrorMessage(e);
  }
  if (stage === "open") {
    return describePortOpenError(e);
  }
  if (e instanceof NoCliError) {
    return NO_CLI_RECOVERY_MESSAGE;
  }
  const formatError = opts?.formatError;
  if (e != null && typeof formatError === "function") {
    return formatError(e);
  }
  return "Connecting failed: " + extractErrorMessage(e);
}

export function clearStaleReconnectStatus(res, connection, statusEl, clearStatus) {
  if (!res?.ok && !connection?.connected && statusEl?.textContent === RECONNECTING_STATUS) {
    if (typeof clearStatus === "function") clearStatus();
    return true;
  }
  return false;
}

export class FlipperConnection {
  constructor({
    log = () => {},
    storage = undefined,
    transportClass = WebSerialTransport,
    sessionClass = RpcSession,
    retryDelaysMs = DEFAULT_AUTO_RECONNECT_RETRY_DELAYS,
    maxRetryMs = DEFAULT_AUTO_RECONNECT_MAX_MS,
    onSessionCreated = null,
    onConnected = null,
    onBeforeDisconnect = null,
    onDisconnected = null,
    onStateChange = null,
    canAutoReconnect = () => true,
  } = {}) {
    this.log = log;
    this._storage = storage;
    this.transportClass = transportClass;
    this.sessionClass = sessionClass;
    this.retryDelaysMs = Array.isArray(retryDelaysMs)
      ? retryDelaysMs
      : DEFAULT_AUTO_RECONNECT_RETRY_DELAYS;
    this.maxRetryMs = maxRetryMs;
    this.onSessionCreated = onSessionCreated;
    this.onConnected = onConnected;
    this.onBeforeDisconnect = onBeforeDisconnect;
    this.onDisconnected = onDisconnected;
    this.onStateChange = onStateChange;
    this.canAutoReconnect = canAutoReconnect;

    this.transport = null;
    this.session = null;
    this.status = "disconnected"; // "disconnected" | "connecting" | "reconnecting" | "connected"
    this._reconnectToken = 0;
  }

  get storage() {
    return this._storage !== undefined ? this._storage : defaultSessionStorage();
  }

  get connected() {
    return Boolean(this.session && !this.session.closed);
  }

  get connecting() {
    return this.status === "connecting" || this.status === "reconnecting";
  }

  get reconnecting() {
    return this.status === "reconnecting";
  }

  _setStatus(next) {
    if (this.status === next) return;
    this.status = next;
    if (this.onStateChange) this.onStateChange(next);
  }

  _bindTransportClose(transport) {
    if (!transport || typeof transport.onClose !== "function") return;
    transport.onClose(() => {
      if (this.transport !== transport) return;
      this.transport = null;
      this.session = null;
      this._setStatus("disconnected");
      if (this.onDisconnected) this.onDisconnected({ reason: "unexpected", manual: false });
    });
  }

  // Attach an already-open transport/session (e.g. after post-reboot polling)
  // so disconnect() and pagehide teardown manage it consistently.
  adopt(transport, session) {
    this._reconnectToken++;
    this.transport = transport;
    this.session = session;
    this._bindTransportClose(transport);
    this._setStatus("connected");
  }

  async _openAndStart(transport, { auto = false } = {}) {
    try {
      await transport.open();
    } catch (e) {
      this.log(auto ? "debug" : "error", `${e.name}: ${e.message}`);
      return { ok: false, error: e, stage: "open" };
    }

    this.transport = transport;
    this._bindTransportClose(transport);
    const session = new this.sessionClass(transport, { log: this.log });
    try {
      if (this.onSessionCreated) {
        await this.onSessionCreated({ session, transport, auto });
      }
      await session.start();
      this.session = session;
      if (this.onConnected) {
        await this.onConnected({ session, transport, auto });
      }
      this._setStatus("connected");
      return { ok: true, session, transport, auto };
    } catch (e) {
      this.log(auto ? "debug" : "error", e.stack || e.message);
      this.session = null;
      this.transport = null;
      try {
        await session.stop();
      } catch {
        // Ignore stop errors during failed connect cleanup.
      }
      try {
        await transport.close();
      } catch {
        // Ignore close errors during failed connect cleanup.
      }
      return { ok: false, error: e, stage: "session" };
    }
  }

  // User-initiated connection via the browser USB picker.
  async connect() {
    this._reconnectToken++;
    setManualDisconnect(false, this.storage);

    let transport;
    try {
      transport = await this.transportClass.request();
    } catch (e) {
      if (e && e.name === "NotFoundError") {
        return { ok: false, cancelled: true, stage: "request" };
      }
      this.log("error", e.message);
      return { ok: false, error: e, stage: "request" };
    }

    if (this.session || this.transport) {
      await this.disconnect({ manual: false, reason: "replace" });
    }

    this._setStatus("connecting");
    const result = await this._openAndStart(transport, { auto: false });
    if (!result.ok) {
      this._setStatus("disconnected");
    }
    return result;
  }

  // Silent auto-reconnect using previously granted ports only (never calls
  // navigator.serial.requestPort()). Retries port-busy errors up to
  // 1 + retryDelaysMs.length attempts (default 3) within maxRetryMs (1500 ms).
  async tryAutoReconnect({ ignoreManualFlag = false } = {}) {
    if (!ignoreManualFlag && isManualDisconnect(this.storage)) {
      return { ok: false, skipped: "manual-disconnect" };
    }
    if (this.session || this.connecting || !this.canAutoReconnect()) {
      return { ok: false, skipped: "busy" };
    }
    if (!this.transportClass.supported()) {
      return { ok: false, skipped: "unsupported" };
    }

    let known;
    try {
      known = await this.transportClass.findKnown();
    } catch (e) {
      this.log("debug", "Checking granted ports failed: " + e.message);
      return { ok: false, error: e, stage: "findKnown" };
    }
    if (!known.length) {
      return { ok: false, skipped: "no-ports" };
    }
    if (
      (!ignoreManualFlag && isManualDisconnect(this.storage)) ||
      this.session ||
      this.connecting ||
      !this.canAutoReconnect()
    ) {
      return { ok: false, skipped: "busy" };
    }

    const token = ++this._reconnectToken;
    const startedAt = Date.now();
    const maxAttempts = 1 + this.retryDelaysMs.length;
    this._setStatus("reconnecting");

    let lastResult = { ok: false, skipped: "no-ports" };
    for (let attempt = 0; attempt < maxAttempts; attempt++) {
      if (token !== this._reconnectToken || this.session || !this.canAutoReconnect()) {
        break;
      }
      if (!ignoreManualFlag && isManualDisconnect(this.storage)) {
        lastResult = { ok: false, skipped: "manual-disconnect" };
        break;
      }

      let transport = known[0];
      if (attempt > 0) {
        try {
          const refreshed = await this.transportClass.findKnown();
          if (!refreshed.length) {
            lastResult = { ok: false, skipped: "no-ports" };
            break;
          }
          transport = refreshed[0];
        } catch (e) {
          lastResult = { ok: false, error: e, stage: "findKnown" };
          break;
        }
      }

      if (token !== this._reconnectToken) break;
      lastResult = await this._openAndStart(transport, { auto: true });
      if (lastResult.ok) return lastResult;

      const elapsed = Date.now() - startedAt;
      const hasMoreAttempts = attempt + 1 < maxAttempts;
      if (
        lastResult.stage === "open" &&
        isPortBusyError(lastResult.error) &&
        hasMoreAttempts &&
        elapsed < this.maxRetryMs
      ) {
        const waitMs = Math.min(
          this.retryDelaysMs[attempt],
          Math.max(0, this.maxRetryMs - elapsed),
        );
        if (waitMs > 0) await sleep(waitMs);
        continue;
      }
      break;
    }

    if (token === this._reconnectToken && !this.session) {
      this._setStatus("disconnected");
    }
    return lastResult;
  }

  async disconnect({ manual = false, reason = manual ? "manual" : "teardown" } = {}) {
    this._reconnectToken++;
    if (manual) {
      setManualDisconnect(true, this.storage);
    }

    const s = this.session;
    const t = this.transport;
    this.session = null;
    this.transport = null;

    if (this.onBeforeDisconnect) {
      try {
        await this.onBeforeDisconnect({ session: s, transport: t, reason, manual });
      } catch (e) {
        this.log("warn", "Before-disconnect cleanup failed: " + e.message);
      }
    }

    if (s) {
      try {
        await s.stop();
      } catch {
        // Ignore errors when stopping an already closed session.
      }
    }
    if (t) {
      try {
        await t.close();
      } catch {
        // Ignore errors when closing an already closed transport.
      }
    }

    this._setStatus("disconnected");
    if (this.onDisconnected) {
      this.onDisconnected({ reason, manual });
    }
  }

  teardown() {
    return this.disconnect({ manual: false, reason: "teardown" });
  }

  bindLifecycle(
    win = typeof window !== "undefined" ? window : null,
    nav = typeof navigator !== "undefined" ? navigator : null,
  ) {
    const onPageHide = () => {
      if (this.session || this.transport || this.connecting) {
        this.teardown();
      }
    };
    const onSerialConnect = () => {
      setManualDisconnect(false, this.storage);
      this.tryAutoReconnect({ ignoreManualFlag: true });
    };

    if (win && typeof win.addEventListener === "function") {
      win.addEventListener("pagehide", onPageHide);
    }
    const serial = nav && nav.serial;
    if (serial && typeof serial.addEventListener === "function") {
      serial.addEventListener("connect", onSerialConnect);
    }

    return () => {
      if (win && typeof win.removeEventListener === "function") {
        win.removeEventListener("pagehide", onPageHide);
      }
      if (serial && typeof serial.removeEventListener === "function") {
        serial.removeEventListener("connect", onSerialConnect);
      }
    };
  }
}
