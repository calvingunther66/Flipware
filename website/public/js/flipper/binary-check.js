// Shared binary-content check for local text file uploads (NFC logs, Sub-GHz/IR captures).
// SPDX-License-Identifier: GPL-3.0-or-later

export function hasNulByte(bytes) {
  if (!bytes?.length) return false;
  for (let i = 0; i < bytes.length; i++) {
    if (bytes[i] === 0) return true;
  }
  return false;
}
