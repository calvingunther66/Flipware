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

export function isVerticalOrientation(orientation) {
  return orientation === SCREEN_ORIENTATION.VERTICAL || orientation === SCREEN_ORIENTATION.VERTICAL_FLIP;
}

// Decode a 1024-byte Flipper framebuffer into an RGBA Uint8ClampedArray with
// the oriented width and height.
export function decodeFrameToRgba(data, orientation = SCREEN_ORIENTATION.HORIZONTAL, out = null) {
  const vertical = isVerticalOrientation(orientation);
  const width = vertical ? SCREEN_HEIGHT : SCREEN_WIDTH;
  const height = vertical ? SCREEN_WIDTH : SCREEN_HEIGHT;
  const rgba = out && out.length === width * height * 4 ? out : new Uint8ClampedArray(width * height * 4);
  rgba.fill(0);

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
      rgba[off] = INK[0];
      rgba[off + 1] = INK[1];
      rgba[off + 2] = INK[2];
      rgba[off + 3] = INK[3];
    }
  }

  return { width, height, rgba };
}

const imageDataCache = new WeakMap();

export function renderScreenFrame(canvas, data, orientation = SCREEN_ORIENTATION.HORIZONTAL) {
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
  decodeFrameToRgba(data, orientation, cached.imageData.data);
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

// Render an upscaled, crisp (nearest-neighbor) PNG data URL from a canvas.
// Fills the background first because renderScreenFrame leaves inactive pixels
// transparent so the bezel's LCD background shows through on the page.
export function exportScaledPngDataUrl(canvas, scale = 4, { bg = "#c5d1be" } = {}) {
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
    if (typeof out.toDataURL === "function") return out.toDataURL("image/png");
  }
  if (typeof canvas.toDataURL === "function") return canvas.toDataURL("image/png");
  return null;
}
