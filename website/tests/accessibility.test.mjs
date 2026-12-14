// Static accessibility checks across all 6 website pages:
// skip links, named primary navigation landmark, main focus target,
// single h1 heading hierarchy, and shared shell on 404.html.
import { test } from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { JSDOM } from "jsdom";

const here = path.dirname(fileURLToPath(import.meta.url));
const publicDir = path.join(here, "../public");

const pages = [
  { file: "index.html", url: "https://flipware-fw.dev/" },
  { file: "update/index.html", url: "https://flipware-fw.dev/update/" },
  { file: "vgm/index.html", url: "https://flipware-fw.dev/vgm/" },
  { file: "apps/index.html", url: "https://flipware-fw.dev/apps/" },
  { file: "releases/index.html", url: "https://flipware-fw.dev/releases/" },
  { file: "docs/index.html", url: "https://flipware-fw.dev/docs/" },
  { file: "faq/index.html", url: "https://flipware-fw.dev/faq/" },
  { file: "404.html", url: "https://flipware-fw.dev/404.html" },
];

function loadPage(page) {
  const html = fs.readFileSync(path.join(publicDir, page.file), "utf8");
  return new JSDOM(html, { url: page.url }).window.document;
}

test("all 6 pages have a skip link before header.top, named primary nav, and focusable main", () => {
  for (const page of pages) {
    const doc = loadPage(page);
    const firstEl = doc.body.firstElementChild;
    assert.ok(firstEl, `${page.file}: body has a first element`);
    assert.equal(firstEl.tagName, "A", `${page.file}: first element in body is <a>`);
    assert.equal(firstEl.className, "skip-link", `${page.file}: skip link has class="skip-link"`);
    assert.equal(firstEl.getAttribute("href"), "#main", `${page.file}: skip link targets #main`);
    assert.equal(firstEl.textContent.trim(), "Skip to main content", `${page.file}: skip link text`);

    const header = doc.querySelector("header.top");
    assert.ok(header, `${page.file}: has <header class="top">`);
    assert.equal(firstEl.nextElementSibling, header, `${page.file}: skip link precedes <header class="top">`);

    const nav = header.querySelector("nav");
    assert.ok(nav, `${page.file}: header.top contains <nav>`);
    assert.equal(nav.getAttribute("aria-label"), "Primary", `${page.file}: nav has aria-label="Primary"`);

    const main = doc.querySelector("main");
    assert.ok(main, `${page.file}: has <main>`);
    assert.equal(main.getAttribute("id"), "main", `${page.file}: main has id="main"`);
    assert.equal(main.getAttribute("tabindex"), "-1", `${page.file}: main has tabindex="-1"`);
  }
});

test("all 6 pages have exactly one h1 heading with expected accessible name", () => {
  for (const page of pages) {
    const doc = loadPage(page);
    const h1s = doc.querySelectorAll("h1");
    assert.equal(h1s.length, 1, `${page.file}: has exactly one <h1>`);
  }

  const homeDoc = loadPage(pages[0]);
  const homeH1 = homeDoc.querySelector("h1");
  const wordmark = homeH1.querySelector('img.wordmark[alt="Flipware"]');
  assert.ok(wordmark, "index.html: h1 wraps the Flipware wordmark image with alt='Flipware'");
  const firstH2 = homeDoc.querySelector("h2");
  assert.equal(firstH2?.textContent.trim(), "What Flipware adds");
  assert.ok(
    Boolean(homeH1.compareDocumentPosition(firstH2) & 4),
    "index.html: h1 precedes h2 'What Flipware adds'",
  );

  const notFoundDoc = loadPage(pages.find((p) => p.file === "404.html"));
  const notFoundH1 = notFoundDoc.querySelector("h1");
  assert.equal(notFoundH1.textContent.trim(), "404: nothing here.");
  assert.ok(notFoundH1.classList.contains("tagline"), "404.html: h1 preserves tagline class");
  assert.ok(notFoundDoc.querySelector("header.top"), "404.html: includes shared header.top");
  assert.ok(notFoundDoc.querySelector("footer"), "404.html: includes shared footer");
});

test("style.css defines focus-visible skip-link rules and hero h1 reset", () => {
  const css = fs.readFileSync(path.join(publicDir, "style.css"), "utf8");
  assert.match(css, /\.skip-link\s*\{/);
  assert.match(css, /\.skip-link:focus\b/);
  assert.match(css, /\.skip-link:focus-visible\b/);
  assert.match(css, /background:\s*var\(--ink\)/);
  assert.match(css, /color:\s*var\(--bg\)/);
  assert.match(css, /main:focus\s*\{\s*outline:\s*none;\s*\}/);
  assert.match(css, /\.hero\s+h1/);
});

test("faq #stuck lists inline DFU recovery steps, qFlipper Repair, and recovery links", () => {
  const doc = loadPage(pages.find((p) => p.file === "faq/index.html"));
  const stuck = doc.getElementById("stuck");
  assert.ok(stuck, "faq/index.html has #stuck entry");
  const text = stuck.textContent;
  assert.match(text, /LEFT \+ BACK/);
  assert.match(text, /OK \+ BACK/);
  assert.match(text, /Settings\s*>\s*Power\s*>\s*Reboot\s*>\s*Firmware Upgrade/);
  assert.match(text, /Repair/);
  assert.match(text, /flpw-002/);

  const recoveryGuideUrl = "https://docs.flipper.net/zero/basics/firmware-update/firmware-recovery";
  const hrefs = [...stuck.querySelectorAll("a")].map((a) => a.getAttribute("href"));
  assert.ok(
    hrefs.some((h) => h === recoveryGuideUrl),
    "#stuck links to Official Firmware recovery guide",
  );
  assert.ok(
    hrefs.some((h) => /documentation\/KeyCombo\.md$/.test(h || "")),
    "#stuck links to documentation/KeyCombo.md",
  );
});

test("faq #bug and /docs/ include GitHub Discussions links", () => {
  const discussionsUrl = "https://github.com/calvingunther66/Flipware/discussions";

  const faqDoc = loadPage(pages.find((p) => p.file === "faq/index.html"));
  const bug = faqDoc.getElementById("bug");
  assert.ok(bug, "faq/index.html has #bug entry");
  assert.ok(
    [...bug.querySelectorAll("a")].some((a) => a.getAttribute("href") === discussionsUrl),
    "#bug links to GitHub Discussions",
  );

  const docsDoc = loadPage(pages.find((p) => p.file === "docs/index.html"));
  const project = docsDoc.getElementById("project");
  assert.ok(project, "docs/index.html has #project section");
  assert.ok(
    [...project.querySelectorAll("a")].some((a) => a.getAttribute("href") === discussionsUrl),
    "/docs/ #project links to GitHub Discussions",
  );
});

test("scrollable tool regions are keyboard-focusable with named region landmarks and focus-visible styles", () => {
  const scrollableRegions = [
    { file: "apps/index.html", url: "https://flipware-fw.dev/apps/", selector: "#sdk-command" },
    { file: "apps/index.html", url: "https://flipware-fw.dev/apps/", selector: "pre#log" },
    { file: "files/index.html", url: "https://flipware-fw.dev/files/", selector: ".file-table-wrap" },
    { file: "files/index.html", url: "https://flipware-fw.dev/files/", selector: "pre#log" },
    { file: "update/index.html", url: "https://flipware-fw.dev/update/", selector: "pre#log" },
    { file: "asset-packs/index.html", url: "https://flipware-fw.dev/asset-packs/", selector: "pre#log" },
  ];

  for (const entry of scrollableRegions) {
    const doc = loadPage(entry);
    const el = doc.querySelector(entry.selector);
    assert.ok(el, `${entry.file}: has ${entry.selector}`);
    assert.equal(el.getAttribute("tabindex"), "0", `${entry.file}: ${entry.selector} has tabindex="0"`);
    assert.equal(el.getAttribute("role"), "region", `${entry.file}: ${entry.selector} has role="region"`);
    const label = (el.getAttribute("aria-label") || "").trim();
    assert.ok(label.length > 0, `${entry.file}: ${entry.selector} has a non-empty aria-label`);
  }

  const css = fs.readFileSync(path.join(publicDir, "style.css"), "utf8");
  assert.match(
    css,
    /\.hostauth-cmd code:focus-visible,\s*\.file-table-wrap:focus-visible,\s*pre:focus-visible\s*\{[^}]*outline:\s*2px solid var\(--accent\);[^}]*outline-offset:\s*2px;/,
    "style.css applies shared accent focus-visible outline to pre, .hostauth-cmd code, and .file-table-wrap",
  );
});
