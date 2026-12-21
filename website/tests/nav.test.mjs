import { test } from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { JSDOM } from "jsdom";
import { initNav } from "../public/js/nav.js";

const here = path.dirname(fileURLToPath(import.meta.url));
const publicDir = path.join(here, "../public");
const homeHtml = fs.readFileSync(path.join(publicDir, "index.html"), "utf8");
const css = fs.readFileSync(path.join(publicDir, "style.css"), "utf8");

function mountNav({ mobile = false, html = homeHtml, url = "https://flipware-fw.dev/" } = {}) {
  const dom = new JSDOM(html, { url });
  const { window } = dom;
  let isMobile = mobile;
  window.matchMedia = (query) => ({
    matches: query === "(max-width: 767px)" ? isMobile : false,
    media: query,
    addEventListener() {},
    removeEventListener() {},
  });
  const controller = initNav(window.document, window);
  return {
    window,
    document: window.document,
    controller,
    setMobile(val) {
      isMobile = val;
    },
  };
}

test("header has 6 top-level entries, 3 labeled tool groups, and preserves all data-cta attributes", () => {
  const { document } = mountNav();
  const nav = document.querySelector('header.top nav[aria-label="Primary"]');
  assert.ok(nav, "primary nav exists");

  const topLevelItems = Array.from(nav.children).map((el) => {
    if (el.tagName === "A") return el.textContent.trim();
    const btn = el.querySelector("#nav-tools-btn");
    return btn ? btn.textContent.trim() : el.textContent.trim();
  });
  assert.deepEqual(topLevelItems, ["Install", "Tools", "Releases", "Docs", "FAQ", "GitHub"]);

  const groups = Array.from(nav.querySelectorAll(".nav-tools-group")).map((group) => ({
    heading: group.querySelector(".nav-tools-heading")?.textContent.trim(),
    tools: Array.from(group.querySelectorAll(".nav-tools-list a")).map((el) =>
      el.textContent.trim(),
    ),
  }));
  assert.deepEqual(groups, [
    { heading: "Device & Files", tools: ["Apps", "Files", "CLI", "Asset Packs"] },
    { heading: "Signals & Hardware", tools: ["Pulse Plotter", "NFC", "VGM Viewer"] },
    { heading: "Creative & Sandbox", tools: ["Paint", "Demo"] },
  ]);

  const ctas = Array.from(nav.querySelectorAll("a[data-cta]")).map((a) =>
    a.getAttribute("data-cta"),
  );
  assert.deepEqual(ctas, [
    "nav_install",
    "nav_apps",
    "nav_files",
    "nav_cli",
    "nav_asset_packs",
    "nav_pulse_plotter",
    "nav_nfc",
    "nav_vgm",
    "nav_paint",
    "nav_demo",
    "nav_releases",
    "nav_docs",
    "nav_faq",
    "nav_github",
  ]);
});

test("Tools dropdown opens on click, navigates with Arrow/Home/End keys, and closes on Escape or outside click", () => {
  const { window, document } = mountNav({ mobile: false });
  const btn = document.getElementById("nav-tools-btn");
  const panel = document.getElementById("nav-tools-menu");
  const links = Array.from(panel.querySelectorAll("a"));

  assert.equal(btn.getAttribute("aria-expanded"), "false");
  assert.equal(panel.hidden, true);

  btn.click();
  assert.equal(btn.getAttribute("aria-expanded"), "true");
  assert.equal(panel.hidden, false);

  // Escape closes and returns focus to the Tools button
  panel.dispatchEvent(new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true }));
  assert.equal(btn.getAttribute("aria-expanded"), "false");
  assert.equal(panel.hidden, true);
  assert.equal(document.activeElement, btn);

  // ArrowDown on trigger opens and focuses first tool link
  btn.dispatchEvent(new window.KeyboardEvent("keydown", { key: "ArrowDown", bubbles: true }));
  assert.equal(btn.getAttribute("aria-expanded"), "true");
  assert.equal(panel.hidden, false);
  assert.equal(document.activeElement, links[0]);

  // ArrowDown / ArrowUp / End / Home move focus between tool links
  panel.dispatchEvent(new window.KeyboardEvent("keydown", { key: "ArrowDown", bubbles: true }));
  assert.equal(document.activeElement, links[1]);

  panel.dispatchEvent(new window.KeyboardEvent("keydown", { key: "End", bubbles: true }));
  assert.equal(document.activeElement, links[links.length - 1]);

  panel.dispatchEvent(new window.KeyboardEvent("keydown", { key: "Home", bubbles: true }));
  assert.equal(document.activeElement, links[0]);

  // Clicking outside closes the dropdown
  document.querySelector("main").click();
  assert.equal(btn.getAttribute("aria-expanded"), "false");
  assert.equal(panel.hidden, true);
});

test("mobile drawer toggles aria-expanded, expands grouped tools, restores focus on Escape, and closes on desktop resize", () => {
  const { window, document, setMobile } = mountNav({ mobile: true });
  const toggle = document.getElementById("nav-toggle");
  const nav = document.getElementById("primary-nav");
  const toolsBtn = document.getElementById("nav-tools-btn");
  const toolsPanel = document.getElementById("nav-tools-menu");

  assert.equal(toggle.getAttribute("aria-expanded"), "false");
  assert.equal(nav.classList.contains("is-open"), false);

  toggle.click();
  assert.equal(toggle.getAttribute("aria-expanded"), "true");
  assert.equal(nav.classList.contains("is-open"), true);
  assert.equal(toggle.querySelector(".nav-toggle-label")?.textContent, "Close");
  assert.equal(toolsBtn.getAttribute("aria-expanded"), "true");
  assert.equal(toolsPanel.hidden, false);

  // Escape closes drawer and restores focus to toggle button
  document.dispatchEvent(new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true }));
  assert.equal(toggle.getAttribute("aria-expanded"), "false");
  assert.equal(nav.classList.contains("is-open"), false);
  assert.equal(toggle.querySelector(".nav-toggle-label")?.textContent, "Menu");
  assert.equal(toolsPanel.hidden, true);
  assert.equal(document.activeElement, toggle);

  // Re-open and resize to desktop closes the mobile drawer cleanly
  toggle.click();
  assert.equal(nav.classList.contains("is-open"), true);
  setMobile(false);
  window.dispatchEvent(new window.Event("resize"));
  assert.equal(nav.classList.contains("is-open"), false);
  assert.equal(toggle.getAttribute("aria-expanded"), "false");
  assert.equal(toolsPanel.hidden, true);
});

test("style.css unifies .top max-width to 1120px while preserving page-specific main and footer widths", () => {
  const topMatch = css.match(/(?:^|\n)\.top\s*\{([^}]*)\}/);
  assert.ok(topMatch, "style.css defines .top");
  assert.match(topMatch[1], /\bmax-width\s*:\s*1120px\s*;/);

  assert.doesNotMatch(css, /\.update-page\s+\.top\b/, "removes .update-page .top override");
  assert.doesNotMatch(css, /\.cli-page\s+\.top\b/, "removes .cli-page .top override");
  assert.doesNotMatch(css, /\.docs-page\s+\.top\b/, "removes .docs-page .top override");

  assert.match(
    css,
    /\.update-page\s+main,\s*\.update-page\s+footer\s*\{\s*max-width:\s*1120px;\s*\}/,
  );
  assert.match(css, /\.cli-page\s+main,\s*\.cli-page\s+footer\s*\{\s*max-width:\s*1120px;\s*\}/);
  assert.match(css, /\.docs-page\s+main,\s*\.docs-page\s+footer\s*\{\s*max-width:\s*1180px;\s*\}/);
  assert.match(css, /@media\s*\(max-width:\s*767px\)\s*\{/);
  assert.match(css, /@media\s*\(scripting:\s*none\)\s*\{/);
});
