// Unit tests for zero-build pulse timing estimation, modulation auto-detection,
// and protocol slicing across OOK/PWM, PPM, Manchester, and Differential Manchester.
import { test } from "node:test";
import assert from "node:assert/strict";

import {
  MODULATIONS,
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

test("slicePulses decodes Differential Manchester (Biphase) captures", () => {
  const bits = "1011001001101001"; // B2 69
  const pulses = encodeDiffManchester(bits, 400);

  const sliced = slicePulses(pulses, {
    modulation: "Differential Manchester",
    shortUs: 400,
    longUs: 800,
    syncUs: 0,
    gapUs: 0,
  });
  assert.equal(sliced.packets.length, 1);
  assert.equal(sliced.packets[0].bits, bits);
  assert.equal(sliced.packets[0].hex, "B2 69");
  assert.equal(sliced.totalBits, 16);
});

test("edge cases: empty, single-pulse, and inverted timing thresholds do not throw", () => {
  assert.deepEqual(MODULATIONS, ["OOK/PWM", "PPM", "Manchester", "Differential Manchester"]);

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
