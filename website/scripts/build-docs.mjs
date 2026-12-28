#!/usr/bin/env node
// Static documentation generator for flipware-fw.dev/docs/.
// Converts curated documentation/*.md files into static HTML pages under
// website/public/docs/<slug>/index.html, regenerates website/public/docs/index.html,
// copies any referenced images from documentation/images/ to website/public/docs/images/,
// and writes website/public/docs/search-index.json (< 150 KB uncompressed).

import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import {
  parseHeadingAnchor,
  render,
  slugifyHeading,
  stripMarkdownInline,
} from "../public/js/markdown.js";

const here = path.dirname(fileURLToPath(import.meta.url));
const repoRoot = path.resolve(here, "../..");
const defaultDocsSourceDir = path.join(repoRoot, "documentation");
const defaultPublicDir = path.join(repoRoot, "website/public");

export const REPO_BLOB_BASE = "https://github.com/calvingunther66/flipware/blob/dev/";
export const REPO_EDIT_BASE = "https://github.com/calvingunther66/flipware/edit/dev/";

export const WEB_TOOLS = [
  {
    id: "tool-update",
    title: "Install",
    url: "/update/",
    summary: "Flash Flipware over USB (Web Serial) or Bluetooth via the Flipper Mobile App.",
    keywords: "web installer flash update firmware usb serial bluetooth qflipper dfu",
  },
  {
    id: "tool-apps",
    title: "Apps catalog",
    url: "/apps/",
    summary: "Install ABI-matched API 88.3 .fap apps over USB or download them directly.",
    keywords: "fap applications catalog install sdk api 88.3",
  },
  {
    id: "tool-files",
    title: "File manager",
    url: "/files/",
    summary: "Browse, upload, download, and back up Flipper Zero SD card files in your browser.",
    keywords: "sd card storage explorer upload download backup files",
  },
  {
    id: "tool-pulse-plotter",
    title: "Pulse Plotter",
    url: "/pulse-plotter/",
    summary:
      "Inspect and slice Flipper Zero Sub-GHz (.sub, .ask.raw, .psk.raw) and Infrared (.ir) signal captures offline in any browser.",
    keywords:
      "pulse plotter sub-ghz subghz infrared ir raw waveform signal protocol slicer ask psk",
  },
  {
    id: "tool-cli",
    title: "Serial CLI",
    url: "/cli/",
    summary: "Run interactive Flipper Zero USB serial CLI commands directly from your browser.",
    keywords: "terminal console shell serial usb commands cli",
  },
  {
    id: "tool-nfc",
    title: "NFC Mfkey32",
    url: "/nfc/",
    summary:
      "Recover MIFARE Classic keys from Flipper Zero reader nonces over USB or offline in your browser.",
    keywords: "nfc mfkey32 mifare classic key recovery dictionary nonces",
  },
  {
    id: "tool-asset-packs",
    title: "Asset packs",
    url: "/asset-packs/",
    summary:
      "Browse community animations, icons, and fonts and install, update, or remove them over USB or ZIP.",
    keywords: "animations icons fonts themes graphics packs",
  },
  {
    id: "tool-paint",
    title: "Paint",
    url: "/paint/",
    summary:
      "Draw 128x64 monochrome graphics, dither images, export PNG, XBM, and BM files, and preview live via Virtual Display.",
    keywords: "paint pixel editor dither floyd steinberg atkinson xbm bm virtual display",
  },
  {
    id: "tool-demo",
    title: "Browser demo",
    url: "/demo/",
    summary:
      "Try Flipware in an emulated Flipper Zero streamed to your browser with no hardware required.",
    keywords: "emulator flipperemu preview try online demo",
  },
  {
    id: "tool-vgm",
    title: "VGM USB Viewer",
    url: "/vgm/",
    summary:
      "View and interact with the Video Game Module USB display stream in Chromium browsers.",
    keywords: "video game module vgm usb display stream desktop hdmi rp2040",
  },
];

export const DOCS = [
  // Guides
  {
    file: "Install.md",
    slug: "install",
    category: "Guides",
    sidebarLabel: "Installing and updating",
    summary: "Web installer, qFlipper, SD card, checking downloads, and recovery.",
  },
  {
    file: "Passkeys.md",
    slug: "passkeys",
    category: "Guides",
    sidebarLabel: "Passkeys",
    summary: "FIDO2 / CTAP2.1 passkeys, on-device UV PIN, and legacy U2F over USB.",
  },
  {
    file: "KeyCombo.md",
    slug: "key-combo",
    category: "Guides",
    sidebarLabel: "Key Combos",
    summary: "Hardware reset, power reset, software DFU, and hardware DFU button sequences.",
  },
  {
    file: "VgmUsbDisplay.md",
    slug: "vgm-usb-display",
    category: "Guides",
    sidebarLabel: "Video Game Module",
    summary: "Video Game Module USB display stream protocol and desktop framing.",
  },
  {
    file: "VgmBench.md",
    slug: "vgm-bench",
    category: "Guides",
    sidebarLabel: "VGM Bench",
    summary: "Logic analyzer, scope and signal generator with the Video Game Module.",
  },
  {
    file: "HostAuth.md",
    slug: "host-auth",
    category: "Guides",
    sidebarLabel: "Host sign-in",
    summary:
      "Unlock the Flipper PIN lock from your computer with Touch ID, Windows Hello, or a security key.",
  },
  // Reference
  {
    file: "PasskeySecurity.md",
    slug: "passkey-security",
    category: "Reference",
    sidebarLabel: "Passkey security",
    summary:
      "Passkey store encryption, anti-rollback design, threat model, and backup recommendations.",
  },
  {
    file: "OTA.md",
    slug: "ota",
    category: "Reference",
    sidebarLabel: "OTA updates",
    summary: "How update packages, first-boot flags, and the on-device updater work.",
  },
  {
    file: "ExpansionModules.md",
    slug: "expansion-modules",
    category: "Reference",
    sidebarLabel: "Expansion modules",
    summary: "Expansion module framing, RPC, and RP2040 coprocessor offload protocol.",
  },
  {
    file: "AppManifests.md",
    slug: "app-manifests",
    category: "Reference",
    sidebarLabel: "App manifests (FAM)",
    summary: "FAM application.fam manifest format for writing Flipper apps.",
  },
  {
    file: "AppsOnSDCard.md",
    slug: "apps-on-sd-card",
    category: "Reference",
    sidebarLabel: "Apps on SD card (FAP)",
    summary: "FAP external app packages, API versioning, and symbol tables.",
  },
  {
    file: "fbt.md",
    slug: "fbt",
    category: "Reference",
    sidebarLabel: "Flipper Build Tool (fbt)",
    summary: "Flipper Build Tool targets, command-line options, and flashing from source.",
  },
  {
    file: "SubGHzSupportedSystems.md",
    slug: "subghz-supported-systems",
    category: "Reference",
    sidebarLabel: "Sub-GHz supported systems",
    summary: "Supported Sub-GHz protocols, rolling codes, and systems.",
  },
  // Contributor
  {
    file: "ModuleSlots.md",
    slug: "module-slots",
    category: "Contributor",
    sidebarLabel: "Module slots",
    summary: "On-demand XIP flash module slots architecture and bundled-app import audit.",
  },
  {
    file: "FirmwareBugTriage.md",
    slug: "firmware-bug-triage",
    category: "Contributor",
    sidebarLabel: "Firmware bug triage",
    summary: "Firmware bug burndown status, fixes, and deferred triage notes.",
  },
  {
    file: "UpstreamSync.md",
    slug: "upstream-sync",
    category: "Contributor",
    sidebarLabel: "Upstream sync",
    summary: "Flipware upstream independence note and manual fix porting workflow.",
  },
];

const DOC_BY_FILENAME = new Map(DOCS.map((d) => [d.file.toLowerCase(), d]));

const escHtml = (s) =>
  String(s ?? "").replace(
    /[&<>"']/g,
    (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" })[c],
  );

/**
 * Rewrite Markdown hrefs found inside documentation/*.md files.
 * - Fragment-only links (#foo) stay as-is.
 * - External http(s) links stay as-is.
 * - Relative .md links pointing to a curated doc rewrite to /docs/<slug>/[#hash].
 * - Other relative or repo-root links resolve to GitHub blob URLs on branch dev.
 */
export function rewriteDocHref(rawHref, docMap = DOC_BY_FILENAME) {
  if (!rawHref || typeof rawHref !== "string") return null;
  const href = rawHref.trim();
  if (!href) return null;
  if (href.startsWith("#")) return href;
  if (/^https?:\/\//i.test(href)) return href;
  if (/^[a-z][a-z0-9+.-]*:/i.test(href)) return null; // reject javascript:, data:, mailto:, etc.

  const hashIdx = href.indexOf("#");
  const pathPart = hashIdx >= 0 ? href.slice(0, hashIdx) : href;
  const hashPart = hashIdx >= 0 ? href.slice(hashIdx) : "";

  // Normalize path relative to repository root (docs live in documentation/)
  let repoRel;
  if (pathPart.startsWith("/")) {
    repoRel = path.posix.normalize(pathPart.slice(1));
  } else {
    repoRel = path.posix.normalize(path.posix.join("documentation", pathPart));
  }

  // Check if it points to a curated documentation/<File>.md
  if (
    repoRel.startsWith("documentation/") &&
    !repoRel.slice("documentation/".length).includes("/")
  ) {
    const filename = repoRel.slice("documentation/".length).toLowerCase();
    const match = docMap.get(filename);
    if (match) {
      return `/docs/${match.slug}/${hashPart}`;
    }
  }

  // Fallback to GitHub blob URL for uncurated repo files
  const cleanRel = repoRel.replace(/^(\.\.\/)+/, "");
  return `${REPO_BLOB_BASE}${cleanRel}${hashPart}`;
}

/**
 * Create an image src rewriter that maps documentation/images/<file> references
 * to /docs/images/<file> and records referenced image filenames for copying.
 */
export function createImageRewriter(referencedImages) {
  return (rawSrc) => {
    if (!rawSrc || typeof rawSrc !== "string") return null;
    const src = rawSrc.trim();
    if (!src) return null;
    if (/^https?:\/\//i.test(src)) return src;
    if (/^[a-z][a-z0-9+.-]*:/i.test(src)) return null;

    let repoRel;
    if (src.startsWith("/")) {
      repoRel = path.posix.normalize(src.slice(1));
    } else {
      repoRel = path.posix.normalize(path.posix.join("documentation", src));
    }

    if (repoRel.startsWith("documentation/images/")) {
      const imgRel = repoRel.slice("documentation/images/".length);
      if (imgRel && !imgRel.startsWith("..")) {
        referencedImages.add(imgRel);
        return `/docs/images/${imgRel}`;
      }
    }

    const cleanRel = repoRel.replace(/^(\.\.\/)+/, "");
    return `${REPO_BLOB_BASE}${cleanRel}`;
  };
}

export const TARGET_INDEX_BYTES = 140 * 1024;
export const MAX_INDEX_BYTES = 150 * 1024;

function truncatePlainText(plain, maxChars) {
  if (maxChars <= 0) return "";
  if (plain.length <= maxChars) return plain;
  const cut = plain.slice(0, maxChars);
  const lastSpace = cut.lastIndexOf(" ");
  return (lastSpace > maxChars * 0.7 ? cut.slice(0, lastSpace) : cut).trim() + "…";
}

/**
 * Extract a concise plain-text search excerpt from Markdown, omitting fenced
 * code blocks so search-index.json stays compact and focused on prose.
 */
export function extractPlainTextExcerpt(md, maxChars = 900) {
  const withoutCode = String(md ?? "")
    .replace(/\r\n?/g, "\n")
    .replace(/```[\s\S]*?```/g, " ")
    .replace(/^#{1,6}\s+.*$/gm, " ")
    .replace(/^\s*\|[\s:|-]+\|\s*$/gm, " ")
    .replace(/\|/g, " ")
    .replace(/^\s*>\s*\[!(?:NOTE|TIP|IMPORTANT|WARNING|CAUTION)\]\s*$/gim, " ")
    .replace(/^\s*>\s?/gm, " ")
    .replace(/^\s*[-*+]\s+/gm, " ")
    .replace(/^\s*\d+\.\s+/gm, " ");

  const plain = stripMarkdownInline(withoutCode).replace(/\s+/g, " ").trim();
  return truncatePlainText(plain, maxChars);
}

/**
 * Split a curated Markdown guide into heading-anchored sections for H2 and H3
 * headings, plus an optional intro section for prose before the first H2/H3.
 * Heading IDs mirror markdown.js render({ headingIds: true, stripFirstH1: true }).
 */
export function extractDocSections(md) {
  const lines = String(md ?? "")
    .replace(/\r\n?/g, "\n")
    .split("\n");
  const usedIds = new Map();
  let seenH1 = false;
  let inFence = false;

  const nextHeadingId = (rawText) => {
    const { text, explicitId } = parseHeadingAnchor(rawText);
    const baseId = explicitId || slugifyHeading(text);
    const count = usedIds.get(baseId) || 0;
    usedIds.set(baseId, count + 1);
    const id = count === 0 ? baseId : `${baseId}-${count + 1}`;
    return { text: stripMarkdownInline(text), id };
  };

  const rawSections = [];
  let current = { id: "", text: "", lines: [], isIntro: true };

  for (let i = 0; i < lines.length; i++) {
    const line = lines[i];
    if (/^```/.test(line)) {
      inFence = !inFence;
      current.lines.push(line);
      continue;
    }
    if (inFence) {
      current.lines.push(line);
      continue;
    }

    const h = /^(#{1,6})\s+(.*)$/.exec(line);
    if (h) {
      let rawLevel = h[1].length;
      const { text, id } = nextHeadingId(h[2]);
      if (rawLevel === 1) {
        if (!seenH1) {
          seenH1 = true;
          continue;
        }
        rawLevel = 2;
      }
      if (rawLevel === 2 || rawLevel === 3) {
        rawSections.push(current);
        current = { id, text, lines: [], isIntro: false };
        continue;
      }
    }
    current.lines.push(line);
  }
  rawSections.push(current);

  const sections = [];
  for (const sec of rawSections) {
    const plain = extractPlainTextExcerpt(sec.lines.join("\n"), Number.POSITIVE_INFINITY);
    if (sec.isIntro && !plain) continue;
    sections.push({
      id: sec.id,
      text: sec.text,
      fullText: plain,
    });
  }
  return sections;
}

/**
 * Proportionally allocate section excerpt budgets across all curated doc sections
 * so the serialized search-index.json stays within targetBytes (default 140 KB,
 * leaving a safety buffer below the 150 KB hard cap).
 */
export function allocateSectionBudgets(searchEntries, targetBytes = TARGET_INDEX_BYTES) {
  const sectionRefs = [];
  for (const entry of searchEntries) {
    if (!Array.isArray(entry.sections)) continue;
    for (const sec of entry.sections) {
      sectionRefs.push({
        sec,
        fullText: String(sec.fullText ?? sec.excerpt ?? ""),
      });
      sec.excerpt = "";
      delete sec.fullText;
    }
  }

  const measureBytes = () =>
    Buffer.byteLength(`${JSON.stringify({ version: 1, entries: searchEntries })}\n`, "utf8");

  if (sectionRefs.length === 0) return measureBytes();

  // Fast path: if all full texts fit within targetBytes, keep them untruncated.
  for (const ref of sectionRefs) {
    ref.sec.excerpt = ref.fullText;
  }
  let currentBytes = measureBytes();
  if (currentBytes <= targetBytes) return currentBytes;

  // Measure base overhead with empty section excerpts.
  for (const ref of sectionRefs) {
    ref.sec.excerpt = "";
  }
  const baseBytes = measureBytes();
  const availableBytes = Math.max(0, targetBytes - baseBytes);

  const nonEmpty = sectionRefs.filter((r) => r.fullText.length > 0);
  const totalFullChars = nonEmpty.reduce((sum, r) => sum + r.fullText.length, 0);
  if (availableBytes === 0 || totalFullChars === 0) return baseBytes;

  const applyBudget = (charBudget) => {
    const budget = Math.max(0, Math.floor(charBudget));
    const allocations = new Array(nonEmpty.length).fill(0);

    // First pass: guarantee a modest floor for short sections so they stay intact.
    const floor = Math.min(120, Math.floor(budget / nonEmpty.length));
    let used = 0;
    for (let i = 0; i < nonEmpty.length; i++) {
      const grant = Math.min(nonEmpty[i].fullText.length, floor);
      allocations[i] = grant;
      used += grant;
    }

    // Second pass: water-fill remaining budget proportionally to remaining length.
    let remainingBudget = Math.max(0, budget - used);
    for (let pass = 0; pass < 4 && remainingBudget > 0; pass++) {
      const deficitTotal = nonEmpty.reduce(
        (sum, r, i) => sum + Math.max(0, r.fullText.length - allocations[i]),
        0,
      );
      if (deficitTotal === 0) break;
      let distributed = 0;
      for (let i = 0; i < nonEmpty.length; i++) {
        const deficit = nonEmpty[i].fullText.length - allocations[i];
        if (deficit <= 0) continue;
        const share = Math.min(deficit, Math.floor((remainingBudget * deficit) / deficitTotal));
        allocations[i] += share;
        distributed += share;
      }
      remainingBudget -= distributed;
      if (distributed === 0) break;
    }

    for (let i = 0; i < nonEmpty.length; i++) {
      nonEmpty[i].sec.excerpt = truncatePlainText(nonEmpty[i].fullText, allocations[i]);
    }
  };

  // Start with a slight safety factor for JSON escaping and multi-byte UTF-8 chars,
  // then tighten if serialized size still exceeds targetBytes.
  let charBudget = Math.floor(availableBytes * 0.96);
  for (let attempt = 0; attempt < 6; attempt++) {
    applyBudget(charBudget);
    currentBytes = measureBytes();
    if (currentBytes <= targetBytes) break;
    const excerptBytes = Math.max(1, currentBytes - baseBytes);
    charBudget = Math.floor(charBudget * (availableBytes / excerptBytes) * 0.98);
  }

  return currentBytes;
}

const HTML_ENTITIES = {
  "&amp;": "&",
  "&lt;": "<",
  "&gt;": ">",
  "&quot;": '"',
  "&#39;": "'",
  "&mdash;": "—",
};

function stripHtmlTags(html) {
  return String(html ?? "")
    .replace(/<[^>]+>/g, " ")
    .replace(/&(?:amp|lt|gt|quot|#39|mdash);/g, (entity) => HTML_ENTITIES[entity])
    .replace(/\s+/g, " ")
    .trim();
}

/**
 * Parse <details id="..."> entries from website/public/faq/index.html for the search index.
 */
export function parseFaqItems(faqHtml) {
  const items = [];
  const re = /<details\s+id="([^"]+)"[^>]*>([\s\S]*?)<\/details>/gi;
  let m = re.exec(faqHtml);
  while (m) {
    const id = m[1];
    const body = m[2];
    const sumMatch = /<summary[^>]*>([\s\S]*?)<\/summary>/i.exec(body);
    if (!sumMatch) {
      m = re.exec(faqHtml);
      continue;
    }
    const title = stripHtmlTags(sumMatch[1]);
    const rest = body.slice(sumMatch.index + sumMatch[0].length);
    const plain = stripHtmlTags(rest);
    const excerpt = plain.length > 500 ? plain.slice(0, 500).replace(/\s+\S*$/, "") + "…" : plain;
    items.push({
      id: `faq-${id}`,
      title,
      category: "FAQ",
      url: `/faq/#${id}`,
      summary: excerpt.length > 160 ? excerpt.slice(0, 160).replace(/\s+\S*$/, "") + "…" : excerpt,
      headings: [],
      excerpt,
    });
    m = re.exec(faqHtml);
  }
  return items;
}

function renderHeader() {
  return `  <a class="skip-link" href="#main">Skip to main content</a>
  <header class="top">
    <a class="brand" href="/"><img src="/img/favicon.png" alt="" width="20" height="20"> Flipware</a>
    <button type="button" class="nav-toggle" id="nav-toggle" aria-expanded="false" aria-controls="primary-nav">
      <svg class="nav-toggle-icon" aria-hidden="true" width="16" height="16" viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-width="1.75" stroke-linecap="square">
        <path d="M2 4h12M2 8h12M2 12h12"></path>
      </svg>
      <span class="nav-toggle-label">Menu</span>
    </button>
    <nav id="primary-nav" aria-label="Primary">
      <a href="/update/" data-cta="nav_install">Install</a>
      <div class="nav-tools">
        <button type="button" class="nav-tools-btn" id="nav-tools-btn" aria-expanded="false" aria-controls="nav-tools-menu">
          <span>Tools</span>
          <svg class="nav-tools-chevron" aria-hidden="true" width="12" height="12" viewBox="0 0 12 12" fill="none" stroke="currentColor" stroke-width="1.5" stroke-linecap="square">
            <path d="M2.5 4.5L6 8L9.5 4.5"></path>
          </svg>
        </button>
        <div class="nav-tools-panel" id="nav-tools-menu" hidden>
          <div class="nav-tools-grid">
            <div class="nav-tools-group">
              <p class="nav-tools-heading">Device &amp; Files</p>
              <ul class="nav-tools-list">
                <li><a href="/apps/" data-cta="nav_apps">Apps</a><span class="nav-tool-desc">Browse ABI-matched .fap catalog</span></li>
                <li><a href="/files/" data-cta="nav_files">Files</a><span class="nav-tool-desc">Manage SD card files over USB</span></li>
                <li><a href="/cli/" data-cta="nav_cli">CLI</a><span class="nav-tool-desc">Interactive serial terminal</span></li>
                <li><a href="/asset-packs/" data-cta="nav_asset_packs">Asset Packs</a><span class="nav-tool-desc">Install custom icons and fonts</span></li>
              </ul>
            </div>
            <div class="nav-tools-group">
              <p class="nav-tools-heading">Signals &amp; Hardware</p>
              <ul class="nav-tools-list">
                <li><a href="/pulse-plotter/" data-cta="nav_pulse_plotter">Pulse Plotter</a><span class="nav-tool-desc">Inspect Sub-GHz and IR waveforms</span></li>
                <li><a href="/nfc/" data-cta="nav_nfc">NFC</a><span class="nav-tool-desc">Read and decode NFC dumps</span></li>
                <li><a href="/vgm/" data-cta="nav_vgm">VGM Viewer</a><span class="nav-tool-desc">Live USB display stream</span></li>
              </ul>
            </div>
            <div class="nav-tools-group">
              <p class="nav-tools-heading">Creative &amp; Sandbox</p>
              <ul class="nav-tools-list">
                <li><a href="/paint/" data-cta="nav_paint">Paint</a><span class="nav-tool-desc">Draw 128x64 Flipper graphics</span></li>
                <li><a href="/demo/" data-cta="nav_demo">Demo</a><span class="nav-tool-desc">Try Flipware in your browser</span></li>
              </ul>
            </div>
          </div>
        </div>
      </div>
      <a href="/releases/" data-cta="nav_releases">Releases</a>
      <a href="/docs/" data-cta="nav_docs" aria-current="page">Docs</a>
      <a href="/faq/" data-cta="nav_faq">FAQ</a>
      <a href="https://github.com/calvingunther66/flipware" data-cta="nav_github">GitHub</a>
    </nav>
  </header>`;
}

function renderFooter() {
  return `  <footer>
    <p>Flipware is not affiliated with Flipper Devices Inc. or the Momentum team. "Flipper Zero" is
      a trademark of Flipper Devices Inc., used only to name the device this firmware runs on.</p>
    <p>This site uses Google Analytics to count visits and see which parts people read, so we know
      what to work on. <button type="button" id="consent-open" class="link-btn">Analytics settings</button></p>
  </footer>

  <dialog id="consent" class="consent" aria-label="Analytics consent">
    <h2 class="consent-title">Analytics consent</h2>
    <p>Can we count your visit with Google Analytics? It helps us see what people read. No ads, no
      selling data.</p>
    <div class="consent-actions">
      <button type="button" class="btn primary" data-consent="granted">Allow</button>
      <button type="button" class="btn" data-consent="denied">No thanks</button>
      <button type="button" class="btn" data-consent-close>Close</button>
    </div>
  </dialog>`;
}

function renderSearchSection() {
  return `    <section class="docs-search" aria-label="Documentation search">
      <div class="docs-search-row">
        <div class="docs-search-field">
          <svg class="docs-search-icon" aria-hidden="true" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2">
            <circle cx="11" cy="11" r="8"></circle>
            <path d="m21 21-4.3-4.3"></path>
          </svg>
          <input id="docs-search-input" type="search" autocomplete="off" spellcheck="false"
            aria-label="Search docs, tools, and guides"
            placeholder="Search docs, tools, and guides...">
          <kbd class="docs-search-kbd" aria-hidden="true">Ctrl+K</kbd>
        </div>
        <button type="button" class="btn-inline docs-sidebar-toggle" id="docs-sidebar-toggle"
          aria-expanded="false" aria-controls="docs-sidebar">Docs menu</button>
      </div>
      <div class="docs-filter-row" role="group" aria-label="Filter search by category">
        <button type="button" class="docs-filter-btn" data-docs-category="All" aria-pressed="true">All</button>
        <button type="button" class="docs-filter-btn" data-docs-category="Web tools" aria-pressed="false">Web tools</button>
        <button type="button" class="docs-filter-btn" data-docs-category="Guides" aria-pressed="false">Guides</button>
        <button type="button" class="docs-filter-btn" data-docs-category="Reference" aria-pressed="false">Reference</button>
        <button type="button" class="docs-filter-btn" data-docs-category="Contributor" aria-pressed="false">Contributor</button>
        <button type="button" class="docs-filter-btn" data-docs-category="FAQ" aria-pressed="false">FAQ</button>
      </div>
      <div id="docs-search-results" class="docs-search-results" hidden></div>
    </section>`;
}

function renderSidebar(activeSlug) {
  const guides = DOCS.filter((d) => d.category === "Guides");
  const reference = DOCS.filter((d) => d.category === "Reference");
  const contributor = DOCS.filter((d) => d.category === "Contributor");
  const contributorActive = contributor.some((d) => d.slug === activeSlug);

  const chevron = `<svg class="docs-chevron" aria-hidden="true" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2"><path d="m6 9 6 6 6-6"></path></svg>`;

  const toolItems = WEB_TOOLS.map(
    (t) => `            <li><a href="${escHtml(t.url)}">${escHtml(t.title)}</a></li>`,
  ).join("\n");

  const guideItems = guides
    .map((d) => {
      const current = activeSlug === d.slug ? ' aria-current="page" class="active"' : "";
      return `            <li><a href="/docs/${escHtml(d.slug)}/"${current}>${escHtml(d.sidebarLabel)}</a></li>`;
    })
    .join("\n");

  const refItems = reference
    .map((d) => {
      const current = activeSlug === d.slug ? ' aria-current="page" class="active"' : "";
      return `            <li><a href="/docs/${escHtml(d.slug)}/"${current}>${escHtml(d.sidebarLabel)}</a></li>`;
    })
    .join("\n");

  const contributorItems = contributor
    .map((d) => {
      const current = activeSlug === d.slug ? ' aria-current="page" class="active"' : "";
      return `            <li><a href="/docs/${escHtml(d.slug)}/"${current}>${escHtml(d.sidebarLabel)}</a></li>`;
    })
    .join("\n");

  const overviewCurrent = activeSlug === null ? ' aria-current="page" class="active"' : "";
  const contributorExpanded = contributorActive ? "true" : "false";
  const contributorHidden = contributorActive ? "" : " hidden";

  return `      <aside id="docs-sidebar" class="docs-sidebar" aria-label="Documentation navigation">
        <div class="docs-nav-overview">
          <a href="/docs/"${overviewCurrent}>Docs overview</a>
        </div>
        <div class="docs-nav-group">
          <button type="button" class="docs-nav-heading" data-toggle-group="web-tools" aria-expanded="true" aria-controls="group-web-tools">
            <span>Web tools</span>${chevron}
          </button>
          <ul id="group-web-tools" class="docs-nav-list">
${toolItems}
          </ul>
        </div>
        <div class="docs-nav-group">
          <button type="button" class="docs-nav-heading" data-toggle-group="guides" aria-expanded="true" aria-controls="group-guides">
            <span>Guides</span>${chevron}
          </button>
          <ul id="group-guides" class="docs-nav-list">
${guideItems}
          </ul>
        </div>
        <div class="docs-nav-group">
          <button type="button" class="docs-nav-heading" data-toggle-group="reference" aria-expanded="true" aria-controls="group-reference">
            <span>Reference</span>${chevron}
          </button>
          <ul id="group-reference" class="docs-nav-list">
${refItems}
          </ul>
        </div>
        <div class="docs-nav-group">
          <button type="button" class="docs-nav-heading" data-toggle-group="contributor" aria-expanded="${contributorExpanded}" aria-controls="group-contributor">
            <span>Contributor</span>${chevron}
          </button>
          <ul id="group-contributor" class="docs-nav-list"${contributorHidden}>
${contributorItems}
          </ul>
        </div>
      </aside>`;
}

function renderToc(title, headings) {
  const tocItems = headings.filter((h) => h.level === 2 || h.level === 3);
  if (tocItems.length === 0) {
    return `      <aside class="docs-toc" aria-label="On this page">
        <h2 class="docs-toc-heading">On this page</h2>
        <nav aria-label="Table of contents">
          <a href="#overview" class="active" aria-current="location">Overview</a>
        </nav>
      </aside>`;
  }

  const links = [
    `          <a href="#overview" class="active" aria-current="location">Overview</a>`,
    ...tocItems.map((h) => {
      const cls = h.level === 3 ? ' class="toc-sub"' : "";
      return `          <a href="#${escHtml(h.id)}"${cls}>${escHtml(h.text)}</a>`;
    }),
  ].join("\n");

  return `      <aside class="docs-toc" aria-label="On this page">
        <h2 class="docs-toc-heading">On this page</h2>
        <nav aria-label="Table of contents">
${links}
        </nav>
      </aside>`;
}

function renderArticlePage({ doc, title, bodyHtml, headings }) {
  const editUrl = `${REPO_EDIT_BASE}documentation/${doc.file}`;
  const description = doc.summary || `${title} — Flipware documentation.`;

  return `<!doctype html>
<html lang="en">
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width, initial-scale=1">
  <title>${escHtml(title)} · Docs · Flipware</title>
  <meta name="description" content="${escHtml(description)}">
  <link rel="icon" href="/img/favicon.png">
  <link rel="stylesheet" href="/style.css">
  <script src="/analytics.js"></script>
  <script type="module" src="/js/nav.js"></script>
</head>
<body class="docs-page">
${renderHeader()}

  <main id="main" tabindex="-1">
${renderSearchSection()}

    <div class="docs-layout">
${renderSidebar(doc.slug)}

      <article class="docs-article">
        <header class="docs-article-header">
          <h1 id="overview">${escHtml(title)}</h1>
          <a class="docs-edit-link" href="${escHtml(editUrl)}">
            <span>Edit on GitHub</span>
            <svg aria-hidden="true" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2">
              <path d="M18 13v6a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2V8a2 2 0 0 1 2-2h6"></path>
              <polyline points="15 3 21 3 21 9"></polyline>
              <line x1="10" x2="21" y1="14" y2="3"></line>
            </svg>
          </a>
        </header>
        <div class="docs-content">
${bodyHtml}
        </div>
      </article>

${renderToc(title, headings)}
    </div>
  </main>

${renderFooter()}
  <script type="module" src="/js/docs-page.js"></script>
</body>
</html>
`;
}

function renderDocsHubPage(docEntries) {
  const guides = docEntries.filter((d) => d.category === "Guides");
  const reference = docEntries.filter((d) => d.category === "Reference");
  const contributor = docEntries.filter((d) => d.category === "Contributor");

  const webToolCards = WEB_TOOLS.map(
    (t) =>
      `            <li><a href="${escHtml(t.url)}">${escHtml(t.title)}</a> <span>${escHtml(t.summary)}</span></li>`,
  ).join("\n");

  const guideLinks = guides
    .map(
      (d) =>
        `            <li><a href="/docs/${escHtml(d.slug)}/">${escHtml(d.title)}</a> <span>${escHtml(d.summary)}</span></li>`,
    )
    .join("\n");

  const refLinks = reference
    .map(
      (d) =>
        `            <li><a href="/docs/${escHtml(d.slug)}/">${escHtml(d.sidebarLabel)}</a> <span>${escHtml(d.summary)}</span></li>`,
    )
    .join("\n");

  const contributorLinks = contributor
    .map(
      (d) =>
        `            <li><a href="/docs/${escHtml(d.slug)}/">${escHtml(d.sidebarLabel)}</a> <span>${escHtml(d.summary)}</span></li>`,
    )
    .join("\n");

  return `<!doctype html>
<html lang="en">
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width, initial-scale=1">
  <title>Docs · Flipware</title>
  <meta name="description" content="Searchable Flipware documentation: web tools, firmware guides, passkeys, key combos, Video Game Module, and technical reference.">
  <link rel="icon" href="/img/favicon.png">
  <link rel="stylesheet" href="/style.css">
  <script src="/analytics.js"></script>
  <script type="module" src="/js/nav.js"></script>
</head>
<body class="docs-page">
${renderHeader()}

  <main id="main" tabindex="-1">
${renderSearchSection()}

    <div class="docs-layout docs-layout-hub">
${renderSidebar(null)}

      <div class="docs-hub">
        <section class="page-head">
          <h1>Docs</h1>
          <p class="lede left">Search and read Flipware guides, browser tools, and technical reference right on this site.
            Source Markdown lives in <a href="https://github.com/calvingunther66/flipware/tree/dev/documentation">documentation/</a>;
            additional wiki articles live in the <a href="https://github.com/calvingunther66/flipware/wiki">GitHub wiki</a>.</p>
        </section>

        <section id="web-tools">
          <h2>Web tools</h2>
          <ul class="links">
${webToolCards}
          </ul>
        </section>

        <section id="guides">
          <h2>Guides</h2>
          <ul class="links">
${guideLinks}
            <li><a href="https://github.com/calvingunther66/flipware/wiki/Features">Features (wiki)</a> <span>everything Flipware adds to Momentum, and what's been tested on a real Flipper</span></li>
            <li><a href="https://github.com/calvingunther66/flipware/wiki/Sub-GHz-Capture-Compare">Sub-GHz capture compare (wiki)</a> <span>compare two saved signals bit by bit</span></li>
            <li><a href="https://github.com/calvingunther66/flipware/wiki/Seed-Capturer">Seed Capturer (wiki)</a> <span>FAAC SLH, Genius and Erreka seeds</span></li>
            <li><a href="https://github.com/calvingunther66/flipware/wiki/Building-from-Source">Building from source (wiki)</a> <span>toolchain, <code>./fbt</code>, flashing your own build</span></li>
            <li><a href="https://github.com/calvingunther66/flipware/wiki/Contributing">Contributing (wiki)</a> <span>issues, pull requests and the changelog</span></li>
          </ul>
        </section>

        <section id="rebuild-fap">
          <h2>Rebuilding third-party <code>.fap</code> apps (API 88.3)</h2>
          <p class="note">Need a Momentum 87.x or unlisted app that is not in the <a href="/apps/">Apps catalog</a>?
            Point <a href="https://pypi.org/project/ufbt/">uFBT</a> at the release SDK archive
            (<code>flipper-z-f7-sdk-&lt;tag&gt;.zip</code>) from the
            <a href="https://github.com/calvingunther66/flipware/releases/latest">latest Flipware release</a>
            (or browse <a href="/releases/">Releases</a>) and compile the app locally. If the app used the
            94 Infrared button icons removed from firmware flash in API 88.0, add <code>fap_libs=["assets"]</code>
            to its <code>application.fam</code>.</p>
          <div class="doc-code code">
            <div class="doc-code-bar">
              <span class="doc-code-lang">shell</span>
              <button class="copy doc-copy-btn" type="button" data-copy="rebuild-fap-cmd" data-copy-label="Rebuild .fap commands" aria-label="Copy Rebuild .fap commands">Copy</button>
            </div>
<pre tabindex="0" role="group" aria-label="Rebuild .fap commands"><code id="rebuild-fap-cmd">pip install --upgrade ufbt
ufbt update --url=https://github.com/calvingunther66/Flipware/releases/download/&lt;tag&gt;/flipper-z-f7-sdk-&lt;tag&gt;.zip
cd /path/to/your-app
ufbt</code></pre>
            <span class="sr-only" role="status" aria-live="polite" aria-atomic="true" data-copy-status></span>
          </div>
        </section>

        <section id="reference">
          <h2>Reference</h2>
          <ul class="links">
${refLinks}
            <li><a href="https://github.com/calvingunther66/flipware/tree/dev/documentation/js">JavaScript (GitHub)</a> <span>the JS engine and its modules</span></li>
            <li><a href="https://github.com/calvingunther66/flipware/tree/dev/documentation/file_formats">File formats (GitHub)</a> <span>.sub, .ir, .nfc, .rfid and friends</span></li>
          </ul>
        </section>

        <section id="contributor">
          <h2>Contributor</h2>
          <ul class="links">
${contributorLinks}
          </ul>
        </section>

        <section id="project">
          <h2>Project</h2>
          <ul class="links">
            <li><a href="https://github.com/calvingunther66/flipware/blob/dev/ROADMAP.md">Roadmap</a> <span>what's planned, stage by stage</span></li>
            <li><a href="https://github.com/calvingunther66/flipware/blob/dev/CHANGELOG.md">Changelog</a> <span>every change, by release</span></li>
            <li><a href="https://github.com/calvingunther66/flipware/issues">Issues</a> <span>ask a question, report a bug or ask for a feature</span></li>
          </ul>
        </section>
      </div>
    </div>
  </main>

${renderFooter()}
  <script type="module" src="/js/docs-page.js"></script>
</body>
</html>
`;
}

/**
 * Copy referenced documentation images from docsSourceDir/images to outDocsDir/images.
 */
export function copyReferencedImages(referencedImages, docsSourceDir, outDocsDir) {
  const imagesOutDir = path.join(outDocsDir, "images");
  const copied = [];
  for (const relImg of referencedImages) {
    const srcPath = path.join(docsSourceDir, "images", relImg);
    if (!fs.existsSync(srcPath)) continue;
    const dstPath = path.join(imagesOutDir, relImg);
    fs.mkdirSync(path.dirname(dstPath), { recursive: true });
    fs.copyFileSync(srcPath, dstPath);
    copied.push(relImg);
  }
  return copied;
}

export function buildDocs({
  docsSourceDir = defaultDocsSourceDir,
  publicDir = defaultPublicDir,
} = {}) {
  const outDocsDir = path.join(publicDir, "docs");
  fs.mkdirSync(outDocsDir, { recursive: true });

  const referencedImages = new Set();
  const imageRewriter = createImageRewriter(referencedImages);
  const searchEntries = [];
  const docEntries = [];

  // 1. Index Web tools
  for (const tool of WEB_TOOLS) {
    searchEntries.push({
      id: tool.id,
      title: tool.title,
      category: "Web tools",
      url: tool.url,
      summary: tool.summary,
      headings: [],
      excerpt: `${tool.summary} ${tool.keywords}`,
    });
  }

  // 2. Render & index curated documentation/*.md files
  for (const doc of DOCS) {
    const srcPath = path.join(docsSourceDir, doc.file);
    const md = fs.readFileSync(srcPath, "utf8");
    const headings = [];

    const bodyHtml = render(md, {
      base: `${REPO_BLOB_BASE}documentation/`,
      headingIds: true,
      stripFirstH1: true,
      rewriteHref: (href) => rewriteDocHref(href),
      rewriteImageSrc: imageRewriter,
      onHeading: (h) => headings.push(h),
      codeCopyButtons: true,
    });

    const firstH1 = headings.find((h) => h.level === 1);
    const title = firstH1 ? firstH1.text : doc.sidebarLabel;

    const slugDir = path.join(outDocsDir, doc.slug);
    fs.mkdirSync(slugDir, { recursive: true });
    const html = renderArticlePage({ doc, title, bodyHtml, headings });
    fs.writeFileSync(path.join(slugDir, "index.html"), html, "utf8");

    docEntries.push({ ...doc, title });

    const sections = extractDocSections(md);
    searchEntries.push({
      id: `doc-${doc.slug}`,
      title,
      category: doc.category,
      url: `/docs/${doc.slug}/`,
      summary: doc.summary,
      headings: headings
        .filter((h) => h.level >= 2 && h.level <= 3)
        .map((h) => ({ text: h.text, id: h.id })),
      excerpt: `${doc.summary} ${doc.file}`.trim(),
      sections,
    });
  }

  // 3. Index the on-page Rebuild .fap apps guide on /docs/#rebuild-fap
  searchEntries.push({
    id: "guide-rebuild-fap",
    title: "Rebuilding third-party .fap apps (API 88.3)",
    category: "Guides",
    url: "/docs/#rebuild-fap",
    summary:
      "Rebuild Momentum 87.x or unlisted .fap apps locally using uFBT and the Flipware release SDK.",
    headings: [],
    excerpt:
      "Rebuild third-party .fap apps for Flipware API 88.3 with ufbt update and flipper-z-f7-sdk-<tag>.zip. Add fap_libs=['assets'] to application.fam if the app used the 94 Infrared button icons removed in API 88.0.",
  });

  // 4. Index FAQ entries from website/public/faq/index.html
  const faqPath = path.join(publicDir, "faq/index.html");
  if (fs.existsSync(faqPath)) {
    const faqHtml = fs.readFileSync(faqPath, "utf8");
    searchEntries.push(...parseFaqItems(faqHtml));
  }

  // 5. Write website/public/docs/index.html
  const hubHtml = renderDocsHubPage(docEntries);
  fs.writeFileSync(path.join(outDocsDir, "index.html"), hubHtml, "utf8");

  // 6. Copy any referenced images from documentation/images/
  const copiedImages = copyReferencedImages(referencedImages, docsSourceDir, outDocsDir);

  // 7. Allocate section excerpt budgets and write website/public/docs/search-index.json
  allocateSectionBudgets(searchEntries, TARGET_INDEX_BYTES);
  const indexJson = JSON.stringify({ version: 1, entries: searchEntries });
  const indexPath = path.join(outDocsDir, "search-index.json");
  fs.writeFileSync(indexPath, indexJson + "\n", "utf8");

  const indexBytes = Buffer.byteLength(indexJson + "\n", "utf8");
  if (indexBytes >= MAX_INDEX_BYTES) {
    throw new Error(`search-index.json exceeded 150 KB budget (${indexBytes} bytes)`);
  }

  return {
    pagesBuilt: docEntries.length + 1,
    entriesIndexed: searchEntries.length,
    indexBytes,
    copiedImages,
  };
}

const isDirectRun =
  process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url);

if (isDirectRun) {
  const result = buildDocs();
  console.log(
    `Built ${result.pagesBuilt} docs pages, indexed ${result.entriesIndexed} entries (${(result.indexBytes / 1024).toFixed(1)} KB), copied ${result.copiedImages.length} images.`,
  );
}
