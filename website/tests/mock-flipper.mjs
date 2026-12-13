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

const STATUS = { OK: 0, ERROR: 1, NOT_IMPLEMENTED: 3, NOT_READY: 5, EXIST: 6, NOT_EXIST: 7, INVALID_PARAMETERS: 15, DIR_NOT_EMPTY: 18 };

export class MockFlipper {
  constructor(root, opts = {}) {
    this.Main = root.lookupType("PB.Main");
    this.opts = {
      target: "7",
      region: "0",
      locked: false,
      sd: true,
      totalSpace: 2 ** 34,
      freeSpace: 2 ** 31,
      intTotal: 256 * 1024,
      intFree: 128 * 1024,
      intFail: false,
      batteryLevel: 85,
      chargeState: "discharging",
      powerInfoNotImplemented: false,
      firmwareBuildDate: "2026-11-18",
      radioAlive: true,
      radioStackMajor: "1",
      radioStackMinor: "20",
      radioStackSub: "0",
      radioStackType: "1",
      extFiles: [
        { type: 1, name: "apps" },
        { type: 0, name: "Manifest", size: 4096 },
        { type: 1, name: "subghz" },
      ],
      protobufVersion: { major: 0, minor: 25 },
      updateResult: null,
      corruptOnce: null,
      failWriteAt: null,
      failWritePath: null,
      screenStreamError: null,
      stopScreenStreamError: null,
      initialFrame: undefined,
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
    this.streaming = false;
    this.rebooted = null;
    this.updateRequested = null;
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

  sendScreenFrame(data, orientation = 0) {
    const bytes = data || Buffer.alloc(1024, 0xaa);
    this._reply(0, { guiScreenFrame: { data: bytes, orientation } });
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
          ["hardware_region", String(this.opts.region)],
          ["firmware_origin_fork", this.opts.firmwareOrigin],
          ["firmware_version", this.opts.firmwareVersion],
          ["firmware_api_major", "87"],
          ["firmware_api_minor", "4"],
        ];
        if (this.opts.firmwareBuildDate) kv.push(["firmware_build_date", this.opts.firmwareBuildDate]);
        if (this.opts.radioAlive === true) {
          kv.push(
            ["radio_alive", "true"],
            ["radio_stack_major", String(this.opts.radioStackMajor)],
            ["radio_stack_minor", String(this.opts.radioStackMinor)],
            ["radio_stack_sub", String(this.opts.radioStackSub)],
            ["radio_stack_type", String(this.opts.radioStackType)],
          );
        } else if (this.opts.radioAlive === false) {
          kv.push(["radio_alive", "false"]);
        }
        kv.forEach(([key, value], i) =>
          this._reply(id, { systemDeviceInfoResponse: { key, value } }, { hasNext: i < kv.length - 1 })
        );
        return;
      }
      case "systemPowerInfoRequest": {
        if (this.opts.powerInfoNotImplemented) return this._reply(id, undefined, { status: 3 /* NOT_IMPLEMENTED */ });
        const kv = [
          ["charge_level", String(this.opts.batteryLevel)],
          ["charge_state", String(this.opts.chargeState)],
          ["battery_health", "99"],
          ["battery_cycles", "42"],
        ];
        kv.forEach(([key, value], i) =>
          this._reply(id, { systemPowerInfoResponse: { key, value } }, { hasNext: i < kv.length - 1 })
        );
        return;
      }
      case "systemProtobufVersionRequest":
        if (this.opts.protobufVersion === null) {
          return this._reply(id, undefined, { status: STATUS.NOT_IMPLEMENTED });
        }
        if (typeof this.opts.protobufVersion === "number") {
          return this._reply(id, undefined, { status: this.opts.protobufVersion });
        }
        if (this.opts.protobufVersion === "empty") {
          return this._reply(id);
        }
        return this._reply(id, { systemProtobufVersionResponse: this.opts.protobufVersion });
      case "storageInfoRequest":
        if (m.storageInfoRequest.path === "/int") {
          if (this.opts.intFail) return this._reply(id, undefined, { status: STATUS.NOT_READY });
          return this._reply(id, { storageInfoResponse: { totalSpace: this.opts.intTotal, freeSpace: this.opts.intFree } });
        }
        if (!this.opts.sd) return this._reply(id, undefined, { status: STATUS.NOT_READY });
        return this._reply(id, { storageInfoResponse: { totalSpace: this.opts.totalSpace, freeSpace: this.opts.freeSpace } });
      case "storageListRequest": {
        const p = m.storageListRequest.path;
        if (p === "/ext") {
          if (!this.opts.sd) return this._reply(id, undefined, { status: STATUS.NOT_READY });
          const files = this.opts.extFiles || [];
          if (!files.length) return this._reply(id, { empty: {} });
          // Send in chunks of 2 to exercise multi-part hasNext responses.
          for (let i = 0; i < files.length; i += 2) {
            const batch = files.slice(i, i + 2);
            this._reply(id, { storageListResponse: { file: batch } }, { hasNext: i + 2 < files.length });
          }
          return;
        }
        return this._reply(id, undefined, { status: STATUS.NOT_EXIST });
      }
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
      case "storageDeleteRequest": {
        const p = m.storageDeleteRequest.path;
        const recursive = !!m.storageDeleteRequest.recursive;
        if (this.files.has(p)) {
          this.files.delete(p);
          return this._reply(id);
        }
        if (this.dirs.has(p)) {
          const prefix = p + "/";
          const childFiles = [...this.files.keys()].filter((k) => k.startsWith(prefix));
          const childDirs = [...this.dirs].filter((d) => d.startsWith(prefix));
          if ((childFiles.length || childDirs.length) && !recursive) {
            return this._reply(id, undefined, { status: STATUS.DIR_NOT_EMPTY });
          }
          for (const k of childFiles) this.files.delete(k);
          for (const d of childDirs) this.dirs.delete(d);
          this.dirs.delete(p);
          return this._reply(id);
        }
        return this._reply(id, undefined, { status: STATUS.NOT_EXIST });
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
        if (this.opts.failWritePath && this.writing.path === this.opts.failWritePath) {
          this.writing = null;
          return this._reply(id, undefined, { status: 11 /* STORAGE_INTERNAL */ });
        }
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
        const code = this.opts.updateResult !== null ? this.opts.updateResult : this.files.has(p) ? 0 : 2;
        return this._reply(id, { systemUpdateResponse: { code } }, { status: code === 0 ? 0 : STATUS.INVALID_PARAMETERS });
      }
      case "systemRebootRequest":
        this.rebooted = m.systemRebootRequest.mode || 0;
        return;
      case "guiStartScreenStreamRequest":
        if (this.opts.screenStreamError) {
          return this._reply(id, undefined, { status: this.opts.screenStreamError });
        }
        this.streaming = true;
        this._reply(id);
        if (this.opts.initialFrame !== false) {
          const frame = this.opts.initialFrame || { data: Buffer.alloc(1024, 0x55), orientation: 0 };
          this.sendScreenFrame(frame.data, frame.orientation || 0);
        }
        return;
      case "guiStopScreenStreamRequest":
        if (this.opts.stopScreenStreamError) {
          return this._reply(id, undefined, { status: this.opts.stopScreenStreamError });
        }
        this.streaming = false;
        return this._reply(id);
      case "stopSession":
        this.mode = "text";
        return this._reply(id);
      default:
        return this._reply(id, undefined, { status: 3 /* NOT_IMPLEMENTED */ });
    }
  }
}
