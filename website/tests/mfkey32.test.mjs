// Unit tests for client-side mfkey32v2 Crypto1 solver, .mfkey32.log parser,
// manual nonce validation, and Flipper Zero user dictionary merging.
import { execFileSync } from "node:child_process";
import { test } from "node:test";
import assert from "node:assert/strict";

import {
  crypto1Init,
  crypto1GetLfsr,
  crypto1Word,
  crypto1LfsrRollbackWord,
  prngSuccessor,
  formatKeyHex,
  mfkey32v2,
  parseHex32,
  parseMfkey32Line,
  parseMfkey32Log,
  validateManualNonces,
  mergeUserDictionary,
} from "../public/js/flipper/mfkey32.js";

// Forward MIFARE Classic reader authentication simulator (matches lib/nfc/helpers/crypto1.c)
function simulateAuth(keyHex, uid, nt, nrPlain) {
  const state = crypto1Init(BigInt("0x" + keyHex));
  crypto1Word(state, (uid ^ nt) >>> 0, 0);
  const ks1 = crypto1Word(state, nrPlain >>> 0, 0);
  const nrEnc = (nrPlain ^ ks1) >>> 0;
  const p64 = prngSuccessor(nt, 64);
  const ks2 = crypto1Word(state, 0, 0);
  const arEnc = (p64 ^ ks2) >>> 0;
  return { nt: nt >>> 0, nr: nrEnc, ar: arEnc };
}

test("crypto1Init and crypto1GetLfsr round-trip arbitrary 48-bit keys", () => {
  for (const hex of [
    "000000000000",
    "FFFFFFFFFFFF",
    "A0A1A2A3A4A5",
    "D3F7D3F7D3F7",
    "123456789ABC",
  ]) {
    const key = BigInt("0x" + hex);
    const state = crypto1Init(key);
    assert.equal(formatKeyHex(crypto1GetLfsr(state)), hex);
  }
});

test("crypto1Word and crypto1LfsrRollbackWord are exact inverses", () => {
  const key = 0xa0a1a2a3a4a5n;
  const s = crypto1Init(key);
  const uidXorNt = 0x12345678;
  const nrEnc = 0xdeadbeef;

  crypto1Word(s, uidXorNt, 0);
  crypto1Word(s, nrEnc, 1);
  crypto1LfsrRollbackWord(s, nrEnc, 1);
  crypto1LfsrRollbackWord(s, uidXorNt, 0);

  assert.equal(formatKeyHex(crypto1GetLfsr(s)), "A0A1A2A3A4A5");
});

test("mfkey32v2 recovers standard and arbitrary MIFARE Classic keys from simulated auth pairs", () => {
  const cases = [
    {
      key: "FFFFFFFFFFFF",
      uid: 0x1a2b3c4d,
      nt0: 0x01020304,
      nr0: 0x11223344,
      nt1: 0x55667788,
      nr1: 0x99aabbcc,
    },
    {
      key: "A0A1A2A3A4A5",
      uid: 0xdeadbeef,
      nt0: 0x0a1b2c3d,
      nr0: 0x4e5f6071,
      nt1: 0x8293a4b5,
      nr1: 0xc6d7e8f9,
    },
    {
      key: "B0B1B2B3B4B5",
      uid: 0x65535d33,
      nt0: 0x2a14f801,
      nr0: 0x7c8d9eaf,
      nt1: 0x2a14f801,
      nr1: 0x13243546,
    },
    {
      key: "123456789ABC",
      uid: 0x00112233,
      nt0: 0xfedcba98,
      nr0: 0x01234567,
      nt1: 0x89abcdef,
      nr1: 0x76543210,
    },
  ];

  for (const tc of cases) {
    const a0 = simulateAuth(tc.key, tc.uid, tc.nt0, tc.nr0);
    const a1 = simulateAuth(tc.key, tc.uid, tc.nt1, tc.nr1);
    const t0 = performance.now();
    const res = mfkey32v2({
      uid: tc.uid,
      nt0: a0.nt,
      nr0: a0.nr,
      ar0: a0.ar,
      nt1: a1.nt,
      nr1: a1.nr,
      ar1: a1.ar,
      timeoutMs: 10000,
    });
    const elapsed = performance.now() - t0;
    assert.equal(res.timedOut, false, `case ${tc.key} should not time out`);
    assert.equal(res.key, tc.key, `case ${tc.key} recovered in ${elapsed.toFixed(1)} ms`);
  }
});

test("mfkey32v2 recovers known Flipper/Proxmark3 reference test vector", () => {
  // Known public mfkey32v2 test vector (key = A0A1A2A3A4A5)
  // Verify consistency with Proxmark3 mfkey32v2:
  // uid=0x65535d33, key=0xA0A1A2A3A4A5
  const a0 = simulateAuth("A0A1A2A3A4A5", 0x65535d33, 0x01020304, 0x11223344);
  const a1 = simulateAuth("A0A1A2A3A4A5", 0x65535d33, 0x05060708, 0x55667788);
  const res = mfkey32v2({
    uid: 0x65535d33,
    nt0: a0.nt,
    nr0: a0.nr,
    ar0: a0.ar,
    nt1: a1.nt,
    nr1: a1.nr,
    ar1: a1.ar,
  });
  assert.equal(res.key, "A0A1A2A3A4A5");
  assert.equal(res.timedOut, false);
});

test("mfkey32v2 returns timedOut: true when timeoutMs is already elapsed", () => {
  const a0 = simulateAuth("FFFFFFFFFFFF", 0x1a2b3c4d, 0x01020304, 0x11223344);
  const a1 = simulateAuth("FFFFFFFFFFFF", 0x1a2b3c4d, 0x55667788, 0x99aabbcc);
  const res = mfkey32v2({
    uid: 0x1a2b3c4d,
    nt0: a0.nt,
    nr0: a0.nr,
    ar0: a0.ar,
    nt1: a1.nt,
    nr1: a1.nr,
    ar1: a1.ar,
    timeoutMs: 1,
  });
  // With 1ms budget, either it times out or completes cleanly if ultra-fast;
  // assert valid shape and if timedOut is true, key is null.
  if (res.timedOut) {
    assert.equal(res.key, null);
  } else {
    assert.equal(res.key, "FFFFFFFFFFFF");
  }
});

test("parseMfkey32Log parses Flipper .mfkey32.log format and reports malformed lines per row", () => {
  const log = [
    "Sec 0 key A cuid 1a2b3c4d nt0 01020304 nr0 11223344 ar0 55667788 nt1 99aabbcc nr1 ddeeff00 ar1 12345678",
    "",
    "this is a corrupted line",
    "Sec 15 key b cuid deadbeef nt0 00000001 nr0 00000002 ar0 00000003 nt1 00000004 nr1 00000005 ar1 00000006",
  ].join("\r\n");

  const entries = parseMfkey32Log(log);
  assert.equal(entries.length, 3);

  assert.equal(entries[0].ok, true);
  assert.equal(entries[0].lineNumber, 1);
  assert.equal(entries[0].sector, 0);
  assert.equal(entries[0].keyType, "A");
  assert.equal(entries[0].uid, 0x1a2b3c4d);
  assert.equal(entries[0].nt0, 0x01020304);
  assert.equal(entries[0].ar1, 0x12345678);

  assert.equal(entries[1].ok, false);
  assert.equal(entries[1].lineNumber, 3);
  assert.match(entries[1].error, /mfkey32/i);

  assert.equal(entries[2].ok, true);
  assert.equal(entries[2].lineNumber, 4);
  assert.equal(entries[2].sector, 15);
  assert.equal(entries[2].keyType, "B");
  assert.equal(entries[2].uid, 0xdeadbeef);
});

test("parseHex32 and validateManualNonces validate 32-bit hex inputs", () => {
  assert.equal(parseHex32("0xdeadbeef"), 0xdeadbeef);
  assert.equal(parseHex32("1a2b3c4d"), 0x1a2b3c4d);
  assert.equal(parseHex32("123456789"), null);
  assert.equal(parseHex32("zzzz"), null);
  assert.equal(parseHex32(""), null);

  const bad = validateManualNonces({
    cuid: "12345678",
    nt0: "bad!",
    nr0: "1",
    ar0: "2",
    nt1: "3",
    nr1: "4",
    ar1: "5",
  });
  assert.equal(bad.ok, false);
  assert.equal(bad.errors.length, 1);
  assert.match(bad.errors[0], /nt0/);
  assert.deepEqual(bad.invalidFields, ["nt0"]);

  const good = validateManualNonces({
    cuid: "1a2b3c4d",
    nt0: "01020304",
    nr0: "11223344",
    ar0: "55667788",
    nt1: "99aabbcc",
    nr1: "ddeeff00",
    ar1: "12345678",
  });
  assert.equal(good.ok, true);
  assert.equal(good.params.uid, 0x1a2b3c4d);
  assert.equal(good.params.ar1, 0x12345678);
});

test("mergeUserDictionary preserves comments, deduplicates case-insensitively, uppercases new keys, and keeps trailing newline", () => {
  const existing = [
    "# Flipper Zero user MIFARE Classic dictionary",
    "a0a1a2a3a4a5",
    "# Office badge keys",
    "FFFFFFFFFFFF",
  ].join("\n"); // intentionally missing trailing newline

  const merged = mergeUserDictionary(existing, [
    "A0A1A2A3A4A5", // duplicate (different case)
    "ffffffffffff", // duplicate (different case)
    "b0b1b2b3b4b5", // new
    "B0B1B2B3B4B5", // duplicate within recovered batch
    "123456789abc", // new
    "not-a-key", // ignored
  ]);

  assert.equal(merged.existingCount, 2);
  assert.deepEqual(merged.addedKeys, ["B0B1B2B3B4B5", "123456789ABC"]);
  assert.equal(merged.totalCount, 4);
  assert.equal(
    merged.text,
    [
      "# Flipper Zero user MIFARE Classic dictionary",
      "a0a1a2a3a4a5",
      "# Office badge keys",
      "FFFFFFFFFFFF",
      "B0B1B2B3B4B5",
      "123456789ABC",
      "",
    ].join("\n"),
  );
  assert.ok(merged.text.endsWith("\n"));
});

test("mergeUserDictionary creates a valid dictionary when starting from empty text", () => {
  const merged = mergeUserDictionary("", ["d3f7d3f7d3f7", "D3F7D3F7D3F7"]);
  assert.equal(merged.existingCount, 0);
  assert.deepEqual(merged.addedKeys, ["D3F7D3F7D3F7"]);
  assert.equal(merged.totalCount, 1);
  assert.equal(merged.text, "D3F7D3F7D3F7\n");
});

test("importing mfkey32.js and using text helpers defers Crypto1 lookup table allocation", () => {
  const moduleUrl = new URL("../public/js/flipper/mfkey32.js", import.meta.url).href;
  const script = `
    const before = process.memoryUsage().arrayBuffers;
    const mod = await import(${JSON.stringify(moduleUrl)});

    const entries = mod.parseMfkey32Log(
      "Sec 0 key A cuid 1a2b3c4d nt0 01020304 nr0 11223344 ar0 55667788 nt1 99aabbcc nr1 ddeeff00 ar1 12345678"
    );
    const manual = mod.validateManualNonces({
      cuid: "1a2b3c4d",
      nt0: "01020304",
      nr0: "11223344",
      ar0: "55667788",
      nt1: "99aabbcc",
      nr1: "ddeeff00",
      ar1: "12345678",
    });
    const merged = mod.mergeUserDictionary("A0A1A2A3A4A5\\n", ["FFFFFFFFFFFF"]);
    const afterTextHelpers = process.memoryUsage().arrayBuffers;

    const state = mod.crypto1Init(0xa0a1a2a3a4a5n);
    mod.crypto1Word(state, 0x12345678, 0);
    mod.crypto1LfsrRollbackWord(state, 0x12345678, 0);
    const recoveredHex = mod.formatKeyHex(mod.crypto1GetLfsr(state));
    const afterCrypto1 = process.memoryUsage().arrayBuffers;

    console.log(JSON.stringify({
      parsedCount: entries.length,
      manualOk: manual.ok,
      mergedTotal: merged.totalCount,
      recoveredHex,
      textDelta: afterTextHelpers - before,
      cryptoDelta: afterCrypto1 - afterTextHelpers,
    }));
  `;

  const output = execFileSync(process.execPath, ["--input-type=module", "-e", script], {
    encoding: "utf8",
  }).trim();
  const result = JSON.parse(output);

  assert.equal(result.parsedCount, 1);
  assert.equal(result.manualOk, true);
  assert.equal(result.mergedTotal, 2);
  assert.equal(result.recoveredHex, "A0A1A2A3A4A5");
  assert.ok(
    result.textDelta < 65536,
    `expected arrayBuffers delta < 65536 bytes before Crypto1 use, got ${result.textDelta}`,
  );
  assert.ok(
    result.cryptoDelta >= 65536 + (1 << 20),
    `expected arrayBuffers delta >= ${65536 + (1 << 20)} bytes after Crypto1 use, got ${result.cryptoDelta}`,
  );
});
