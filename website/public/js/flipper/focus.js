// Shared keyboard focus management helpers for Flipware interactive tool pages.
// Keeps focus in context across visibility toggles, disabled transitions, and
// structural list rebuilds (WCAG 2.2 SC 2.4.3 / Technique G59).
// SPDX-License-Identifier: GPL-3.0-or-later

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
  const withinFrom = active === fromEl || (typeof fromEl.contains === "function" && fromEl.contains(active));
  if (!withinFrom) return false;
  if (!isFocusable(toEl)) return false;
  toEl.focus();
  return true;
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
  const within = active === container || (typeof container.contains === "function" && container.contains(active));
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
