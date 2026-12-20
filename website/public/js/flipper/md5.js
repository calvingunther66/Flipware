// MD5 of a Uint8Array, as lowercase hex. The Flipper's storage_md5sum RPC
// gives the same for a file on its SD card, so the installer can check each
// file arrived intact. (MD5 is fine for catching transfer damage; the
// download itself is checked against the release's SHA256SUMS.)
//
// SPDX-License-Identifier: GPL-3.0-or-later

const S = [
  7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14,
  20, 5, 9, 14, 20, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 6, 10, 15, 21, 6,
  10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21,
];
const K = new Uint32Array(64);
for (let i = 0; i < 64; i++) K[i] = Math.floor(Math.abs(Math.sin(i + 1)) * 0x100000000) >>> 0;

const DEFAULT_CHUNK_SIZE = 256 * 1024;

function compressRange(state, dv, start, end, M) {
  let a0 = state[0],
    b0 = state[1],
    c0 = state[2],
    d0 = state[3];
  for (let off = start; off < end; off += 64) {
    for (let i = 0; i < 16; i++) M[i] = dv.getUint32(off + i * 4, true);
    let A = a0,
      B = b0,
      C = c0,
      D = d0;
    for (let i = 0; i < 64; i++) {
      let F, g;
      if (i < 16) {
        F = (B & C) | (~B & D);
        g = i;
      } else if (i < 32) {
        F = (D & B) | (~D & C);
        g = (5 * i + 1) % 16;
      } else if (i < 48) {
        F = B ^ C ^ D;
        g = (3 * i + 5) % 16;
      } else {
        F = C ^ (B | ~D);
        g = (7 * i) % 16;
      }
      F = (F + A + K[i] + M[g]) >>> 0;
      A = D;
      D = C;
      C = B;
      B = (B + ((F << S[i]) | (F >>> (32 - S[i])))) >>> 0;
    }
    a0 = (a0 + A) >>> 0;
    b0 = (b0 + B) >>> 0;
    c0 = (c0 + C) >>> 0;
    d0 = (d0 + D) >>> 0;
  }
  state[0] = a0;
  state[1] = b0;
  state[2] = c0;
  state[3] = d0;
}

function finalize(state, data, fullLen, M) {
  const len = data.byteLength;
  const rem = len - fullLen;
  const tail = new Uint8Array(128);
  if (rem) tail.set(data.subarray(fullLen), 0);
  tail[rem] = 0x80;
  const tailLen = rem < 56 ? 64 : 128;
  const tailDv = new DataView(tail.buffer);
  const bits = len * 8;
  tailDv.setUint32(tailLen - 8, bits >>> 0, true);
  tailDv.setUint32(tailLen - 4, Math.floor(bits / 0x100000000), true);
  compressRange(state, tailDv, 0, tailLen, M);

  for (let i = 0; i < 4; i++) tailDv.setUint32(i * 4, state[i], true);
  let hex = "";
  for (let i = 0; i < 16; i++) hex += tail[i].toString(16).padStart(2, "0");
  return hex;
}

function abortError(signal) {
  if (signal && signal.reason !== undefined) return signal.reason;
  const err = new Error("MD5 calculation aborted");
  err.name = "AbortError";
  return err;
}

function yieldToEventLoop(signal) {
  if (signal?.aborted) return Promise.reject(abortError(signal));
  if (typeof globalThis.scheduler?.yield === "function") {
    return globalThis.scheduler.yield().then(() => {
      if (signal?.aborted) throw abortError(signal);
    });
  }
  return new Promise((resolve, reject) => {
    const onAbort = () => {
      clearTimeout(timer);
      reject(abortError(signal));
    };
    const timer = setTimeout(() => {
      signal?.removeEventListener("abort", onAbort);
      if (signal?.aborted) reject(abortError(signal));
      else resolve();
    }, 0);
    signal?.addEventListener("abort", onAbort, { once: true });
  });
}

export function md5(data) {
  const len = data.byteLength;
  const fullLen = len - (len % 64);
  const dv = new DataView(data.buffer, data.byteOffset, len);
  const state = [0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476];
  const M = new Uint32Array(16);
  compressRange(state, dv, 0, fullLen, M);
  return finalize(state, data, fullLen, M);
}

export async function md5Async(data, { chunkSize = DEFAULT_CHUNK_SIZE, signal } = {}) {
  if (signal?.aborted) throw abortError(signal);
  const len = data.byteLength;
  const fullLen = len - (len % 64);
  const step = Math.max(64, Math.floor(chunkSize / 64) * 64);
  const dv = new DataView(data.buffer, data.byteOffset, len);
  const state = [0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476];
  const M = new Uint32Array(16);
  for (let off = 0; off < fullLen; off += step) {
    if (signal?.aborted) throw abortError(signal);
    const end = Math.min(off + step, fullLen);
    compressRange(state, dv, off, end, M);
    if (end < fullLen) await yieldToEventLoop(signal);
  }
  if (signal?.aborted) throw abortError(signal);
  return finalize(state, data, fullLen, M);
}
