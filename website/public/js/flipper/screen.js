// Flipware web installer: 128x64 monochrome Flipper Zero LCD renderer.
// Decodes Flipper's vertical-page XBM framebuffer (1024 bytes) with full
// orientation support and crisp scaled PNG export.
//
// SPDX-License-Identifier: GPL-3.0-or-later

import { SCREEN_ORIENTATION } from "./protobuf.js";

export const LCD_WIDTH = 128;
export const LCD_HEIGHT = 64;

const DEFAULT_BG = [0xc5, 0xd1, 0xbe, 0xff]; // #c5d1be
const DEFAULT_FG = [0x1b, 0x22, 0x18, 0xff]; // #1b2218

export function frameDimensions(orientation = SCREEN_ORIENTATION.HORIZONTAL) {
  const vertical =
    orientation === SCREEN_ORIENTATION.VERTICAL ||
    orientation === SCREEN_ORIENTATION.VERTICAL_FLIP;
  return vertical
    ? { width: LCD_HEIGHT, height: LCD_WIDTH, vertical: true }
    : { width: LCD_WIDTH, height: LCD_HEIGHT, vertical: false };
}

// Decode a Flipper ScreenFrame into RGBA pixel bytes matching its orientation.
export function decodeFrameToRgba(frame, { bg = DEFAULT_BG, fg = DEFAULT_FG } = {}) {
  const data = frame && frame.data ? frame.data : new Uint8Array(0);
  const orientation = frame ? frame.orientation || 0 : 0;
  const { width, height, vertical } = frameDimensions(orientation);
  const rgba = new Uint8ClampedArray(width * height * 4);

  // Fill background first in case a short/empty frame arrives.
  for (let i = 0; i < rgba.length; i += 4) {
    rgba[i] = bg[0];
    rgba[i + 1] = bg[1];
    rgba[i + 2] = bg[2];
    rgba[i + 3] = bg[3];
  }

  const limit = Math.min(data.length, (LCD_WIDTH * LCD_HEIGHT) / 8);
  for (let i = 0; i < limit; i++) {
    const byte = data[i];
    if (!byte) continue;
    const x = i % LCD_WIDTH;
    const baseY = Math.floor(i / LCD_WIDTH) * 8;
    for (let bit = 0; bit < 8; bit++) {
      if ((byte & (1 << bit)) === 0) continue;
      const y = baseY + bit;
      let dx = x;
      let dy = y;
      if (orientation === SCREEN_ORIENTATION.HORIZONTAL_FLIP) {
        dx = LCD_WIDTH - 1 - x;
        dy = LCD_HEIGHT - 1 - y;
      } else if (orientation === SCREEN_ORIENTATION.VERTICAL) {
        dx = LCD_HEIGHT - 1 - y;
        dy = x;
      } else if (orientation === SCREEN_ORIENTATION.VERTICAL_FLIP) {
        dx = y;
        dy = LCD_WIDTH - 1 - x;
      }
      const off = (dy * width + dx) * 4;
      rgba[off] = fg[0];
      rgba[off + 1] = fg[1];
      rgba[off + 2] = fg[2];
      rgba[off + 3] = fg[3];
    }
  }

  return { width, height, vertical, rgba };
}

// Render a Flipper ScreenFrame onto a <canvas> element.
export function renderScreenFrame(canvas, frame) {
  const { width, height, vertical, rgba } = decodeFrameToRgba(frame);
  if (canvas.width !== width) canvas.width = width;
  if (canvas.height !== height) canvas.height = height;
  if (canvas.dataset) canvas.dataset.orientation = vertical ? "vertical" : "horizontal";

  let ctx = null;
  try {
    ctx = canvas.getContext && canvas.getContext("2d");
  } catch (e) {
    ctx = null;
  }
  if (!ctx) return { width, height, vertical };

  if (typeof ctx.createImageData === "function" && typeof ctx.putImageData === "function") {
    const img = ctx.createImageData(width, height);
    img.data.set(rgba);
    ctx.putImageData(img, 0, 0);
  }
  return { width, height, vertical };
}

// Render an upscaled, crisp (nearest-neighbor) PNG data URL from a canvas.
export function exportScaledPngDataUrl(canvas, scale = 4) {
  const w = (canvas.width || LCD_WIDTH) * scale;
  const h = (canvas.height || LCD_HEIGHT) * scale;
  const out = document.createElement("canvas");
  out.width = w;
  out.height = h;
  let ctx = null;
  try {
    ctx = out.getContext && out.getContext("2d");
  } catch (e) {
    ctx = null;
  }
  if (ctx) {
    ctx.imageSmoothingEnabled = false;
    ctx.drawImage(canvas, 0, 0, w, h);
    if (typeof out.toDataURL === "function") return out.toDataURL("image/png");
  }
  if (typeof canvas.toDataURL === "function") return canvas.toDataURL("image/png");
  return null;
}

export function clearScreen(canvas) {
  if (!canvas) return;
  canvas.width = LCD_WIDTH;
  canvas.height = LCD_HEIGHT;
  if (canvas.dataset) canvas.dataset.orientation = "horizontal";
  let ctx = null;
  try {
    ctx = canvas.getContext && canvas.getContext("2d");
  } catch (e) {
    ctx = null;
  }
  if (ctx && typeof ctx.clearRect === "function") ctx.clearRect(0, 0, canvas.width, canvas.height);
}
