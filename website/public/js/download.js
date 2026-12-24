// Shared browser file download helpers for Flipware website frontend modules.
// Dependency-free so lightweight DOM modules can trigger downloads without
// pulling in Flipper RPC, tar, or pack utilities.
// SPDX-License-Identifier: GPL-3.0-or-later

/**
 * Trigger a browser download for a URL (such as a data: or blob: URL) by
 * creating, clicking, and removing a temporary anchor element.
 */
export function downloadUrl(
  url,
  filename,
  { doc = typeof document !== "undefined" ? document : null } = {},
) {
  if (!doc?.body) return;
  const a = doc.createElement("a");
  a.href = url;
  a.download = filename;
  doc.body.append(a);
  try {
    a.click();
  } finally {
    a.remove();
  }
}

/**
 * Trigger a browser download for a Blob using an object URL, with guarded
 * URL.createObjectURL checks and try/finally revocation cleanup.
 *
 * When revokeDelayMs is 0 (or less), URL.revokeObjectURL runs synchronously.
 * Otherwise revocation is scheduled with setTimeout and timer.unref() when
 * available so Node/jsdom tests exit cleanly.
 */
export function downloadBlob(
  blob,
  filename,
  { doc = typeof document !== "undefined" ? document : null, revokeDelayMs = 1000 } = {},
) {
  if (typeof URL === "undefined" || typeof URL.createObjectURL !== "function") return;
  const url = URL.createObjectURL(blob);
  try {
    downloadUrl(url, filename, { doc });
  } finally {
    const revoke = () => {
      if (typeof URL.revokeObjectURL === "function") {
        URL.revokeObjectURL(url);
      }
    };
    if (revokeDelayMs <= 0) {
      revoke();
    } else {
      const timer = setTimeout(revoke, revokeDelayMs);
      if (timer && typeof timer.unref === "function") timer.unref();
    }
  }
}

/**
 * Wrap raw bytes or text in a Blob with the given MIME type and trigger a
 * browser download via downloadBlob.
 */
export function triggerDownload(data, filename, mime = "application/octet-stream", options = {}) {
  const blob = new Blob([data], { type: mime });
  downloadBlob(blob, filename, options);
}
