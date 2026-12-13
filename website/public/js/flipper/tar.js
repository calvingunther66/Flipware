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
    else if (type === "0" || type === "\0" || type === "7") out.push({ name, type: "file", size, data });
    // links and devices are not part of an update package; skip them
  }
  return out;
}

// A plain single path segment safe to use under /ext/update/<folder>.
export function isValidUpdateFolder(folder) {
  return (
    typeof folder === "string" &&
    folder.length > 0 &&
    folder.trim() === folder &&
    !/[/\\]/.test(folder) &&
    /^[\x20-\x7e]+$/.test(folder) &&
    !/^\.+$/.test(folder)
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
    throw new Error("The package has a bad update folder name: " + folder);
  }
  const files = [];
  for (const e of entries) {
    if (e.type !== "file") continue;
    const inside = folder ? e.name.startsWith(folder + "/") : true;
    if (!inside) continue;
    const rel = folder ? e.name.slice(folder.length + 1) : e.name;
    if (!rel || rel.split("/").some((p) => p === "." || p === ".." || p === "")) {
      throw new Error("The package has a file with a bad name: " + e.name);
    }
    if (!/^[\x20-\x7e]+$/.test(rel)) throw new Error("The package has a file name the Flipper cannot store: " + rel);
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
