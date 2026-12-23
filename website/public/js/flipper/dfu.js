// Zero-dependency WebUSB DfuSe transport for STM32WB55 (Flipper Zero DFU mode).
// Implements USB DFU 1.1 + STMicroelectronics AN3156 / UM0412 DfuSe protocol
// for Internal Flash firmware recovery only. Option bytes and Core2 FUS writes
// are intentionally blocked and deferred to qFlipper.
// SPDX-License-Identifier: GPL-3.0-or-later

export const DFU_USB_VENDOR_ID = 0x0483;
export const DFU_USB_PRODUCT_ID = 0xdf11;
export const DFU_USB_FILTER = Object.freeze({
  vendorId: DFU_USB_VENDOR_ID,
  productId: DFU_USB_PRODUCT_ID,
});

export const STM32WB55_FLASH_START = 0x08000000;
export const STM32WB55_FLASH_END = 0x08100000;
export const STM32WB55_PAGE_SIZE = 4096;

export const DFU_REQ = Object.freeze({
  DETACH: 0x00,
  DNLOAD: 0x01,
  UPLOAD: 0x02,
  GETSTATUS: 0x03,
  CLRSTATUS: 0x04,
  GETSTATE: 0x05,
  ABORT: 0x06,
});

export const DFU_STATE = Object.freeze({
  APP_IDLE: 0,
  APP_DETACH: 1,
  DFU_IDLE: 2,
  DFU_DNLOAD_SYNC: 3,
  DFU_DNBUSY: 4,
  DFU_DNLOAD_IDLE: 5,
  DFU_MANIFEST_SYNC: 6,
  DFU_MANIFEST: 7,
  DFU_MANIFEST_WAIT_RESET: 8,
  DFU_UPLOAD_IDLE: 9,
  DFU_ERROR: 10,
});

export const DFU_STATUS = Object.freeze({
  OK: 0x00,
  ERR_TARGET: 0x01,
  ERR_FILE: 0x02,
  ERR_WRITE: 0x03,
  ERR_ERASE: 0x04,
  ERR_CHECK_ERASED: 0x05,
  ERR_PROG: 0x06,
  ERR_VERIFY: 0x07,
  ERR_ADDRESS: 0x08,
  ERR_NOTDONE: 0x09,
  ERR_FIRMWARE: 0x0a,
  ERR_VENDOR: 0x0b,
  ERR_USBR: 0x0c,
  ERR_POR: 0x0d,
  ERR_UNKNOWN: 0x0e,
  ERR_STALLEDPKT: 0x0f,
});

export const DFUSE_CMD = Object.freeze({
  SET_ADDRESS: 0x21,
  ERASE_PAGE: 0x41,
});

const DFU_INTERFACE_CLASS = 0xfe;
const DFU_INTERFACE_SUBCLASS = 0x01;
const USB_GET_DESCRIPTOR = 0x06;
const USB_CONFIG_DESCRIPTOR = 0x0200; // type CONFIGURATION, index 0
const DFU_FUNCTIONAL_DESCRIPTOR_TYPE = 0x21;
const MAX_POLL_TIMEOUT_MS = 5000;
const MAX_POLL_ITERATIONS = 200;

export class DfuError extends Error {
  constructor(message, { code = "transfer", cause = null, status = null, state = null } = {}) {
    super(message);
    this.name = "DfuError";
    this.code = code;
    if (cause) this.cause = cause;
    if (status !== null) this.status = status;
    if (state !== null) this.state = state;
  }
}

export function isWebUsbSupported(nav = typeof navigator !== "undefined" ? navigator : null) {
  return Boolean(
    nav?.usb &&
      typeof nav.usb.requestDevice === "function" &&
      typeof nav.usb.getDevices === "function",
  );
}

export function isDfuUsbDevice(device) {
  return Boolean(
    device && device.vendorId === DFU_USB_VENDOR_ID && device.productId === DFU_USB_PRODUCT_ID,
  );
}

export async function findKnownDfuDevices(
  nav = typeof navigator !== "undefined" ? navigator : null,
) {
  if (!isWebUsbSupported(nav)) return [];
  const devices = await nav.usb.getDevices();
  return Array.isArray(devices) ? devices.filter(isDfuUsbDevice) : [];
}

export async function requestDfuDevice(nav = typeof navigator !== "undefined" ? navigator : null) {
  if (!isWebUsbSupported(nav)) {
    throw new DfuError("This browser does not support WebUSB.", { code: "unsupported" });
  }
  try {
    return await nav.usb.requestDevice({ filters: [DFU_USB_FILTER] });
  } catch (err) {
    if (err?.name === "NotFoundError") {
      throw new DfuError("No DFU device was selected.", { code: "cancelled", cause: err });
    }
    if (err?.name === "SecurityError" || err?.name === "NotAllowedError") {
      throw new DfuError(`USB access was denied (${err.message || err.name}).`, {
        code: "permission",
        cause: err,
      });
    }
    throw new DfuError(`Couldn't select a DFU device: ${err?.message || String(err)}`, {
      code: "driver",
      cause: err,
    });
  }
}

// IEEE 802.3 CRC-32 table (polynomial 0xEDB88320).
const CRC32_TABLE = (() => {
  const table = new Uint32Array(256);
  for (let i = 0; i < 256; i++) {
    let c = i;
    for (let j = 0; j < 8; j++) {
      c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
    }
    table[i] = c >>> 0;
  }
  return table;
})();

/**
 * Computes the DfuSe suffix CRC-32 matching STMicroelectronics UM0412 and
 * Flipware's scripts/bin2dfu.py (`~zlib.crc32(data) & 0xFFFFFFFF`).
 */
export function crc32Dfu(bytes) {
  let crc = 0xffffffff;
  for (let i = 0; i < bytes.length; i++) {
    crc = CRC32_TABLE[(crc ^ bytes[i]) & 0xff] ^ (crc >>> 8);
  }
  return crc >>> 0;
}

function readAscii(bytes, offset, length) {
  let end = offset + length;
  for (let i = offset; i < offset + length; i++) {
    if (bytes[i] === 0) {
      end = i;
      break;
    }
  }
  let out = "";
  for (let i = offset; i < end; i++) {
    out += String.fromCharCode(bytes[i]);
  }
  return out;
}

/**
 * Parses and validates an STMicroelectronics DfuSe (.dfu) binary image.
 */
export function parseDfuFile(input) {
  const bytes =
    input instanceof Uint8Array
      ? input
      : input instanceof ArrayBuffer
        ? new Uint8Array(input)
        : ArrayBuffer.isView(input)
          ? new Uint8Array(input.buffer, input.byteOffset, input.byteLength)
          : null;

  if (!bytes || bytes.length < 27) {
    throw new DfuError("Invalid .dfu file: file is too small.", { code: "invalid_file" });
  }

  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);

  // Prefix (11 bytes)
  const prefixSig = readAscii(bytes, 0, 5);
  if (prefixSig !== "DfuSe") {
    throw new DfuError("Invalid .dfu file: missing DfuSe signature.", { code: "invalid_file" });
  }
  const version = bytes[5];
  if (version !== 0x01) {
    throw new DfuError(`Unsupported DfuSe version 0x${version.toString(16)}.`, {
      code: "invalid_file",
    });
  }
  const imageSize = view.getUint32(6, true);
  const targetCount = bytes[10];
  if (imageSize !== bytes.length - 16) {
    throw new DfuError(
      `Invalid .dfu file: declared image size (${imageSize}) does not match file length (${bytes.length - 16}).`,
      { code: "invalid_file" },
    );
  }
  if (targetCount < 1) {
    throw new DfuError("Invalid .dfu file: image contains no targets.", { code: "invalid_file" });
  }

  // Suffix (16 bytes at end of file)
  const suffixOffset = bytes.length - 16;
  const bcdDevice = view.getUint16(suffixOffset, true);
  const pid = view.getUint16(suffixOffset + 2, true);
  const vid = view.getUint16(suffixOffset + 4, true);
  const bcdDFU = view.getUint16(suffixOffset + 6, true);
  const suffixSig = readAscii(bytes, suffixOffset + 8, 3);
  const suffixLen = bytes[suffixOffset + 11];
  const expectedCrc = view.getUint32(suffixOffset + 12, true);

  if (suffixSig !== "UFD" || suffixLen !== 16 || bcdDFU !== 0x011a) {
    throw new DfuError("Invalid .dfu file: malformed DFU suffix.", { code: "invalid_file" });
  }
  const actualCrc = crc32Dfu(bytes.subarray(0, bytes.length - 4));
  if (actualCrc !== expectedCrc) {
    throw new DfuError(
      `Invalid .dfu file: CRC mismatch (got 0x${actualCrc.toString(16)}, expected 0x${expectedCrc.toString(16)}).`,
      { code: "invalid_file" },
    );
  }

  // Targets
  const targets = [];
  let offset = 11;
  for (let t = 0; t < targetCount; t++) {
    if (offset + 274 > suffixOffset) {
      throw new DfuError("Invalid .dfu file: truncated target header.", { code: "invalid_file" });
    }
    const targetSig = readAscii(bytes, offset, 6);
    if (targetSig !== "Target") {
      throw new DfuError(`Invalid .dfu file: missing Target signature at offset ${offset}.`, {
        code: "invalid_file",
      });
    }
    const altSetting = bytes[offset + 6];
    const targetNamed = view.getUint32(offset + 7, true) !== 0;
    const name = targetNamed ? readAscii(bytes, offset + 11, 255).trim() : "";
    const targetSize = view.getUint32(offset + 266, true);
    const elementCount = view.getUint32(offset + 270, true);
    offset += 274;

    const targetEnd = offset + targetSize;
    if (targetEnd > suffixOffset) {
      throw new DfuError("Invalid .dfu file: target size exceeds image boundary.", {
        code: "invalid_file",
      });
    }

    const elements = [];
    for (let e = 0; e < elementCount; e++) {
      if (offset + 8 > targetEnd) {
        throw new DfuError("Invalid .dfu file: truncated element header.", {
          code: "invalid_file",
        });
      }
      const address = view.getUint32(offset, true);
      const size = view.getUint32(offset + 4, true);
      offset += 8;
      if (offset + size > targetEnd) {
        throw new DfuError("Invalid .dfu file: element data exceeds target boundary.", {
          code: "invalid_file",
        });
      }
      elements.push({
        address,
        size,
        data: bytes.subarray(offset, offset + size),
      });
      offset += size;
    }

    if (offset !== targetEnd) {
      throw new DfuError("Invalid .dfu file: target size does not match element lengths.", {
        code: "invalid_file",
      });
    }
    targets.push({ altSetting, name, elements });
  }

  if (offset !== suffixOffset) {
    throw new DfuError("Invalid .dfu file: trailing bytes before DFU suffix.", {
      code: "invalid_file",
    });
  }

  return { version, vid, pid, bcdDevice, targets };
}

const UNIT_MULTIPLIERS = {
  B: 1,
  K: 1024,
  M: 1024 * 1024,
};

/**
 * Parses an STM32 DfuSe memory layout string descriptor such as:
 *   "@Internal Flash  /0x08000000/256*04Kg"
 */
export function parseMemoryDescriptor(desc) {
  if (typeof desc !== "string" || !desc.startsWith("@")) return null;
  const parts = desc.slice(1).split("/");
  if (parts.length < 3) return null;
  const name = parts[0].trim();
  const segments = [];
  for (let i = 1; i + 1 < parts.length; i += 2) {
    const startRaw = parts[i].trim();
    if (!/^0x[0-9a-fA-F]+$/.test(startRaw)) return null;
    let addr = parseInt(startRaw, 16);
    const specs = parts[i + 1].split(",");
    for (const spec of specs) {
      const m = /^(\d+)\*(\d+)([BKM])([a-g])$/.exec(spec.trim());
      if (!m) return null;
      const sectorCount = parseInt(m[1], 10);
      const sectorSize = parseInt(m[2], 10) * UNIT_MULTIPLIERS[m[3]];
      const perms = m[4].charCodeAt(0) - 0x60; // 'a' = 1 .. 'g' = 7
      if (
        !Number.isFinite(sectorCount) ||
        !Number.isFinite(sectorSize) ||
        sectorCount <= 0 ||
        sectorSize <= 0
      ) {
        return null;
      }
      const end = addr + sectorCount * sectorSize;
      segments.push({
        start: addr,
        end,
        sectorSize,
        sectorCount,
        readable: Boolean(perms & 1),
        erasable: Boolean(perms & 2),
        writable: Boolean(perms & 4),
      });
      addr = end;
    }
  }
  return segments.length ? { name, segments } : null;
}

function defaultStm32wb55Memory() {
  return {
    name: "Internal Flash",
    segments: [
      {
        start: STM32WB55_FLASH_START,
        end: STM32WB55_FLASH_END,
        sectorSize: STM32WB55_PAGE_SIZE,
        sectorCount: (STM32WB55_FLASH_END - STM32WB55_FLASH_START) / STM32WB55_PAGE_SIZE,
        readable: true,
        erasable: true,
        writable: true,
      },
    ],
  };
}

/**
 * Finds wTransferSize in the DFU functional descriptor of a raw USB
 * configuration descriptor. Returns null when there is none.
 */
export function parseDfuTransferSize(config) {
  let offset = 0;
  while (offset + 2 <= config.length) {
    const length = config[offset];
    if (length < 2 || offset + length > config.length) return null;
    if (config[offset + 1] === DFU_FUNCTIONAL_DESCRIPTOR_TYPE && length >= 7) {
      return config[offset + 5] | (config[offset + 6] << 8) || null;
    }
    offset += length;
  }
  return null;
}

function encodeAddressCommand(opcode, address) {
  const buf = new Uint8Array(5);
  buf[0] = opcode;
  buf[1] = address & 0xff;
  buf[2] = (address >>> 8) & 0xff;
  buf[3] = (address >>> 16) & 0xff;
  buf[4] = (address >>> 24) & 0xff;
  return buf;
}

function defaultSleep(ms) {
  return new Promise((resolve) => {
    const timer = setTimeout(resolve, ms);
    if (timer && typeof timer.unref === "function") timer.unref();
  });
}

function isExpectedDisconnectError(err) {
  const name = err?.name || "";
  const msg = String(err?.message || "").toLowerCase();
  return (
    name === "NetworkError" ||
    name === "NotFoundError" ||
    name === "InvalidStateError" ||
    msg.includes("disconnected") ||
    msg.includes("transfer error") ||
    msg.includes("device was disconnected")
  );
}

/**
 * Computes the unique sorted sector start addresses required to erase all bytes
 * in [startAddr, endAddr) against the parsed DfuSe memory layout.
 */
export function computeEraseSectors(memory, startAddr, endAddr) {
  const sectors = [];
  let cursor = startAddr;
  while (cursor < endAddr) {
    const seg = memory.segments.find((s) => cursor >= s.start && cursor < s.end);
    if (!seg) {
      throw new DfuError(
        `Address 0x${cursor.toString(16)} is outside the device's Internal Flash layout.`,
        { code: "unsupported_target" },
      );
    }
    if (!seg.erasable || !seg.writable) {
      throw new DfuError(`Flash sector at 0x${cursor.toString(16)} is not erasable/writable.`, {
        code: "unsupported_target",
      });
    }
    const index = Math.floor((cursor - seg.start) / seg.sectorSize);
    const sectorStart = seg.start + index * seg.sectorSize;
    sectors.push(sectorStart);
    cursor = sectorStart + seg.sectorSize;
  }
  return sectors;
}

export class DfuSeDevice {
  constructor(usbDevice, { transferSize = null, maxRetries = 3, sleep = defaultSleep } = {}) {
    this.device = usbDevice;
    this.transferSize = transferSize;
    this.maxRetries = Math.max(1, maxRetries);
    this.sleep = sleep;
    this.interfaceNumber = 0;
    this.memory = defaultStm32wb55Memory();
    this.claimed = false;
  }

  async open() {
    try {
      if (!this.device.opened) {
        await this.device.open();
      }
      if (!this.device.configuration) {
        await this.device.selectConfiguration(1);
      }
      const interfaces = this.device.configuration?.interfaces || [];
      let dfuIface = null;
      let altZero = null;
      for (const iface of interfaces) {
        const match = (iface.alternates || []).find(
          (alt) =>
            alt.alternateSetting === 0 &&
            alt.interfaceClass === DFU_INTERFACE_CLASS &&
            alt.interfaceSubclass === DFU_INTERFACE_SUBCLASS,
        );
        if (match) {
          dfuIface = iface;
          altZero = match;
          break;
        }
      }
      if (!dfuIface && interfaces.length > 0) {
        dfuIface = interfaces[0];
        altZero =
          (dfuIface.alternates || []).find((a) => a.alternateSetting === 0) ||
          dfuIface.alternates?.[0] ||
          null;
      }
      this.interfaceNumber = dfuIface ? dfuIface.interfaceNumber : 0;
      await this.device.claimInterface(this.interfaceNumber);
      this.claimed = true;
      await this.device.selectAlternateInterface(this.interfaceNumber, 0);

      const parsedMem = parseMemoryDescriptor(altZero?.interfaceName || "");
      this.memory = parsedMem || defaultStm32wb55Memory();
      if (!this.transferSize) this.transferSize = await this.readTransferSize();
      await this.ensureIdle();
    } catch (err) {
      if (err instanceof DfuError) throw err;
      const code =
        err?.name === "SecurityError" || err?.name === "NotAllowedError"
          ? "permission"
          : err?.name === "NetworkError"
            ? "driver"
            : "transfer";
      throw new DfuError(`Couldn't open DFU device: ${err?.message || String(err)}`, {
        code,
        cause: err,
      });
    }
  }

  /**
   * Reads the block size the bootloader works in. Block addresses are multiples
   * of it, so a wrong guess would only show up after the flash is erased.
   */
  async readTransferSize() {
    const read = async (length) => {
      const res = await this.device.controlTransferIn(
        {
          requestType: "standard",
          recipient: "device",
          request: USB_GET_DESCRIPTOR,
          value: USB_CONFIG_DESCRIPTOR,
          index: 0,
        },
        length,
      );
      const dv = res?.data;
      return dv ? new Uint8Array(dv.buffer, dv.byteOffset, dv.byteLength) : new Uint8Array(0);
    };
    const header = await read(4);
    const total = header.length >= 4 ? header[2] | (header[3] << 8) : 0;
    const size = total ? parseDfuTransferSize(await read(total)) : null;
    if (!size) {
      throw new DfuError(
        "The bootloader didn't report its DFU transfer size. Nothing was erased; use qFlipper instead.",
        { code: "unsupported_target" },
      );
    }
    return size;
  }

  async close() {
    try {
      if (this.claimed && this.device.opened) {
        await this.device.releaseInterface(this.interfaceNumber);
      }
    } catch {
      // Ignore release errors when the device has already reset/disconnected.
    }
    this.claimed = false;
    try {
      if (this.device.opened) {
        await this.device.close();
      }
    } catch {
      // Ignore close errors after reset/disconnect.
    }
  }

  async controlOut(request, value, data = new Uint8Array(0)) {
    const res = await this.device.controlTransferOut(
      {
        requestType: "class",
        recipient: "interface",
        request,
        value,
        index: this.interfaceNumber,
      },
      data,
    );
    if (res?.status && res.status !== "ok") {
      throw new DfuError(`USB control OUT transfer failed (${res.status}).`, { code: "transfer" });
    }
    return res;
  }

  async controlIn(request, value, length) {
    const res = await this.device.controlTransferIn(
      {
        requestType: "class",
        recipient: "interface",
        request,
        value,
        index: this.interfaceNumber,
      },
      length,
    );
    if (!res || (res.status && res.status !== "ok")) {
      throw new DfuError(`USB control IN transfer failed (${res?.status || "unknown"}).`, {
        code: "transfer",
      });
    }
    const dv = res.data;
    return dv ? new Uint8Array(dv.buffer, dv.byteOffset, dv.byteLength) : new Uint8Array(0);
  }

  async getStatus() {
    const data = await this.controlIn(DFU_REQ.GETSTATUS, 0, 6);
    if (data.length < 6) {
      throw new DfuError("Short DFU_GETSTATUS response.", { code: "transfer" });
    }
    const status = data[0];
    const pollTimeout = data[1] | (data[2] << 8) | (data[3] << 16);
    const state = data[4];
    const iString = data[5];
    return { status, pollTimeout, state, iString };
  }

  async clearStatus() {
    await this.controlOut(DFU_REQ.CLRSTATUS, 0);
  }

  async abort() {
    await this.controlOut(DFU_REQ.ABORT, 0);
  }

  async download(blockNum, data) {
    await this.controlOut(DFU_REQ.DNLOAD, blockNum, data);
  }

  async upload(blockNum, length) {
    return this.controlIn(DFU_REQ.UPLOAD, blockNum, length);
  }

  async ensureIdle() {
    let st = await this.getStatus();
    if (st.state === DFU_STATE.DFU_ERROR) {
      await this.clearStatus();
      st = await this.getStatus();
    }
    if (st.state !== DFU_STATE.DFU_IDLE) {
      await this.abort();
      st = await this.getStatus();
      if (st.state === DFU_STATE.DFU_ERROR) {
        await this.clearStatus();
        await this.abort();
      }
    }
  }

  async pollUntil(predicate) {
    let st = await this.getStatus();
    for (let i = 0; i < MAX_POLL_ITERATIONS; i++) {
      if (st.state === DFU_STATE.DFU_ERROR || st.status !== DFU_STATUS.OK) {
        throw new DfuError(
          `DFU device reported status 0x${st.status.toString(16)} in state ${st.state}.`,
          { code: "transfer", status: st.status, state: st.state },
        );
      }
      if (predicate(st)) return st;
      const waitMs = Math.min(st.pollTimeout, MAX_POLL_TIMEOUT_MS);
      if (waitMs > 0) await this.sleep(waitMs);
      st = await this.getStatus();
    }
    throw new DfuError("Timed out waiting for DFU device to finish operation.", {
      code: "transfer",
    });
  }

  async setAddress(address) {
    await this.download(0, encodeAddressCommand(DFUSE_CMD.SET_ADDRESS, address));
    await this.pollUntil((st) => st.state === DFU_STATE.DFU_DNLOAD_IDLE);
  }

  async erasePage(address) {
    await this.download(0, encodeAddressCommand(DFUSE_CMD.ERASE_PAGE, address));
    await this.pollUntil((st) => st.state === DFU_STATE.DFU_DNLOAD_IDLE);
  }

  async withRetry(label, fn, onLog) {
    let lastErr;
    for (let attempt = 1; attempt <= this.maxRetries; attempt++) {
      try {
        return await fn(attempt);
      } catch (err) {
        lastErr = err;
        if (attempt >= this.maxRetries) break;
        if (onLog) {
          onLog(
            "warn",
            `${label} failed (attempt ${attempt}/${this.maxRetries}): ${err?.message || err}. Retrying…`,
          );
        }
        try {
          await this.clearStatus();
          await this.abort();
        } catch {
          // Ignore recovery cleanup errors before retry.
        }
      }
    }
    throw lastErr;
  }

  /**
   * Validates that a parsed DfuSe image targets only STM32WB55 Internal Flash
   * (altSetting 0, 0x08000000..0x08100000). Refuses option bytes and FUS.
   */
  validateTargets(parsedDfu) {
    if (!parsedDfu || !Array.isArray(parsedDfu.targets) || parsedDfu.targets.length === 0) {
      throw new DfuError("DFU image contains no flash targets.", { code: "invalid_file" });
    }
    const elements = [];
    for (const target of parsedDfu.targets) {
      if (target.altSetting !== 0) {
        throw new DfuError(
          `DFU image targets alternate setting ${target.altSetting} (${target.name || "non-flash"}), which may modify option bytes or FUS. Use qFlipper for option-byte or FUS recovery.`,
          { code: "unsupported_target" },
        );
      }
      for (const el of target.elements || []) {
        if (el.size === 0) continue;
        const end = el.address + el.size;
        if (el.address < STM32WB55_FLASH_START || end > STM32WB55_FLASH_END) {
          throw new DfuError(
            `DFU element range 0x${el.address.toString(16)}..0x${end.toString(16)} is outside Internal Flash. Use qFlipper for option-byte or FUS recovery.`,
            { code: "unsupported_target" },
          );
        }
        elements.push(el);
      }
    }
    if (!elements.length) {
      throw new DfuError("DFU image contains no firmware data to flash.", {
        code: "invalid_file",
      });
    }
    return elements;
  }

  /**
   * Erases required Internal Flash sectors, writes firmware blocks, and
   * optionally verifies every block via DFU_UPLOAD.
   */
  async flash(parsedDfu, { onStage, onProgress, onLog, verify = true } = {}) {
    const reportStage = (s) => {
      if (onStage) onStage(s);
    };
    const reportProgress = (pct) => {
      if (onProgress) onProgress(Math.min(100, Math.max(0, pct)));
    };
    const reportLog = (level, msg) => {
      if (onLog) onLog(level, msg);
    };

    const elements = this.validateTargets(parsedDfu);

    // Collect deduplicated sectors to erase in ascending address order.
    const sectorSet = new Set();
    let totalBytes = 0;
    for (const el of elements) {
      totalBytes += el.size;
      for (const sectorAddr of computeEraseSectors(this.memory, el.address, el.address + el.size)) {
        sectorSet.add(sectorAddr);
      }
    }
    const sectors = [...sectorSet].sort((a, b) => a - b);

    // Stage 1: Erase flash sectors (0% -> 25%)
    reportStage(`Erasing ${sectors.length} flash sectors…`);
    reportLog("info", `DFU: erasing ${sectors.length} sectors (${totalBytes} bytes firmware)`);
    await this.ensureIdle();
    for (let i = 0; i < sectors.length; i++) {
      const addr = sectors[i];
      await this.withRetry(
        `Erase sector 0x${addr.toString(16)}`,
        async () => {
          await this.erasePage(addr);
        },
        reportLog,
      );
      reportProgress(((i + 1) / sectors.length) * 25);
    }

    // Stage 2: Write firmware blocks (25% -> 80% if verifying, else 25% -> 98%)
    const writeStartPct = 25;
    const writeSpanPct = verify ? 55 : 73;
    reportStage("Writing firmware to Internal Flash…");
    reportLog("info", `DFU: writing ${totalBytes} bytes in ${this.transferSize}-byte blocks`);
    let writtenBytes = 0;
    for (const el of elements) {
      let elOffset = 0;
      let blockIdx = 0;
      await this.withRetry(
        `Set write address 0x${el.address.toString(16)}`,
        async () => {
          await this.setAddress(el.address);
        },
        reportLog,
      );
      while (elOffset < el.size) {
        if (blockIdx > 0xfffd) {
          await this.withRetry(
            `Reset write address 0x${(el.address + elOffset).toString(16)}`,
            async () => {
              await this.setAddress(el.address + elOffset);
            },
            reportLog,
          );
          blockIdx = 0;
        }
        const chunkEnd = Math.min(el.size, elOffset + this.transferSize);
        const chunk = el.data.subarray(elOffset, chunkEnd);
        const currentBlock = blockIdx;
        const currentAddr = el.address + elOffset;
        await this.withRetry(
          `Write block at 0x${currentAddr.toString(16)}`,
          async (attempt) => {
            if (attempt > 1) {
              await this.setAddress(el.address + (elOffset - currentBlock * this.transferSize));
            } else if (currentBlock === 0 && elOffset > 0) {
              await this.setAddress(currentAddr);
            }
            await this.download(2 + currentBlock, chunk);
            await this.pollUntil((st) => st.state === DFU_STATE.DFU_DNLOAD_IDLE);
          },
          reportLog,
        );
        writtenBytes += chunk.length;
        elOffset = chunkEnd;
        blockIdx++;
        reportProgress(writeStartPct + (writtenBytes / totalBytes) * writeSpanPct);
      }
    }

    // Stage 3: Verify written firmware via DFU_UPLOAD (80% -> 98%)
    if (verify) {
      reportStage("Verifying flashed firmware…");
      reportLog("info", "DFU: verifying flashed firmware");
      let verifiedBytes = 0;
      for (const el of elements) {
        await this.abort();
        await this.withRetry(
          `Set verify address 0x${el.address.toString(16)}`,
          async () => {
            await this.setAddress(el.address);
          },
          reportLog,
        );
        await this.abort();
        let elOffset = 0;
        let blockIdx = 0;
        while (elOffset < el.size) {
          const chunkEnd = Math.min(el.size, elOffset + this.transferSize);
          const expected = el.data.subarray(elOffset, chunkEnd);
          const currentBlock = blockIdx;
          const currentAddr = el.address + elOffset;
          const actual = await this.withRetry(
            `Verify block at 0x${currentAddr.toString(16)}`,
            async (attempt) => {
              if (attempt > 1) {
                await this.setAddress(el.address);
                await this.abort();
              }
              return this.upload(2 + currentBlock, expected.length);
            },
            reportLog,
          );
          if (actual.length < expected.length) {
            throw new DfuError(
              `Verification failed at 0x${currentAddr.toString(16)}: short read (${actual.length}/${expected.length} bytes).`,
              { code: "verify" },
            );
          }
          for (let j = 0; j < expected.length; j++) {
            if (actual[j] !== expected[j]) {
              throw new DfuError(
                `Verification mismatch at 0x${(currentAddr + j).toString(16)} (got 0x${actual[j].toString(16)}, expected 0x${expected[j].toString(16)}).`,
                { code: "verify" },
              );
            }
          }
          verifiedBytes += expected.length;
          elOffset = chunkEnd;
          blockIdx++;
          reportProgress(80 + (verifiedBytes / totalBytes) * 18);
        }
      }
      reportLog("info", "DFU: firmware verification passed");
    }

    await this.abort();
    return { sectorsErased: sectors.length, bytesWritten: totalBytes };
  }

  /**
   * Exits DFU mode and reboots the STM32WB55 into the flashed firmware.
   */
  async leave(startAddress = STM32WB55_FLASH_START, { onStage, onLog } = {}) {
    if (onStage) onStage("Exiting DFU mode and rebooting Flipper…");
    if (onLog) onLog("info", `DFU: leaving DFU mode to 0x${startAddress.toString(16)}`);
    try {
      await this.ensureIdle();
      await this.setAddress(startAddress);
      await this.download(0, new Uint8Array(0));
      // This request starts the reboot. The STM32WB55 bootloader answers it with an error even
      // when it worked (qFlipper ignores it too), so the wait for the OS decides the outcome.
      await this.getStatus().catch(() => {});
    } catch (err) {
      if (isExpectedDisconnectError(err)) {
        if (onLog) onLog("info", "DFU: device disconnected while rebooting into OS (expected)");
        return;
      }
      throw new DfuError(`Couldn't exit DFU mode: ${err?.message || String(err)}`, {
        code: "leave",
        cause: err,
      });
    }
  }
}

/**
 * Classifies a WebUSB / DFU error into user-facing copy and guidance flags.
 */
export function describeDfuError(err) {
  if (err instanceof DfuError) {
    if (err.code === "cancelled") {
      return {
        message: "DFU device selection was cancelled.",
        cancelled: true,
        showDriverHelp: false,
        showFusHelp: false,
      };
    }
    if (err.code === "unsupported") {
      return {
        message:
          "This browser does not support WebUSB, which is required for in-browser DFU repair. Use a Chromium browser (Chrome, Edge, Opera) or recover with qFlipper.",
        cancelled: false,
        showDriverHelp: false,
        showFusHelp: true,
      };
    }
    if (err.code === "permission" || err.code === "driver") {
      return {
        message: `${err.message} Check Windows WinUSB (Zadig) driver or Linux udev permissions below, or use qFlipper.`,
        cancelled: false,
        showDriverHelp: true,
        showFusHelp: false,
      };
    }
    if (err.code === "unsupported_target") {
      return {
        message: err.message,
        cancelled: false,
        showDriverHelp: false,
        showFusHelp: true,
      };
    }
    return {
      message: err.message,
      cancelled: false,
      showDriverHelp: false,
      showFusHelp: true,
    };
  }

  const name = err?.name || "";
  if (name === "NotFoundError") {
    return {
      message: "DFU device selection was cancelled.",
      cancelled: true,
      showDriverHelp: false,
      showFusHelp: false,
    };
  }
  if (name === "SecurityError" || name === "NotAllowedError" || name === "NetworkError") {
    return {
      message: `Couldn't access the Flipper in DFU mode (${err?.message || name}). Check Windows WinUSB (Zadig) driver or Linux udev rules below, or use qFlipper.`,
      cancelled: false,
      showDriverHelp: true,
      showFusHelp: false,
    };
  }
  return {
    message: err?.message || String(err || "DFU repair failed."),
    cancelled: false,
    showDriverHelp: false,
    showFusHelp: true,
  };
}
