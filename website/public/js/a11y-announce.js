// Shared ARIA live-region announcer for Flipware web tools.
// Eagerly mounts persistent polite (role="status") and assertive (role="alert")
// visually-hidden regions on document.body on module load, pre-mounts
// modal-scoped regions inside open <dialog> hosts so announcements remain
// accessible when dialog.showModal() makes document.body siblings inert, and
// defers writes on newly inserted nodes across a paint boundary so assistive
// technologies register the live region before text is injected.
// SPDX-License-Identifier: GPL-3.0-or-later

const POLITE_ID = "a11y-announce-polite";
const ASSERTIVE_ID = "a11y-announce-assertive";
const MODAL_REGION_ATTR = "data-a11y-announce";
const READY_FALLBACK_MS = 50;
const READY_NO_RAF_MS = 32;

const stateByDoc = new WeakMap();
const readyRegions = new WeakSet();
const pendingReadiness = new WeakMap();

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
      hosts: [], // stack of { host, politeEl, assertiveEl }
    };
    stateByDoc.set(doc, state);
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

function applyText(el, channel, text, force) {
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

function cancelRegionReadiness(el) {
  if (!el) return;
  const entry = pendingReadiness.get(el);
  if (!entry) return;
  if (entry.timer !== null) {
    clearTimeout(entry.timer);
    entry.timer = null;
  }
  if (entry.win && typeof entry.win.cancelAnimationFrame === "function") {
    try {
      if (entry.raf1 !== null) entry.win.cancelAnimationFrame(entry.raf1);
      if (entry.raf2 !== null) entry.win.cancelAnimationFrame(entry.raf2);
    } catch {
      // Ignore errors if the window was already closed in test environments.
    }
    entry.raf1 = null;
    entry.raf2 = null;
  }
  entry.pendingWrite = null;
  pendingReadiness.delete(el);
}

function scheduleRegionReadiness(doc, el) {
  const existing = pendingReadiness.get(el);
  if (existing) return existing;

  const win = doc?.defaultView || (typeof window !== "undefined" ? window : null);
  const hasRaf = Boolean(win && typeof win.requestAnimationFrame === "function");
  const entry = {
    timer: null,
    raf1: null,
    raf2: null,
    win: hasRaf ? win : null,
    pendingWrite: null,
  };
  pendingReadiness.set(el, entry);

  const complete = () => {
    if (pendingReadiness.get(el) !== entry) return;
    const pendingWrite = entry.pendingWrite;
    cancelRegionReadiness(el);
    if (!el.isConnected) return;
    readyRegions.add(el);
    if (pendingWrite) {
      applyText(el, pendingWrite.channel, pendingWrite.text, pendingWrite.force);
    }
  };

  if (hasRaf) {
    try {
      entry.raf1 = win.requestAnimationFrame(() => {
        entry.raf1 = null;
        if (pendingReadiness.get(el) !== entry) return;
        if (!el.isConnected) {
          cancelRegionReadiness(el);
          return;
        }
        try {
          entry.raf2 = win.requestAnimationFrame(() => {
            entry.raf2 = null;
            complete();
          });
        } catch {
          // Fallback timer will complete readiness.
        }
      });
    } catch {
      // Fallback timer will complete readiness.
    }
    entry.timer = scheduleTimer(complete, READY_FALLBACK_MS);
  } else {
    entry.timer = scheduleTimer(complete, READY_NO_RAF_MS);
  }

  return entry;
}

function markPreexistingReady(el) {
  if (el && !readyRegions.has(el) && !pendingReadiness.has(el)) {
    readyRegions.add(el);
  }
  return el;
}

function createRegion(doc, { id = null, kind, role, politeness, parent }) {
  const el = doc.createElement("div");
  if (id) el.id = id;
  el.className = "sr-only";
  el.setAttribute("role", role);
  el.setAttribute("aria-live", politeness);
  el.setAttribute("aria-atomic", "true");
  if (!id) el.setAttribute(MODAL_REGION_ATTR, kind);
  parent.append(el);
  scheduleRegionReadiness(doc, el);
  return el;
}

function ensureBodyMounted(doc, state) {
  if (!state.polite.el || state.polite.el.ownerDocument !== doc || !state.polite.el.isConnected) {
    const existingPolite = doc.getElementById(POLITE_ID);
    state.polite.el = existingPolite
      ? markPreexistingReady(existingPolite)
      : createRegion(doc, {
          id: POLITE_ID,
          kind: "polite",
          role: "status",
          politeness: "polite",
          parent: doc.body,
        });
  }
  if (
    !state.assertive.el ||
    state.assertive.el.ownerDocument !== doc ||
    !state.assertive.el.isConnected
  ) {
    const existingAssertive = doc.getElementById(ASSERTIVE_ID);
    state.assertive.el = existingAssertive
      ? markPreexistingReady(existingAssertive)
      : createRegion(doc, {
          id: ASSERTIVE_ID,
          kind: "assertive",
          role: "alert",
          politeness: "assertive",
          parent: doc.body,
        });
  }
  return state;
}

function ensureHostRegions(doc, entry) {
  if (
    !entry.politeEl ||
    entry.politeEl.ownerDocument !== doc ||
    entry.politeEl.parentNode !== entry.host
  ) {
    const existingPolite = entry.host.querySelector(`:scope > [${MODAL_REGION_ATTR}="polite"]`);
    entry.politeEl = existingPolite
      ? markPreexistingReady(existingPolite)
      : createRegion(doc, {
          kind: "polite",
          role: "status",
          politeness: "polite",
          parent: entry.host,
        });
  }
  if (
    !entry.assertiveEl ||
    entry.assertiveEl.ownerDocument !== doc ||
    entry.assertiveEl.parentNode !== entry.host
  ) {
    const existingAssertive = entry.host.querySelector(
      `:scope > [${MODAL_REGION_ATTR}="assertive"]`,
    );
    entry.assertiveEl = existingAssertive
      ? markPreexistingReady(existingAssertive)
      : createRegion(doc, {
          kind: "assertive",
          role: "alert",
          politeness: "assertive",
          parent: entry.host,
        });
  }
  return entry;
}

function pruneDisconnectedHosts(state) {
  let removedTop = false;
  for (let i = state.hosts.length - 1; i >= 0; i--) {
    const entry = state.hosts[i];
    if (!entry.host || !entry.host.isConnected) {
      cancelRegionReadiness(entry.politeEl);
      cancelRegionReadiness(entry.assertiveEl);
      if (i === state.hosts.length - 1) removedTop = true;
      state.hosts.splice(i, 1);
    }
  }
  if (removedTop) {
    state.polite.lastText = "";
    state.assertive.lastText = "";
  }
}

function queryTopOpenModal(doc) {
  if (!doc || typeof doc.querySelectorAll !== "function") return null;
  try {
    const modals = doc.querySelectorAll("dialog:modal");
    return modals.length ? modals[modals.length - 1] : null;
  } catch {
    return null;
  }
}

function getActiveRegionEl(doc, state, kind) {
  pruneDisconnectedHosts(state);

  const topModal = queryTopOpenModal(doc);
  if (topModal && topModal.isConnected) {
    const currentTop = state.hosts[state.hosts.length - 1]?.host || null;
    if (currentTop !== topModal) {
      pushAnnouncementHost(topModal);
      if (typeof topModal.addEventListener === "function") {
        topModal.addEventListener("close", () => popAnnouncementHost(topModal), { once: true });
      }
    }
  }

  if (state.hosts.length > 0) {
    const entry = ensureHostRegions(doc, state.hosts[state.hosts.length - 1]);
    return kind === "assertive" ? entry.assertiveEl : entry.politeEl;
  }

  ensureBodyMounted(doc, state);
  return state[kind].el;
}

export function pushAnnouncementHost(dialog) {
  if (!dialog) return;
  const doc = dialog.ownerDocument || (typeof document !== "undefined" ? document : null);
  if (!doc || typeof dialog.append !== "function") return;
  const state = getDocState(doc);
  pruneDisconnectedHosts(state);

  const prevTop = state.hosts[state.hosts.length - 1]?.host || null;
  const existingIdx = state.hosts.findIndex((entry) => entry.host === dialog);
  let entry;
  if (existingIdx !== -1) {
    [entry] = state.hosts.splice(existingIdx, 1);
  } else {
    entry = { host: dialog, politeEl: null, assertiveEl: null };
  }
  ensureHostRegions(doc, entry);
  state.hosts.push(entry);

  if (prevTop !== dialog) {
    state.polite.lastText = "";
    state.assertive.lastText = "";
  }
}

export function popAnnouncementHost(dialog) {
  if (!dialog) return;
  const doc = dialog.ownerDocument || (typeof document !== "undefined" ? document : null);
  if (!doc) return;
  const state = stateByDoc.get(doc);
  if (!state) return;

  const idx = state.hosts.findIndex((entry) => entry.host === dialog);
  if (idx === -1) return;

  const wasTop = idx === state.hosts.length - 1;
  const [entry] = state.hosts.splice(idx, 1);

  if (entry.politeEl) {
    cancelRegionReadiness(entry.politeEl);
    entry.politeEl.textContent = "";
    entry.politeEl.remove();
  }
  if (entry.assertiveEl) {
    cancelRegionReadiness(entry.assertiveEl);
    entry.assertiveEl.textContent = "";
    entry.assertiveEl.remove();
  }

  if (wasTop) {
    state.polite.lastText = "";
    state.assertive.lastText = "";
  }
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

function writeAnnouncement(doc, state, kind, text, opts) {
  const channel = state[kind];
  const dedupe = opts.dedupe !== false;
  const force = Boolean(opts.force);

  if (dedupe && !force && text === channel.lastText) {
    return;
  }

  const el = getActiveRegionEl(doc, state, kind);
  if (!el || !el.isConnected) return;

  channel.lastText = text;
  channel.lastSentAt = Date.now();

  if (readyRegions.has(el)) {
    applyText(el, channel, text, force);
  } else {
    const pending = scheduleRegionReadiness(doc, el);
    pending.pendingWrite = { channel, text, force };
  }
}

function emitWithThrottle(doc, state, kind, text, opts) {
  const channel = state[kind];
  const throttleMs = Number(opts.throttleMs) || 0;
  if (throttleMs <= 0) {
    if (channel.throttleTimer !== null) {
      clearTimeout(channel.throttleTimer);
      channel.throttleTimer = null;
    }
    channel.pendingText = null;
    channel.pendingOpts = null;
    writeAnnouncement(doc, state, kind, text, opts);
    return;
  }

  const now = Date.now();
  const elapsed = channel.lastSentAt === 0 ? throttleMs : now - channel.lastSentAt;

  if (elapsed >= throttleMs && channel.throttleTimer === null) {
    writeAnnouncement(doc, state, kind, text, opts);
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
        writeAnnouncement(doc, state, kind, nextText, nextOpts);
      }
    }, remaining);
  }
}

function announce(kind, text, opts = {}) {
  if (typeof document === "undefined" || !document.body) return;
  const doc = document;
  const normalized = String(text ?? "").trim();
  const state = getDocState(doc);
  const channel = state[kind];

  if (!normalized) {
    clearChannelTimers(channel);
    return;
  }

  // Ensure active target regions are mounted even when debounced so
  // first-announcement AT registration happens before the timer fires.
  getActiveRegionEl(doc, state, kind);

  const debounceMs = Number(opts.debounceMs) || 0;
  if (channel.debounceTimer !== null) {
    clearTimeout(channel.debounceTimer);
    channel.debounceTimer = null;
  }

  if (debounceMs > 0) {
    channel.debounceTimer = scheduleTimer(() => {
      channel.debounceTimer = null;
      emitWithThrottle(doc, state, kind, normalized, opts);
    }, debounceMs);
  } else {
    emitWithThrottle(doc, state, kind, normalized, opts);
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
      cancelRegionReadiness(channel.el);
      channel.el.textContent = "";
    }
  }
  for (const entry of state.hosts) {
    if (entry.politeEl && entry.politeEl.ownerDocument === document) {
      cancelRegionReadiness(entry.politeEl);
      entry.politeEl.textContent = "";
    }
    if (entry.assertiveEl && entry.assertiveEl.ownerDocument === document) {
      cancelRegionReadiness(entry.assertiveEl);
      entry.assertiveEl.textContent = "";
    }
  }
}

function initBodyRegions(doc) {
  if (!doc) return;
  if (doc.body) {
    ensureBodyMounted(doc, getDocState(doc));
    return;
  }
  if (typeof doc.addEventListener === "function") {
    doc.addEventListener(
      "DOMContentLoaded",
      () => {
        if (doc.body) {
          ensureBodyMounted(doc, getDocState(doc));
        }
      },
      { once: true },
    );
  }
}

if (typeof document !== "undefined") {
  initBodyRegions(document);
}
