// Zero-build offline pulse timing estimator, modulation detector, and bitstream slicer
// for Flipper Zero RAW Sub-GHz (.sub, .ask.raw, .psk.raw) and Infrared (.ir) captures.
// SPDX-License-Identifier: GPL-3.0-or-later

import { buildPulseIndex } from "./signal-preview.js";

export const PLOTTER_HANDOFF_KEY = "flipware:pulse-plotter-handoff";
export const MAX_PLOTTER_BYTES = 2 * 1024 * 1024; // 2 MiB local safety limit
const MAX_RUN_BITS = 1024;
const DETECT_SAMPLE_LIMIT = 2048;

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

  // Detect Sync: long positive (mark) pulses clearly larger than data pulses
  // that appear at packet boundaries (index 0 or right after a gap space),
  // avoiding misclassification of 4T+ data runs inside PCM/NRZI packets.
  let syncUs = 0;
  const syncFloor = Math.max(longUs * 1.8, shortUs * 3.5);
  const longMarks = [];
  const boundaryLongMarks = [];
  for (let i = 0; i < pulses.length; i++) {
    const p = pulses[i];
    if (!Number.isFinite(p) || p <= 0 || p < syncFloor) continue;
    longMarks.push(p);
    const prev = i > 0 ? pulses[i - 1] : 0;
    const isBoundary = i === 0 || (prev < 0 && -prev >= gapFloor);
    if (isBoundary) boundaryLongMarks.push(p);
  }
  const hasClockLadder =
    dominant.length >= 3 &&
    Math.abs(dominant[1].median / Math.max(1, dominant[0].median) - 2) <= 0.35 &&
    Math.abs(dominant[2].median / Math.max(1, dominant[0].median) - 3) <= 0.45;
  if (
    boundaryLongMarks.length > 0 &&
    boundaryLongMarks.length >= longMarks.length * 0.5 &&
    longMarks.length <= Math.max(4, Math.floor(marks.length * 0.25))
  ) {
    let minSync = boundaryLongMarks[0];
    for (let i = 1; i < boundaryLongMarks.length; i++) {
      if (boundaryLongMarks[i] < minSync) minSync = boundaryLongMarks[i];
    }
    if (!hasClockLadder || minSync >= shortUs * 4.5) {
      syncUs = Math.round(minSync * 0.85);
    }
  }

  return {
    shortUs: Math.max(1, Math.round(shortUs)),
    longUs: Math.max(1, Math.round(longUs)),
    syncUs: Math.max(0, Math.round(syncUs)),
    gapUs: Math.max(0, Math.round(gapUs)),
  };
}

function evaluateManchesterValidity(dataPulses, midUs) {
  const halves = [];
  const limit = Math.min(dataPulses.length, DETECT_SAMPLE_LIMIT);
  for (let i = 0; i < limit; i++) {
    const p = dataPulses[i];
    const level = p > 0 ? 1 : 0;
    const d = Math.abs(p);
    halves.push(level);
    if (d >= midUs) halves.push(level);
  }
  if (halves.length < 4) return 0;
  let valid = 0;
  let total = 0;
  for (let h = 0; h + 1 < halves.length; h += 2) {
    total++;
    if (halves[h] !== halves[h + 1]) valid++;
  }
  return total > 0 ? valid / total : 0;
}

function evaluateDiffManchesterValidity(dataPulses, midUs) {
  const limit = Math.min(dataPulses.length, DETECT_SAMPLE_LIMIT);
  let shortRuns = 0;
  let evenShortRuns = 0;
  let curShortRun = 0;
  let shortCount = 0;
  let longCount = 0;
  for (let i = 0; i < limit; i++) {
    const d = Math.abs(dataPulses[i]);
    if (d < midUs) {
      shortCount++;
      curShortRun++;
    } else {
      longCount++;
      if (curShortRun > 0) {
        shortRuns++;
        if (curShortRun % 2 === 0) evenShortRuns++;
        curShortRun = 0;
      }
    }
  }
  if (curShortRun > 0) {
    shortRuns++;
    if (curShortRun % 2 === 0) evenShortRuns++;
  }
  if (shortCount === 0 || longCount === 0 || shortRuns === 0) return 0;
  return evenShortRuns / shortRuns;
}

function evaluateCmiValidity(dataPulses, unitUs) {
  const halves = [];
  const limit = Math.min(dataPulses.length, DETECT_SAMPLE_LIMIT);
  for (let i = 0; i < limit; i++) {
    const p = dataPulses[i];
    const level = p > 0 ? 1 : 0;
    const d = Math.abs(p);
    const mult = Math.max(1, Math.min(8, Math.round(d / unitUs)));
    for (let k = 0; k < mult; k++) halves.push(level);
  }
  if (halves.length < 6) return { valid: false, score: 0 };

  let totalPairs = 0;
  let forbiddenPairs = 0;
  let zeroCount = 0;
  let oneCount = 0;
  let altChecks = 0;
  let altMatches = 0;
  let lastOneLevel = -1;

  for (let h = 0; h + 1 < halves.length; h += 2) {
    const a = halves[h];
    const b = halves[h + 1];
    totalPairs++;
    if (a === 1 && b === 0) {
      forbiddenPairs++;
    } else if (a === 0 && b === 1) {
      zeroCount++;
    } else {
      oneCount++;
      if (lastOneLevel !== -1) {
        altChecks++;
        if (a !== lastOneLevel) altMatches++;
      }
      lastOneLevel = a;
    }
  }

  if (totalPairs < 3 || zeroCount === 0 || oneCount === 0) {
    return { valid: false, score: 0 };
  }
  const forbiddenRatio = forbiddenPairs / totalPairs;
  const altRatio = altChecks > 0 ? altMatches / altChecks : 1;
  const valid = forbiddenRatio <= 0.05 && altRatio >= 0.85;
  return { valid, score: valid ? (1 - forbiddenRatio) * altRatio : 0 };
}

export function detectModulation(pulses, timings = null) {
  if (!Array.isArray(pulses) || pulses.length < 4) return "OOK/PWM";
  const t = timings || estimateTimings(pulses);
  const shortUs = Math.max(1, t.shortUs || 1);
  const longUs = Math.max(shortUs + 1, t.longUs || shortUs * 2);
  const midUs = (shortUs + longUs) / 2;
  const maxTwoLevelUs = longUs * 1.4;

  const dataPulses = [];
  let markShort = 0;
  let markLong = 0;
  let spaceShort = 0;
  let spaceLong = 0;

  let complementaryPairs = 0;
  let shortShortPairs = 0;
  let longLongPairs = 0;
  let totalPairs = 0;

  let twoLevelCount = 0;
  let onGridCount = 0;
  let unitOneCount = 0;
  let markOneCount = 0;
  let spaceOneCount = 0;
  let totalMarkData = 0;
  let totalSpaceData = 0;
  let fourPlusCount = 0;
  const seenMultiples = new Set();

  for (let i = 0; i < pulses.length; i++) {
    const p = pulses[i];
    if (!Number.isFinite(p) || p === 0) continue;
    const d = Math.abs(p);
    if (t.gapUs > 0 && p < 0 && d >= t.gapUs) continue;
    if (t.syncUs > 0 && p > 0 && d >= t.syncUs) continue;
    // Skip sync trailing space immediately after a sync mark (e.g. NEC 9000/-4500)
    if (
      t.syncUs > 0 &&
      i > 0 &&
      pulses[i - 1] > 0 &&
      pulses[i - 1] >= t.syncUs &&
      p < 0 &&
      d > longUs * 1.5
    ) {
      continue;
    }

    dataPulses.push(p);

    const nearShort = Math.abs(d - shortUs) / shortUs <= 0.28;
    const nearLong = Math.abs(d - longUs) / longUs <= 0.28;
    if (nearShort || nearLong) twoLevelCount++;

    const mult = Math.round(d / shortUs);
    const gridErr = mult >= 1 ? Math.abs(d - mult * shortUs) / shortUs : 1;
    if (mult >= 1 && gridErr <= 0.28) {
      onGridCount++;
      seenMultiples.add(mult);
      if (mult === 1) {
        unitOneCount++;
        if (p > 0) markOneCount++;
        else spaceOneCount++;
      } else if (mult >= 4) {
        fourPlusCount++;
      }
    }

    if (p > 0) {
      totalMarkData++;
      if (d < midUs) markShort++;
      else markLong++;
    } else {
      totalSpaceData++;
      if (d < midUs) spaceShort++;
      else spaceLong++;
    }

    if (d <= maxTwoLevelUs && i + 1 < pulses.length && p > 0 && pulses[i + 1] < 0) {
      const nextD = Math.abs(pulses[i + 1]);
      if (nextD <= maxTwoLevelUs && !(t.gapUs > 0 && nextD >= t.gapUs)) {
        const mLong = d >= midUs;
        const sLong = nextD >= midUs;
        totalPairs++;
        if (mLong !== sLong) complementaryPairs++;
        else if (!mLong && !sLong) shortShortPairs++;
        else longLongPairs++;
      }
    }
  }

  const totalData = dataPulses.length;
  if (totalData < 4 || totalMarkData === 0 || totalSpaceData === 0) return "OOK/PWM";

  const twoLevelRatio = twoLevelCount / totalData;
  const onGridRatio = onGridCount / totalData;
  const unitOneRatio = unitOneCount / totalData;

  const totalMarks = markShort + markLong;
  const totalSpaces = spaceShort + spaceLong;
  const isTwoLevel = twoLevelRatio >= 0.95;

  // Multi-level clock-grid signals (3+ distinct integer multiples of T): CMI, NRZI, or PCM.
  if (!isTwoLevel && onGridRatio >= 0.85 && seenMultiples.size >= 3) {
    const fourPlusRatio = fourPlusCount / totalData;
    if (fourPlusRatio <= 0.05) {
      const cmi = evaluateCmiValidity(dataPulses, shortUs);
      if (cmi.valid) return "CMI";
    }

    const markOneRatio = markOneCount / totalMarkData;
    const spaceOneRatio = spaceOneCount / totalSpaceData;
    const isPolarBalanced = Math.abs(markOneRatio - spaceOneRatio) <= 0.35;

    if (isPolarBalanced && unitOneRatio >= 0.58) {
      return "NRZI";
    }
    return "PCM";
  }

  if (totalMarks > 0 && totalSpaces > 0) {
    const markShortRatio = markShort / totalMarks;
    const spaceShortRatio = spaceShort / totalSpaces;
    const spaceLongRatio = spaceLong / totalSpaces;

    // PPM: marks are overwhelmingly uniform short pulses while spaces are bimodal (2-level).
    if (
      twoLevelRatio >= 0.85 &&
      markShortRatio >= 0.82 &&
      spaceShortRatio >= 0.1 &&
      spaceLongRatio >= 0.1
    ) {
      return "PPM";
    }
  }

  const ratio = longUs / shortUs;
  const compRatio = totalPairs > 0 ? complementaryPairs / totalPairs : 0;
  const ssRatio = totalPairs > 0 ? shortShortPairs / totalPairs : 0;
  const llRatio = totalPairs > 0 ? longLongPairs / totalPairs : 0;

  // Two-level signals (shortUs & longUs): OOK/PWM, Manchester, Differential Manchester, PIWM.
  if (
    totalPairs >= 4 &&
    (compRatio >= 0.85 || (compRatio >= 0.72 && llRatio < 0.08 && ssRatio < 0.08))
  ) {
    return "OOK/PWM";
  }

  if (ratio >= 1.65 && ratio <= 2.35 && twoLevelRatio >= 0.85) {
    const manchesterValidity = evaluateManchesterValidity(dataPulses, midUs);
    if (manchesterValidity >= 0.9 && ssRatio >= 0.15 && compRatio < 0.75) {
      return "Manchester";
    }

    const diffValidity = evaluateDiffManchesterValidity(dataPulses, midUs);
    if (diffValidity >= 0.9 && compRatio < 0.75) {
      return "Differential Manchester";
    }

    const cmi = evaluateCmiValidity(dataPulses, shortUs);
    if (cmi.valid) return "CMI";
  }

  if (totalPairs >= 4 && compRatio < 0.85 && (llRatio >= 0.08 || ssRatio >= 0.12)) {
    return "PIWM";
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

function decodeOokPwm(pulses, startIdx, endIdx, index, { midUs }) {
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

function decodePpm(pulses, startIdx, endIdx, index, { midUs }) {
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

function decodeManchester(pulses, startIdx, endIdx, index, { midUs }) {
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

function decodeDifferentialManchester(pulses, startIdx, endIdx, index, { midUs }) {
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

function decodePcm(pulses, startIdx, endIdx, index, { shortUs }) {
  // Clocked NRZ level sampling: high level = '1', low level = '0' per bit period T = shortUs.
  const bitUs = Math.max(1, shortUs);
  const bitSpans = [];
  let bits = "";
  for (let i = startIdx; i <= endIdx; i++) {
    const p = pulses[i];
    const dur = Math.abs(p);
    if (!dur) continue;
    const bit = p > 0 ? "1" : "0";
    const count = Math.max(1, Math.min(MAX_RUN_BITS, Math.round(dur / bitUs)));
    const pStart = index.starts[i];
    const pEnd = index.ends[i];
    const span = pEnd - pStart;
    for (let k = 0; k < count; k++) {
      const sStart = pStart + (span * k) / count;
      const sEnd = k === count - 1 ? pEnd : pStart + (span * (k + 1)) / count;
      bits += bit;
      bitSpans.push({
        bit,
        startUs: sStart,
        endUs: sEnd,
        pulseStartIdx: i,
        pulseEndIdx: i,
      });
    }
  }
  return { bits, bitSpans };
}

function decodeNrzi(pulses, startIdx, endIdx, index, { shortUs }) {
  // Clocked NRZI-M: a level transition at the bit boundary = '1', steady level = '0'.
  const bitUs = Math.max(1, shortUs);
  const bitSpans = [];
  let bits = "";
  let prevLevel = 0; // Assume idle-low before packet start
  for (let i = startIdx; i <= endIdx; i++) {
    const p = pulses[i];
    const dur = Math.abs(p);
    if (!dur) continue;
    const level = p > 0 ? 1 : 0;
    const count = Math.max(1, Math.min(MAX_RUN_BITS, Math.round(dur / bitUs)));
    const pStart = index.starts[i];
    const pEnd = index.ends[i];
    const span = pEnd - pStart;
    const transitioned = level !== prevLevel;
    for (let k = 0; k < count; k++) {
      const bit = k === 0 && transitioned ? "1" : "0";
      const sStart = pStart + (span * k) / count;
      const sEnd = k === count - 1 ? pEnd : pStart + (span * (k + 1)) / count;
      bits += bit;
      bitSpans.push({
        bit,
        startUs: sStart,
        endUs: sEnd,
        pulseStartIdx: i,
        pulseEndIdx: i,
      });
    }
    prevLevel = level;
  }
  return { bits, bitSpans };
}

function decodeCmi(pulses, startIdx, endIdx, index, { shortUs }) {
  // Coded Mark Inversion (CMI): half-bit cell T = shortUs.
  // (0, 1) -> '0'; (1, 1) or (0, 0) -> '1'; (1, 0) -> phase slip resync.
  const cellUs = Math.max(1, shortUs);
  const halves = [];
  for (let i = startIdx; i <= endIdx; i++) {
    const p = pulses[i];
    const dur = Math.abs(p);
    if (!dur) continue;
    const level = p > 0 ? 1 : 0;
    const count = Math.max(1, Math.min(MAX_RUN_BITS, Math.round(dur / cellUs)));
    const pStart = index.starts[i];
    const pEnd = index.ends[i];
    const span = pEnd - pStart;
    for (let k = 0; k < count; k++) {
      const sStart = pStart + (span * k) / count;
      const sEnd = k === count - 1 ? pEnd : pStart + (span * (k + 1)) / count;
      halves.push({ level, startUs: sStart, endUs: sEnd, pulseIdx: i });
    }
  }

  const bitSpans = [];
  let bits = "";
  let h = 0;
  while (h + 1 < halves.length) {
    const a = halves[h];
    const b = halves[h + 1];
    if (a.level === 1 && b.level === 0) {
      // Invalid CMI symbol; advance by one half-bit to resync
      h += 1;
      continue;
    }
    const bit = a.level === b.level ? "1" : "0";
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

function decodePiwm(pulses, startIdx, endIdx, index, { midUs }) {
  // Pulse Interval and Width Modulation: every mark and space encodes 1 bit (short = '0', long = '1').
  const bitSpans = [];
  let bits = "";
  for (let i = startIdx; i <= endIdx; i++) {
    const dur = Math.abs(pulses[i]);
    if (!dur) continue;
    const bit = dur >= midUs ? "1" : "0";
    bits += bit;
    bitSpans.push({
      bit,
      startUs: index.starts[i],
      endUs: index.ends[i],
      pulseStartIdx: i,
      pulseEndIdx: i,
    });
  }
  return { bits, bitSpans };
}

export const SLICER_REGISTRY = Object.freeze({
  "OOK/PWM": Object.freeze({
    id: "OOK/PWM",
    label: "OOK/PWM",
    kind: "pulse-width",
    decode: decodeOokPwm,
    params: Object.freeze({
      shortLabel: "Short (µs)",
      longLabel: "Long (µs)",
      syncLabel: "Sync (µs)",
      gapLabel: "Gap (µs)",
      longRequired: true,
      hint: "Pulse-width modulation: short mark + long space = 0, long mark + short space = 1.",
    }),
  }),
  PPM: Object.freeze({
    id: "PPM",
    label: "PPM",
    kind: "pulse-width",
    decode: decodePpm,
    params: Object.freeze({
      shortLabel: "Short (µs)",
      longLabel: "Long (µs)",
      syncLabel: "Sync (µs)",
      gapLabel: "Gap (µs)",
      longRequired: true,
      hint: "Pulse-position modulation: fixed short mark with short space = 0, long space = 1.",
    }),
  }),
  Manchester: Object.freeze({
    id: "Manchester",
    label: "Manchester",
    kind: "clock",
    decode: decodeManchester,
    params: Object.freeze({
      shortLabel: "Half-bit T (µs)",
      longLabel: "Full-bit 2T (µs)",
      syncLabel: "Sync (µs)",
      gapLabel: "Gap (µs)",
      longRequired: true,
      hint: "Clocked biphase (IEEE): low-to-high transition = 1, high-to-low transition = 0.",
    }),
  }),
  "Differential Manchester": Object.freeze({
    id: "Differential Manchester",
    label: "Differential Manchester",
    kind: "clock",
    decode: decodeDifferentialManchester,
    params: Object.freeze({
      shortLabel: "Half-bit T (µs)",
      longLabel: "Full-bit 2T (µs)",
      syncLabel: "Sync (µs)",
      gapLabel: "Gap (µs)",
      longRequired: true,
      hint: "Clocked biphase: mid-bit transition (two T pulses) = 1, no mid-bit transition (2T pulse) = 0.",
    }),
  }),
  PCM: Object.freeze({
    id: "PCM",
    label: "PCM",
    kind: "clock",
    decode: decodePcm,
    params: Object.freeze({
      shortLabel: "Bit period T (µs)",
      longLabel: "2T reference (µs)",
      syncLabel: "Sync (µs)",
      gapLabel: "Gap (µs)",
      longRequired: false,
      hint: "Clocked NRZ level sampling: high = 1, low = 0, quantized to Bit period T.",
    }),
  }),
  NRZI: Object.freeze({
    id: "NRZI",
    label: "NRZI",
    kind: "clock",
    decode: decodeNrzi,
    params: Object.freeze({
      shortLabel: "Bit period T (µs)",
      longLabel: "2T reference (µs)",
      syncLabel: "Sync (µs)",
      gapLabel: "Gap (µs)",
      longRequired: false,
      hint: "Clocked non-return-to-zero inverted: transition = 1, steady level = 0 per Bit period T.",
    }),
  }),
  CMI: Object.freeze({
    id: "CMI",
    label: "CMI",
    kind: "clock",
    decode: decodeCmi,
    params: Object.freeze({
      shortLabel: "Half-bit T (µs)",
      longLabel: "Full-bit 2T (µs)",
      syncLabel: "Sync (µs)",
      gapLabel: "Gap (µs)",
      longRequired: false,
      hint: "Coded Mark Inversion: low-to-high (0,1) = 0; alternating steady 2T high/low = 1.",
    }),
  }),
  PIWM: Object.freeze({
    id: "PIWM",
    label: "PIWM",
    kind: "pulse-width",
    decode: decodePiwm,
    params: Object.freeze({
      shortLabel: "Short (µs)",
      longLabel: "Long (µs)",
      syncLabel: "Sync (µs)",
      gapLabel: "Gap (µs)",
      longRequired: true,
      hint: "Pulse interval & width modulation: every mark and space encodes 1 bit (short = 0, long = 1).",
    }),
  }),
});

export const MODULATIONS = Object.freeze(Object.keys(SLICER_REGISTRY));

export function getSlicerConfig(modulation) {
  return Object.prototype.hasOwnProperty.call(SLICER_REGISTRY, modulation)
    ? SLICER_REGISTRY[modulation]
    : SLICER_REGISTRY["OOK/PWM"];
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
  const slicer = getSlicerConfig(modulation);
  const rawShort = Number(options.shortUs);
  const rawLong = Number(options.longUs);
  const rawSync = Number(options.syncUs);
  const rawGap = Number(options.gapUs);

  let shortUs = Number.isFinite(rawShort) && rawShort > 0 ? Math.round(rawShort) : 0;
  let longUs = Number.isFinite(rawLong) && rawLong > 0 ? Math.round(rawLong) : 0;
  const syncUs = Number.isFinite(rawSync) && rawSync > 0 ? Math.round(rawSync) : 0;
  const gapUs = Number.isFinite(rawGap) && rawGap > 0 ? Math.round(rawGap) : 0;

  if (slicer.params.longRequired) {
    if (shortUs > 0 && longUs === 0) longUs = shortUs * 2;
    if (longUs > 0 && shortUs === 0) shortUs = Math.max(1, Math.round(longUs / 2));
    if (shortUs > longUs) {
      const tmp = shortUs;
      shortUs = longUs;
      longUs = tmp;
    }
  } else {
    longUs = shortUs > 0 ? shortUs * 2 : 0;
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

    const decoded = slicer.decode(safePulses, dataStart, seg.endIdx, index, {
      shortUs,
      longUs,
      midUs,
    });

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
