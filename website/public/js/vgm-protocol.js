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

export function mapKeyboardEvent(event) {
  if (!event || event.ctrlKey || event.metaKey || event.altKey) return null;
  switch (event.key) {
    case "ArrowUp":
      return { key: USB_DISPLAY_KEY.UP, longPress: false };
    case "ArrowDown":
      return { key: USB_DISPLAY_KEY.DOWN, longPress: false };
    case "ArrowLeft":
      return { key: USB_DISPLAY_KEY.LEFT, longPress: false };
    case "ArrowRight":
      return { key: USB_DISPLAY_KEY.RIGHT, longPress: false };
    case "Enter":
      return { key: USB_DISPLAY_KEY.ENTER, longPress: Boolean(event.shiftKey) };
    case "Escape":
      return { key: USB_DISPLAY_KEY.ESC, longPress: false };
    case "Tab":
      return {
        key: event.shiftKey ? USB_DISPLAY_KEY.SHIFT_TAB : USB_DISPLAY_KEY.TAB,
        longPress: false,
      };
    case "Backspace":
      return { key: USB_DISPLAY_KEY.BACKSPACE, longPress: false };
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
    this.palette = new Uint8Array(0);
    this.rgba = new Uint8ClampedArray(0);
    this.frameSeq = 0;
    this.resetBuffer();
  }

  resetBuffer() {
    this._state = 0; // 0: wait MAGIC0, 1: wait MAGIC1, 2: header, 3: payload
    this._hdr = new Uint8Array(HDR_LEN);
    this._hdrPos = 0;
    this._type = 0;
    this._len = 0;
    this._payload = null;
    this._payloadPos = 0;
  }

  feed(chunk) {
    if (!chunk || !chunk.length) return;
    for (let i = 0; i < chunk.length; i++) {
      const b = chunk[i];
      if (this._state === 0) {
        if (b === MAGIC0) {
          this._hdr[0] = b;
          this._state = 1;
        }
      } else if (this._state === 1) {
        if (b === MAGIC1) {
          this._hdr[1] = b;
          this._hdrPos = 2;
          this._state = 2;
        } else if (b !== MAGIC0) {
          this._state = 0;
        }
      } else if (this._state === 2) {
        this._hdr[this._hdrPos++] = b;
        if (this._hdrPos === HDR_LEN) {
          this._type = this._hdr[2];
          this._len = this._hdr[3] | (this._hdr[4] << 8);
          if (this._len > MAX_PACKET_LEN) {
            this._state = 0;
            continue;
          }
          if (this._len === 0) {
            this._dispatch(this._type, new Uint8Array(0));
            this._state = 0;
          } else {
            this._payload = new Uint8Array(this._len);
            this._payloadPos = 0;
            this._state = 3;
          }
        }
      } else if (this._state === 3) {
        this._payload[this._payloadPos++] = b;
        if (this._payloadPos === this._len) {
          const payload = this._payload;
          this._payload = null;
          this._state = 0;
          this._dispatch(this._type, payload);
        }
      }
    }
  }

  _dispatch(type, payload) {
    if (type === MSG_HELLO) {
      this._handleHello(payload);
    } else if (type === MSG_ROW) {
      this._handleRow(payload);
    } else if (type === MSG_FRAME) {
      this._handleFrame(payload);
    }
  }

  _handleHello(payload) {
    if (payload.length < 6) return;
    const width = payload[0] | (payload[1] << 8);
    const height = payload[2] | (payload[3] << 8);
    const count = payload[4] | (payload[5] << 8);
    if (width === 0 || height === 0 || width > 1024 || height > 1024) return;
    if (payload.length < 6 + count * 3) return;

    const sizeChanged = width !== this.width || height !== this.height;
    this.width = width;
    this.height = height;
    this.paletteCount = count;
    this.palette = payload.slice(6, 6 + count * 3);
    if (sizeChanged) {
      this.rgba = new Uint8ClampedArray(width * height * 4);
      for (let i = 3; i < this.rgba.length; i += 4) this.rgba[i] = 255;
    }
    this.onHello?.({ width, height, paletteCount: count, palette: this.palette });
  }

  _handleRow(payload) {
    if (this.width === 0 || this.height === 0 || payload.length < 2) return;
    const y = payload[0] | (payload[1] << 8);
    if (y >= this.height) return;

    const rowOffset = y * this.width * 4;
    let x = 0;
    for (let i = 2; i + 1 < payload.length && x < this.width; i += 2) {
      const count = payload[i];
      const idx = payload[i + 1];
      if (count === 0) continue;
      const pOff = idx < this.paletteCount ? idx * 3 : -1;
      const r = pOff >= 0 ? this.palette[pOff] : 0;
      const g = pOff >= 0 ? this.palette[pOff + 1] : 0;
      const b = pOff >= 0 ? this.palette[pOff + 2] : 0;
      const end = Math.min(this.width, x + count);
      for (; x < end; x++) {
        const dst = rowOffset + x * 4;
        this.rgba[dst] = r;
        this.rgba[dst + 1] = g;
        this.rgba[dst + 2] = b;
        this.rgba[dst + 3] = 255;
      }
    }
    this.onRow?.({ y });
  }

  _handleFrame(payload) {
    if (payload.length < 2 || this.width === 0 || this.height === 0) return;
    const seq = payload[0] | (payload[1] << 8);
    this.frameSeq = seq;
    this.onFrame?.({ seq, width: this.width, height: this.height, rgba: this.rgba });
  }
}
