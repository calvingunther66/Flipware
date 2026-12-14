// URL validation helpers for Flipware website frontend modules.
// SPDX-License-Identifier: GPL-3.0-or-later

/**
 * Validate that a candidate URL string is an absolute http: or https: URL.
 * Returns the normalized href string when valid, or null for non-strings,
 * relative paths, malformed URLs, and non-HTTP(S) schemes.
 */
export function safeHttpUrl(value) {
  if (typeof value !== "string") return null;
  try {
    const url = new URL(value);
    return url.protocol === "https:" || url.protocol === "http:" ? url.href : null;
  } catch {
    return null;
  }
}
