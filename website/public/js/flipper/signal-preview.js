// Zero-build inline signal waveform parser and interactive Canvas previewer
// for Flipper Zero raw Sub-GHz (.sub, .ask.raw, .psk.raw) and Infrared (.ir) files.
// SPDX-License-Identifier: GPL-3.0-or-later

import { setDisabledWithFocus } from "./focus.js";

export function isInspectableSignalFile(name) {
  if (typeof name !== "string") return false;
  const lower = name.toLowerCase();
  return (
    (lower.endsWith(".sub") && lower.length > 4) ||
    (lower.endsWith(".ir") && lower.length > 3) ||
    (lower.endsWith(".ask.raw") && lower.length > 8) ||
    (lower.endsWith(".psk.raw") && lower.length > 8)
  );
}

export function formatFrequency(hz, kind = "sub") {
  const n = Number(hz);
  if (!Number.isFinite(n) || n <= 0) return "";
  if (kind === "ir" || n < 1_000_000) {
    if (n >= 1000) {
      const khz = n / 1000;
      return `${Number.isInteger(khz) ? khz : khz.toFixed(1).replace(/\.0$/, "")} kHz`;
    }
    return `${n} Hz`;
  }
  const mhz = n / 1_000_000;
  return `${mhz
    .toFixed(2)
    .replace(/\.00$/, "")
    .replace(/(\.\d)0$/, "$1")} MHz`;
}

export function formatPreset(preset) {
  if (!preset || typeof preset !== "string") return "";
  const trimmed = preset.trim();
  const ook = /^FuriHalSubGhzPresetOok(\d+)Async$/i.exec(trimmed);
  if (ook) return `OOK ${ook[1]}`;
  const fsk = /^FuriHalSubGhzPreset2FSKDev(\d+)Async$/i.exec(trimmed);
  if (fsk) return `2FSK ${fsk[1]}`;
  const msk = /^FuriHalSubGhzPresetMSK(\d+)Async$/i.exec(trimmed);
  if (msk) return `MSK ${msk[1]}`;
  const gfsk = /^FuriHalSubGhzPresetGFSK(\d+)Async$/i.exec(trimmed);
  if (gfsk) return `GFSK ${gfsk[1]}`;
  return trimmed.replace(/^FuriHalSubGhzPreset/, "");
}

function parseSignedPulseList(str, out) {
  const tokens = str.trim().split(/\s+/);
  for (const tok of tokens) {
    if (!tok) continue;
    if (!/^[+-]?\d+$/.test(tok)) continue;
    const val = parseInt(tok, 10);
    if (Number.isFinite(val) && val !== 0) out.push(val);
  }
}

function parseAlternatingPulseList(str, out) {
  const tokens = str.trim().split(/\s+/);
  let idx = out.length;
  for (const tok of tokens) {
    if (!tok) continue;
    if (!/^[+-]?\d+$/.test(tok)) continue;
    const raw = parseInt(tok, 10);
    if (!Number.isFinite(raw) || raw === 0) continue;
    const dur = Math.abs(raw);
    out.push(idx % 2 === 0 ? dur : -dur);
    idx++;
  }
}

function sumDurationUs(pulses) {
  let total = 0;
  for (let i = 0; i < pulses.length; i++) total += Math.abs(pulses[i]);
  return total;
}

function buildMetadataText(parts) {
  return parts.filter(Boolean).join(" · ");
}

function parseSubFile(text) {
  const lines = text.split(/\r?\n/);
  let protocol = "";
  let frequencyHz = null;
  let preset = "";
  const pulses = [];

  for (const line of lines) {
    const trimmed = line.trim();
    if (!trimmed || trimmed.startsWith("#")) continue;
    const colon = trimmed.indexOf(":");
    if (colon < 0) continue;
    const key = trimmed.slice(0, colon).trim();
    const val = trimmed.slice(colon + 1).trim();
    if (key === "Protocol") protocol = val;
    else if (key === "Frequency") {
      const n = Number(val);
      if (Number.isFinite(n) && n > 0) frequencyHz = n;
    } else if (key === "Preset") preset = val;
    else if (key === "RAW_Data") parseSignedPulseList(val, pulses);
  }

  const frequencyLabel = formatFrequency(frequencyHz, "sub");
  const presetLabel = formatPreset(preset);
  const protoLabel = protocol || (pulses.length ? "RAW" : "Sub-GHz");
  const totalDurationUs = sumDurationUs(pulses);
  const pulseLabel = pulses.length ? `${pulses.length} pulse${pulses.length === 1 ? "" : "s"}` : "";

  return {
    kind: "sub",
    protocol: protoLabel,
    frequencyHz,
    frequencyLabel,
    preset,
    presetLabel,
    pulses,
    totalDurationUs,
    hasWaveform: pulses.length > 0,
    metadataText: buildMetadataText([protoLabel, frequencyLabel, presetLabel, pulseLabel]),
    signals: pulses.length
      ? [
          {
            name: protoLabel,
            protocol: protoLabel,
            frequencyHz,
            frequencyLabel,
            presetLabel,
            pulses,
            totalDurationUs,
            metadataText: buildMetadataText([protoLabel, frequencyLabel, presetLabel, pulseLabel]),
          },
        ]
      : [],
  };
}

function parseIrFile(text) {
  const lines = text.split(/\r?\n/);
  const blocks = [];
  let current = null;

  const finishBlock = () => {
    if (!current) return;
    if (current.name || current.type || current.dataLines.length) {
      blocks.push(current);
    }
    current = null;
  };

  for (const line of lines) {
    const trimmed = line.trim();
    if (!trimmed) continue;
    if (trimmed.startsWith("#")) {
      if (current && (current.name || current.type || current.dataLines.length)) finishBlock();
      continue;
    }
    const colon = trimmed.indexOf(":");
    if (colon < 0) continue;
    const key = trimmed.slice(0, colon).trim();
    const val = trimmed.slice(colon + 1).trim();
    if (key === "Filetype" || key === "Version") continue;
    if (key === "name" && current && (current.name || current.type || current.dataLines.length)) {
      finishBlock();
    }
    if (!current) {
      current = {
        name: "",
        type: "",
        protocol: "",
        frequencyHz: null,
        dutyCycle: null,
        dataLines: [],
      };
    }
    if (key === "name") current.name = val;
    else if (key === "type") current.type = val.toLowerCase();
    else if (key === "protocol") current.protocol = val;
    else if (key === "frequency") {
      const n = Number(val);
      if (Number.isFinite(n) && n > 0) current.frequencyHz = n;
    } else if (key === "duty_cycle") {
      const n = Number(val);
      if (Number.isFinite(n)) current.dutyCycle = n;
    } else if (key === "data") {
      current.dataLines.push(val);
    }
  }
  finishBlock();

  const rawSignals = [];
  for (const b of blocks) {
    if (b.type !== "raw") continue;
    const pulses = [];
    for (const d of b.dataLines) parseAlternatingPulseList(d, pulses);
    if (!pulses.length) continue;
    const frequencyLabel = formatFrequency(b.frequencyHz, "ir");
    const totalDurationUs = sumDurationUs(pulses);
    const pulseLabel = `${pulses.length} pulse${pulses.length === 1 ? "" : "s"}`;
    const dutyLabel = b.dutyCycle != null ? `${Math.round(b.dutyCycle * 100)}% duty` : "";
    rawSignals.push({
      name: b.name || `Signal ${rawSignals.length + 1}`,
      protocol: "IR RAW",
      frequencyHz: b.frequencyHz,
      frequencyLabel,
      dutyCycle: b.dutyCycle,
      pulses,
      totalDurationUs,
      metadataText: buildMetadataText([b.name, "IR RAW", frequencyLabel, dutyLabel, pulseLabel]),
    });
  }

  if (rawSignals.length) {
    const first = rawSignals[0];
    return {
      kind: "ir",
      protocol: first.protocol,
      signalName: first.name,
      frequencyHz: first.frequencyHz,
      frequencyLabel: first.frequencyLabel,
      dutyCycle: first.dutyCycle,
      pulses: first.pulses,
      totalDurationUs: first.totalDurationUs,
      hasWaveform: true,
      metadataText: first.metadataText,
      signals: rawSignals,
    };
  }

  const parsedProto = blocks.find((b) => b.protocol)?.protocol || "IR";
  return {
    kind: "ir",
    protocol: parsedProto,
    signalName: blocks[0]?.name || "",
    frequencyHz: null,
    frequencyLabel: "",
    dutyCycle: null,
    pulses: [],
    totalDurationUs: 0,
    hasWaveform: false,
    metadataText: buildMetadataText([
      parsedProto,
      blocks.length ? `${blocks.length} parsed signal${blocks.length === 1 ? "" : "s"}` : "",
    ]),
    signals: [],
  };
}

function parseRawPulseFile(text, lowerName) {
  const kind = lowerName.endsWith(".psk.raw") ? "psk.raw" : "ask.raw";
  const label = kind === "psk.raw" ? "PSK RAW" : "ASK RAW";
  const pulses = [];
  const hasSigned = /(?:^|\s)-\d+/.test(text);
  const lines = text.split(/\r?\n/);

  for (const line of lines) {
    const trimmed = line.trim();
    if (!trimmed || trimmed.startsWith("#")) continue;
    const colon = trimmed.indexOf(":");
    const body = colon >= 0 ? trimmed.slice(colon + 1) : trimmed;
    if (hasSigned) parseSignedPulseList(body, pulses);
    else parseAlternatingPulseList(body, pulses);
  }

  const totalDurationUs = sumDurationUs(pulses);
  const pulseLabel = pulses.length ? `${pulses.length} pulse${pulses.length === 1 ? "" : "s"}` : "";
  return {
    kind,
    protocol: label,
    frequencyHz: null,
    frequencyLabel: "",
    preset: "",
    presetLabel: "",
    pulses,
    totalDurationUs,
    hasWaveform: pulses.length > 0,
    metadataText: buildMetadataText([label, pulseLabel]),
    signals: pulses.length
      ? [
          {
            name: label,
            protocol: label,
            pulses,
            totalDurationUs,
            metadataText: buildMetadataText([label, pulseLabel]),
          },
        ]
      : [],
  };
}

const RIFL_MAGIC = 0x4c464952; // "RIFL" little-endian
const RIFL_VERSION = 1;
const RIFL_HEADER_BYTES = 20;

export function isRiflBinary(bytes) {
  if (!(bytes instanceof Uint8Array) || bytes.length < 4) return false;
  return bytes[0] === 0x52 && bytes[1] === 0x49 && bytes[2] === 0x46 && bytes[3] === 0x4c;
}

function decodeVarintUint32(bytes, offset, end) {
  let value = 0;
  let shift = 0;
  let pos = offset;

  while (pos < end) {
    const byte = bytes[pos++];
    if (shift === 28 && (byte & 0xf0) !== 0) {
      return null;
    }
    value = (value | ((byte & 0x7f) << shift)) >>> 0;
    if ((byte & 0x80) === 0) {
      return { value, nextOffset: pos };
    }
    shift += 7;
    if (shift > 28) {
      return null;
    }
  }

  return null;
}

function parseRiflFile(bytes, lowerName) {
  const kind = lowerName.endsWith(".psk.raw")
    ? "psk.raw"
    : lowerName.endsWith(".ask.raw")
      ? "ask.raw"
      : "rifl";
  const label = kind === "psk.raw" ? "PSK RAW" : kind === "ask.raw" ? "ASK RAW" : "RFID RAW";

  const makeEmpty = ({
    frequencyHz = null,
    frequencyLabel = "",
    dutyCycle = null,
    error = "",
  } = {}) => ({
    kind,
    protocol: label,
    frequencyHz,
    frequencyLabel,
    dutyCycle,
    preset: "",
    presetLabel: "",
    pulses: [],
    totalDurationUs: 0,
    hasWaveform: false,
    isBinary: true,
    error,
    metadataText: buildMetadataText([label, "RIFL", frequencyLabel]),
    signals: [],
  });

  if (!(bytes instanceof Uint8Array) || bytes.length < RIFL_HEADER_BYTES) {
    return makeEmpty({ error: "Truncated RIFL header (expected at least 20 bytes)." });
  }

  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const magic = view.getUint32(0, true);
  if (magic !== RIFL_MAGIC) {
    return makeEmpty({ error: "Invalid RIFL magic header." });
  }

  const version = view.getUint32(4, true);
  if (version !== RIFL_VERSION) {
    return makeEmpty({ error: `Unsupported RIFL version ${version} (expected ${RIFL_VERSION}).` });
  }

  const rawFreq = view.getFloat32(8, true);
  const rawDuty = view.getFloat32(12, true);
  const maxBufferSize = view.getUint32(16, true);

  const frequencyHz = Number.isFinite(rawFreq) && rawFreq > 0 ? rawFreq : null;
  const frequencyLabel = formatFrequency(frequencyHz, "ir");
  const dutyCycle = Number.isFinite(rawDuty) && rawDuty >= 0 && rawDuty <= 1 ? rawDuty : null;
  const dutyLabel = dutyCycle != null ? `${Math.round(dutyCycle * 100)}% duty` : "";

  const pulses = [];
  let offset = RIFL_HEADER_BYTES;

  while (offset < bytes.length) {
    if (offset + 4 > bytes.length) {
      return makeEmpty({
        frequencyHz,
        frequencyLabel,
        dutyCycle,
        error: "Truncated RIFL buffer size prefix.",
      });
    }
    const bufferSize = view.getUint32(offset, true);
    offset += 4;

    if (bufferSize === 0 || bufferSize > maxBufferSize || offset + bufferSize > bytes.length) {
      return makeEmpty({
        frequencyHz,
        frequencyLabel,
        dutyCycle,
        error: "Invalid RIFL buffer size.",
      });
    }

    const bufferEnd = offset + bufferSize;
    while (offset < bufferEnd) {
      const highDecoded = decodeVarintUint32(bytes, offset, bufferEnd);
      if (!highDecoded || highDecoded.nextOffset >= bufferEnd) {
        return makeEmpty({
          frequencyHz,
          frequencyLabel,
          dutyCycle,
          error: "Malformed or truncated RIFL varint pulse pair.",
        });
      }
      const periodDecoded = decodeVarintUint32(bytes, highDecoded.nextOffset, bufferEnd);
      if (!periodDecoded) {
        return makeEmpty({
          frequencyHz,
          frequencyLabel,
          dutyCycle,
          error: "Malformed or truncated RIFL varint pulse pair.",
        });
      }
      offset = periodDecoded.nextOffset;
      // The firmware stores each pair as (pulse, full period), so the low time is the difference.
      const low = periodDecoded.value - highDecoded.value;
      if (highDecoded.value > 0) pulses.push(highDecoded.value);
      if (low > 0) pulses.push(-low);
    }
  }

  const totalDurationUs = sumDurationUs(pulses);
  const pulseLabel = pulses.length ? `${pulses.length} pulse${pulses.length === 1 ? "" : "s"}` : "";
  const metadataText = buildMetadataText([label, "RIFL", frequencyLabel, dutyLabel, pulseLabel]);

  return {
    kind,
    protocol: label,
    frequencyHz,
    frequencyLabel,
    dutyCycle,
    preset: "",
    presetLabel: "",
    pulses,
    totalDurationUs,
    hasWaveform: pulses.length > 0,
    isBinary: true,
    error: "",
    metadataText,
    signals: pulses.length
      ? [
          {
            name: label,
            protocol: label,
            frequencyHz,
            frequencyLabel,
            dutyCycle,
            pulses,
            totalDurationUs,
            metadataText,
          },
        ]
      : [],
  };
}

export function parseSignalFile(input, filename = "") {
  const lower = String(filename || "").toLowerCase();
  if (input instanceof Uint8Array) {
    if (isRiflBinary(input)) return parseRiflFile(input, lower);
    const decoded = new TextDecoder("utf-8").decode(input);
    if (lower.endsWith(".ir")) return parseIrFile(decoded);
    if (lower.endsWith(".ask.raw") || lower.endsWith(".psk.raw"))
      return parseRawPulseFile(decoded, lower);
    return parseSubFile(decoded);
  }
  const safeText = typeof input === "string" ? input : "";
  if (lower.endsWith(".ir")) return parseIrFile(safeText);
  if (lower.endsWith(".ask.raw") || lower.endsWith(".psk.raw"))
    return parseRawPulseFile(safeText, lower);
  return parseSubFile(safeText);
}

// Precompute cumulative microsecond offsets for O(log N) pulse hit-testing.
export function buildPulseIndex(pulses) {
  const starts = new Float64Array(pulses.length);
  const ends = new Float64Array(pulses.length);
  let t = 0;
  for (let i = 0; i < pulses.length; i++) {
    starts[i] = t;
    t += Math.abs(pulses[i]);
    ends[i] = t;
  }
  return { starts, ends, totalUs: t };
}

export function findPulseAtTime(index, timeUs) {
  const { starts, ends, totalUs } = index;
  const n = starts.length;
  if (!n || timeUs < 0 || timeUs > totalUs) return -1;
  let lo = 0;
  let hi = n - 1;
  while (lo <= hi) {
    const mid = (lo + hi) >> 1;
    if (timeUs < starts[mid]) hi = mid - 1;
    else if (timeUs > ends[mid]) lo = mid + 1;
    else return mid;
  }
  return Math.min(n - 1, Math.max(0, lo));
}

export function formatPulseDuration(us) {
  const sign = us >= 0 ? "+" : "-";
  return `${sign}${Math.abs(us)} µs`;
}

export function createWaveformViewer({
  stage,
  canvas,
  tooltip,
  tooltipDot,
  tooltipText,
  metaEl,
  emptyEl,
  signalSelect,
  panLeftBtn,
  panRightBtn,
  zoomInBtn,
  zoomOutBtn,
  resetBtn,
  statusEl,
  onAnnounce,
  onSignalChange = null,
}) {
  const MIN_ZOOM = 1;
  const MAX_ZOOM = 64;
  const PAD_X = 12;
  const PAGE_STEP = 10;

  let signals = [];
  let activeIndex = 0;
  let pulses = [];
  let pulseIndex = buildPulseIndex([]);
  let sliceOverlay = null;
  let dataVersion = 0;
  let overlayVersion = 0;
  let suppressOverlayRender = false;
  let zoom = 1;
  let panUs = 0; // left edge of viewport in microseconds
  let hover = null; // { x, pulseIdx }
  let selectedPulseIdx = -1;
  let dragging = false;
  let dragStartX = 0;
  let dragStartPanUs = 0;

  let cachedRect = null;
  let cachedColors = null;
  let baseCanvas = null;
  let baseCtx = null;
  let baseCacheKey = "";

  let rafId = null;
  let pendingPointerClientX = null;
  let hasPendingWheel = false;
  let pendingWheelFactor = 1;
  let pendingWheelClientX = null;

  function visibleSpanUs() {
    return pulseIndex.totalUs > 0 ? pulseIndex.totalUs / zoom : 0;
  }

  function getMaxPanUs() {
    return Math.max(0, pulseIndex.totalUs - visibleSpanUs());
  }

  function clampPan() {
    const maxPan = getMaxPanUs();
    if (!Number.isFinite(panUs) || panUs <= 1e-6) panUs = 0;
    else if (panUs >= maxPan - 1e-6) panUs = maxPan;
  }

  function formatZoomLabel(value) {
    return Number.isInteger(value) ? `${value}x` : `${Number(value.toFixed(1))}x`;
  }

  function formatPulseReadout(idx) {
    const val = pulses[idx];
    const polarity = val > 0 ? "High" : "Low";
    return `Pulse ${idx + 1} of ${pulses.length} · ${polarity} ${formatPulseDuration(val)}`;
  }

  function announce(message) {
    const text = String(message || "").trim();
    if (!text) return;
    if (statusEl) {
      if (statusEl.textContent === text) {
        statusEl.textContent = "";
        queueMicrotask(() => {
          if (statusEl.isConnected) statusEl.textContent = text;
        });
      } else {
        statusEl.textContent = text;
      }
    }
    if (typeof onAnnounce === "function") {
      onAnnounce(text);
    }
  }

  function invalidateBounds() {
    cachedRect = null;
  }

  function invalidateColors() {
    cachedColors = null;
  }

  function invalidateBaseCache() {
    baseCacheKey = "";
  }

  function getCanvasRect() {
    if (cachedRect) return cachedRect;
    if (!canvas || typeof canvas.getBoundingClientRect !== "function") {
      return { left: 0, width: 600, height: 108 };
    }
    const rect = canvas.getBoundingClientRect();
    // Do not lock cache while hidden/zero-sized (e.g., modal not yet open).
    if (rect && rect.width > 0 && rect.height > 0) {
      cachedRect = {
        left: rect.left || 0,
        width: rect.width,
        height: rect.height,
      };
      return cachedRect;
    }
    return rect || { left: 0, width: 600, height: 108 };
  }

  function scheduleFrame(cb) {
    if (typeof requestAnimationFrame === "function") return requestAnimationFrame(cb);
    if (typeof window !== "undefined" && typeof window.requestAnimationFrame === "function") {
      return window.requestAnimationFrame(cb);
    }
    return null;
  }

  function cancelFrame(id) {
    if (id == null) return;
    if (typeof cancelAnimationFrame === "function") cancelAnimationFrame(id);
    else if (typeof window !== "undefined" && typeof window.cancelAnimationFrame === "function") {
      window.cancelAnimationFrame(id);
    }
  }

  function cancelPendingFrame() {
    if (rafId != null) {
      cancelFrame(rafId);
      rafId = null;
    }
    pendingPointerClientX = null;
    hasPendingWheel = false;
    pendingWheelFactor = 1;
    pendingWheelClientX = null;
  }

  function updateControls() {
    const hasData = pulses.length > 0;
    const maxPan = getMaxPanUs();
    const disablePanLeft = !hasData || zoom <= MIN_ZOOM || panUs <= 0;
    const disablePanRight = !hasData || zoom <= MIN_ZOOM || panUs >= maxPan;
    const disableZoomIn = !hasData || zoom >= MAX_ZOOM;
    const disableZoomOut = !hasData || zoom <= MIN_ZOOM;
    const disableReset = !hasData || (zoom <= MIN_ZOOM && panUs === 0);

    if (panLeftBtn && !disablePanLeft) panLeftBtn.disabled = false;
    if (panRightBtn && !disablePanRight) panRightBtn.disabled = false;
    if (zoomInBtn && !disableZoomIn) zoomInBtn.disabled = false;
    if (zoomOutBtn && !disableZoomOut) zoomOutBtn.disabled = false;
    if (resetBtn && !disableReset) resetBtn.disabled = false;

    setDisabledWithFocus(panLeftBtn, disablePanLeft, [
      panRightBtn,
      zoomInBtn,
      zoomOutBtn,
      resetBtn,
      canvas,
    ]);
    setDisabledWithFocus(panRightBtn, disablePanRight, [
      panLeftBtn,
      zoomInBtn,
      zoomOutBtn,
      resetBtn,
      canvas,
    ]);
    setDisabledWithFocus(zoomInBtn, disableZoomIn, [
      zoomOutBtn,
      resetBtn,
      panRightBtn,
      panLeftBtn,
      canvas,
    ]);
    setDisabledWithFocus(zoomOutBtn, disableZoomOut, [
      zoomInBtn,
      resetBtn,
      panRightBtn,
      panLeftBtn,
      canvas,
    ]);
    setDisabledWithFocus(resetBtn, disableReset, [
      zoomInBtn,
      zoomOutBtn,
      panRightBtn,
      panLeftBtn,
      canvas,
    ]);
    if (stage) {
      stage.classList.toggle("is-pannable", hasData && zoom > 1);
      stage.classList.toggle("is-dragging", dragging);
    }
  }

  function hideTooltip() {
    hover = null;
    selectedPulseIdx = -1;
    if (tooltip) tooltip.hidden = true;
  }

  function getActivePulseIdx() {
    if (hover && hover.pulseIdx >= 0 && hover.pulseIdx < pulses.length) return hover.pulseIdx;
    if (selectedPulseIdx >= 0 && selectedPulseIdx < pulses.length) return selectedPulseIdx;
    return -1;
  }

  function updateTooltip() {
    const idx = getActivePulseIdx();
    if (!tooltip || idx < 0) {
      if (tooltip) tooltip.hidden = true;
      return;
    }
    const val = pulses[idx];
    tooltip.hidden = false;
    if (tooltipText) tooltipText.textContent = formatPulseReadout(idx);
    if (tooltipDot)
      tooltipDot.className = "waveform-tooltip-dot " + (val > 0 ? "is-high" : "is-low");
  }

  function getActiveMarkerX(w) {
    if (hover) return hover.x;
    if (selectedPulseIdx >= 0 && selectedPulseIdx < pulses.length) {
      const spanUs = visibleSpanUs();
      if (spanUs <= 0) return null;
      const plotW = Math.max(1, w - PAD_X * 2);
      const midUs = (pulseIndex.starts[selectedPulseIdx] + pulseIndex.ends[selectedPulseIdx]) / 2;
      return PAD_X + ((midUs - panUs) / spanUs) * plotW;
    }
    return null;
  }

  function getThemeColors() {
    if (cachedColors) return cachedColors;
    const style = typeof getComputedStyle === "function" && stage ? getComputedStyle(stage) : null;
    const read = (prop, fallback) =>
      style ? style.getPropertyValue(prop).trim() || fallback : fallback;
    cachedColors = {
      wave: read("--wave-stroke", "#2f6f4e"),
      grid: read("--wave-grid", "rgba(47, 111, 78, 0.14)"),
      marker: read("--wave-marker", "rgba(20, 20, 19, 0.55)"),
      overlayGap: read("--wave-overlay-gap", "rgba(180, 83, 9, 0.12)"),
      overlayDivider: read("--wave-overlay-divider", "rgba(29, 78, 216, 0.72)"),
      overlayBit: read("--wave-overlay-bit", "#1d4ed8"),
      overlayBitBg: read("--wave-overlay-bit-bg", "rgba(29, 78, 216, 0.08)"),
    };
    return cachedColors;
  }

  function ensureBaseCanvas(targetW, targetH) {
    if (!baseCanvas) {
      const doc =
        (canvas && canvas.ownerDocument) || (typeof document !== "undefined" ? document : null);
      let candidate = null;
      try {
        if (doc && typeof doc.createElement === "function") {
          candidate = doc.createElement("canvas");
        } else if (typeof OffscreenCanvas === "function") {
          candidate = new OffscreenCanvas(targetW, targetH);
        }
      } catch {
        candidate = null;
      }
      if (!candidate || typeof candidate.getContext !== "function") return false;
      let ctx2d = null;
      try {
        ctx2d = candidate.getContext("2d");
      } catch {
        ctx2d = null;
      }
      if (
        !ctx2d ||
        typeof ctx2d.setTransform !== "function" ||
        typeof ctx2d.clearRect !== "function" ||
        typeof ctx2d.beginPath !== "function" ||
        typeof ctx2d.moveTo !== "function" ||
        typeof ctx2d.lineTo !== "function" ||
        typeof ctx2d.stroke !== "function"
      ) {
        return false;
      }
      baseCanvas = candidate;
      baseCtx = ctx2d;
      baseCacheKey = "";
    }
    if (baseCanvas.width !== targetW || baseCanvas.height !== targetH) {
      baseCanvas.width = targetW;
      baseCanvas.height = targetH;
      baseCacheKey = "";
    }
    return true;
  }

  function drawWaveformPath(targetCtx, plotW, dpr, highY, lowY, viewStartUs, viewEndUs, spanUs) {
    const startIdx = Math.max(0, findPulseAtTime(pulseIndex, viewStartUs));
    const endIdx = Math.min(
      pulses.length - 1,
      Math.max(startIdx, findPulseAtTime(pulseIndex, viewEndUs)),
    );
    const visibleCount = endIdx - startIdx + 1;
    const maxColumns = Math.max(1, Math.ceil(plotW * dpr));

    targetCtx.beginPath();

    if (visibleCount <= maxColumns) {
      let started = false;
      for (let i = startIdx; i <= endIdx; i++) {
        const pStart = Math.max(viewStartUs, pulseIndex.starts[i]);
        const pEnd = Math.min(viewEndUs, pulseIndex.ends[i]);
        if (pEnd <= pStart) continue;
        const x0 = PAD_X + ((pStart - viewStartUs) / spanUs) * plotW;
        const x1 = PAD_X + ((pEnd - viewStartUs) / spanUs) * plotW;
        const y = pulses[i] > 0 ? highY : lowY;
        if (!started) {
          targetCtx.moveTo(x0, y);
          started = true;
        } else {
          targetCtx.lineTo(x0, y);
        }
        targetCtx.lineTo(x1, y);
      }
      targetCtx.stroke();
      return;
    }

    // Decimate dense pulses per horizontal pixel column into high/low presence plus entry/exit levels.
    const colScale = maxColumns / spanUs;
    let started = false;
    let curCol = -1;
    let colHasHigh = false;
    let colHasLow = false;
    let colEntryY = 0;
    let colExitY = 0;

    const flushColumn = () => {
      if (curCol < 0) return;
      const x = PAD_X + ((curCol + 0.5) / maxColumns) * plotW;
      if (!started) {
        targetCtx.moveTo(x, colEntryY);
        started = true;
      } else {
        targetCtx.lineTo(x, colEntryY);
      }
      if (colHasHigh && colHasLow) {
        const otherY = colEntryY === highY ? lowY : highY;
        targetCtx.lineTo(x, otherY);
        if (colExitY !== otherY) {
          targetCtx.lineTo(x, colExitY);
        }
      }
    };

    const startColumn = (col, y) => {
      curCol = col;
      colHasHigh = y === highY;
      colHasLow = y === lowY;
      colEntryY = y;
      colExitY = y;
    };

    for (let i = startIdx; i <= endIdx; i++) {
      const pStart = Math.max(viewStartUs, pulseIndex.starts[i]);
      const pEnd = Math.min(viewEndUs, pulseIndex.ends[i]);
      if (pEnd <= pStart) continue;
      const y = pulses[i] > 0 ? highY : lowY;
      const c0 = Math.max(
        0,
        Math.min(maxColumns - 1, Math.floor((pStart - viewStartUs) * colScale)),
      );
      const c1 = Math.max(0, Math.min(maxColumns - 1, Math.floor((pEnd - viewStartUs) * colScale)));

      if (curCol < 0) {
        startColumn(c0, y);
      } else if (c0 !== curCol) {
        flushColumn();
        startColumn(c0, y);
      } else {
        if (y === highY) colHasHigh = true;
        else colHasLow = true;
        colExitY = y;
      }

      if (c1 > curCol) {
        flushColumn();
        startColumn(c1, y);
      }
    }
    flushColumn();
    targetCtx.stroke();
  }

  function lowerBound(arr, target, getValue) {
    let lo = 0;
    let hi = arr.length;
    while (lo < hi) {
      const mid = (lo + hi) >>> 1;
      if (getValue(arr[mid]) < target) lo = mid + 1;
      else hi = mid;
    }
    return lo;
  }

  function drawSliceOverlay(
    targetCtx,
    h,
    highY,
    lowY,
    plotW,
    viewStartUs,
    viewEndUs,
    spanUs,
    colors,
  ) {
    const { gapSpans = [], packetBoundariesUs = [], bitSpans = [] } = sliceOverlay;
    const canFillRect = typeof targetCtx.fillRect === "function";
    const canFillText = typeof targetCtx.fillText === "function";
    const canSetLineDash = typeof targetCtx.setLineDash === "function";

    if (gapSpans.length && canFillRect) {
      const startIdx = lowerBound(gapSpans, viewStartUs, (g) => g.endUs);
      if (startIdx < gapSpans.length && gapSpans[startIdx].startUs <= viewEndUs) {
        targetCtx.fillStyle = colors.overlayGap;
        for (let i = startIdx; i < gapSpans.length; i++) {
          const g = gapSpans[i];
          if (g.startUs > viewEndUs) break;
          if (g.endUs < viewStartUs) continue;
          const x0 = PAD_X + ((Math.max(viewStartUs, g.startUs) - viewStartUs) / spanUs) * plotW;
          const x1 = PAD_X + ((Math.min(viewEndUs, g.endUs) - viewStartUs) / spanUs) * plotW;
          if (x1 > x0) targetCtx.fillRect(x0, 0, x1 - x0, h);
        }
      }
    }

    if (packetBoundariesUs.length) {
      const startIdx = lowerBound(packetBoundariesUs, viewStartUs, (t) => t);
      if (startIdx < packetBoundariesUs.length && packetBoundariesUs[startIdx] <= viewEndUs) {
        targetCtx.strokeStyle = colors.overlayDivider;
        targetCtx.lineWidth = 1;
        if (canSetLineDash) targetCtx.setLineDash([4, 3]);
        for (let i = startIdx; i < packetBoundariesUs.length; i++) {
          const tUs = packetBoundariesUs[i];
          if (tUs > viewEndUs) break;
          const x = PAD_X + ((tUs - viewStartUs) / spanUs) * plotW;
          targetCtx.beginPath();
          targetCtx.moveTo(x, 0);
          targetCtx.lineTo(x, h);
          targetCtx.stroke();
        }
        if (canSetLineDash) targetCtx.setLineDash([]);
      }
    }

    if (bitSpans.length && (canFillRect || canFillText)) {
      const startIdx = lowerBound(bitSpans, viewStartUs, (b) => b.endUs);
      if (startIdx < bitSpans.length && bitSpans[startIdx].startUs <= viewEndUs) {
        targetCtx.font = '600 10px ui-monospace, "SF Mono", Menlo, Consolas, monospace';
        targetCtx.textAlign = "center";
        targetCtx.textBaseline = "top";
        for (let i = startIdx; i < bitSpans.length; i++) {
          const b = bitSpans[i];
          if (b.startUs > viewEndUs) break;
          if (b.endUs < viewStartUs) continue;
          const x0 = PAD_X + ((Math.max(viewStartUs, b.startUs) - viewStartUs) / spanUs) * plotW;
          const x1 = PAD_X + ((Math.min(viewEndUs, b.endUs) - viewStartUs) / spanUs) * plotW;
          const bw = x1 - x0;
          if (bw < 12) continue;
          if (i % 2 === 1 && canFillRect) {
            targetCtx.fillStyle = colors.overlayBitBg;
            targetCtx.fillRect(x0, highY - 4, bw, lowY - highY + 8);
          }
          if (canFillText) {
            targetCtx.fillStyle = colors.overlayBit;
            targetCtx.fillText(b.bit, (x0 + x1) / 2, 6);
          }
        }
      }
    }
  }

  function drawBaseLayer(targetCtx, w, h, dpr, colors) {
    targetCtx.setTransform(dpr, 0, 0, dpr, 0, 0);
    targetCtx.clearRect(0, 0, w, h);

    const highY = 24;
    const lowY = h - 20;

    // Horizontal reference grid lines
    targetCtx.strokeStyle = colors.grid;
    targetCtx.lineWidth = 1;
    for (const y of [highY, Math.round((highY + lowY) / 2), lowY]) {
      targetCtx.beginPath();
      targetCtx.moveTo(0, y + 0.5);
      targetCtx.lineTo(w, y + 0.5);
      targetCtx.stroke();
    }

    if (!pulses.length || pulseIndex.totalUs <= 0) return;

    const plotW = Math.max(1, w - PAD_X * 2);
    const spanUs = visibleSpanUs();
    const viewStartUs = panUs;
    const viewEndUs = panUs + spanUs;

    targetCtx.strokeStyle = colors.wave;
    targetCtx.lineWidth = 1.75;
    targetCtx.lineJoin = "miter";
    drawWaveformPath(targetCtx, plotW, dpr, highY, lowY, viewStartUs, viewEndUs, spanUs);

    // Optional slice overlay (gap shading, packet boundaries, and bit labels when legible)
    if (sliceOverlay && spanUs > 0) {
      drawSliceOverlay(targetCtx, h, highY, lowY, plotW, viewStartUs, viewEndUs, spanUs, colors);
    }
  }

  function render(rect = getCanvasRect()) {
    updateControls();
    if (!canvas) return;
    let ctx = null;
    try {
      ctx = canvas.getContext("2d");
    } catch {
      ctx = null;
    }
    if (!ctx) return;

    const w = Math.max(1, Math.floor(rect.width || 600));
    const h = Math.max(1, Math.floor(rect.height || 108));
    const dpr = (typeof window !== "undefined" && window.devicePixelRatio) || 1;
    const targetW = Math.round(w * dpr);
    const targetH = Math.round(h * dpr);
    if (canvas.width !== targetW || canvas.height !== targetH) {
      canvas.width = targetW;
      canvas.height = targetH;
    }

    const colors = getThemeColors();
    const canCacheBase = typeof ctx.drawImage === "function" && ensureBaseCanvas(targetW, targetH);
    if (canCacheBase) {
      const nextKey = `${dataVersion}|${overlayVersion}|${zoom}|${panUs}|${w}|${h}|${dpr}|${colors.wave}|${colors.grid}|${colors.overlayGap}|${colors.overlayDivider}|${colors.overlayBit}|${colors.overlayBitBg}`;
      if (baseCacheKey !== nextKey) {
        drawBaseLayer(baseCtx, w, h, dpr, colors);
        baseCacheKey = nextKey;
      }
      ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
      ctx.clearRect(0, 0, w, h);
      ctx.drawImage(baseCanvas, 0, 0, w, h);
    } else {
      drawBaseLayer(ctx, w, h, dpr, colors);
    }

    if (!pulses.length || pulseIndex.totalUs <= 0) return;

    // Active pulse marker line (pointer hover or keyboard selection)
    const markerX = getActiveMarkerX(w);
    if (markerX !== null && markerX >= PAD_X && markerX <= w - PAD_X) {
      ctx.strokeStyle = colors.marker;
      ctx.lineWidth = 1;
      const canSetLineDash = typeof ctx.setLineDash === "function";
      if (canSetLineDash) ctx.setLineDash([3, 3]);
      ctx.beginPath();
      ctx.moveTo(markerX, 0);
      ctx.lineTo(markerX, h);
      ctx.stroke();
      if (canSetLineDash) ctx.setLineDash([]);
    }
  }

  function draw() {
    invalidateBounds();
    invalidateColors();
    render();
  }

  function applyZoomChange(nextZoom, anchorRatio = 0.5) {
    if (!pulses.length) return false;
    const clamped = Math.max(MIN_ZOOM, Math.min(MAX_ZOOM, nextZoom));
    if (clamped === zoom) return false;
    const oldSpan = visibleSpanUs();
    const anchorTime = panUs + oldSpan * anchorRatio;
    zoom = clamped;
    const newSpan = visibleSpanUs();
    panUs = anchorTime - newSpan * anchorRatio;
    clampPan();
    return true;
  }

  function setZoom(nextZoom, anchorRatio = 0.5) {
    hasPendingWheel = false;
    pendingWheelFactor = 1;
    pendingWheelClientX = null;
    if (!applyZoomChange(nextZoom, anchorRatio)) return;
    render();
    updateTooltip();
    announce(`Zoom ${formatZoomLabel(zoom)}`);
  }

  function resetView() {
    cancelPendingFrame();
    zoom = 1;
    panUs = 0;
    hideTooltip();
    render();
    if (pulses.length) announce("View reset to 1x");
  }

  function panByFraction(fraction) {
    if (!pulses.length || zoom <= 1) return;
    const prevPan = panUs;
    panUs += visibleSpanUs() * fraction;
    clampPan();
    render();
    updateTooltip();
    if (panUs !== prevPan) {
      const maxPan = getMaxPanUs();
      const pct = maxPan > 0 ? Math.round((panUs / maxPan) * 100) : 0;
      announce(`Panned to ${pct}%`);
    }
  }

  function selectPulse(nextIdx) {
    if (!pulses.length) return;
    cancelPendingFrame();
    const clamped = Math.max(0, Math.min(pulses.length - 1, nextIdx));
    selectedPulseIdx = clamped;
    hover = null;
    if (zoom > 1) {
      const span = visibleSpanUs();
      const pStart = pulseIndex.starts[clamped];
      const pEnd = pulseIndex.ends[clamped];
      if (pStart < panUs || pEnd > panUs + span) {
        const pMid = (pStart + pEnd) / 2;
        panUs = pMid - span / 2;
        clampPan();
      }
    }
    render();
    updateTooltip();
    const val = pulses[clamped];
    const polarity = val > 0 ? "high" : "low";
    announce(`Pulse ${clamped + 1} of ${pulses.length}, ${polarity}, ${formatPulseDuration(val)}`);
  }

  function applyActiveSignal({ preserveView = false } = {}) {
    cancelPendingFrame();
    const sig = signals[activeIndex] || null;
    pulses = sig ? sig.pulses : [];
    pulseIndex = buildPulseIndex(pulses);
    dataVersion++;
    invalidateBaseCache();
    if (preserveView) {
      zoom = Math.max(MIN_ZOOM, Math.min(MAX_ZOOM, zoom));
      clampPan();
    } else {
      zoom = 1;
      panUs = 0;
    }
    hideTooltip();
    if (metaEl) metaEl.textContent = sig ? sig.metadataText : "";
    if (stage) stage.hidden = !pulses.length;
    if (emptyEl) emptyEl.hidden = pulses.length > 0;
    if (canvas) {
      canvas.setAttribute(
        "aria-label",
        sig ? `Signal waveform preview: ${sig.metadataText}` : "Signal waveform preview",
      );
    }
    if (typeof onSignalChange === "function") {
      suppressOverlayRender = true;
      try {
        onSignalChange(sig, activeIndex);
      } finally {
        suppressOverlayRender = false;
      }
    }
    render();
  }

  function setSliceOverlay(overlay) {
    const nextOverlay = overlay || null;
    if (nextOverlay === sliceOverlay) return;
    sliceOverlay = nextOverlay;
    overlayVersion++;
    if (!suppressOverlayRender) {
      render();
    }
  }

  function setParsed(parsed, { emptyMessage = "", preserveView = false } = {}) {
    cancelPendingFrame();
    invalidateBounds();
    invalidateColors();
    invalidateBaseCache();
    signals = parsed && Array.isArray(parsed.signals) ? parsed.signals : [];
    if (preserveView && signals.length) {
      activeIndex = Math.max(0, Math.min(activeIndex, signals.length - 1));
    } else {
      activeIndex = 0;
    }
    if (statusEl) statusEl.textContent = "";

    if (signalSelect) {
      signalSelect.innerHTML = "";
      if (signals.length > 1) {
        signals.forEach((sig, idx) => {
          const opt = document.createElement("option");
          opt.value = String(idx);
          opt.textContent = sig.name || `Signal ${idx + 1}`;
          signalSelect.append(opt);
        });
        signalSelect.value = String(activeIndex);
        signalSelect.hidden = false;
      } else {
        signalSelect.hidden = true;
      }
    }

    if (signals.length) {
      applyActiveSignal({ preserveView });
    } else {
      pulses = [];
      pulseIndex = buildPulseIndex([]);
      dataVersion++;
      zoom = 1;
      panUs = 0;
      hideTooltip();
      if (metaEl) metaEl.textContent = (parsed && parsed.metadataText) || "";
      if (stage) stage.hidden = true;
      if (emptyEl) {
        emptyEl.textContent =
          emptyMessage ||
          "No raw pulse timings found in this file. Only RAW captures can be plotted.";
        emptyEl.hidden = false;
      }
      updateControls();
    }
  }

  function pointerToTimeUs(clientX, rect = getCanvasRect()) {
    const w = Math.max(1, rect.width || 600);
    const x = clientX - rect.left;
    const plotW = Math.max(1, w - PAD_X * 2);
    const ratio = (x - PAD_X) / plotW;
    return { x, ratio, timeUs: panUs + ratio * visibleSpanUs() };
  }

  function flushPendingFrame() {
    rafId = null;
    const doWheel = hasPendingWheel;
    const wheelFactor = pendingWheelFactor;
    const wheelClientX = pendingWheelClientX;
    const pointerClientX = pendingPointerClientX;
    hasPendingWheel = false;
    pendingWheelFactor = 1;
    pendingWheelClientX = null;
    pendingPointerClientX = null;

    if (!pulses.length) return;

    const rect = getCanvasRect();
    let needsDraw = false;
    let zoomChanged = false;

    if (doWheel && wheelClientX !== null) {
      const { ratio } = pointerToTimeUs(wheelClientX, rect);
      const clampedRatio = Math.max(0, Math.min(1, ratio));
      if (applyZoomChange(zoom * wheelFactor, clampedRatio)) {
        needsDraw = true;
        zoomChanged = true;
      }
    }

    if (pointerClientX !== null) {
      const plotW = Math.max(1, (rect.width || 600) - PAD_X * 2);
      if (dragging) {
        const dx = pointerClientX - dragStartX;
        const deltaUs = -(dx / plotW) * visibleSpanUs();
        panUs = dragStartPanUs + deltaUs;
        clampPan();
      }
      const { x, timeUs } = pointerToTimeUs(pointerClientX, rect);
      const pulseIdx = findPulseAtTime(pulseIndex, timeUs);
      hover = pulseIdx >= 0 ? { x, pulseIdx } : null;
      needsDraw = true;
    }

    if (needsDraw) {
      render(rect);
      updateTooltip();
      if (zoomChanged) announce(`Zoom ${formatZoomLabel(zoom)}`);
    }
  }

  function requestInteractionFrame() {
    if (rafId != null) return;
    const id = scheduleFrame(flushPendingFrame);
    if (id == null) {
      flushPendingFrame();
    } else {
      rafId = id;
    }
  }

  if (typeof ResizeObserver === "function" && canvas) {
    try {
      const ro = new ResizeObserver(() => {
        invalidateBounds();
        if (pulses.length) render();
      });
      ro.observe(canvas);
    } catch {
      /* ignore in minimal test mocks */
    }
  }

  const matchMediaFn =
    typeof window !== "undefined" && typeof window.matchMedia === "function"
      ? window.matchMedia.bind(window)
      : typeof matchMedia === "function"
        ? matchMedia
        : null;
  if (matchMediaFn) {
    const onThemeChange = () => {
      invalidateColors();
      invalidateBaseCache();
      if (pulses.length) render();
    };
    for (const query of ["(prefers-color-scheme: dark)", "(forced-colors: active)"]) {
      try {
        const mql = matchMediaFn(query);
        if (mql && typeof mql.addEventListener === "function") {
          mql.addEventListener("change", onThemeChange);
        } else if (mql && typeof mql.addListener === "function") {
          mql.addListener(onThemeChange);
        }
      } catch {
        /* ignore in minimal test mocks */
      }
    }
  }

  if (panLeftBtn) panLeftBtn.addEventListener("click", () => panByFraction(-0.2));
  if (panRightBtn) panRightBtn.addEventListener("click", () => panByFraction(0.2));
  if (zoomInBtn) zoomInBtn.addEventListener("click", () => setZoom(zoom * 2));
  if (zoomOutBtn) zoomOutBtn.addEventListener("click", () => setZoom(zoom / 2));
  if (resetBtn) resetBtn.addEventListener("click", resetView);
  if (signalSelect) {
    signalSelect.addEventListener("change", () => {
      const idx = parseInt(signalSelect.value, 10);
      if (Number.isFinite(idx) && idx >= 0 && idx < signals.length) {
        activeIndex = idx;
        applyActiveSignal();
        const sig = signals[activeIndex];
        if (sig) {
          const name = sig.name || `Signal ${activeIndex + 1}`;
          announce(
            sig.metadataText
              ? `Selected signal ${name}: ${sig.metadataText}`
              : `Selected signal ${name}`,
          );
        }
      }
    });
  }

  if (canvas) {
    canvas.addEventListener("pointerdown", (e) => {
      invalidateBounds();
      if (!pulses.length || zoom <= 1) return;
      dragging = true;
      dragStartX = e.clientX;
      dragStartPanUs = panUs;
      if (typeof canvas.setPointerCapture === "function") {
        try {
          canvas.setPointerCapture(e.pointerId);
        } catch {
          /* ignore in synthetic events */
        }
      }
      updateControls();
    });

    canvas.addEventListener("pointermove", (e) => {
      if (!pulses.length) return;
      pendingPointerClientX = e.clientX;
      requestInteractionFrame();
    });

    const endDrag = () => {
      if (!dragging) return;
      dragging = false;
      updateControls();
    };
    canvas.addEventListener("pointerup", endDrag);
    canvas.addEventListener("pointercancel", endDrag);
    canvas.addEventListener("pointerleave", () => {
      cancelPendingFrame();
      endDrag();
      hover = null;
      updateTooltip();
      render();
    });

    canvas.addEventListener(
      "wheel",
      (e) => {
        if (!pulses.length) return;
        e.preventDefault();
        const factor = e.deltaY < 0 ? 1.5 : 1 / 1.5;
        pendingWheelFactor *= factor;
        pendingWheelClientX = e.clientX;
        hasPendingWheel = true;
        requestInteractionFrame();
      },
      { passive: false },
    );

    canvas.addEventListener("keydown", (e) => {
      if (!pulses.length) return;
      if (e.key === "+" || e.key === "=") {
        e.preventDefault();
        setZoom(zoom * 2);
      } else if (e.key === "-" || e.key === "_") {
        e.preventDefault();
        setZoom(zoom / 2);
      } else if (e.key === "0") {
        e.preventDefault();
        resetView();
      } else if (e.key === "ArrowLeft") {
        e.preventDefault();
        panByFraction(-0.2);
      } else if (e.key === "ArrowRight") {
        e.preventDefault();
        panByFraction(0.2);
      } else if (e.key === "]") {
        e.preventDefault();
        selectPulse(selectedPulseIdx < 0 ? 0 : selectedPulseIdx + 1);
      } else if (e.key === "[") {
        e.preventDefault();
        selectPulse(selectedPulseIdx < 0 ? 0 : selectedPulseIdx - 1);
      } else if (e.key === "PageDown") {
        e.preventDefault();
        selectPulse(selectedPulseIdx < 0 ? 0 : selectedPulseIdx + PAGE_STEP);
      } else if (e.key === "PageUp") {
        e.preventDefault();
        selectPulse(selectedPulseIdx < 0 ? 0 : selectedPulseIdx - PAGE_STEP);
      } else if (e.key === "Home") {
        e.preventDefault();
        selectPulse(0);
      } else if (e.key === "End") {
        e.preventDefault();
        selectPulse(pulses.length - 1);
      } else if (e.key === "Escape") {
        if (hover !== null || selectedPulseIdx >= 0 || (tooltip && !tooltip.hidden)) {
          e.preventDefault();
          e.stopPropagation();
          cancelPendingFrame();
          hideTooltip();
          render();
        }
      }
    });
  }

  return {
    setParsed,
    setSliceOverlay,
    draw,
    setZoom,
    resetView,
    getActiveSignal: () => signals[activeIndex] || null,
    getState: () => ({
      zoom,
      panUs,
      pulseCount: pulses.length,
      signalCount: signals.length,
      activeIndex,
      selectedPulseIdx,
    }),
  };
}
