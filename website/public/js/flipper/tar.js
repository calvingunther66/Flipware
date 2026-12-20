// Flipware web installer: unpack an update package (.tgz) in the browser.
//
// gzip is undone by the browser's own DecompressionStream; the tar reader
// below knows ustar, GNU long names and pax path headers, which is more than
// the packages from scripts/update.py use.
//
// SPDX-License-Identifier: GPL-3.0-or-later

export async function gunzip(bytes) {
  if (typeof DecompressionStream === "undefined") {
    throw new Error("This browser cannot unpack .tgz files (no DecompressionStream)");
  }
  const stream = new Blob([bytes]).stream().pipeThrough(new DecompressionStream("gzip"));
  return new Uint8Array(await new Response(stream).arrayBuffer());
}

export async function gzip(bytes) {
  if (typeof CompressionStream === "undefined") {
    throw new Error("This browser cannot create .tgz files (no CompressionStream)");
  }
  const stream = new Blob([bytes]).stream().pipeThrough(new CompressionStream("gzip"));
  return new Uint8Array(await new Response(stream).arrayBuffer());
}

const enc = new TextEncoder();

function writeStr(buf, off, len, s) {
  const b = enc.encode(s);
  buf.set(b.subarray(0, len), off);
}

function writeOctal(buf, off, len, n) {
  const s = Math.max(0, Math.floor(n))
    .toString(8)
    .padStart(len - 1, "0");
  writeStr(buf, off, len - 1, s.slice(-(len - 1)));
  buf[off + len - 1] = 0;
}

function tarHeader({ name, prefix = "", type = "0", size = 0, mode = 0o644, mtime = 0 }) {
  const h = new Uint8Array(512);
  writeStr(h, 0, 100, name);
  writeOctal(h, 100, 8, mode);
  writeOctal(h, 108, 8, 0);
  writeOctal(h, 116, 8, 0);
  writeOctal(h, 124, 12, size);
  writeOctal(h, 136, 12, mtime);
  h.fill(32, 148, 156); // spaces for checksum calculation
  h[156] = type.charCodeAt(0);
  writeStr(h, 257, 6, "ustar");
  writeStr(h, 263, 2, "00");
  if (prefix) writeStr(h, 345, 155, prefix);
  let sum = 0;
  for (let i = 0; i < 512; i++) sum += h[i];
  writeOctal(h, 148, 7, sum);
  h[155] = 32;
  return h;
}

function splitUstarPath(full) {
  const bytes = enc.encode(full);
  if (bytes.length <= 100) return { name: full, prefix: "", long: false };
  // Try splitting at a '/' boundary so prefix <= 155 and name <= 100 bytes.
  let idx = full.indexOf("/");
  while (idx > 0) {
    const prefix = full.slice(0, idx);
    const name = full.slice(idx + 1);
    if (enc.encode(prefix).length <= 155 && name.length > 0 && enc.encode(name).length <= 100) {
      return { name, prefix, long: false };
    }
    idx = full.indexOf("/", idx + 1);
  }
  return { name: full.slice(0, 100), prefix: "", long: true };
}

// Pack entries ({ name, type: "file" | "dir", data?: Uint8Array, mtime?: number })
// into an uncompressed ustar tar buffer (with GNU LongLink for paths > 100 bytes).
export function tar(entries) {
  const parts = [];
  let total = 0;
  const push = (chunk) => {
    parts.push(chunk);
    total += chunk.length;
  };
  const pushPadded = (data) => {
    if (data.length) push(data);
    const rem = data.length % 512;
    if (rem) push(new Uint8Array(512 - rem));
  };
  const now = Math.floor(Date.now() / 1000);
  for (const entry of entries) {
    const isDir = entry.type === "dir";
    let full = String(entry.name || "").replace(/^\/+/, "");
    if (!full) continue;
    if (isDir && !full.endsWith("/")) full += "/";
    const mtime = entry.mtime ?? now;
    const data = isDir
      ? new Uint8Array(0)
      : entry.data instanceof Uint8Array
        ? entry.data
        : new Uint8Array(entry.data || 0);
    const split = splitUstarPath(full);
    if (split.long) {
      const longBytes = enc.encode(full + "\0");
      push(
        tarHeader({
          name: "././@LongLink",
          type: "L",
          size: longBytes.length,
          mode: 0o644,
          mtime: 0,
        }),
      );
      pushPadded(longBytes);
    }
    push(
      tarHeader({
        name: split.name,
        prefix: split.prefix,
        type: isDir ? "5" : "0",
        size: isDir ? 0 : data.length,
        mode: isDir ? 0o755 : 0o644,
        mtime,
      }),
    );
    if (!isDir) pushPadded(data);
  }
  // Two 512-byte zero blocks terminate a tar archive.
  push(new Uint8Array(1024));
  const out = new Uint8Array(total);
  let off = 0;
  for (const p of parts) {
    out.set(p, off);
    off += p.length;
  }
  return out;
}

export async function createTgz(entries) {
  return gzip(tar(entries));
}

const dec = new TextDecoder();

function str(b, off, len) {
  let end = off;
  while (end < off + len && b[end] !== 0) end++;
  return dec.decode(b.subarray(off, end));
}

function octal(b, off, len) {
  const s = str(b, off, len).trim();
  return s ? parseInt(s, 8) : 0;
}

// Entries in order: { name, type: "file" | "dir", size, data }.
export function untar(b) {
  const out = [];
  let off = 0;
  let longName = null;
  while (off + 512 <= b.length) {
    const h = b.subarray(off, off + 512);
    if (h.every((x) => x === 0)) break; // end of archive
    const sum = octal(h, 148, 8);
    let check = 0;
    for (let i = 0; i < 512; i++) check += i >= 148 && i < 156 ? 32 : h[i];
    if (sum !== check) throw new Error("The package is damaged (bad tar header checksum)");
    let name = str(h, 0, 100);
    const prefix = h[257] === 0x75 /* "ustar" */ ? str(h, 345, 155) : "";
    if (prefix) name = prefix + "/" + name;
    const size = octal(h, 124, 12);
    const type = String.fromCharCode(h[156] || 0x30);
    const data = b.subarray(off + 512, off + 512 + size);
    if (data.length !== size) throw new Error("The package is cut short");
    off += 512 + Math.ceil(size / 512) * 512;

    if (type === "L") {
      longName = str(data, 0, data.length);
      continue;
    }
    if (type === "x") {
      // pax extended header: lines "len key=value\n"
      const text = dec.decode(data);
      const m = text.match(/(?:^|\n)\d+ path=([^\n]*)\n/);
      if (m) longName = m[1];
      continue;
    }
    if (type === "g") continue;
    if (longName) {
      name = longName;
      longName = null;
    }
    name = name.replace(/^\.\//, "");
    if (type === "5") out.push({ name: name.replace(/\/$/, ""), type: "dir", size: 0, data: null });
    else if (type === "0" || type === "\0" || type === "7")
      out.push({ name, type: "file", size, data });
    // links and devices are not part of an update package; skip them
  }
  return out;
}

// A plain single path segment safe to use under /ext/update/<folder>.
export function isValidUpdateFolder(folder) {
  return (
    typeof folder === "string" &&
    folder.length > 0 &&
    !/^\.+$/.test(folder) &&
    /^[A-Za-z0-9._-]+$/.test(folder)
  );
}

// What the installer needs from a package: the folder that holds update.fuf
// and the files in it, with paths relative to that folder.
export function readPackage(entries) {
  const fuf = entries.find((e) => e.type === "file" && /(^|\/)update\.fuf$/.test(e.name));
  if (!fuf) throw new Error("This is not a Flipper update package (no update.fuf inside)");
  const folder = fuf.name.includes("/") ? fuf.name.slice(0, fuf.name.lastIndexOf("/")) : "";
  if (folder.includes("/")) throw new Error("update.fuf is nested too deep in the package");
  if (folder && !isValidUpdateFolder(folder)) {
    throw new Error("The package has an unsafe folder name: " + folder);
  }
  const files = [];
  for (const e of entries) {
    if (e.type !== "file") continue;
    const inside = folder ? e.name.startsWith(folder + "/") : true;
    if (!inside) continue;
    const rel = folder ? e.name.slice(folder.length + 1) : e.name;
    if (
      !rel ||
      rel.includes("\\") ||
      rel.split("/").some((p) => p === "." || p === ".." || p === "")
    ) {
      throw new Error("The package has a file with a bad name: " + e.name);
    }
    if (!/^[\x20-\x7e]+$/.test(rel))
      throw new Error("The package has a file name the Flipper cannot store: " + rel);
    files.push({ name: rel, data: e.data });
  }
  const manifest = parseManifest(dec.decode(fuf.data));
  return { folder: folder || "update", files, manifest };
}

// update.fuf is "Key: value" lines.
export function parseManifest(text) {
  const m = {};
  for (const line of text.split(/\r?\n/)) {
    const i = line.indexOf(":");
    if (i > 0) m[line.slice(0, i).trim()] = line.slice(i + 1).trim();
  }
  return m;
}
