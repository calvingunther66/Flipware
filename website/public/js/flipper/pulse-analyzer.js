// Zero-build offline signal timing analyzer and Portisch RfRaw (AAB1/AAB0) encoder
// for Flipper Zero RAW Sub-GHz (.sub, .ask.raw, .psk.raw) and Infrared (.ir) captures.
// SPDX-License-Identifier: GPL-3.0-or-later

import { autoDetectPulseSettings } from "./pulse-slicer.js";

export const MAX_RFRAW_BUCKETS = 8;
export const MAX_RFRAW_BUCKET_US = 65535;
export const MAX_RFRAW_AAB0_PAYLOAD_BYTES = 255;
export const MAX_RFRAW_AAB1_DATA_BYTES = 512;

function round1(value) {
  return Math.round(value * 10) / 10;
}

function toHexByte(n) {
  return (n & 0xff).toString(16).toUpperCase().padStart(2, "0");
}

function toHexWord(n) {
  return (n & 0xffff).toString(16).toUpperCase().padStart(4, "0");
}

/**
 * Group positive microsecond durations into tolerance bins.
 * Returns bins sorted by ascending meanUs with count, meanUs, stdDevUs, minUs, maxUs, and share (%).
 */
export function clusterTimingBins(durations, { toleranceRatio = 0.2, minToleranceUs = 20 } = {}) {
  if (!Array.isArray(durations) || durations.length === 0) return [];

  const valid = [];
  for (let i = 0; i < durations.length; i++) {
    const d = durations[i];
    if (Number.isFinite(d) && d > 0) valid.push(d);
  }
  if (!valid.length) return [];

  const sorted = Float64Array.from(valid).sort();
  const totalCount = sorted.length;
  const bins = [];

  let count = 1;
  let mean = sorted[0];
  let m2 = 0;
  let min = sorted[0];
  let max = sorted[0];
  let prev = sorted[0];

  const flush = () => {
    const variance = count > 0 ? m2 / count : 0;
    bins.push({
      count,
      meanUs: round1(mean),
      stdDevUs: round1(Math.sqrt(Math.max(0, variance))),
      minUs: Math.round(min),
      maxUs: Math.round(max),
      share: round1((count / totalCount) * 100),
    });
  };

  for (let i = 1; i < totalCount; i++) {
    const v = sorted[i];
    const meanTol = Math.max(mean * toleranceRatio, minToleranceUs);
    const stepTol = Math.max(prev * toleranceRatio, minToleranceUs);
    if (v - mean <= meanTol && v - prev <= stepTol) {
      count += 1;
      const delta = v - mean;
      mean += delta / count;
      const delta2 = v - mean;
      m2 += delta * delta2;
      if (v > max) max = v;
    } else {
      flush();
      count = 1;
      mean = v;
      m2 = 0;
      min = v;
      max = v;
    }
    prev = v;
  }
  flush();

  return bins;
}

/**
 * Compute DC bias as pulse-to-gap skew percentage:
 *   ((markMean - spaceMean) / (markMean + spaceMean)) * 100
 * Positive values indicate stretched marks; negative values indicate shrunk marks.
 * Inter-packet gaps (>= gapUs) are excluded from space mean when data spaces remain.
 */
export function computeDcBias(pulses, { gapUs = 0 } = {}) {
  const empty = {
    percent: null,
    markMeanUs: 0,
    spaceMeanUs: 0,
    skewUs: 0,
    label: "—",
    severity: "none",
  };
  if (!Array.isArray(pulses) || pulses.length === 0) return empty;

  let markSum = 0;
  let markCount = 0;
  let allSpaceSum = 0;
  let allSpaceCount = 0;
  let dataSpaceSum = 0;
  let dataSpaceCount = 0;

  for (let i = 0; i < pulses.length; i++) {
    const p = pulses[i];
    if (!Number.isFinite(p) || p === 0) continue;
    if (p > 0) {
      markSum += p;
      markCount += 1;
    } else {
      const s = -p;
      allSpaceSum += s;
      allSpaceCount += 1;
      if (gapUs <= 0 || s < gapUs) {
        dataSpaceSum += s;
        dataSpaceCount += 1;
      }
    }
  }

  if (markCount === 0 || allSpaceCount === 0) return empty;

  const markMean = markSum / markCount;
  const spaceMean =
    dataSpaceCount > 0 ? dataSpaceSum / dataSpaceCount : allSpaceSum / allSpaceCount;
  const denom = markMean + spaceMean;
  if (denom <= 0) return empty;

  const rawPercent = ((markMean - spaceMean) / denom) * 100;
  const percent = round1(rawPercent);
  const absPercent = Math.abs(percent);
  const skewUs = Math.round(markMean - spaceMean);

  let severity = "balanced";
  let direction = "balanced";
  if (absPercent > 15) {
    severity = "high";
    direction = percent > 0 ? "marks longer" : "marks shorter";
  } else if (absPercent > 5) {
    severity = "moderate";
    direction = percent > 0 ? "marks longer" : "marks shorter";
  }

  const sign = percent > 0 ? "+" : "";
  const label = `${sign}${percent.toFixed(1)}% (${direction})`;

  return {
    percent,
    markMeanUs: round1(markMean),
    spaceMeanUs: round1(spaceMean),
    skewUs,
    label,
    severity,
  };
}

/**
 * Build a human-readable modulation and coding breakdown from detected parameters,
 * clustered histograms, and optional capture metadata.
 */
export function buildModulationBreakdown(pulses, histograms, detected, meta = null) {
  if (!Array.isArray(pulses) || pulses.length === 0) {
    return {
      modulation: "",
      shortUs: 0,
      longUs: 0,
      syncUs: 0,
      gapUs: 0,
      summary: "Load a capture with raw pulses to inspect modulation diagnostics.",
      notes: [],
    };
  }

  const det = detected || autoDetectPulseSettings(pulses);
  const { modulation, shortUs, longUs, syncUs, gapUs } = det;
  const notes = [];

  const pulseBins = histograms.pulses || [];
  const gapBins = histograms.gaps || [];
  const periodBins = histograms.periods || [];

  const ratio = shortUs > 0 && longUs > 0 ? round1(longUs / shortUs) : 0;

  if (modulation === "OOK/PWM") {
    const dominantPeriod = periodBins.reduce(
      (best, bin) => (!best || bin.count > best.count ? bin : best),
      null,
    );
    notes.push(
      dominantPeriod
        ? `Bimodal marks and spaces (~${shortUs} µs / ~${longUs} µs, ${ratio}x) with dominant ~${Math.round(dominantPeriod.meanUs)} µs period fit OOK/PWM.`
        : `Bimodal marks and spaces (~${shortUs} µs / ~${longUs} µs, ${ratio}x) fit OOK/PWM.`,
    );
  } else if (modulation === "PPM") {
    notes.push(
      `Consistent mark width (~${shortUs} µs) with variable space widths (~${shortUs} µs / ~${longUs} µs) fit PPM.`,
    );
  } else if (modulation === "Manchester" || modulation === "Differential Manchester") {
    notes.push(
      `~1:2 pulse-width ratio (~${shortUs} µs / ~${longUs} µs) across marks and spaces fits ${modulation}.`,
    );
  } else {
    notes.push(
      `Estimated ${modulation} coding with short ~${shortUs} µs and long ~${longUs} µs (${pulseBins.length} mark bins, ${gapBins.length} gap bins).`,
    );
  }

  if (syncUs > 0 && gapUs > 0) {
    notes.push(`Sync preamble threshold ~${syncUs} µs; inter-packet gap threshold ~${gapUs} µs.`);
  } else if (syncUs > 0) {
    notes.push(`Sync preamble threshold ~${syncUs} µs; no inter-packet gap detected.`);
  } else if (gapUs > 0) {
    notes.push(`Inter-packet gap threshold ~${gapUs} µs; no sync preamble detected.`);
  } else {
    notes.push("No separate sync preamble or inter-packet gap detected.");
  }

  if (meta && typeof meta === "object") {
    const carrierParts = [];
    if (Number.isFinite(meta.frequency) && meta.frequency > 0) {
      if (meta.frequency >= 1_000_000) {
        carrierParts.push(`${(meta.frequency / 1_000_000).toFixed(2)} MHz`);
      } else if (meta.frequency >= 1000) {
        carrierParts.push(`${round1(meta.frequency / 1000)} kHz`);
      } else {
        carrierParts.push(`${Math.round(meta.frequency)} Hz`);
      }
    }
    if (typeof meta.preset === "string" && meta.preset) {
      carrierParts.push(meta.preset);
    }
    if (Number.isFinite(meta.dutyCycle) && meta.dutyCycle > 0) {
      carrierParts.push(`${Math.round(meta.dutyCycle * 100)}% duty`);
    }
    if (carrierParts.length) {
      notes.push(`Carrier metadata: ${carrierParts.join(" · ")}.`);
    }
  }

  const timingSummaryParts = [`Short ${shortUs} µs`, `Long ${longUs} µs`];
  if (syncUs > 0) timingSummaryParts.push(`Sync ${syncUs} µs`);
  if (gapUs > 0) timingSummaryParts.push(`Gap ${gapUs} µs`);

  return {
    modulation,
    shortUs,
    longUs,
    syncUs,
    gapUs,
    summary: `${modulation} · ${timingSummaryParts.join(" · ")}`,
    notes,
  };
}

/**
 * Encode Portisch RfRaw AAB1 (receive) and AAB0 (transmit) payloads from clustered timing buckets.
 * Bucket values are 16-bit unsigned big-endian microsecond durations (max 8 buckets, max 65535 µs).
 * Each pulse is encoded as a 4-bit nibble: bit 3 = polarity (1 = mark/high, 0 = space/low),
 * bits 2..0 = closest bucket index (0..7).
 */
export function encodeRfRaw(pulses, timingBins, { repeats = 1 } = {}) {
  const unavailable = (note) => ({
    buckets: [],
    aab1: "",
    aab0: "",
    aab1Available: false,
    aab0Available: false,
    note,
    aab1Note: note,
    aab0Note: note,
  });

  if (!Array.isArray(pulses) || pulses.length === 0) {
    return unavailable("No pulses available to encode as RfRaw.");
  }

  const validPulses = [];
  for (let i = 0; i < pulses.length; i++) {
    const p = pulses[i];
    if (Number.isFinite(p) && p !== 0) validPulses.push(p);
  }
  if (!validPulses.length) {
    return unavailable("No valid non-zero pulses available to encode as RfRaw.");
  }

  const bins = Array.isArray(timingBins)
    ? timingBins
    : clusterTimingBins(validPulses.map(Math.abs));
  if (!bins.length) {
    return unavailable("No timing buckets available to encode as RfRaw.");
  }

  if (bins.length > MAX_RFRAW_BUCKETS) {
    return unavailable(
      `Capture requires ${bins.length} timing buckets, exceeding the ${MAX_RFRAW_BUCKETS}-bucket Portisch RfRaw limit.`,
    );
  }

  const buckets = [];
  for (let i = 0; i < bins.length; i++) {
    const us = Math.round(bins[i].meanUs);
    if (us <= 0 || us > MAX_RFRAW_BUCKET_US) {
      return unavailable(
        `Timing bucket (${us} µs) exceeds the ${MAX_RFRAW_BUCKET_US.toLocaleString("en-US")} µs 16-bit Portisch RfRaw limit.`,
      );
    }
    buckets.push(us);
  }

  const bucketCount = buckets.length;
  const dataByteCount = Math.ceil(validPulses.length / 2);
  const maxAab0DataBytes = MAX_RFRAW_AAB0_PAYLOAD_BYTES - 2 - bucketCount * 2;
  const canEncodeAab1 = dataByteCount <= MAX_RFRAW_AAB1_DATA_BYTES;
  const canEncodeAab0 = dataByteCount <= maxAab0DataBytes;

  if (!canEncodeAab1 && !canEncodeAab0) {
    return unavailable(
      `Capture length (${validPulses.length} pulses, ${dataByteCount} data bytes) exceeds RfRaw export limits (max ${maxAab0DataBytes * 2} pulses for AAB0, ${MAX_RFRAW_AAB1_DATA_BYTES * 2} pulses for AAB1).`,
    );
  }

  // Map each pulse to nearest bucket nibble: high nibble bit 0x8 = mark, 0x0 = space.
  const dataHexParts = [];
  for (let i = 0; i < validPulses.length; i += 2) {
    const hiNibble = pulseToRfRawNibble(validPulses[i], buckets);
    const loNibble =
      i + 1 < validPulses.length ? pulseToRfRawNibble(validPulses[i + 1], buckets) : 0;
    dataHexParts.push(toHexByte((hiNibble << 4) | loNibble));
  }
  const dataHex = dataHexParts.join("");
  const bucketsHex = buckets.map(toHexWord).join(" ");
  const bucketCountHex = toHexByte(bucketCount);
  const safeRepeats = Math.max(1, Math.min(255, Math.round(Number(repeats) || 1)));

  const aab1 = canEncodeAab1 ? `AA B1 ${bucketCountHex} ${bucketsHex} ${dataHex} 55` : "";
  const aab1Note = canEncodeAab1
    ? ""
    : `Capture length (${validPulses.length} pulses) exceeds the ${MAX_RFRAW_AAB1_DATA_BYTES * 2}-pulse AAB1 export cap.`;

  let aab0 = "";
  let aab0Note = "";
  if (canEncodeAab0) {
    const payloadLength = 2 + bucketCount * 2 + dataByteCount;
    aab0 = `AA B0 ${toHexByte(payloadLength)} ${bucketCountHex} ${toHexByte(safeRepeats)} ${bucketsHex} ${dataHex} 55`;
  } else {
    aab0Note = `Capture length (${validPulses.length} pulses, ${dataByteCount} data bytes) exceeds the ${MAX_RFRAW_AAB0_PAYLOAD_BYTES}-byte Portisch AAB0 transmit limit (max ${maxAab0DataBytes * 2} pulses for ${bucketCount} buckets).`;
  }

  return {
    buckets,
    aab1,
    aab0,
    aab1Available: canEncodeAab1,
    aab0Available: canEncodeAab0,
    note: aab0Note || aab1Note,
    aab1Note,
    aab0Note,
  };
}

function pulseToRfRawNibble(pulse, buckets) {
  const dur = Math.abs(pulse);
  let bestIdx = 0;
  let bestDiff = Math.abs(dur - buckets[0]);
  for (let i = 1; i < buckets.length; i++) {
    const diff = Math.abs(dur - buckets[i]);
    if (diff < bestDiff) {
      bestDiff = diff;
      bestIdx = i;
    }
  }
  return (pulse > 0 ? 0x8 : 0x0) | (bestIdx & 0x7);
}

/**
 * Analyze raw signed pulse durations (µs, positive = mark, negative = space).
 * Returns tolerance-binned histograms for pulses, gaps, periods, and all timings,
 * plus DC bias skew, modulation breakdown, and Portisch RfRaw AAB1/AAB0 payloads.
 */
export function analyzePulses(
  pulses,
  { toleranceRatio = 0.2, minToleranceUs = 20, meta = null, detected = null } = {},
) {
  const safePulses = [];
  if (Array.isArray(pulses)) {
    for (let i = 0; i < pulses.length; i++) {
      const p = pulses[i];
      if (Number.isFinite(p) && p !== 0) safePulses.push(p);
    }
  }

  const marks = [];
  const spaces = [];
  const periods = [];
  const allTimings = [];

  for (let i = 0; i < safePulses.length; i++) {
    const p = safePulses[i];
    const abs = Math.abs(p);
    allTimings.push(abs);
    if (p > 0) {
      marks.push(p);
      if (i + 1 < safePulses.length && safePulses[i + 1] < 0) {
        periods.push(p + Math.abs(safePulses[i + 1]));
      }
    } else {
      spaces.push(abs);
    }
  }

  const binOpts = { toleranceRatio, minToleranceUs };
  const histograms = {
    pulses: clusterTimingBins(marks, binOpts),
    gaps: clusterTimingBins(spaces, binOpts),
    periods: clusterTimingBins(periods, binOpts),
    timings: clusterTimingBins(allTimings, binOpts),
  };

  const resolvedDetected = safePulses.length
    ? detected || autoDetectPulseSettings(safePulses)
    : null;
  const dcBias = computeDcBias(safePulses, {
    gapUs: resolvedDetected ? resolvedDetected.gapUs : 0,
  });
  const modulation = buildModulationBreakdown(safePulses, histograms, resolvedDetected, meta);
  const rfraw = encodeRfRaw(safePulses, histograms.timings);

  return {
    pulseCount: safePulses.length,
    histograms,
    dcBias,
    modulation,
    rfraw,
  };
}
