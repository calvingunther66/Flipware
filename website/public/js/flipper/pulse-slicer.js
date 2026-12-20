// Zero-build offline pulse timing estimator, modulation detector, and bitstream slicer
// for Flipper Zero RAW Sub-GHz (.sub, .ask.raw, .psk.raw) and Infrared (.ir) captures.
// SPDX-License-Identifier: GPL-3.0-or-later

import { buildPulseIndex } from "./signal-preview.js";

export const PLOTTER_HANDOFF_KEY = "flipware:pulse-plotter-handoff";
export const MAX_PLOTTER_BYTES = 2 * 1024 * 1024; // 2 MiB local safety limit

export const MODULATIONS = Object.freeze([
  "OOK/PWM",
  "PPM",
  "Manchester",
  "Differential Manchester",
]);

export function hasNulByte(bytes) {
  if (!bytes || !bytes.length) return false;
  for (let i = 0; i < bytes.length; i++) {
    if (bytes[i] === 0) return true;
  }
  return false;
}

function computeStats(values) {
  const n = values.length;
  if (!n) return { count: 0, minUs: 0, maxUs: 0, medianUs: 0 };
  const sorted = Float64Array.from(values).sort();
  const mid = n >> 1;
  const medianUs = n % 2 === 1 ? sorted[mid] : Math.round((sorted[mid - 1] + sorted[mid]) / 2);
  return {
    count: n,
    minUs: Math.round(sorted[0]),
    maxUs: Math.round(sorted[n - 1]),
    medianUs: Math.round(medianUs),
  };
}

// Group sorted positive durations into 1D clusters separated by a relative jump.
function clusterDurations(durations, ratioThreshold = 1.45) {
  if (!durations.length) return [];
  const sorted = Float64Array.from(durations).sort();
  const clusters = [];
  let start = 0;
  for (let i = 1; i <= sorted.length; i++) {
    const isEnd = i === sorted.length;
    const prev = sorted[i - 1];
    const curr = isEnd ? 0 : sorted[i];
    if (isEnd || (prev > 0 && curr / prev > ratioThreshold)) {
      const count = i - start;
      const mid = start + (count >> 1);
      const median = count % 2 === 1 ? sorted[mid] : (sorted[mid - 1] + sorted[mid]) / 2;
      clusters.push({
        median: Math.round(median),
        min: Math.round(sorted[start]),
        max: Math.round(sorted[i - 1]),
        count,
      });
      start = i;
    }
  }
  return clusters;
}

// Merge clusters whose medians are still close (handles noisy jitter bridges).
function mergeCloseClusters(clusters, maxRatio = 1.45) {
  if (clusters.length <= 1) return clusters;
  const merged = [{ ...clusters[0] }];
  for (let i = 1; i < clusters.length; i++) {
    const prev = merged[merged.length - 1];
    const curr = clusters[i];
    if (prev.median > 0 && curr.median / prev.median <= maxRatio) {
      const total = prev.count + curr.count;
      prev.median = Math.round((prev.median * prev.count + curr.median * curr.count) / total);
      prev.min = Math.min(prev.min, curr.min);
      prev.max = Math.max(prev.max, curr.max);
      prev.count = total;
    } else {
      merged.push({ ...curr });
    }
  }
  return merged;
}

export function estimateTimings(pulses) {
  if (!Array.isArray(pulses) || pulses.length === 0) {
    return { shortUs: 0, longUs: 0, syncUs: 0, gapUs: 0 };
  }

  const marks = [];
  const spaces = [];
  const allAbs = [];
  for (let i = 0; i < pulses.length; i++) {
    const p = pulses[i];
    if (!Number.isFinite(p) || p === 0) continue;
    const d = Math.abs(p);
    allAbs.push(d);
    if (p > 0) marks.push(d);
    else spaces.push(d);
  }
  if (!allAbs.length) {
    return { shortUs: 0, longUs: 0, syncUs: 0, gapUs: 0 };
  }

  const clusters = mergeCloseClusters(clusterDurations(allAbs, 1.45), 1.45);
  const totalCount = allAbs.length;

  // Data clusters are the dominant clusters (at least 5% of pulses, or top 2 by count).
  const byCount = [...clusters].sort((a, b) => b.count - a.count);
  let dominant = clusters.filter((c) => c.count >= Math.max(2, totalCount * 0.05));
  if (dominant.length === 0) dominant = byCount.slice(0, 2);
  dominant.sort((a, b) => a.median - b.median);

  // Pick shortUs and longUs from the lowest significant clusters.
  let shortUs = dominant[0].median;
  let longUs = shortUs * 2;
  if (dominant.length >= 2) {
    // Prefer a pair with ratio in [1.45, 5.0] from the bottom clusters
    let foundPair = false;
    for (let i = 0; i < dominant.length - 1 && !foundPair; i++) {
      for (let j = i + 1; j < dominant.length; j++) {
        const ratio = dominant[j].median / Math.max(1, dominant[i].median);
        if (ratio >= 1.45 && ratio <= 5.0) {
          shortUs = dominant[i].median;
          longUs = dominant[j].median;
          foundPair = true;
          break;
        }
      }
    }
    if (!foundPair) {
      shortUs = dominant[0].median;
      longUs = Math.round(shortUs * 2);
    }
  } else {
    shortUs = dominant[0].median;
    longUs = Math.round(shortUs * 2);
  }

  // Detect Gap: long negative (space) pulses clearly larger than data pulses.
  let gapUs = 0;
  const gapFloor = Math.max(longUs * 2.5, shortUs * 5, 2000);
  const longSpaces = spaces.filter((d) => d >= gapFloor);
  if (longSpaces.length > 0) {
    let minGap = longSpaces[0];
    for (let i = 1; i < longSpaces.length; i++) {
      if (longSpaces[i] < minGap) minGap = longSpaces[i];
    }
    // Use 80% of the minimum detected gap so slight jitter still splits packets.
    gapUs = Math.round(minGap * 0.8);
  }

  // Detect Sync: long positive (mark) pulses clearly larger than data pulses.
  let syncUs = 0;
  const syncFloor = Math.max(longUs * 1.8, shortUs * 3.5);
  const longMarks = marks.filter((d) => d >= syncFloor);
  if (longMarks.length > 0 && longMarks.length <= Math.max(4, Math.floor(marks.length * 0.25))) {
    let minSync = longMarks[0];
    for (let i = 1; i < longMarks.length; i++) {
      if (longMarks[i] < minSync) minSync = longMarks[i];
    }
    syncUs = Math.round(minSync * 0.85);
  }

  return {
    shortUs: Math.max(1, Math.round(shortUs)),
    longUs: Math.max(1, Math.round(longUs)),
    syncUs: Math.max(0, Math.round(syncUs)),
    gapUs: Math.max(0, Math.round(gapUs)),
  };
}

export function detectModulation(pulses, timings = null) {
  if (!Array.isArray(pulses) || pulses.length < 4) return "OOK/PWM";
  const t = timings || estimateTimings(pulses);
  const shortUs = Math.max(1, t.shortUs || 1);
  const longUs = Math.max(shortUs + 1, t.longUs || shortUs * 2);
  const midUs = (shortUs + longUs) / 2;
  const maxDataUs = longUs * 1.75;

  let markShort = 0;
  let markLong = 0;
  let spaceShort = 0;
  let spaceLong = 0;

  let complementaryPairs = 0;
  let shortShortPairs = 0;
  let totalPairs = 0;

  for (let i = 0; i < pulses.length; i++) {
    const p = pulses[i];
    const d = Math.abs(p);
    if (d > maxDataUs) continue;
    if (t.gapUs > 0 && p < 0 && d >= t.gapUs) continue;
    if (t.syncUs > 0 && p > 0 && d >= t.syncUs) continue;

    if (p > 0) {
      if (d < midUs) markShort++;
      else markLong++;
    } else {
      if (d < midUs) spaceShort++;
      else spaceLong++;
    }

    if (i + 1 < pulses.length && p > 0 && pulses[i + 1] < 0) {
      const nextD = Math.abs(pulses[i + 1]);
      if (nextD <= maxDataUs && !(t.gapUs > 0 && nextD >= t.gapUs)) {
        const mLong = d >= midUs;
        const sLong = nextD >= midUs;
        totalPairs++;
        if (mLong !== sLong) complementaryPairs++;
        else if (!mLong && !sLong) shortShortPairs++;
      }
    }
  }

  const totalMarks = markShort + markLong;
  const totalSpaces = spaceShort + spaceLong;
  if (totalMarks === 0 || totalSpaces === 0) return "OOK/PWM";

  const markShortRatio = markShort / totalMarks;
  const spaceShortRatio = spaceShort / totalSpaces;
  const spaceLongRatio = spaceLong / totalSpaces;

  // PPM: marks are overwhelmingly uniform short pulses while spaces are bimodal.
  if (markShortRatio >= 0.82 && spaceShortRatio >= 0.1 && spaceLongRatio >= 0.1) {
    return "PPM";
  }

  // OOK/PWM vs Manchester: both marks and spaces have short & long durations.
  const ratio = longUs / shortUs;
  if (totalPairs >= 4) {
    const compRatio = complementaryPairs / totalPairs;
    const ssRatio = shortShortPairs / totalPairs;
    // Manchester has ~2:1 timing ratio and frequent consecutive short-short pairs
    // (which complementary PWM does not have).
    if (ratio >= 1.65 && ratio <= 2.35 && ssRatio >= 0.2 && compRatio < 0.75) {
      return "Manchester";
    }
    if (compRatio >= 0.7) {
      return "OOK/PWM";
    }
  }

  return "OOK/PWM";
}

export function autoDetectPulseSettings(pulses) {
  const timings = estimateTimings(pulses);
  const modulation = detectModulation(pulses, timings);
  return {
    modulation,
    ...timings,
  };
}

export function bitsToHex(bits) {
  if (!bits || typeof bits !== "string" || !bits.length) return "";
  const clean = bits.replace(/[^01]/g, "");
  if (!clean.length) return "";
  const padLen = (4 - (clean.length % 4)) % 4;
  const padded = clean + "0".repeat(padLen);
  let hex = "";
  for (let i = 0; i < padded.length; i += 4) {
    hex += parseInt(padded.slice(i, i + 4), 2)
      .toString(16)
      .toUpperCase();
  }
  // Group into bytes (2 hex chars) separated by spaces for readability
  const bytes = [];
  for (let i = 0; i < hex.length; i += 2) {
    bytes.push(hex.slice(i, i + 2));
  }
  return bytes.join(" ");
}

function decodeOokPwm(pulses, startIdx, endIdx, index, midUs) {
  const bitSpans = [];
  let bits = "";
  let i = startIdx;
  while (i <= endIdx) {
    if (pulses[i] <= 0) {
      i++;
      continue;
    }
    const mark = pulses[i];
    const hasSpace = i + 1 <= endIdx && pulses[i + 1] < 0;
    const space = hasSpace ? Math.abs(pulses[i + 1]) : 0;
    const mLong = mark >= midUs;
    const sLong = hasSpace ? space >= midUs : !mLong;

    let bit;
    if (!mLong && sLong) bit = "0";
    else if (mLong && !sLong) bit = "1";
    else bit = mLong ? "1" : "0";

    const pulseEndIdx = hasSpace ? i + 1 : i;
    bits += bit;
    bitSpans.push({
      bit,
      startUs: index.starts[i],
      endUs: index.ends[pulseEndIdx],
      pulseStartIdx: i,
      pulseEndIdx,
    });
    i = pulseEndIdx + 1;
  }
  return { bits, bitSpans };
}

function decodePpm(pulses, startIdx, endIdx, index, midUs) {
  const bitSpans = [];
  let bits = "";
  let i = startIdx;
  while (i <= endIdx) {
    if (pulses[i] <= 0) {
      i++;
      continue;
    }
    if (i + 1 > endIdx || pulses[i + 1] >= 0) {
      // Trailing stop mark without a following space
      break;
    }
    const space = Math.abs(pulses[i + 1]);
    const bit = space >= midUs ? "1" : "0";
    bits += bit;
    bitSpans.push({
      bit,
      startUs: index.starts[i],
      endUs: index.ends[i + 1],
      pulseStartIdx: i,
      pulseEndIdx: i + 1,
    });
    i += 2;
  }
  return { bits, bitSpans };
}

function decodeManchester(pulses, startIdx, endIdx, index, midUs) {
  // Expand each pulse into 1 or 2 half-bit symbols with microsecond spans
  const halves = [];
  for (let i = startIdx; i <= endIdx; i++) {
    const level = pulses[i] > 0 ? 1 : 0;
    const dur = Math.abs(pulses[i]);
    const pStart = index.starts[i];
    const pEnd = index.ends[i];
    if (dur >= midUs) {
      const pMid = (pStart + pEnd) / 2;
      halves.push({ level, startUs: pStart, endUs: pMid, pulseIdx: i });
      halves.push({ level, startUs: pMid, endUs: pEnd, pulseIdx: i });
    } else {
      halves.push({ level, startUs: pStart, endUs: pEnd, pulseIdx: i });
    }
  }

  const bitSpans = [];
  let bits = "";
  let h = 0;
  while (h + 1 < halves.length) {
    const a = halves[h];
    const b = halves[h + 1];
    if (a.level === b.level) {
      // Phase slip; advance by one half-bit to resync
      h += 1;
      continue;
    }
    const bit = a.level === 0 && b.level === 1 ? "1" : "0";
    bits += bit;
    bitSpans.push({
      bit,
      startUs: a.startUs,
      endUs: b.endUs,
      pulseStartIdx: a.pulseIdx,
      pulseEndIdx: b.pulseIdx,
    });
    h += 2;
  }
  return { bits, bitSpans };
}

function decodeDifferentialManchester(pulses, startIdx, endIdx, index, midUs) {
  // Biphase / Differential Manchester:
  // A 2T pulse (no mid-bit transition) decodes as '0';
  // Two consecutive 1T pulses (mid-bit transition) decode as '1'.
  const bitSpans = [];
  let bits = "";
  let i = startIdx;
  while (i <= endIdx) {
    const d = Math.abs(pulses[i]);
    if (d >= midUs) {
      bits += "0";
      bitSpans.push({
        bit: "0",
        startUs: index.starts[i],
        endUs: index.ends[i],
        pulseStartIdx: i,
        pulseEndIdx: i,
      });
      i += 1;
    } else if (i + 1 <= endIdx && Math.abs(pulses[i + 1]) < midUs) {
      bits += "1";
      bitSpans.push({
        bit: "1",
        startUs: index.starts[i],
        endUs: index.ends[i + 1],
        pulseStartIdx: i,
        pulseEndIdx: i + 1,
      });
      i += 2;
    } else {
      // Unpaired short pulse at boundary
      i += 1;
    }
  }
  return { bits, bitSpans };
}

export function slicePulses(pulses, options = {}) {
  const safePulses = Array.isArray(pulses) ? pulses : [];
  const marks = [];
  const spaces = [];
  for (let i = 0; i < safePulses.length; i++) {
    const p = safePulses[i];
    if (p > 0) marks.push(p);
    else if (p < 0) spaces.push(-p);
  }
  const index = buildPulseIndex(safePulses);
  const markStats = computeStats(marks);
  const spaceStats = computeStats(spaces);

  const modulation = MODULATIONS.includes(options.modulation) ? options.modulation : "OOK/PWM";
  const rawShort = Number(options.shortUs);
  const rawLong = Number(options.longUs);
  const rawSync = Number(options.syncUs);
  const rawGap = Number(options.gapUs);

  let shortUs = Number.isFinite(rawShort) && rawShort > 0 ? Math.round(rawShort) : 0;
  let longUs = Number.isFinite(rawLong) && rawLong > 0 ? Math.round(rawLong) : 0;
  const syncUs = Number.isFinite(rawSync) && rawSync > 0 ? Math.round(rawSync) : 0;
  const gapUs = Number.isFinite(rawGap) && rawGap > 0 ? Math.round(rawGap) : 0;

  if (shortUs > 0 && longUs === 0) longUs = shortUs * 2;
  if (longUs > 0 && shortUs === 0) shortUs = Math.max(1, Math.round(longUs / 2));
  if (shortUs > longUs) {
    const tmp = shortUs;
    shortUs = longUs;
    longUs = tmp;
  }

  const emptyResult = {
    modulation,
    timings: { shortUs, longUs, syncUs, gapUs },
    packets: [],
    binary: "",
    hex: "",
    totalBits: 0,
    summary: {
      pulseCount: safePulses.length,
      totalDurationUs: Math.round(index.totalUs),
      packetCount: 0,
      totalBits: 0,
      markMinUs: markStats.minUs,
      markMaxUs: markStats.maxUs,
      markMedianUs: markStats.medianUs,
      markCount: markStats.count,
      spaceMinUs: spaceStats.minUs,
      spaceMaxUs: spaceStats.maxUs,
      spaceMedianUs: spaceStats.medianUs,
      spaceCount: spaceStats.count,
    },
    overlay: {
      bitSpans: [],
      packetBoundariesUs: [],
      gapSpans: [],
    },
  };

  if (!safePulses.length || shortUs <= 0 || longUs <= 0) {
    return emptyResult;
  }

  const midUs = (shortUs + longUs) / 2;

  // Segment pulses into packets using gapUs (negative pulses >= gapUs)
  const segments = [];
  const gapSpans = [];
  let segStart = 0;
  for (let i = 0; i < safePulses.length; i++) {
    const p = safePulses[i];
    if (gapUs > 0 && p < 0 && -p >= gapUs) {
      if (i > segStart) segments.push({ startIdx: segStart, endIdx: i - 1 });
      gapSpans.push({ startUs: index.starts[i], endUs: index.ends[i], pulseIdx: i });
      segStart = i + 1;
    }
  }
  if (segStart < safePulses.length) {
    segments.push({ startIdx: segStart, endIdx: safePulses.length - 1 });
  }

  const packets = [];
  const allBitSpans = [];
  const packetBoundariesUs = [];

  for (const seg of segments) {
    let dataStart = seg.startIdx;
    // Skip leading sync pulse(s) if syncUs is configured
    if (syncUs > 0) {
      while (dataStart <= seg.endIdx && Math.abs(safePulses[dataStart]) >= syncUs) {
        dataStart++;
        // If a sync mark is followed by a long sync space (> 1.5x longUs), skip it too (e.g., NEC 9000/-4500)
        if (
          dataStart <= seg.endIdx &&
          safePulses[dataStart] < 0 &&
          Math.abs(safePulses[dataStart]) > longUs * 1.5
        ) {
          dataStart++;
        }
      }
    }
    if (dataStart > seg.endIdx) continue;

    let decoded;
    if (modulation === "PPM") {
      decoded = decodePpm(safePulses, dataStart, seg.endIdx, index, midUs);
    } else if (modulation === "Manchester") {
      decoded = decodeManchester(safePulses, dataStart, seg.endIdx, index, midUs);
    } else if (modulation === "Differential Manchester") {
      decoded = decodeDifferentialManchester(safePulses, dataStart, seg.endIdx, index, midUs);
    } else {
      decoded = decodeOokPwm(safePulses, dataStart, seg.endIdx, index, midUs);
    }

    if (!decoded.bits.length) continue;

    const hex = bitsToHex(decoded.bits);
    const packetStartUs = index.starts[seg.startIdx];
    const packetEndUs = index.ends[seg.endIdx];
    packets.push({
      index: packets.length,
      bits: decoded.bits,
      hex,
      bitCount: decoded.bits.length,
      startUs: packetStartUs,
      endUs: packetEndUs,
      pulseStartIdx: seg.startIdx,
      pulseEndIdx: seg.endIdx,
      bitSpans: decoded.bitSpans,
    });
    if (packets.length > 1) {
      packetBoundariesUs.push(packetStartUs);
    }
    for (let b = 0; b < decoded.bitSpans.length; b++) {
      allBitSpans.push(decoded.bitSpans[b]);
    }
  }

  const totalBits = packets.reduce((sum, pkt) => sum + pkt.bitCount, 0);

  return {
    modulation,
    timings: { shortUs, longUs, syncUs, gapUs },
    packets,
    binary: packets.map((p) => p.bits).join("\n"),
    hex: packets.map((p) => p.hex).join("\n"),
    totalBits,
    summary: {
      ...emptyResult.summary,
      packetCount: packets.length,
      totalBits,
    },
    overlay: {
      bitSpans: allBitSpans,
      packetBoundariesUs,
      gapSpans,
    },
  };
}
