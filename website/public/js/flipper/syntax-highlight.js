// Zero-build syntax highlighter for Flipper Zero capture/key file formats
// (.sub, .ir, .nfc, .rfid, .ibtn).
// SPDX-License-Identifier: GPL-3.0-or-later

export const SYNTAX_EXTENSIONS = new Set([".sub", ".ir", ".nfc", ".rfid", ".ibtn"]);

export function getFileExtension(name) {
  if (typeof name !== "string") return "";
  const dot = name.lastIndexOf(".");
  if (dot <= 0) return "";
  return name.slice(dot).toLowerCase();
}

export function isSyntaxHighlightedFile(name) {
  return SYNTAX_EXTENSIONS.has(getFileExtension(name));
}

const HEX_VALUE_KEYS = new Set([
  "key",
  "data",
  "uid",
  "atqa",
  "sak",
  "ats",
  "signature",
  "mifare version",
  "counter 0",
  "counter 1",
  "counter 2",
  "tearing 0",
  "tearing 1",
  "tearing 2",
  "address",
  "command",
]);

const KEYWORD_VALUE_KEYS = new Set([
  "preset",
  "protocol",
  "type",
  "device type",
  "key type",
  "data type",
  "mifare classic type",
]);

function isHexBlockKey(keyLower) {
  return HEX_VALUE_KEYS.has(keyLower) || /^(?:page|block|sector)\s+\d+$/i.test(keyLower);
}

function isPureHexByteList(val) {
  const trimmed = val.trim();
  if (!trimmed) return false;
  const parts = trimmed.split(/\s+/);
  if (!parts.length) return false;
  return parts.every((p) => /^(?:[0-9a-fA-F]{2}|\?\?)$/.test(p));
}

function isPureNumericList(val) {
  const trimmed = val.trim();
  if (!trimmed) return false;
  const parts = trimmed.split(/\s+/);
  if (!parts.length) return false;
  return parts.every((p) => /^[+-]?\d+(?:\.\d+)?$/.test(p));
}

function tokenizeValue(rawValue, keyLower, ext) {
  if (!rawValue) return [];
  const leadMatch = /^(\s*)(.*)$/.exec(rawValue);
  const leadingWs = leadMatch ? leadMatch[1] : "";
  const rest = leadMatch ? leadMatch[2] : rawValue;
  const tokens = [];
  if (leadingWs) tokens.push({ type: "plain", text: leadingWs });
  if (!rest) return tokens;

  // Raw pulse data lines (.sub RAW_Data, .ir data) -> numeric pulse tokens
  if (keyLower === "raw_data" || (ext === ".ir" && keyLower === "data")) {
    if (isPureNumericList(rest)) {
      tokens.push({ type: "number", text: rest });
      return tokens;
    }
  }

  // Hex byte sequences (e.g. NFC UID / Page / Block, RFID Data, SubGhz Key, iButton Data, IR address/command)
  if (isHexBlockKey(keyLower) && isPureHexByteList(rest)) {
    tokens.push({ type: "hex", text: rest });
    return tokens;
  }

  // Pure numeric fields (Version, Frequency, Bit, TE, duty_cycle, Data format version, etc.)
  if (isPureNumericList(rest)) {
    tokens.push({ type: "number", text: rest });
    return tokens;
  }

  // Protocol / Preset / Type / Device type identifiers
  if (KEYWORD_VALUE_KEYS.has(keyLower)) {
    tokens.push({ type: "keyword", text: rest });
    return tokens;
  }

  // Inline hex bytes or 0x... fallback on other fields
  if (rest.includes(" ") && isPureHexByteList(rest)) {
    tokens.push({ type: "hex", text: rest });
    return tokens;
  }

  tokens.push({ type: "value", text: rest });
  return tokens;
}

// Tokenize a single line of a Flipper file.
// Invariant: tokens.map(t => t.text).join("") === line.
export function tokenizeFlipperLine(line, ext = "") {
  if (!line) return [];
  const trimmedStart = line.trimStart();
  if (trimmedStart.startsWith("#")) {
    return [{ type: "comment", text: line }];
  }

  const keyMatch = /^([ \t]*)([A-Za-z0-9_ .-]+?:)(.*)$/.exec(line);
  if (keyMatch) {
    const [, indent, keyPart, valPart] = keyMatch;
    const tokens = [];
    if (indent) tokens.push({ type: "plain", text: indent });
    tokens.push({ type: "key", text: keyPart });
    const keyLower = keyPart.slice(0, -1).trim().toLowerCase();
    tokens.push(...tokenizeValue(valPart, keyLower, ext));
    return tokens;
  }

  // Standalone numeric or hex continuation lines
  if (isPureNumericList(line)) {
    return [{ type: "number", text: line }];
  }
  if (line.trim().includes(" ") && isPureHexByteList(line)) {
    return [{ type: "hex", text: line }];
  }

  return [{ type: "plain", text: line }];
}

export function tokenizeFlipperText(text, ext = "") {
  const safe = typeof text === "string" ? text : "";
  const normalizedExt = ext && !ext.startsWith(".") ? "." + ext.toLowerCase() : String(ext || "").toLowerCase();
  return safe.split("\n").map((line) => tokenizeFlipperLine(line, normalizedExt));
}

export function escapeHtml(str) {
  return String(str)
    .replace(/&/g, "&amp;")
    .replace(/</g, "&lt;")
    .replace(/>/g, "&gt;");
}

export function renderHighlightedHtml(text, filenameOrExt = "") {
  const ext = filenameOrExt.includes(".") ? getFileExtension(filenameOrExt) : filenameOrExt;
  const lines = tokenizeFlipperText(text, ext);
  const rendered = lines
    .map((tokens) =>
      tokens
        .map((t) => {
          const escaped = escapeHtml(t.text);
          if (t.type === "plain") return escaped;
          return `<span class="syn-${t.type}">${escaped}</span>`;
        })
        .join(""),
    )
    .join("\n");
  // Preserve trailing empty line height in <pre><code>
  return text.endsWith("\n") ? rendered + "\n" : rendered;
}
