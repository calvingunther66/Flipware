// Shared keyboard focus management helpers for Flipware interactive tool pages.
// Keeps focus in context across visibility toggles, disabled transitions, and
// structural list rebuilds (WCAG 2.2 SC 2.4.3 / Technique G59).
// SPDX-License-Identifier: GPL-3.0-or-later

import { pushAnnouncementHost, popAnnouncementHost } from "../a11y-announce.js";

function getDoc(el) {
  return el?.ownerDocument || (typeof document !== "undefined" ? document : null);
}

/**
 * Returns true if `el` is a connected, visible, enabled element that can
 * safely receive programmatic focus.
 */
export function isFocusable(el) {
  if (!el || typeof el.focus !== "function") return false;
  if (el.isConnected === false) return false;
  if (el.disabled) return false;
  if (el.hidden) return false;
  if (typeof el.closest === "function" && el.closest("[hidden]")) return false;
  if (el.style && (el.style.display === "none" || el.style.visibility === "hidden")) return false;
  return true;
}

/**
 * Moves focus from `fromEl` to `toEl` ONLY when `document.activeElement` is
 * `fromEl` or contained inside `fromEl`, and `toEl` is visible and enabled.
 * Returns true if focus was moved, false otherwise.
 */
export function transferFocus(fromEl, toEl) {
  if (!fromEl || !toEl) return false;
  const doc = getDoc(fromEl) || getDoc(toEl);
  const active = doc?.activeElement;
  if (!active) return false;
  const withinFrom =
    active === fromEl || (typeof fromEl.contains === "function" && fromEl.contains(active));
  if (!withinFrom) return false;
  if (!isFocusable(toEl)) return false;
  toEl.focus();
  return true;
}

function moveFocusOut(el, fallback) {
  if (!el) return false;
  const doc = getDoc(el);
  const active = doc?.activeElement || null;
  if (!isWithin(el, active)) return false;
  for (const candidate of resolveFallbacks(fallback)) {
    if (candidate && !isWithin(el, candidate) && isFocusable(candidate)) {
      candidate.focus();
      return true;
    }
  }
  return false;
}

/**
 * Sets `el.disabled = Boolean(disabled)`. When disabling an element that
 * currently owns or contains focus, moves focus to the first focusable
 * fallback (Element, Array<Element>, or getter function) before disabling.
 * Returns true if focus was moved, false otherwise.
 */
export function setDisabledWithFocus(el, disabled, fallback = null) {
  if (!el) return false;
  const next = Boolean(disabled);
  const moved = next ? moveFocusOut(el, fallback) : false;
  el.disabled = next;
  return moved;
}

/**
 * Marks a button as transiently busy without setting native `disabled = true`,
 * keeping keyboard focus on the button (WCAG 2.2 SC 2.4.3 / Technique G59).
 * Sets `aria-disabled="true"` and `aria-busy="true"` while busy and removes
 * both attributes when idle. Callers must still guard click handlers against
 * re-entrant invocation while busy.
 */
export function setBusyButtonState(el, busy) {
  if (!el) return false;
  const isBusy = Boolean(busy);
  el.disabled = false;
  if (isBusy) {
    el.setAttribute("aria-disabled", "true");
    el.setAttribute("aria-busy", "true");
  } else {
    el.removeAttribute("aria-disabled");
    el.removeAttribute("aria-busy");
  }
  return isBusy;
}

/**
 * Sets `el.hidden = Boolean(hidden)`. When hiding an element that currently
 * owns or contains focus, moves focus to the first focusable fallback
 * (Element, Array<Element>, or getter function) before hiding.
 * Returns true if focus was moved, false otherwise.
 */
export function setHiddenWithFocus(el, hidden, fallback = null) {
  if (!el) return false;
  const next = Boolean(hidden);
  const moved = next ? moveFocusOut(el, fallback) : false;
  el.hidden = next;
  return moved;
}

/**
 * Captures the deterministic `data-focus-key` of the currently focused control
 * inside `container`. Returns null when focus is outside `container` or the
 * active element has no `data-focus-key`.
 */
export function captureFocusKey(container) {
  if (!container) return null;
  const doc = getDoc(container);
  const active = doc?.activeElement;
  if (!active) return null;
  const within =
    active === container ||
    (typeof container.contains === "function" && container.contains(active));
  if (!within) return null;
  if (active.dataset?.focusKey) return active.dataset.focusKey;
  if (typeof active.getAttribute === "function") {
    const direct = active.getAttribute("data-focus-key");
    if (direct) return direct;
  }
  if (typeof active.closest === "function") {
    const keyed = active.closest("[data-focus-key]");
    if (keyed && (keyed === container || container.contains(keyed))) {
      return keyed.getAttribute("data-focus-key") || null;
    }
  }
  return null;
}

/**
 * Restores focus to the element inside `container` matching `key` via
 * `data-focus-key`, or falls back to `fallbackEl` (a single Element or an
 * array of candidate Elements). Only focuses visible, enabled targets.
 * Returns true if focus was placed, false otherwise.
 */
export function restoreFocusKey(container, key, fallbackEl = null) {
  if (container && key) {
    const candidates = container.querySelectorAll("[data-focus-key]");
    for (const el of candidates) {
      if ((el.dataset?.focusKey ?? el.getAttribute("data-focus-key")) === key) {
        if (isFocusable(el)) {
          el.focus();
          return true;
        }
        break;
      }
    }
  }

  const fallbacks = Array.isArray(fallbackEl) ? fallbackEl : fallbackEl ? [fallbackEl] : [];
  for (const candidate of fallbacks) {
    if (isFocusable(candidate)) {
      candidate.focus();
      return true;
    }
  }
  return false;
}

function resolveTarget(target) {
  return typeof target === "function" ? target() : target;
}

function resolveFallbacks(fallback) {
  const resolved = resolveTarget(fallback);
  if (!resolved) return [];
  return Array.isArray(resolved) ? resolved : [resolved];
}

function isWithin(container, el) {
  if (!container || !el) return false;
  return el === container || (typeof container.contains === "function" && container.contains(el));
}

function readElementFocusKey(el, container = null) {
  if (!el) return null;
  if (el.dataset?.focusKey) return el.dataset.focusKey;
  if (typeof el.getAttribute === "function") {
    const direct = el.getAttribute("data-focus-key");
    if (direct) return direct;
  }
  if (typeof el.closest === "function") {
    const keyed = el.closest("[data-focus-key]");
    if (keyed && (!container || isWithin(container, keyed))) {
      return keyed.getAttribute("data-focus-key") || null;
    }
  }
  return null;
}

/**
 * Creates a dialog focus helper that tracks each dialog's trigger element,
 * its deterministic `data-focus-key`, and its container. When a dialog closes
 * after the trigger node was detached by a DOM rebuild, focus is restored by
 * key within the container or via the fallback chain.
 */
export function createDialogFocus({ container = null, fallback = null } = {}) {
  const records = new WeakMap();
  const closeListeners = new WeakMap();

  function detachCloseListener(dialog) {
    const listener = closeListeners.get(dialog);
    if (listener && typeof dialog.removeEventListener === "function") {
      dialog.removeEventListener("close", listener);
    }
    closeListeners.delete(dialog);
  }

  function restoreDialogRecord(
    dialog,
    { focusInDialog, fallback: overrideFallback = null, restoreFocus = true } = {},
  ) {
    const doc = getDoc(dialog);
    const record = records.get(dialog);
    records.delete(dialog);
    if (!restoreFocus || !focusInDialog || !record) return false;

    if (record.trigger && isFocusable(record.trigger)) {
      record.trigger.focus();
      return true;
    }

    const fallbacks = resolveFallbacks(overrideFallback ?? fallback);
    return restoreFocusKey(record.container || doc, record.focusKey, fallbacks);
  }

  function attachCloseListener(dialog) {
    if (closeListeners.has(dialog) || typeof dialog.addEventListener !== "function") return;
    const onClose = () => {
      closeListeners.delete(dialog);
      popAnnouncementHost(dialog);
      const doc = getDoc(dialog);
      const active = doc?.activeElement || null;
      const focusInDialog =
        !active ||
        active === doc?.body ||
        active === doc?.documentElement ||
        isWithin(dialog, active);
      restoreDialogRecord(dialog, { focusInDialog, restoreFocus: true });
    };
    closeListeners.set(dialog, onClose);
    dialog.addEventListener("close", onClose, { once: true });
  }

  function capture(
    dialog,
    { container: overrideContainer = null, trigger = null, focusKey: explicitFocusKey = null } = {},
  ) {
    if (!dialog) return null;
    const doc = getDoc(dialog);
    const preferredContainer = resolveTarget(overrideContainer ?? container);
    const active = trigger || doc?.activeElement || null;
    if (!active || active === doc?.body || active === doc?.documentElement) {
      const record = {
        trigger: null,
        focusKey: explicitFocusKey || null,
        container: preferredContainer || doc,
      };
      records.set(dialog, record);
      return record;
    }
    if (isWithin(dialog, active)) return null;

    const resolvedContainer = isWithin(preferredContainer, active) ? preferredContainer : doc;
    const focusKey =
      (trigger && trigger !== doc?.activeElement
        ? readElementFocusKey(trigger, resolvedContainer)
        : captureFocusKey(resolvedContainer) || readElementFocusKey(active, doc)) ||
      explicitFocusKey ||
      null;

    const record = { trigger: active, focusKey, container: resolvedContainer };
    records.set(dialog, record);
    return record;
  }

  function open(dialog, options) {
    if (!dialog) return;
    capture(dialog, options);
    if (typeof dialog.showModal === "function") {
      if (!dialog.open) {
        try {
          dialog.showModal();
        } catch {
          dialog.setAttribute("open", "");
          dialog.hidden = false;
        }
      }
    } else {
      dialog.setAttribute("open", "");
      dialog.hidden = false;
    }
    pushAnnouncementHost(dialog);
    attachCloseListener(dialog);
  }

  function close(dialog, { fallback: overrideFallback = null, restoreFocus = true } = {}) {
    if (!dialog) return false;
    const doc = getDoc(dialog);
    const active = doc?.activeElement || null;
    const focusInDialog =
      !active ||
      active === doc?.body ||
      active === doc?.documentElement ||
      isWithin(dialog, active);

    detachCloseListener(dialog);

    if (typeof dialog.close === "function") {
      if (dialog.open) {
        try {
          dialog.close();
        } catch {
          dialog.removeAttribute("open");
          dialog.hidden = true;
        }
      }
    } else {
      dialog.removeAttribute("open");
      dialog.hidden = true;
    }

    popAnnouncementHost(dialog);

    return restoreDialogRecord(dialog, {
      focusInDialog,
      fallback: overrideFallback,
      restoreFocus,
    });
  }

  return { capture, open, close };
}

/**
 * Preserves keyboard focus inside `container` across an async (or sync) DOM
 * update. Captures the active `data-focus-key` before running `fn` and
 * restores focus afterward by key or via `fallback`. Skips all focus moves
 * when focus started outside `container`, or when the user moved focus to a
 * connected element outside `container` before `fn` finished.
 */
export async function preserveFocus(container, fn, { fallback = null } = {}) {
  const root = resolveTarget(container);
  const doc = getDoc(root);
  const active = doc?.activeElement || null;
  const startedInContainer = isWithin(root, active);
  const capturedKey = startedInContainer ? captureFocusKey(root) : null;
  const capturedEl = startedInContainer ? active : null;

  try {
    return await fn();
  } finally {
    if (startedInContainer) {
      const current = doc?.activeElement || null;
      const movedOutside = Boolean(
        current &&
          current !== doc?.body &&
          current !== doc?.documentElement &&
          current.isConnected !== false &&
          !isWithin(root, current),
      );
      if (!movedOutside) {
        const fallbacks = resolveFallbacks(fallback);
        if (capturedKey) {
          restoreFocusKey(root, capturedKey, fallbacks);
        } else if (capturedEl && isFocusable(capturedEl)) {
          capturedEl.focus();
        } else if (fallbacks.length) {
          restoreFocusKey(null, null, fallbacks);
        }
      }
    }
  }
}
