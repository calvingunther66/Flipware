// Standalone offline Pulse Plotter and Protocol Slicer page controller.
// Runs in any browser without Web Serial or a connected Flipper Zero.
// SPDX-License-Identifier: GPL-3.0-or-later

import {
  isInspectableSignalFile,
  isRiflBinary,
  parseSignalFile,
  createWaveformViewer,
} from "./flipper/signal-preview.js";
import {
  PLOTTER_HANDOFF_KEY,
  MAX_PLOTTER_BYTES,
  getSlicerConfig,
  hasNulByte,
  autoDetectPulseSettings,
  slicePulses,
} from "./flipper/pulse-slicer.js";
import { analyzePulses } from "./flipper/pulse-analyzer.js";
import { announcePolite } from "./a11y-announce.js";
import { transferFocus } from "./flipper/focus.js";

const $ = (id) => document.getElementById(id);

function track(event, params) {
  if (typeof window.gtag === "function") {
    try {
      window.gtag("event", event, params || {});
    } catch {
      /* ignore analytics failures */
    }
  }
}

function formatBytes(n) {
  const num = Number(n);
  if (!Number.isFinite(num) || num < 0) return "0 B";
  if (num < 1024) return `${Math.round(num)} B`;
  if (num < 1024 * 1024) return `${(num / 1024).toFixed(1).replace(/\.0$/, "")} KB`;
  return `${(num / (1024 * 1024)).toFixed(2).replace(/\.00$/, "")} MB`;
}

function formatDurationUs(us) {
  const n = Number(us);
  if (!Number.isFinite(n) || n <= 0) return "0 µs";
  if (n >= 1_000_000) return `${(n / 1_000_000).toFixed(3).replace(/\.?0+$/, "")} s`;
  if (n >= 1000) return `${(n / 1000).toFixed(2).replace(/\.?0+$/, "")} ms`;
  return `${Math.round(n)} µs`;
}

function setMessage(id, text, cls = "") {
  const el = $(id);
  if (!el) return;
  el.textContent = text || "";
  if (id === "plotter-status") {
    el.className = cls ? `status ${cls}` : "status";
  }
}

async function copyText(text, statusId) {
  const statusEl = $(statusId);
  if (!text) return;
  if (!navigator.clipboard || typeof navigator.clipboard.writeText !== "function") {
    if (statusEl) statusEl.textContent = "Copy failed";
    return;
  }
  try {
    await navigator.clipboard.writeText(text);
    if (statusEl) statusEl.textContent = "Copied";
  } catch {
    if (statusEl) statusEl.textContent = "Copy failed";
  }
}

function base64ToBytes(base64) {
  if (typeof base64 !== "string") return null;
  try {
    const binary = atob(base64);
    const bytes = new Uint8Array(binary.length);
    for (let i = 0; i < binary.length; i++) {
      bytes[i] = binary.charCodeAt(i);
    }
    return bytes;
  } catch {
    return null;
  }
}

function init() {
  const state = {
    filename: "",
    path: "",
    source: "",
    byteLength: 0,
    parsed: null,
    activeSignal: null,
    activePulses: [],
    activeDetected: null,
    lastSlice: null,
    lastAnalysis: null,
    showOverlay: true,
  };
  const analysisCache = new WeakMap();

  let viewer = null;

  function renderSliceOutput(result) {
    state.lastSlice = result;
    const summary = result.summary;

    $("stat-packets").textContent = String(summary.packetCount);
    $("stat-bits").textContent = String(summary.totalBits);
    $("stat-pulses").textContent = String(summary.pulseCount);
    $("stat-duration").textContent = formatDurationUs(summary.totalDurationUs);
    $("stat-marks").textContent = summary.markCount
      ? `${summary.markMinUs} / ${summary.markMedianUs} / ${summary.markMaxUs} µs`
      : "—";
    $("stat-spaces").textContent = summary.spaceCount
      ? `${summary.spaceMinUs} / ${summary.spaceMedianUs} / ${summary.spaceMaxUs} µs`
      : "—";

    const binCode = $("slicer-binary").querySelector("code");
    const hexCode = $("slicer-hex").querySelector("code");
    const hasBits = result.totalBits > 0;
    binCode.textContent = hasBits
      ? result.binary
      : "No bits decoded with current timing thresholds.";
    hexCode.textContent = hasBits ? result.hex : "—";

    $("copy-binary-btn").disabled = !hasBits;
    $("copy-hex-btn").disabled = !hasBits;
    $("copy-binary-status").textContent = "";
    $("copy-hex-status").textContent = "";

    if (viewer) {
      viewer.setSliceOverlay(state.showOverlay ? result.overlay : null);
    }
  }

  function renderDiagnostics(analysis) {
    state.lastAnalysis = analysis;
    const badge = $("diagnostics-dc-bias-badge");
    const summaryMeta = $("diagnostics-summary-meta");
    const biasEl = $("diagnostics-dc-bias");
    const biasDetail = $("diagnostics-dc-bias-detail");
    const modSummary = $("diagnostics-modulation-summary");
    const modNotes = $("diagnostics-modulation-notes");
    const tbody = $("diagnostics-histogram-body");
    const rfrawNote = $("diagnostics-rfraw-note");
    const aab1Code = $("diagnostics-rfraw-aab1")?.querySelector("code");
    const aab0Code = $("diagnostics-rfraw-aab0")?.querySelector("code");
    const aab1Btn = $("copy-rfraw-aab1-btn");
    const aab0Btn = $("copy-rfraw-aab0-btn");
    const aab1Status = $("copy-rfraw-aab1-status");
    const aab0Status = $("copy-rfraw-aab0-status");

    if (aab1Status) aab1Status.textContent = "";
    if (aab0Status) aab0Status.textContent = "";

    if (!analysis || !analysis.pulseCount) {
      if (badge) {
        badge.textContent = "";
        badge.className = "plotter-badge";
      }
      if (summaryMeta) summaryMeta.textContent = "";
      if (biasEl) biasEl.textContent = "—";
      if (biasDetail) biasDetail.textContent = "";
      if (modSummary) modSummary.textContent = "—";
      if (modNotes) modNotes.replaceChildren();
      if (tbody) tbody.replaceChildren();
      if (rfrawNote) {
        rfrawNote.textContent = "";
        rfrawNote.hidden = true;
      }
      if (aab1Code) aab1Code.textContent = "—";
      if (aab0Code) aab0Code.textContent = "—";
      if (aab1Btn) aab1Btn.disabled = true;
      if (aab0Btn) aab0Btn.disabled = true;
      return;
    }

    const { dcBias, modulation, histograms, rfraw } = analysis;

    if (badge) {
      badge.textContent = dcBias.percent !== null ? `DC bias ${dcBias.label}` : "";
      badge.className =
        dcBias.severity && dcBias.severity !== "none"
          ? `plotter-badge diagnostics-bias-${dcBias.severity}`
          : "plotter-badge";
    }

    if (summaryMeta) {
      const totalBins = histograms.timings.length;
      const binLabel = totalBins === 1 ? "timing bin" : "timing bins";
      summaryMeta.textContent = `${totalBins} ${binLabel}`;
    }

    if (biasEl) biasEl.textContent = dcBias.label;
    if (biasDetail) {
      biasDetail.textContent =
        dcBias.percent !== null
          ? `Mean mark ${dcBias.markMeanUs} µs vs mean gap ${dcBias.spaceMeanUs} µs (${dcBias.skewUs >= 0 ? "+" : ""}${dcBias.skewUs} µs skew)`
          : "Requires both marks and spaces to compute pulse/gap skew.";
    }

    if (modSummary) modSummary.textContent = modulation.summary || "—";
    if (modNotes) {
      modNotes.replaceChildren();
      for (const noteText of modulation.notes || []) {
        const li = document.createElement("li");
        li.textContent = noteText;
        modNotes.appendChild(li);
      }
    }

    if (tbody) {
      tbody.replaceChildren();
      const categories = [
        { label: "Pulses (marks)", bins: histograms.pulses },
        { label: "Gaps (spaces)", bins: histograms.gaps },
        { label: "Periods", bins: histograms.periods },
        { label: "All timings", bins: histograms.timings },
      ];
      let renderedRows = 0;
      for (const cat of categories) {
        const maxRows = 12;
        const shown = cat.bins.slice(0, maxRows);
        for (const bin of shown) {
          const tr = document.createElement("tr");
          const cells = [
            cat.label,
            `${bin.count} (${bin.share}%)`,
            String(bin.meanUs),
            String(bin.stdDevUs),
            String(bin.minUs),
            String(bin.maxUs),
          ];
          for (const text of cells) {
            const td = document.createElement("td");
            td.textContent = text;
            tr.appendChild(td);
          }
          tbody.appendChild(tr);
          renderedRows += 1;
        }
        if (cat.bins.length > maxRows) {
          const tr = document.createElement("tr");
          tr.className = "diagnostics-more-row";
          const td = document.createElement("td");
          td.colSpan = 6;
          td.textContent = `${cat.label}: ${cat.bins.length - maxRows} additional bins omitted`;
          tr.appendChild(td);
          tbody.appendChild(tr);
        }
      }
      if (!renderedRows) {
        const tr = document.createElement("tr");
        const td = document.createElement("td");
        td.colSpan = 6;
        td.textContent = "No timing clusters available.";
        tr.appendChild(td);
        tbody.appendChild(tr);
      }
    }

    if (rfrawNote) {
      if (rfraw.note) {
        rfrawNote.textContent = rfraw.note;
        rfrawNote.hidden = false;
      } else {
        rfrawNote.textContent = "";
        rfrawNote.hidden = true;
      }
    }

    if (aab1Code) {
      aab1Code.textContent = rfraw.aab1Available
        ? rfraw.aab1
        : rfraw.aab1Note || "Unavailable for this capture.";
    }
    if (aab0Code) {
      aab0Code.textContent = rfraw.aab0Available
        ? rfraw.aab0
        : rfraw.aab0Note || "Unavailable for this capture.";
    }
    if (aab1Btn) aab1Btn.disabled = !rfraw.aab1Available;
    if (aab0Btn) aab0Btn.disabled = !rfraw.aab0Available;
  }

  function updateSlicerFieldLabels(modulation) {
    const cfg = getSlicerConfig(modulation);
    const shortLabel = $("slicer-short-label");
    const longLabel = $("slicer-long-label");
    const syncLabel = $("slicer-sync-label");
    const gapLabel = $("slicer-gap-label");
    const longInput = $("slicer-long");
    const hintEl = $("slicer-modulation-hint");

    if (shortLabel) shortLabel.textContent = cfg.params.shortLabel;
    if (longLabel) longLabel.textContent = cfg.params.longLabel;
    if (syncLabel) syncLabel.textContent = cfg.params.syncLabel;
    if (gapLabel) gapLabel.textContent = cfg.params.gapLabel;
    if (longInput) {
      const longRequired = Boolean(cfg.params.longRequired);
      longInput.disabled = !longRequired;
      longInput.required = longRequired;
      if (longRequired) {
        longInput.setAttribute("min", "1");
      } else {
        longInput.removeAttribute("min");
      }
    }
    if (hintEl) hintEl.textContent = cfg.params.hint;
  }

  function applyDetectedDefaults(pulses) {
    const detected = autoDetectPulseSettings(pulses);
    $("slicer-modulation").value = detected.modulation;
    updateSlicerFieldLabels(detected.modulation);
    $("slicer-short").value = String(detected.shortUs || 0);
    $("slicer-long").value = String(detected.longUs || 0);
    $("slicer-sync").value = String(detected.syncUs || 0);
    $("slicer-gap").value = String(detected.gapUs || 0);
    $("slicer-detected-badge").textContent = pulses.length
      ? `Auto-detected: ${detected.modulation}`
      : "";
    return detected;
  }

  function runSliceFromInputs() {
    if (!state.activePulses.length) {
      renderSliceOutput(slicePulses([], {}));
      return;
    }
    const modulation = $("slicer-modulation").value;
    const shortUs = Number($("slicer-short").value);
    const longInput = $("slicer-long");
    const syncUs = Number($("slicer-sync").value);
    const gapUs = Number($("slicer-gap").value);

    const options = {
      modulation,
      shortUs,
      syncUs,
      gapUs,
    };
    if (longInput && !longInput.disabled) {
      options.longUs = Number(longInput.value);
    }

    const result = slicePulses(state.activePulses, options);
    renderSliceOutput(result);
  }

  function ensureDiagnostics() {
    if (!state.activePulses.length) {
      renderDiagnostics(null);
      return null;
    }
    let analysis =
      state.activeSignal && analysisCache.has(state.activeSignal)
        ? analysisCache.get(state.activeSignal)
        : null;
    if (!analysis) {
      analysis = analyzePulses(state.activePulses, {
        meta: state.activeSignal,
        detected: state.activeDetected,
      });
      if (state.activeSignal) {
        analysisCache.set(state.activeSignal, analysis);
      }
    }
    if (state.lastAnalysis !== analysis) {
      renderDiagnostics(analysis);
    }
    return analysis;
  }

  function handleSignalChange(sig) {
    state.activeSignal = sig || null;
    state.activePulses = sig && Array.isArray(sig.pulses) ? sig.pulses : [];
    state.activeDetected = null;
    const slicerPanel = $("plotter-slicer-panel");
    if (slicerPanel) slicerPanel.hidden = !state.activePulses.length;
    if (state.activePulses.length) {
      state.activeDetected = applyDetectedDefaults(state.activePulses);
      runSliceFromInputs();
      const diagPanel = $("diagnostics-panel");
      if (diagPanel && diagPanel.open) {
        ensureDiagnostics();
      } else {
        renderDiagnostics(null);
      }
    } else {
      renderSliceOutput(slicePulses([], {}));
      renderDiagnostics(null);
    }
  }

  viewer = createWaveformViewer({
    stage: $("waveform-stage"),
    canvas: $("waveform-canvas"),
    tooltip: $("waveform-tooltip"),
    tooltipDot: $("waveform-tooltip-dot"),
    tooltipText: $("waveform-tooltip-text"),
    metaEl: $("waveform-meta"),
    emptyEl: $("waveform-empty"),
    signalSelect: $("waveform-signal-select"),
    panLeftBtn: $("waveform-pan-left"),
    panRightBtn: $("waveform-pan-right"),
    zoomInBtn: $("waveform-zoom-in"),
    zoomOutBtn: $("waveform-zoom-out"),
    resetBtn: $("waveform-reset"),
    statusEl: $("waveform-status"),
    onAnnounce: (msg) => announcePolite(msg, { debounceMs: 120 }),
    onSignalChange: handleSignalChange,
  });

  function clearCapture() {
    state.filename = "";
    state.path = "";
    state.source = "";
    state.byteLength = 0;
    state.parsed = null;
    state.activeSignal = null;
    state.activePulses = [];
    state.activeDetected = null;
    state.lastSlice = null;
    state.lastAnalysis = null;
    const diagPanel = $("diagnostics-panel");
    if (diagPanel) diagPanel.open = false;
    renderDiagnostics(null);
    $("plotter-dropzone").hidden = false;
    transferFocus($("plotter-file-bar"), $("plotter-pick-btn"));
    $("plotter-file-bar").hidden = true;
    $("plotter-workspace").hidden = true;
    $("plotter-file-input").value = "";
    setMessage("plotter-status", "");
    setMessage("plotter-error", "");
    viewer.setSliceOverlay(null);
  }

  function loadSignalText({
    filename,
    text = "",
    bytes = null,
    byteLength,
    source = "Local file",
    path = "",
  }) {
    setMessage("plotter-error", "");
    const isRifl = bytes instanceof Uint8Array && isRiflBinary(bytes);
    const parsed = parseSignalFile(isRifl ? bytes : text, filename);
    state.filename = filename;
    state.path = path;
    state.source = source;
    state.byteLength = byteLength;
    state.parsed = parsed;

    $("plotter-file-bar").hidden = false;
    transferFocus($("plotter-dropzone"), $("plotter-replace-btn"));
    $("plotter-dropzone").hidden = true;
    $("plotter-file-name").textContent = path || filename;
    $("plotter-file-meta").textContent = isRifl
      ? `${formatBytes(byteLength)} · Binary RIFL`
      : `${formatBytes(byteLength)} · UTF-8`;
    $("plotter-file-source").textContent = source;
    $("plotter-workspace").hidden = false;

    const emptyMessage = isRifl
      ? parsed.error || "Could not decode binary RIFL pulse timings from this file."
      : "No raw pulse timings found in this file. Only text-encoded RAW_Data (.sub), raw Infrared (.ir), or text/binary RIFL .ask.raw / .psk.raw pulse captures can be plotted and sliced.";
    viewer.setParsed(parsed, { emptyMessage });

    if (!parsed.hasWaveform) {
      handleSignalChange(null);
      setMessage(
        "plotter-status",
        isRifl
          ? `Loaded "${filename}", but it does not contain valid RIFL pulse timings.`
          : `Loaded "${filename}", but it does not contain RAW pulse timings.`,
        "",
      );
    } else {
      setMessage(
        "plotter-status",
        `Loaded "${filename}" (${parsed.signals.length > 1 ? `${parsed.signals.length} raw signals` : `${parsed.pulses.length} pulses`}).`,
        "ok",
      );
    }

    track("pulse_plotter_load", {
      kind: parsed.kind,
      has_waveform: parsed.hasWaveform,
      source: source === "From File Manager" ? "files" : "local",
    });
  }

  async function loadLocalFile(file) {
    setMessage("plotter-error", "");
    setMessage("plotter-status", "");
    if (!file) return;

    const filename = file.name || "capture.sub";
    if (!isInspectableSignalFile(filename)) {
      setMessage(
        "plotter-error",
        `Unsupported file "${filename}". Choose a .sub, .ir, .ask.raw, or .psk.raw signal capture.`,
      );
      return;
    }

    if (file.size > MAX_PLOTTER_BYTES) {
      setMessage(
        "plotter-error",
        `Cannot open "${filename}": file is ${formatBytes(file.size)}, which exceeds the ${formatBytes(MAX_PLOTTER_BYTES)} local limit.`,
      );
      return;
    }

    let bytes;
    try {
      const buf = await file.arrayBuffer();
      bytes = new Uint8Array(buf);
    } catch (err) {
      setMessage(
        "plotter-error",
        `Could not read "${filename}": ${err && err.message ? err.message : String(err)}`,
      );
      return;
    }

    if (bytes.length > MAX_PLOTTER_BYTES) {
      setMessage(
        "plotter-error",
        `Cannot open "${filename}": file exceeds the ${formatBytes(MAX_PLOTTER_BYTES)} local limit.`,
      );
      return;
    }

    const rifl = isRiflBinary(bytes);
    if (!rifl && hasNulByte(bytes)) {
      setMessage(
        "plotter-error",
        `Cannot plot "${filename}": binary file detected (contains NUL bytes). Only text-encoded RAW .sub, .ir, .ask.raw, .psk.raw, or binary RIFL (.ask.raw / .psk.raw) captures are supported.`,
      );
      return;
    }

    if (rifl) {
      loadSignalText({
        filename,
        bytes,
        byteLength: bytes.length,
        source: "Local file",
      });
      return;
    }

    const text = new TextDecoder("utf-8").decode(bytes);
    loadSignalText({
      filename,
      text,
      byteLength: bytes.length,
      source: "Local file",
    });
  }

  function tryLoadSessionHandoff() {
    let raw = null;
    try {
      raw = window.sessionStorage.getItem(PLOTTER_HANDOFF_KEY);
      if (raw !== null) {
        window.sessionStorage.removeItem(PLOTTER_HANDOFF_KEY);
      }
    } catch {
      return;
    }
    if (!raw) return;

    let payload = null;
    try {
      payload = JSON.parse(raw);
    } catch {
      setMessage("plotter-error", "Could not read signal payload handed off from File Manager.");
      return;
    }

    const hasText = payload && typeof payload.text === "string";
    const hasBase64 = payload && typeof payload.base64 === "string";
    if (!payload || typeof payload.filename !== "string" || (!hasText && !hasBase64)) {
      setMessage("plotter-error", "Incomplete signal payload handed off from File Manager.");
      return;
    }

    if (hasBase64) {
      const bytes = base64ToBytes(payload.base64);
      if (!bytes) {
        setMessage(
          "plotter-error",
          "Could not decode binary signal payload handed off from File Manager.",
        );
        return;
      }
      if (bytes.length > MAX_PLOTTER_BYTES) {
        setMessage(
          "plotter-error",
          `Cannot open "${payload.filename}": capture exceeds the ${formatBytes(MAX_PLOTTER_BYTES)} local limit.`,
        );
        return;
      }
      const rifl = isRiflBinary(bytes);
      if (!rifl && hasNulByte(bytes)) {
        setMessage(
          "plotter-error",
          `Cannot plot "${payload.filename}": binary file detected (contains NUL bytes).`,
        );
        return;
      }
      loadSignalText({
        filename: payload.filename,
        path: typeof payload.path === "string" ? payload.path : "",
        bytes: rifl ? bytes : null,
        text: rifl ? "" : new TextDecoder("utf-8").decode(bytes),
        byteLength: bytes.length,
        source: "From File Manager",
      });
      return;
    }

    const bytes = new TextEncoder().encode(payload.text);
    if (bytes.length > MAX_PLOTTER_BYTES) {
      setMessage(
        "plotter-error",
        `Cannot open "${payload.filename}": capture exceeds the ${formatBytes(MAX_PLOTTER_BYTES)} local limit.`,
      );
      return;
    }
    if (hasNulByte(bytes)) {
      setMessage(
        "plotter-error",
        `Cannot plot "${payload.filename}": binary file detected (contains NUL bytes).`,
      );
      return;
    }

    loadSignalText({
      filename: payload.filename,
      path: typeof payload.path === "string" ? payload.path : "",
      text: payload.text,
      byteLength: bytes.length,
      source: "From File Manager",
    });
  }

  // File picker & drag-and-drop wiring
  const fileInput = $("plotter-file-input");
  const dropzone = $("plotter-dropzone");

  $("plotter-pick-btn").addEventListener("click", (e) => {
    e.stopPropagation();
    fileInput.click();
  });
  $("plotter-replace-btn").addEventListener("click", () => fileInput.click());
  $("plotter-clear-btn").addEventListener("click", clearCapture);

  dropzone.addEventListener("click", () => fileInput.click());

  fileInput.addEventListener("change", () => {
    const file = fileInput.files && fileInput.files[0];
    if (file) loadLocalFile(file);
    fileInput.value = "";
  });

  const loaderEl = document.querySelector(".plotter-loader");
  const setDrag = (on) => dropzone.classList.toggle("drag-over", on);
  for (const el of [loaderEl, dropzone]) {
    if (!el) continue;
    el.addEventListener("dragover", (e) => {
      e.preventDefault();
      setDrag(true);
    });
    el.addEventListener("dragleave", (e) => {
      if (!loaderEl.contains(e.relatedTarget)) setDrag(false);
    });
    el.addEventListener("drop", (e) => {
      e.preventDefault();
      e.stopPropagation();
      setDrag(false);
      const files = e.dataTransfer && e.dataTransfer.files;
      if (files && files.length) {
        loadLocalFile(files[0]);
      }
    });
  }

  // Slicer controls
  $("slicer-modulation").addEventListener("change", () => {
    const modulation = $("slicer-modulation").value;
    updateSlicerFieldLabels(modulation);
    if (state.activePulses.length > 0) {
      $("slicer-detected-badge").textContent = `Manual: ${modulation}`;
      runSliceFromInputs();
    }
  });

  $("slicer-form").addEventListener("submit", (e) => {
    e.preventDefault();
    const modulation = $("slicer-modulation").value;
    $("slicer-detected-badge").textContent = `Manual: ${modulation}`;
    runSliceFromInputs();
    const summary = state.lastSlice && state.lastSlice.summary;
    if (summary) {
      const pktLabel = summary.packetCount === 1 ? "packet" : "packets";
      const bitLabel = summary.totalBits === 1 ? "bit" : "bits";
      announcePolite(
        `Sliced with ${modulation}: ${summary.packetCount} ${pktLabel}, ${summary.totalBits} decoded ${bitLabel}.`,
        { force: true },
      );
    }
    track("pulse_plotter_slice", { modulation });
  });

  $("slicer-auto").addEventListener("click", () => {
    if (!state.activePulses.length) return;
    state.activeDetected = applyDetectedDefaults(state.activePulses);
    runSliceFromInputs();
  });

  const diagPanel = $("diagnostics-panel");
  if (diagPanel) {
    diagPanel.addEventListener("toggle", () => {
      if (diagPanel.open) {
        ensureDiagnostics();
      }
    });
  }

  $("plotter-overlay-toggle").addEventListener("change", (e) => {
    state.showOverlay = Boolean(e.target.checked);
    if (viewer) {
      viewer.setSliceOverlay(state.showOverlay && state.lastSlice ? state.lastSlice.overlay : null);
    }
  });

  $("copy-binary-btn").addEventListener("click", () => {
    if (state.lastSlice && state.lastSlice.binary) {
      copyText(state.lastSlice.binary, "copy-binary-status");
    }
  });

  $("copy-hex-btn").addEventListener("click", () => {
    if (state.lastSlice && state.lastSlice.hex) {
      copyText(state.lastSlice.hex, "copy-hex-status");
    }
  });

  $("copy-rfraw-aab1-btn").addEventListener("click", () => {
    if (state.lastAnalysis && state.lastAnalysis.rfraw && state.lastAnalysis.rfraw.aab1) {
      copyText(state.lastAnalysis.rfraw.aab1, "copy-rfraw-aab1-status");
    }
  });

  $("copy-rfraw-aab0-btn").addEventListener("click", () => {
    if (state.lastAnalysis && state.lastAnalysis.rfraw && state.lastAnalysis.rfraw.aab0) {
      copyText(state.lastAnalysis.rfraw.aab0, "copy-rfraw-aab0-status");
    }
  });

  window.addEventListener("resize", () => {
    if (viewer && !$("plotter-workspace").hidden) {
      viewer.draw();
    }
  });

  updateSlicerFieldLabels($("slicer-modulation").value);
  tryLoadSessionHandoff();
}

init();
