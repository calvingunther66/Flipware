// Unit and JSDOM tests for static docs generation, link/image rewriting,
// search indexing, client-side search UI, and stale-claim regressions.
import { test } from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { JSDOM } from "jsdom";

import { render, parseHeadingAnchor, slugifyHeading } from "../public/js/markdown.js";
import {
  DOCS,
  WEB_TOOLS,
  REPO_BLOB_BASE,
  TARGET_INDEX_BYTES,
  rewriteDocHref,
  createImageRewriter,
  copyReferencedImages,
  extractPlainTextExcerpt,
  extractDocSections,
  allocateSectionBudgets,
  parseFaqItems,
} from "../scripts/build-docs.mjs";
import {
  searchDocs,
  buildSnippet,
  buildHighlightRegex,
  prepareSearchEntries,
  initDocsPage,
} from "../public/js/docs-page.js";

const here = path.dirname(fileURLToPath(import.meta.url));
const repoRoot = path.resolve(here, "../..");
const publicDir = path.join(here, "../public");
const docsDir = path.join(publicDir, "docs");

test("markdown parser strips Doxygen {#anchor} attributes and generates heading IDs", () => {
  assert.deepEqual(parseHeadingAnchor("Key Combos {#key_combos}"), {
    text: "Key Combos",
    explicitId: "key_combos",
  });
  assert.equal(slugifyHeading("Hardware Reset + Software DFU"), "hardware-reset-software-dfu");

  const headings = [];
  const html = render("# Key Combos {#key_combos}\n\n## Basic combos\n\n## Basic combos\n", {
    headingIds: true,
    stripFirstH1: true,
    onHeading: (h) => headings.push(h),
  });

  assert.equal(headings.length, 3);
  assert.deepEqual(headings[0], { level: 1, id: "key_combos", text: "Key Combos" });
  assert.deepEqual(headings[1], { level: 2, id: "basic-combos", text: "Basic combos" });
  assert.deepEqual(headings[2], { level: 2, id: "basic-combos-2", text: "Basic combos" });
  assert.doesNotMatch(html, /\{#key_combos\}/);
  assert.doesNotMatch(html, /<h1\b/);
  assert.match(
    html,
    /<h2 id="basic-combos">Basic combos<a class="heading-anchor" href="#basic-combos"/,
  );
  assert.match(
    html,
    /<h2 id="basic-combos-2">Basic combos<a class="heading-anchor" href="#basic-combos-2"/,
  );
});

test("heading anchors omit aria-hidden on links and expose escaped aria-label names", () => {
  const md = [
    "# Top Title",
    "",
    "## Plain Heading",
    "",
    "### Inline `code`, **bold**, *italic*, and [link](https://example.com)",
    "",
    "## Special & \"Quoted\" <Chars> & 'Single'",
    "",
    "## ![](icon.png)",
  ].join("\n");

  const html = render(md, { headingIds: true });
  const doc = new JSDOM(`<!doctype html><body>${html}</body>`).window.document;

  assert.equal(doc.querySelector("h1 a.heading-anchor"), null, "h1 does not emit a heading anchor");
  assert.equal(
    doc.querySelectorAll('a.heading-anchor[aria-hidden="true"]').length,
    0,
    "no heading anchor link has aria-hidden='true'",
  );

  const anchors = [...doc.querySelectorAll("a.heading-anchor")];
  assert.equal(anchors.length, 4);

  assert.equal(anchors[0].getAttribute("href"), "#plain-heading");
  assert.equal(anchors[0].getAttribute("aria-label"), "Link to section: Plain Heading");

  assert.equal(
    anchors[1].getAttribute("aria-label"),
    "Link to section: Inline code, bold, italic, and link",
  );

  assert.equal(
    anchors[2].getAttribute("aria-label"),
    "Link to section: Special & \"Quoted\" <Chars> & 'Single'",
  );

  assert.equal(anchors[3].getAttribute("aria-label"), "Link to section");

  for (const anchor of anchors) {
    assert.equal(anchor.getAttribute("aria-hidden"), null);
    const glyph = anchor.querySelector('span[aria-hidden="true"]');
    assert.ok(glyph, "decorative # glyph is wrapped in <span aria-hidden='true'>");
    assert.equal(glyph.textContent, "#");
  }
});

test("rewriteDocHref rewrites curated .md links to /docs/<slug>/ and resolves others to GitHub", () => {
  assert.equal(rewriteDocHref("PasskeySecurity.md"), "/docs/passkey-security/");
  assert.equal(rewriteDocHref("./AppsOnSDCard.md"), "/docs/apps-on-sd-card/");
  assert.equal(rewriteDocHref("OTA.md#first-boot-flag"), "/docs/ota/#first-boot-flag");
  assert.equal(rewriteDocHref("KeyCombo.md"), "/docs/key-combo/");
  assert.equal(rewriteDocHref("#local-anchor"), "#local-anchor");
  assert.equal(rewriteDocHref("https://flipware-fw.dev/vgm/"), "https://flipware-fw.dev/vgm/");
  assert.equal(rewriteDocHref("javascript:alert(1)"), null);

  // Uncurated repo links fall back to GitHub blob URLs
  assert.equal(
    rewriteDocHref("HostAuthHardwareTest.md"),
    `${REPO_BLOB_BASE}documentation/HostAuthHardwareTest.md`,
  );
  assert.equal(rewriteDocHref("../CONTRIBUTING.md"), `${REPO_BLOB_BASE}CONTRIBUTING.md`);
  assert.equal(rewriteDocHref("/ReadMe.md"), `${REPO_BLOB_BASE}ReadMe.md`);
  assert.equal(
    rewriteDocHref("/documentation/SubGHzRemoteProg.md"),
    `${REPO_BLOB_BASE}documentation/SubGHzRemoteProg.md`,
  );
});

test("markdown image rewriter maps documentation/images/ references and copies files", () => {
  const referenced = new Set();
  const rewriter = createImageRewriter(referenced);

  const html = render(
    "Diagram:\n\n![Submenu](images/submenu.png)\n![Dialog](./images/dialog.png)",
    {
      rewriteImageSrc: rewriter,
    },
  );

  assert.match(html, /<img src="\/docs\/images\/submenu\.png" alt="Submenu" loading="lazy">/);
  assert.match(html, /<img src="\/docs\/images\/dialog\.png" alt="Dialog" loading="lazy">/);
  assert.deepEqual([...referenced].sort(), ["dialog.png", "submenu.png"]);

  const tmpDir = fs.mkdtempSync(path.join(os.tmpdir(), "flipware-docs-img-"));
  try {
    const copied = copyReferencedImages(referenced, path.join(repoRoot, "documentation"), tmpDir);
    assert.deepEqual(copied.sort(), ["dialog.png", "submenu.png"]);
    assert.ok(fs.existsSync(path.join(tmpDir, "images/submenu.png")));
    assert.ok(fs.existsSync(path.join(tmpDir, "images/dialog.png")));
  } finally {
    fs.rmSync(tmpDir, { recursive: true, force: true });
  }
});

test("generated docs pages, hub, and search-index.json meet all requirements and size budget", () => {
  // Check docs hub
  const hubHtml = fs.readFileSync(path.join(docsDir, "index.html"), "utf8");
  const hubDoc = new JSDOM(hubHtml, { url: "https://flipware-fw.dev/docs/" }).window.document;
  const hubSearchInput = hubDoc.getElementById("docs-search-input");
  assert.ok(hubSearchInput, "/docs/ has search input");
  assert.equal(
    hubSearchInput.getAttribute("placeholder"),
    "Search docs, tools, and guides...",
    "/docs/ placeholder omits redundant (Ctrl+K) suffix",
  );
  assert.doesNotMatch(hubHtml, /Press \//, "/docs/ does not advertise bare / shortcut");
  assert.equal(
    hubDoc.querySelector(".docs-search-kbd")?.textContent.trim(),
    "Ctrl+K",
    "/docs/ kbd badge shows Ctrl+K",
  );
  assert.ok(
    hubDoc.querySelector('[data-docs-category="Contributor"]'),
    "/docs/ has Contributor category filter button",
  );

  const webToolsSection = hubDoc.getElementById("web-tools");
  assert.ok(webToolsSection, "/docs/ has #web-tools section");
  const toolHrefs = [...webToolsSection.querySelectorAll("a")].map((a) => a.getAttribute("href"));
  for (const tool of WEB_TOOLS) {
    assert.ok(toolHrefs.includes(tool.url), `/docs/ #web-tools includes ${tool.url}`);
  }
  const sidebarToolHrefs = [...hubDoc.querySelectorAll("#group-web-tools a")].map((a) =>
    a.getAttribute("href"),
  );
  assert.deepEqual(
    toolHrefs,
    WEB_TOOLS.map((t) => t.url),
    "/docs/ #web-tools matches WEB_TOOLS order",
  );
  assert.deepEqual(
    sidebarToolHrefs,
    WEB_TOOLS.map((t) => t.url),
    "/docs/ #group-web-tools matches WEB_TOOLS order",
  );
  assert.equal(
    toolHrefs.indexOf("/pulse-plotter/"),
    toolHrefs.indexOf("/files/") + 1,
    "Pulse Plotter appears directly after File manager",
  );

  // Reference and Contributor sidebar groups and hub sections
  const refSidebar = hubDoc.getElementById("group-reference");
  assert.ok(refSidebar, "/docs/ has #group-reference");
  assert.equal(
    refSidebar.classList.contains("docs-nav-mono"),
    false,
    "#group-reference omits docs-nav-mono",
  );
  const refSidebarLabels = [...refSidebar.querySelectorAll("a")].map((a) => a.textContent.trim());
  assert.equal(refSidebarLabels.length, 7, "#group-reference lists 7 user-facing Reference docs");
  for (const label of refSidebarLabels) {
    assert.doesNotMatch(
      label,
      /\.md$/i,
      `Reference sidebar label "${label}" does not end with .md`,
    );
  }

  const refHubLinks = [...hubDoc.querySelectorAll("#reference a[href^='/docs/']")].map((a) =>
    a.textContent.trim(),
  );
  assert.equal(refHubLinks.length, 7, "#reference hub section lists 7 user-facing Reference docs");
  for (const label of refHubLinks) {
    assert.doesNotMatch(label, /\.md$/i, `Reference hub label "${label}" does not end with .md`);
  }

  const contributorToggle = hubDoc.querySelector('[data-toggle-group="contributor"]');
  const contributorSidebar = hubDoc.getElementById("group-contributor");
  assert.ok(
    contributorToggle && contributorSidebar,
    "/docs/ has collapsible Contributor sidebar group",
  );
  assert.equal(
    contributorToggle.getAttribute("aria-expanded"),
    "false",
    "Contributor group starts collapsed on /docs/",
  );
  assert.equal(contributorSidebar.hidden, true, "#group-contributor starts hidden on /docs/");
  const contributorSidebarLabels = [...contributorSidebar.querySelectorAll("a")].map((a) =>
    a.textContent.trim(),
  );
  assert.deepEqual(contributorSidebarLabels, [
    "Module slots",
    "Firmware bug triage",
    "Upstream sync",
  ]);

  const contributorHubLabels = [...hubDoc.querySelectorAll("#contributor a")].map((a) =>
    a.textContent.trim(),
  );
  assert.deepEqual(contributorHubLabels, ["Module slots", "Firmware bug triage", "Upstream sync"]);

  // Check all 15 generated doc pages
  for (const doc of DOCS) {
    const filePath = path.join(docsDir, doc.slug, "index.html");
    assert.ok(fs.existsSync(filePath), `generated ${doc.slug}/index.html exists`);
    const html = fs.readFileSync(filePath, "utf8");
    const dom = new JSDOM(html, { url: `https://flipware-fw.dev/docs/${doc.slug}/` }).window
      .document;
    assert.ok(dom.querySelector("aside.docs-sidebar"), `${doc.slug}: has sidebar`);
    assert.ok(dom.querySelector("aside.docs-toc"), `${doc.slug}: has right-rail TOC`);
    const editLink = dom.querySelector("a.docs-edit-link");
    assert.ok(editLink, `${doc.slug}: has Edit on GitHub link`);
    assert.match(
      editLink.getAttribute("href"),
      new RegExp(`documentation/${doc.file.replace(".", "\\.")}$`),
    );
    assert.doesNotMatch(
      dom.querySelector("h1").textContent,
      /\{#/,
      `${doc.slug}: h1 has no raw {#anchor}`,
    );
    assert.equal(
      dom.getElementById("docs-search-input")?.getAttribute("placeholder"),
      "Search docs, tools, and guides...",
      `${doc.slug}: search placeholder omits redundant (Ctrl+K) suffix`,
    );
    assert.doesNotMatch(html, /Press \//, `${doc.slug}: does not advertise bare / shortcut`);
    assert.equal(
      dom.querySelector(".docs-search-kbd")?.textContent.trim(),
      "Ctrl+K",
      `${doc.slug}: kbd badge shows Ctrl+K`,
    );
    const pageContributorToggle = dom.querySelector('[data-toggle-group="contributor"]');
    const pageContributorList = dom.getElementById("group-contributor");
    const expectExpanded = doc.category === "Contributor";
    assert.equal(
      pageContributorToggle?.getAttribute("aria-expanded"),
      String(expectExpanded),
      `${doc.slug}: Contributor group aria-expanded is ${expectExpanded}`,
    );
    assert.equal(
      pageContributorList?.hidden,
      !expectExpanded,
      `${doc.slug}: #group-contributor hidden is ${!expectExpanded}`,
    );
  }

  // Spot check rewritten link inside /docs/passkeys/ -> /docs/passkey-security/
  const passkeysHtml = fs.readFileSync(path.join(docsDir, "passkeys/index.html"), "utf8");
  assert.match(passkeysHtml, /href="\/docs\/passkey-security\/"/);

  // Check search-index.json size and coverage
  const indexPath = path.join(docsDir, "search-index.json");
  const rawIndex = fs.readFileSync(indexPath, "utf8");
  const byteSize = Buffer.byteLength(rawIndex, "utf8");
  assert.ok(byteSize < 150 * 1024, `search-index.json (${byteSize} bytes) must be < 150 KB`);

  const parsed = JSON.parse(rawIndex);
  assert.ok(Array.isArray(parsed.entries), "search-index.json has entries array");
  const urls = new Set(parsed.entries.map((e) => e.url));
  for (const tool of WEB_TOOLS) {
    assert.ok(urls.has(tool.url), `search-index.json includes tool ${tool.url}`);
  }
  for (const doc of DOCS) {
    assert.ok(urls.has(`/docs/${doc.slug}/`), `search-index.json includes doc /docs/${doc.slug}/`);
  }
  assert.ok(
    parsed.entries.some((e) => e.category === "FAQ"),
    "search-index.json includes FAQ entries",
  );
  assert.ok(urls.has("/docs/#rebuild-fap"), "search-index.json includes rebuild .fap guide");
});

test("searchDocs returns fast ranked matches for passkey, DFU, VGM, and rebuild", () => {
  const { entries } = JSON.parse(fs.readFileSync(path.join(docsDir, "search-index.json"), "utf8"));

  for (const [query, expectedUrl] of [
    ["passkey", "/docs/passkeys/"],
    ["DFU", "/docs/key-combo/"],
    ["VGM", "/vgm/"],
    ["rebuild", "/docs/#rebuild-fap"],
  ]) {
    const t0 = performance.now();
    const results = searchDocs(entries, query);
    const elapsed = performance.now() - t0;
    assert.ok(
      elapsed < 100,
      `search for "${query}" completed in ${elapsed.toFixed(2)} ms (< 100 ms)`,
    );
    assert.ok(results.length > 0, `search for "${query}" returned results`);
    assert.ok(
      results.some((r) => r.entry.url === expectedUrl),
      `search for "${query}" includes ${expectedUrl} (got: ${results.map((r) => r.entry.url).join(", ")})`,
    );
  }

  // Category filtering
  const toolOnly = searchDocs(entries, "VGM", { category: "Web tools" });
  assert.ok(toolOnly.length > 0);
  assert.ok(toolOnly.every((r) => r.entry.category === "Web tools"));

  // Pulse Plotter discoverability under Web tools
  for (const q of ["pulse", "sub-ghz"]) {
    const toolHits = searchDocs(entries, q, { category: "Web tools" });
    assert.ok(
      toolHits.some((r) => r.entry.url === "/pulse-plotter/" && r.entry.title === "Pulse Plotter"),
      `search for "${q}" under Web tools returns Pulse Plotter`,
    );
  }

  // Contributor category filter and exact .md filename searchability
  const contributorAll = searchDocs(entries, "", { category: "Contributor" });
  assert.equal(contributorAll.length, 3);
  assert.ok(contributorAll.every((r) => r.entry.category === "Contributor"));
  assert.ok(
    searchDocs(entries, "OTA.md").some((r) => r.entry.url === "/docs/ota/"),
    "searching by raw filename OTA.md still matches /docs/ota/",
  );
  assert.ok(
    searchDocs(entries, "ModuleSlots.md").some((r) => r.entry.url === "/docs/module-slots/"),
    "searching by raw filename ModuleSlots.md still matches /docs/module-slots/",
  );

  // Mobile / coarse-pointer CSS hides .docs-search-kbd and reduces input right padding
  const styleCss = fs.readFileSync(path.join(publicDir, "style.css"), "utf8");
  assert.match(
    styleCss,
    /@media\s*\(max-width:\s*640px\),\s*\(pointer:\s*coarse\)\s*\{[\s\S]*?\.docs-search-kbd\s*\{[\s\S]*?display:\s*none;[\s\S]*?#docs-search-input\s*\{[\s\S]*?padding-right:\s*14px;/,
    "style.css hides .docs-search-kbd and sets #docs-search-input padding-right: 14px on mobile/coarse-pointer",
  );

  // Snippet extraction
  const snippet = buildSnippet(
    "Prefix ".repeat(30) + "passkey enclave vault" + " suffix".repeat(30),
    ["passkey"],
  );
  assert.match(snippet, /passkey/);
  assert.ok(snippet.length <= 185);
});

test("docs-page.js handles Ctrl+K / Cmd+K shortcut, category filters, sidebar collapse, and screen-reader announcements", async () => {
  const html = fs.readFileSync(path.join(docsDir, "passkeys/index.html"), "utf8");
  const { entries } = JSON.parse(fs.readFileSync(path.join(docsDir, "search-index.json"), "utf8"));

  const dom = new JSDOM(html, { url: "https://flipware-fw.dev/docs/passkeys/" });
  const prevDoc = globalThis.document;
  globalThis.document = dom.window.document;

  try {
    const doc = dom.window.document;
    const { runSearch } = initDocsPage(doc, { entries, navigator: { platform: "Linux x86_64" } });
    const input = doc.getElementById("docs-search-input");
    const kbd = doc.querySelector(".docs-search-kbd");
    const resultsEl = doc.getElementById("docs-search-results");

    assert.equal(kbd.textContent, "Ctrl+K", "non-macOS platform keeps Ctrl+K badge");

    // Bare "/" must not steal focus or cancel the event (WCAG 2.1.4)
    const slashEv = new dom.window.KeyboardEvent("keydown", {
      key: "/",
      bubbles: true,
      cancelable: true,
    });
    doc.dispatchEvent(slashEv);
    assert.notEqual(
      doc.activeElement,
      input,
      'Pressing bare "/" does not focus #docs-search-input',
    );
    assert.equal(
      slashEv.defaultPrevented,
      false,
      'Pressing bare "/" does not call preventDefault()',
    );

    // Ctrl+Shift+K and Ctrl+Alt+K must not steal focus
    for (const mods of [
      { ctrlKey: true, shiftKey: true },
      { ctrlKey: true, altKey: true },
    ]) {
      const modEv = new dom.window.KeyboardEvent("keydown", {
        key: "k",
        ...mods,
        bubbles: true,
        cancelable: true,
      });
      doc.dispatchEvent(modEv);
      assert.notEqual(
        doc.activeElement,
        input,
        "Ctrl+K with extra modifiers does not focus #docs-search-input",
      );
      assert.equal(modEv.defaultPrevented, false);
    }

    // Ctrl+K inside an editable element must not steal focus
    const editable = doc.createElement("textarea");
    doc.body.append(editable);
    editable.focus();
    const editableEv = new dom.window.KeyboardEvent("keydown", {
      key: "k",
      ctrlKey: true,
      bubbles: true,
      cancelable: true,
    });
    editable.dispatchEvent(editableEv);
    assert.equal(
      doc.activeElement,
      editable,
      "Ctrl+K inside an editable field does not steal focus",
    );
    assert.equal(editableEv.defaultPrevented, false);
    editable.blur();
    editable.remove();

    // Ctrl+K focuses search input
    const ctrlKEv = new dom.window.KeyboardEvent("keydown", {
      key: "k",
      ctrlKey: true,
      bubbles: true,
      cancelable: true,
    });
    doc.dispatchEvent(ctrlKEv);
    assert.equal(doc.activeElement, input, "Pressing Ctrl+K focuses #docs-search-input");
    assert.equal(ctrlKEv.defaultPrevented, true, "Pressing Ctrl+K calls preventDefault()");

    // Cmd+K (including uppercase K with Caps Lock) focuses search input
    input.blur();
    const cmdKEv = new dom.window.KeyboardEvent("keydown", {
      key: "K",
      metaKey: true,
      bubbles: true,
      cancelable: true,
    });
    doc.dispatchEvent(cmdKEv);
    assert.equal(doc.activeElement, input, "Pressing Cmd+K focuses #docs-search-input");
    assert.equal(cmdKEv.defaultPrevented, true, "Pressing Cmd+K calls preventDefault()");

    // macOS platform updates .docs-search-kbd badge to ⌘K
    const macDom = new JSDOM(html, { url: "https://flipware-fw.dev/docs/passkeys/" });
    initDocsPage(macDom.window.document, { entries, navigator: { platform: "MacIntel" } });
    assert.equal(
      macDom.window.document.querySelector(".docs-search-kbd")?.textContent,
      "⌘K",
      "macOS platform updates .docs-search-kbd to ⌘K",
    );

    // Searching renders highlighted results and announces count
    input.value = "passkey";
    await runSearch();
    assert.equal(resultsEl.hidden, false);
    assert.ok(resultsEl.querySelectorAll(".docs-result-item").length > 0);
    assert.ok(
      resultsEl.querySelector("mark"),
      "Search results highlight matching terms with <mark>",
    );

    await new Promise((r) => setTimeout(r, 150));
    const liveRegion = doc.getElementById("a11y-announce-polite");
    assert.ok(liveRegion, "a11y-announce polite live region mounted");
    assert.match(liveRegion.textContent, /result.*for "passkey"/i);

    // Category filter click updates aria-pressed and filters results
    const faqBtn = doc.querySelector('[data-docs-category="FAQ"]');
    faqBtn.click();
    await new Promise((r) => setTimeout(r, 10));
    assert.equal(faqBtn.getAttribute("aria-pressed"), "true");

    // Collapsible sidebar group toggles aria-expanded and hidden
    const toolsToggle = doc.querySelector('[data-toggle-group="web-tools"]');
    const toolsList = doc.getElementById("group-web-tools");
    assert.equal(toolsToggle.getAttribute("aria-expanded"), "true");
    assert.equal(toolsList.hidden, false);
    toolsToggle.click();
    assert.equal(toolsToggle.getAttribute("aria-expanded"), "false");
    assert.equal(toolsList.hidden, true);
  } finally {
    globalThis.document = prevDoc;
  }
});

test("SECURITY.md, ReadMe.md, and faq/index.html have no stale contradictions", () => {
  const security = fs.readFileSync(path.join(repoRoot, "SECURITY.md"), "utf8");
  assert.doesNotMatch(security, /no Flipware release yet/i);
  assert.match(security, /flpw-002/);
  assert.match(security, /`dev`/);

  const readme = fs.readFileSync(path.join(repoRoot, "ReadMe.md"), "utf8");
  assert.doesNotMatch(readme, /no computer-side viewer/i);
  assert.match(readme, /https:\/\/flipware-fw\.dev\/vgm\//);

  const faq = fs.readFileSync(path.join(publicDir, "faq/index.html"), "utf8");
  assert.doesNotMatch(faq, /Momentum &gt; Interface &gt; Asset Pack/);
  assert.match(faq, /Flipware &gt; Interface &gt; Graphics &gt; Asset Pack/);
});

test("extractPlainTextExcerpt strips fenced code blocks", () => {
  const excerpt = extractPlainTextExcerpt(
    "# Title\n\nIntro paragraph.\n\n```c\nint secret_code_block = 42;\n```\n\nOutro.",
  );
  assert.match(excerpt, /Intro paragraph/);
  assert.match(excerpt, /Outro/);
  assert.doesNotMatch(excerpt, /secret_code_block/);
});

test("parseFaqItems decodes HTML entities in a single pass without double-unescaping", () => {
  const items = parseFaqItems(
    `<details id="entities"><summary>A &amp;lt;b&amp;gt; &amp; &mdash; B</summary><p>&amp;quot;hi&amp;quot; &lt;code&gt;x&lt;/code&gt; &#39;ok&#39;</p></details>`,
  );
  assert.equal(items.length, 1);
  assert.equal(items[0].title, "A &lt;b&gt; & — B");
  assert.equal(items[0].excerpt, "&quot;hi&quot; <code>x</code> 'ok'");
});

test("generated docs pages expose unique landmarks, role=group code/table wrappers, and matching copy labels", () => {
  const docsPages = [
    {
      name: "docs/index.html",
      filePath: path.join(docsDir, "index.html"),
      url: "https://flipware-fw.dev/docs/",
    },
    ...DOCS.map((doc) => ({
      name: `docs/${doc.slug}/index.html`,
      filePath: path.join(docsDir, doc.slug, "index.html"),
      url: `https://flipware-fw.dev/docs/${doc.slug}/`,
    })),
  ];

  const getAccessibleName = (el, doc) => {
    const ariaLabel = (el.getAttribute("aria-label") || "").trim();
    if (ariaLabel) return ariaLabel;
    const labelledBy = (el.getAttribute("aria-labelledby") || "").trim();
    if (!labelledBy) return "";
    return labelledBy
      .split(/\s+/)
      .map((id) => doc.getElementById(id)?.textContent?.trim() || "")
      .filter(Boolean)
      .join(" ");
  };

  for (const page of docsPages) {
    const html = fs.readFileSync(page.filePath, "utf8");
    const doc = new JSDOM(html, { url: page.url }).window.document;

    // 1. No docs tables or code blocks use role="region"; all use role="group" with tabindex="0" and unique aria-labels.
    const regionBlocks = doc.querySelectorAll('.table[role="region"], pre[role="region"]');
    assert.equal(
      regionBlocks.length,
      0,
      `${page.name}: tables and code blocks must not use role="region"`,
    );

    const seenGroupLabels = new Set();
    for (const el of doc.querySelectorAll(".table, pre")) {
      assert.equal(
        el.getAttribute("role"),
        "group",
        `${page.name}: ${el.tagName} uses role="group"`,
      );
      assert.equal(
        el.getAttribute("tabindex"),
        "0",
        `${page.name}: ${el.tagName} keeps tabindex="0"`,
      );
      const label = (el.getAttribute("aria-label") || "").trim();
      assert.ok(label.length > 0, `${page.name}: ${el.tagName} has a non-empty aria-label`);
      const key = label.toLowerCase();
      assert.ok(!seenGroupLabels.has(key), `${page.name}: duplicate group aria-label "${label}"`);
      seenGroupLabels.add(key);
    }

    // 2. Generated doc copy buttons declare unique Copy aria-labels and data-copy-label matching their sibling <pre>'s aria-label.
    const seenCopyButtonLabels = new Set();
    for (const btn of doc.querySelectorAll(".doc-copy-btn")) {
      const copyLabel = (btn.getAttribute("data-copy-label") || "").trim();
      assert.ok(copyLabel.length > 0, `${page.name}: .doc-copy-btn has non-empty data-copy-label`);
      const pre = btn.closest(".doc-code")?.querySelector("pre");
      assert.ok(pre, `${page.name}: .doc-copy-btn has sibling <pre>`);
      assert.equal(
        copyLabel,
        pre.getAttribute("aria-label"),
        `${page.name}: data-copy-label matches sibling <pre> aria-label`,
      );
      const ariaLabel = (btn.getAttribute("aria-label") || "").trim();
      assert.equal(
        ariaLabel,
        `Copy ${copyLabel}`,
        `${page.name}: .doc-copy-btn aria-label starts with "Copy " and matches data-copy-label`,
      );
      const key = ariaLabel.toLowerCase();
      assert.ok(
        !seenCopyButtonLabels.has(key),
        `${page.name}: duplicate .doc-copy-btn aria-label "${ariaLabel}"`,
      );
      seenCopyButtonLabels.add(key);
    }

    if (page.name === "docs/index.html") {
      const rebuildCopyBtn = doc.querySelector('[data-copy="rebuild-fap-cmd"]');
      assert.ok(rebuildCopyBtn, `${page.name}: [data-copy="rebuild-fap-cmd"] exists`);
      assert.equal(
        rebuildCopyBtn.getAttribute("aria-label"),
        "Copy Rebuild .fap commands",
        `${page.name}: [data-copy="rebuild-fap-cmd"] has contextual aria-label`,
      );
    }

    // 3. Landmarks of the same type on a page must have unique accessible names (WCAG 1.3.1 / ARIA11).
    const landmarksByRole = new Map();
    const recordLandmark = (role, el) => {
      if (!landmarksByRole.has(role)) landmarksByRole.set(role, []);
      landmarksByRole.get(role).push(getAccessibleName(el, doc));
    };

    for (const el of doc.querySelectorAll("header, nav, main, aside, footer, [role]")) {
      const explicitRole = (el.getAttribute("role") || "").trim().toLowerCase();
      const tag = el.tagName.toLowerCase();
      if (explicitRole) {
        if (
          [
            "banner",
            "navigation",
            "main",
            "complementary",
            "contentinfo",
            "region",
            "search",
          ].includes(explicitRole)
        ) {
          recordLandmark(explicitRole, el);
        }
        continue;
      }
      if (tag === "header" && !el.closest("article, aside, main, nav, section"))
        recordLandmark("banner", el);
      else if (tag === "footer" && !el.closest("article, aside, main, nav, section"))
        recordLandmark("contentinfo", el);
      else if (tag === "nav") recordLandmark("navigation", el);
      else if (tag === "main") recordLandmark("main", el);
      else if (tag === "aside") recordLandmark("complementary", el);
    }

    for (const [role, names] of landmarksByRole.entries()) {
      if (names.length <= 1) continue;
      const seen = new Set();
      for (const name of names) {
        assert.ok(
          name.length > 0,
          `${page.name}: repeated "${role}" landmark must have an accessible name`,
        );
        const key = name.toLowerCase();
        assert.ok(!seen.has(key), `${page.name}: duplicate "${role}" landmark label "${name}"`);
        seen.add(key);
      }
    }
  }
});

test("docs TOC emits initial aria-current='location' and scroll-spy keeps .active and aria-current in sync", () => {
  // Every generated doc page starts with #overview marked active and aria-current="location".
  for (const doc of DOCS) {
    const html = fs.readFileSync(path.join(docsDir, doc.slug, "index.html"), "utf8");
    const dom = new JSDOM(html, { url: `https://flipware-fw.dev/docs/${doc.slug}/` }).window
      .document;
    const tocLinks = [...dom.querySelectorAll(".docs-toc nav a")];
    assert.ok(tocLinks.length >= 1, `${doc.slug}: has at least one TOC link`);

    const overviewLink = tocLinks[0];
    assert.equal(
      overviewLink.getAttribute("href"),
      "#overview",
      `${doc.slug}: first TOC link targets #overview`,
    );
    assert.ok(
      overviewLink.classList.contains("active"),
      `${doc.slug}: #overview starts with .active`,
    );
    assert.equal(
      overviewLink.getAttribute("aria-current"),
      "location",
      `${doc.slug}: #overview starts with aria-current="location"`,
    );

    for (const link of tocLinks.slice(1)) {
      assert.equal(
        link.classList.contains("active"),
        false,
        `${doc.slug}: non-overview TOC link starts inactive`,
      );
      assert.equal(
        link.getAttribute("aria-current"),
        null,
        `${doc.slug}: non-overview TOC link omits aria-current`,
      );
    }
  }

  // Scroll-spy IntersectionObserver moves .active and aria-current="location" together.
  const html = fs.readFileSync(path.join(docsDir, "app-manifests/index.html"), "utf8");
  const { entries } = JSON.parse(fs.readFileSync(path.join(docsDir, "search-index.json"), "utf8"));
  const dom = new JSDOM(html, { url: "https://flipware-fw.dev/docs/app-manifests/" });
  const observed = [];
  let ioCallback = null;

  dom.window.IntersectionObserver = class MockIntersectionObserver {
    constructor(cb) {
      ioCallback = cb;
    }
    observe(el) {
      observed.push(el);
    }
    disconnect() {}
  };

  initDocsPage(dom.window.document, { entries });
  assert.ok(ioCallback, "initDocsPage registers an IntersectionObserver for multi-item TOC");
  assert.ok(observed.length >= 2, "IntersectionObserver observes multiple TOC heading targets");

  const doc = dom.window.document;
  const tocLinks = [...doc.querySelectorAll(".docs-toc nav a[href^='#']")];
  const overviewLink = tocLinks[0];
  const secondLink = tocLinks[1];
  const secondTarget = doc.getElementById(secondLink.getAttribute("href").slice(1));
  assert.ok(secondTarget, "second TOC link points to an in-page target");

  // Non-intersecting callback leaves initial state intact.
  ioCallback([{ target: secondTarget, isIntersecting: false }]);
  assert.equal(overviewLink.getAttribute("aria-current"), "location");
  assert.equal(secondLink.getAttribute("aria-current"), null);

  // Intersecting second section moves .active and aria-current="location" to secondLink.
  ioCallback([{ target: secondTarget, isIntersecting: true }]);
  for (const link of tocLinks) {
    const expectedActive = link === secondLink;
    assert.equal(link.classList.contains("active"), expectedActive);
    assert.equal(link.getAttribute("aria-current"), expectedActive ? "location" : null);
  }

  // Intersecting a nested .toc-sub section (if present) and then returning to #overview.
  const subLink = tocLinks.find((a) => a.classList.contains("toc-sub"));
  if (subLink) {
    const subTarget = doc.getElementById(subLink.getAttribute("href").slice(1));
    ioCallback([{ target: subTarget, isIntersecting: true }]);
    assert.ok(subLink.classList.contains("active"));
    assert.equal(subLink.getAttribute("aria-current"), "location");
    assert.equal(secondLink.classList.contains("active"), false);
    assert.equal(secondLink.getAttribute("aria-current"), null);
  }

  const overviewTarget = doc.getElementById("overview");
  ioCallback([{ target: overviewTarget, isIntersecting: true }]);
  assert.ok(overviewLink.classList.contains("active"));
  assert.equal(overviewLink.getAttribute("aria-current"), "location");
  assert.equal(secondLink.getAttribute("aria-current"), null);
});

test("extractDocSections splits H2/H3 and intro while skipping fenced code, and allocateSectionBudgets enforces budget", () => {
  const md = [
    "# Guide Title",
    "",
    "Intro prose before headings.",
    "",
    "## First Section",
    "Alpha details here.",
    "```bash",
    "## Not a real heading inside code",
    "secret_code_token",
    "```",
    "### Sub Section {#custom_sub}",
    "Beta details with **bold** and `inline`.",
    "## First Section",
    "Duplicate heading gets -2 suffix.",
  ].join("\n");

  const sections = extractDocSections(md);
  assert.equal(sections.length, 4);
  assert.deepEqual(
    sections.map((s) => ({ id: s.id, text: s.text })),
    [
      { id: "", text: "" },
      { id: "first-section", text: "First Section" },
      { id: "custom_sub", text: "Sub Section" },
      { id: "first-section-2", text: "First Section" },
    ],
  );
  assert.match(sections[0].fullText, /Intro prose/);
  assert.match(sections[1].fullText, /Alpha details/);
  assert.doesNotMatch(sections[1].fullText, /secret_code_token/);
  assert.match(sections[2].fullText, /Beta details with bold and inline/);

  const entries = [
    {
      id: "doc-sample",
      title: "Sample",
      category: "Guides",
      url: "/docs/sample/",
      summary: "Sample",
      headings: [],
      excerpt: "Sample sample.md",
      sections: [
        { id: "a", text: "A", fullText: "short section" },
        { id: "b", text: "B", fullText: "word ".repeat(600).trim() },
      ],
    },
  ];
  const finalBytes = allocateSectionBudgets(entries, 1200);
  assert.ok(finalBytes <= 1200, `allocated bytes (${finalBytes}) <= 1200`);
  assert.equal(entries[0].sections[0].excerpt, "short section");
  assert.ok(entries[0].sections[1].excerpt.endsWith("…"));
  assert.equal("fullText" in entries[0].sections[0], false);
});

test("section-indexed search matches deep guide terms with valid section anchors under 100 ms", () => {
  const raw = fs.readFileSync(path.join(docsDir, "search-index.json"), "utf8");
  const byteSize = Buffer.byteLength(raw, "utf8");
  assert.ok(
    byteSize <= TARGET_INDEX_BYTES,
    `search-index.json (${byteSize} bytes) stays within ${TARGET_INDEX_BYTES} byte safety target`,
  );

  const { entries } = JSON.parse(raw);

  // Every section ID in search-index.json must match an existing heading ID in the rendered HTML
  for (const entry of entries) {
    if (!Array.isArray(entry.sections)) continue;
    const slug = entry.url.replace(/^\/docs\/|\/$/g, "");
    const html = fs.readFileSync(path.join(docsDir, slug, "index.html"), "utf8");
    for (const sec of entry.sections) {
      if (!sec.id) continue;
      assert.ok(
        html.includes(`id="${sec.id}"`),
        `${slug}: section anchor #${sec.id} exists in rendered HTML`,
      );
    }
  }

  for (const [query, expectedUrl] of [
    ["BOOTSEL", "/docs/install/"],
    ["udev", "/docs/host-auth/"],
    ["keychain", "/docs/host-auth/"],
    ["Somfy", "/docs/subghz-supported-systems/"],
    ["Chamberlain", "/docs/subghz-supported-systems/"],
    ["Doorbell", "/docs/subghz-supported-systems/"],
  ]) {
    const t0 = performance.now();
    const results = searchDocs(entries, query);
    const elapsed = performance.now() - t0;
    assert.ok(elapsed < 100, `query "${query}" completed in ${elapsed.toFixed(2)} ms (< 100 ms)`);
    const hit = results.find((r) => r.entry.url === expectedUrl);
    assert.ok(
      hit,
      `query "${query}" matches ${expectedUrl} (got: ${results.map((r) => r.entry.url).join(", ")})`,
    );
    assert.ok(
      hit.matchedHeading?.id && hit.matchedHeading?.text,
      `query "${query}" supplies matchedHeading with id and text`,
    );
    assert.ok(
      hit.snippet.toLowerCase().includes(query.toLowerCase()),
      `query "${query}" snippet contains matching term`,
    );
  }
});

test("docs-page.js renders section deep links, full 15-item FAQ browse, and Show all pagination", async () => {
  const html = fs.readFileSync(path.join(docsDir, "index.html"), "utf8");
  const { entries } = JSON.parse(fs.readFileSync(path.join(docsDir, "search-index.json"), "utf8"));

  // Direct searchDocs check for full FAQ browse
  const faqBrowse = searchDocs(entries, "", { category: "FAQ" });
  assert.equal(faqBrowse.length, 15, "FAQ empty-query browse returns all 15 FAQ entries");
  const faqUrls = new Set(faqBrowse.map((r) => r.entry.url));
  for (const url of ["/faq/#vgm", "/faq/#legal", "/faq/#bug"]) {
    assert.ok(faqUrls.has(url), `FAQ browse includes ${url}`);
  }

  const dom = new JSDOM(html, { url: "https://flipware-fw.dev/docs/" });
  const prevDoc = globalThis.document;
  globalThis.document = dom.window.document;

  try {
    const doc = dom.window.document;
    const { runSearch } = initDocsPage(doc, { entries });
    const input = doc.getElementById("docs-search-input");
    const resultsEl = doc.getElementById("docs-search-results");

    // Deep-term query renders section heading and /docs/<slug>/#<section-id> link
    input.value = "BOOTSEL";
    await runSearch();
    const bootselLink = resultsEl.querySelector("a.docs-result-link");
    assert.ok(bootselLink, "BOOTSEL query renders a result link");
    assert.match(
      bootselLink.getAttribute("href"),
      /^\/docs\/install\/#[a-z0-9_-]+$/,
      "BOOTSEL result deep-links to an install section anchor",
    );
    assert.ok(
      resultsEl.querySelector(".docs-result-heading"),
      "BOOTSEL result renders matched section heading",
    );

    // Clicking FAQ category chip with empty query renders all 15 entries
    input.value = "";
    const faqBtn = doc.querySelector('[data-docs-category="FAQ"]');
    faqBtn.click();
    await new Promise((r) => setTimeout(r, 15));
    const headerText = resultsEl.querySelector(".docs-results-header span")?.textContent;
    assert.equal(headerText, "15 FAQ entries");
    const faqLinks = [...resultsEl.querySelectorAll("a.docs-result-link")].map((a) =>
      a.getAttribute("href"),
    );
    assert.equal(faqLinks.length, 15);
    assert.ok(faqLinks.includes("/faq/#vgm"));
    assert.ok(faqLinks.includes("/faq/#legal"));
    assert.ok(faqLinks.includes("/faq/#bug"));

    // Non-empty query matching > 12 entries shows "Showing 12 of N results" and "Show all" control
    const allBtn = doc.querySelector('[data-docs-category="All"]');
    allBtn.click();
    await new Promise((r) => setTimeout(r, 15));
    input.value = "flipper";
    await runSearch();
    const initialItems = resultsEl.querySelectorAll(".docs-result-item").length;
    assert.equal(initialItems, 12, "non-empty query caps initial results at 12");
    const cappedHeader = resultsEl.querySelector(".docs-results-header span")?.textContent;
    assert.match(cappedHeader, /^Showing 12 of \d+ results for "flipper"$/);
    const moreBtn = resultsEl.querySelector(".docs-results-more");
    assert.ok(moreBtn, "Show all button rendered when matches exceed 12");
    moreBtn.focus();
    assert.equal(doc.activeElement, moreBtn, "Show all button holds focus before activation");
    moreBtn.click();
    const expandedLinks = resultsEl.querySelectorAll("a.docs-result-link");
    assert.ok(expandedLinks.length > 12, "clicking Show all renders all matching results");
    assert.equal(
      resultsEl.querySelector(".docs-results-more"),
      null,
      "Show all button disappears after expanding",
    );
    assert.equal(
      doc.activeElement,
      expandedLinks[12],
      "activating focused Show all moves focus to the 13th result link",
    );

    // Re-trigger capped search and activate Show all while focus is outside the button
    allBtn.click();
    await new Promise((r) => setTimeout(r, 15));
    const moreBtnAgain = resultsEl.querySelector(".docs-results-more");
    assert.ok(moreBtnAgain, "Show all button rendered again after resetting pagination");
    allBtn.focus();
    assert.equal(doc.activeElement, allBtn);
    moreBtnAgain.click();
    assert.equal(
      doc.activeElement,
      allBtn,
      "clicking Show all while focus is elsewhere does not steal focus",
    );
  } finally {
    globalThis.document = prevDoc;
  }
});

test("docs-page.js renders load error with Retry button on index fetch failure and recovers on retry", async () => {
  const html = fs.readFileSync(path.join(docsDir, "index.html"), "utf8");
  const { entries } = JSON.parse(fs.readFileSync(path.join(docsDir, "search-index.json"), "utf8"));

  const dom = new JSDOM(html, { url: "https://flipware-fw.dev/docs/" });
  const prevDoc = globalThis.document;
  globalThis.document = dom.window.document;

  try {
    const doc = dom.window.document;
    let attempts = 0;
    const { runSearch } = initDocsPage(doc, {
      fetchIndex: async () => {
        attempts++;
        if (attempts === 1) {
          throw new Error("Failed to load search index (503)");
        }
        return entries;
      },
    });

    const input = doc.getElementById("docs-search-input");
    const resultsEl = doc.getElementById("docs-search-results");

    input.value = "BOOTSEL";
    await runSearch();

    assert.equal(attempts, 1);
    assert.equal(resultsEl.hidden, false);
    assert.ok(resultsEl.querySelector(".docs-results-error"), "renders distinct error container");
    assert.doesNotMatch(
      resultsEl.textContent,
      /No documentation results for/i,
      "does not show false no-results message on fetch failure",
    );

    const retryBtn = resultsEl.querySelector(".docs-results-retry");
    assert.ok(retryBtn, "renders Retry button");
    assert.equal(retryBtn.textContent, "Retry");

    await new Promise((r) => setTimeout(r, 70));
    const liveRegion = doc.getElementById("a11y-announce-polite");
    assert.ok(liveRegion, "polite live region exists");
    assert.match(liveRegion.textContent, /Could not load search index/i);

    // Clicking focused Retry moves focus to #docs-search-input before disabling, re-fetches, and recovers
    retryBtn.focus();
    assert.equal(doc.activeElement, retryBtn, "Retry button holds focus before activation");
    retryBtn.click();
    assert.equal(retryBtn.disabled, true, "Retry button is disabled during retry");
    assert.equal(
      doc.activeElement,
      input,
      "activating focused Retry transfers focus to #docs-search-input immediately",
    );
    await new Promise((r) => setTimeout(r, 25));

    assert.equal(attempts, 2);
    assert.equal(resultsEl.querySelector(".docs-results-error"), null, "error state cleared");
    assert.equal(
      doc.activeElement,
      input,
      "focus remains on #docs-search-input after Retry recovers",
    );
    const recoveredLinks = [...resultsEl.querySelectorAll("a.docs-result-link")].map((a) =>
      a.getAttribute("href"),
    );
    assert.ok(
      recoveredLinks.some((href) => href.startsWith("/docs/install/#")),
      "Retry recovers and displays matching BOOTSEL section link",
    );
  } finally {
    globalThis.document = prevDoc;
  }
});

test("docs-page.js keeps focus on #docs-search-input on repeated Retry failure and does not steal external focus", async () => {
  const html = fs.readFileSync(path.join(docsDir, "index.html"), "utf8");

  const dom = new JSDOM(html, { url: "https://flipware-fw.dev/docs/" });
  const prevDoc = globalThis.document;
  globalThis.document = dom.window.document;

  try {
    const doc = dom.window.document;
    let attempts = 0;
    const { runSearch } = initDocsPage(doc, {
      fetchIndex: async () => {
        attempts++;
        throw new Error(`Failed to load search index (attempt ${attempts})`);
      },
    });

    const input = doc.getElementById("docs-search-input");
    const resultsEl = doc.getElementById("docs-search-results");
    const allBtn = doc.querySelector('[data-docs-category="All"]');

    input.value = "BOOTSEL";
    await runSearch();
    assert.equal(attempts, 1);

    const firstRetryBtn = resultsEl.querySelector(".docs-results-retry");
    assert.ok(firstRetryBtn, "renders Retry button after first failure");
    firstRetryBtn.focus();
    assert.equal(doc.activeElement, firstRetryBtn);
    firstRetryBtn.click();
    assert.equal(
      doc.activeElement,
      input,
      "focus moves to #docs-search-input before disabling Retry",
    );

    await new Promise((r) => setTimeout(r, 25));
    assert.equal(attempts, 2);
    const secondRetryBtn = resultsEl.querySelector(".docs-results-retry");
    assert.ok(secondRetryBtn, "renders new Retry button after repeated failure");
    assert.notEqual(secondRetryBtn, firstRetryBtn);
    assert.equal(
      doc.activeElement,
      input,
      "focus stays on #docs-search-input after repeated Retry failure",
    );

    // Clicking Retry when focus is outside the button does not steal focus
    allBtn.focus();
    assert.equal(doc.activeElement, allBtn);
    secondRetryBtn.click();
    assert.equal(
      doc.activeElement,
      allBtn,
      "clicking Retry while focus is elsewhere does not steal focus",
    );
    await new Promise((r) => setTimeout(r, 25));
    assert.equal(attempts, 3);
    assert.equal(
      doc.activeElement,
      allBtn,
      "focus remains on external control after Retry finishes",
    );
  } finally {
    globalThis.document = prevDoc;
  }
});

test("prepareSearchEntries preserves exact searchDocs ranking, headings, and snippets without mutating entries", () => {
  const rawEntries = JSON.parse(
    fs.readFileSync(path.join(docsDir, "search-index.json"), "utf8"),
  ).entries;
  const frozenEntries = structuredClone(rawEntries).map((entry) => Object.freeze(entry));
  const preparedEntries = prepareSearchEntries(frozenEntries);
  assert.equal(preparedEntries, frozenEntries, "prepareSearchEntries returns the input array");

  for (const query of ["passkey", "BOOTSEL", "flipper", "OTA.md", "sub-ghz"]) {
    const fromRaw = searchDocs(rawEntries, query);
    const fromPrepared = searchDocs(preparedEntries, query);
    assert.deepEqual(
      fromPrepared.map((r) => ({
        url: r.entry.url,
        score: r.score,
        matchedHeading: r.matchedHeading,
        snippet: r.snippet,
      })),
      fromRaw.map((r) => ({
        url: r.entry.url,
        score: r.score,
        matchedHeading: r.matchedHeading,
        snippet: r.snippet,
      })),
      `pre-normalized search parity holds for "${query}"`,
    );
  }
});

test("searchDocs defers snippet generation for infinite limit and renderResults populates snippets across Show all", async () => {
  const html = fs.readFileSync(path.join(docsDir, "index.html"), "utf8");
  const { entries } = JSON.parse(fs.readFileSync(path.join(docsDir, "search-index.json"), "utf8"));

  const finiteMatches = searchDocs(entries, "flipper", { limit: 5 });
  assert.equal(finiteMatches.length, 5);
  assert.ok(
    finiteMatches.every((m) => typeof m.snippet === "string" && m.snippet.length > 0),
    "finite-limit searchDocs populates snippet on sliced results",
  );

  const infiniteMatches = searchDocs(entries, "flipper", { limit: Number.POSITIVE_INFINITY });
  assert.ok(infiniteMatches.length > 12, "flipper matches more than 12 docs");
  assert.ok(
    infiniteMatches.every((m) => m.snippet === undefined && typeof m.snippetSource === "string"),
    "infinite-limit searchDocs defers snippet generation and attaches snippetSource",
  );

  const dom = new JSDOM(html, { url: "https://flipware-fw.dev/docs/" });
  const prevDoc = globalThis.document;
  globalThis.document = dom.window.document;

  try {
    const doc = dom.window.document;
    const { runSearch } = initDocsPage(doc, { entries });
    const input = doc.getElementById("docs-search-input");
    const resultsEl = doc.getElementById("docs-search-results");

    input.value = "flipper";
    await runSearch();

    const initialSnippets = [...resultsEl.querySelectorAll(".docs-result-snippet")];
    assert.equal(
      initialSnippets.length,
      12,
      "initial render computes snippets for 12 visible items",
    );
    assert.ok(initialSnippets.every((el) => el.textContent.trim().length > 0));

    const moreBtn = resultsEl.querySelector(".docs-results-more");
    assert.ok(moreBtn, "Show all button rendered");
    moreBtn.click();

    const expandedSnippets = [...resultsEl.querySelectorAll(".docs-result-snippet")];
    assert.equal(
      expandedSnippets.length,
      infiniteMatches.length,
      "clicking Show all computes snippets for all expanded items",
    );
    assert.ok(expandedSnippets.slice(12).every((el) => el.textContent.trim().length > 0));
  } finally {
    globalThis.document = prevDoc;
  }
});

test("buildHighlightRegex compiles once, escapes metacharacters, and highlights title, heading, and snippet consistently", async () => {
  assert.equal(buildHighlightRegex([]), null);
  assert.equal(buildHighlightRegex([""]), null);

  const escapedRe = buildHighlightRegex(["ota.md", "c++"]);
  assert.ok(escapedRe instanceof RegExp);
  assert.deepEqual("Check OTA.md and C++ (not OTAXmd)".split(escapedRe), [
    "Check ",
    "OTA.md",
    " and ",
    "C++",
    " (not OTAXmd)",
  ]);
  // Reusing the same RegExp instance must not drift due to lastIndex
  assert.deepEqual("Second OTA.md hit".split(escapedRe), ["Second ", "OTA.md", " hit"]);

  const html = fs.readFileSync(path.join(docsDir, "index.html"), "utf8");
  const { entries } = JSON.parse(fs.readFileSync(path.join(docsDir, "search-index.json"), "utf8"));

  const dom = new JSDOM(html, { url: "https://flipware-fw.dev/docs/" });
  const prevDoc = globalThis.document;
  globalThis.document = dom.window.document;

  try {
    const doc = dom.window.document;
    const { runSearch } = initDocsPage(doc, { entries });
    const input = doc.getElementById("docs-search-input");
    const resultsEl = doc.getElementById("docs-search-results");

    input.value = "passkey";
    await runSearch();
    const items = [...resultsEl.querySelectorAll(".docs-result-item")];
    assert.ok(items.length >= 2, "passkey returns multiple items to exercise reused RegExp");
    assert.ok(
      resultsEl.querySelector(".docs-result-title mark"),
      "highlights matching term in title",
    );
    assert.ok(
      resultsEl.querySelector(".docs-result-heading mark"),
      "highlights matching term in section heading",
    );
    assert.ok(
      resultsEl.querySelector(".docs-result-snippet mark"),
      "highlights matching term in snippet",
    );
  } finally {
    globalThis.document = prevDoc;
  }
});

test("docs-page.js debounces typing by 100 ms and flushes or cancels immediately on empty, Enter, Escape, Clear, and category clicks", async () => {
  const html = fs.readFileSync(path.join(docsDir, "index.html"), "utf8");
  const { entries } = JSON.parse(fs.readFileSync(path.join(docsDir, "search-index.json"), "utf8"));

  const dom = new JSDOM(html, { url: "https://flipware-fw.dev/docs/" });
  const prevDoc = globalThis.document;
  globalThis.document = dom.window.document;

  try {
    const doc = dom.window.document;
    let fetchCalls = 0;
    initDocsPage(doc, {
      fetchIndex: async () => {
        fetchCalls++;
        return entries;
      },
    });
    const input = doc.getElementById("docs-search-input");
    const resultsEl = doc.getElementById("docs-search-results");

    // Rapid typing coalesces via 100 ms debounce
    for (const val of ["p", "pa", "pas", "passkey"]) {
      input.value = val;
      input.dispatchEvent(new dom.window.Event("input", { bubbles: true }));
    }
    assert.equal(fetchCalls, 0, "debounced typing does not run search synchronously");
    assert.equal(resultsEl.hidden, true, "results remain hidden before debounce elapses");

    await new Promise((r) => setTimeout(r, 140));
    assert.equal(fetchCalls, 1, "coalesced typing fetches index once after 100 ms");
    assert.equal(resultsEl.hidden, false);
    assert.match(resultsEl.querySelector(".docs-results-header span").textContent, /for "passkey"/);

    // Emptying input while activeCategory is "All" clears immediately without waiting 100 ms
    input.value = "";
    input.dispatchEvent(new dom.window.Event("input", { bubbles: true }));
    assert.equal(resultsEl.hidden, true, "emptying input under All clears results immediately");

    // Pressing Enter flushes a pending debounced search immediately
    input.value = "BOOTSEL";
    input.dispatchEvent(new dom.window.Event("input", { bubbles: true }));
    assert.equal(resultsEl.hidden, true, "pending input search has not fired yet");
    input.dispatchEvent(
      new dom.window.KeyboardEvent("keydown", { key: "Enter", bubbles: true, cancelable: true }),
    );
    await new Promise((r) => setTimeout(r, 15));
    assert.equal(resultsEl.hidden, false, "Enter flushes pending search immediately");
    assert.match(resultsEl.querySelector(".docs-results-header span").textContent, /for "BOOTSEL"/);

    // Pressing Escape cancels a pending debounce timer so stale results do not reappear
    input.value = "passkey";
    input.dispatchEvent(new dom.window.Event("input", { bubbles: true }));
    input.dispatchEvent(
      new dom.window.KeyboardEvent("keydown", { key: "Escape", bubbles: true, cancelable: true }),
    );
    assert.equal(resultsEl.hidden, true, "Escape clears results immediately");
    await new Promise((r) => setTimeout(r, 140));
    assert.equal(
      resultsEl.hidden,
      true,
      "cancelled timer does not repopulate results after Escape",
    );

    // Clicking Clear cancels a pending debounce timer so stale results do not reappear
    input.value = "BOOTSEL";
    input.dispatchEvent(
      new dom.window.KeyboardEvent("keydown", { key: "Enter", bubbles: true, cancelable: true }),
    );
    await new Promise((r) => setTimeout(r, 15));
    const clearBtn = resultsEl.querySelector(".docs-results-clear");
    assert.ok(clearBtn);
    input.value = "passkey";
    input.dispatchEvent(new dom.window.Event("input", { bubbles: true }));
    clearBtn.click();
    assert.equal(resultsEl.hidden, true, "Clear button clears results immediately");
    await new Promise((r) => setTimeout(r, 140));
    assert.equal(resultsEl.hidden, true, "cancelled timer does not repopulate results after Clear");

    // Clicking a category filter cancels a pending debounce timer and filters immediately
    input.value = "";
    input.dispatchEvent(new dom.window.Event("input", { bubbles: true }));
    input.value = "passkey";
    input.dispatchEvent(new dom.window.Event("input", { bubbles: true }));
    const faqBtn = doc.querySelector('[data-docs-category="FAQ"]');
    faqBtn.click();
    await new Promise((r) => setTimeout(r, 15));
    assert.equal(faqBtn.getAttribute("aria-pressed"), "true");
    assert.equal(resultsEl.hidden, false, "category click renders immediately");
    const afterClickHeader = resultsEl.querySelector(".docs-results-header span").textContent;
    await new Promise((r) => setTimeout(r, 140));
    assert.equal(
      resultsEl.querySelector(".docs-results-header span").textContent,
      afterClickHeader,
      "no stale timer overwrites category click results",
    );
  } finally {
    globalThis.document = prevDoc;
  }
});
