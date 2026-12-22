// Flipware /paint/ pixel editor engine: pure 128x64 monochrome drawing
// operations, undo/redo history, error-diffusion (Floyd-Steinberg / Atkinson /
// JJN / Stucki), ordered Bayer (2x2 / 4x4 / 8x8), and Threshold dithering,
// plus trailing-edge frame throttling for Virtual Display streaming.
//
// SPDX-License-Identifier: GPL-3.0-or-later

import { SCREEN_WIDTH, SCREEN_HEIGHT } from "./screen.js";

export const PAINT_WIDTH = SCREEN_WIDTH;
export const PAINT_HEIGHT = SCREEN_HEIGHT;
export const DITHER_MODES = [
  "floyd-steinberg",
  "atkinson",
  "jjn",
  "stucki",
  "bayer-2x2",
  "bayer-4x4",
  "bayer-8x8",
  "threshold",
];

const DEFAULT_INK = [0x11, 0x11, 0x11, 0xff];

export function createPixelBuffer(width = PAINT_WIDTH, height = PAINT_HEIGHT) {
  return new Uint8Array(width * height);
}

export function clonePixelBuffer(buf) {
  return Uint8Array.from(buf);
}

export function clearPixelBuffer(buf) {
  buf.fill(0);
  return buf;
}

export function buffersEqual(a, b) {
  if (!a || !b || a.length !== b.length) return false;
  for (let i = 0; i < a.length; i++) {
    if (a[i] !== b[i]) return false;
  }
  return true;
}

export function getPixel(buf, x, y, width = PAINT_WIDTH, height = PAINT_HEIGHT) {
  if (x < 0 || y < 0 || x >= width || y >= height) return 0;
  return buf[y * width + x] ? 1 : 0;
}

export function setPixel(
  buf,
  x,
  y,
  value,
  { checkerboard = false, width = PAINT_WIDTH, height = PAINT_HEIGHT } = {},
) {
  if (x < 0 || y < 0 || x >= width || y >= height) return false;
  if (checkerboard && value && ((x + y) & 1) !== 0) return false;
  const v = value ? 1 : 0;
  const idx = y * width + x;
  if (buf[idx] === v) return false;
  buf[idx] = v;
  return true;
}

// Bresenham integer line algorithm.
export function drawLine(buf, x0, y0, x1, y1, value, opts = {}) {
  let cx = Math.round(x0);
  let cy = Math.round(y0);
  const tx = Math.round(x1);
  const ty = Math.round(y1);
  const dx = Math.abs(tx - cx);
  const dy = Math.abs(ty - cy);
  const sx = cx < tx ? 1 : -1;
  const sy = cy < ty ? 1 : -1;
  let err = dx - dy;

  for (;;) {
    setPixel(buf, cx, cy, value, opts);
    if (cx === tx && cy === ty) break;
    const e2 = 2 * err;
    if (e2 > -dy) {
      err -= dy;
      cx += sx;
    }
    if (e2 < dx) {
      err += dx;
      cy += sy;
    }
  }
  return buf;
}

export function drawRect(
  buf,
  x0,
  y0,
  x1,
  y1,
  value,
  { filled = false, checkerboard = false, width = PAINT_WIDTH, height = PAINT_HEIGHT } = {},
) {
  const minX = Math.max(0, Math.min(Math.round(x0), Math.round(x1)));
  const maxX = Math.min(width - 1, Math.max(Math.round(x0), Math.round(x1)));
  const minY = Math.max(0, Math.min(Math.round(y0), Math.round(y1)));
  const maxY = Math.min(height - 1, Math.max(Math.round(y0), Math.round(y1)));
  const opts = { checkerboard, width, height };

  if (filled) {
    for (let y = minY; y <= maxY; y++) {
      for (let x = minX; x <= maxX; x++) {
        setPixel(buf, x, y, value, opts);
      }
    }
    return buf;
  }

  for (let x = minX; x <= maxX; x++) {
    setPixel(buf, x, minY, value, opts);
    setPixel(buf, x, maxY, value, opts);
  }
  for (let y = minY + 1; y < maxY; y++) {
    setPixel(buf, minX, y, value, opts);
    setPixel(buf, maxX, y, value, opts);
  }
  return buf;
}

// Iterative 4-connected flood fill. Uses an explicit visited mask so
// checkerboard fills terminate cleanly without revisiting pixels.
export function floodFill(
  buf,
  startX,
  startY,
  value,
  { checkerboard = false, width = PAINT_WIDTH, height = PAINT_HEIGHT } = {},
) {
  const sx = Math.round(startX);
  const sy = Math.round(startY);
  if (sx < 0 || sy < 0 || sx >= width || sy >= height) return false;

  const target = buf[sy * width + sx] ? 1 : 0;
  const fillVal = value ? 1 : 0;
  if (!checkerboard && target === fillVal) return false;

  const visited = new Uint8Array(width * height);
  const stack = [sx, sy];
  let changed = false;

  while (stack.length > 0) {
    const y = stack.pop();
    const x = stack.pop();
    if (x < 0 || y < 0 || x >= width || y >= height) continue;
    const idx = y * width + x;
    if (visited[idx]) continue;
    if ((buf[idx] ? 1 : 0) !== target) continue;
    visited[idx] = 1;

    if (!checkerboard || !fillVal || ((x + y) & 1) === 0) {
      if (buf[idx] !== fillVal) {
        buf[idx] = fillVal;
        changed = true;
      }
    }

    stack.push(x + 1, y, x - 1, y, x, y + 1, x, y - 1);
  }
  return changed;
}

export function createHistory(initialBuffer, { limit = 50 } = {}) {
  let stack = [clonePixelBuffer(initialBuffer)];
  let index = 0;

  return {
    push(buf) {
      if (buffersEqual(stack[index], buf)) return false;
      if (index < stack.length - 1) {
        stack = stack.slice(0, index + 1);
      }
      stack.push(clonePixelBuffer(buf));
      if (stack.length > limit) {
        stack.shift();
      } else {
        index++;
      }
      return true;
    },
    undo() {
      if (index <= 0) return null;
      index--;
      return clonePixelBuffer(stack[index]);
    },
    redo() {
      if (index >= stack.length - 1) return null;
      index++;
      return clonePixelBuffer(stack[index]);
    },
    canUndo() {
      return index > 0;
    },
    canRedo() {
      return index < stack.length - 1;
    },
    current() {
      return clonePixelBuffer(stack[index]);
    },
    size() {
      return stack.length;
    },
  };
}

const canvasImageDataCache = new WeakMap();

// Render a 128x64 monochrome pixel buffer onto a 2D canvas.
// Inactive pixels are left transparent (unless bg RGBA is specified) so the
// LCD bezel background shows through.
export function renderPixelsToCanvas(
  canvas,
  pixels,
  { width = PAINT_WIDTH, height = PAINT_HEIGHT, ink = DEFAULT_INK, bg = null } = {},
) {
  if (!canvas || !pixels || pixels.length < width * height) return false;
  if (canvas.width !== width) canvas.width = width;
  if (canvas.height !== height) canvas.height = height;

  let ctx = null;
  try {
    ctx = canvas.getContext && canvas.getContext("2d");
  } catch {
    ctx = null;
  }
  if (!ctx || typeof ctx.createImageData !== "function") return false;

  let img = canvasImageDataCache.get(ctx);
  if (!img || img.width !== width || img.height !== height) {
    img = ctx.createImageData(width, height);
    canvasImageDataCache.set(ctx, img);
  }
  const d = img.data;
  const len = width * height;
  for (let i = 0, p = 0; p < len; i += 4, p++) {
    if (pixels[p]) {
      d[i] = ink[0];
      d[i + 1] = ink[1];
      d[i + 2] = ink[2];
      d[i + 3] = ink[3];
    } else if (bg) {
      d[i] = bg[0];
      d[i + 1] = bg[1];
      d[i + 2] = bg[2];
      d[i + 3] = bg[3];
    } else {
      d[i] = 0;
      d[i + 1] = 0;
      d[i + 2] = 0;
      d[i + 3] = 0;
    }
  }
  ctx.putImageData(img, 0, 0);
  return true;
}

// ---- Dithering ----------------------------------------------------------

// Convert RGBA pixel data to 0..255 grayscale luminance, compositing
// translucent pixels against a white (255) background.
export function rgbaToGrayscale(rgba, width = PAINT_WIDTH, height = PAINT_HEIGHT) {
  const len = width * height;
  if (!rgba || rgba.length < len * 4) {
    throw new Error(`Expected RGBA data of length ${len * 4}`);
  }
  const gray = new Float32Array(len);
  for (let i = 0, p = 0; p < len; i += 4, p++) {
    const a = rgba[i + 3] / 255;
    const r = rgba[i] * a + 255 * (1 - a);
    const g = rgba[i + 1] * a + 255 * (1 - a);
    const b = rgba[i + 2] * a + 255 * (1 - a);
    gray[p] = 0.2126 * r + 0.7152 * g + 0.0722 * b;
  }
  return gray;
}

// Returns 1 for dark ink pixel, 0 for bright background pixel.
export function ditherThreshold(
  gray,
  width = PAINT_WIDTH,
  height = PAINT_HEIGHT,
  threshold = 128,
  { invert = false, out = null } = {},
) {
  const len = width * height;
  const dst = out instanceof Uint8Array && out.length === len ? out : new Uint8Array(len);
  for (let i = 0; i < len; i++) {
    const dark = gray[i] < threshold ? 1 : 0;
    dst[i] = invert ? 1 - dark : dark;
  }
  return dst;
}

// Precomputed error-diffusion kernels as [dx, dy, weight / divisor] taps.
const ERROR_DIFFUSION_KERNELS = {
  "floyd-steinberg": [
    [1, 0, 7 / 16],
    [-1, 1, 3 / 16],
    [0, 1, 5 / 16],
    [1, 1, 1 / 16],
  ],
  // Atkinson diffuses 6/8 of the error (1/8 to each of 6 neighbors).
  atkinson: [
    [1, 0, 1 / 8],
    [2, 0, 1 / 8],
    [-1, 1, 1 / 8],
    [0, 1, 1 / 8],
    [1, 1, 1 / 8],
    [0, 2, 1 / 8],
  ],
  // Jarvis, Judice, and Ninke (divisor 48).
  jjn: [
    [1, 0, 7 / 48],
    [2, 0, 5 / 48],
    [-2, 1, 3 / 48],
    [-1, 1, 5 / 48],
    [0, 1, 7 / 48],
    [1, 1, 5 / 48],
    [2, 1, 3 / 48],
    [-2, 2, 1 / 48],
    [-1, 2, 3 / 48],
    [0, 2, 5 / 48],
    [1, 2, 3 / 48],
    [2, 2, 1 / 48],
  ],
  // Stucki (divisor 42).
  stucki: [
    [1, 0, 8 / 42],
    [2, 0, 4 / 42],
    [-2, 1, 2 / 42],
    [-1, 1, 4 / 42],
    [0, 1, 8 / 42],
    [1, 1, 4 / 42],
    [2, 1, 2 / 42],
    [-2, 2, 1 / 42],
    [-1, 2, 2 / 42],
    [0, 2, 4 / 42],
    [1, 2, 2 / 42],
    [2, 2, 1 / 42],
  ],
};

function ditherErrorDiffusion(
  gray,
  width,
  height,
  threshold,
  kernel,
  { invert = false, work = null, out = null } = {},
) {
  const len = width * height;
  let buf;
  if (work instanceof Float32Array && work.length >= gray.length) {
    work.set(gray);
    buf = work;
  } else {
    buf = Float32Array.from(gray);
  }
  const dst = out instanceof Uint8Array && out.length === len ? out : new Uint8Array(len);
  const tapCount = kernel.length;

  for (let y = 0; y < height; y++) {
    const row = y * width;
    for (let x = 0; x < width; x++) {
      const idx = row + x;
      const oldVal = buf[idx];
      const newVal = oldVal < threshold ? 0 : 255;
      const dark = newVal === 0 ? 1 : 0;
      dst[idx] = invert ? 1 - dark : dark;
      const err = oldVal - newVal;

      for (let t = 0; t < tapCount; t++) {
        const tap = kernel[t];
        const nx = x + tap[0];
        const ny = y + tap[1];
        if (nx >= 0 && nx < width && ny < height) {
          buf[ny * width + nx] += err * tap[2];
        }
      }
    }
  }
  return dst;
}

export function ditherFloydSteinberg(
  gray,
  width = PAINT_WIDTH,
  height = PAINT_HEIGHT,
  threshold = 128,
  opts = {},
) {
  return ditherErrorDiffusion(
    gray,
    width,
    height,
    threshold,
    ERROR_DIFFUSION_KERNELS["floyd-steinberg"],
    opts,
  );
}

export function ditherAtkinson(
  gray,
  width = PAINT_WIDTH,
  height = PAINT_HEIGHT,
  threshold = 128,
  opts = {},
) {
  return ditherErrorDiffusion(
    gray,
    width,
    height,
    threshold,
    ERROR_DIFFUSION_KERNELS.atkinson,
    opts,
  );
}

export function ditherJJN(
  gray,
  width = PAINT_WIDTH,
  height = PAINT_HEIGHT,
  threshold = 128,
  opts = {},
) {
  return ditherErrorDiffusion(gray, width, height, threshold, ERROR_DIFFUSION_KERNELS.jjn, opts);
}

export function ditherStucki(
  gray,
  width = PAINT_WIDTH,
  height = PAINT_HEIGHT,
  threshold = 128,
  opts = {},
) {
  return ditherErrorDiffusion(gray, width, height, threshold, ERROR_DIFFUSION_KERNELS.stucki, opts);
}

// Build normalized Bayer threshold matrix in (0, 1) using recursive quadrant construction.
function buildNormalizedBayerMatrix(size) {
  let m = [[0]];
  for (let n = 1; n < size; n *= 2) {
    const next = Array.from({ length: n * 2 }, () => new Array(n * 2));
    for (let y = 0; y < n; y++) {
      for (let x = 0; x < n; x++) {
        const v = 4 * m[y][x];
        next[y][x] = v;
        next[y][x + n] = v + 2;
        next[y + n][x] = v + 3;
        next[y + n][x + n] = v + 1;
      }
    }
    m = next;
  }
  const denom = size * size;
  const flat = new Float32Array(denom);
  for (let y = 0; y < size; y++) {
    for (let x = 0; x < size; x++) {
      flat[y * size + x] = (m[y][x] + 0.5) / denom - 0.5;
    }
  }
  return flat;
}

const BAYER_MATRICES = {
  2: buildNormalizedBayerMatrix(2),
  4: buildNormalizedBayerMatrix(4),
  8: buildNormalizedBayerMatrix(8),
};

// Ordered Bayer dithering (2x2, 4x4, or 8x8). Clamps and scales the threshold
// envelope so threshold=0 produces all-white and threshold=255 produces
// all-black (for gray < 255), matching ditherThreshold while remaining
// monotonically increasing across 0..255.
export function ditherBayer(
  gray,
  width = PAINT_WIDTH,
  height = PAINT_HEIGHT,
  threshold = 128,
  { size = 4, invert = false, out = null } = {},
) {
  const matrix = BAYER_MATRICES[size];
  if (!matrix) {
    throw new Error("Unsupported Bayer matrix size: " + size);
  }
  const mask = size - 1;
  const t = Math.max(0, Math.min(255, threshold));
  const spread = Math.min(t, 255 - t) * 2;
  const len = width * height;
  const dst = out instanceof Uint8Array && out.length === len ? out : new Uint8Array(len);

  for (let y = 0; y < height; y++) {
    const row = y * width;
    const mRow = (y & mask) * size;
    for (let x = 0; x < width; x++) {
      const idx = row + x;
      const pixelThreshold = t + matrix[mRow + (x & mask)] * spread;
      const dark = gray[idx] < pixelThreshold ? 1 : 0;
      dst[idx] = invert ? 1 - dark : dark;
    }
  }
  return dst;
}

export function applyDither(
  mode,
  gray,
  width = PAINT_WIDTH,
  height = PAINT_HEIGHT,
  threshold = 128,
  opts = {},
) {
  switch (mode) {
    case "floyd-steinberg":
      return ditherFloydSteinberg(gray, width, height, threshold, opts);
    case "atkinson":
      return ditherAtkinson(gray, width, height, threshold, opts);
    case "jjn":
      return ditherJJN(gray, width, height, threshold, opts);
    case "stucki":
      return ditherStucki(gray, width, height, threshold, opts);
    case "bayer-2x2":
      return ditherBayer(gray, width, height, threshold, { ...opts, size: 2 });
    case "bayer-4x4":
      return ditherBayer(gray, width, height, threshold, { ...opts, size: 4 });
    case "bayer-8x8":
      return ditherBayer(gray, width, height, threshold, { ...opts, size: 8 });
    case "threshold":
      return ditherThreshold(gray, width, height, threshold, opts);
    default:
      throw new Error("Unknown dither mode: " + mode);
  }
}

// ---- Virtual Display Frame Throttler ------------------------------------

// Trailing-edge throttler that rate-limits Virtual Display frame writes during
// pointer drags while guaranteeing the most recent frame is always sent.
export function createFrameThrottler(
  sendFn,
  intervalMs = 40,
  { now = Date.now, setTimer = setTimeout, clearTimer = clearTimeout } = {},
) {
  let lastSentAt = 0;
  let timer = null;
  let pending = null;
  let inFlight = false;

  async function dispatch(payload) {
    inFlight = true;
    lastSentAt = now();
    try {
      await sendFn(payload);
    } finally {
      inFlight = false;
      if (pending !== null && timer === null) {
        const elapsed = now() - lastSentAt;
        const wait = Math.max(0, intervalMs - elapsed);
        if (wait === 0) {
          const next = pending;
          pending = null;
          dispatch(next);
        } else {
          timer = setTimer(() => {
            timer = null;
            if (pending !== null && !inFlight) {
              const next = pending;
              pending = null;
              dispatch(next);
            }
          }, wait);
        }
      }
    }
  }

  return {
    schedule(payload) {
      if (inFlight) {
        pending = payload;
        return;
      }
      const elapsed = lastSentAt === 0 ? intervalMs : now() - lastSentAt;
      if (elapsed >= intervalMs && timer === null) {
        pending = null;
        return dispatch(payload);
      }
      pending = payload;
      if (timer === null) {
        const wait = Math.max(1, intervalMs - elapsed);
        timer = setTimer(() => {
          timer = null;
          if (pending !== null && !inFlight) {
            const next = pending;
            pending = null;
            dispatch(next);
          }
        }, wait);
      }
    },
    async flushNow(payload) {
      if (timer !== null) {
        clearTimer(timer);
        timer = null;
      }
      pending = null;
      if (payload !== undefined) {
        await dispatch(payload);
      }
    },
    cancel() {
      if (timer !== null) {
        clearTimer(timer);
        timer = null;
      }
      pending = null;
    },
  };
}
