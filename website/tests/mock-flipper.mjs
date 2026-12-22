// A pretend Flipper for the installer tests: the text CLI up to
// `start_rpc_session`, then RPC decoded and encoded with protobufjs from the
// firmware's own .proto files (assets/protobuf), so the installer's hand-written
// codec is checked against an independent one. Storage is a Map of paths.
import path from "node:path";
import { createHash } from "node:crypto";
import { fileURLToPath } from "node:url";
import { gunzipSync } from "node:zlib";
import protobuf from "protobufjs";
import { tar, untar } from "../public/js/flipper/tar.js";

const here = path.dirname(fileURLToPath(import.meta.url));
export const PROTO_DIR = path.resolve(here, "../../assets/protobuf");

export async function loadProto() {
  const root = new protobuf.Root();
  root.resolvePath = (origin, target) => path.join(PROTO_DIR, path.basename(target));
  await root.load("flipper.proto", { keepCase: false });
  return root;
}

const STATUS = {
  OK: 0,
  ERROR: 1,
  NOT_IMPLEMENTED: 3,
  NOT_READY: 5,
  EXIST: 6,
  NOT_EXIST: 7,
  DENIED: 9,
  INVALID_NAME: 10,
  INVALID_PARAMETERS: 15,
  APP_CANT_START: 16,
  APP_SYSTEM_LOCKED: 17,
  DIR_NOT_EMPTY: 18,
  VIRTUAL_DISPLAY_ALREADY_STARTED: 19,
  VIRTUAL_DISPLAY_NOT_STARTED: 20,
};

const isAscii = (s) => typeof s === "string" && /^[\x20-\x7e]+$/.test(s);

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
      protobufVersion:
        opts.protoMajor !== undefined || opts.protoMinor !== undefined
          ? { major: opts.protoMajor ?? 0, minor: opts.protoMinor ?? 25 }
          : { major: 0, minor: 25 },
      updateResult: null,
      corruptOnce: null,
      failWriteAt: null,
      failWritePath: null,
      screenStreamError: null,
      stopScreenStreamError: null,
      appStartError: null,
      initialFrame: undefined,
      frameOnInput: false,
      chunkOut: 7,
      firmwareOrigin: "Momentum",
      firmwareVersion: "mntm-012",
      firmwareApiMajor: "87",
      firmwareApiMinor: "4",
      ...opts,
    };
    this.files = new Map(); // path -> Uint8Array
    this.dirs = new Set(["/ext", "/int"]);
    this.extracted = []; // { tarPath, outPath }
    this.mode = "text";
    this.inText = "";
    this.inBuf = Buffer.alloc(0);
    this.writing = null; // { id, path, parts }
    this.streaming = false;
    this.virtualDisplayActive = false;
    this.virtualDisplayFrames = [];
    this.inputEvents = [];
    this.startedApps = [];
    this.rebooted = null;
    this.factoryResetRequested = false;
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
      setImmediate(() => {
        this.listeners.forEach((cb) => {
          cb(piece);
        });
      });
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
          ["firmware_origin_fork", this.opts.firmware_origin_fork ?? this.opts.firmwareOrigin],
          ["firmware_version", this.opts.firmware_version ?? this.opts.firmwareVersion],
          [
            "firmware_api_major",
            String(this.opts.firmware_api_major ?? this.opts.firmwareApiMajor),
          ],
          [
            "firmware_api_minor",
            String(this.opts.firmware_api_minor ?? this.opts.firmwareApiMinor),
          ],
        ];
        if (this.opts.hardwareModel) kv.push(["hardware_model", String(this.opts.hardwareModel)]);
        if (this.opts.hardwareUid) kv.push(["hardware_uid", String(this.opts.hardwareUid)]);
        if (this.opts.hardwareVer !== undefined)
          kv.push(["hardware_ver", String(this.opts.hardwareVer)]);
        if (this.opts.hardwareBody !== undefined)
          kv.push(["hardware_body", String(this.opts.hardwareBody)]);
        if (this.opts.hardwareConnect !== undefined)
          kv.push(["hardware_connect", String(this.opts.hardwareConnect)]);
        if (this.opts.hardwareRegionProvisioned)
          kv.push(["hardware_region_provisioned", String(this.opts.hardwareRegionProvisioned)]);
        if (this.opts.firmwareCommit)
          kv.push(["firmware_commit", String(this.opts.firmwareCommit)]);
        if (this.opts.firmwareCommitDirty !== undefined)
          kv.push(["firmware_commit_dirty", String(this.opts.firmwareCommitDirty)]);
        if (this.opts.firmwareBranch)
          kv.push(["firmware_branch", String(this.opts.firmwareBranch)]);
        if (this.opts.firmwareOriginGit)
          kv.push(["firmware_origin_git", String(this.opts.firmwareOriginGit)]);
        if (this.opts.firmwareBuildDate)
          kv.push(["firmware_build_date", this.opts.firmwareBuildDate]);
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
        if (this.opts.extraDeviceInfo && typeof this.opts.extraDeviceInfo === "object") {
          const entries = Array.isArray(this.opts.extraDeviceInfo)
            ? this.opts.extraDeviceInfo
            : Object.entries(this.opts.extraDeviceInfo);
          for (const [k, v] of entries) {
            kv.push([String(k), String(v)]);
          }
        }
        kv.forEach(([key, value], i) => {
          this._reply(
            id,
            { systemDeviceInfoResponse: { key, value } },
            { hasNext: i < kv.length - 1 },
          );
        });
        return;
      }
      case "systemPowerInfoRequest": {
        if (this.opts.powerInfoNotImplemented)
          return this._reply(id, undefined, { status: 3 /* NOT_IMPLEMENTED */ });
        const kv = [
          ["charge_level", String(this.opts.batteryLevel)],
          ["charge_state", String(this.opts.chargeState)],
          ["battery_health", "99"],
          ["battery_cycles", "42"],
        ];
        kv.forEach(([key, value], i) => {
          this._reply(
            id,
            { systemPowerInfoResponse: { key, value } },
            { hasNext: i < kv.length - 1 },
          );
        });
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
      case "storageInfoRequest": {
        const p = m.storageInfoRequest.path || "/ext";
        if (p === "/int" || p.startsWith("/int/")) {
          if (this.opts.intFail) return this._reply(id, undefined, { status: STATUS.NOT_READY });
          return this._reply(id, {
            storageInfoResponse: {
              totalSpace: this.opts.intTotal,
              freeSpace: this.opts.intFreeSpace ?? this.opts.intFree,
            },
          });
        }
        if (!this.opts.sd) return this._reply(id, undefined, { status: STATUS.NOT_READY });
        return this._reply(id, {
          storageInfoResponse: { totalSpace: this.opts.totalSpace, freeSpace: this.opts.freeSpace },
        });
      }
      case "storageStatRequest": {
        const p = m.storageStatRequest.path;
        if (this.dirs.has(p))
          return this._reply(id, { storageStatResponse: { file: { type: 1, name: p } } });
        if (this.files.has(p))
          return this._reply(id, {
            storageStatResponse: { file: { type: 0, name: p, size: this.files.get(p).length } },
          });
        return this._reply(id, undefined, { status: STATUS.NOT_EXIST });
      }
      case "storageListRequest": {
        const req = m.storageListRequest;
        const p = req.path;
        if (!p) return this._reply(id, undefined, { status: STATUS.INVALID_PARAMETERS });
        if (p === "/") {
          return this._reply(id, {
            storageListResponse: {
              file: [
                { type: 1, name: "any", size: 0 },
                { type: 1, name: "int", size: 0 },
                { type: 1, name: "ext", size: 0 },
              ],
            },
          });
        }
        if ((p === "/ext" || p.startsWith("/ext/")) && !this.opts.sd) {
          return this._reply(id, undefined, { status: STATUS.NOT_READY });
        }
        if (!this.dirs.has(p)) return this._reply(id, undefined, { status: STATUS.NOT_EXIST });
        const includeMd5 = !!req.includeMd5;
        const maxSize = req.filterMaxSize || 0;
        const entries = [];
        const seen = new Set();
        for (const d of this.dirs) {
          if (d !== p && path.posix.dirname(d) === p) {
            const name = path.posix.basename(d);
            if (isAscii(name)) {
              seen.add(name);
              entries.push({ type: 1, name, size: 0 });
            }
          }
        }
        for (const [f, data] of this.files) {
          if (path.posix.dirname(f) === p) {
            const name = path.posix.basename(f);
            if (!isAscii(name)) continue;
            if (maxSize && data.length > maxSize) continue;
            seen.add(name);
            const item = { type: 0, name, size: data.length };
            if (includeMd5) item.md5sum = createHash("md5").update(data).digest("hex");
            entries.push(item);
          }
        }
        if (p === "/ext" && this.opts.extFiles) {
          for (const f of this.opts.extFiles) {
            if (!seen.has(f.name)) entries.push(f);
          }
        }
        if (!entries.length) {
          return this._reply(id, { storageListResponse: { file: [] } });
        }
        // Split across multiple responses (2 per message) to exercise has_next handling.
        for (let i = 0; i < entries.length; i += 2) {
          const slice = entries.slice(i, i + 2);
          this._reply(
            id,
            { storageListResponse: { file: slice } },
            { hasNext: i + 2 < entries.length },
          );
        }
        return;
      }
      case "storageReadRequest": {
        const p = m.storageReadRequest.path;
        if (!p) return this._reply(id, undefined, { status: STATUS.INVALID_PARAMETERS });
        const data = this.files.get(p);
        if (!data) return this._reply(id, undefined, { status: STATUS.NOT_EXIST });
        if (!data.length) {
          return this._reply(id, {
            storageReadResponse: { file: { type: 0, data: new Uint8Array(0) } },
          });
        }
        for (let off = 0; off < data.length; off += 512) {
          const chunk = data.subarray(off, off + 512);
          this._reply(
            id,
            { storageReadResponse: { file: { type: 0, data: chunk } } },
            { hasNext: off + 512 < data.length },
          );
        }
        return;
      }
      case "storageDeleteRequest": {
        const p = m.storageDeleteRequest.path;
        const recursive = !!m.storageDeleteRequest.recursive;
        if (!p) return this._reply(id, undefined, { status: STATUS.INVALID_PARAMETERS });
        if ((p === "/ext" || p.startsWith("/ext/")) && !this.opts.sd) {
          return this._reply(id, undefined, { status: STATUS.NOT_READY });
        }
        if (this.files.has(p)) {
          this.files.delete(p);
          return this._reply(id);
        }
        if (this.dirs.has(p)) {
          const prefix = p.endsWith("/") ? p : p + "/";
          const childDirs = [...this.dirs].filter((d) => d.startsWith(prefix));
          const childFiles = [...this.files.keys()].filter((f) => f.startsWith(prefix));
          if ((childDirs.length || childFiles.length) && !recursive) {
            return this._reply(id, undefined, { status: STATUS.DIR_NOT_EMPTY });
          }
          for (const d of childDirs) this.dirs.delete(d);
          for (const f of childFiles) this.files.delete(f);
          this.dirs.delete(p);
          return this._reply(id);
        }
        return this._reply(id, undefined, { status: STATUS.NOT_EXIST });
      }
      case "storageRenameRequest": {
        const { oldPath, newPath } = m.storageRenameRequest;
        if (!oldPath || !newPath)
          return this._reply(id, undefined, { status: STATUS.INVALID_PARAMETERS });
        if (!isAscii(newPath)) return this._reply(id, undefined, { status: STATUS.INVALID_NAME });
        if (this.files.has(newPath) || this.dirs.has(newPath)) {
          return this._reply(id, undefined, { status: STATUS.EXIST });
        }
        if (!this.dirs.has(path.posix.dirname(newPath))) {
          return this._reply(id, undefined, { status: STATUS.NOT_EXIST });
        }
        if (this.files.has(oldPath)) {
          const data = this.files.get(oldPath);
          this.files.delete(oldPath);
          this.files.set(newPath, data);
          return this._reply(id);
        }
        if (this.dirs.has(oldPath)) {
          const prefix = oldPath.endsWith("/") ? oldPath : oldPath + "/";
          const newPrefix = newPath.endsWith("/") ? newPath : newPath + "/";
          const childDirs = [...this.dirs].filter((d) => d.startsWith(prefix));
          const childFiles = [...this.files.entries()].filter(([f]) => f.startsWith(prefix));
          this.dirs.delete(oldPath);
          this.dirs.add(newPath);
          for (const d of childDirs) {
            this.dirs.delete(d);
            this.dirs.add(newPrefix + d.slice(prefix.length));
          }
          for (const [f, data] of childFiles) {
            this.files.delete(f);
            this.files.set(newPrefix + f.slice(prefix.length), data);
          }
          return this._reply(id);
        }
        return this._reply(id, undefined, { status: STATUS.NOT_EXIST });
      }
      case "storageBackupCreateRequest": {
        const archivePath = m.storageBackupCreateRequest.archivePath;
        if (this.opts.backupCreateError) {
          const errStatus =
            typeof this.opts.backupCreateError === "string"
              ? (this.Main.root.lookupEnum("PB.CommandStatus").values[
                  this.opts.backupCreateError
                ] ?? STATUS.ERROR)
              : this.opts.backupCreateError;
          return this._reply(id, undefined, { status: errStatus });
        }
        if (!archivePath || !this.dirs.has(path.posix.dirname(archivePath))) {
          return this._reply(id, undefined, { status: STATUS.ERROR });
        }
        const entries = [];
        for (const d of this.dirs) {
          if (d.startsWith("/int/")) entries.push({ name: d.slice("/int/".length), type: "dir" });
        }
        for (const [f, data] of this.files) {
          if (f.startsWith("/int/"))
            entries.push({ name: f.slice("/int/".length), type: "file", data });
        }
        this.files.set(archivePath, tar(entries));
        return this._reply(id);
      }
      case "storageBackupRestoreRequest": {
        const archivePath = m.storageBackupRestoreRequest.archivePath;
        if (this.opts.backupRestoreError) {
          const errStatus =
            typeof this.opts.backupRestoreError === "string"
              ? (this.Main.root.lookupEnum("PB.CommandStatus").values[
                  this.opts.backupRestoreError
                ] ?? STATUS.ERROR)
              : this.opts.backupRestoreError;
          return this._reply(id, undefined, { status: errStatus });
        }
        const raw = archivePath ? this.files.get(archivePath) : null;
        if (!raw) return this._reply(id, undefined, { status: STATUS.ERROR });
        try {
          const entries = untar(raw);
          for (const e of entries) {
            const clean = e.name.replace(/^\.\//, "").replace(/^\/+/, "").replace(/\/+$/, "");
            if (!clean) continue;
            const target = "/int/" + clean;
            if (e.type === "dir") {
              this.dirs.add(target);
            } else if (e.type === "file") {
              let dir = path.posix.dirname(target);
              while (dir && dir !== "/" && !this.dirs.has(dir)) {
                this.dirs.add(dir);
                dir = path.posix.dirname(dir);
              }
              this.files.set(target, Uint8Array.from(e.data));
            }
          }
          return this._reply(id);
        } catch (e) {
          return this._reply(id, undefined, { status: STATUS.ERROR });
        }
      }
      case "storageTarExtractRequest": {
        const { tarPath, outPath } = m.storageTarExtractRequest;
        if (!this.files.has(tarPath) || !this.dirs.has(outPath)) {
          return this._reply(id, undefined, { status: STATUS.NOT_EXIST });
        }
        if (this.opts.tarExtractError) {
          const errStatus =
            typeof this.opts.tarExtractError === "string"
              ? (this.Main.root.lookupEnum("PB.CommandStatus").values[this.opts.tarExtractError] ??
                STATUS.ERROR)
              : this.opts.tarExtractError;
          return this._reply(id, undefined, { status: errStatus });
        }
        this.extracted.push({ tarPath, outPath });
        if (this.opts.onTarExtract) {
          this.opts.onTarExtract({ tarPath, outPath, flipper: this });
        } else if (
          tarPath.endsWith(".tgz") ||
          tarPath.endsWith(".tar.gz") ||
          tarPath.endsWith(".tar")
        ) {
          try {
            const raw = this.files.get(tarPath);
            const isGz = raw.length >= 2 && raw[0] === 0x1f && raw[1] === 0x8b;
            const tarBytes = isGz ? new Uint8Array(gunzipSync(raw)) : raw;
            const entries = untar(tarBytes);
            const base = outPath.replace(/\/+$/, "");
            for (const e of entries) {
              const clean = e.name.replace(/^\.\//, "").replace(/^\/+/, "").replace(/\/+$/, "");
              if (!clean) continue;
              const target = `${base}/${clean}`;
              if (e.type === "dir") {
                this.dirs.add(target);
              } else if (e.type === "file") {
                let dir = path.posix.dirname(target);
                while (dir && dir !== "/" && !this.dirs.has(dir)) {
                  this.dirs.add(dir);
                  dir = path.posix.dirname(dir);
                }
                this.files.set(target, Uint8Array.from(e.data));
              }
            }
          } catch {
            // Synthetic non-tar test payloads (e.g. packs-page.test.mjs) leave extraction as a no-op.
          }
        }
        return this._reply(id);
      }
      case "storageMkdirRequest": {
        const p = m.storageMkdirRequest.path;
        if (!isAscii(p)) return this._reply(id, undefined, { status: STATUS.INVALID_NAME });
        if ((p === "/ext" || p.startsWith("/ext/")) && !this.opts.sd) {
          return this._reply(id, undefined, { status: STATUS.NOT_READY });
        }
        if (this.dirs.has(p)) return this._reply(id, undefined, { status: STATUS.EXIST });
        if (!this.dirs.has(path.posix.dirname(p)))
          return this._reply(id, undefined, { status: STATUS.NOT_EXIST });
        this.dirs.add(p);
        return this._reply(id);
      }
      case "storageWriteRequest": {
        const w = m.storageWriteRequest;
        if (!this.writing) {
          if ((w.path === "/ext" || w.path.startsWith("/ext/")) && !this.opts.sd) {
            return this._reply(id, undefined, { status: STATUS.NOT_READY });
          }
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
        return this._reply(id, {
          storageMd5sumResponse: { md5sum: createHash("md5").update(f).digest("hex") },
        });
      }
      case "systemUpdateRequest": {
        const p = m.systemUpdateRequest.updateManifest;
        this.updateRequested = p;
        const code =
          this.opts.updateResult !== null ? this.opts.updateResult : this.files.has(p) ? 0 : 2;
        return this._reply(
          id,
          { systemUpdateResponse: { code } },
          { status: code === 0 ? 0 : STATUS.INVALID_PARAMETERS },
        );
      }
      case "systemRebootRequest":
        this.rebooted = m.systemRebootRequest.mode || 0;
        return;
      case "systemFactoryResetRequest":
        this.factoryResetRequested = true;
        for (const f of [...this.files.keys()]) {
          if (f.startsWith("/int/")) this.files.delete(f);
        }
        for (const d of [...this.dirs]) {
          if (d.startsWith("/int/")) this.dirs.delete(d);
        }
        this.rebooted = 0;
        return;
      case "appStartRequest": {
        const req = m.appStartRequest || {};
        this.startedApps.push({ name: req.name || "", args: req.args || "" });
        if (!req.name) return this._reply(id, undefined, { status: STATUS.INVALID_PARAMETERS });
        if (this.opts.appStartError) {
          const errStatus =
            typeof this.opts.appStartError === "string"
              ? (this.Main.root.lookupEnum("PB.CommandStatus").values[this.opts.appStartError] ??
                STATUS.ERROR)
              : this.opts.appStartError;
          return this._reply(id, undefined, { status: errStatus });
        }
        return this._reply(id);
      }
      case "guiStartScreenStreamRequest":
        if (this.opts.screenStreamError) {
          return this._reply(id, undefined, { status: this.opts.screenStreamError });
        }
        this.streaming = true;
        this._reply(id);
        if (this.opts.initialFrame !== false) {
          const frame = this.opts.initialFrame || {
            data: Buffer.alloc(1024, 0x55),
            orientation: 0,
          };
          this.sendScreenFrame(frame.data, frame.orientation || 0);
        }
        return;
      case "guiStopScreenStreamRequest":
        if (this.opts.stopScreenStreamError) {
          return this._reply(id, undefined, { status: this.opts.stopScreenStreamError });
        }
        this.streaming = false;
        return this._reply(id);
      case "guiStartVirtualDisplayRequest": {
        if (this.virtualDisplayActive) {
          return this._reply(id, undefined, { status: STATUS.VIRTUAL_DISPLAY_ALREADY_STARTED });
        }
        const req = m.guiStartVirtualDisplayRequest || {};
        if (req.firstFrame) {
          const data = req.firstFrame.data;
          if (!data || data.length !== 1024) {
            return this._reply(id, undefined, { status: STATUS.INVALID_PARAMETERS });
          }
          this.virtualDisplayFrames.push(Uint8Array.from(data));
        }
        this.virtualDisplayActive = true;
        return this._reply(id);
      }
      case "guiStopVirtualDisplayRequest": {
        if (!this.virtualDisplayActive) {
          return this._reply(id, undefined, { status: STATUS.VIRTUAL_DISPLAY_NOT_STARTED });
        }
        this.virtualDisplayActive = false;
        return this._reply(id);
      }
      case "guiScreenFrame": {
        // Firmware rpc_system_gui_virtual_display_frame_process validates 1024
        // bytes and intentionally sends NO reply.
        if (!this.virtualDisplayActive) return;
        const data = m.guiScreenFrame && m.guiScreenFrame.data;
        if (!data || data.length !== 1024) return;
        this.virtualDisplayFrames.push(Uint8Array.from(data));
        return;
      }
      case "guiSendInputEventRequest": {
        const ev = m.guiSendInputEventRequest || {};
        this.inputEvents.push({ key: ev.key || 0, type: ev.type || 0 });
        this._reply(id);
        if (this.streaming && this.opts.frameOnInput && ev.type === 1 /* RELEASE */) {
          const updated = Buffer.alloc(1024, (this.inputEvents.length * 17) & 0xff);
          this.sendScreenFrame(updated, 0);
        }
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
