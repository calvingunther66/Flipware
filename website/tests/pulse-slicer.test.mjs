// Unit tests for zero-build pulse timing estimation, modulation auto-detection,
// and protocol slicing across all eight modulations:
// OOK/PWM, PPM, Manchester, Differential Manchester, PCM, NRZI, CMI, and PIWM.
import { test } from "node:test";
import assert from "node:assert/strict";

import {
  MODULATIONS,
  SLICER_REGISTRY,
  getSlicerConfig,
  hasNulByte,
  estimateTimings,
  detectModulation,
  autoDetectPulseSettings,
  bitsToHex,
  slicePulses,
} from "../public/js/flipper/pulse-slicer.js";

// Build synthetic OOK/PWM (Princeton/EV1527-style) pulse train:
// '0' = +short, -long; '1' = +long, -short
function encodeOokPwm(bits, shortUs = 350, longUs = 1050) {
  const pulses = [];
  for (const ch of bits) {
    if (ch === "0") pulses.push(shortUs, -longUs);
    else pulses.push(longUs, -shortUs);
  }
  return pulses;
}

// Build synthetic PPM (NEC IR-style) pulse train:
// '0' = +short, -short; '1' = +short, -long
function encodePpm(bits, shortUs = 560, longUs = 1690) {
  const pulses = [];
  for (const ch of bits) {
    pulses.push(shortUs, ch === "0" ? -shortUs : -longUs);
  }
  pulses.push(shortUs); // trailing stop mark
  return pulses;
}

// Build synthetic IEEE Manchester pulse train:
// '1' = low then high (0, 1); '0' = high then low (1, 0)
function encodeManchester(bits, tUs = 500) {
  const halves = [];
  for (const ch of bits) {
    if (ch === "1") halves.push(0, 1);
    else halves.push(1, 0);
  }
  const pulses = [];
  let i = 0;
  while (i < halves.length) {
    const level = halves[i];
    let run = 1;
    while (i + run < halves.length && halves[i + run] === level) run++;
    pulses.push(level === 1 ? run * tUs : -run * tUs);
    i += run;
  }
  return pulses;
}

// Build synthetic Differential Manchester (Biphase):
// '0' = single 2T pulse; '1' = two consecutive 1T pulses
function encodeDiffManchester(bits, tUs = 400) {
  const pulses = [];
  let level = 1;
  for (const ch of bits) {
    if (ch === "0") {
      pulses.push(level * (2 * tUs));
      level = -level;
    } else {
      pulses.push(level * tUs);
      level = -level;
      pulses.push(level * tUs);
      level = -level;
    }
  }
  return pulses;
}

// Build synthetic PCM (clocked NRZ): '1' = +T, '0' = -T merged into runs
function encodePcm(bits, tUs = 500) {
  const pulses = [];
  let i = 0;
  while (i < bits.length) {
    const ch = bits[i];
    let run = 1;
    while (i + run < bits.length && bits[i + run] === ch) run++;
    pulses.push((ch === "1" ? 1 : -1) * run * tUs);
    i += run;
  }
  return pulses;
}

// Build synthetic NRZI-M: '1' = toggle level, '0' = hold level (starting from idle low)
function encodeNrzi(bits, tUs = 500) {
  const levels = [];
  let level = -1;
  for (const ch of bits) {
    if (ch === "1") level = -level;
    levels.push(level);
  }
  const pulses = [];
  let i = 0;
  while (i < levels.length) {
    const lv = levels[i];
    let run = 1;
    while (i + run < levels.length && levels[i + run] === lv) run++;
    pulses.push(lv * run * tUs);
    i += run;
  }
  return pulses;
}

// Build synthetic CMI (Coded Mark Inversion):
// '0' = (0, 1); '1' = alternating (1, 1) and (0, 0)
function encodeCmi(bits, tUs = 500) {
  const halves = [];
  let nextOneLevel = 1;
  for (const ch of bits) {
    if (ch === "0") {
      halves.push(0, 1);
    } else {
      halves.push(nextOneLevel, nextOneLevel);
      nextOneLevel = nextOneLevel === 1 ? 0 : 1;
    }
  }
  const pulses = [];
  let i = 0;
  while (i < halves.length) {
    const lv = halves[i];
    let run = 1;
    while (i + run < halves.length && halves[i + run] === lv) run++;
    pulses.push((lv === 1 ? 1 : -1) * run * tUs);
    i += run;
  }
  return pulses;
}

// Build synthetic PIWM: alternating mark/space where each pulse width encodes 1 bit
// '0' = shortUs, '1' = longUs
function encodePiwm(bits, shortUs = 400, longUs = 1100) {
  const pulses = [];
  let sign = 1;
  for (const ch of bits) {
    pulses.push(sign * (ch === "1" ? longUs : shortUs));
    sign = -sign;
  }
  return pulses;
}

function assertNonOverlappingSpans(bitSpans, expectedBits) {
  assert.equal(bitSpans.length, expectedBits.length);
  for (let i = 0; i < bitSpans.length; i++) {
    const s = bitSpans[i];
    assert.equal(s.bit, expectedBits[i]);
    assert.ok(s.endUs > s.startUs, `span ${i} must have positive width`);
    if (i > 0) {
      assert.ok(
        s.startUs >= bitSpans[i - 1].endUs - 1e-6,
        `span ${i} (${s.startUs}) overlaps previous span end (${bitSpans[i - 1].endUs})`,
      );
    }
  }
}

test("hasNulByte detects NUL bytes and accepts valid UTF-8 text buffers", () => {
  assert.equal(hasNulByte(new Uint8Array([])), false);
  assert.equal(hasNulByte(new TextEncoder().encode("RAW_Data: 500 -500\n")), false);
  assert.equal(hasNulByte(new Uint8Array([0x52, 0x41, 0x00, 0x57])), true);
});

test("bitsToHex formats binary strings as uppercase space-grouped bytes", () => {
  assert.equal(bitsToHex("1010010100111100"), "A5 3C");
  assert.equal(bitsToHex("11110000"), "F0");
  assert.equal(bitsToHex("101"), "A"); // right-padded nibble 1010 -> A
  assert.equal(bitsToHex(""), "");
});

test("autoDetectPulseSettings and slicePulses decode OOK/PWM captures with multi-packet gaps", () => {
  const pkt1 = "1010010111000011"; // A5 C3
  const pkt2 = "0101101000111100"; // 5A 3C
  const pulses = [
    ...encodeOokPwm(pkt1, 350, 1050),
    -11000, // inter-packet gap
    ...encodeOokPwm(pkt2, 350, 1050),
  ];

  const detected = autoDetectPulseSettings(pulses);
  assert.equal(detected.modulation, "OOK/PWM");
  assert.ok(detected.shortUs >= 300 && detected.shortUs <= 400, `shortUs=${detected.shortUs}`);
  assert.ok(detected.longUs >= 950 && detected.longUs <= 1150, `longUs=${detected.longUs}`);
  assert.ok(detected.gapUs > 0 && detected.gapUs <= 11000, `gapUs=${detected.gapUs}`);

  const sliced = slicePulses(pulses, detected);
  assert.equal(sliced.packets.length, 2);
  assert.equal(sliced.packets[0].bits, pkt1);
  assert.equal(sliced.packets[0].hex, "A5 C3");
  assert.equal(sliced.packets[1].bits, pkt2);
  assert.equal(sliced.packets[1].hex, "5A 3C");
  assert.equal(sliced.totalBits, 32);
  assert.equal(sliced.binary, `${pkt1}\n${pkt2}`);
  assert.equal(sliced.hex, "A5 C3\n5A 3C");
  assert.equal(sliced.overlay.gapSpans.length, 1);
  assert.equal(sliced.overlay.packetBoundariesUs.length, 1);
  assert.equal(sliced.overlay.bitSpans.length, 32);
});

test("autoDetectPulseSettings and slicePulses detect and decode PPM (NEC IR) with sync header", () => {
  const bits = "00000100111110110000100011110111"; // 04 FB 08 F7
  const pulses = [9000, -4500, ...encodePpm(bits, 560, 1690)];

  const detected = autoDetectPulseSettings(pulses);
  assert.equal(detected.modulation, "PPM");
  assert.ok(detected.shortUs >= 500 && detected.shortUs <= 620, `shortUs=${detected.shortUs}`);
  assert.ok(detected.longUs >= 1550 && detected.longUs <= 1800, `longUs=${detected.longUs}`);
  assert.ok(detected.syncUs >= 6000 && detected.syncUs <= 9000, `syncUs=${detected.syncUs}`);

  const sliced = slicePulses(pulses, detected);
  assert.equal(sliced.packets.length, 1);
  assert.equal(sliced.packets[0].bits, bits);
  assert.equal(sliced.packets[0].hex, "04 FB 08 F7");
  assert.equal(sliced.summary.pulseCount, pulses.length);
  assert.equal(sliced.summary.markMinUs, 560);
  assert.equal(sliced.summary.markMaxUs, 9000);
});

test("autoDetectPulseSettings and slicePulses detect and decode Manchester captures", () => {
  const bits = "1011001010011100"; // B2 9C
  const pulses = encodeManchester(bits, 500);

  const detected = autoDetectPulseSettings(pulses);
  assert.equal(detected.modulation, "Manchester");
  assert.equal(detected.shortUs, 500);
  assert.equal(detected.longUs, 1000);

  const sliced = slicePulses(pulses, detected);
  assert.equal(sliced.packets.length, 1);
  assert.equal(sliced.packets[0].bits, bits);
  assert.equal(sliced.packets[0].hex, "B2 9C");
  assert.equal(sliced.overlay.bitSpans.length, bits.length);
});

test("autoDetectPulseSettings and slicePulses detect and decode Differential Manchester captures", () => {
  const bits = "1011001001101001"; // B2 69
  const pulses = encodeDiffManchester(bits, 400);

  const detected = autoDetectPulseSettings(pulses);
  assert.equal(detected.modulation, "Differential Manchester");
  assert.equal(detected.shortUs, 400);
  assert.equal(detected.longUs, 800);

  const sliced = slicePulses(pulses, detected);
  assert.equal(sliced.packets.length, 1);
  assert.equal(sliced.packets[0].bits, bits);
  assert.equal(sliced.packets[0].hex, "B2 69");
  assert.equal(sliced.totalBits, 16);
  assertNonOverlappingSpans(sliced.overlay.bitSpans, bits);
});

test("autoDetectPulseSettings and slicePulses detect and decode PCM captures with multi-packet gaps", () => {
  const pkt1 = "1110011000111100"; // E6 3C
  const pkt2 = "1100101110001100"; // CB 8C
  const pulses = [...encodePcm(pkt1, 500), -12000, ...encodePcm(pkt2, 500)];

  const detected = autoDetectPulseSettings(pulses);
  assert.equal(detected.modulation, "PCM");
  assert.equal(detected.shortUs, 500);
  assert.equal(detected.syncUs, 0);
  assert.ok(detected.gapUs > 0 && detected.gapUs <= 12000, `gapUs=${detected.gapUs}`);

  const sliced = slicePulses(pulses, detected);
  assert.equal(sliced.packets.length, 2);
  assert.equal(sliced.packets[0].bits, pkt1);
  assert.equal(sliced.packets[0].hex, "E6 3C");
  assert.equal(sliced.packets[1].bits, pkt2);
  assert.equal(sliced.packets[1].hex, "CB 8C");
  assert.equal(sliced.totalBits, 32);
  assertNonOverlappingSpans(sliced.packets[0].bitSpans, pkt1);
  assertNonOverlappingSpans(sliced.packets[1].bitSpans, pkt2);
});

test("autoDetectPulseSettings and slicePulses detect and decode NRZI captures (including leading zero)", () => {
  const bits = "1111011100111011"; // F7 3B
  const pulses = encodeNrzi(bits, 500);

  const detected = autoDetectPulseSettings(pulses);
  assert.equal(detected.modulation, "NRZI");
  assert.equal(detected.shortUs, 500);

  const sliced = slicePulses(pulses, detected);
  assert.equal(sliced.packets.length, 1);
  assert.equal(sliced.packets[0].bits, bits);
  assert.equal(sliced.packets[0].hex, "F7 3B");
  assertNonOverlappingSpans(sliced.overlay.bitSpans, bits);

  // Explicit NRZI decode when packet starts with a '0' bit (idle low -> low pulse)
  const leadingZeroBits = "01011001"; // 59
  const lzPulses = encodeNrzi(leadingZeroBits, 400);
  const lzSliced = slicePulses(lzPulses, { modulation: "NRZI", shortUs: 400, longUs: 800 });
  assert.equal(lzSliced.packets[0].bits, leadingZeroBits);
  assert.equal(lzSliced.packets[0].hex, "59");
  assertNonOverlappingSpans(lzSliced.overlay.bitSpans, leadingZeroBits);
});

test("autoDetectPulseSettings and slicePulses detect and decode CMI captures", () => {
  const bits = "1011001010011100"; // B2 9C
  const pulses = encodeCmi(bits, 500);

  const detected = autoDetectPulseSettings(pulses);
  assert.equal(detected.modulation, "CMI");
  assert.equal(detected.shortUs, 500);
  assert.equal(detected.longUs, 1000);

  const sliced = slicePulses(pulses, detected);
  assert.equal(sliced.packets.length, 1);
  assert.equal(sliced.packets[0].bits, bits);
  assert.equal(sliced.packets[0].hex, "B2 9C");
  assertNonOverlappingSpans(sliced.overlay.bitSpans, bits);

  // Jittered captured-style CMI signal still decodes accurately
  const jittered = pulses.map((p, idx) => p + (idx % 2 === 0 ? 15 : -15));
  const jitterDetected = autoDetectPulseSettings(jittered);
  assert.equal(jitterDetected.modulation, "CMI");
  const jitterSliced = slicePulses(jittered, jitterDetected);
  assert.equal(jitterSliced.packets[0].bits, bits);
  assert.equal(jitterSliced.packets[0].hex, "B2 9C");
});

test("autoDetectPulseSettings and slicePulses detect and decode PIWM captures", () => {
  const bits = "0110100111000101"; // 69 C5
  const pulses = encodePiwm(bits, 400, 1100);

  const detected = autoDetectPulseSettings(pulses);
  assert.equal(detected.modulation, "PIWM");
  assert.ok(detected.shortUs >= 360 && detected.shortUs <= 440, `shortUs=${detected.shortUs}`);
  assert.ok(detected.longUs >= 1000 && detected.longUs <= 1200, `longUs=${detected.longUs}`);

  const sliced = slicePulses(pulses, detected);
  assert.equal(sliced.packets.length, 1);
  assert.equal(sliced.packets[0].bits, bits);
  assert.equal(sliced.packets[0].hex, "69 C5");
  assertNonOverlappingSpans(sliced.overlay.bitSpans, bits);
});

test("SLICER_REGISTRY exports metadata and decoders for all 8 modulations and stays fast on large captures", () => {
  assert.deepEqual(MODULATIONS, [
    "OOK/PWM",
    "PPM",
    "Manchester",
    "Differential Manchester",
    "PCM",
    "NRZI",
    "CMI",
    "PIWM",
  ]);
  for (const mod of MODULATIONS) {
    const cfg = getSlicerConfig(mod);
    assert.equal(cfg, SLICER_REGISTRY[mod]);
    assert.equal(cfg.id, mod);
    assert.equal(typeof cfg.decode, "function");
    assert.ok(cfg.kind === "clock" || cfg.kind === "pulse-width");
    assert.ok(cfg.params.shortLabel.length > 0);
    assert.ok(cfg.params.longLabel.length > 0);
    assert.ok(cfg.params.hint.length > 0);
  }
  assert.equal(getSlicerConfig("Unknown").id, "OOK/PWM");
  for (const protoKey of ["toString", "__proto__", "constructor", "hasOwnProperty"]) {
    assert.equal(getSlicerConfig(protoKey), SLICER_REGISTRY["OOK/PWM"], protoKey);
  }

  // Responsive latency check on a 64k-pulse capture
  const largePulses = [];
  const pattern = encodePiwm("0110100111000101", 400, 1100);
  for (let i = 0; i < 4000; i++) {
    for (let j = 0; j < pattern.length; j++) largePulses.push(pattern[j]);
  }
  const t0 = performance.now();
  const det = autoDetectPulseSettings(largePulses);
  const res = slicePulses(largePulses, det);
  const elapsedMs = performance.now() - t0;
  assert.equal(det.modulation, "PIWM");
  assert.equal(res.totalBits, 64000);
  assert.ok(elapsedMs < 1500, `Large capture slicing took ${elapsedMs.toFixed(1)}ms`);
});

test("edge cases: empty, single-pulse, and inverted timing thresholds do not throw", () => {
  const emptyEst = estimateTimings([]);
  assert.deepEqual(emptyEst, { shortUs: 0, longUs: 0, syncUs: 0, gapUs: 0 });
  assert.equal(detectModulation([]), "OOK/PWM");

  const emptySlice = slicePulses([], { modulation: "OOK/PWM", shortUs: 500, longUs: 1000 });
  assert.equal(emptySlice.totalBits, 0);
  assert.equal(emptySlice.binary, "");
  assert.equal(emptySlice.hex, "");

  // Reversed shortUs > longUs should be normalized gracefully
  const pulses = encodeOokPwm("1010", 300, 900);
  const swapped = slicePulses(pulses, { modulation: "OOK/PWM", shortUs: 900, longUs: 300 });
  assert.equal(swapped.timings.shortUs, 300);
  assert.equal(swapped.timings.longUs, 900);
  assert.equal(swapped.binary, "1010");
  assert.equal(swapped.hex, "A");
});

test("single-clock modulations (PCM, NRZI, CMI) preserve shortUs without swapping against stale longUs", () => {
  for (const mod of ["PCM", "NRZI", "CMI"]) {
    assert.equal(
      SLICER_REGISTRY[mod].params.longRequired,
      false,
      `${mod} must have longRequired: false`,
    );
  }

  const pulses = [1000, -1000, 2000, -1000, 1000, -2000];
  const expected = {
    PCM: "10110100",
    NRZI: "11101110",
    CMI: "001",
  };

  for (const [modulation, expectedBits] of Object.entries(expected)) {
    const res = slicePulses(pulses, { modulation, shortUs: 1000, longUs: 800 });
    assert.equal(res.timings.shortUs, 1000, `${modulation} must preserve shortUs`);
    assert.equal(res.timings.longUs, 2000, `${modulation} must derive longUs as shortUs * 2`);
    assert.equal(res.binary, expectedBits, `${modulation} decoded bits`);

    // Zero shortUs with stale longUs must not derive shortUs from longUs
    const empty = slicePulses(pulses, { modulation, shortUs: 0, longUs: 800 });
    assert.equal(empty.timings.shortUs, 0);
    assert.equal(empty.timings.longUs, 0);
    assert.equal(empty.totalBits, 0);
  }
});

test("two-threshold modulations still swap inverted shortUs > longUs inputs", () => {
  const cases = [
    {
      modulation: "OOK/PWM",
      pulses: encodeOokPwm("1010", 300, 900),
      shortUs: 900,
      longUs: 300,
      expectedShort: 300,
      expectedLong: 900,
      expectedBits: "1010",
    },
    {
      modulation: "PPM",
      pulses: encodePpm("0101", 560, 1690),
      shortUs: 1690,
      longUs: 560,
      expectedShort: 560,
      expectedLong: 1690,
      expectedBits: "0101",
    },
    {
      modulation: "Manchester",
      pulses: encodeManchester("1010", 500),
      shortUs: 1000,
      longUs: 500,
      expectedShort: 500,
      expectedLong: 1000,
      expectedBits: "1010",
    },
    {
      modulation: "Differential Manchester",
      pulses: encodeDiffManchester("1010", 400),
      shortUs: 800,
      longUs: 400,
      expectedShort: 400,
      expectedLong: 800,
      expectedBits: "1010",
    },
    {
      modulation: "PIWM",
      pulses: encodePiwm("0110", 400, 1100),
      shortUs: 1100,
      longUs: 400,
      expectedShort: 400,
      expectedLong: 1100,
      expectedBits: "0110",
    },
  ];

  for (const tc of cases) {
    assert.equal(
      SLICER_REGISTRY[tc.modulation].params.longRequired,
      true,
      `${tc.modulation} must have longRequired: true`,
    );
    const res = slicePulses(tc.pulses, {
      modulation: tc.modulation,
      shortUs: tc.shortUs,
      longUs: tc.longUs,
    });
    assert.equal(res.timings.shortUs, tc.expectedShort, `${tc.modulation} swapped shortUs`);
    assert.equal(res.timings.longUs, tc.expectedLong, `${tc.modulation} swapped longUs`);
    assert.equal(res.binary, tc.expectedBits, `${tc.modulation} decoded bits`);
  }
});
