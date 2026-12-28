// Flipware Video Game Module USB display stream protocol codec.
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Wire format (both directions): 0xA5 0x5A type:u8 len:u16le payload[len]
// Matches app/desktop/usb_display.h in Flipware's VGM firmware.

export const VGM_USB_FILTERS = [
  { usbVendorId: 0x2e8a, usbProductId: 0x000b },
  { usbVendorId: 0x2e8a },
];

export const MAGIC0 = 0xa5;
export const MAGIC1 = 0x5a;
export const HDR_LEN = 5;

export const MSG_HELLO = 0x01;
export const MSG_ROW = 0x02;
export const MSG_FRAME = 0x03;

export const MSG_REFRESH = 0x10;
export const MSG_KEY = 0x11;
export const MSG_CLICK = 0x12;
export const MSG_WHEEL = 0x13;
export const MSG_TEXT = 0x14;

// HELLO's optional caps: what the firmware takes beyond the first version.
export const CAP_TEXT = 1 << 0;
export const CAP_BUTTONS = 1 << 1;

// The firmware receives messages in a 64-byte buffer, header included.
export const TEXT_MAX = 59;

export const USB_DISPLAY_KEY = Object.freeze({
  UP: 1,
  DOWN: 2,
  LEFT: 3,
  RIGHT: 4,
  ENTER: 5,
  ESC: 6,
  TAB: 7,
  BACKSPACE: 8,
  SHIFT_TAB: 9,
});

const MAX_PACKET_LEN = 4096;
const EMPTY_PAYLOAD = new Uint8Array(0);
const IS_LITTLE_ENDIAN = new Uint8Array(new Uint32Array([0x11223344]).buffer)[0] === 0x44;

function packRgba32(r, g, b, a = 0xff) {
  return IS_LITTLE_ENDIAN
    ? (((a & 0xff) << 24) | ((b & 0xff) << 16) | ((g & 0xff) << 8) | (r & 0xff)) >>> 0
    : (((r & 0xff) << 24) | ((g & 0xff) << 16) | ((b & 0xff) << 8) | (a & 0xff)) >>> 0;
}

const OPAQUE_BLACK_32 = packRgba32(0, 0, 0, 0xff);

function buildFrame(type, payload = null) {
  const len = payload ? payload.length : 0;
  const out = new Uint8Array(HDR_LEN + len);
  out[0] = MAGIC0;
  out[1] = MAGIC1;
  out[2] = type & 0xff;
  out[3] = len & 0xff;
  out[4] = (len >> 8) & 0xff;
  if (payload && len > 0) out.set(payload, HDR_LEN);
  return out;
}

export function encodeRefresh() {
  return buildFrame(MSG_REFRESH);
}

export function encodeKey(key, longPress = false) {
  return buildFrame(MSG_KEY, new Uint8Array([key & 0xff, longPress ? 1 : 0]));
}

export function encodeClick(x, y, button = 0) {
  const xi = Math.max(0, Math.min(0xffff, Math.trunc(x)));
  const yi = Math.max(0, Math.min(0xffff, Math.trunc(y)));
  return buildFrame(
    MSG_CLICK,
    new Uint8Array([xi & 0xff, (xi >> 8) & 0xff, yi & 0xff, (yi >> 8) & 0xff, button & 0xff]),
  );
}

export function encodeWheel(delta) {
  const clamped = Math.max(-127, Math.min(127, Math.trunc(delta)));
  return buildFrame(MSG_WHEEL, new Uint8Array([clamped & 0xff]));
}

/** Printable ASCII of `text` as one TEXT packet (null when nothing is left to send). */
export function encodeText(text) {
  const codes = [...text].map((c) => c.codePointAt(0)).filter((c) => c >= 0x20 && c <= 0x7e);
  return codes.length ? buildFrame(MSG_TEXT, new Uint8Array(codes.slice(0, TEXT_MAX))) : null;
}

/** The character a key press types, or null for keys and shortcuts that type none. */
export function mapTextEvent(event) {
  if (!event || event.isComposing || event.metaKey) return null;
  // AltGr reports as Ctrl+Alt on Windows, and types characters such as @ and {.
  const altGraph = Boolean(event.getModifierState?.("AltGraph"));
  if ((event.ctrlKey || event.altKey) && !altGraph) return null;
  return event.key?.length === 1 && event.key >= " " && event.key <= "~" ? event.key : null;
}

export function mapKeyboardEvent(event) {
  if (!event || event.ctrlKey || event.metaKey || event.altKey) return null;
  const longPress = Boolean(event.shiftKey);
  switch (event.key) {
    case "ArrowUp":
      return { key: USB_DISPLAY_KEY.UP, longPress };
    case "ArrowDown":
      return { key: USB_DISPLAY_KEY.DOWN, longPress };
    case "ArrowLeft":
      return { key: USB_DISPLAY_KEY.LEFT, longPress };
    case "ArrowRight":
      return { key: USB_DISPLAY_KEY.RIGHT, longPress };
    case "Enter":
      return { key: USB_DISPLAY_KEY.ENTER, longPress };
    case "Escape":
      return { key: USB_DISPLAY_KEY.ESC, longPress };
    case "Tab":
      return {
        key: event.shiftKey ? USB_DISPLAY_KEY.SHIFT_TAB : USB_DISPLAY_KEY.TAB,
        longPress: false,
      };
    case "Backspace":
      return { key: USB_DISPLAY_KEY.BACKSPACE, longPress };
    default:
      return null;
  }
}

export function mapPointerToFramebuffer(clientX, clientY, rect, width, height) {
  if (!rect || rect.width <= 0 || rect.height <= 0 || width <= 0 || height <= 0) {
    return null;
  }
  const relX = (clientX - rect.left) / rect.width;
  const relY = (clientY - rect.top) / rect.height;
  const x = Math.max(0, Math.min(width - 1, Math.floor(relX * width)));
  const y = Math.max(0, Math.min(height - 1, Math.floor(relY * height)));
  return { x, y };
}

/**
 * Stateful streaming parser for Device -> Host USB display frames.
 * Maintains the RGB888 palette and RGBA framebuffer and invokes callbacks on
 * HELLO and FRAME messages.
 */
export class VgmStreamParser {
  constructor({ onHello, onRow, onFrame } = {}) {
    this.onHello = onHello || null;
    this.onRow = onRow || null;
    this.onFrame = onFrame || null;
    this.width = 0;
    this.height = 0;
    this.paletteCount = 0;
    this.version = 0;
    this.caps = 0;
    this.palette = new Uint8Array(0);
    this._palette32 = new Uint32Array(0);
    this.rgba = new Uint8ClampedArray(0);
    this._rgba32 = new Uint32Array(0);
    this.frameSeq = 0;
    this._hdr = new Uint8Array(HDR_LEN);
    this._scratch = new Uint8Array(MAX_PACKET_LEN);
    this.dirtyMinY = -1;
    this.dirtyMaxY = -1;
    this.resetBuffer();
  }

  resetBuffer() {
    this._state = 0; // 0: wait MAGIC0, 1: wait MAGIC1, 2: header, 3: payload
    this._hdrPos = 0;
    this._type = 0;
    this._len = 0;
    this._payloadPos = 0;
    this.dirtyMinY = -1;
    this.dirtyMaxY = -1;
  }

  feed(chunk) {
    if (!chunk || !chunk.length) return;
    const chunkLen = chunk.length;
    const isTyped = typeof chunk.subarray === "function";
    let i = 0;
    while (i < chunkLen) {
      if (this._state === 0) {
        const b = chunk[i++];
        if (b === MAGIC0) {
          this._hdr[0] = b;
          this._state = 1;
        }
      } else if (this._state === 1) {
        const b = chunk[i++];
        if (b === MAGIC1) {
          this._hdr[1] = b;
          this._hdrPos = 2;
          this._state = 2;
        } else if (b !== MAGIC0) {
          this._state = 0;
        }
      } else if (this._state === 2) {
        this._hdr[this._hdrPos++] = chunk[i++];
        if (this._hdrPos === HDR_LEN) {
          this._type = this._hdr[2];
          this._len = this._hdr[3] | (this._hdr[4] << 8);
          if (this._len > MAX_PACKET_LEN) {
            this._state = 0;
            continue;
          }
          if (this._len === 0) {
            const type = this._type;
            this._state = 0;
            this._dispatch(type, EMPTY_PAYLOAD, 0);
          } else {
            this._payloadPos = 0;
            this._state = 3;
          }
        }
      } else if (this._state === 3) {
        const remaining = this._len - this._payloadPos;
        const avail = chunkLen - i;
        const copyLen = remaining < avail ? remaining : avail;
        if (isTyped) {
          const src = i === 0 && copyLen === chunkLen ? chunk : chunk.subarray(i, i + copyLen);
          this._scratch.set(src, this._payloadPos);
        } else {
          for (let k = 0; k < copyLen; k++) {
            this._scratch[this._payloadPos + k] = chunk[i + k];
          }
        }
        this._payloadPos += copyLen;
        i += copyLen;
        if (this._payloadPos === this._len) {
          const type = this._type;
          const len = this._len;
          this._state = 0;
          this._payloadPos = 0;
          this._dispatch(type, this._scratch, len);
        }
      }
    }
  }

  _dispatch(type, payload, len = payload.length) {
    if (type === MSG_HELLO) {
      this._handleHello(payload, len);
    } else if (type === MSG_ROW) {
      this._handleRow(payload, len);
    } else if (type === MSG_FRAME) {
      this._handleFrame(payload, len);
    }
  }

  _handleHello(payload, len = payload.length) {
    if (len < 6) return;
    const width = payload[0] | (payload[1] << 8);
    const height = payload[2] | (payload[3] << 8);
    const count = payload[4] | (payload[5] << 8);
    if (width === 0 || height === 0 || width > 1024 || height > 1024) return;
    if (len < 6 + count * 3) return;

    // Optional trailer: version:u8 caps:u16le. Older firmware sends none.
    const end = 6 + count * 3;
    this.version = len >= end + 3 ? payload[end] : 0;
    this.caps = len >= end + 3 ? payload[end + 1] | (payload[end + 2] << 8) : 0;

    const sizeChanged = width !== this.width || height !== this.height;
    this.width = width;
    this.height = height;
    this.paletteCount = count;
    this.palette = payload.slice(6, 6 + count * 3);
    const palette32 = new Uint32Array(count);
    for (let i = 0; i < count; i++) {
      const pOff = 6 + i * 3;
      palette32[i] = packRgba32(payload[pOff], payload[pOff + 1], payload[pOff + 2], 0xff);
    }
    this._palette32 = palette32;
    if (sizeChanged) {
      this.rgba = new Uint8ClampedArray(width * height * 4);
      this._rgba32 = new Uint32Array(this.rgba.buffer, this.rgba.byteOffset, width * height);
      this._rgba32.fill(OPAQUE_BLACK_32);
      this.dirtyMinY = 0;
      this.dirtyMaxY = height - 1;
    }
    this.onHello?.({ width, height, paletteCount: count, palette: this.palette });
  }

  _handleRow(payload, len = payload.length) {
    if (this.width === 0 || this.height === 0 || len < 2) return;
    const y = payload[0] | (payload[1] << 8);
    if (y >= this.height) return;

    const width = this.width;
    const rowStart = y * width;
    const rgba32 = this._rgba32;
    const palette32 = this._palette32;
    const paletteCount = this.paletteCount;
    let x = 0;
    for (let i = 2; i + 1 < len && x < width; i += 2) {
      const count = payload[i];
      const idx = payload[i + 1];
      if (count === 0) continue;
      const color = idx < paletteCount ? palette32[idx] : OPAQUE_BLACK_32;
      const end = x + count < width ? x + count : width;
      rgba32.fill(color, rowStart + x, rowStart + end);
      x = end;
    }
    if (this.dirtyMinY < 0 || y < this.dirtyMinY) this.dirtyMinY = y;
    if (y > this.dirtyMaxY) this.dirtyMaxY = y;
    this.onRow?.({ y });
  }

  _handleFrame(payload, len = payload.length) {
    if (len < 2 || this.width === 0 || this.height === 0) return;
    const seq = payload[0] | (payload[1] << 8);
    const dirtyMinY = this.dirtyMinY;
    const dirtyMaxY = this.dirtyMaxY;
    this.dirtyMinY = -1;
    this.dirtyMaxY = -1;
    this.frameSeq = seq;
    this.onFrame?.({
      seq,
      width: this.width,
      height: this.height,
      rgba: this.rgba,
      dirtyMinY,
      dirtyMaxY,
    });
  }
}
