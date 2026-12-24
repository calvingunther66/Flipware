// Unit tests for website/public/js/flipper/pulse-analyzer.js:
// tolerance histogram binning, mean & stdDev math, DC bias skew, modulation breakdown,
// Portisch RfRaw AAB1/AAB0 encoding, edge cases, and large-capture performance.
import { test } from "node:test";
import assert from "node:assert/strict";

import {
  MAX_RFRAW_BUCKETS,
  MAX_RFRAW_AAB0_PAYLOAD_BYTES,
  clusterTimingBins,
  computeDcBias,
  encodeRfRaw,
  analyzePulses,
} from "../public/js/flipper/pulse-analyzer.js";
import { autoDetectPulseSettings } from "../public/js/flipper/pulse-slicer.js";

test("clusterTimingBins computes count, mean, stdDev, min, max, and share for noisy clusters", () => {
  const durations = [340, 350, 360, 1030, 1050, 1070];
  const bins = clusterTimingBins(durations);

  assert.equal(bins.length, 2);

  assert.equal(bins[0].count, 3);
  assert.equal(bins[0].meanUs, 350);
  assert.equal(bins[0].minUs, 340);
  assert.equal(bins[0].maxUs, 360);
  // Population stdDev of [340, 350, 360] = sqrt(200/3) ≈ 8.2
  assert.equal(bins[0].stdDevUs, 8.2);
  assert.equal(bins[0].share, 50);

  assert.equal(bins[1].count, 3);
  assert.equal(bins[1].meanUs, 1050);
  assert.equal(bins[1].minUs, 1030);
  assert.equal(bins[1].maxUs, 1070);
  // Population stdDev of [1030, 1050, 1070] = sqrt(800/3) ≈ 16.3
  assert.equal(bins[1].stdDevUs, 16.3);
  assert.equal(bins[1].share, 50);
});

test("computeDcBias calculates balanced, stretched-mark, shrunk-mark, and gap-excluded skew", () => {
  // Perfectly balanced OOK/PWM with an inter-packet gap
  const balanced = [350, -1050, 1050, -350, 350, -1050, 1050, -350, -11000];
  const balBias = computeDcBias(balanced, { gapUs: 8800 });
  assert.equal(balBias.percent, 0);
  assert.equal(balBias.skewUs, 0);
  assert.equal(balBias.severity, "balanced");
  assert.equal(balBias.label, "0.0% (balanced)");

  // Receiver stretching marks by +70 us and shrinking spaces by -70 us
  const stretched = [420, -980, 1120, -280, 420, -980, 1120, -280];
  const strBias = computeDcBias(stretched);
  assert.equal(strBias.percent, 10);
  assert.equal(strBias.skewUs, 140);
  assert.equal(strBias.severity, "moderate");
  assert.equal(strBias.label, "+10.0% (marks longer)");

  // Receiver shrinking marks by -140 us and stretching spaces by +140 us
  const shrunk = [210, -1190, 910, -490, 210, -1190, 910, -490];
  const shrBias = computeDcBias(shrunk);
  assert.equal(shrBias.percent, -20);
  assert.equal(shrBias.skewUs, -280);
  assert.equal(shrBias.severity, "high");
  assert.equal(shrBias.label, "-20.0% (marks shorter)");
});

test("analyzePulses analyzes synthetic OOK/PWM capture and encodes valid AAB1 and AAB0 RfRaw", () => {
  const ookPulses = [
    350, -1050, 1050, -350, 350, -1050, 1050, -350, 1050, -350, 350, -1050, 350, -1050, 1050, -350,
  ];
  const res = analyzePulses(ookPulses, {
    meta: { frequency: 433920000, preset: "OOK 650" },
  });

  assert.equal(res.pulseCount, 16);
  assert.equal(res.histograms.pulses.length, 2);
  assert.equal(res.histograms.gaps.length, 2);
  assert.equal(res.histograms.periods.length, 1);
  assert.equal(res.histograms.periods[0].meanUs, 1400);
  assert.equal(res.histograms.periods[0].count, 8);
  assert.equal(res.histograms.timings.length, 2);

  assert.equal(res.dcBias.percent, 0);
  assert.equal(res.modulation.modulation, "OOK/PWM");
  assert.match(res.modulation.summary, /OOK\/PWM/);
  assert.ok(res.modulation.notes.some((n) => /1400 µs/.test(n)));
  assert.ok(res.modulation.notes.some((n) => /433\.92 MHz/.test(n)));

  // Buckets: 0 = 350 (015E), 1 = 1050 (041A)
  // Nibbles: +350(8) -1050(1) = 81, +1050(9) -350(0) = 90 ...
  assert.equal(res.rfraw.aab1Available, true);
  assert.equal(res.rfraw.aab0Available, true);
  assert.equal(res.rfraw.aab1, "AA B1 02 015E 041A 8190819090818190 55");
  // AAB0 length = 2 + 2*2 + 8 = 14 = 0x0E
  assert.equal(res.rfraw.aab0, "AA B0 0E 02 01 015E 041A 8190819090818190 55");
});

test("analyzePulses analyzes synthetic PPM (NEC IR) and Manchester captures", () => {
  const necPulses = [
    9000, -4500, 560, -560, 560, -1690, 560, -560, 560, -1690, 560, -1690, 560, -560, 560, -560,
    560, -1690, 560,
  ];
  const nec = analyzePulses(necPulses, { meta: { frequency: 38000, dutyCycle: 0.33 } });
  assert.equal(nec.modulation.modulation, "PPM");
  assert.equal(nec.histograms.pulses.length, 2); // 560 and 9000
  assert.equal(nec.histograms.gaps.length, 3); // 560, 1690, 4500
  assert.equal(nec.histograms.timings.length, 4); // 560, 1690, 4500, 9000
  assert.equal(nec.rfraw.aab1Available, true);
  assert.equal(nec.rfraw.aab0Available, true);
  assert.match(nec.rfraw.aab1, /^AA B1 04 0230 069A 1194 2328 [0-9A-F]+ 55$/);
  assert.ok(nec.modulation.notes.some((n) => /38 kHz/.test(n)));

  const manchesterBits = "1011001010011100";
  const manchesterPulses = [];
  for (const ch of manchesterBits) {
    const halves = ch === "1" ? [-500, 500] : [500, -500];
    for (const h of halves) {
      if (
        manchesterPulses.length &&
        Math.sign(manchesterPulses[manchesterPulses.length - 1]) === Math.sign(h)
      ) {
        manchesterPulses[manchesterPulses.length - 1] += h;
      } else {
        manchesterPulses.push(h);
      }
    }
  }
  const man = analyzePulses(manchesterPulses);
  assert.equal(man.modulation.modulation, "Manchester");
  assert.equal(man.histograms.timings.length, 2);
  assert.equal(man.dcBias.severity, "balanced");
  assert.equal(man.rfraw.aab1Available, true);
  assert.equal(man.rfraw.aab0Available, true);
});

test("analyzePulses handles edge cases: empty, single-pulse, >8 buckets, >65535 us, and AAB0 length cap", () => {
  // Empty input
  const empty = analyzePulses([]);
  assert.equal(empty.pulseCount, 0);
  assert.deepEqual(empty.histograms.pulses, []);
  assert.deepEqual(empty.histograms.gaps, []);
  assert.deepEqual(empty.histograms.periods, []);
  assert.deepEqual(empty.histograms.timings, []);
  assert.equal(empty.dcBias.percent, null);
  assert.equal(empty.rfraw.aab1Available, false);
  assert.equal(empty.rfraw.aab0Available, false);

  // Single pulse (odd nibble count padded with 0)
  const single = analyzePulses([500]);
  assert.equal(single.pulseCount, 1);
  assert.equal(single.histograms.pulses.length, 1);
  assert.equal(single.histograms.pulses[0].meanUs, 500);
  assert.equal(single.histograms.pulses[0].stdDevUs, 0);
  assert.equal(single.histograms.gaps.length, 0);
  assert.equal(single.histograms.periods.length, 0);
  assert.equal(single.dcBias.percent, null);
  assert.equal(single.rfraw.aab1, "AA B1 01 01F4 80 55");
  assert.equal(single.rfraw.aab0, "AA B0 05 01 01 01F4 80 55");

  // >8 distinct timing buckets -> RfRaw fallback note
  const manyBuckets = [100, -200, 400, -800, 1600, -3200, 6400, -12800, 25600, -50000];
  const overBuckets = analyzePulses(manyBuckets);
  assert.ok(overBuckets.histograms.timings.length > MAX_RFRAW_BUCKETS);
  assert.equal(overBuckets.rfraw.aab1Available, false);
  assert.equal(overBuckets.rfraw.aab0Available, false);
  assert.match(overBuckets.rfraw.note, /8-bucket Portisch RfRaw limit/);

  // >65535 us bucket -> RfRaw fallback note
  const hugeGap = analyzePulses([400, -400, 400, -100000]);
  assert.equal(hugeGap.rfraw.aab1Available, false);
  assert.equal(hugeGap.rfraw.aab0Available, false);
  assert.match(hugeGap.rfraw.note, /65,535 µs/);

  // Exceeds AAB0 255-byte transmit payload, but still within AAB1 cap (600 pulses = 300 data bytes)
  const mediumPulses = [];
  for (let i = 0; i < 300; i++) mediumPulses.push(350, -1050);
  const mediumRes = encodeRfRaw(mediumPulses);
  assert.equal(mediumRes.aab1Available, true);
  assert.equal(mediumRes.aab0Available, false);
  assert.match(mediumRes.aab0Note, new RegExp(`${MAX_RFRAW_AAB0_PAYLOAD_BYTES}-byte`));
});

test("analyzePulses completes quickly on large 200,000-pulse captures without locking up", () => {
  const large = new Array(200_000);
  for (let i = 0; i < large.length; i += 2) {
    large[i] = i % 4 === 0 ? 350 : 1050;
    large[i + 1] = i % 4 === 0 ? -1050 : -350;
  }
  const t0 = performance.now();
  const res = analyzePulses(large);
  const elapsedMs = performance.now() - t0;

  assert.equal(res.pulseCount, 200_000);
  assert.equal(res.histograms.timings.length, 2);
  assert.equal(res.dcBias.percent, 0);
  assert.equal(res.rfraw.aab1Available, false);
  assert.equal(res.rfraw.aab0Available, false);
  assert.match(res.rfraw.note, /exceeds RfRaw export limits/i);
  assert.ok(
    elapsedMs < 1500,
    `expected < 1500 ms for 200k pulses, took ${elapsedMs.toFixed(1)} ms`,
  );
});

test("analyzePulses produces identical output when passed a precomputed detected object", () => {
  const cases = [
    {
      pulses: [
        350, -1050, 1050, -350, 350, -1050, 1050, -350, 1050, -350, 350, -1050, 350, -1050, 1050,
        -350,
      ],
      meta: { frequency: 433920000, preset: "OOK 650" },
    },
    {
      pulses: [
        9000, -4500, 560, -560, 560, -1690, 560, -560, 560, -1690, 560, -1690, 560, -560, 560, -560,
        560, -1690, 560,
      ],
      meta: { frequency: 38000, dutyCycle: 0.33 },
    },
  ];

  for (const { pulses, meta } of cases) {
    const expected = analyzePulses(pulses, { meta });
    const detected = autoDetectPulseSettings(pulses);
    const actual = analyzePulses(pulses, { meta, detected });
    assert.deepEqual(actual, expected);
  }

  // Empty pulses ignore any provided detected object
  const emptyExpected = analyzePulses([]);
  const emptyActual = analyzePulses([], {
    detected: { modulation: "OOK/PWM", shortUs: 350, longUs: 1050, syncUs: 0, gapUs: 0 },
  });
  assert.deepEqual(emptyActual, emptyExpected);
});
