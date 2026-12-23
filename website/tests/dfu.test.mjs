// Unit tests for the zero-dependency WebUSB DfuSe transport (website/public/js/flipper/dfu.js).
import { test } from "node:test";
import assert from "node:assert/strict";

import {
  DFU_USB_VENDOR_ID,
  DFU_USB_PRODUCT_ID,
  DFU_USB_FILTER,
  STM32WB55_FLASH_START,
  DFU_REQ,
  DFU_STATE,
  DFU_STATUS,
  DFUSE_CMD,
  DfuError,
  DfuSeDevice,
  crc32Dfu,
  parseDfuFile,
  parseMemoryDescriptor,
  computeEraseSectors,
  isWebUsbSupported,
  findKnownDfuDevices,
  requestDfuDevice,
  describeDfuError,
} from "../public/js/flipper/dfu.js";

/**
 * Builds a valid STMicroelectronics DfuSe (.dfu) file matching scripts/bin2dfu.py.
 */
function buildDfuImage({
  targets = [
    {
      altSetting: 0,
      name: "Internal Flash",
      elements: [{ address: STM32WB55_FLASH_START, data: new Uint8Array([1, 2, 3, 4]) }],
    },
  ],
  vid = DFU_USB_VENDOR_ID,
  pid = DFU_USB_PRODUCT_ID,
  bcdDevice = 0xffff,
} = {}) {
  const targetBuffers = [];
  for (const t of targets) {
    const elemBuffers = [];
    let elemTotal = 0;
    for (const el of t.elements) {
      const buf = new Uint8Array(8 + el.data.length);
      const dv = new DataView(buf.buffer);
      dv.setUint32(0, el.address, true);
      dv.setUint32(4, el.data.length, true);
      buf.set(el.data, 8);
      elemBuffers.push(buf);
      elemTotal += buf.length;
    }

    const header = new Uint8Array(274);
    const hdv = new DataView(header.buffer);
    header.set(Buffer.from("Target", "ascii"), 0);
    header[6] = t.altSetting ?? 0;
    hdv.setUint32(7, t.name ? 1 : 0, true);
    if (t.name) header.set(Buffer.from(t.name, "ascii").subarray(0, 255), 11);
    hdv.setUint32(266, elemTotal, true);
    hdv.setUint32(270, t.elements.length, true);

    const targetBuf = new Uint8Array(274 + elemTotal);
    targetBuf.set(header, 0);
    let off = 274;
    for (const eb of elemBuffers) {
      targetBuf.set(eb, off);
      off += eb.length;
    }
    targetBuffers.push(targetBuf);
  }

  const bodyLen = targetBuffers.reduce((n, b) => n + b.length, 0);
  const imageSize = 11 + bodyLen;
  const totalLen = imageSize + 16;
  const out = new Uint8Array(totalLen);
  const dv = new DataView(out.buffer);

  // Prefix
  out.set(Buffer.from("DfuSe", "ascii"), 0);
  out[5] = 0x01;
  dv.setUint32(6, imageSize, true);
  out[10] = targets.length;

  let off = 11;
  for (const tb of targetBuffers) {
    out.set(tb, off);
    off += tb.length;
  }

  // Suffix (16 bytes)
  dv.setUint16(off, bcdDevice, true);
  dv.setUint16(off + 2, pid, true);
  dv.setUint16(off + 4, vid, true);
  dv.setUint16(off + 6, 0x011a, true);
  out.set(Buffer.from("UFD", "ascii"), off + 8);
  out[off + 11] = 16;
  const crc = crc32Dfu(out.subarray(0, totalLen - 4));
  dv.setUint32(off + 12, crc, true);

  return out;
}

/**
 * Creates a mock WebUSB STM32WB55 DFU device with simulated flash memory,
 * command logging, and injectable fault scenarios.
 */
function createMockDfuUsbDevice({
  interfaceName = "@Internal Flash  /0x08000000/256*04Kg",
  transferSize = 2048,
  failEraseOnceAt = null,
  failWriteOnceAtBlock = null,
  corruptVerifyByteAt = null,
  disconnectOnLeave = true,
  stallOnLeave = false,
  initialState = DFU_STATE.DFU_IDLE,
} = {}) {
  const flash = new Map(); // byte address -> byte value
  const erasedSectors = [];
  const writeBlocks = [];
  const ops = [];
  let state = initialState;
  let status = DFU_STATUS.OK;
  let addressPointer = STM32WB55_FLASH_START;
  let eraseFaultLeft = failEraseOnceAt !== null ? 1 : 0;
  let writeFaultLeft = failWriteOnceAtBlock !== null ? 1 : 0;
  let left = false;

  const device = {
    vendorId: DFU_USB_VENDOR_ID,
    productId: DFU_USB_PRODUCT_ID,
    opened: false,
    configuration: null,
    claimedInterfaces: new Set(),
    altSettings: new Map(),
    async open() {
      this.opened = true;
    },
    async close() {
      this.opened = false;
    },
    async selectConfiguration(cfg) {
      this.configuration = {
        configurationValue: cfg,
        interfaces: [
          {
            interfaceNumber: 0,
            alternates: [
              {
                alternateSetting: 0,
                interfaceClass: 0xfe,
                interfaceSubclass: 0x01,
                interfaceName,
              },
            ],
          },
        ],
      };
    },
    async claimInterface(num) {
      this.claimedInterfaces.add(num);
    },
    async releaseInterface(num) {
      this.claimedInterfaces.delete(num);
    },
    async selectAlternateInterface(num, alt) {
      this.altSettings.set(num, alt);
    },
    async controlTransferOut(setup, data) {
      const bytes =
        data instanceof Uint8Array
          ? data
          : data instanceof ArrayBuffer
            ? new Uint8Array(data)
            : ArrayBuffer.isView(data)
              ? new Uint8Array(data.buffer, data.byteOffset, data.byteLength)
              : new Uint8Array(0);
      ops.push({ dir: "out", request: setup.request, value: setup.value, length: bytes.length });

      if (setup.request === DFU_REQ.CLRSTATUS) {
        status = DFU_STATUS.OK;
        state = DFU_STATE.DFU_IDLE;
        return { status: "ok", bytesWritten: 0 };
      }
      if (setup.request === DFU_REQ.ABORT) {
        status = DFU_STATUS.OK;
        state = DFU_STATE.DFU_IDLE;
        return { status: "ok", bytesWritten: 0 };
      }
      if (setup.request === DFU_REQ.DNLOAD) {
        if (setup.value === 0) {
          if (bytes.length === 0) {
            // DFU Leave / Manifest
            state = DFU_STATE.DFU_MANIFEST_SYNC;
            left = true;
            return { status: "ok", bytesWritten: 0 };
          }
          const cmd = bytes[0];
          const addr = (bytes[1] | (bytes[2] << 8) | (bytes[3] << 16) | (bytes[4] << 24)) >>> 0;
          if (cmd === DFUSE_CMD.SET_ADDRESS) {
            addressPointer = addr;
            state = DFU_STATE.DFU_DNBUSY;
            return { status: "ok", bytesWritten: bytes.length };
          }
          if (cmd === DFUSE_CMD.ERASE_PAGE) {
            if (eraseFaultLeft > 0 && addr === failEraseOnceAt) {
              eraseFaultLeft--;
              status = DFU_STATUS.ERR_ERASE;
              state = DFU_STATE.DFU_ERROR;
              return { status: "ok", bytesWritten: bytes.length };
            }
            erasedSectors.push(addr);
            for (let i = 0; i < 4096; i++) flash.set(addr + i, 0xff);
            state = DFU_STATE.DFU_DNBUSY;
            return { status: "ok", bytesWritten: bytes.length };
          }
        } else if (setup.value >= 2) {
          if (writeFaultLeft > 0 && setup.value === failWriteOnceAtBlock) {
            writeFaultLeft--;
            status = DFU_STATUS.ERR_WRITE;
            state = DFU_STATE.DFU_ERROR;
            return { status: "ok", bytesWritten: bytes.length };
          }
          const writeAddr = addressPointer + (setup.value - 2) * transferSize;
          writeBlocks.push({ blockNum: setup.value, address: writeAddr, length: bytes.length });
          for (let i = 0; i < bytes.length; i++) {
            flash.set(writeAddr + i, bytes[i]);
          }
          state = DFU_STATE.DFU_DNBUSY;
          return { status: "ok", bytesWritten: bytes.length };
        }
      }
      return { status: "ok", bytesWritten: bytes.length };
    },
    async controlTransferIn(setup, length) {
      if (setup.requestType === "standard") {
        // Configuration, interface, and DFU functional descriptors
        const config = [9, 2, 27, 0, 1, 1, 0, 0x80, 50, 9, 4, 0, 0, 0, 0xfe, 1, 2, 0];
        config.push(9, 0x21, 0x0b, 0xff, 0, transferSize & 0xff, transferSize >> 8, 0x1a, 0x01);
        return {
          status: "ok",
          data: new DataView(new Uint8Array(config).buffer, 0, Math.min(length, 27)),
        };
      }
      ops.push({ dir: "in", request: setup.request, value: setup.value, length });

      if (setup.request === DFU_REQ.GETSTATUS) {
        if (state === DFU_STATE.DFU_MANIFEST_SYNC) {
          state = DFU_STATE.DFU_MANIFEST;
          if (stallOnLeave) return { status: "stall" };
          if (disconnectOnLeave) {
            const err = new Error("The device was disconnected.");
            err.name = "NetworkError";
            throw err;
          }
        } else if (state === DFU_STATE.DFU_DNBUSY) {
          state = DFU_STATE.DFU_DNLOAD_IDLE;
        }
        const out = new Uint8Array([status, 0, 0, 0, state, 0]);
        return { status: "ok", data: new DataView(out.buffer) };
      }

      if (setup.request === DFU_REQ.UPLOAD && setup.value >= 2) {
        const readAddr = addressPointer + (setup.value - 2) * transferSize;
        const out = new Uint8Array(length);
        for (let i = 0; i < length; i++) {
          let val = flash.has(readAddr + i) ? flash.get(readAddr + i) : 0xff;
          if (corruptVerifyByteAt !== null && readAddr + i === corruptVerifyByteAt) {
            val = val ^ 0xff;
          }
          out[i] = val;
        }
        state = DFU_STATE.DFU_UPLOAD_IDLE;
        return { status: "ok", data: new DataView(out.buffer) };
      }

      return { status: "ok", data: new DataView(new ArrayBuffer(0)) };
    },
  };

  return { device, flash, erasedSectors, writeBlocks, ops, hasLeft: () => left };
}

test("parseDfuFile parses valid DfuSe images and validates CRC-32", () => {
  const payloadA = new Uint8Array(5000);
  for (let i = 0; i < payloadA.length; i++) payloadA[i] = i & 0xff;
  const payloadB = new Uint8Array([0xde, 0xad, 0xbe, 0xef]);

  const raw = buildDfuImage({
    targets: [
      {
        altSetting: 0,
        name: "Internal Flash",
        elements: [
          { address: STM32WB55_FLASH_START, data: payloadA },
          { address: STM32WB55_FLASH_START + 0x2000, data: payloadB },
        ],
      },
    ],
  });

  const parsed = parseDfuFile(raw);
  assert.equal(parsed.version, 0x01);
  assert.equal(parsed.vid, DFU_USB_VENDOR_ID);
  assert.equal(parsed.pid, DFU_USB_PRODUCT_ID);
  assert.equal(parsed.targets.length, 1);
  assert.equal(parsed.targets[0].altSetting, 0);
  assert.equal(parsed.targets[0].name, "Internal Flash");
  assert.equal(parsed.targets[0].elements.length, 2);
  assert.equal(parsed.targets[0].elements[0].address, STM32WB55_FLASH_START);
  assert.deepEqual(parsed.targets[0].elements[0].data, payloadA);
  assert.equal(parsed.targets[0].elements[1].address, STM32WB55_FLASH_START + 0x2000);
  assert.deepEqual(parsed.targets[0].elements[1].data, payloadB);

  // Flipping a single byte invalidates the DfuSe CRC.
  const corrupted = new Uint8Array(raw);
  corrupted[300] ^= 0x01;
  assert.throws(() => parseDfuFile(corrupted), /CRC mismatch/);

  // Bad signature or truncated input is rejected.
  const badSig = new Uint8Array(raw);
  badSig[0] = 0x58;
  assert.throws(() => parseDfuFile(badSig), /missing DfuSe signature/);
  assert.throws(() => parseDfuFile(new Uint8Array(10)), /too small/);
});

test("parseMemoryDescriptor parses STM32WB55 Internal Flash and multi-segment descriptors", () => {
  const wb55 = parseMemoryDescriptor("@Internal Flash  /0x08000000/256*04Kg");
  assert.ok(wb55);
  assert.equal(wb55.name, "Internal Flash");
  assert.equal(wb55.segments.length, 1);
  assert.deepEqual(wb55.segments[0], {
    start: 0x08000000,
    end: 0x08100000,
    sectorSize: 4096,
    sectorCount: 256,
    readable: true,
    erasable: true,
    writable: true,
  });

  const multi = parseMemoryDescriptor("@Flash/0x08000000/04*016Kg,01*064Kg,07*128Ka");
  assert.ok(multi);
  assert.equal(multi.segments.length, 3);
  assert.equal(multi.segments[1].start, 0x08010000);
  assert.equal(multi.segments[1].sectorSize, 65536);
  assert.equal(multi.segments[2].readable, true);
  assert.equal(multi.segments[2].writable, false);

  assert.equal(parseMemoryDescriptor("invalid"), null);
});

test("computeEraseSectors aligns and deduplicates 4KB STM32WB55 sectors", () => {
  const mem = parseMemoryDescriptor("@Internal Flash  /0x08000000/256*04Kg");
  const sectors = computeEraseSectors(mem, 0x08000100, 0x08002500);
  assert.deepEqual(sectors, [0x08000000, 0x08001000, 0x08002000]);

  assert.throws(
    () => computeEraseSectors(mem, 0x1fff8000, 0x1fff8010),
    /outside the device's Internal Flash layout/,
  );
});

test("DfuSeDevice erases sectors, writes sequenced blocks, verifies via DFU_UPLOAD, and leaves DFU cleanly", async () => {
  // 5000 bytes spans 2 sectors (0x08000000, 0x08001000) and 3 transfer blocks (2048, 2048, 904).
  const firmware = new Uint8Array(5000);
  for (let i = 0; i < firmware.length; i++) firmware[i] = (i * 37 + 13) & 0xff;

  const parsed = parseDfuFile(
    buildDfuImage({
      targets: [
        {
          altSetting: 0,
          name: "Internal Flash",
          elements: [{ address: STM32WB55_FLASH_START, data: firmware }],
        },
      ],
    }),
  );

  const mock = createMockDfuUsbDevice({
    initialState: DFU_STATE.DFU_ERROR,
    disconnectOnLeave: true,
  });
  const dfu = new DfuSeDevice(mock.device, { transferSize: 2048, sleep: async () => {} });
  const stages = [];
  const percents = [];
  const logs = [];

  await dfu.open();
  const res = await dfu.flash(parsed, {
    verify: true,
    onStage: (s) => stages.push(s),
    onProgress: (p) => percents.push(p),
    onLog: (lvl, msg) => logs.push(`${lvl}:${msg}`),
  });
  await dfu.leave(STM32WB55_FLASH_START, {
    onStage: (s) => stages.push(s),
    onLog: (lvl, msg) => logs.push(`${lvl}:${msg}`),
  });
  await dfu.close();

  assert.equal(res.sectorsErased, 2);
  assert.equal(res.bytesWritten, 5000);
  assert.deepEqual(mock.erasedSectors, [0x08000000, 0x08001000]);
  assert.deepEqual(mock.writeBlocks, [
    { blockNum: 2, address: 0x08000000, length: 2048 },
    { blockNum: 3, address: 0x08000800, length: 2048 },
    { blockNum: 4, address: 0x08001000, length: 904 },
  ]);
  assert.equal(mock.hasLeft(), true);
  assert.equal(mock.device.opened, false);
  assert.ok(stages.some((s) => /Erasing 2 flash sectors/.test(s)));
  assert.ok(stages.some((s) => /Writing firmware/.test(s)));
  assert.ok(stages.some((s) => /Verifying flashed firmware/.test(s)));
  assert.ok(stages.some((s) => /Exiting DFU mode/.test(s)));
  assert.ok(percents.length >= 5);
  assert.ok(percents[percents.length - 1] >= 95);
  assert.ok(logs.some((l) => l.includes("firmware verification passed")));
});

test("DfuSeDevice retries transient sector erase and block write errors after CLRSTATUS + ABORT", async () => {
  const firmware = new Uint8Array(4500);
  firmware.fill(0x5a);
  const parsed = parseDfuFile(
    buildDfuImage({
      targets: [
        {
          altSetting: 0,
          name: "Internal Flash",
          elements: [{ address: STM32WB55_FLASH_START, data: firmware }],
        },
      ],
    }),
  );

  const mock = createMockDfuUsbDevice({
    failEraseOnceAt: 0x08001000,
    failWriteOnceAtBlock: 3,
  });
  const dfu = new DfuSeDevice(mock.device, {
    transferSize: 2048,
    maxRetries: 3,
    sleep: async () => {},
  });
  const warnings = [];

  await dfu.open();
  await dfu.flash(parsed, {
    verify: true,
    onLog: (lvl, msg) => {
      if (lvl === "warn") warnings.push(msg);
    },
  });
  await dfu.close();

  assert.equal(warnings.length, 2, "logged both transient erase and write retries");
  assert.ok(warnings[0].includes("Erase sector 0x8001000"));
  assert.ok(warnings[1].includes("Write block at 0x8000800"));
  assert.deepEqual(mock.erasedSectors, [0x08000000, 0x08001000]);
  assert.ok(mock.ops.some((o) => o.request === DFU_REQ.CLRSTATUS));
});

test("DfuSeDevice detects read-back verification mismatch", async () => {
  const firmware = new Uint8Array(128).fill(0x42);
  const parsed = parseDfuFile(
    buildDfuImage({
      targets: [
        {
          altSetting: 0,
          name: "Internal Flash",
          elements: [{ address: STM32WB55_FLASH_START, data: firmware }],
        },
      ],
    }),
  );

  const mock = createMockDfuUsbDevice({ corruptVerifyByteAt: STM32WB55_FLASH_START + 17 });
  const dfu = new DfuSeDevice(mock.device, { sleep: async () => {} });
  await dfu.open();
  await assert.rejects(
    () => dfu.flash(parsed, { verify: true }),
    (err) =>
      err instanceof DfuError && err.code === "verify" && /Verification mismatch/.test(err.message),
  );
  await dfu.close();
});

test("DfuSeDevice blocks option-byte (altSetting != 0) and out-of-flash targets before erasing", async () => {
  const optionBytesDfu = parseDfuFile(
    buildDfuImage({
      targets: [
        {
          altSetting: 1,
          name: "Option Bytes",
          elements: [{ address: 0x1fff8000, data: new Uint8Array([0xaa, 0x55]) }],
        },
      ],
    }),
  );

  const mock = createMockDfuUsbDevice();
  const dfu = new DfuSeDevice(mock.device, { sleep: async () => {} });
  await dfu.open();
  await assert.rejects(
    () => dfu.flash(optionBytesDfu),
    (err) =>
      err instanceof DfuError && err.code === "unsupported_target" && /qFlipper/.test(err.message),
  );
  assert.equal(mock.erasedSectors.length, 0, "no flash sector was erased");
  await dfu.close();
});

test("WebUSB discovery helpers filter for STM32 DFU VID/PID and describeDfuError classifies OS errors", async () => {
  assert.equal(isWebUsbSupported(null), false);
  assert.equal(isWebUsbSupported({}), false);

  const dfuDev = { vendorId: DFU_USB_VENDOR_ID, productId: DFU_USB_PRODUCT_ID };
  const otherDev = { vendorId: 0x0483, productId: 0x5740 };
  let requestedFilters = null;
  const fakeNav = {
    usb: {
      async getDevices() {
        return [otherDev, dfuDev];
      },
      async requestDevice(opts) {
        requestedFilters = opts.filters;
        return dfuDev;
      },
    },
  };

  assert.equal(isWebUsbSupported(fakeNav), true);
  assert.deepEqual(await findKnownDfuDevices(fakeNav), [dfuDev]);
  assert.equal(await requestDfuDevice(fakeNav), dfuDev);
  assert.deepEqual(requestedFilters, [DFU_USB_FILTER]);

  const secErr = Object.assign(new Error("Access denied"), { name: "SecurityError" });
  const describedSec = describeDfuError(secErr);
  assert.equal(describedSec.showDriverHelp, true);
  assert.match(describedSec.message, /WinUSB.*udev/i);

  const cancelErr = Object.assign(new Error("No device selected"), { name: "NotFoundError" });
  const describedCancel = describeDfuError(cancelErr);
  assert.equal(describedCancel.cancelled, true);
  assert.equal(describedCancel.showDriverHelp, false);
});

for (const transferSize of [1024, 2048]) {
  test(`DfuSeDevice writes in the ${transferSize}-byte blocks the bootloader reports and accepts a stalled leave`, async () => {
    const firmware = Uint8Array.from({ length: 5000 }, (_, i) => (i * 7) & 0xff);
    const parsed = parseDfuFile(
      buildDfuImage({
        targets: [
          {
            altSetting: 0,
            name: "Internal Flash",
            elements: [{ address: STM32WB55_FLASH_START, data: firmware }],
          },
        ],
      }),
    );
    const mock = createMockDfuUsbDevice({ transferSize, stallOnLeave: true });
    const dfu = new DfuSeDevice(mock.device, { sleep: async () => {} });
    await dfu.open();
    await dfu.flash(parsed, { verify: true });
    await dfu.leave();
    assert.equal(mock.writeBlocks[0].length, transferSize);
    assert.equal(mock.writeBlocks.length, Math.ceil(firmware.length / transferSize));
    for (let i = 0; i < firmware.length; i++) {
      assert.equal(mock.flash.get(STM32WB55_FLASH_START + i), firmware[i]);
    }
    assert.equal(mock.hasLeft(), true);
  });
}

test("DfuSeDevice refuses to start when the bootloader reports no transfer size", async () => {
  const mock = createMockDfuUsbDevice({ transferSize: 0 });
  const dfu = new DfuSeDevice(mock.device, { sleep: async () => {} });
  await assert.rejects(
    () => dfu.open(),
    (err) => err instanceof DfuError && /Nothing was erased/.test(err.message),
  );
  assert.equal(mock.erasedSectors.length, 0);
});
