// Flipware web CLI: interactive raw serial terminal session with a Flipper Zero
// over Web Serial, keeping the port in text CLI mode instead of binary RPC.
//
// Wakes the `>:` prompt with SOH (0x01). If the Flipper is currently in binary
// RPC mode (for example right after using /files/ or /update/), falls back to
// sending a protobuf `stopSession` frame and retries the prompt wake.
//
// SPDX-License-Identifier: GPL-3.0-or-later

import { encodeMain } from "./protobuf.js";
import { NoCliError } from "./rpc.js";

export const CLI_PROMPT = ">:";

const PROMPT_BYTES = new TextEncoder().encode(CLI_PROMPT);
const WAKE_BYTE = new Uint8Array([0x01]);
const CTRL_C_BYTE = new Uint8Array([0x03]);

function indexOfBytes(hay, needle, from = 0) {
  outer: for (let i = Math.max(0, from); i <= hay.length - needle.length; i++) {
    for (let j = 0; j < needle.length; j++) {
      if (hay[i + j] !== needle[j]) continue outer;
    }
    return i;
  }
  return -1;
}

function concatBytes(a, b) {
  if (!a.length) return b;
  if (!b.length) return a;
  const out = new Uint8Array(a.length + b.length);
  out.set(a, 0);
  out.set(b, a.length);
  return out;
}

export class CliSession {
  constructor(transport, { log = () => {} } = {}) {
    this.t = transport;
    this.log = log;
    this.closed = false;
    this.dataListeners = new Set();
    this.closeListeners = new Set();
    this._encoder = new TextEncoder();
    this._decoder = new TextDecoder("utf-8", { fatal: false });
    this._probeBuf = new Uint8Array(0);
    this._probing = false;
    this._probeWaiter = null;

    this.t.onData((chunk) => this._onRawData(chunk));
    if (typeof this.t.onClose === "function") {
      this.t.onClose(() => this._handleClose());
    }
  }

  onData(cb) {
    this.dataListeners.add(cb);
    return () => this.dataListeners.delete(cb);
  }

  onClose(cb) {
    this.closeListeners.add(cb);
    return () => this.closeListeners.delete(cb);
  }

  _onRawData(chunk) {
    const bytes = chunk instanceof Uint8Array ? chunk : new Uint8Array(chunk);
    if (this._probing) {
      this._probeBuf = concatBytes(this._probeBuf, bytes);
      if (this._probeWaiter) this._probeWaiter();
    }
    const text = this._decoder.decode(bytes, { stream: true });
    if (text) {
      for (const cb of this.dataListeners) {
        try {
          cb(text);
        } catch (e) {
          this.log("error", "CLI data listener failed: " + e.message);
        }
      }
    }
  }

  _handleClose() {
    if (this.closed) return;
    this.closed = true;
    this._probing = false;
    if (this._probeWaiter) {
      const waiter = this._probeWaiter;
      this._probeWaiter = null;
      waiter(new Error("The Flipper was disconnected."));
    }
    for (const cb of this.closeListeners) {
      try {
        cb();
      } catch (e) {
        this.log("error", "CLI close listener failed: " + e.message);
      }
    }
  }

  _waitForPrompt(fromIndex, timeoutMs) {
    return new Promise((resolve, reject) => {
      const check = (err) => {
        if (err) {
          clearTimeout(timer);
          this._probeWaiter = null;
          reject(err);
          return;
        }
        if (indexOfBytes(this._probeBuf, PROMPT_BYTES, fromIndex) >= 0) {
          clearTimeout(timer);
          this._probeWaiter = null;
          resolve(true);
        }
      };
      const timer = setTimeout(() => {
        this._probeWaiter = null;
        reject(new NoCliError("No CLI prompt received."));
      }, timeoutMs);
      this._probeWaiter = check;
      check();
    });
  }

  // Wake the Flipper's text CLI (`>:`). If the port is still in binary RPC
  // mode, send a protobuf `stopSession` frame to return to CLI and retry.
  async start({ promptTimeoutMs = 2000, stopTimeoutMs = 2000 } = {}) {
    if (this.closed) throw new Error("The CLI session is closed.");
    this._probing = true;
    this._probeBuf = new Uint8Array(0);
    try {
      this.log("debug", "Waking Flipper CLI prompt (0x01)");
      await this.t.write(WAKE_BYTE);
      try {
        await this._waitForPrompt(0, promptTimeoutMs);
        return;
      } catch (err) {
        if (!(err instanceof NoCliError) || this.closed) throw err;
      }

      this.log("debug", "No CLI prompt seen; sending RPC stopSession to exit RPC mode");
      const mark = this._probeBuf.length;
      await this.t.write(encodeMain({ commandId: 1, type: "stopSession", args: {} }));
      await this.t.write(WAKE_BYTE);
      await this._waitForPrompt(mark, stopTimeoutMs);
    } finally {
      this._probing = false;
      this._probeBuf = new Uint8Array(0);
    }
  }

  async write(data) {
    if (this.closed) throw new Error("The CLI session is closed.");
    const bytes = typeof data === "string" ? this._encoder.encode(data) : data;
    await this.t.write(bytes);
  }

  async sendCtrlC() {
    await this.write(CTRL_C_BYTE);
  }

  // Interrupt any running command with Ctrl+C (0x03) before closing.
  async stop() {
    if (this.closed) return;
    this.closed = true;
    this._probing = false;
    this._probeWaiter = null;
    try {
      await this.t.write(CTRL_C_BYTE);
    } catch (e) {
      // Port may already be closed or disconnected.
    }
    try {
      this._decoder.decode();
    } catch (e) {}
  }
}
