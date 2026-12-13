// A pretend Flipper for the installer tests: the text CLI up to
// `start_rpc_session`, then RPC decoded and encoded with protobufjs from the
// firmware's own .proto files (assets/protobuf), so the installer's hand-written
// codec is checked against an independent one. Storage is a Map of paths.
import path from "node:path";
import { createHash } from "node:crypto";
import { fileURLToPath } from "node:url";
import protobuf from "protobufjs";

const here = path.dirname(fileURLToPath(import.meta.url));
export const PROTO_DIR = path.resolve(here, "../../assets/protobuf");

export async function loadProto() {
  const root = new protobuf.Root();
  root.resolvePath = (origin, target) => path.join(PROTO_DIR, path.basename(target));
  await root.load("flipper.proto", { keepCase: false });
  return root;
}

const STATUS = { OK: 0, ERROR: 1, EXIST: 6, NOT_EXIST: 7, INVALID_PARAMETERS: 15, NOT_READY: 5 };

export class MockFlipper {
  constructor(root, opts = {}) {
    this.Main = root.lookupType("PB.Main");
    this.opts = {
      target: "7",
      locked: false,
      sd: true,
      freeSpace: 2 ** 31,
      corruptOnce: null,
      failWriteAt: null,
      failScreenStream: false,
      failStopScreenStream: false,
      failInputEvent: false,
      screenOrientation: 0,
      chunkOut: 7,
      firmwareOrigin: "Momentum",
      firmwareVersion: "mntm-012",
      ...opts,
    };
    this.files = new Map(); // path -> Uint8Array
    this.dirs = new Set(["/ext", "/int"]);
    this.mode = "text";
    this.inText = "";
    this.inBuf = Buffer.alloc(0);
    this.writing = null; // { id, path, parts }
    this.rebooted = null;
    this.updateRequested = null;
    this.screenStreaming = false;
    this.inputEvents = [];
    this.frameCounter = 0;
    this.listeners = [];
    this.received = []; // decoded requests, for assertions
    this.corrupted = new Set();
  }

  // ---- transport side (what the installer sees) ----
  onData(cb) {
    this.listeners.push(cb);
  }
  async write(data) {
    if (this.rebooted !== null) throw new Error("device lost");
    this._feed(Buffer.from(data));
  }

  _send(bytes) {
    // Deliver in odd-sized pieces, on later ticks, like USB does.
    const b = Uint8Array.from(bytes);
    const n = this.opts.chunkOut;
    for (let i = 0; i < b.length; i += n) {
      const piece = b.slice(i, i + n);
      setImmediate(() => this.listeners.forEach((cb) => cb(piece)));
    }
  }

  _feed(buf) {
    if (this.mode === "text") {
      if (this.opts.locked) return; // the USB CLI is closed while PIN-locked
      const s = buf.toString("latin1");
      for (const ch of s) {
        if (ch === "\r") {
          const line = this.inText;
          this.inText = "";
          this._send(Buffer.from(line + "\r\n", "latin1"));
          if (line === "start_rpc_session") {
            this.mode = "rpc";
            return; // anything after the \r in this write is RPC (not used)
          }
          this._send(Buffer.from("\r\n╔═ Flipper banner ═╗\r\n>: \x07", "utf8"));
        } else {
          this.inText += ch;
        }
      }
      return;
    }
    this.inBuf = Buffer.concat([this.inBuf, buf]);
    for (;;) {
      const r = protobuf.Reader.create(this.inBuf);
      let len;
      try {
        len = r.uint32();
      } catch (e) {
        return;
      }
      if (r.pos + len > this.inBuf.length) return;
      const msg = this.Main.decode(this.inBuf.subarray(r.pos, r.pos + len));
      this.inBuf = this.inBuf.subarray(r.pos + len);
      this.received.push(msg);
      this._handle(msg);
    }
  }

  _reply(commandId, content = { empty: {} }, { status = 0, hasNext = false } = {}) {
    const m = this.Main.create({ commandId, commandStatus: status, hasNext, ...content });
    this._send(this.Main.encodeDelimited(m).finish());
  }

  pushScreenFrame(data = null, orientation = this.opts.screenOrientation) {
    this.frameCounter++;
    const buf = data || Buffer.alloc(1024, 0);
    if (!data) {
      buf[0] = this.frameCounter & 0xff;
      buf[1] = 0xaa;
    }
    this._reply(0, { guiScreenFrame: { data: buf, orientation } });
  }

  _handle(m) {
    const id = m.commandId;
    if (this.writing && (m.content !== "storageWriteRequest" || m.commandId !== this.writing.id)) {
      this.writing = null; // interrupted
    }
    switch (m.content) {
      case "systemPingRequest":
        return this._reply(id, { systemPingResponse: { data: m.systemPingRequest.data } });
      case "systemDeviceInfoRequest": {
        const kv = [
          ["hardware_name", "Testy"],
          ["hardware_target", this.opts.target],
          ["firmware_origin_fork", this.opts.firmwareOrigin],
          ["firmware_version", this.opts.firmwareVersion],
          ["firmware_api_major", "87"],
          ["firmware_api_minor", "4"],
        ];
        kv.forEach(([key, value], i) =>
          this._reply(id, { systemDeviceInfoResponse: { key, value } }, { hasNext: i < kv.length - 1 })
        );
        return;
      }
      case "systemProtobufVersionRequest":
        return this._reply(id, { systemProtobufVersionResponse: { major: 0, minor: 25 } });
      case "storageInfoRequest":
        if (!this.opts.sd) return this._reply(id, undefined, { status: STATUS.NOT_READY });
        return this._reply(id, { storageInfoResponse: { totalSpace: 2 ** 34, freeSpace: this.opts.freeSpace } });
      case "storageStatRequest": {
        const p = m.storageStatRequest.path;
        if (this.dirs.has(p)) return this._reply(id, { storageStatResponse: { file: { type: 1, name: p } } });
        if (this.files.has(p)) return this._reply(id, { storageStatResponse: { file: { type: 0, name: p, size: this.files.get(p).length } } });
        return this._reply(id, undefined, { status: STATUS.NOT_EXIST });
      }
      case "storageMkdirRequest": {
        const p = m.storageMkdirRequest.path;
        if (this.dirs.has(p)) return this._reply(id, undefined, { status: STATUS.EXIST });
        if (!this.dirs.has(path.posix.dirname(p))) return this._reply(id, undefined, { status: STATUS.NOT_EXIST });
        this.dirs.add(p);
        return this._reply(id);
      }
      case "storageWriteRequest": {
        const w = m.storageWriteRequest;
        if (!this.writing) {
          if (!this.dirs.has(path.posix.dirname(w.path))) {
            return this._reply(id, undefined, { status: STATUS.NOT_EXIST });
          }
          this.writing = { id, path: w.path, parts: [], size: 0 };
        }
        const data = w.file && w.file.data ? Buffer.from(w.file.data) : Buffer.alloc(0);
        if (data.length > 512) throw new Error("chunk over 512 bytes");
        this.writing.parts.push(data);
        this.writing.size += data.length;
        if (this.opts.failWriteAt !== null && this.writing.size >= this.opts.failWriteAt) {
          this.writing = null;
          this.opts.failWriteAt = null;
          return this._reply(id, undefined, { status: 11 /* STORAGE_INTERNAL */ });
        }
        if (!m.hasNext) {
          let all = Buffer.concat(this.writing.parts);
          const name = path.posix.basename(this.writing.path);
          if (this.opts.corruptOnce === name && !this.corrupted.has(name)) {
            this.corrupted.add(name);
            all = Buffer.from(all);
            all[0] ^= 0xff;
          }
          this.files.set(this.writing.path, new Uint8Array(all));
          this.writing = null;
          this._reply(id);
        }
        return;
      }
      case "storageMd5sumRequest": {
        const f = this.files.get(m.storageMd5sumRequest.path);
        if (!f) return this._reply(id, undefined, { status: STATUS.NOT_EXIST });
        return this._reply(id, { storageMd5sumResponse: { md5sum: createHash("md5").update(f).digest("hex") } });
      }
      case "systemUpdateRequest": {
        const p = m.systemUpdateRequest.updateManifest;
        this.updateRequested = p;
        const ok = this.files.has(p);
        return this._reply(id, { systemUpdateResponse: { code: ok ? 0 : 2 } }, { status: ok ? 0 : STATUS.INVALID_PARAMETERS });
      }
      case "systemRebootRequest":
        this.rebooted = m.systemRebootRequest.mode || 0;
        return;
      case "guiStartScreenStreamRequest":
        if (this.opts.failScreenStream) return this._reply(id, undefined, { status: STATUS.ERROR });
        this.screenStreaming = true;
        this._reply(id);
        this.pushScreenFrame();
        return;
      case "guiStopScreenStreamRequest":
        if (this.opts.failStopScreenStream) return this._reply(id, undefined, { status: STATUS.ERROR });
        this.screenStreaming = false;
        return this._reply(id);
      case "guiSendInputEventRequest": {
        if (this.opts.failInputEvent) return this._reply(id, undefined, { status: STATUS.ERROR });
        const ev = m.guiSendInputEventRequest;
        this.inputEvents.push({ key: ev.key || 0, type: ev.type || 0 });
        this._reply(id);
        // Emit an updated frame on RELEASE to simulate device UI reacting.
        if (this.screenStreaming && ev.type === 1) this.pushScreenFrame();
        return;
      }
      case "stopSession":
        this.mode = "text";
        return this._reply(id);
      default:
        return this._reply(id, undefined, { status: 3 /* NOT_IMPLEMENTED */ });
    }
  }
}
