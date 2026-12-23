// Client-side MIFARE Classic mfkey32v2 solver, .mfkey32.log parser, and
// Flipper Zero user dictionary merger. Runs completely locally in the browser.
//
// Crypto1 LFSR & filter specification matches lib/nfc/helpers/crypto1.c.
// SPDX-License-Identifier: GPL-3.0-or-later

const LF_POLY_ODD = 0x29ce5c;
const LF_POLY_EVEN = 0x870804;
const MASK_24 = 0xffffff;

// ---- Bit & parity helpers ------------------------------------------------

// 16-bit even parity lookup table (0 = even number of 1 bits, 1 = odd) and
// 20-bit Crypto1 filter lookup table, lazily initialized on first Crypto1 use.
let PARITY16 = null;
let FILTER20 = null;

function parity32(x) {
  return PARITY16[x & 0xffff] ^ PARITY16[(x >>> 16) & 0xffff];
}

export function crypto1Filter(x) {
  let f = (0xf22c0 >>> (x & 0xf)) & 16;
  f |= (0x6c9c0 >>> ((x >>> 4) & 0xf)) & 8;
  f |= (0x3c8b0 >>> ((x >>> 8) & 0xf)) & 4;
  f |= (0x1e458 >>> ((x >>> 12) & 0xf)) & 2;
  f |= (0x0d938 >>> ((x >>> 16) & 0xf)) & 1;
  return (0xec57e80a >>> f) & 1;
}

function ensureCrypto1Tables() {
  if (PARITY16 && FILTER20) return;

  const parity16 = new Uint8Array(65536);
  for (let i = 1; i < 65536; i++) {
    parity16[i] = parity16[i >>> 1] ^ (i & 1);
  }

  const filter20 = new Uint8Array(1 << 20);
  for (let i = 0; i < 1 << 20; i++) {
    filter20[i] = crypto1Filter(i);
  }

  PARITY16 = parity16;
  FILTER20 = filter20;
}

function swapEndian32(x) {
  x = x >>> 0;
  x = (((x >>> 8) & 0x00ff00ff) | ((x & 0x00ff00ff) << 8)) >>> 0;
  return ((x >>> 16) | (x << 16)) >>> 0;
}

function beBit(x, n) {
  return (x >>> (n ^ 24)) & 1;
}

export function prngSuccessor(x, n) {
  let v = swapEndian32(x);
  for (let i = 0; i < n; i++) {
    const fb = ((v >>> 16) ^ (v >>> 18) ^ (v >>> 19) ^ (v >>> 21)) & 1;
    v = ((v >>> 1) | (fb << 31)) >>> 0;
  }
  return swapEndian32(v);
}

// ---- Crypto1 LFSR state --------------------------------------------------

export function crypto1Init(keyBigInt) {
  const key = BigInt(keyBigInt) & 0xffffffffffffn;
  let odd = 0;
  let even = 0;
  for (let i = 47; i > 0; i -= 2) {
    odd = ((odd << 1) | Number((key >> BigInt((i - 1) ^ 7)) & 1n)) & MASK_24;
    even = ((even << 1) | Number((key >> BigInt(i ^ 7)) & 1n)) & MASK_24;
  }
  return { odd, even };
}

export function crypto1GetLfsr(state) {
  const odd = state.odd & MASK_24;
  const even = state.even & MASK_24;
  let key = 0n;
  for (let k = 0; k < 24; k++) {
    if ((odd >>> k) & 1) key |= 1n << BigInt((2 * k) ^ 7);
    if ((even >>> k) & 1) key |= 1n << BigInt((2 * k + 1) ^ 7);
  }
  return key;
}

export function formatKeyHex(keyBigInt) {
  return (BigInt(keyBigInt) & 0xffffffffffffn).toString(16).toUpperCase().padStart(12, "0");
}

export function crypto1Bit(state, inputBit, isEncrypted) {
  ensureCrypto1Tables();
  const out = FILTER20[state.odd & 0xfffff];
  let feed = isEncrypted ? out : 0;
  feed ^= inputBit ? 1 : 0;
  feed ^= LF_POLY_ODD & state.odd;
  feed ^= LF_POLY_EVEN & state.even;
  const nextEven = ((state.even << 1) | parity32(feed)) & MASK_24;
  state.even = state.odd;
  state.odd = nextEven;
  return out;
}

export function crypto1Word(state, inputWord, isEncrypted) {
  let out = 0;
  for (let i = 0; i < 32; i++) {
    out |= crypto1Bit(state, beBit(inputWord, i), isEncrypted) << (i ^ 24);
  }
  return out >>> 0;
}

export function crypto1LfsrRollbackBit(state, inputBit, fb) {
  ensureCrypto1Tables();
  const prevOdd = state.odd & MASK_24;
  state.odd = state.even & MASK_24;
  state.even = prevOdd;

  let out = state.even & 1;
  state.even >>>= 1;
  out ^= LF_POLY_EVEN & state.even;
  out ^= LF_POLY_ODD & state.odd;
  out ^= inputBit ? 1 : 0;
  const ret = FILTER20[state.odd & 0xfffff];
  if (fb) out ^= ret;

  state.even |= parity32(out) << 23;
  return ret;
}

export function crypto1LfsrRollbackWord(state, inputWord, fb) {
  let out = 0;
  for (let i = 31; i >= 0; i--) {
    out |= crypto1LfsrRollbackBit(state, beBit(inputWord, i), fb) << (i ^ 24);
  }
  return out >>> 0;
}

// ---- Meet-in-the-middle mfkey32v2 solver ---------------------------------

// Extend a table of (hi, lo) 35-bit LFSR shift histories by 15 steps matching
// the 16 keystream bits (offset 0 for odd steps, offset 1 for even steps).
function buildSequenceTable(ks2, offset, checkDeadline) {
  const k0 = beBit(ks2, offset);
  // 2^20 values filtered by 1 bit -> exactly 2^19 = 524288 entries.
  const MAX_CAP = 1 << 20;
  let lo = new Uint32Array(MAX_CAP);
  let hi = new Uint8Array(MAX_CAP);
  let nextLo = new Uint32Array(MAX_CAP);
  let nextHi = new Uint8Array(MAX_CAP);

  let len = 0;
  for (let i = 0; i < 1 << 20; i++) {
    if (FILTER20[i] === k0) {
      lo[len] = i;
      hi[len] = 0;
      len++;
    }
  }

  for (let step = 1; step < 16; step++) {
    if (checkDeadline && checkDeadline()) return null;
    const bit = beBit(ks2, 2 * step + offset);
    let nlen = 0;
    for (let i = 0; i < len; i++) {
      const l = lo[i];
      const h = hi[i];
      const baseLo = (l << 1) >>> 0;
      const baseHi = ((h << 1) | (l >>> 31)) & 0x7;
      const f0 = FILTER20[baseLo & 0xfffff];
      if (f0 === bit) {
        nextLo[nlen] = baseLo;
        nextHi[nlen] = baseHi;
        nlen++;
      }
      const f1 = FILTER20[(baseLo | 1) & 0xfffff];
      if (f1 === bit) {
        nextLo[nlen] = (baseLo | 1) >>> 0;
        nextHi[nlen] = baseHi;
        nlen++;
      }
    }
    const tmpLo = lo;
    lo = nextLo;
    nextLo = tmpLo;
    const tmpHi = hi;
    hi = nextHi;
    nextHi = tmpHi;
    len = nlen;
  }

  return { lo, hi, len };
}

// Extract the 24-bit register window at right-shift `shift` (0..11) from 35-bit (hi, lo).
function extract24(hi, lo, shift) {
  if (shift === 0) return lo & MASK_24;
  return (((lo >>> shift) | (hi << (32 - shift))) >>> 0) & MASK_24;
}

// Compute 22-bit meet-in-the-middle join signatures for table A (even steps) or B (odd steps).
// For A: high 11 bits = lhs_A (must match rhs_B), low 11 bits = rhs_A (must match lhs_B).
// For B: high 11 bits = rhs_B,                    low 11 bits = lhs_B.
function computeSignatures(table, isB) {
  const { lo, hi, len } = table;
  const keys = new Uint32Array(len);
  const tail24 = new Uint32Array(len);

  for (let i = 0; i < len; i++) {
    const l = lo[i];
    const h = hi[i];
    tail24[i] = l & MASK_24;

    let lhs = 0;
    let rhs = 0;
    if (!isB) {
      // A: odd_8 .. odd_30
      // Transition j (0..10): odd_{8+2j} -> odd_{10+2j} with new bit at position (10 - j)
      for (let j = 0; j < 11; j++) {
        const shift = 11 - j;
        const regPrev = extract24(h, l, shift);
        const newBit = (l >>> (shift - 1)) & 1;
        const lhsBit = newBit ^ parity32(LF_POLY_EVEN & regPrev);
        lhs = (lhs << 1) | lhsBit;

        const regNext = extract24(h, l, shift - 1);
        const rhsBit = parity32(LF_POLY_ODD & regNext);
        rhs = (rhs << 1) | rhsBit;
      }
      keys[i] = ((lhs << 11) | rhs) >>> 0;
    } else {
      // B: odd_9 .. odd_31
      // Transition j (0..10): odd_{9+2j} -> odd_{11+2j} with new bit at position (10 - j)
      for (let j = 0; j < 11; j++) {
        const shift = 11 - j;
        const reg = extract24(h, l, shift);
        const rhsBit = parity32(LF_POLY_ODD & reg);
        rhs = (rhs << 1) | rhsBit;

        const newBit = (l >>> (shift - 1)) & 1;
        const lhsBit = newBit ^ parity32(LF_POLY_EVEN & reg);
        lhs = (lhs << 1) | lhsBit;
      }
      keys[i] = ((rhs << 11) | lhs) >>> 0;
    }
  }

  return { keys, tail24, len };
}

// 2-pass 11-bit radix sort on 22-bit keys, permuting tail24 in lockstep.
function radixSort22(keys, tail24, len) {
  const RADIX = 2048;
  const MASK = RADIX - 1;
  const counts = new Uint32Array(RADIX);
  const tmpKeys = new Uint32Array(len);
  const tmpVals = new Uint32Array(len);

  // Pass 1: low 11 bits
  for (let i = 0; i < len; i++) counts[keys[i] & MASK]++;
  let sum = 0;
  for (let i = 0; i < RADIX; i++) {
    const c = counts[i];
    counts[i] = sum;
    sum += c;
  }
  for (let i = 0; i < len; i++) {
    const k = keys[i];
    const pos = counts[k & MASK]++;
    tmpKeys[pos] = k;
    tmpVals[pos] = tail24[i];
  }

  // Pass 2: high 11 bits
  counts.fill(0);
  for (let i = 0; i < len; i++) counts[(tmpKeys[i] >>> 11) & MASK]++;
  sum = 0;
  for (let i = 0; i < RADIX; i++) {
    const c = counts[i];
    counts[i] = sum;
    sum += c;
  }
  for (let i = 0; i < len; i++) {
    const k = tmpKeys[i];
    const pos = counts[(k >>> 11) & MASK]++;
    keys[pos] = k;
    tail24[pos] = tmpVals[i];
  }
}

/**
 * Recover a 48-bit MIFARE Classic key from two captured reader authentications
 * (mfkey32v2). Returns { key: "AABBCCDDEEFF", timedOut: false } on success,
 * { key: null, timedOut: true } on timeout, or { key: null, timedOut: false }
 * if no key matches.
 */
export function mfkey32v2({ uid, nt0, nr0, ar0, nt1, nr1, ar1, timeoutMs = 0 }) {
  ensureCrypto1Tables();
  const deadline = timeoutMs > 0 ? Date.now() + timeoutMs : 0;
  const isTimedOut = deadline ? () => Date.now() >= deadline : null;

  const u = uid >>> 0;
  const n0 = nt0 >>> 0;
  const r0 = nr0 >>> 0;
  const a0 = ar0 >>> 0;
  const n1 = nt1 >>> 0;
  const r1 = nr1 >>> 0;
  const a1 = ar1 >>> 0;

  const p640 = prngSuccessor(n0, 64);
  const ks20 = (a0 ^ p640) >>> 0;
  const p641 = prngSuccessor(n1, 64);
  const ks21 = (a1 ^ p641) >>> 0;

  const tableA = buildSequenceTable(ks20, 0, isTimedOut);
  if (!tableA) return { key: null, timedOut: true };
  const tableB = buildSequenceTable(ks20, 1, isTimedOut);
  if (!tableB) return { key: null, timedOut: true };

  if (isTimedOut && isTimedOut()) return { key: null, timedOut: true };

  const sigA = computeSignatures(tableA, false);
  const sigB = computeSignatures(tableB, true);
  if (isTimedOut && isTimedOut()) return { key: null, timedOut: true };

  radixSort22(sigA.keys, sigA.tail24, sigA.len);
  radixSort22(sigB.keys, sigB.tail24, sigB.len);

  const keysA = sigA.keys;
  const valsA = sigA.tail24;
  const lenA = sigA.len;
  const keysB = sigB.keys;
  const valsB = sigB.tail24;
  const lenB = sigB.len;

  const state = { odd: 0, even: 0 };
  const uidXorNt0 = (u ^ n0) >>> 0;
  const uidXorNt1 = (u ^ n1) >>> 0;

  let i = 0;
  let j = 0;
  let checked = 0;

  while (i < lenA && j < lenB) {
    const ka = keysA[i];
    const kb = keysB[j];
    if (ka < kb) {
      i++;
    } else if (ka > kb) {
      j++;
    } else {
      let iEnd = i + 1;
      while (iEnd < lenA && keysA[iEnd] === ka) iEnd++;
      let jEnd = j + 1;
      while (jEnd < lenB && keysB[jEnd] === kb) jEnd++;

      for (let a = i; a < iEnd; a++) {
        const odd30 = valsA[a];
        for (let b = j; b < jEnd; b++) {
          if (isTimedOut && (checked++ & 0x3ff) === 0 && isTimedOut()) {
            return { key: null, timedOut: true };
          }
          // State right before step 31: odd = odd_31, even = odd_30.
          state.odd = valsB[b];
          state.even = odd30;

          // Roll back 31 bits of ks2_0 (in = 0, fb = 0) to reach state right after nr0.
          for (let step = 30; step >= 0; step--) {
            crypto1LfsrRollbackBit(state, 0, 0);
          }
          // Roll back nr0_enc (32 bits, encrypted) and uid ^ nt0 (32 bits, plaintext).
          crypto1LfsrRollbackWord(state, r0, 1);
          crypto1LfsrRollbackWord(state, uidXorNt0, 0);

          const candOdd = state.odd;
          const candEven = state.even;

          // Verify candidate key against the second reader authentication.
          crypto1Word(state, uidXorNt1, 0);
          crypto1Word(state, r1, 1);
          if (crypto1Word(state, 0, 0) === ks21) {
            state.odd = candOdd;
            state.even = candEven;
            return { key: formatKeyHex(crypto1GetLfsr(state)), timedOut: false };
          }
        }
      }
      i = iEnd;
      j = jEnd;
    }
  }

  return { key: null, timedOut: false };
}

// ---- Nonce log parsing & manual input validation -------------------------

const HEX32_RE = /^(?:0x)?([0-9a-fA-F]{1,8})$/;
const MFKEY32_LINE_RE =
  /^Sec\s+(\d+)\s+key\s+([ABab])\s+cuid\s+([0-9a-fA-F]{1,8})\s+nt0\s+([0-9a-fA-F]{1,8})\s+nr0\s+([0-9a-fA-F]{1,8})\s+ar0\s+([0-9a-fA-F]{1,8})\s+nt1\s+([0-9a-fA-F]{1,8})\s+nr1\s+([0-9a-fA-F]{1,8})\s+ar1\s+([0-9a-fA-F]{1,8})$/;

export function parseHex32(raw) {
  if (typeof raw !== "string") return null;
  const trimmed = raw.trim();
  const m = HEX32_RE.exec(trimmed);
  if (!m) return null;
  return parseInt(m[1], 16) >>> 0;
}

export function formatHex32(value) {
  return (value >>> 0).toString(16).toLowerCase().padStart(8, "0");
}

export function parseMfkey32Line(line, lineNumber = 1) {
  const trimmed = String(line ?? "").trim();
  if (!trimmed) return null;

  const m = MFKEY32_LINE_RE.exec(trimmed);
  if (!m) {
    return {
      ok: false,
      lineNumber,
      raw: trimmed,
      error: "Line does not match expected mfkey32 log format.",
    };
  }

  const sector = Number.parseInt(m[1], 10);
  const keyType = m[2].toUpperCase();
  const uid = parseInt(m[3], 16) >>> 0;
  const nt0 = parseInt(m[4], 16) >>> 0;
  const nr0 = parseInt(m[5], 16) >>> 0;
  const ar0 = parseInt(m[6], 16) >>> 0;
  const nt1 = parseInt(m[7], 16) >>> 0;
  const nr1 = parseInt(m[8], 16) >>> 0;
  const ar1 = parseInt(m[9], 16) >>> 0;

  return {
    ok: true,
    lineNumber,
    raw: trimmed,
    sector,
    keyType,
    uid,
    nt0,
    nr0,
    ar0,
    nt1,
    nr1,
    ar1,
  };
}

export function parseMfkey32Log(text) {
  const lines = String(text ?? "").split(/\r?\n/);
  const entries = [];
  for (let i = 0; i < lines.length; i++) {
    const parsed = parseMfkey32Line(lines[i], i + 1);
    if (parsed) entries.push(parsed);
  }
  return entries;
}

export function validateManualNonces(fields) {
  const names = ["cuid", "nt0", "nr0", "ar0", "nt1", "nr1", "ar1"];
  const parsed = {};
  const errors = [];
  const invalidFields = [];
  for (const name of names) {
    const val = parseHex32(fields?.[name] ?? "");
    if (val === null) {
      errors.push(`${name} must be 1 to 8 hexadecimal characters.`);
      invalidFields.push(name);
    } else {
      parsed[name] = val;
    }
  }
  if (errors.length > 0) {
    return { ok: false, errors, invalidFields };
  }
  return {
    ok: true,
    params: {
      uid: parsed.cuid,
      nt0: parsed.nt0,
      nr0: parsed.nr0,
      ar0: parsed.ar0,
      nt1: parsed.nt1,
      nr1: parsed.nr1,
      ar1: parsed.ar1,
    },
  };
}

// ---- Flipper Zero key dictionary merging ---------------------------------

const KEY_HEX12_RE = /^[0-9a-fA-F]{12}$/;

/**
 * Merge newly recovered 12-hex-character MIFARE Classic keys into an existing
 * Flipper Zero user dictionary (lib/toolbox/keys_dict.c format).
 *
 * - Preserves all existing lines (including `#` comments and existing keys).
 * - Deduplicates keys case-insensitively and writes new keys as uppercase
 *   12-hex-character lines.
 * - Ensures a trailing `\n` when the resulting dictionary is non-empty.
 */
export function mergeUserDictionary(existingText, recoveredKeys) {
  const rawExisting = typeof existingText === "string" ? existingText : "";
  const existingLines = rawExisting === "" ? [] : rawExisting.replace(/\r\n/g, "\n").split("\n");
  // Drop trailing empty element caused by a trailing newline in rawExisting.
  if (existingLines.length > 0 && existingLines[existingLines.length - 1] === "") {
    existingLines.pop();
  }

  const seen = new Set();
  for (const line of existingLines) {
    const trimmed = line.trim();
    if (!trimmed || trimmed.startsWith("#")) continue;
    const candidate = trimmed.slice(0, 12);
    if (KEY_HEX12_RE.test(candidate)) {
      seen.add(candidate.toUpperCase());
    }
  }

  const existingCount = seen.size;
  const addedKeys = [];
  for (const rawKey of recoveredKeys || []) {
    if (typeof rawKey !== "string") continue;
    const normalized = rawKey.trim().toUpperCase();
    if (!KEY_HEX12_RE.test(normalized)) continue;
    if (!seen.has(normalized)) {
      seen.add(normalized);
      addedKeys.push(normalized);
    }
  }

  const outLines = [...existingLines, ...addedKeys];
  const text = outLines.length > 0 ? outLines.join("\n") + "\n" : "";

  return {
    text,
    addedKeys,
    existingCount,
    totalCount: seen.size,
  };
}
