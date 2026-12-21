// Flipware web installer: the few Flipper RPC protobuf messages it needs.
//
// Written by hand from assets/protobuf (flipper.proto, system.proto,
// storage.proto) so the site needs no build step and no protobuf library.
// Field numbers below must match those files; tests/protobuf.test.mjs checks
// them against the .proto files with protobufjs.
//
// SPDX-License-Identifier: GPL-3.0-or-later

// PB.Main oneof content: field numbers.
export const MAIN = {
  empty: 4,
  stopSession: 19,
  systemPingRequest: 5,
  systemPingResponse: 6,
  systemRebootRequest: 31,
  systemDeviceInfoRequest: 32,
  systemDeviceInfoResponse: 33,
  systemFactoryResetRequest: 34,
  systemProtobufVersionRequest: 39,
  systemProtobufVersionResponse: 40,
  systemUpdateRequest: 41,
  systemUpdateResponse: 46,
  systemPowerInfoRequest: 44,
  systemPowerInfoResponse: 45,
  storageInfoRequest: 28,
  storageInfoResponse: 29,
  storageStatRequest: 24,
  storageStatResponse: 25,
  storageListRequest: 7,
  storageListResponse: 8,
  storageReadRequest: 9,
  storageReadResponse: 10,
  storageWriteRequest: 11,
  storageDeleteRequest: 12,
  storageMkdirRequest: 13,
  storageMd5sumRequest: 14,
  storageMd5sumResponse: 15,
  storageRenameRequest: 30,
  storageBackupCreateRequest: 42,
  storageBackupRestoreRequest: 43,
  storageTarExtractRequest: 71,
  appStartRequest: 16,
  guiStartScreenStreamRequest: 20,
  guiStopScreenStreamRequest: 21,
  guiScreenFrame: 22,
  guiSendInputEventRequest: 23,
  guiStartVirtualDisplayRequest: 26,
  guiStopVirtualDisplayRequest: 27,
};

const CONTENT_NAME = Object.fromEntries(Object.entries(MAIN).map(([k, v]) => [v, k]));

// PB.CommandStatus, by number.
export const STATUS = {
  0: "OK",
  1: "ERROR",
  2: "ERROR_DECODE",
  3: "ERROR_NOT_IMPLEMENTED",
  4: "ERROR_BUSY",
  5: "ERROR_STORAGE_NOT_READY",
  6: "ERROR_STORAGE_EXIST",
  7: "ERROR_STORAGE_NOT_EXIST",
  8: "ERROR_STORAGE_INVALID_PARAMETER",
  9: "ERROR_STORAGE_DENIED",
  10: "ERROR_STORAGE_INVALID_NAME",
  11: "ERROR_STORAGE_INTERNAL",
  12: "ERROR_STORAGE_NOT_IMPLEMENTED",
  13: "ERROR_STORAGE_ALREADY_OPEN",
  14: "ERROR_CONTINUOUS_COMMAND_INTERRUPTED",
  15: "ERROR_INVALID_PARAMETERS",
  16: "ERROR_APP_CANT_START",
  17: "ERROR_APP_SYSTEM_LOCKED",
  18: "ERROR_STORAGE_DIR_NOT_EMPTY",
  19: "ERROR_VIRTUAL_DISPLAY_ALREADY_STARTED",
  20: "ERROR_VIRTUAL_DISPLAY_NOT_STARTED",
  21: "ERROR_APP_NOT_RUNNING",
  22: "ERROR_APP_CMD_ERROR",
};

// PB_System.UpdateResponse.UpdateResultCode, by number.
export const UPDATE_RESULT = {
  0: "OK",
  1: "ManifestPathInvalid",
  2: "ManifestFolderNotFound",
  3: "ManifestInvalid",
  4: "StageMissing",
  5: "StageIntegrityError",
  6: "ManifestPointerError",
  7: "TargetMismatch",
  8: "OutdatedManifestVersion",
  9: "IntFull",
  10: "UnspecifiedError",
};

export const REBOOT_MODE = { OS: 0, DFU: 1, UPDATE: 2 };

export const INPUT_KEY = { UP: 0, DOWN: 1, RIGHT: 2, LEFT: 3, OK: 4, BACK: 5 };
export const INPUT_TYPE = { PRESS: 0, RELEASE: 1, SHORT: 2, LONG: 3, REPEAT: 4 };

export const SCREEN_ORIENTATION = {
  HORIZONTAL: 0,
  HORIZONTAL_FLIP: 1,
  VERTICAL: 2,
  VERTICAL_FLIP: 3,
};

// ---- Writer -------------------------------------------------------------

const utf8 = new TextEncoder();

class Writer {
  constructor() {
    this.parts = [];
    this.length = 0;
  }
  bytes(b) {
    this.parts.push(b);
    this.length += b.length;
  }
  varint(n) {
    // Non-negative integers up to 2^53.
    const out = [];
    let v = n;
    while (v > 127) {
      out.push((v % 128) | 128);
      v = Math.floor(v / 128);
    }
    out.push(v);
    this.bytes(Uint8Array.from(out));
  }
  tag(field, wire) {
    this.varint(field * 8 + wire);
  }
  uint(field, n) {
    if (!n) return; // proto3 default is not sent
    this.tag(field, 0);
    this.varint(n);
  }
  int32(field, n) {
    if (!n) return; // proto3 default is not sent
    this.tag(field, 0);
    if (n >= 0) {
      this.varint(n);
      return;
    }
    // Negative protobuf int32 values are sign-extended to 64-bit two's-complement varints.
    let v = BigInt.asUintN(64, BigInt(n | 0));
    const out = [];
    while (v > 127n) {
      out.push(Number((v & 127n) | 128n));
      v >>= 7n;
    }
    out.push(Number(v));
    this.bytes(Uint8Array.from(out));
  }
  bool(field, b) {
    if (!b) return;
    this.tag(field, 0);
    this.varint(1);
  }
  lenDelim(field, b) {
    this.tag(field, 2);
    this.varint(b.length);
    this.bytes(b);
  }
  string(field, s) {
    if (!s) return;
    this.lenDelim(field, utf8.encode(s));
  }
  bytesField(field, b) {
    if (!b || !b.length) return;
    this.lenDelim(field, b);
  }
  // An embedded message is sent even when it is empty: that is how the
  // oneof in PB.Main says which request this is.
  message(field, b) {
    this.lenDelim(field, b);
  }
  finish() {
    const out = new Uint8Array(this.length);
    let o = 0;
    for (const p of this.parts) {
      out.set(p, o);
      o += p.length;
    }
    return out;
  }
}

function encodeVarint(n) {
  const w = new Writer();
  w.varint(n);
  return w.finish();
}

// Request bodies, by content name. Each returns the encoded inner message.
const BODY = {
  systemPingRequest: (a) => {
    const w = new Writer();
    w.bytesField(1, a.data);
    return w.finish();
  },
  systemRebootRequest: (a) => {
    const w = new Writer();
    w.uint(1, a.mode);
    return w.finish();
  },
  systemDeviceInfoRequest: () => new Uint8Array(0),
  systemFactoryResetRequest: () => new Uint8Array(0),
  systemProtobufVersionRequest: () => new Uint8Array(0),
  systemPowerInfoRequest: () => new Uint8Array(0),
  stopSession: () => new Uint8Array(0),
  guiStartScreenStreamRequest: () => new Uint8Array(0),
  guiStopScreenStreamRequest: () => new Uint8Array(0),
  guiScreenFrame: (a) => encodeScreenFrame(a),
  guiStartVirtualDisplayRequest: (a = {}) => {
    const w = new Writer();
    if (a.firstFrame) {
      w.message(1, encodeScreenFrame(a.firstFrame));
    }
    w.bool(2, !!a.sendInput);
    return w.finish();
  },
  guiStopVirtualDisplayRequest: () => new Uint8Array(0),
  guiSendInputEventRequest: (a) => {
    const w = new Writer();
    w.uint(1, a.key);
    w.uint(2, a.type);
    return w.finish();
  },
  systemUpdateRequest: (a) => {
    const w = new Writer();
    w.string(1, a.updateManifest);
    return w.finish();
  },
  storageInfoRequest: (a) => pathOnly(a),
  storageStatRequest: (a) => pathOnly(a),
  storageListRequest: (a) => {
    const w = new Writer();
    w.string(1, a.path);
    w.bool(2, a.includeMd5);
    w.uint(3, a.filterMaxSize);
    return w.finish();
  },
  storageReadRequest: (a) => pathOnly(a),
  storageDeleteRequest: (a) => {
    const w = new Writer();
    w.string(1, a.path);
    w.bool(2, !!a.recursive);
    return w.finish();
  },
  storageMkdirRequest: (a) => pathOnly(a),
  storageMd5sumRequest: (a) => pathOnly(a),
  storageRenameRequest: (a) => {
    const w = new Writer();
    w.string(1, a.oldPath);
    w.string(2, a.newPath);
    return w.finish();
  },
  storageTarExtractRequest: (a) => {
    const w = new Writer();
    w.string(1, a.tarPath);
    w.string(2, a.outPath);
    return w.finish();
  },
  storageWriteRequest: (a) => {
    const file = new Writer();
    file.bytesField(4, a.data); // PB_Storage.File.data
    const w = new Writer();
    w.string(1, a.path);
    w.message(2, file.finish());
    return w.finish();
  },
  storageBackupCreateRequest: (a) => {
    const w = new Writer();
    w.string(1, a.archivePath);
    return w.finish();
  },
  storageBackupRestoreRequest: (a) => {
    const w = new Writer();
    w.string(1, a.archivePath);
    return w.finish();
  },
  appStartRequest: (a) => {
    const w = new Writer();
    w.string(1, a.name);
    w.string(2, a.args);
    return w.finish();
  },
};

function encodeScreenFrame(a = {}) {
  const w = new Writer();
  w.bytesField(1, a.data);
  w.uint(2, a.orientation);
  return w.finish();
}

function pathOnly(a) {
  const w = new Writer();
  w.string(1, a.path);
  return w.finish();
}

// Encode PB.Region (raw message bytes, not length-delimited) for /int/.region_data.
export function encodeRegion({ countryCode, bands = [] }) {
  const w = new Writer();
  const code = typeof countryCode === "string" ? utf8.encode(countryCode) : countryCode;
  w.bytesField(1, code);
  for (const band of bands) {
    const b = new Writer();
    b.uint(1, band.start >>> 0);
    b.uint(2, band.end >>> 0);
    b.int32(3, band.powerLimit ?? band.power_limit ?? 0);
    b.uint(4, (band.dutyCycle ?? band.duty_cycle ?? 0) >>> 0);
    w.message(2, b.finish());
  }
  return w.finish();
}

// Encode one PB.Main, length-delimited (varint length first), as the Flipper
// reads them from the serial stream.
export function encodeMain({ commandId, hasNext = false, type, args = {} }) {
  const body = BODY[type];
  if (!body) throw new Error("Unknown request: " + type);
  const w = new Writer();
  w.uint(1, commandId);
  w.bool(3, hasNext);
  w.message(MAIN[type], body(args));
  const msg = w.finish();
  const len = encodeVarint(msg.length);
  const out = new Uint8Array(len.length + msg.length);
  out.set(len, 0);
  out.set(msg, len.length);
  return out;
}

// ---- Reader -------------------------------------------------------------

export class Incomplete extends Error {}

class Reader {
  constructor(buf, pos = 0, end = buf.length) {
    this.buf = buf;
    this.pos = pos;
    this.end = end;
  }
  varint() {
    let result = 0;
    let mul = 1;
    for (let i = 0; i < 10; i++) {
      if (this.pos >= this.end) throw new Incomplete("varint");
      const b = this.buf[this.pos++];
      result += (b & 127) * mul;
      if (b < 128) return result;
      mul *= 128;
    }
    throw new Error("Bad varint");
  }
  skip(wire) {
    if (wire === 0) this.varint();
    else if (wire === 1) this.pos += 8;
    else if (wire === 2) this.pos += this.varint();
    else if (wire === 5) this.pos += 4;
    else throw new Error("Unsupported wire type " + wire);
    if (this.pos > this.end) throw new Incomplete("skip");
  }
  // Every field as [number, wire, value]; value is a number (varint) or a
  // subarray (length-delimited).
  *fields() {
    while (this.pos < this.end) {
      const key = this.varint();
      const field = Math.floor(key / 8);
      const wire = key & 7;
      if (wire === 0) yield [field, wire, this.varint()];
      else if (wire === 2) {
        const n = this.varint();
        if (this.pos + n > this.end) throw new Incomplete("field");
        const v = this.buf.subarray(this.pos, this.pos + n);
        this.pos += n;
        yield [field, wire, v];
      } else {
        this.skip(wire);
      }
    }
  }
}

const utf8d = new TextDecoder();

function decodeFields(buf) {
  const out = {};
  for (const [f, , v] of new Reader(buf).fields()) out[f] = v;
  return out;
}

function decodeFile(buf) {
  const file = decodeFields(buf);
  return {
    type: file[1] === 1 ? "DIR" : "FILE",
    name: file[2] ? utf8d.decode(file[2]) : "",
    size: file[3] || 0,
    data: file[4] ? Uint8Array.from(file[4]) : new Uint8Array(0),
    md5sum: file[5] ? utf8d.decode(file[5]) : "",
  };
}

const DECODE = {
  empty: () => ({}),
  systemPingResponse: (b) => ({ data: decodeFields(b)[1] || new Uint8Array(0) }),
  systemDeviceInfoResponse: (b) => {
    const f = decodeFields(b);
    return { key: f[1] ? utf8d.decode(f[1]) : "", value: f[2] ? utf8d.decode(f[2]) : "" };
  },
  systemPowerInfoResponse: (b) => {
    const f = decodeFields(b);
    return { key: f[1] ? utf8d.decode(f[1]) : "", value: f[2] ? utf8d.decode(f[2]) : "" };
  },
  systemProtobufVersionResponse: (b) => {
    const f = decodeFields(b);
    return { major: f[1] || 0, minor: f[2] || 0 };
  },
  systemUpdateResponse: (b) => ({ code: decodeFields(b)[1] || 0 }),
  storageInfoResponse: (b) => {
    const f = decodeFields(b);
    return { totalSpace: f[1] || 0, freeSpace: f[2] || 0 };
  },
  storageStatResponse: (b) => {
    const f = decodeFields(b);
    if (!f[1]) return { file: null };
    const { type, name, size } = decodeFile(f[1]);
    return { file: { type, name, size } };
  },
  storageListResponse: (b) => {
    const files = [];
    for (const [f, wire, v] of new Reader(b).fields()) {
      if (f === 1 && wire === 2) {
        const { type, name, size, md5sum } = decodeFile(v);
        files.push({ type, name, size, md5sum });
      }
    }
    return { file: files };
  },
  storageReadResponse: (b) => {
    const f = decodeFields(b);
    if (!f[1]) return { file: null };
    return { file: decodeFile(f[1]) };
  },
  storageMd5sumResponse: (b) => ({
    md5sum: decodeFields(b)[1] ? utf8d.decode(decodeFields(b)[1]) : "",
  }),
  guiScreenFrame: (b) => {
    const f = decodeFields(b);
    return { data: f[1] || new Uint8Array(0), orientation: f[2] || 0 };
  },
};

// Try to take one length-delimited PB.Main off the front of buf.
// Returns { message, used } or null when more bytes are needed.
export function decodeMain(buf) {
  let len, msgStart;
  try {
    const r = new Reader(buf);
    len = r.varint();
    msgStart = r.pos;
  } catch (e) {
    if (e instanceof Incomplete) return null;
    throw e;
  }
  if (msgStart + len > buf.length) return null;
  const msg = { commandId: 0, commandStatus: 0, hasNext: false, type: null, content: null };
  const r = new Reader(buf, msgStart, msgStart + len);
  for (const [f, wire, v] of r.fields()) {
    if (f === 1 && wire === 0) msg.commandId = v;
    else if (f === 2 && wire === 0) msg.commandStatus = v;
    else if (f === 3 && wire === 0) msg.hasNext = !!v;
    else if (wire === 2 && CONTENT_NAME[f]) {
      msg.type = CONTENT_NAME[f];
      const dec = DECODE[msg.type];
      msg.content = dec ? dec(v) : null;
    } else if (wire === 2) {
      // A message type this installer does not use (screen frames and the like).
      msg.type = "other:" + f;
    }
  }
  return { message: msg, used: msgStart + len };
}
