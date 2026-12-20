// Shared error-recovery and status banner renderer across Flipware portal pages.
// Renders plain status text, inline action buttons (.btn-inline inside .status-actions),
// recovery links (.status-link), and deterministic data-focus-key attributes.
// SPDX-License-Identifier: GPL-3.0-or-later

import { NoCliError } from "./flipper/rpc.js";
import { describePortOpenError } from "./flipper/connection.js";

export const TROUBLESHOOTING_FAQ_LINK = Object.freeze({
  href: "/faq/#no-answer",
  text: "Troubleshooting FAQ",
});

export const NO_CLI_CONNECT_MESSAGE =
  "The Flipper didn't answer. If it has a PIN, unlock it, then connect again. If it's on a screen that uses USB (like Bad USB or U2F), go back to the desktop first.";

function slugifyAction(label) {
  return String(label || "action")
    .toLowerCase()
    .replace(/[^a-z0-9]+/g, "-")
    .replace(/^-|-$/g, "");
}

/**
 * Renders a status banner into an element (or element ID).
 *
 * @param {string|HTMLElement|null} target - Element ID or DOM element
 * @param {string} text - Primary status text
 * @param {string} [kind=""] - Status modifier class ("ok" | "bad" | "warn" | "")
 * @param {object} [options={}]
 * @param {string} [options.baseClass="status"] - Base CSS class name
 * @param {string} [options.extraClass=""] - Extra CSS class(es) appended to className
 * @param {string} [options.focusKeyPrefix] - Prefix for generated data-focus-key values
 * @param {boolean} [options.blockActions=false] - Render .status-actions on its own row
 * @param {Array<{label:string, onClick:Function, disabled?:boolean, focusKey?:string, className?:string, ariaLabel?:string}>} [options.actions]
 * @param {{href:string, text:string, className?:string, target?:string, rel?:string}|null} [options.link]
 * @returns {HTMLElement|null}
 */
export function setStatus(target, text, kind = "", options = {}) {
  const el = typeof target === "string" ? document.getElementById(target) : target;
  if (!el) return null;

  const baseClass = options.baseClass ?? "status";
  el.textContent = "";
  el.className = [baseClass, kind, options.extraClass].filter(Boolean).join(" ");

  const actions = Array.isArray(options.actions) ? options.actions : [];
  const link = options.link || null;
  if (!text && !actions.length && !link) return el;

  const doc = el.ownerDocument || document;
  if (text) el.append(doc.createTextNode(text));

  if (actions.length || link) {
    const wrap = doc.createElement("span");
    wrap.className = "status-actions" + (options.blockActions ? " status-actions-row" : "");
    const keyBase =
      options.focusKeyPrefix ||
      (typeof target === "string" ? `status:${target}` : el.id ? `status:${el.id}` : "status");

    for (const act of actions) {
      const btn = doc.createElement("button");
      btn.type = "button";
      btn.className = act.className ? `btn-inline ${act.className}` : "btn-inline";
      const slug = slugifyAction(act.label);
      btn.dataset.focusKey = act.focusKey || `${keyBase}:${slug || "action"}`;
      btn.textContent = act.label;
      if (act.ariaLabel) btn.setAttribute("aria-label", act.ariaLabel);
      if (act.disabled) btn.disabled = true;
      btn.addEventListener("click", act.onClick);
      wrap.append(btn);
    }

    if (link) {
      const a = doc.createElement("a");
      a.className = link.className ? `status-link ${link.className}` : "status-link";
      a.href = link.href;
      if (link.target) a.target = link.target;
      if (link.rel) a.rel = link.rel;
      a.textContent = link.text;
      wrap.append(a);
    }

    el.append(wrap);
  }

  return el;
}

/**
 * Formats a FlipperConnection.connect() failure result and renders a status
 * banner with an inline Retry button and Troubleshooting FAQ link.
 *
 * @param {string|HTMLElement|null} target - Status element or ID
 * @param {{stage?:string, error?:any}} res - Failed connect() result
 * @param {object} [options={}]
 * @param {Function} [options.onRetry] - Click handler for the inline Retry button
 * @param {Function} [options.formatError] - Optional custom formatter for generic (non-request/open/NoCli) errors
 * @param {{href:string, text:string}|null} [options.link=TROUBLESHOOTING_FAQ_LINK]
 * @returns {{reason:"request"|"open"|"no_answer"|"error", message:string}}
 */
export function renderConnectError(target, res, options = {}) {
  const { onRetry, formatError, link = TROUBLESHOOTING_FAQ_LINK, ...statusOptions } = options;
  const e = res?.error;
  const errMsg = e && typeof e.message === "string" ? e.message : String(e || "");

  let reason;
  let message;
  if (res?.stage === "request") {
    reason = "request";
    message = "Couldn't open the list of USB devices: " + errMsg;
  } else if (res?.stage === "open") {
    reason = "open";
    message = describePortOpenError(e);
  } else if (e instanceof NoCliError) {
    reason = "no_answer";
    message = NO_CLI_CONNECT_MESSAGE;
  } else {
    reason = "error";
    message = formatError ? formatError(e) : "Connecting failed: " + errMsg;
  }

  const actions = onRetry ? [{ label: "Retry", onClick: onRetry }] : [];
  setStatus(target, message, "bad", { ...statusOptions, actions, link });
  return { reason, message };
}
