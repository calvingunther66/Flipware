// Shared action-state and badge descriptors for /asset-packs/ and /apps/ catalog cards.

export const CATALOG_COPY = Object.freeze({
  queuedBadge: "Queued",
  queuedCancelLabel: "Queued · Cancel",
  insertSdHint: "Insert SD card",
  fallbackHint: "Direct USB install unavailable — use Download .fap",
});

/**
 * Resolve the header status badge for a catalog card.
 *
 * @param {object} opts
 * @param {boolean} opts.connected - True when a Flipper session + device info are active
 * @param {boolean} [opts.queued=false] - True when the item is waiting in PackQueue
 * @param {string} [opts.status="available"] - "available" | "installed" | "update" | "outdated"
 * @param {boolean} [opts.fallback=false] - True when catalog is in offline/GitHub fallback mode
 * @returns {{ state: "queued" | "update" | "installed", text: string } | null}
 */
export function getCatalogBadge({
  connected,
  queued = false,
  status = "available",
  fallback = false,
}) {
  if (!connected) return null;
  if (queued) {
    return { state: "queued", text: CATALOG_COPY.queuedBadge };
  }
  if (fallback) {
    if (status === "installed" || status === "outdated") {
      return { state: "installed", text: "Installed" };
    }
    return null;
  }
  if (status === "update" || status === "outdated") {
    return { state: "update", text: "Update available" };
  }
  if (status === "installed") {
    return { state: "installed", text: "Installed" };
  }
  return null;
}

/**
 * Resolve the label and accessibility state for a card-level Connect button.
 *
 * @param {object} opts
 * @param {boolean} [opts.connecting=false]
 * @param {boolean} [opts.reconnecting=false]
 * @param {string} [opts.itemName=""]
 * @returns {{ text: string, ariaDisabled: boolean, ariaLabel: string | null }}
 */
export function getCatalogConnectState({
  connecting = false,
  reconnecting = false,
  itemName = "",
} = {}) {
  const text = reconnecting ? "Reconnecting…" : connecting ? "Connecting…" : "Connect";
  return {
    text,
    ariaDisabled: Boolean(connecting || reconnecting),
    ariaLabel: itemName ? `${text} for ${itemName}` : null,
  };
}

/**
 * Resolve the label and accessibility attributes for a queued cancel button.
 *
 * @param {object} [opts]
 * @param {string} [opts.itemName=""]
 * @returns {{ text: string, ariaLabel: string }}
 */
export function getCatalogQueuedCancelState({ itemName = "" } = {}) {
  return {
    text: CATALOG_COPY.queuedCancelLabel,
    ariaLabel: itemName ? `Cancel queued ${itemName}` : "Cancel queued",
  };
}

/**
 * Map catalog card connection, SD card, fallback, and queue states to a consistent action descriptor.
 *
 * @param {object} opts
 * @param {boolean} opts.connected
 * @param {boolean} opts.webSerialAvailable
 * @param {boolean} [opts.sdPresent=false]
 * @param {boolean} [opts.fallback=false]
 * @param {boolean} [opts.supportsTar=true]
 * @param {boolean} [opts.hasTar=true]
 * @param {boolean} [opts.queued=false]
 * @param {boolean} [opts.active=false]
 * @param {string} [opts.status="available"]
 * @returns {{ kind: string, hint?: string, status?: string }}
 */
export function getCatalogCardActionState({
  connected,
  webSerialAvailable,
  sdPresent = false,
  fallback = false,
  supportsTar = true,
  hasTar = true,
  queued = false,
  active = false,
  status = "available",
}) {
  if (connected) {
    if (active) return { kind: "active" };
    if (queued) return { kind: "queued" };
    if (fallback) {
      if (sdPresent && (status === "installed" || status === "outdated")) {
        return { kind: "ready", status: "installed" };
      }
      return { kind: "fallback", hint: CATALOG_COPY.fallbackHint };
    }
    if (!supportsTar) return { kind: "update-firmware" };
    if (!hasTar) return { kind: "none" };
    if (!sdPresent) {
      return { kind: "no-sd", hint: CATALOG_COPY.insertSdHint, status };
    }
    return { kind: "ready", status };
  }
  if (fallback) {
    return { kind: "fallback", hint: CATALOG_COPY.fallbackHint };
  }
  if (webSerialAvailable && hasTar) {
    return { kind: "connect" };
  }
  return { kind: "none" };
}
