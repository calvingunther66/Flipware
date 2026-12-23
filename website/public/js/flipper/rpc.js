// Flipware web installer: an RPC session with a Flipper over its USB serial
// port, the same protocol qFlipper and lab.flipper.net use.
//
// The port starts in the text CLI. `start_rpc_session` switches it to RPC:
// from then on both sides send length-delimited PB.Main messages (see
// protobuf.js). Each request carries a command id; the Flipper answers with
// the same id, in one message or several (has_next).
//
// The transport is anything with write(Uint8Array) -> Promise and
// onData(callback): WebSerialTransport below for the browser, a pty or a
// mock in the tests.
//
// SPDX-License-Identifier: GPL-3.0-or-later

import {
  encodeMain,
  decodeMain,
  STATUS,
  UPDATE_RESULT,
  REBOOT_MODE,
  INPUT_KEY,
  INPUT_TYPE,
  SCREEN_ORIENTATION,
} from "./protobuf.js";

export { INPUT_KEY, INPUT_TYPE, SCREEN_ORIENTATION };

export const USB_FILTER = { usbVendorId: 0x0483, usbProductId: 0x5740 };

// Largest file data in one PB_Storage.File (storage.options: max_size 512).
export const CHUNK = 512;

export class RpcError extends Error {
  constructor(command, status, response = null) {
    super(`${command}: ${STATUS[status] || "status " + status}`);
    this.command = command;
    this.status = STATUS[status] || String(status);
    this.response = response; // the error answer, which can carry content
  }
}

// The CLI never answered: most often the Flipper is PIN-locked (the USB CLI
// and RPC are closed while it is), or another program has the port.
export class NoCliError extends Error {}

function createAbortError(signal) {
  const reason = signal?.reason;
  if (reason && reason.name === "AbortError") return reason;
  if (typeof DOMException === "function") {
    return new DOMException("Operation cancelled.", "AbortError");
  }
  const err = new Error("Operation cancelled.");
  err.name = "AbortError";
  return err;
}

const PROMPT = new TextEncoder().encode(">:");
const ECHO = new TextEncoder().encode("start_rpc_session");

// First index of needle in hay at or after from, or -1.
function indexOf(hay, needle, from) {
  outer: for (let i = Math.max(0, from); i <= hay.length - needle.length; i++) {
    for (let j = 0; j < needle.length; j++) if (hay[i + j] !== needle[j]) continue outer;
    return i;
  }
  return -1;
}

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

function concat(a, b) {
  if (!a.length) return b;
  const out = new Uint8Array(a.length + b.length);
  out.set(a, 0);
  out.set(b, a.length);
  return out;
}

export class RpcSession {
  constructor(transport, { log = () => {}, timeout = 15000 } = {}) {
    this.t = transport;
    this.log = log;
    this.timeout = timeout;
    this.mode = "text";
    this.text = new Uint8Array(0);
    this.buf = new Uint8Array(0);
    this.nextId = 1;
    this.pending = new Map(); // commandId -> { parts, resolve, reject, timer, name }
    this.draining = new Set(); // aborted streaming commandIds whose trailing frames are discarded
    this.screenFrameListeners = new Set();
    this.closed = false;
    this.t.onData((d) => this._onData(d));
    if (this.t.onClose)
      this.t.onClose(() => this._fail(new Error("The Flipper was disconnected.")));
  }

  // The port went away: every command still waiting fails.
  _fail(err) {
    if (this.closed) return;
    this.closed = true;
    this.draining.clear();
    for (const [id, p] of this.pending) {
      clearTimeout(p.timer);
      p.reject(err);
      this.pending.delete(id);
    }
  }

  _onData(data) {
    if (this.mode === "text") {
      this.text = concat(this.text, data);
      if (this.textWaiter) this.textWaiter();
      return;
    }
    this.buf = concat(this.buf, data);
    for (;;) {
      let got;
      try {
        got = decodeMain(this.buf);
      } catch (e) {
        this.log("error", "Could not read an answer from the Flipper: " + e.message);
        this.buf = new Uint8Array(0);
        return;
      }
      if (!got) return;
      this.buf = this.buf.subarray(got.used);
      this._dispatch(got.message);
    }
  }

  onScreenFrame(cb) {
    this.screenFrameListeners.add(cb);
    return () => this.screenFrameListeners.delete(cb);
  }

  _dispatch(msg) {
    if (this.draining.has(msg.commandId)) {
      if (!msg.hasNext || msg.commandStatus) {
        this.draining.delete(msg.commandId);
      }
      // Refresh inactivity timers on queued commands while firmware finishes
      // draining trailing frames from an aborted read.
      for (const [pendingId, pending] of this.pending) {
        if (pending.timeoutMs && pending.timer) {
          clearTimeout(pending.timer);
          pending.timer = setTimeout(() => {
            this.pending.delete(pendingId);
            pending.reject(new Error(`${pending.name}: the Flipper did not answer`));
          }, pending.timeoutMs);
        }
      }
      return;
    }
    const p = this.pending.get(msg.commandId);
    if (!p) {
      if (msg.type === "guiScreenFrame" && !msg.commandStatus && msg.content) {
        for (const cb of this.screenFrameListeners) {
          try {
            cb(msg.content);
          } catch (e) {
            this.log("error", "Screen frame listener failed: " + e.message);
          }
        }
      }
      return;
    }
    if (msg.commandStatus) {
      this._settle(msg.commandId);
      p.reject(new RpcError(p.name, msg.commandStatus, msg));
      return;
    }
    if (p.onPart) {
      p.onPart(msg);
      if (this.pending.get(msg.commandId) !== p) {
        if (this.draining.has(msg.commandId) && (!msg.hasNext || msg.commandStatus)) {
          this.draining.delete(msg.commandId);
        }
        return;
      }
    } else {
      p.parts.push(msg);
    }
    if (!msg.hasNext) {
      this._settle(msg.commandId);
      p.resolve(p.parts);
    } else if (p.timeoutMs) {
      clearTimeout(p.timer);
      p.timer = setTimeout(() => {
        this.pending.delete(msg.commandId);
        p.reject(new Error(`${p.name}: the Flipper did not answer`));
      }, p.timeoutMs);
    }
  }

  _settle(id) {
    const p = this.pending.get(id);
    if (p) clearTimeout(p.timer);
    this.pending.delete(id);
  }

  // Wait until test(bytes received so far) returns something other than
  // false; resolves to that.
  _waitText(test, ms) {
    return new Promise((resolve, reject) => {
      const check = () => {
        const r = test(this.text);
        if (r !== false) {
          clearTimeout(timer);
          this.textWaiter = null;
          resolve(r);
        }
      };
      const timer = setTimeout(() => {
        this.textWaiter = null;
        reject(new NoCliError("no answer"));
      }, ms);
      this.textWaiter = check;
      check();
    });
  }

  // Switch the port from the CLI to RPC and check the Flipper answers.
  async start() {
    const enc = new TextEncoder();
    // Wake the CLI and wait for its prompt; carry on without one, since some
    // shells only print it after the banner.
    await this.t.write(enc.encode("\r"));
    try {
      await this._waitText((b) => indexOf(b, PROMPT, 0) >= 0 || false, 2500);
    } catch (e) {
      this.log("debug", "No CLI prompt seen; trying RPC anyway");
    }
    const mark = this.text.length;
    await this.t.write(enc.encode("start_rpc_session\r"));
    // The CLI echoes the command and a line break; RPC starts right after.
    const start = await this._waitText((b) => {
      const i = indexOf(b, ECHO, mark);
      if (i < 0) return false;
      const nl = b.indexOf(0x0a, i + ECHO.length);
      return nl < 0 ? false : nl + 1;
    }, 4000);
    const rest = this.text.subarray(start);
    this.mode = "rpc";
    this.text = new Uint8Array(0);
    if (rest.length) this._onData(rest);
    await this.ping();
  }

  request(type, args = {}, { timeout, onPart, signal = null, drainOnAbort = false } = {}) {
    if (this.closed) return Promise.reject(new Error("The connection is closed"));
    if (signal?.aborted) return Promise.reject(createAbortError(signal));
    const commandId = this.nextId++;
    const timeoutMs = timeout || this.timeout;
    return new Promise((resolve, reject) => {
      let onAbort = null;
      const cleanupAbort = () => {
        if (signal && onAbort) {
          signal.removeEventListener("abort", onAbort);
          onAbort = null;
        }
      };
      const timer = setTimeout(() => {
        cleanupAbort();
        this.pending.delete(commandId);
        reject(new Error(`${type}: the Flipper did not answer`));
      }, timeoutMs);
      this.pending.set(commandId, {
        parts: [],
        resolve: (val) => {
          cleanupAbort();
          resolve(val);
        },
        reject: (err) => {
          cleanupAbort();
          reject(err);
        },
        timer,
        timeoutMs,
        onPart,
        name: type,
      });
      if (signal) {
        onAbort = () => {
          if (!this.pending.has(commandId)) return;
          this._settle(commandId);
          cleanupAbort();
          if (drainOnAbort) this.draining.add(commandId);
          reject(createAbortError(signal));
        };
        signal.addEventListener("abort", onAbort, { once: true });
      }
      this.t.write(encodeMain({ commandId, type, args })).catch((e) => {
        cleanupAbort();
        this._settle(commandId);
        reject(e);
      });
    });
  }

  async ping() {
    const data = new Uint8Array([0x46, 0x4c, 0x50, 0x57]); // "FLPW"
    const [res] = await this.request("systemPingRequest", { data }, { timeout: 4000 });
    const back = res.content && res.content.data;
    if (!back || back.length !== data.length || back.some((b, i) => b !== data[i])) {
      throw new Error("The Flipper answered the ping with the wrong data");
    }
  }

  async deviceInfo() {
    const parts = await this.request("systemDeviceInfoRequest");
    const info = {};
    for (const p of parts) if (p.content && p.content.key) info[p.content.key] = p.content.value;
    return info;
  }

  async powerInfo() {
    const parts = await this.request("systemPowerInfoRequest");
    const info = {};
    for (const p of parts) if (p.content && p.content.key) info[p.content.key] = p.content.value;
    return info;
  }

  async protobufVersion() {
    const [res] = await this.request("systemProtobufVersionRequest");
    return res.content;
  }

  async storageInfo(path) {
    const [res] = await this.request("storageInfoRequest", { path });
    return res.content;
  }

  // [] when the path does not exist or storage is not ready.
  async listOrEmpty(path) {
    try {
      const parts = await this.request("storageListRequest", { path });
      const files = [];
      for (const p of parts) {
        if (p.content && Array.isArray(p.content.file)) files.push(...p.content.file);
      }
      return files;
    } catch (e) {
      if (
        e instanceof RpcError &&
        (e.status === "ERROR_STORAGE_NOT_EXIST" || e.status === "ERROR_STORAGE_NOT_READY")
      ) {
        return [];
      }
      throw e;
    }
  }

  // null when the path does not exist.
  async stat(path) {
    try {
      const [res] = await this.request("storageStatRequest", { path });
      return res.content.file;
    } catch (e) {
      if (e instanceof RpcError && e.status === "ERROR_STORAGE_NOT_EXIST") return null;
      throw e;
    }
  }

  async list(path, { includeMd5 = false, filterMaxSize = 0 } = {}) {
    const parts = await this.request("storageListRequest", { path, includeMd5, filterMaxSize });
    const files = [];
    for (const p of parts) {
      if (p.content && Array.isArray(p.content.file)) files.push(...p.content.file);
    }
    return files;
  }

  // List a directory; returns null when the path does not exist.
  async listDir(path, { includeMd5 = false, filterMaxSize = 0 } = {}) {
    try {
      return await this.list(path, { includeMd5, filterMaxSize });
    } catch (e) {
      if (e instanceof RpcError && e.status === "ERROR_STORAGE_NOT_EXIST") return null;
      throw e;
    }
  }

  // Read a whole file into a Uint8Array.
  async readFile(path, onProgress = () => {}, { signal = null } = {}) {
    if (signal?.aborted) throw createAbortError(signal);
    const progress = typeof onProgress === "function" ? onProgress : () => {};
    const chunks = [];
    let total = 0;
    await this.request(
      "storageReadRequest",
      { path },
      {
        timeout: 60000,
        signal,
        drainOnAbort: true,
        onPart: (msg) => {
          if (signal?.aborted) return;
          const data = msg.content && msg.content.file && msg.content.file.data;
          if (data && data.length) {
            chunks.push(data);
            total += data.length;
          }
          progress(total);
        },
      },
    );
    if (signal?.aborted) throw createAbortError(signal);
    const out = new Uint8Array(total);
    let off = 0;
    for (const c of chunks) {
      out.set(c, off);
      off += c.length;
    }
    return out;
  }

  async delete(path, recursive = false) {
    await this.request("storageDeleteRequest", { path, recursive }, { timeout: 60000 });
  }

  // Delete a file or folder; one that is already gone is fine.
  async deletePath(path, { recursive = false } = {}) {
    try {
      await this.request("storageDeleteRequest", { path, recursive }, { timeout: 60000 });
    } catch (e) {
      if (!(e instanceof RpcError && e.status === "ERROR_STORAGE_NOT_EXIST")) throw e;
    }
  }

  // Rename or move a file or folder on the Flipper's storage.
  async rename(oldPath, newPath) {
    await this.request("storageRenameRequest", { oldPath, newPath }, { timeout: 60000 });
  }

  async backupCreate(archivePath) {
    await this.request("storageBackupCreateRequest", { archivePath }, { timeout: 120000 });
  }

  async backupRestore(archivePath) {
    await this.request("storageBackupRestoreRequest", { archivePath }, { timeout: 120000 });
  }

  // Extract a .tar or .tar.gz archive on the Flipper's SD card (protobuf >= 0.23).
  async tarExtract(tarPath, outPath) {
    await this.request("storageTarExtractRequest", { tarPath, outPath }, { timeout: 300000 });
  }

  // Make a folder; one that is already there is fine.
  async mkdir(path) {
    try {
      await this.request("storageMkdirRequest", { path });
    } catch (e) {
      if (!(e instanceof RpcError && e.status === "ERROR_STORAGE_EXIST")) throw e;
    }
  }

  // Delete a file or folder; one that is already gone is fine.
  async remove(path, { recursive = false } = {}) {
    try {
      await this.request("storageDeleteRequest", { path, recursive });
    } catch (e) {
      if (!(e instanceof RpcError && e.status === "ERROR_STORAGE_NOT_EXIST")) throw e;
    }
  }

  async md5(path) {
    const [res] = await this.request("storageMd5sumRequest", { path }, { timeout: 120000 });
    return res.content.md5sum;
  }

  // Launch an application (by built-in name or /ext/*.fap path) on the Flipper.
  async appStart(name, args = "") {
    await this.request("appStartRequest", { name, args });
  }

  async startScreenStream() {
    await this.request("guiStartScreenStreamRequest");
  }

  async stopScreenStream() {
    await this.request("guiStopScreenStreamRequest", {}, { timeout: 3000 });
  }

  async sendInputEvent(key, type) {
    const k = typeof key === "string" ? INPUT_KEY[key] : key;
    const t = typeof type === "string" ? INPUT_TYPE[type] : type;
    if (k === undefined) throw new Error("Unknown input key: " + key);
    if (t === undefined) throw new Error("Unknown input type: " + type);
    await this.request("guiSendInputEventRequest", { key: k, type: t });
  }

  async startVirtualDisplay({ firstFrame = null, sendInput = false } = {}) {
    const args = { sendInput: !!sendInput };
    if (firstFrame) {
      const frame =
        firstFrame instanceof Uint8Array
          ? { data: firstFrame, orientation: SCREEN_ORIENTATION.HORIZONTAL }
          : {
              data: firstFrame.data,
              orientation: firstFrame.orientation ?? SCREEN_ORIENTATION.HORIZONTAL,
            };
      if (!(frame.data instanceof Uint8Array) || frame.data.length !== 1024) {
        throw new Error(
          `Virtual Display frame must be 1024 bytes (got ${frame.data ? frame.data.length : 0})`,
        );
      }
      args.firstFrame = frame;
    }
    await this.request("guiStartVirtualDisplayRequest", args);
  }

  // Send a 1024-byte XBM frame to an active Virtual Display without waiting
  // for a reply (firmware rpc_system_gui_virtual_display_frame_process does not
  // respond to incoming guiScreenFrame packets).
  async sendVirtualDisplayFrame(data, orientation = SCREEN_ORIENTATION.HORIZONTAL) {
    if (this.closed) throw new Error("The connection is closed");
    if (!(data instanceof Uint8Array) || data.length !== 1024) {
      throw new Error(`Virtual Display frame must be 1024 bytes (got ${data ? data.length : 0})`);
    }
    await this.t.write(
      encodeMain({ commandId: 0, type: "guiScreenFrame", args: { data, orientation } }),
    );
  }

  async stopVirtualDisplay() {
    if (this.closed) return;
    try {
      await this.request("guiStopVirtualDisplayRequest", {}, { timeout: 3000 });
    } catch (e) {
      if (e instanceof RpcError && e.status === "ERROR_VIRTUAL_DISPLAY_NOT_STARTED") return;
      throw e;
    }
  }

  async startApp(name, args = "") {
    if (!name || typeof name !== "string") {
      throw new Error("App name or path is required");
    }
    await this.request("appStartRequest", { name, args });
  }

  // Write a whole file. The Flipper answers once, after the last chunk, or
  // early with an error; an early error stops the write.
  async writeFile(path, data, onProgress = () => {}, { signal = null } = {}) {
    if (this.closed) throw new Error("The connection is closed");
    if (signal?.aborted) throw createAbortError(signal);
    const progress = typeof onProgress === "function" ? onProgress : () => {};
    const commandId = this.nextId++;
    const total = data.length;
    const done = new Promise((resolve, reject) => {
      this.pending.set(commandId, {
        parts: [],
        resolve,
        reject,
        timer: null,
        name: "storageWriteRequest " + path,
      });
    });
    // The answer may already be an error; it is handled by the await below.
    done.catch(() => {});
    // Send the chunks in batches: fewer serial writes, same bytes.
    const BATCH = 16;
    let off = 0;
    let lastSent = false;
    let sentAny = false;
    let aborted = false;
    while (!lastSent) {
      if (signal?.aborted) {
        aborted = true;
        break;
      }
      const msgs = [];
      for (let i = 0; i < BATCH && !lastSent; i++) {
        const chunk = data.subarray(off, off + CHUNK);
        off += chunk.length;
        const hasNext = off < total;
        msgs.push(
          encodeMain({
            commandId,
            hasNext,
            type: "storageWriteRequest",
            args: { path, data: chunk },
          }),
        );
        if (!hasNext) lastSent = true;
      }
      let len = 0;
      for (const m of msgs) len += m.length;
      const out = new Uint8Array(len);
      let o = 0;
      for (const m of msgs) {
        out.set(m, o);
        o += m.length;
      }
      try {
        await this.t.write(out);
      } catch (e) {
        this._settle(commandId);
        throw e;
      }
      sentAny = true;
      progress(off, total);
      // An error answer ends the command on the Flipper; sending more chunks
      // would start the file again, so stop here.
      if (!this.pending.has(commandId)) break;
    }
    if (aborted) {
      if (sentAny && !lastSent && this.pending.has(commandId) && !this.closed) {
        const closeFrame = encodeMain({
          commandId,
          hasNext: false,
          type: "storageWriteRequest",
          args: { path, data: new Uint8Array(0) },
        });
        try {
          await this.t.write(closeFrame);
          const p = this.pending.get(commandId);
          if (p) {
            p.timer = setTimeout(() => {
              this.pending.delete(commandId);
              p.reject(new Error(`Writing ${path}: the Flipper did not answer`));
            }, this.timeout);
          }
          await done;
        } catch {
          this._settle(commandId);
        }
      } else {
        this._settle(commandId);
      }
      throw createAbortError(signal);
    }
    const p = this.pending.get(commandId);
    if (p) {
      p.timer = setTimeout(() => {
        this.pending.delete(commandId);
        p.reject(new Error(`Writing ${path}: the Flipper did not answer`));
      }, this.timeout);
    }
    await done;
  }

  // Ask the updater to check the package; resolves to the result name.
  async prepareUpdate(manifestPath) {
    let res;
    try {
      [res] = await this.request(
        "systemUpdateRequest",
        { updateManifest: manifestPath },
        { timeout: 30000 },
      );
    } catch (e) {
      // A refusal comes as ERROR_INVALID_PARAMETERS with the reason inside.
      if (!(e instanceof RpcError) || !e.response || e.response.type !== "systemUpdateResponse")
        throw e;
      res = e.response;
    }
    const code = res.content ? res.content.code : 0;
    return UPDATE_RESULT[code] || "code " + code;
  }

  // Restart into the updater, OS, or DFU. The Flipper drops off USB without answering.
  async _sendReboot(mode) {
    if (this.closed) throw new Error("The connection is closed");
    const commandId = this.nextId++;
    await this.t.write(encodeMain({ commandId, type: "systemRebootRequest", args: { mode } }));
    this.closed = true;
  }

  async rebootToUpdate() {
    await this._sendReboot(REBOOT_MODE.UPDATE);
  }

  async rebootToOs() {
    await this._sendReboot(REBOOT_MODE.OS);
  }

  async rebootToDfu() {
    await this._sendReboot(REBOOT_MODE.DFU);
  }

  // Wipe internal storage and restart into the OS. The Flipper drops off USB without answering.
  async factoryReset() {
    if (this.closed) throw new Error("The connection is closed");
    const commandId = this.nextId++;
    await this.t.write(encodeMain({ commandId, type: "systemFactoryResetRequest" }));
    this.closed = true;
  }

  async stop() {
    if (this.closed) return;
    try {
      await this.request("stopSession", {}, { timeout: 2000 });
    } catch (e) {
      // Older firmware closes without answering.
    }
    this.closed = true;
  }
}

// Web Serial transport for the browser.
export class WebSerialTransport {
  constructor(port) {
    this.port = port;
    this.listeners = [];
    this.closeListeners = [];
    this.reading = false;
    this.closing = false;
  }

  static supported() {
    return typeof navigator !== "undefined" && "serial" in navigator;
  }

  // Ask the user to pick the Flipper (needs a click), or reuse a port they
  // already allowed.
  static async request() {
    const port = await navigator.serial.requestPort({ filters: [USB_FILTER] });
    return new WebSerialTransport(port);
  }

  // Return previously granted Flipper ports without opening the browser picker.
  static async findKnown() {
    if (!WebSerialTransport.supported() || typeof navigator.serial.getPorts !== "function")
      return [];
    const ports = await navigator.serial.getPorts();
    return ports
      .filter((port) => {
        if (typeof port.getInfo !== "function") return false;
        const info = port.getInfo();
        return (
          info &&
          info.usbVendorId === USB_FILTER.usbVendorId &&
          info.usbProductId === USB_FILTER.usbProductId
        );
      })
      .map((port) => new WebSerialTransport(port));
  }

  async open() {
    // The Flipper's port is USB CDC: the baud rate is ignored, but required.
    await this.port.open({ baudRate: 230400, bufferSize: 65536 });
    try {
      await this.port.setSignals({ dataTerminalReady: true });
    } catch (e) {
      // Not every platform lets us set it; the CLI still answers.
    }
    this.writer = this.port.writable.getWriter();
    this._readLoop();
  }

  async _readLoop() {
    this.reading = true;
    while (this.reading && this.port.readable) {
      this.reader = this.port.readable.getReader();
      try {
        for (;;) {
          const { value, done } = await this.reader.read();
          if (done) break;
          if (value) for (const cb of this.listeners) cb(value);
        }
      } catch (e) {
        // The device went away (it restarts into the updater) or the read
        // was cancelled.
        this.reading = false;
      } finally {
        this.reader.releaseLock();
      }
      if (!this.port.readable) break;
    }
    if (!this.closing) for (const cb of this.closeListeners) cb();
  }

  onClose(cb) {
    this.closeListeners.push(cb);
  }

  onData(cb) {
    this.listeners.push(cb);
  }

  async write(data) {
    await this.writer.write(data);
  }

  async close() {
    this.closing = true;
    this.reading = false;
    try {
      if (this.reader) await this.reader.cancel();
    } catch (e) {}
    try {
      this.writer.releaseLock();
    } catch (e) {}
    try {
      await this.port.close();
    } catch (e) {}
  }
}

export { sleep };
