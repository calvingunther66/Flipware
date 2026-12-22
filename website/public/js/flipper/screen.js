// Flipware web installer: renders 128x64 monochrome Flipper screen frames onto
// a canvas in a single ImageData pass, handling all four screen orientations.
//
// The Flipper sends 1024 bytes (128 columns x 8 pages of 8 vertical pixels,
// LSB at the top of each 8-pixel column) along with a PB_Gui.ScreenOrientation
// value (0 horizontal, 1 horizontal flip, 2 vertical, 3 vertical flip).
//
// SPDX-License-Identifier: GPL-3.0-or-later

import { SCREEN_ORIENTATION } from "./protobuf.js";

export const SCREEN_WIDTH = 128;
export const SCREEN_HEIGHT = 64;
export const FRAME_BYTES = (SCREEN_WIDTH * SCREEN_HEIGHT) / 8;

// Dark monochrome LCD pixel ink; inactive pixels stay transparent so the
// bezel's --lcd background shows through in both light and dark modes.
const INK = [0x11, 0x11, 0x11, 0xff];
const LIGHT_INK = [0xff, 0xff, 0xff, 0xff];
const BLACK_RGBA = Object.freeze([0x00, 0x00, 0x00, 0xff]);
const WHITE_RGBA = Object.freeze([0xff, 0xff, 0xff, 0xff]);

function isRgbaTuple(value) {
  return (
    value != null &&
    typeof value !== "string" &&
    (Array.isArray(value) || ArrayBuffer.isView(value)) &&
    value.length >= 4
  );
}

function clampByte(n) {
  return Math.max(0, Math.min(255, Math.round(n)));
}

function parseAlphaChannel(raw) {
  if (raw == null || raw === "") return 255;
  const trimmed = String(raw).trim();
  if (trimmed.endsWith("%")) {
    const pct = Number.parseFloat(trimmed.slice(0, -1));
    return Number.isFinite(pct) ? clampByte((pct / 100) * 255) : null;
  }
  const num = Number.parseFloat(trimmed);
  return Number.isFinite(num) ? clampByte(num * 255) : null;
}

// Parse a computed CSS rgb()/rgba() or hex color string into an [r, g, b, a]
// tuple of 0..255 integers. Returns null for unparsed keywords (e.g. "Canvas",
// "CanvasText") or invalid values so minimal DOMs like jsdom fall back safely.
export function parseCssColorToRgba(value) {
  if (typeof value !== "string") return null;
  const trimmed = value.trim();
  if (!trimmed) return null;

  const rgbMatch =
    /^rgba?\(\s*(\d+(?:\.\d+)?)\s*(?:,\s*|\s+)(\d+(?:\.\d+)?)\s*(?:,\s*|\s+)(\d+(?:\.\d+)?)(?:\s*(?:,|\/)\s*([0-9.]+%?))?\s*\)$/i.exec(
      trimmed,
    );
  if (rgbMatch) {
    const r = Number.parseFloat(rgbMatch[1]);
    const g = Number.parseFloat(rgbMatch[2]);
    const b = Number.parseFloat(rgbMatch[3]);
    const a = parseAlphaChannel(rgbMatch[4]);
    if (!Number.isFinite(r) || !Number.isFinite(g) || !Number.isFinite(b) || a === null) {
      return null;
    }
    return [clampByte(r), clampByte(g), clampByte(b), a];
  }

  const hexMatch = /^#([0-9a-f]{3}|[0-9a-f]{4}|[0-9a-f]{6}|[0-9a-f]{8})$/i.exec(trimmed);
  if (hexMatch) {
    const hex = hexMatch[1];
    if (hex.length === 3 || hex.length === 4) {
      const r = Number.parseInt(hex[0] + hex[0], 16);
      const g = Number.parseInt(hex[1] + hex[1], 16);
      const b = Number.parseInt(hex[2] + hex[2], 16);
      const a = hex.length === 4 ? Number.parseInt(hex[3] + hex[3], 16) : 255;
      return [r, g, b, a];
    }
    const r = Number.parseInt(hex.slice(0, 2), 16);
    const g = Number.parseInt(hex.slice(2, 4), 16);
    const b = Number.parseInt(hex.slice(4, 6), 16);
    const a = hex.length === 8 ? Number.parseInt(hex.slice(6, 8), 16) : 255;
    return [r, g, b, a];
  }

  return null;
}

function rgbaToCss(rgba) {
  if (rgba[3] >= 255) {
    return `rgb(${rgba[0]}, ${rgba[1]}, ${rgba[2]})`;
  }
  return `rgba(${rgba[0]}, ${rgba[1]}, ${rgba[2]}, ${Number((rgba[3] / 255).toFixed(3))})`;
}

function getMatchMedia(win) {
  if (win && typeof win.matchMedia === "function") {
    return win.matchMedia.bind(win);
  }
  if (typeof window !== "undefined" && typeof window.matchMedia === "function") {
    return window.matchMedia.bind(window);
  }
  if (typeof matchMedia === "function") {
    return matchMedia;
  }
  return null;
}

export function isForcedColorsActive(win = typeof window !== "undefined" ? window : null) {
  const matchMediaFn = getMatchMedia(win);
  if (!matchMediaFn) return false;
  try {
    return Boolean(matchMediaFn("(forced-colors: active)")?.matches);
  } catch {
    return false;
  }
}

// Resolve system CanvasText (active pixels) and Canvas (inactive pixels) into
// RGBA tuples when forced-colors mode is active. Returns null when forced
// colors are inactive. Falls back safely if computed styles are unparsed.
export function resolveForcedColorsPalette(
  doc = typeof document !== "undefined" ? document : null,
  win = typeof window !== "undefined" ? window : null,
) {
  if (!isForcedColorsActive(win)) return null;

  let ink = null;
  let bg = null;

  if (
    doc &&
    typeof doc.createElement === "function" &&
    win &&
    typeof win.getComputedStyle === "function"
  ) {
    const mount = doc.body || doc.documentElement;
    if (mount && typeof mount.appendChild === "function") {
      let probe = null;
      try {
        probe = doc.createElement("span");
        probe.style.color = "CanvasText";
        probe.style.backgroundColor = "Canvas";
        probe.style.position = "absolute";
        probe.style.visibility = "hidden";
        probe.style.pointerEvents = "none";
        mount.appendChild(probe);
        const style = win.getComputedStyle(probe);
        const parsedInk = parseCssColorToRgba(style?.color);
        const parsedBg = parseCssColorToRgba(style?.backgroundColor);
        if (parsedInk && parsedInk[3] > 0) ink = parsedInk;
        if (parsedBg && parsedBg[3] > 0) bg = parsedBg;
      } catch {
        /* ignore in minimal test DOMs */
      } finally {
        if (probe && typeof probe.remove === "function") {
          try {
            probe.remove();
          } catch {
            /* ignore */
          }
        }
      }
    }
  }

  if (!ink || !bg) {
    let prefersDark = false;
    const matchMediaFn = getMatchMedia(win);
    if (matchMediaFn) {
      try {
        prefersDark = Boolean(matchMediaFn("(prefers-color-scheme: dark)")?.matches);
      } catch {
        prefersDark = false;
      }
    }
    ink = prefersDark ? [...WHITE_RGBA] : [...BLACK_RGBA];
    bg = prefersDark ? [...BLACK_RGBA] : [...WHITE_RGBA];
  }

  return {
    ink,
    bg,
    bgCss: rgbaToCss(bg),
  };
}

export const LCD_THEMES = Object.freeze({
  monochrome: Object.freeze({
    id: "monochrome",
    label: "Monochrome",
    bg: "#c5d1be",
    ink: INK,
  }),
  orange: Object.freeze({
    id: "orange",
    label: "Classic Orange",
    bg: "#ff8c29",
    ink: INK,
  }),
  white: Object.freeze({
    id: "white",
    label: "White",
    bg: "#ffffff",
    ink: INK,
  }),
  "high-contrast": Object.freeze({
    id: "high-contrast",
    label: "High Contrast",
    bg: "#000000",
    ink: LIGHT_INK,
  }),
});

export function isVerticalOrientation(orientation) {
  return (
    orientation === SCREEN_ORIENTATION.VERTICAL || orientation === SCREEN_ORIENTATION.VERTICAL_FLIP
  );
}

// Decode a 1024-byte Flipper framebuffer into an RGBA Uint8ClampedArray with
// the oriented width and height. Inactive pixels default to transparent
// [0, 0, 0, 0] unless an optional 4-byte RGBA `bg` tuple is supplied.
export function decodeFrameToRgba(
  data,
  orientation = SCREEN_ORIENTATION.HORIZONTAL,
  out = null,
  ink = INK,
  bg = null,
) {
  const vertical = isVerticalOrientation(orientation);
  const width = vertical ? SCREEN_HEIGHT : SCREEN_WIDTH;
  const height = vertical ? SCREEN_WIDTH : SCREEN_HEIGHT;
  const rgba =
    out && out.length === width * height * 4 ? out : new Uint8ClampedArray(width * height * 4);
  const pixelInk = isRgbaTuple(ink) ? ink : INK;
  const pixelBg = isRgbaTuple(bg) ? bg : null;

  if (pixelBg && (pixelBg[0] !== 0 || pixelBg[1] !== 0 || pixelBg[2] !== 0 || pixelBg[3] !== 0)) {
    for (let i = 0; i < rgba.length; i += 4) {
      rgba[i] = pixelBg[0];
      rgba[i + 1] = pixelBg[1];
      rgba[i + 2] = pixelBg[2];
      rgba[i + 3] = pixelBg[3];
    }
  } else {
    rgba.fill(0);
  }

  if (!data || data.length < FRAME_BYTES) {
    return { width, height, rgba };
  }

  for (let x = 0; x < SCREEN_WIDTH; x++) {
    for (let y = 0; y < SCREEN_HEIGHT; y++) {
      const byte = data[(y >> 3) * SCREEN_WIDTH + x];
      if ((byte & (1 << (y & 7))) === 0) continue;

      let dx, dy;
      if (orientation === SCREEN_ORIENTATION.HORIZONTAL_FLIP) {
        dx = SCREEN_WIDTH - 1 - x;
        dy = SCREEN_HEIGHT - 1 - y;
      } else if (orientation === SCREEN_ORIENTATION.VERTICAL) {
        dx = SCREEN_HEIGHT - 1 - y;
        dy = x;
      } else if (orientation === SCREEN_ORIENTATION.VERTICAL_FLIP) {
        dx = y;
        dy = SCREEN_WIDTH - 1 - x;
      } else {
        dx = x;
        dy = y;
      }

      const off = (dy * width + dx) * 4;
      rgba[off] = pixelInk[0];
      rgba[off + 1] = pixelInk[1];
      rgba[off + 2] = pixelInk[2];
      rgba[off + 3] = pixelInk[3];
    }
  }

  return { width, height, rgba };
}

const imageDataCache = new WeakMap();

export function renderScreenFrame(
  canvas,
  data,
  orientation = SCREEN_ORIENTATION.HORIZONTAL,
  ink = INK,
  bg = null,
) {
  if (!canvas || !data || data.length < FRAME_BYTES) return false;
  const vertical = isVerticalOrientation(orientation);
  const width = vertical ? SCREEN_HEIGHT : SCREEN_WIDTH;
  const height = vertical ? SCREEN_WIDTH : SCREEN_HEIGHT;

  if (canvas.width !== width) canvas.width = width;
  if (canvas.height !== height) canvas.height = height;
  canvas.dataset.orientation = vertical ? "vertical" : "horizontal";

  const ctx = canvas.getContext && canvas.getContext("2d");
  if (!ctx) return false;

  let cached = imageDataCache.get(canvas);
  if (!cached || cached.width !== width || cached.height !== height) {
    cached = { width, height, imageData: ctx.createImageData(width, height) };
    imageDataCache.set(canvas, cached);
  }
  const pixelInk =
    ink && !Array.isArray(ink) && !ArrayBuffer.isView(ink) && ink.ink ? ink.ink : ink;
  const pixelBg = isRgbaTuple(bg) ? bg : null;
  decodeFrameToRgba(data, orientation, cached.imageData.data, pixelInk, pixelBg);
  ctx.putImageData(cached.imageData, 0, 0);
  return true;
}

export function clearScreen(canvas) {
  if (!canvas) return;
  imageDataCache.delete(canvas);
  canvas.width = SCREEN_WIDTH;
  canvas.height = SCREEN_HEIGHT;
  canvas.dataset.orientation = "horizontal";
  const ctx = canvas.getContext && canvas.getContext("2d");
  if (ctx) ctx.clearRect(0, 0, canvas.width, canvas.height);
}

function createScaledCanvas(canvas, scale = 4, { bg = "#c5d1be" } = {}) {
  const w = (canvas.width || SCREEN_WIDTH) * scale;
  const h = (canvas.height || SCREEN_HEIGHT) * scale;
  const out = document.createElement("canvas");
  out.width = w;
  out.height = h;
  let ctx = null;
  try {
    ctx = out.getContext && out.getContext("2d");
  } catch (e) {
    ctx = null;
  }
  if (ctx && typeof ctx.drawImage === "function") {
    if (bg && typeof ctx.fillRect === "function") {
      ctx.fillStyle = bg;
      ctx.fillRect(0, 0, w, h);
    }
    ctx.imageSmoothingEnabled = false;
    ctx.drawImage(canvas, 0, 0, w, h);
    return out;
  }
  return null;
}

// Render an upscaled, crisp (nearest-neighbor) PNG data URL from a canvas.
// Fills the background first because renderScreenFrame leaves inactive pixels
// transparent so the bezel's LCD background shows through on the page.
export function exportScaledPngDataUrl(canvas, scale = 4, { bg = "#c5d1be" } = {}) {
  const out = createScaledCanvas(canvas, scale, { bg });
  if (out && typeof out.toDataURL === "function") return out.toDataURL("image/png");
  if (typeof canvas.toDataURL === "function") return canvas.toDataURL("image/png");
  return null;
}

// Render an upscaled, crisp (nearest-neighbor) PNG Blob from a canvas for
// clipboard writes via ClipboardItem.
export function exportScaledPngBlob(canvas, scale = 4, { bg = "#c5d1be" } = {}) {
  if (!canvas) return Promise.resolve(null);
  const out = createScaledCanvas(canvas, scale, { bg });
  const target = out || canvas;
  if (target && typeof target.toBlob === "function") {
    return new Promise((resolve) => {
      try {
        target.toBlob((blob) => resolve(blob || null), "image/png");
      } catch {
        resolve(null);
      }
    });
  }
  if (target && typeof target.toDataURL === "function") {
    try {
      const dataUrl = target.toDataURL("image/png");
      const comma = typeof dataUrl === "string" ? dataUrl.indexOf(",") : -1;
      if (comma > 0 && dataUrl.startsWith("data:image/png;base64,")) {
        const bin = atob(dataUrl.slice(comma + 1));
        const bytes = new Uint8Array(bin.length);
        for (let i = 0; i < bin.length; i++) bytes[i] = bin.charCodeAt(i);
        return Promise.resolve(new Blob([bytes], { type: "image/png" }));
      }
    } catch {
      return Promise.resolve(null);
    }
  }
  return Promise.resolve(null);
}

// Encode a 128x64 monochrome pixel array (1 byte per pixel; truthy = ink/on)
// into a 1024-byte XBM buffer in horizontal row-major LSB-first layout,
// matching canvas_draw_xbm in applications/services/rpc/rpc_gui.c.
export function encodePixelsToXbm(pixels, width = SCREEN_WIDTH, height = SCREEN_HEIGHT) {
  if (!pixels || pixels.length < width * height) {
    throw new Error(
      `Expected at least ${width * height} pixels (got ${pixels ? pixels.length : 0})`,
    );
  }
  const bytesPerRow = Math.ceil(width / 8);
  const out = new Uint8Array(bytesPerRow * height);
  for (let y = 0; y < height; y++) {
    const rowOff = y * width;
    const outRow = y * bytesPerRow;
    for (let x = 0; x < width; x++) {
      if (pixels[rowOff + x]) {
        out[outRow + (x >> 3)] |= 1 << (x & 7);
      }
    }
  }
  return out;
}

// Encode an RGBA ImageData (or { data, width, height }) into a 1024-byte XBM
// buffer. Opaque pixels darker than threshold become ink (bit 1).
export function encodeImageDataToXbm(imageData, threshold = 128) {
  const width = imageData?.width ?? SCREEN_WIDTH;
  const height = imageData?.height ?? SCREEN_HEIGHT;
  const rgba = imageData?.data;
  if (!rgba || rgba.length < width * height * 4) {
    throw new Error(`Expected RGBA data for ${width}x${height} image`);
  }
  const pixels = new Uint8Array(width * height);
  for (let i = 0, p = 0; p < pixels.length; i += 4, p++) {
    const a = rgba[i + 3];
    if (a < 128) continue;
    const luma = 0.2126 * rgba[i] + 0.7152 * rgba[i + 1] + 0.0722 * rgba[i + 2];
    if (luma < threshold) pixels[p] = 1;
  }
  return encodePixelsToXbm(pixels, width, height);
}

// Format a raw XBM byte buffer as a standard C-header .xbm text file.
export function formatXbmFile(
  xbmBytes,
  name = "flipware_paint",
  width = SCREEN_WIDTH,
  height = SCREEN_HEIGHT,
) {
  const safeName =
    String(name || "flipware_paint").replace(/[^a-zA-Z0-9_]/g, "_") || "flipware_paint";
  const lines = [
    `#define ${safeName}_width ${width}`,
    `#define ${safeName}_height ${height}`,
    `static unsigned char ${safeName}_bits[] = {`,
  ];
  const perLine = 16;
  for (let i = 0; i < xbmBytes.length; i += perLine) {
    const slice = xbmBytes.subarray(i, Math.min(i + perLine, xbmBytes.length));
    const hex = Array.from(slice, (b) => "0x" + b.toString(16).padStart(2, "0")).join(", ");
    const suffix = i + perLine < xbmBytes.length ? "," : "";
    lines.push(`  ${hex}${suffix}`);
  }
  lines.push("};");
  return lines.join("\n") + "\n";
}

// Encode a raw 1024-byte XBM buffer into an uncompressed Flipper .bm binary
// (leading 0x00 uncompressed marker byte + 1024-byte XBM payload, matching
// scripts/asset_packer.py).
export function encodeXbmToBm(xbmBytes) {
  if (!(xbmBytes instanceof Uint8Array) || xbmBytes.length !== FRAME_BYTES) {
    throw new Error(
      `Expected ${FRAME_BYTES}-byte XBM buffer (got ${xbmBytes ? xbmBytes.length : 0})`,
    );
  }
  const out = new Uint8Array(1 + FRAME_BYTES);
  out[0] = 0x00;
  out.set(xbmBytes, 1);
  return out;
}

// Decode a row-major LSB-first XBM byte buffer into a monochrome pixel array
// (1 byte per pixel: 1 = ink/on, 0 = off), inverse of encodePixelsToXbm.
export function decodeXbmToPixels(xbmBytes, width = SCREEN_WIDTH, height = SCREEN_HEIGHT) {
  const bytes = xbmBytes instanceof Uint8Array ? xbmBytes : new Uint8Array(xbmBytes || 0);
  const bytesPerRow = Math.ceil(width / 8);
  const expectedBytes = bytesPerRow * height;
  if (bytes.length < expectedBytes) {
    throw new Error(`Expected at least ${expectedBytes} XBM bytes (got ${bytes.length})`);
  }
  const pixels = new Uint8Array(width * height);
  for (let y = 0; y < height; y++) {
    const inRow = y * bytesPerRow;
    const outRow = y * width;
    for (let x = 0; x < width; x++) {
      if ((bytes[inRow + (x >> 3)] & (1 << (x & 7))) !== 0) {
        pixels[outRow + x] = 1;
      }
    }
  }
  return pixels;
}

// Parse a standard C-header .xbm text file (matching formatXbmFile) into a
// validated XBM byte buffer and unpacked monochrome pixel array.
export function parseXbmFile(
  text,
  { expectedWidth = SCREEN_WIDTH, expectedHeight = SCREEN_HEIGHT } = {},
) {
  if (typeof text !== "string" || !text.trim()) {
    throw new Error("Invalid XBM file: file is empty.");
  }

  // Strip C block comments and C++ line comments before parsing defines and bytes.
  const stripped = text.replace(/\/\*[\s\S]*?\*\//g, " ").replace(/\/\/[^\r\n]*/g, " ");

  const widthMatch = stripped.match(/#\s*define\s+[a-zA-Z0-9_]+_width\s+(\d+)/);
  const heightMatch = stripped.match(/#\s*define\s+[a-zA-Z0-9_]+_height\s+(\d+)/);
  if (!widthMatch || !heightMatch) {
    throw new Error("Invalid XBM file: missing _width or _height #define.");
  }

  const width = Number.parseInt(widthMatch[1], 10);
  const height = Number.parseInt(heightMatch[1], 10);
  if (!Number.isInteger(width) || !Number.isInteger(height) || width <= 0 || height <= 0) {
    throw new Error("Invalid XBM file: width and height must be positive integers.");
  }
  if (
    (expectedWidth !== null && width !== expectedWidth) ||
    (expectedHeight !== null && height !== expectedHeight)
  ) {
    throw new Error(
      `Unsupported XBM dimensions (${width}×${height}); expected ${expectedWidth}×${expectedHeight}.`,
    );
  }

  const braceMatch = stripped.match(/\{([\s\S]*?)\}/);
  if (!braceMatch) {
    throw new Error("Invalid XBM file: missing bitmap byte array.");
  }

  const body = braceMatch[1].trim();
  const tokens = body
    ? body
        .split(",")
        .map((t) => t.trim())
        .filter(Boolean)
    : [];
  const expectedBytes = Math.ceil(width / 8) * height;
  if (tokens.length !== expectedBytes) {
    throw new Error(`Invalid XBM file: expected ${expectedBytes} bytes, got ${tokens.length}.`);
  }

  const xbmBytes = new Uint8Array(expectedBytes);
  for (let i = 0; i < tokens.length; i++) {
    const tok = tokens[i];
    let val;
    if (/^0[xX][0-9a-fA-F]+$/.test(tok)) {
      val = Number.parseInt(tok.slice(2), 16);
    } else if (/^\d+$/.test(tok)) {
      val = Number.parseInt(tok, 10);
    } else {
      throw new Error(`Invalid XBM byte value "${tok}" at index ${i}.`);
    }
    if (!Number.isInteger(val) || val < 0 || val > 255) {
      throw new Error(`XBM byte value out of range (${tok}) at index ${i}.`);
    }
    xbmBytes[i] = val;
  }

  return {
    width,
    height,
    xbmBytes,
    pixels: decodeXbmToPixels(xbmBytes, width, height),
  };
}

// Decode an uncompressed Flipper .bm binary frame (leading 0x00 uncompressed
// marker + 1024-byte XBM payload, matching encodeXbmToBm) into pixels.
export function decodeBmToPixels(bmInput, { width = SCREEN_WIDTH, height = SCREEN_HEIGHT } = {}) {
  const bytes =
    bmInput instanceof Uint8Array
      ? bmInput
      : bmInput instanceof ArrayBuffer
        ? new Uint8Array(bmInput)
        : ArrayBuffer.isView(bmInput)
          ? new Uint8Array(bmInput.buffer, bmInput.byteOffset, bmInput.byteLength)
          : null;

  if (!bytes || bytes.length === 0) {
    throw new Error("Invalid BM file: file is empty.");
  }

  if (bytes[0] === 0x01) {
    throw new Error(
      "Compressed .bm files (0x01 Heatshrink) are not supported; export or convert to uncompressed .bm or .xbm.",
    );
  }
  if (bytes[0] !== 0x00) {
    const hex = "0x" + bytes[0].toString(16).padStart(2, "0");
    throw new Error(`Unsupported BM header byte ${hex}; expected uncompressed 0x00.`);
  }

  const expectedPayload = Math.ceil(width / 8) * height;
  const expectedTotal = 1 + expectedPayload;
  if (bytes.length !== expectedTotal) {
    throw new Error(
      `Invalid BM file size (${bytes.length} bytes); expected ${expectedTotal} bytes for ${width}×${height}.`,
    );
  }

  const xbmBytes = Uint8Array.from(bytes.subarray(1));
  return {
    width,
    height,
    xbmBytes,
    pixels: decodeXbmToPixels(xbmBytes, width, height),
  };
}
