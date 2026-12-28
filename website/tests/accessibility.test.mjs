// Static accessibility checks across all website HTML pages:
// skip links, named primary navigation landmark, cross-page nav parity,
// main focus target, single h1 heading hierarchy, and shared shell on 404.html.
import { test } from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { JSDOM } from "jsdom";

const here = path.dirname(fileURLToPath(import.meta.url));
const publicDir = path.join(here, "../public");

function discoverPages(dir, relDir = "") {
  const discovered = [];
  for (const entry of fs.readdirSync(dir, { withFileTypes: true })) {
    const fullPath = path.join(dir, entry.name);
    const relPath = relDir ? `${relDir}/${entry.name}` : entry.name;
    if (entry.isDirectory()) {
      discovered.push(...discoverPages(fullPath, relPath));
    } else if (entry.isFile() && entry.name.endsWith(".html")) {
      const route =
        relPath === "index.html"
          ? "/"
          : relPath.endsWith("/index.html")
            ? `/${relPath.slice(0, -"index.html".length)}`
            : `/${relPath}`;
      discovered.push({
        file: relPath,
        route,
        url: `https://flipware-fw.dev${route}`,
      });
    }
  }
  return discovered.sort((a, b) => a.file.localeCompare(b.file));
}

const pages = discoverPages(publicDir);

function loadPage(page) {
  const html = fs.readFileSync(path.join(publicDir, page.file), "utf8");
  return new JSDOM(html, { url: page.url }).window.document;
}

function getPrimaryNavLinks(doc) {
  return Array.from(doc.querySelectorAll('header.top nav[aria-label="Primary"] a')).map((a) => {
    const nameEl = a.querySelector(".nav-tool-name");
    return {
      label: (nameEl ? nameEl.textContent : a.textContent).trim(),
      href: a.getAttribute("href"),
      ariaCurrent: a.getAttribute("aria-current"),
    };
  });
}

test("all pages have a skip link before header.top, named primary nav, consistent nav links, and focusable main", () => {
  assert.ok(
    pages.length >= 11,
    `expected at least 11 discovered HTML pages, found ${pages.length}`,
  );

  const homePage = pages.find((p) => p.file === "index.html");
  assert.ok(homePage, "discovered website/public/index.html");
  const homeDoc = loadPage(homePage);
  const canonicalNav = getPrimaryNavLinks(homeDoc);
  assert.ok(canonicalNav.length > 0, "index.html: primary nav has links");
  assert.equal(
    canonicalNav.find((link) => link.label === "Features"),
    undefined,
    "index.html: redundant Features anchor is omitted from primary nav",
  );

  for (const page of pages) {
    const doc = loadPage(page);
    const firstEl = doc.body.firstElementChild;
    assert.ok(firstEl, `${page.file}: body has a first element`);
    assert.equal(firstEl.tagName, "A", `${page.file}: first element in body is <a>`);
    assert.equal(firstEl.className, "skip-link", `${page.file}: skip link has class="skip-link"`);
    assert.equal(firstEl.getAttribute("href"), "#main", `${page.file}: skip link targets #main`);
    assert.equal(
      firstEl.textContent.trim(),
      "Skip to main content",
      `${page.file}: skip link text`,
    );

    const header = doc.querySelector("header.top");
    assert.ok(header, `${page.file}: has <header class="top">`);
    assert.equal(
      firstEl.nextElementSibling,
      header,
      `${page.file}: skip link precedes <header class="top">`,
    );

    const nav = header.querySelector("nav");
    assert.ok(nav, `${page.file}: header.top contains <nav>`);
    assert.equal(
      nav.getAttribute("aria-label"),
      "Primary",
      `${page.file}: nav has aria-label="Primary"`,
    );

    const navToggle = header.querySelector("#nav-toggle");
    assert.ok(navToggle, `${page.file}: header.top contains mobile menu toggle #nav-toggle`);
    assert.equal(
      navToggle.getAttribute("aria-expanded"),
      "false",
      `${page.file}: #nav-toggle starts collapsed`,
    );
    assert.equal(
      navToggle.getAttribute("aria-controls"),
      "primary-nav",
      `${page.file}: #nav-toggle controls #primary-nav`,
    );

    const toolsBtn = nav.querySelector("#nav-tools-btn");
    const toolsMenu = nav.querySelector("#nav-tools-menu");
    assert.ok(toolsBtn, `${page.file}: primary nav contains #nav-tools-btn`);
    assert.ok(toolsMenu, `${page.file}: primary nav contains #nav-tools-menu`);
    assert.equal(
      toolsBtn.getAttribute("aria-expanded"),
      "false",
      `${page.file}: #nav-tools-btn starts collapsed`,
    );
    assert.equal(
      toolsBtn.getAttribute("aria-controls"),
      "nav-tools-menu",
      `${page.file}: #nav-tools-btn controls #nav-tools-menu`,
    );
    assert.equal(toolsMenu.hidden, true, `${page.file}: #nav-tools-menu starts hidden`);
    assert.ok(
      toolsMenu.classList.contains("nav-tools-panel"),
      `${page.file}: #nav-tools-menu keeps .nav-tools-panel class`,
    );
    const toolsMenuRole = (toolsMenu.getAttribute("role") || "").trim().toLowerCase();
    if (!toolsMenuRole || toolsMenuRole === "generic") {
      assert.equal(
        toolsMenu.hasAttribute("aria-labelledby"),
        false,
        `${page.file}: #nav-tools-menu omits prohibited aria-labelledby when lacking an explicit role`,
      );
      assert.equal(
        toolsMenu.hasAttribute("aria-label"),
        false,
        `${page.file}: #nav-tools-menu omits prohibited aria-label when lacking an explicit role`,
      );
    }

    const navLinks = getPrimaryNavLinks(doc);
    const expectedNav = canonicalNav.map(({ label, href }) => ({ label, href }));
    assert.deepEqual(
      navLinks.map(({ label, href }) => ({ label, href })),
      expectedNav,
      `${page.file}: primary nav links, labels, hrefs, and order match index.html`,
    );

    const currentLinks = navLinks.filter((link) => link.ariaCurrent !== null);
    if (page.file === "index.html" || page.file === "404.html") {
      assert.equal(currentLinks.length, 0, `${page.file}: omits aria-current on primary nav links`);
    } else {
      assert.equal(
        currentLinks.length,
        1,
        `${page.file}: marks exactly one active primary nav link`,
      );
      assert.equal(
        currentLinks[0].ariaCurrent,
        "page",
        `${page.file}: active primary nav link uses aria-current="page"`,
      );
      const expectedNavHref = page.route.startsWith("/docs/") ? "/docs/" : page.route;
      assert.equal(
        currentLinks[0].href,
        expectedNavHref,
        `${page.file}: active primary nav link href matches route ${expectedNavHref}`,
      );
    }

    const main = doc.querySelector("main");
    assert.ok(main, `${page.file}: has <main>`);
    assert.equal(main.getAttribute("id"), "main", `${page.file}: main has id="main"`);
    assert.equal(main.getAttribute("tabindex"), "-1", `${page.file}: main has tabindex="-1"`);
  }
});

test("all pages have exactly one h1 heading with expected accessible name", () => {
  for (const page of pages) {
    const doc = loadPage(page);
    const h1s = doc.querySelectorAll("h1");
    assert.equal(h1s.length, 1, `${page.file}: has exactly one <h1>`);
  }

  const homeDoc = loadPage(pages.find((p) => p.file === "index.html"));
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

test("style.css enforces 24px minimum target height on docs TOC links", () => {
  const css = fs.readFileSync(path.join(publicDir, "style.css"), "utf8");

  const tocNavMatch = css.match(/\.docs-toc\s+nav\s*\{([^}]*)\}/);
  assert.ok(tocNavMatch, "style.css defines .docs-toc nav");
  assert.match(tocNavMatch[1], /\bgap\s*:\s*2px\b/);

  const tocLinkMatch = css.match(/\.docs-toc\s+nav\s+a\s*\{([^}]*)\}/);
  assert.ok(tocLinkMatch, "style.css defines .docs-toc nav a");
  assert.match(tocLinkMatch[1], /\bdisplay\s*:\s*flex\b/);
  assert.match(tocLinkMatch[1], /\balign-items\s*:\s*center\b/);
  assert.match(tocLinkMatch[1], /\bmin-height\s*:\s*24px\b/);
  assert.match(tocLinkMatch[1], /\bpadding\s*:\s*3px\s+0\b/);

  const tocSubMatch = css.match(/\.docs-toc\s+nav\s+a\.toc-sub\s*\{([^}]*)\}/);
  assert.ok(tocSubMatch, "style.css defines .docs-toc nav a.toc-sub");
  assert.match(tocSubMatch[1], /\bpadding-left\s*:\s*10px\b/);
  assert.doesNotMatch(
    tocSubMatch[1],
    /\bpadding(?:-top|-bottom)?\s*:/,
    ".docs-toc nav a.toc-sub must not override vertical padding inherited from .docs-toc nav a",
  );
});

test("update, files, and asset-packs pages share consistent primary navigation links", () => {
  const expectedLinks = [
    ["Install", "/update/"],
    ["Apps", "/apps/"],
    ["Files", "/files/"],
    ["CLI", "/cli/"],
    ["Asset Packs", "/asset-packs/"],
    ["Pulse Plotter", "/pulse-plotter/"],
    ["NFC", "/nfc/"],
    ["VGM Viewer", "/vgm/"],
    ["Paint", "/paint/"],
    ["Demo", "/demo/"],
    ["Releases", "/releases/"],
    ["Docs", "/docs/"],
    ["FAQ", "/faq/"],
    ["GitHub", "https://github.com/calvingunther66/flipware"],
  ];

  for (const file of ["update/index.html", "files/index.html", "asset-packs/index.html"]) {
    const doc = loadPage({ file, url: `https://flipware-fw.dev/${file}` });
    const links = getPrimaryNavLinks(doc).map(({ label, href }) => [label, href]);
    assert.deepEqual(links, expectedLinks, `${file}: primary nav links should match`);
  }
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
    hrefs.some((h) => h === "/docs/key-combo/"),
    "#stuck links to /docs/key-combo/",
  );
  assert.ok(
    hrefs.some((h) => h === "/docs/install/#if-it-goes-wrong"),
    "#stuck links to /docs/install/#if-it-goes-wrong",
  );
});

test("faq #bug and /docs/ link to the issue chooser and never to the disabled GitHub Discussions", () => {
  const issuesRe = /^https:\/\/github\.com\/calvingunther66\/flipware\/issues(\/new\/choose)?$/i;
  const isDiscussions = (a) => /\/discussions\b/.test(a.getAttribute("href") || "");

  const faqDoc = loadPage(pages.find((p) => p.file === "faq/index.html"));
  const bug = faqDoc.getElementById("bug");
  assert.ok(bug, "faq/index.html has #bug entry");
  const bugLinks = [...bug.querySelectorAll("a")];
  assert.ok(
    bugLinks.some((a) => issuesRe.test(a.getAttribute("href") || "")),
    "#bug links to the issue chooser",
  );
  assert.ok(!bugLinks.some(isDiscussions), "#bug does not link to GitHub Discussions (disabled)");

  const docsDoc = loadPage(pages.find((p) => p.file === "docs/index.html"));
  const project = docsDoc.getElementById("project");
  assert.ok(project, "docs/index.html has #project section");
  const projectLinks = [...project.querySelectorAll("a")];
  assert.ok(
    projectLinks.some((a) => issuesRe.test(a.getAttribute("href") || "")),
    "/docs/ #project links to Issues",
  );
  assert.ok(
    !projectLinks.some(isDiscussions),
    "/docs/ #project does not link to GitHub Discussions (disabled)",
  );
});

test("scrollable tool regions are keyboard-focusable with named region landmarks and focus-visible styles", () => {
  const scrollableRegions = [
    { file: "apps/index.html", url: "https://flipware-fw.dev/apps/", selector: "#sdk-command" },
    { file: "apps/index.html", url: "https://flipware-fw.dev/apps/", selector: "#app-detail-desc" },
    {
      file: "cli/index.html",
      url: "https://flipware-fw.dev/cli/",
      selector: "#history-list",
    },
    {
      file: "files/index.html",
      url: "https://flipware-fw.dev/files/",
      selector: ".file-table-wrap",
    },
    {
      file: "paint/index.html",
      url: "https://flipware-fw.dev/paint/",
      selector: ".paint-stage",
    },
    {
      file: "update/index.html",
      url: "https://flipware-fw.dev/update/",
      selector: "#device-info-body",
    },
  ];

  const logPages = [];
  for (const page of pages) {
    const doc = loadPage(page);
    const logEl = doc.querySelector("#log");
    if (!logEl) continue;
    logPages.push(page.file);
    assert.equal(logEl.getAttribute("tabindex"), "0", `${page.file}: #log has tabindex="0"`);
    assert.equal(logEl.getAttribute("role"), "region", `${page.file}: #log has role="region"`);
    const label = (logEl.getAttribute("aria-label") || "").trim();
    assert.ok(label.length > 0, `${page.file}: #log has a non-empty aria-label`);
  }

  assert.ok(
    logPages.includes("cli/index.html"),
    `expected discovered #log pages to include cli/index.html (found: ${logPages.join(", ")})`,
  );
  assert.ok(logPages.length >= 5, `expected at least 5 pages with #log, found ${logPages.length}`);

  for (const entry of scrollableRegions) {
    const doc = loadPage(entry);
    const el = doc.querySelector(entry.selector);
    assert.ok(el, `${entry.file}: has ${entry.selector}`);
    assert.equal(
      el.getAttribute("tabindex"),
      "0",
      `${entry.file}: ${entry.selector} has tabindex="0"`,
    );
    assert.equal(
      el.getAttribute("role"),
      "region",
      `${entry.file}: ${entry.selector} has role="region"`,
    );
    const label = (el.getAttribute("aria-label") || "").trim();
    assert.ok(label.length > 0, `${entry.file}: ${entry.selector} has a non-empty aria-label`);
  }

  const css = fs.readFileSync(path.join(publicDir, "style.css"), "utf8");
  assert.match(
    css,
    /\.hostauth-cmd code:focus-visible,\s*\.file-table-wrap:focus-visible,\s*\.table:focus-visible,\s*pre:focus-visible\s*\{[^}]*outline:\s*2px solid var\(--accent\);[^}]*outline-offset:\s*2px;/,
    "style.css applies shared accent focus-visible outline to pre, .hostauth-cmd code, .file-table-wrap, and .table",
  );
  assert.match(
    css,
    /\.app-detail-desc:focus-visible\b[^{]*\{[^}]*outline:\s*2px solid var\(--accent\);[^}]*outline-offset:\s*2px;/,
    "style.css applies accent focus-visible outline to .app-detail-desc",
  );
  assert.match(
    css,
    /\.device-info-body:focus-visible\b[^{]*\{[^}]*outline:\s*2px solid var\(--accent\);[^}]*outline-offset:\s*-2px;/,
    "style.css applies inset accent focus-visible outline to .device-info-body",
  );
  assert.match(
    css,
    /\.paint-stage:focus-visible\b[^{]*\{[^}]*outline:\s*2px solid var\(--accent\);[^}]*outline-offset:\s*2px;/,
    "style.css applies accent focus-visible outline to .paint-stage",
    /\.cli-history-list:focus-visible\b[^{]*\{[^}]*outline:\s*2px solid var\(--accent\);[^}]*outline-offset:\s*-2px;/,
    "style.css applies inset accent focus-visible outline to .cli-history-list",
  );
});

test("modal file editor uses a viewport-bounded flex column so short viewports do not clip controls", () => {
  const css = fs.readFileSync(path.join(publicDir, "style.css"), "utf8");

  const modalWideMatch = css.match(/dialog\.modal\.modal-wide\s*\{([^}]*)\}/);
  assert.ok(modalWideMatch, "style.css defines dialog.modal.modal-wide");
  assert.doesNotMatch(
    modalWideMatch[1],
    /\boverflow\s*:\s*hidden\b/,
    "dialog.modal.modal-wide must not clip overflow with overflow: hidden",
  );
  assert.match(
    modalWideMatch[1],
    /\boverflow-y\s*:\s*auto\b/,
    "dialog.modal.modal-wide allows vertical scrolling as a fallback",
  );

  const modalWideOpenMatch = css.match(/dialog\.modal\.modal-wide\[open\]\s*\{([^}]*)\}/);
  assert.ok(modalWideOpenMatch, "style.css defines dialog.modal.modal-wide[open]");
  assert.match(modalWideOpenMatch[1], /\bdisplay\s*:\s*flex\b/);
  assert.match(modalWideOpenMatch[1], /\bflex-direction\s*:\s*column\b/);
  assert.match(modalWideOpenMatch[1], /\bmax-height\s*:\s*calc\(100vh\s*-\s*32px\)/);
  assert.match(modalWideOpenMatch[1], /\bmax-height\s*:\s*calc\(100dvh\s*-\s*32px\)/);

  assert.match(
    css,
    /dialog\.modal:not\(\[open\]\)\s*\{\s*display:\s*none;\s*\}/,
    "closed modal dialogs remain hidden",
  );

  const editorHeaderMatch = css.match(/\.editor-header\s*\{([^}]*)\}/);
  assert.ok(editorHeaderMatch, "style.css defines .editor-header");
  assert.match(editorHeaderMatch[1], /\bflex-shrink\s*:\s*0\b/);

  const editorBodyMatch = css.match(/\.editor-body\s*\{([^}]*)\}/);
  assert.ok(editorBodyMatch, "style.css defines .editor-body");
  assert.match(editorBodyMatch[1], /\bflex\s*:\s*1\s+1\s+auto\b/);
  assert.match(editorBodyMatch[1], /\bmin-height\s*:\s*0\b/);
  assert.match(editorBodyMatch[1], /\boverflow-y\s*:\s*auto\b/);

  const editorFooterMatch = css.match(/\.editor-footer\s*\{([^}]*)\}/);
  assert.ok(editorFooterMatch, "style.css defines .editor-footer");
  assert.match(editorFooterMatch[1], /\bflex-shrink\s*:\s*0\b/);

  const editorTextareaMatch = css.match(/\.editor-textarea\s*\{([^}]*)\}/);
  assert.ok(editorTextareaMatch, "style.css defines .editor-textarea");
  assert.match(editorTextareaMatch[1], /\bmin-height\s*:\s*min\(240px,\s*32vh\)/);

  const shortViewportMatch = css.match(/@media\s*\(max-height:\s*500px\)\s*\{([\s\S]*?)\n\}/);
  assert.ok(
    shortViewportMatch,
    "style.css defines @media (max-height: 500px) rules for short viewports",
  );
  assert.match(shortViewportMatch[1], /\.editor-header\s*\{[^}]*padding:/);
  assert.match(shortViewportMatch[1], /\.editor-body\s*\{[^}]*padding:/);
  assert.match(shortViewportMatch[1], /\.editor-textarea\s*\{[^}]*min-height:\s*72px;/);
  assert.match(shortViewportMatch[1], /\.editor-footer\s*\{[^}]*padding:/);
});

test("docs heading anchors omit aria-hidden on links and expose non-empty aria-label names", () => {
  const docsArticlePages = pages.filter(
    (p) => p.file.startsWith("docs/") && p.file !== "docs/index.html",
  );
  assert.equal(docsArticlePages.length, 15, "expected 15 generated docs article pages");

  let totalAnchors = 0;

  for (const page of pages) {
    const doc = loadPage(page);
    const hiddenAnchors = doc.querySelectorAll('a.heading-anchor[aria-hidden="true"]');
    assert.equal(
      hiddenAnchors.length,
      0,
      `${page.file}: must not emit focusable a.heading-anchor[aria-hidden="true"] links`,
    );

    const anchors = [...doc.querySelectorAll("a.heading-anchor")];
    totalAnchors += anchors.length;
    for (const anchor of anchors) {
      const label = (anchor.getAttribute("aria-label") || "").trim();
      assert.ok(
        label.length > 0,
        `${page.file}: heading anchor ${anchor.getAttribute("href")} has non-empty aria-label`,
      );
      assert.match(
        label,
        /^Link to section\b/,
        `${page.file}: heading anchor aria-label describes section permalink`,
      );
      assert.equal(
        anchor.getAttribute("aria-hidden"),
        null,
        `${page.file}: heading anchor does not set aria-hidden`,
      );
      const glyph = anchor.querySelector('span[aria-hidden="true"]');
      assert.ok(
        glyph,
        `${page.file}: heading anchor wraps decorative # in <span aria-hidden="true">`,
      );
      assert.equal(glyph.textContent, "#");
    }
  }

  assert.ok(totalAnchors > 0, "generated docs pages contain heading anchors");

  const css = fs.readFileSync(path.join(publicDir, "style.css"), "utf8");
  assert.match(css, /\.heading-anchor:focus-visible\s*\{[^}]*opacity:\s*1;/);
});

test("apps actions and docs prose enforce 320px reflow containment while preserving pre code and table scrolling", () => {
  const css = fs.readFileSync(path.join(publicDir, "style.css"), "utf8");

  const appActionsMatch = css.match(/\.app-actions\s*\{([^}]*)\}/);
  assert.ok(appActionsMatch, "style.css defines .app-actions");
  assert.match(
    appActionsMatch[1],
    /\bflex-wrap\s*:\s*wrap\b/,
    ".app-actions wraps controls onto multiple lines",
  );
  assert.match(
    appActionsMatch[1],
    /\bmin-width\s*:\s*0\b/,
    ".app-actions allows shrinking below min-content width",
  );
  assert.match(
    appActionsMatch[1],
    /\bmax-width\s*:\s*100%(?:\s|;|$)/,
    ".app-actions bounds width to its container",
  );
  assert.match(
    appActionsMatch[1],
    /\bflex-shrink\s*:\s*1\b/,
    ".app-actions permits flex shrinking",
  );

  const narrowAppsMatch = css.match(/@media\s*\(max-width:\s*640px\)\s*\{([\s\S]*?)\n\}/);
  assert.ok(narrowAppsMatch, "style.css defines @media (max-width: 640px) narrow-viewport rules");
  assert.match(narrowAppsMatch[1], /\.app-actions\s*\{[^}]*width:\s*100%;/);

  assert.match(
    css,
    /@media\s*\(max-width:\s*720px\)\s*\{[\s\S]*?\.app-list\s*\{[^}]*grid-template-columns:\s*minmax\(0,\s*1fr\);/,
    "single-column .app-list uses minmax(0, 1fr) so cards cannot expand past 320px",
  );

  const docsWrapMatch = css.match(
    /\.docs-content\s+p,\s*\.docs-content\s+li,\s*\.docs-content\s+a\s*\{([^}]*)\}/,
  );
  assert.ok(docsWrapMatch, "style.css defines wrapping rule for .docs-content p, li, and a");
  assert.match(
    docsWrapMatch[1],
    /\boverflow-wrap\s*:\s*anywhere\b/,
    ".docs-content prose and links wrap long unbroken tokens",
  );

  assert.match(
    css,
    /pre\s+code\s*\{[^}]*overflow-wrap\s*:\s*normal\b/,
    "pre code preserves overflow-wrap: normal for code blocks",
  );
  assert.match(
    css,
    /\.table\s*\{[^}]*overflow-x\s*:\s*auto\b/,
    ".table preserves horizontal scrolling for wide tables",
  );
  assert.match(
    css,
    /\.docs-content\s+\.table\s*\{/,
    ".docs-content .table container rule remains present",
  );

  const upstreamSyncDoc = loadPage(pages.find((p) => p.file === "docs/upstream-sync/index.html"));
  const changelogLink = [...upstreamSyncDoc.querySelectorAll(".docs-content a")].find((a) =>
    a.textContent.includes("upstream/MomentumChangelog.md"),
  );
  assert.ok(
    changelogLink,
    "/docs/upstream-sync/ contains upstream/MomentumChangelog.md inside .docs-content",
  );

  const linksMatch = css.match(/\.links\s*\{([^}]*)\}/);
  assert.ok(linksMatch, "style.css defines .links");
  assert.match(
    linksMatch[1],
    /\bgrid-template-columns\s*:\s*minmax\(\s*0\s*,\s*1fr\s*\)/,
    ".links constrains grid track minimum to 0 so unbroken tokens cannot widen past 320px",
  );

  const linksItemMatch = css.match(/\.links\s+li\s*\{([^}]*)\}/);
  assert.ok(linksItemMatch, "style.css defines .links li");
  assert.match(
    linksItemMatch[1],
    /\bmin-width\s*:\s*0(?:\s|;|$)/,
    ".links li allows grid items to shrink below min-content width",
  );

  const linksAnchorMatch = css.match(/\.links(?:\s+li)?\s+a\s*\{([^}]*)\}/);
  assert.ok(linksAnchorMatch, "style.css defines .links a or .links li a");
  assert.match(
    linksAnchorMatch[1],
    /\boverflow-wrap\s*:\s*anywhere\b/,
    ".links anchors wrap long unbroken filenames inside narrow viewports",
  );

  const docsIndex = loadPage(pages.find((p) => p.file === "docs/index.html"));
  const referenceHrefs = [...docsIndex.querySelectorAll("#reference .links a")].map((a) =>
    a.getAttribute("href"),
  );
  assert.ok(
    referenceHrefs.includes("/docs/subghz-supported-systems/"),
    "/docs/ links to /docs/subghz-supported-systems/ inside #reference .links",
  );
  assert.ok(
    referenceHrefs.includes("/docs/passkey-security/"),
    "/docs/ links to /docs/passkey-security/ inside #reference .links",
  );
});

test("docs search result marks meet WCAG 4.5:1 contrast in both themes and focus outline is inset", () => {
  const css = fs.readFileSync(path.join(publicDir, "style.css"), "utf8");

  function parseCustomProperties(block) {
    const props = new Map();
    for (const match of block.matchAll(/(--[a-z0-9-]+)\s*:\s*([^;]+);/gi)) {
      props.set(match[1], match[2].trim());
    }
    return props;
  }

  function resolveToken(name, tokens, seen = new Set()) {
    assert.ok(!seen.has(name), `circular CSS custom property reference: ${name}`);
    seen.add(name);
    const raw = tokens.get(name);
    assert.ok(raw, `expected CSS custom property ${name} to be defined`);
    const varMatch = raw.match(/^var\(\s*(--[a-z0-9-]+)\s*\)$/i);
    return varMatch ? resolveToken(varMatch[1], tokens, seen) : raw;
  }

  function parseColor(str) {
    const hexMatch = str.match(/^#([0-9a-f]{3}|[0-9a-f]{6})$/i);
    if (hexMatch) {
      const hex =
        hexMatch[1].length === 3
          ? hexMatch[1]
              .split("")
              .map((c) => c + c)
              .join("")
          : hexMatch[1];
      return {
        r: parseInt(hex.slice(0, 2), 16),
        g: parseInt(hex.slice(2, 4), 16),
        b: parseInt(hex.slice(4, 6), 16),
        a: 1,
      };
    }
    const rgbaMatch = str.match(
      /^rgba?\(\s*([0-9.]+)\s*,\s*([0-9.]+)\s*,\s*([0-9.]+)(?:\s*,\s*([0-9.]+))?\s*\)$/i,
    );
    assert.ok(rgbaMatch, `unsupported color format: ${str}`);
    return {
      r: Number(rgbaMatch[1]),
      g: Number(rgbaMatch[2]),
      b: Number(rgbaMatch[3]),
      a: rgbaMatch[4] === undefined ? 1 : Number(rgbaMatch[4]),
    };
  }

  function compositeOver(fg, bg) {
    return {
      r: fg.r * fg.a + bg.r * (1 - fg.a),
      g: fg.g * fg.a + bg.g * (1 - fg.a),
      b: fg.b * fg.a + bg.b * (1 - fg.a),
      a: 1,
    };
  }

  function relativeLuminance({ r, g, b }) {
    const toLinear = (v) => {
      const s = v / 255;
      return s <= 0.04045 ? s / 12.92 : ((s + 0.055) / 1.055) ** 2.4;
    };
    return 0.2126 * toLinear(r) + 0.7152 * toLinear(g) + 0.0722 * toLinear(b);
  }

  function contrastRatio(c1, c2) {
    const l1 = relativeLuminance(c1);
    const l2 = relativeLuminance(c2);
    return (Math.max(l1, l2) + 0.05) / (Math.min(l1, l2) + 0.05);
  }

  const lightRootMatch = css.match(/(?:^|\n):root\s*\{([^}]*)\}/);
  assert.ok(lightRootMatch, "style.css defines light :root tokens");
  const lightTokens = parseCustomProperties(lightRootMatch[1]);
  assert.ok(lightTokens.has("--mark-bg"), "light :root defines --mark-bg");
  assert.ok(lightTokens.has("--mark-fg"), "light :root defines --mark-fg");

  const darkRootMatch = css.match(
    /@media\s*\(prefers-color-scheme:\s*dark\)\s*\{\s*:root\s*\{([^}]*)\}/,
  );
  assert.ok(darkRootMatch, "style.css defines dark :root tokens");
  const darkOwnTokens = parseCustomProperties(darkRootMatch[1]);
  assert.ok(darkOwnTokens.has("--mark-bg"), "dark :root defines --mark-bg");
  assert.ok(darkOwnTokens.has("--mark-fg"), "dark :root defines --mark-fg");
  const darkTokens = new Map([...lightTokens, ...darkOwnTokens]);

  for (const [themeName, tokens] of [
    ["light", lightTokens],
    ["dark", darkTokens],
  ]) {
    const markFg = parseColor(resolveToken("--mark-fg", tokens));
    const markBg = parseColor(resolveToken("--mark-bg", tokens));
    for (const bgToken of ["--surface", "--bg"]) {
      const baseBg = parseColor(resolveToken(bgToken, tokens));
      const effectiveBg = compositeOver(markBg, baseBg);
      const ratio = contrastRatio(markFg, effectiveBg);
      assert.ok(
        ratio >= 4.5,
        `${themeName} mode --mark-fg over --mark-bg on ${bgToken} contrast ${ratio.toFixed(2)}:1 must be >= 4.5:1`,
      );
    }
  }

  const cssWithoutForcedColors = css.replace(
    /@media\s*\(forced-colors:\s*active\)\s*\{[\s\S]*?\n\}/g,
    "",
  );
  const markRuleMatches = [
    ...cssWithoutForcedColors.matchAll(/\.docs-result-link\s+mark\s*\{([^}]*)\}/g),
  ];
  assert.equal(
    markRuleMatches.length,
    1,
    "style.css defines a single base .docs-result-link mark rule outside forced-colors",
  );
  assert.match(markRuleMatches[0][1], /\bbackground\s*:\s*var\(--mark-bg\)\s*;/);
  assert.match(markRuleMatches[0][1], /\bcolor\s*:\s*var\(--mark-fg\)\s*;/);

  const sharedFocusMatch = css.match(
    /\.docs-filter-btn:focus-visible,\s*\.docs-sidebar-toggle:focus-visible,\s*\.docs-nav-heading:focus-visible\s*\{([^}]*)\}/,
  );
  assert.ok(
    sharedFocusMatch,
    "style.css keeps shared focus-visible rule for filter/sidebar/nav controls",
  );
  assert.match(sharedFocusMatch[1], /\boutline\s*:\s*2px solid var\(--accent\)\s*;/);
  assert.match(sharedFocusMatch[1], /\boutline-offset\s*:\s*2px\s*;/);

  const resultFocusMatch = css.match(/(?:^|\n)\.docs-result-link:focus-visible\s*\{([^}]*)\}/);
  assert.ok(resultFocusMatch, "style.css defines dedicated .docs-result-link:focus-visible rule");
  assert.match(resultFocusMatch[1], /\boutline\s*:\s*2px solid var\(--accent\)\s*;/);
  assert.match(resultFocusMatch[1], /\boutline-offset\s*:\s*-2px\s*;/);

  const lastResultMatch = css.match(
    /\.docs-result-item:last-child\s+\.docs-result-link\s*\{([^}]*)\}/,
  );
  assert.ok(
    lastResultMatch,
    "style.css rounds bottom corners on .docs-result-item:last-child .docs-result-link",
  );
  assert.match(lastResultMatch[1], /\bborder-radius\s*:\s*0 0 9px 9px\s*;/);
});

test("asset-packs uses Flipware menu path and onboarding pages link to on-site /docs/ pages", () => {
  const packsDoc = loadPage(pages.find((p) => p.file === "asset-packs/index.html"));
  const packsText = packsDoc.querySelector(".small-print")?.textContent || "";
  assert.match(packsText, /Flipware\s*>\s*Interface\s*>\s*Graphics\s*>\s*Asset Pack/);
  assert.doesNotMatch(packsText, /Momentum\s*>\s*Interface\s*>\s*Asset Pack/);

  const homeDoc = loadPage(pages.find((p) => p.file === "index.html"));
  const homeGuide = homeDoc.querySelector('a[data-cta="install_guide"]');
  assert.equal(homeGuide?.getAttribute("href"), "/docs/install/");

  const faqDoc = loadPage(pages.find((p) => p.file === "faq/index.html"));
  const faqHrefs = [...faqDoc.querySelectorAll(".faq a")].map((a) => a.getAttribute("href"));
  assert.ok(faqHrefs.includes("/docs/install/"), "faq links to /docs/install/");
  assert.ok(faqHrefs.includes("/docs/passkeys/"), "faq links to /docs/passkeys/");
  assert.ok(faqHrefs.includes("/docs/key-combo/"), "faq links to /docs/key-combo/");
  assert.ok(
    faqHrefs.includes("/docs/install/#if-it-goes-wrong"),
    "faq links to /docs/install/#if-it-goes-wrong",
  );
  assert.ok(
    !faqHrefs.some((h) =>
      /github\.com\/calvingunther66\/flipware\/blob\/dev\/documentation\//i.test(h || ""),
    ),
    "faq has no GitHub blob/dev/documentation links",
  );

  const vgmDoc = loadPage(pages.find((p) => p.file === "vgm/index.html"));
  assert.equal(
    vgmDoc.getElementById("vgm-update-guide")?.getAttribute("href"),
    "/docs/install/#install-video-game-module-firmware",
  );
});

test("docs code blocks use inset focus outlines and sticky nav containers pad focus rings", () => {
  const css = fs.readFileSync(path.join(publicDir, "style.css"), "utf8");

  const docCodePreMatch = css.match(/(?:^|\n)\.doc-code\s+pre\s*\{([^}]*)\}/);
  assert.ok(docCodePreMatch, "style.css defines .doc-code pre");
  assert.match(docCodePreMatch[1], /\bborder-radius\s*:\s*0 0 9px 9px\s*;/);

  const docCodeFocusMatch = css.match(/(?:^|\n)\.doc-code\s+pre:focus-visible\s*\{([^}]*)\}/);
  assert.ok(docCodeFocusMatch, "style.css defines .doc-code pre:focus-visible");
  assert.match(docCodeFocusMatch[1], /\boutline\s*:\s*2px solid var\(--accent\)\s*;/);
  assert.match(docCodeFocusMatch[1], /\boutline-offset\s*:\s*-2px\s*;/);

  const navLinkFocusMatch = css.match(
    /\.docs-nav-overview a:focus-visible,\s*\.docs-nav-list li a:focus-visible,\s*\.docs-toc nav a:focus-visible\s*\{([^}]*)\}/,
  );
  assert.ok(
    navLinkFocusMatch,
    "style.css defines consistent :focus-visible outline for docs sidebar and TOC links",
  );
  assert.match(navLinkFocusMatch[1], /\boutline\s*:\s*2px solid var\(--accent\)\s*;/);
  assert.match(navLinkFocusMatch[1], /\boutline-offset\s*:\s*2px\s*;/);

  const desktopSidebarMatch = css.match(
    /@media\s*\(min-width:\s*900px\)\s*\{[\s\S]*?\.docs-sidebar\s*\{([^}]*)\}/,
  );
  assert.ok(desktopSidebarMatch, "style.css defines desktop .docs-sidebar rule");
  const sidebarPadMatch = desktopSidebarMatch[1].match(/\bpadding\s*:\s*(\d+)px\s*;/);
  assert.ok(
    sidebarPadMatch && Number(sidebarPadMatch[1]) >= 4,
    "desktop .docs-sidebar sets at least 4px padding so focus outlines are not clipped",
  );

  const desktopTocMatch = css.match(
    /@media\s*\(min-width:\s*1120px\)\s*\{[\s\S]*?\.docs-toc\s*\{([^}]*)\}/,
  );
  assert.ok(desktopTocMatch, "style.css defines desktop .docs-toc rule");
  const tocPadMatch = desktopTocMatch[1].match(/\bpadding\s*:\s*(\d+)px\s*;/);
  assert.ok(
    tocPadMatch && Number(tocPadMatch[1]) >= 4,
    "desktop .docs-toc sets at least 4px padding so focus outlines are not clipped",
  );

  const expectedCodePages = [
    "docs/app-manifests/index.html",
    "docs/expansion-modules/index.html",
    "docs/host-auth/index.html",
    "docs/install/index.html",
    "docs/ota/index.html",
    "docs/vgm-usb-display/index.html",
  ];
  let totalDocCodePre = 0;
  for (const file of expectedCodePages) {
    const doc = loadPage(pages.find((p) => p.file === file));
    const blocks = doc.querySelectorAll('.doc-code pre[tabindex="0"]');
    assert.ok(blocks.length > 0, `${file}: contains focusable .doc-code pre[tabindex="0"]`);
    totalDocCodePre += blocks.length;
  }
  assert.equal(
    totalDocCodePre,
    11,
    "expected 11 focusable .doc-code pre blocks across the 6 docs pages",
  );
});

test("editor dialog title, waveform flex controls, and pulse tooltip reflow at 320px without clipping", () => {
  const css = fs.readFileSync(path.join(publicDir, "style.css"), "utf8");

  const editorTitleMatch = css.match(/\.editor-header\s+\.modal-title\s*\{([^}]*)\}/);
  assert.ok(editorTitleMatch, "style.css defines .editor-header .modal-title");
  assert.match(
    editorTitleMatch[1],
    /\bmin-width\s*:\s*0\b/,
    ".editor-header .modal-title sets min-width: 0",
  );
  assert.match(
    editorTitleMatch[1],
    /\bmax-width\s*:\s*100%(?:\s|;|$)/,
    ".editor-header .modal-title sets max-width: 100%",
  );
  assert.match(
    editorTitleMatch[1],
    /\boverflow-wrap\s*:\s*anywhere\b/,
    ".editor-header .modal-title wraps long unbroken filenames",
  );

  for (const [selector, pattern] of [
    [".waveform-panel", /(?:^|\n)\.waveform-panel\s*\{([^}]*)\}/],
    [".waveform-title-group", /(?:^|\n)\.waveform-title-group\s*\{([^}]*)\}/],
    [".waveform-controls", /(?:^|\n)\.waveform-controls\s*\{([^}]*)\}/],
    [".waveform-select", /(?:^|\n)\.waveform-select\s*\{([^}]*)\}/],
  ]) {
    const match = css.match(pattern);
    assert.ok(match, `style.css defines ${selector}`);
    assert.match(
      match[1],
      /\bmin-width\s*:\s*0\b/,
      `${selector} sets min-width: 0 for flex shrinking`,
    );
  }

  const waveformSelectMatch = css.match(/(?:^|\n)\.waveform-select\s*\{([^}]*)\}/);
  assert.ok(waveformSelectMatch, "style.css defines .waveform-select");
  assert.match(
    waveformSelectMatch[1],
    /\bmax-width\s*:\s*100%(?:\s|;|$)/,
    ".waveform-select bounds width to 100%",
  );
  assert.match(
    waveformSelectMatch[1],
    /\bmargin\s*:\s*0\b/,
    ".waveform-select resets extra global select margin",
  );

  const waveformMetaMatch = css.match(/(?:^|\n)\.waveform-meta\s*\{([^}]*)\}/);
  assert.ok(waveformMetaMatch, "style.css defines .waveform-meta");
  assert.match(
    waveformMetaMatch[1],
    /\boverflow-wrap\s*:\s*anywhere\b/,
    ".waveform-meta wraps long signal metadata",
  );

  const tooltipMatch = css.match(/(?:^|\n)\.waveform-tooltip\s*\{([^}]*)\}/);
  assert.ok(tooltipMatch, "style.css defines .waveform-tooltip");
  assert.doesNotMatch(
    tooltipMatch[1],
    /\bwhite-space\s*:\s*nowrap\b/,
    ".waveform-tooltip must not force single-line nowrap",
  );
  assert.doesNotMatch(
    tooltipMatch[1],
    /\boverflow\s*:\s*hidden\b/,
    ".waveform-tooltip must not clip pulse readouts with overflow: hidden",
  );
  assert.doesNotMatch(
    tooltipMatch[1],
    /\btext-overflow\s*:\s*ellipsis\b/,
    ".waveform-tooltip must not truncate pulse readouts with ellipsis",
  );
  assert.match(
    tooltipMatch[1],
    /\bwhite-space\s*:\s*normal\b/,
    ".waveform-tooltip allows multi-line wrapping",
  );
  assert.match(
    tooltipMatch[1],
    /\boverflow-wrap\s*:\s*anywhere\b/,
    ".waveform-tooltip wraps long tokens",
  );
  assert.match(tooltipMatch[1], /\bmin-width\s*:\s*0\b/, ".waveform-tooltip sets min-width: 0");

  const tooltipTextMatch = css.match(/(?:^|\n)#waveform-tooltip-text\s*\{([^}]*)\}/);
  assert.ok(tooltipTextMatch, "style.css defines #waveform-tooltip-text");
  assert.match(
    tooltipTextMatch[1],
    /\bmin-width\s*:\s*0\b/,
    "#waveform-tooltip-text sets min-width: 0",
  );
  assert.match(
    tooltipTextMatch[1],
    /\boverflow-wrap\s*:\s*anywhere\b/,
    "#waveform-tooltip-text wraps cleanly inside flex container",
  );
});

test("filled accent and danger button tokens meet WCAG 2.2 contrast in both themes", () => {
  const css = fs.readFileSync(path.join(publicDir, "style.css"), "utf8");

  function parseCustomProperties(block) {
    const props = new Map();
    for (const match of block.matchAll(/(--[a-z0-9-]+)\s*:\s*([^;]+);/gi)) {
      props.set(match[1], match[2].trim());
    }
    return props;
  }

  function resolveToken(name, tokens, seen = new Set()) {
    assert.ok(!seen.has(name), `circular CSS custom property reference: ${name}`);
    seen.add(name);
    const raw = tokens.get(name);
    assert.ok(raw, `expected CSS custom property ${name} to be defined`);
    const varMatch = raw.match(/^var\(\s*(--[a-z0-9-]+)\s*\)$/i);
    return varMatch ? resolveToken(varMatch[1], tokens, seen) : raw;
  }

  function parseColor(str) {
    const hexMatch = str.match(/^#([0-9a-f]{3}|[0-9a-f]{6})$/i);
    if (hexMatch) {
      const hex =
        hexMatch[1].length === 3
          ? hexMatch[1]
              .split("")
              .map((c) => c + c)
              .join("")
          : hexMatch[1];
      return {
        r: parseInt(hex.slice(0, 2), 16),
        g: parseInt(hex.slice(2, 4), 16),
        b: parseInt(hex.slice(4, 6), 16),
        a: 1,
      };
    }
    const rgbaMatch = str.match(
      /^rgba?\(\s*([0-9.]+)\s*,\s*([0-9.]+)\s*,\s*([0-9.]+)(?:\s*,\s*([0-9.]+))?\s*\)$/i,
    );
    assert.ok(rgbaMatch, `unsupported color format: ${str}`);
    return {
      r: Number(rgbaMatch[1]),
      g: Number(rgbaMatch[2]),
      b: Number(rgbaMatch[3]),
      a: rgbaMatch[4] === undefined ? 1 : Number(rgbaMatch[4]),
    };
  }

  function compositeOver(fg, bg) {
    return {
      r: fg.r * fg.a + bg.r * (1 - fg.a),
      g: fg.g * fg.a + bg.g * (1 - fg.a),
      b: fg.b * fg.a + bg.b * (1 - fg.a),
      a: 1,
    };
  }

  function relativeLuminance({ r, g, b }) {
    const toLinear = (v) => {
      const s = v / 255;
      return s <= 0.04045 ? s / 12.92 : ((s + 0.055) / 1.055) ** 2.4;
    };
    return 0.2126 * toLinear(r) + 0.7152 * toLinear(g) + 0.0722 * toLinear(b);
  }

  function contrastRatio(c1, c2) {
    const l1 = relativeLuminance(c1);
    const l2 = relativeLuminance(c2);
    return (Math.max(l1, l2) + 0.05) / (Math.min(l1, l2) + 0.05);
  }

  const lightRootMatch = css.match(/(?:^|\n):root\s*\{([^}]*)\}/);
  assert.ok(lightRootMatch, "style.css defines light :root tokens");
  const lightTokens = parseCustomProperties(lightRootMatch[1]);

  const darkRootMatch = css.match(
    /@media\s*\(prefers-color-scheme:\s*dark\)\s*\{\s*:root\s*\{([^}]*)\}/,
  );
  assert.ok(darkRootMatch, "style.css defines dark :root tokens");
  const darkOwnTokens = parseCustomProperties(darkRootMatch[1]);
  const darkTokens = new Map([...lightTokens, ...darkOwnTokens]);

  for (const token of ["--accent-fill", "--accent-on-fill", "--danger-fill", "--danger-on-fill"]) {
    assert.ok(lightTokens.has(token), `light :root defines ${token}`);
    assert.ok(darkOwnTokens.has(token), `dark :root defines ${token}`);
  }

  assert.equal(
    resolveToken("--accent", darkTokens).toLowerCase(),
    "#6f9bff",
    "dark --accent remains #6f9bff",
  );
  assert.equal(
    resolveToken("--danger", darkTokens).toLowerCase(),
    "#ff8a80",
    "dark --danger remains #ff8a80",
  );

  for (const [themeName, tokens] of [
    ["light", lightTokens],
    ["dark", darkTokens],
  ]) {
    for (const [label, fillToken, onFillToken] of [
      ["accent", "--accent-fill", "--accent-on-fill"],
      ["danger", "--danger-fill", "--danger-on-fill"],
    ]) {
      const fillColor = parseColor(resolveToken(fillToken, tokens));
      const onFillColor = parseColor(resolveToken(onFillToken, tokens));

      const textRatio = contrastRatio(onFillColor, fillColor);
      assert.ok(
        textRatio >= 4.5,
        `${themeName} mode ${onFillToken} on ${fillToken} contrast ${textRatio.toFixed(2)}:1 must be >= 4.5:1`,
      );

      for (const bgToken of ["--surface", "--bg"]) {
        const baseBg = parseColor(resolveToken(bgToken, tokens));
        const boundaryRatio = contrastRatio(fillColor, baseBg);
        assert.ok(
          boundaryRatio >= 3.0,
          `${themeName} mode ${fillToken} against ${bgToken} non-text contrast ${boundaryRatio.toFixed(2)}:1 must be >= 3.0:1`,
        );

        if (label === "danger") {
          const hoverBg = compositeOver({ ...fillColor, a: 0.9 }, baseBg);
          const hoverRatio = contrastRatio(onFillColor, hoverBg);
          assert.ok(
            hoverRatio >= 4.5,
            `${themeName} mode ${onFillToken} on hovered ${fillToken} (opacity 0.9 over ${bgToken}) contrast ${hoverRatio.toFixed(2)}:1 must be >= 4.5:1`,
          );
        }
      }
    }
  }

  const dangerBtnMatch = css.match(/(?:^|\n)\.btn\.primary\.btn-danger\s*\{([^}]*)\}/);
  assert.ok(dangerBtnMatch, "style.css defines .btn.primary.btn-danger");
  assert.match(dangerBtnMatch[1], /\bbackground\s*:\s*var\(--danger-fill\)\s*;/);
  assert.match(dangerBtnMatch[1], /\bborder-color\s*:\s*var\(--danger-fill\)\s*;/);
  assert.match(dangerBtnMatch[1], /\bcolor\s*:\s*var\(--danger-on-fill\)\s*;/);

  const paintActiveMatch = css.match(
    /\.paint-tool\.is-active,\s*#paint-checkerboard\.is-active,\s*#paint-live-toggle\.is-active\s*\{([^}]*)\}/,
  );
  assert.ok(paintActiveMatch, "style.css defines active Paint tool button rule");
  assert.match(paintActiveMatch[1], /\bbackground\s*:\s*var\(--accent-fill\)\s*;/);
  assert.match(paintActiveMatch[1], /\bborder-color\s*:\s*var\(--accent-fill\)\s*;/);
  assert.match(paintActiveMatch[1], /\bcolor\s*:\s*var\(--accent-on-fill\)\s*;/);
});

test("live-screen modal reflows at 320px with shrinkable actions and responsive canvas aspect ratio", () => {
  const css = fs.readFileSync(path.join(publicDir, "style.css"), "utf8");

  const screenMatch = css.match(/(?:^|\n)\.lcd-screen\.live-modal-screen\s*\{([^}]*)\}/);
  assert.ok(screenMatch, "style.css defines .lcd-screen.live-modal-screen");
  assert.match(
    screenMatch[1],
    /\bwidth\s*:\s*100%/,
    ".lcd-screen.live-modal-screen sets width: 100%",
  );
  assert.match(
    screenMatch[1],
    /\bmax-width\s*:\s*100%/,
    ".lcd-screen.live-modal-screen sets max-width: 100%",
  );
  assert.match(
    screenMatch[1],
    /\baspect-ratio\s*:\s*auto\b/,
    ".lcd-screen.live-modal-screen resets aspect-ratio: auto so vertical frames are not clipped",
  );

  const canvasMatch = css.match(/(?:^|\n)\.live-modal-screen\s+\.live-modal-canvas\s*\{([^}]*)\}/);
  assert.ok(canvasMatch, "style.css defines .live-modal-screen .live-modal-canvas");
  assert.match(
    canvasMatch[1],
    /\bwidth\s*:\s*100%/,
    ".live-modal-canvas uses responsive width: 100%",
  );
  assert.match(
    canvasMatch[1],
    /\bmax-width\s*:\s*512px\b/,
    ".live-modal-canvas caps width at 512px",
  );
  assert.match(canvasMatch[1], /\bheight\s*:\s*auto\b/, ".live-modal-canvas uses height: auto");
  assert.match(
    canvasMatch[1],
    /\baspect-ratio\s*:\s*2\s*\/\s*1\b/,
    ".live-modal-canvas preserves 2 / 1 aspect ratio",
  );
  assert.doesNotMatch(
    canvasMatch[1],
    /(?:^|[\s;])height\s*:\s*256px\b/,
    ".live-modal-canvas must not fix height: 256px",
  );
  assert.doesNotMatch(
    canvasMatch[1],
    /(?:^|[\s;])width\s*:\s*512px\b/,
    ".live-modal-canvas must not fix width: 512px",
  );

  const verticalCanvasMatch = css.match(
    /(?:^|\n)\.live-modal-screen\s+\.live-modal-canvas\[data-orientation="vertical"\]\s*\{([^}]*)\}/,
  );
  assert.ok(
    verticalCanvasMatch,
    "style.css defines .live-modal-screen .live-modal-canvas[data-orientation='vertical']",
  );
  assert.match(
    verticalCanvasMatch[1],
    /\bheight\s*:\s*auto\b/,
    "vertical .live-modal-canvas uses height: auto",
  );
  assert.match(
    verticalCanvasMatch[1],
    /\bmax-width\s*:\s*100%/,
    "vertical .live-modal-canvas constrains max-width: 100%",
  );
  assert.match(
    verticalCanvasMatch[1],
    /\baspect-ratio\s*:\s*1\s*\/\s*2\b/,
    "vertical .live-modal-canvas preserves 1 / 2 aspect ratio",
  );
  assert.doesNotMatch(
    verticalCanvasMatch[1],
    /(?:^|[\s;])height\s*:\s*512px\b/,
    "vertical .live-modal-canvas must not fix height: 512px",
  );

  const actionsMatch = css.match(/(?:^|\n)\.live-modal-actions\s*\{([^}]*)\}/);
  assert.ok(actionsMatch, "style.css defines .live-modal-actions");
  assert.doesNotMatch(
    actionsMatch[1],
    /\bflex-shrink\s*:\s*0\b/,
    ".live-modal-actions must not set flex-shrink: 0",
  );
  assert.match(actionsMatch[1], /\bflex-wrap\s*:\s*wrap\b/, ".live-modal-actions allows wrapping");
  assert.match(actionsMatch[1], /\bmin-width\s*:\s*0\b/, ".live-modal-actions sets min-width: 0");
  assert.match(
    actionsMatch[1],
    /\bmax-width\s*:\s*100%/,
    ".live-modal-actions sets max-width: 100%",
  );

  assert.doesNotMatch(
    css,
    /@media\s*\(max-width:\s*600px\)\s*\{[^}]*(?:^|\n)\s*\.live-modal-canvas\b/,
    "@media (max-width: 600px) must not use lower-specificity bare .live-modal-canvas selectors",
  );
});

test("static code copy buttons stay in normal flow inside .doc-code-bar before pre", () => {
  const css = fs.readFileSync(path.join(publicDir, "style.css"), "utf8");

  const copyRule = css.match(/(?:^|\n)\.copy\s*\{([^}]*)\}/);
  assert.ok(copyRule, "style.css defines .copy");
  assert.doesNotMatch(
    copyRule[1],
    /\bposition\s*:\s*absolute\b/,
    ".copy must not declare position: absolute",
  );
  assert.doesNotMatch(
    copyRule[1],
    /\b(?:top|right)\s*:/,
    ".copy must not declare absolute top/right offsets",
  );

  const barRule = css.match(/(?:^|\n)\.doc-code-bar\s*\{([^}]*)\}/);
  assert.ok(barRule, "style.css defines .doc-code-bar");
  assert.match(barRule[1], /\bdisplay\s*:\s*flex\b/, ".doc-code-bar uses flex layout");
  assert.match(
    barRule[1],
    /\bflex-wrap\s*:\s*wrap\b/,
    ".doc-code-bar wraps on narrow viewports or 200% text resize",
  );
  assert.match(
    barRule[1],
    /\bgap\s*:\s*8px\b/,
    ".doc-code-bar separates wrapped header items with a gap",
  );

  for (const { file, sectionId, copyTarget, expectedLabel } of [
    {
      file: "index.html",
      sectionId: "build",
      copyTarget: "build-cmd",
      expectedLabel: "Build commands",
    },
    {
      file: "docs/index.html",
      sectionId: "rebuild-fap",
      copyTarget: "rebuild-fap-cmd",
      expectedLabel: "Rebuild .fap commands",
    },
  ]) {
    const doc = loadPage(pages.find((p) => p.file === file));
    const section = doc.getElementById(sectionId);
    assert.ok(section, `${file}: has #${sectionId}`);
    const codeWrapper = section.querySelector(".doc-code.code");
    assert.ok(codeWrapper, `${file}: #${sectionId} wraps code block in .doc-code.code`);
    const headerBar = codeWrapper.querySelector(":scope > .doc-code-bar");
    assert.ok(headerBar, `${file}: #${sectionId} has .doc-code-bar header`);
    const lang = headerBar.querySelector(".doc-code-lang");
    assert.ok(
      lang && lang.textContent.trim().length > 0,
      `${file}: #${sectionId} has .doc-code-lang label`,
    );
    const btn = headerBar.querySelector(`button.copy.doc-copy-btn[data-copy="${copyTarget}"]`);
    assert.ok(btn, `${file}: #${sectionId} places button.copy.doc-copy-btn inside .doc-code-bar`);
    assert.equal(
      btn.getAttribute("data-copy-label"),
      expectedLabel,
      `${file}: #${sectionId} sets data-copy-label`,
    );
    const pre = codeWrapper.querySelector("pre");
    assert.ok(pre, `${file}: #${sectionId} has <pre> inside .doc-code.code`);
    assert.ok(
      Boolean(headerBar.compareDocumentPosition(pre) & 4),
      `${file}: #${sectionId} places .doc-code-bar before <pre>`,
    );
  }

  for (const page of pages) {
    const doc = loadPage(page);
    for (const btn of doc.querySelectorAll("button.copy")) {
      const bar = btn.closest(".doc-code-bar");
      assert.ok(bar, `${page.file}: every button.copy must live inside .doc-code-bar`);
    }
  }
});

test("style.css defines non-color left borders and forced-colors Highlight rules for active docs nav links", () => {
  const css = fs.readFileSync(path.join(publicDir, "style.css"), "utf8");

  const overviewActiveMatch = css.match(/(?:^|\n)\.docs-nav-overview\s+a\.active\s*\{([^}]*)\}/);
  assert.ok(overviewActiveMatch, "style.css defines .docs-nav-overview a.active");
  assert.match(overviewActiveMatch[1], /\bborder-left\s*:\s*2px solid var\(--ink\)\s*;/);
  assert.match(overviewActiveMatch[1], /\bpadding-left\s*:\s*10px\s*;/);

  const tocActiveMatch = css.match(/(?:^|\n)\.docs-toc\s+nav\s+a\.active\s*\{([^}]*)\}/);
  assert.ok(tocActiveMatch, "style.css defines .docs-toc nav a.active");
  assert.match(tocActiveMatch[1], /\bborder-left\s*:\s*2px solid var\(--accent\)\s*;/);
  assert.match(tocActiveMatch[1], /\bmargin-left\s*:\s*-13px\s*;/);
  assert.match(tocActiveMatch[1], /\bpadding-left\s*:\s*11px\s*;/);
  assert.doesNotMatch(
    tocActiveMatch[1],
    /\bpadding(?:-top|-bottom)?\s*:/,
    ".docs-toc nav a.active must not override vertical padding inherited from .docs-toc nav a",
  );

  const tocSubActiveMatch = css.match(
    /(?:^|\n)\.docs-toc\s+nav\s+a\.toc-sub\.active\s*\{([^}]*)\}/,
  );
  assert.ok(tocSubActiveMatch, "style.css defines .docs-toc nav a.toc-sub.active");
  assert.match(tocSubActiveMatch[1], /\bpadding-left\s*:\s*21px\s*;/);
  assert.doesNotMatch(
    tocSubActiveMatch[1],
    /\bpadding(?:-top|-bottom)?\s*:/,
    ".docs-toc nav a.toc-sub.active must not override vertical padding inherited from .docs-toc nav a",
  );

  const forcedBlocks = [
    ...css.matchAll(/@media\s*\(forced-colors:\s*active\)\s*\{([\s\S]*?)\n\}/g),
  ].map((m) => m[1]);
  assert.ok(
    forcedBlocks.length >= 2,
    "style.css defines centralized @media (forced-colors: active) block",
  );
  const forcedBlock = forcedBlocks[1];

  assert.doesNotMatch(
    forcedBlock,
    /#[0-9a-f]{3,8}\b/i,
    "forced-colors block must not contain hex colors",
  );
  assert.doesNotMatch(
    forcedBlock,
    /\brgba?\s*\(/i,
    "forced-colors block must not contain rgb/rgba colors",
  );

  const forcedDocsActiveMatch = forcedBlock.match(
    /\.docs-nav-overview\s+a\.active,\s*\.docs-nav-list\s+li\s+a\.active,\s*\.docs-toc\s+nav\s+a\.active\s*\{([^}]*)\}/,
  );
  assert.ok(
    forcedDocsActiveMatch,
    "forced-colors block styles .docs-nav-overview a.active, .docs-nav-list li a.active, and .docs-toc nav a.active",
  );
  assert.match(forcedDocsActiveMatch[1], /\bborder-left\s*:\s*2px solid Highlight\b/);
  assert.match(forcedDocsActiveMatch[1], /\bcolor\s*:\s*(?:Highlight|HighlightText)\b/);

  const forcedDocsFocusMatch = forcedBlock.match(
    /\.docs-sidebar\s+a:focus-visible,\s*\.docs-toc\s+nav\s+a:focus-visible\s*\{([^}]*)\}/,
  );
  assert.ok(
    forcedDocsFocusMatch,
    "forced-colors block preserves Highlight focus outline on docs nav links",
  );
  assert.match(forcedDocsFocusMatch[1], /\boutline\s*:\s*2px solid Highlight\b/);

  const forcedDocsMarkMatch = forcedBlock.match(/\.docs-result-link\s+mark\s*\{([^}]*)\}/);
  assert.ok(
    forcedDocsMarkMatch,
    "forced-colors block styles .docs-result-link mark with opaque system colors",
  );
  assert.match(forcedDocsMarkMatch[1], /\bforced-color-adjust\s*:\s*none\s*;/);
  assert.match(forcedDocsMarkMatch[1], /\bbackground-color\s*:\s*Highlight\s*!important\s*;/);
  assert.match(forcedDocsMarkMatch[1], /\bbackground-color\s*:\s*Mark\s*!important\s*;/);
  assert.match(forcedDocsMarkMatch[1], /\bcolor\s*:\s*HighlightText\s*!important\s*;/);
  assert.match(forcedDocsMarkMatch[1], /\bcolor\s*:\s*MarkText\s*!important\s*;/);
  assert.doesNotMatch(
    forcedDocsMarkMatch[1],
    /#[0-9a-f]{3,8}\b/i,
    "forced-colors .docs-result-link mark rule must not contain hex colors",
  );
  assert.doesNotMatch(
    forcedDocsMarkMatch[1],
    /\brgba?\s*\(/i,
    "forced-colors .docs-result-link mark rule must not contain rgb/rgba colors",
  );
});

test("generic containers (div/span) across all pages never carry aria-label or aria-labelledby without an explicit non-generic role", () => {
  const prohibitedRoles = new Set(["", "generic", "none", "presentation"]);
  for (const page of pages) {
    const doc = loadPage(page);

    for (const el of doc.querySelectorAll("div, span")) {
      const hasAriaName = el.hasAttribute("aria-label") || el.hasAttribute("aria-labelledby");
      if (!hasAriaName) continue;

      const role = (el.getAttribute("role") || "").trim().toLowerCase();
      assert.ok(
        !prohibitedRoles.has(role),
        `${page.file}: <${el.tagName.toLowerCase()}${el.id ? `#${el.id}` : ""}> must not carry aria-label or aria-labelledby without an explicit non-generic role (found role=${JSON.stringify(role || null)})`,
      );
    }
  }
});

test("docs pages give #nav-toggle and #docs-sidebar-toggle distinct non-empty accessible names", () => {
  const docsPages = pages.filter((p) => p.file === "docs/index.html" || p.file.startsWith("docs/"));
  assert.equal(docsPages.length, 16, "expected 16 generated docs pages");

  const getAccessibleName = (el) =>
    (el.getAttribute("aria-label") || el.textContent || "").replace(/\s+/g, " ").trim();

  for (const page of docsPages) {
    const doc = loadPage(page);
    const navToggle = doc.querySelector("#nav-toggle");
    const sidebarToggle = doc.querySelector("#docs-sidebar-toggle");

    assert.ok(navToggle, `${page.file}: has #nav-toggle`);
    assert.ok(sidebarToggle, `${page.file}: has #docs-sidebar-toggle`);

    const navName = getAccessibleName(navToggle);
    const sidebarName = getAccessibleName(sidebarToggle);

    assert.ok(navName.length > 0, `${page.file}: #nav-toggle has a non-empty accessible name`);
    assert.ok(
      sidebarName.length > 0,
      `${page.file}: #docs-sidebar-toggle has a non-empty accessible name`,
    );
    assert.notEqual(
      sidebarName.toLowerCase(),
      navName.toLowerCase(),
      `${page.file}: #docs-sidebar-toggle accessible name ("${sidebarName}") must differ from #nav-toggle ("${navName}")`,
    );

    assert.equal(
      navToggle.textContent.replace(/\s+/g, " ").trim(),
      "Menu",
      `${page.file}: #nav-toggle keeps visible text "Menu"`,
    );
    assert.equal(
      sidebarToggle.textContent.replace(/\s+/g, " ").trim(),
      "Docs menu",
      `${page.file}: #docs-sidebar-toggle has visible text "Docs menu"`,
    );
    assert.equal(
      sidebarToggle.getAttribute("aria-label"),
      null,
      `${page.file}: #docs-sidebar-toggle omits conflicting aria-label`,
    );
    assert.equal(
      sidebarToggle.getAttribute("aria-expanded"),
      "false",
      `${page.file}: #docs-sidebar-toggle starts collapsed`,
    );
    assert.equal(
      sidebarToggle.getAttribute("aria-controls"),
      "docs-sidebar",
      `${page.file}: #docs-sidebar-toggle controls #docs-sidebar`,
    );
  }

  const css = fs.readFileSync(path.join(publicDir, "style.css"), "utf8");
  const sidebarToggleMatch = css.match(/(?:^|\n)\.docs-sidebar-toggle\s*\{([^}]*)\}/);
  assert.ok(sidebarToggleMatch, "style.css defines .docs-sidebar-toggle");
  assert.match(
    sidebarToggleMatch[1],
    /\bwhite-space\s*:\s*nowrap\b/,
    ".docs-sidebar-toggle keeps its two-word label on a single line",
  );
});

test("buttons and links with visible text and aria-label satisfy WCAG 2.2 SC 2.5.3 Label in Name", () => {
  function extractVisibleText(el) {
    const clone = el.cloneNode(true);
    for (const hidden of clone.querySelectorAll('[aria-hidden="true"], .sr-only, svg')) {
      hidden.remove();
    }
    return clone.textContent.replace(/\s+/g, " ").trim();
  }

  function normalizeLabelText(text) {
    const collapsed = text.toLowerCase().replace(/\s+/g, " ").trim();
    if (!/[\p{L}\p{N}]/u.test(collapsed)) return "";
    return collapsed
      .replace(/^[^\p{L}\p{N}]+|[^\p{L}\p{N}+\-\u2212]+$/gu, "")
      .replace(/\s+/g, " ")
      .trim();
  }

  assert.equal(normalizeLabelText("Font -"), "font -");
  assert.equal(normalizeLabelText("Font +"), "font +");
  assert.equal(normalizeLabelText("Zoom \u2212"), "zoom \u2212");
  assert.equal(normalizeLabelText("+"), "");
  assert.equal(normalizeLabelText("-"), "");
  assert.equal(normalizeLabelText("\u2212"), "");
  assert.equal(normalizeLabelText("\u00d7"), "");

  let checkedControls = 0;

  for (const page of pages) {
    const doc = loadPage(page);
    for (const el of doc.querySelectorAll("button[aria-label], a[aria-label]")) {
      const ariaLabel = (el.getAttribute("aria-label") || "").replace(/\s+/g, " ").trim();
      if (!ariaLabel) continue;

      const visibleText = extractVisibleText(el);
      const normalizedVisible = normalizeLabelText(visibleText);
      if (!normalizedVisible) continue;

      checkedControls += 1;
      const normalizedAria = ariaLabel.toLowerCase();
      const idSuffix = el.id ? `#${el.id}` : "";
      assert.ok(
        normalizedAria.includes(normalizedVisible),
        `${page.file}: <${el.tagName.toLowerCase()}${idSuffix}> aria-label ${JSON.stringify(ariaLabel)} must contain visible label ${JSON.stringify(visibleText)} (WCAG 2.2 SC 2.5.3 Label in Name)`,
      );
    }
  }

  assert.ok(
    checkedControls > 0,
    "expected at least one button or link with both visible text and aria-label",
  );

  const cliDoc = loadPage(pages.find((p) => p.file === "cli/index.html"));
  const fontDec = cliDoc.getElementById("btn-font-dec");
  const fontInc = cliDoc.getElementById("btn-font-inc");
  assert.ok(fontDec, "cli/index.html: has #btn-font-dec");
  assert.ok(fontInc, "cli/index.html: has #btn-font-inc");
  assert.equal(
    fontDec.textContent.trim(),
    "Smaller font",
    "cli/index.html: #btn-font-dec visible text",
  );
  assert.equal(
    fontDec.getAttribute("aria-label"),
    "Smaller font for terminal",
    "cli/index.html: #btn-font-dec aria-label starts with visible label",
  );
  assert.equal(
    fontInc.textContent.trim(),
    "Larger font",
    "cli/index.html: #btn-font-inc visible text",
  );
  assert.equal(
    fontInc.getAttribute("aria-label"),
    "Larger font for terminal",
    "cli/index.html: #btn-font-inc aria-label starts with visible label",
  );

  for (const file of ["pulse-plotter/index.html", "files/index.html"]) {
    const doc = loadPage(pages.find((p) => p.file === file));
    const panLeft = doc.getElementById("waveform-pan-left");
    const panRight = doc.getElementById("waveform-pan-right");
    const zoomOut = doc.getElementById("waveform-zoom-out");
    const zoomIn = doc.getElementById("waveform-zoom-in");
    assert.ok(panLeft, `${file}: has #waveform-pan-left`);
    assert.ok(panRight, `${file}: has #waveform-pan-right`);
    assert.ok(zoomOut, `${file}: has #waveform-zoom-out`);
    assert.ok(zoomIn, `${file}: has #waveform-zoom-in`);
    assert.equal(
      panLeft.textContent.trim(),
      "Pan left",
      `${file}: #waveform-pan-left visible text`,
    );
    assert.equal(
      panLeft.getAttribute("aria-label"),
      "Pan left across waveform",
      `${file}: #waveform-pan-left aria-label starts with visible label`,
    );
    assert.equal(
      panRight.textContent.trim(),
      "Pan right",
      `${file}: #waveform-pan-right visible text`,
    );
    assert.equal(
      panRight.getAttribute("aria-label"),
      "Pan right across waveform",
      `${file}: #waveform-pan-right aria-label starts with visible label`,
    );
    assert.equal(
      zoomOut.textContent.trim(),
      "Zoom out",
      `${file}: #waveform-zoom-out visible text`,
    );
    assert.equal(
      zoomOut.getAttribute("aria-label"),
      "Zoom out waveform",
      `${file}: #waveform-zoom-out aria-label starts with visible label`,
    );
    assert.equal(zoomIn.textContent.trim(), "Zoom in", `${file}: #waveform-zoom-in visible text`);
    assert.equal(
      zoomIn.getAttribute("aria-label"),
      "Zoom in waveform",
      `${file}: #waveform-zoom-in aria-label starts with visible label`,
    );
  }
});
