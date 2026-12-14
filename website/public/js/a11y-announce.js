// Shared ARIA live-region announcer for Flipware web tools.
// Mounts persistent polite (role="status") and assertive (role="alert")
// visually-hidden regions on document.body on first use, with optional
// debouncing, throttling, and duplicate suppression.
// SPDX-License-Identifier: GPL-3.0-or-later

const POLITE_ID = "a11y-announce-polite";
const ASSERTIVE_ID = "a11y-announce-assertive";

const stateByDoc = new WeakMap();

function createChannelState() {
  return {
    el: null,
    debounceTimer: null,
    throttleTimer: null,
    lastText: "",
    lastSentAt: 0,
    pendingText: null,
    pendingOpts: null,
  };
}

function getDocState(doc) {
  let state = stateByDoc.get(doc);
  if (!state) {
    state = {
      polite: createChannelState(),
      assertive: createChannelState(),
    };
    stateByDoc.set(doc, state);
  }
  return state;
}

function createRegion(doc, id, role, politeness) {
  const el = doc.createElement("div");
  el.id = id;
  el.className = "sr-only";
  el.setAttribute("role", role);
  el.setAttribute("aria-live", politeness);
  el.setAttribute("aria-atomic", "true");
  doc.body.append(el);
  return el;
}

function ensureMounted(doc) {
  const state = getDocState(doc);
  if (!state.polite.el || state.polite.el.ownerDocument !== doc || !state.polite.el.isConnected) {
    state.polite.el =
      doc.getElementById(POLITE_ID) || createRegion(doc, POLITE_ID, "status", "polite");
  }
  if (
    !state.assertive.el ||
    state.assertive.el.ownerDocument !== doc ||
    !state.assertive.el.isConnected
  ) {
    state.assertive.el =
      doc.getElementById(ASSERTIVE_ID) || createRegion(doc, ASSERTIVE_ID, "alert", "assertive");
  }
  return state;
}

function scheduleTimer(fn, ms) {
  const timer = setTimeout(fn, ms);
  if (timer && typeof timer === "object" && typeof timer.unref === "function") {
    timer.unref();
  }
  return timer;
}

function clearChannelTimers(channel) {
  if (channel.debounceTimer !== null) {
    clearTimeout(channel.debounceTimer);
    channel.debounceTimer = null;
  }
  if (channel.throttleTimer !== null) {
    clearTimeout(channel.throttleTimer);
    channel.throttleTimer = null;
  }
  channel.pendingText = null;
  channel.pendingOpts = null;
}

function writeAnnouncement(channel, text, opts) {
  const dedupe = opts.dedupe !== false;
  const force = Boolean(opts.force);

  if (dedupe && !force && text === channel.lastText) {
    return;
  }

  const el = channel.el;
  if (!el || !el.isConnected) return;

  channel.lastText = text;
  channel.lastSentAt = Date.now();

  if (force && el.textContent === text) {
    el.textContent = "";
    queueMicrotask(() => {
      if (el.isConnected && channel.lastText === text) {
        el.textContent = text;
      }
    });
  } else {
    el.textContent = text;
  }
}

function emitWithThrottle(channel, text, opts) {
  const throttleMs = Number(opts.throttleMs) || 0;
  if (throttleMs <= 0) {
    if (channel.throttleTimer !== null) {
      clearTimeout(channel.throttleTimer);
      channel.throttleTimer = null;
    }
    channel.pendingText = null;
    channel.pendingOpts = null;
    writeAnnouncement(channel, text, opts);
    return;
  }

  const now = Date.now();
  const elapsed = channel.lastSentAt === 0 ? throttleMs : now - channel.lastSentAt;

  if (elapsed >= throttleMs && channel.throttleTimer === null) {
    writeAnnouncement(channel, text, opts);
    return;
  }

  const dedupe = opts.dedupe !== false;
  const force = Boolean(opts.force);
  if (dedupe && !force && text === channel.lastText && channel.pendingText === null) {
    return;
  }

  channel.pendingText = text;
  channel.pendingOpts = opts;

  if (channel.throttleTimer === null) {
    const remaining = Math.max(1, throttleMs - elapsed);
    channel.throttleTimer = scheduleTimer(() => {
      channel.throttleTimer = null;
      const nextText = channel.pendingText;
      const nextOpts = channel.pendingOpts || {};
      channel.pendingText = null;
      channel.pendingOpts = null;
      if (nextText) {
        writeAnnouncement(channel, nextText, nextOpts);
      }
    }, remaining);
  }
}

function announce(kind, text, opts = {}) {
  if (typeof document === "undefined" || !document.body) return;
  const normalized = String(text ?? "").trim();
  const state = ensureMounted(document);
  const channel = state[kind];

  if (!normalized) {
    clearChannelTimers(channel);
    return;
  }

  const debounceMs = Number(opts.debounceMs) || 0;
  if (channel.debounceTimer !== null) {
    clearTimeout(channel.debounceTimer);
    channel.debounceTimer = null;
  }

  if (debounceMs > 0) {
    channel.debounceTimer = scheduleTimer(() => {
      channel.debounceTimer = null;
      emitWithThrottle(channel, normalized, opts);
    }, debounceMs);
  } else {
    emitWithThrottle(channel, normalized, opts);
  }
}

export function announcePolite(text, opts = {}) {
  announce("polite", text, opts);
}

export function announceAssertive(text, opts = {}) {
  announce("assertive", text, opts);
}

export function clearAnnouncements() {
  if (typeof document === "undefined") return;
  const state = stateByDoc.get(document);
  if (!state) return;
  for (const key of ["polite", "assertive"]) {
    const channel = state[key];
    clearChannelTimers(channel);
    channel.lastText = "";
    channel.lastSentAt = 0;
    if (channel.el && channel.el.ownerDocument === document) {
      channel.el.textContent = "";
    }
  }
}
