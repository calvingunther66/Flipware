// Regression tests for the semantic --control-border token and :focus-visible
// styles on interactive controls in website/public/style.css.
import { test } from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const here = path.dirname(fileURLToPath(import.meta.url));
const css = fs.readFileSync(path.join(here, "../public/style.css"), "utf8");

function parseHex(hex) {
  const m = /^#([0-9a-f]{6})$/i.exec(hex.trim());
  assert.ok(m, `Expected 6-digit hex color, got: ${hex}`);
  return [
    parseInt(m[1].slice(0, 2), 16),
    parseInt(m[1].slice(2, 4), 16),
    parseInt(m[1].slice(4, 6), 16),
  ];
}

function relativeLuminance([r, g, b]) {
  const lin = [r, g, b].map((c) => {
    const s = c / 255;
    return s <= 0.03928 ? s / 12.92 : Math.pow((s + 0.055) / 1.055, 2.4);
  });
  return 0.2126 * lin[0] + 0.7152 * lin[1] + 0.0722 * lin[2];
}

function contrastRatio(hex1, hex2) {
  const l1 = relativeLuminance(parseHex(hex1));
  const l2 = relativeLuminance(parseHex(hex2));
  const [bright, dark] = l1 >= l2 ? [l1, l2] : [l2, l1];
  return (bright + 0.05) / (dark + 0.05);
}

function extractVars(block) {
  const vars = {};
  for (const [, name, value] of block.matchAll(/(--[a-z0-9-]+)\s*:\s*([^;]+);/gi)) {
    vars[name] = value.trim();
  }
  return vars;
}

test("--control-border meets WCAG 2.2 SC 1.4.11 (>= 3:1) against --surface and --bg in both themes", () => {
  const lightMatch = css.match(/^:root\s*\{([^}]*)\}/m);
  const darkMatch = css.match(
    /@media\s*\(prefers-color-scheme:\s*dark\)\s*\{\s*:root\s*\{([^}]*)\}/,
  );
  assert.ok(lightMatch, "Light :root block should exist");
  assert.ok(darkMatch, "Dark :root block should exist");

  const light = extractVars(lightMatch[1]);
  const dark = extractVars(darkMatch[1]);

  assert.equal(light["--control-border"], "#76766e");
  assert.equal(dark["--control-border"], "#767a80");

  assert.ok(contrastRatio(light["--control-border"], light["--surface"]) >= 3);
  assert.ok(contrastRatio(light["--control-border"], light["--bg"]) >= 3);
  assert.ok(contrastRatio(dark["--control-border"], dark["--surface"]) >= 3);
  assert.ok(contrastRatio(dark["--control-border"], dark["--bg"]) >= 3);
});

test("--wave-border meets WCAG 2.2 SC 1.4.11 (>= 3:1) against --wave-bg and --surface in both themes", () => {
  const lightMatch = css.match(/^:root\s*\{([^}]*)\}/m);
  const darkMatch = css.match(
    /@media\s*\(prefers-color-scheme:\s*dark\)\s*\{\s*:root\s*\{([^}]*)\}/,
  );
  assert.ok(lightMatch, "Light :root block should exist");
  assert.ok(darkMatch, "Dark :root block should exist");

  const light = extractVars(lightMatch[1]);
  const dark = extractVars(darkMatch[1]);

  for (const [themeName, vars] of [
    ["light", light],
    ["dark", dark],
  ]) {
    const vsWaveBg = contrastRatio(vars["--wave-border"], vars["--wave-bg"]);
    const vsSurface = contrastRatio(vars["--wave-border"], vars["--surface"]);
    assert.ok(
      vsWaveBg >= 3,
      `Expected ${themeName} --wave-border (${vars["--wave-border"]}) on --wave-bg (${vars["--wave-bg"]}) >= 3:1, got ${vsWaveBg.toFixed(2)}:1`,
    );
    assert.ok(
      vsSurface >= 3,
      `Expected ${themeName} --wave-border (${vars["--wave-border"]}) on --surface (${vars["--surface"]}) >= 3:1, got ${vsSurface.toFixed(2)}:1`,
    );
  }
});

test("interactive controls use 1px solid var(--control-border) and define :focus-visible outline", () => {
  const copyRule = css.match(/\.copy\s*\{([^}]*)\}/);
  const formRule = css.match(/select,\s*input\[type="file"\]\s*\{([^}]*)\}/);
  assert.ok(copyRule, ".copy rule should exist");
  assert.ok(formRule, 'select, input[type="file"] rule should exist');

  assert.match(copyRule[1], /border:\s*1px solid var\(--control-border\);/);
  assert.match(formRule[1], /border:\s*1px solid var\(--control-border\);/);

  const focusRule = css.match(
    /\.copy:focus-visible,\s*select:focus-visible,\s*input\[type="file"\]:focus-visible\s*\{([^}]*)\}/,
  );
  assert.ok(
    focusRule,
    ':focus-visible rule for .copy, select, and input[type="file"] should exist',
  );
  assert.match(focusRule[1], /outline:\s*2px solid var\(--accent\);/);
  assert.match(focusRule[1], /outline-offset:\s*2px;/);
});

function compositeOver(fgRgb, alpha, bgRgb) {
  return fgRgb.map((c, i) => alpha * c + (1 - alpha) * bgRgb[i]);
}

function contrastRatioRgb(rgb1, rgb2) {
  const l1 = relativeLuminance(rgb1);
  const l2 = relativeLuminance(rgb2);
  const [bright, dark] = l1 >= l2 ? [l1, l2] : [l2, l1];
  return (bright + 0.05) / (dark + 0.05);
}

test("decorative structural borders keep var(--line)", () => {
  const decorativeSelectors = [
    /section\s*\{[^}]*border-top:\s*1px solid var\(--line\);/,
    /\.cards article\s*\{[^}]*border:\s*1px solid var\(--line\);/,
    /\bpre\s*\{[^}]*border:\s*1px solid var\(--line\);/,
    /footer\s*\{[^}]*border-top:\s*1px solid var\(--line\);/,
    /\.panel\s*\{[^}]*border:\s*1px solid var\(--line\);/,
    /\.pack-card\s*\{[^}]*border:\s*1px solid var\(--line\);/,
    /\.file-table-wrap\s*\{[^}]*border:\s*1px solid var\(--line\);/,
    /\.release\s*\{[^}]*border(?:-top)?:\s*1px solid var\(--line\);/,
    /th,\s*td\s*\{[^}]*border:\s*1px solid var\(--line\);/,
    /\.faq details\s*\{[^}]*border:\s*1px solid var\(--line\);/,
  ];
  for (const pattern of decorativeSelectors) {
    assert.match(css, pattern, `Expected decorative border rule to keep var(--line): ${pattern}`);
  }
});

test(":root declares color-scheme: light dark for native form controls", () => {
  const rootMatch = css.match(/^:root\s*\{([^}]*)\}/m);
  assert.ok(rootMatch, "Light :root block should exist");
  assert.match(rootMatch[1], /color-scheme:\s*light dark;/);
});

test("shared interactive control borders reuse var(--control-border)", () => {
  const controlSelectors = [
    /\.root-btn\s*\{[^}]*border-color:\s*var\(--control-border\);/,
    /\.explorer-actions\s+\.btn-sm\s*\{[^}]*border-color:\s*var\(--control-border\);/,
    /\.text-input\s*\{[^}]*border:\s*1px solid var\(--control-border\);/,
    /\.search-box\s+input\s*\{[^}]*border:\s*1px solid var\(--control-border\);/,
    /\.filter-group\s*\{[^}]*border:\s*1px solid var\(--control-border\);/,
    /\.pack-source\s*\{[^}]*border-color:\s*var\(--control-border\);/,
    /\.app-installed-btn\s*\{[^}]*border-color:\s*var\(--control-border\);/,
  ];
  for (const pattern of controlSelectors) {
    assert.match(
      css,
      pattern,
      `Expected interactive control border to use var(--control-border): ${pattern}`,
    );
  }
});

test(".channel-toggle allows unclipped outer focus outline on .channel-btn with >= 3:1 contrast", () => {
  const toggleRule = css.match(/\.channel-toggle\s*\{([^}]*)\}/);
  assert.ok(toggleRule, ".channel-toggle rule should exist");
  assert.doesNotMatch(toggleRule[1], /overflow:\s*hidden/);

  const firstBtn = css.match(/\.channel-btn:first-child\s*\{([^}]*)\}/);
  const lastBtn = css.match(/\.channel-btn:last-child\s*\{([^}]*)\}/);
  assert.ok(firstBtn, ".channel-btn:first-child rule should exist");
  assert.ok(lastBtn, ".channel-btn:last-child rule should exist");
  assert.match(firstBtn[1], /border-(?:top-left-|bottom-left-)?radius:/);
  assert.match(lastBtn[1], /border-(?:top-right-|bottom-right-)?radius:/);

  const focusRule = css.match(/\.channel-btn:focus-visible\s*\{([^}]*)\}/);
  assert.ok(focusRule, ".channel-btn:focus-visible rule should exist");
  assert.match(focusRule[1], /outline:\s*2px solid var\(--accent\);/);
  assert.match(focusRule[1], /outline-offset:\s*2px;/);
  assert.match(focusRule[1], /position:\s*relative;/);
  assert.match(focusRule[1], /z-index:\s*1;/);

  const light = extractVars(css.match(/^:root\s*\{([^}]*)\}/m)[1]);
  const dark = extractVars(
    css.match(/@media\s*\(prefers-color-scheme:\s*dark\)\s*\{\s*:root\s*\{([^}]*)\}/)[1],
  );
  assert.ok(contrastRatio(light["--accent"], light["--surface"]) >= 3);
  assert.ok(contrastRatio(dark["--accent"], dark["--surface"]) >= 3);
});

test(".pack-dot provides a 24x24px target with high-contrast ::after indicator and focus outline", () => {
  const dotsRule = css.match(/\.pack-dots\s*\{([^}]*)\}/);
  assert.ok(dotsRule, ".pack-dots rule should exist");
  assert.match(dotsRule[1], /gap:\s*0;/);

  const dotRule = css.match(/\.pack-dot\s*\{([^}]*)\}/);
  assert.ok(dotRule, ".pack-dot rule should exist");
  assert.match(dotRule[1], /width:\s*24px;/);
  assert.match(dotRule[1], /height:\s*24px;/);
  assert.match(dotRule[1], /background:\s*transparent;/);
  assert.match(dotRule[1], /display:\s*inline-flex;/);
  assert.match(dotRule[1], /align-items:\s*center;/);
  assert.match(dotRule[1], /justify-content:\s*center;/);

  const afterRule = css.match(/\.pack-dot::after\s*\{([^}]*)\}/);
  assert.ok(afterRule, ".pack-dot::after rule should exist");
  assert.match(afterRule[1], /width:\s*8px;/);
  assert.match(afterRule[1], /height:\s*8px;/);
  assert.match(afterRule[1], /border-radius:\s*50%;/);
  const rgbaMatch = afterRule[1].match(
    /background:\s*rgba\(\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*,\s*([0-9.]+)\s*\);/,
  );
  assert.ok(rgbaMatch, ".pack-dot::after should define rgba() inactive fill");
  const fgRgb = [Number(rgbaMatch[1]), Number(rgbaMatch[2]), Number(rgbaMatch[3])];
  const alpha = Number(rgbaMatch[4]);

  const light = extractVars(css.match(/^:root\s*\{([^}]*)\}/m)[1]);
  const dark = extractVars(
    css.match(/@media\s*\(prefers-color-scheme:\s*dark\)\s*\{\s*:root\s*\{([^}]*)\}/)[1],
  );
  const lightLcd = parseHex(light["--lcd"]);
  const darkLcd = parseHex(dark["--lcd"]);
  assert.ok(
    contrastRatioRgb(compositeOver(fgRgb, alpha, lightLcd), lightLcd) >= 3,
    "Inactive .pack-dot::after should achieve >= 3:1 contrast on light --lcd",
  );
  assert.ok(
    contrastRatioRgb(compositeOver(fgRgb, alpha, darkLcd), darkLcd) >= 3,
    "Inactive .pack-dot::after should achieve >= 3:1 contrast on dark --lcd",
  );

  const activeAfterRule = css.match(/\.pack-dot\.active::after\s*\{([^}]*)\}/);
  assert.ok(activeAfterRule, ".pack-dot.active::after rule should exist");
  assert.match(activeAfterRule[1], /background:\s*#111111;/);

  const focusRule = css.match(/\.pack-dot:focus-visible\s*\{([^}]*)\}/);
  assert.ok(focusRule, ".pack-dot:focus-visible rule should exist");
  assert.match(focusRule[1], /outline:\s*2px solid var\(--lcd-focus\);/);
  assert.match(focusRule[1], /outline-offset:\s*2px;/);
});

test(".crumb-btn maintains at least 24px target height for wrapped breadcrumbs", () => {
  const crumbRule = css.match(/\.crumb-btn\s*\{([^}]*)\}/);
  assert.ok(crumbRule, ".crumb-btn rule should exist");
  assert.match(crumbRule[1], /display:\s*inline-flex;/);
  assert.match(crumbRule[1], /align-items:\s*center;/);
  assert.match(crumbRule[1], /min-height:\s*24px;/);
  assert.match(crumbRule[1], /padding:\s*2px 4px;/);
});

test("VGM scale group and screen wrap do not clip focus outlines", () => {
  const scaleGroupRule = css.match(/\.vgm-scale-group\s*\{([^}]*)\}/);
  assert.ok(scaleGroupRule, ".vgm-scale-group rule should exist");
  assert.doesNotMatch(
    scaleGroupRule[1],
    /overflow:\s*hidden/,
    ".vgm-scale-group must not clip focus rings",
  );

  const firstScaleBtn = css.match(/\.scale-btn:first-child\s*\{([^}]*)\}/);
  const lastScaleBtn = css.match(/\.scale-btn:last-child\s*\{([^}]*)\}/);
  assert.ok(firstScaleBtn, ".scale-btn:first-child rule should exist");
  assert.ok(lastScaleBtn, ".scale-btn:last-child rule should exist");
  assert.match(firstScaleBtn[1], /border-radius:/);
  assert.match(lastScaleBtn[1], /border-radius:/);

  const scaleFocusRule = css.match(/\.scale-btn:focus-visible\s*\{([^}]*)\}/);
  assert.ok(scaleFocusRule, ".scale-btn:focus-visible positioning rule should exist");
  assert.match(scaleFocusRule[1], /position:\s*relative;/);
  assert.match(scaleFocusRule[1], /z-index:\s*1;/);

  const screenWrapRule = css.match(/\.vgm-screen-wrap\s*\{([^}]*)\}/);
  assert.ok(screenWrapRule, ".vgm-screen-wrap rule should exist");
  assert.match(screenWrapRule[1], /overflow:\s*visible;/);
  assert.doesNotMatch(screenWrapRule[1], /overflow:\s*hidden/);
});

test("#vgm-canvas:focus-visible meets WCAG 2.2 SC 1.4.11 (>= 3:1) in light, dark, and fullscreen modes", () => {
  const lightMatch = css.match(/^:root\s*\{([^}]*)\}/m);
  const darkMatch = css.match(
    /@media\s*\(prefers-color-scheme:\s*dark\)\s*\{\s*:root\s*\{([^}]*)\}/,
  );
  assert.ok(lightMatch && darkMatch, "Light and dark :root blocks should exist");

  const light = extractVars(lightMatch[1]);
  const dark = extractVars(darkMatch[1]);

  const canvasFocusRule = css.match(/(?:^|\n)#vgm-canvas:focus-visible\s*\{([^}]*)\}/);
  assert.ok(canvasFocusRule, "#vgm-canvas:focus-visible rule should exist");
  assert.match(canvasFocusRule[1], /outline:\s*2px solid var\(--lcd-focus\);/);
  assert.match(canvasFocusRule[1], /outline-offset:\s*2px;/);

  const outlineColor = light["--lcd-focus"];
  assert.ok(outlineColor, "--lcd-focus token should be defined in :root");
  assert.ok(
    contrastRatio(outlineColor, light["--lcd"]) >= 3,
    `Expected --lcd-focus (${outlineColor}) on light --lcd (${light["--lcd"]}) >= 3:1`,
  );
  assert.ok(
    contrastRatio(outlineColor, dark["--lcd"]) >= 3,
    `Expected --lcd-focus (${outlineColor}) on dark --lcd (${dark["--lcd"]}) >= 3:1`,
  );

  const fsBezelRule = css.match(/\.vgm-bezel:fullscreen\s*\{([^}]*)\}/);
  const fsCanvasFocusRule = css.match(
    /\.vgm-bezel:fullscreen\s+#vgm-canvas:focus-visible\s*\{([^}]*)\}/,
  );
  assert.ok(fsBezelRule, ".vgm-bezel:fullscreen rule should exist");
  assert.ok(fsCanvasFocusRule, ".vgm-bezel:fullscreen #vgm-canvas:focus-visible rule should exist");

  const fsBgMatch = fsBezelRule[1].match(/background:\s*(#[0-9a-f]{6});/i);
  const fsOutlineMatch = fsCanvasFocusRule[1].match(/outline:\s*2px solid (#[0-9a-f]{6});/i);
  assert.ok(
    fsBgMatch && fsOutlineMatch,
    "Fullscreen bezel background and focus outline colors should be explicit hex",
  );
  assert.match(
    fsCanvasFocusRule[1],
    /outline-offset:\s*-\d+px;/,
    "Fullscreen canvas focus ring should be inset",
  );
  assert.ok(
    contrastRatio(fsOutlineMatch[1], fsBgMatch[1]) >= 3,
    `Expected ${fsOutlineMatch[1]} on fullscreen background (${fsBgMatch[1]}) >= 3:1`,
  );
});

test("semantic --danger-border and --danger tokens meet WCAG contrast in both themes", () => {
  const lightMatch = css.match(/^:root\s*\{([^}]*)\}/m);
  const darkMatch = css.match(
    /@media\s*\(prefers-color-scheme:\s*dark\)\s*\{\s*:root\s*\{([^}]*)\}/,
  );
  assert.ok(lightMatch, "Light :root block should exist");
  assert.ok(darkMatch, "Dark :root block should exist");

  const light = extractVars(lightMatch[1]);
  const dark = extractVars(darkMatch[1]);

  assert.equal(light["--danger"], "#b3261e");
  assert.equal(light["--danger-border"], "#c94c45");
  assert.equal(light["--danger-hover-bg"], "rgba(179, 38, 30, 0.06)");

  assert.equal(dark["--danger"], "#ff8a80");
  assert.equal(dark["--danger-border"], "#cc5e56");
  assert.equal(dark["--danger-hover-bg"], "rgba(255, 138, 128, 0.1)");

  assert.ok(
    contrastRatio(light["--danger-border"], light["--surface"]) >= 3,
    `Expected light --danger-border (${light["--danger-border"]}) on --surface (${light["--surface"]}) >= 3:1`,
  );
  assert.ok(
    contrastRatio(light["--danger-border"], light["--bg"]) >= 3,
    `Expected light --danger-border (${light["--danger-border"]}) on --bg (${light["--bg"]}) >= 3:1`,
  );
  assert.ok(
    contrastRatio(dark["--danger-border"], dark["--surface"]) >= 3,
    `Expected dark --danger-border (${dark["--danger-border"]}) on --surface (${dark["--surface"]}) >= 3:1`,
  );
  assert.ok(
    contrastRatio(dark["--danger-border"], dark["--bg"]) >= 3,
    `Expected dark --danger-border (${dark["--danger-border"]}) on --bg (${dark["--bg"]}) >= 3:1`,
  );

  assert.ok(
    contrastRatio(light["--danger"], light["--surface"]) >= 4.5,
    `Expected light --danger (${light["--danger"]}) on --surface (${light["--surface"]}) >= 4.5:1`,
  );
  assert.ok(
    contrastRatio(light["--danger"], light["--bg"]) >= 4.5,
    `Expected light --danger (${light["--danger"]}) on --bg (${light["--bg"]}) >= 4.5:1`,
  );
  assert.ok(
    contrastRatio(dark["--danger"], dark["--surface"]) >= 4.5,
    `Expected dark --danger (${dark["--danger"]}) on --surface (${dark["--surface"]}) >= 4.5:1`,
  );
  assert.ok(
    contrastRatio(dark["--danger"], dark["--bg"]) >= 4.5,
    `Expected dark --danger (${dark["--danger"]}) on --bg (${dark["--bg"]}) >= 4.5:1`,
  );

  const dangerBtnRule = css.match(/\.explorer-actions\s+\.btn-sm\.btn-danger\s*\{([^}]*)\}/);
  const dangerBtnHoverRule = css.match(
    /\.explorer-actions\s+\.btn-sm\.btn-danger:hover:not\(:disabled\)\s*\{([^}]*)\}/,
  );
  const statusBadRule = css.match(/\.status\.bad\s*\{([^}]*)\}/);
  assert.ok(dangerBtnRule, ".explorer-actions .btn-sm.btn-danger rule should exist");
  assert.ok(
    dangerBtnHoverRule,
    ".explorer-actions .btn-sm.btn-danger:hover:not(:disabled) rule should exist",
  );
  assert.ok(statusBadRule, ".status.bad rule should exist");

  assert.match(dangerBtnRule[1], /color:\s*var\(--danger\);/);
  assert.match(dangerBtnRule[1], /border-color:\s*var\(--danger-border\);/);
  assert.match(dangerBtnHoverRule[1], /border-color:\s*var\(--danger\);/);
  assert.match(dangerBtnHoverRule[1], /background:\s*var\(--danger-hover-bg\);/);
  assert.match(statusBadRule[1], /color:\s*var\(--danger\);/);
});

test("shared --lcd-focus token meets WCAG 2.2 SC 1.4.11 (>= 3:1) against --lcd in both themes", () => {
  const lightMatch = css.match(/^:root\s*\{([^}]*)\}/m);
  const darkMatch = css.match(
    /@media\s*\(prefers-color-scheme:\s*dark\)\s*\{\s*:root\s*\{([^}]*)\}/,
  );
  assert.ok(lightMatch, "Light :root block should exist");
  assert.ok(darkMatch, "Dark :root block should exist");

  const light = extractVars(lightMatch[1]);
  const dark = extractVars(darkMatch[1]);

  assert.equal(light["--lcd-focus"], "#1d4ed8");
  assert.equal(
    dark["--lcd-focus"],
    undefined,
    "--lcd-focus should stay constant across themes on always-light --lcd",
  );

  assert.ok(
    contrastRatio(light["--lcd-focus"], light["--lcd"]) >= 3,
    `Expected --lcd-focus (${light["--lcd-focus"]}) on light --lcd (${light["--lcd"]}) >= 3:1`,
  );
  assert.ok(
    contrastRatio(light["--lcd-focus"], dark["--lcd"]) >= 3,
    `Expected --lcd-focus (${light["--lcd-focus"]}) on dark --lcd (${dark["--lcd"]}) >= 3:1`,
  );
});

test(".category-count inherits full-opacity semantic tokens and meets WCAG 2.2 SC 1.4.3 (>= 4.5:1) in both themes", () => {
  const lightMatch = css.match(/^:root\s*\{([^}]*)\}/m);
  const darkMatch = css.match(
    /@media\s*\(prefers-color-scheme:\s*dark\)\s*\{\s*:root\s*\{([^}]*)\}/,
  );
  assert.ok(lightMatch, "Light :root block should exist");
  assert.ok(darkMatch, "Dark :root block should exist");

  const light = extractVars(lightMatch[1]);
  const dark = extractVars(darkMatch[1]);

  const countRule = css.match(/\.category-count\s*\{([^}]*)\}/);
  assert.ok(countRule, ".category-count rule should exist");
  assert.match(countRule[1], /font-size:\s*11px;/);
  assert.doesNotMatch(
    countRule[1],
    /\bopacity\s*:/i,
    ".category-count must not apply opacity dimming that reduces contrast below WCAG AA",
  );
  assert.match(css, /\.category-count:empty\s*\{\s*display:\s*none;\s*\}/);

  const btnRule = css.match(/\.category-btn,\s*\.status-filter-btn\s*\{([^}]*)\}/);
  const hoverRule = css.match(/\.category-btn:hover,\s*\.status-filter-btn:hover\s*\{([^}]*)\}/);
  const activeRule = css.match(
    /\.category-btn\.active,\s*\.status-filter-btn\.active\s*\{([^}]*)\}/,
  );
  assert.ok(btnRule, ".category-btn base rule should exist");
  assert.ok(hoverRule, ".category-btn:hover rule should exist");
  assert.ok(activeRule, ".category-btn.active rule should exist");

  assert.match(btnRule[1], /background:\s*var\(--surface\);/);
  assert.match(btnRule[1], /color:\s*var\(--muted\);/);
  assert.match(hoverRule[1], /color:\s*var\(--ink\);/);
  assert.match(activeRule[1], /background:\s*var\(--ink\);/);
  assert.match(activeRule[1], /color:\s*var\(--bg\);/);

  for (const [themeName, vars] of [
    ["light", light],
    ["dark", dark],
  ]) {
    const unselected = contrastRatio(vars["--muted"], vars["--surface"]);
    const hover = contrastRatio(vars["--ink"], vars["--surface"]);
    const active = contrastRatio(vars["--bg"], vars["--ink"]);

    assert.ok(
      unselected >= 4.5,
      `Expected ${themeName} unselected .category-count (${vars["--muted"]} on ${vars["--surface"]}) >= 4.5:1, got ${unselected.toFixed(2)}:1`,
    );
    assert.ok(
      hover >= 4.5,
      `Expected ${themeName} hover .category-count (${vars["--ink"]} on ${vars["--surface"]}) >= 4.5:1, got ${hover.toFixed(2)}:1`,
    );
    assert.ok(
      active >= 4.5,
      `Expected ${themeName} active .category-count (${vars["--bg"]} on ${vars["--ink"]}) >= 4.5:1, got ${active.toFixed(2)}:1`,
    );
  }
});

test(".overlay start button overrides button.btn.primary and meets WCAG fill, text, and focus contrast", () => {
  const canvasRule = css.match(/\.flipper-screen\s+canvas\s*\{([^}]*)\}/);
  const overlayRule = css.match(/(?:^|\n)\.overlay\s*\{([^}]*)\}/);
  const disabledRule = css.match(
    /button\.btn:disabled,\s*button\.btn\[aria-disabled="true"\]\s*\{([^}]*)\}/,
  );
  assert.ok(canvasRule, ".flipper-screen canvas rule should exist");
  assert.ok(overlayRule, ".overlay rule should exist");
  assert.ok(disabledRule, 'button.btn[aria-disabled="true"] rule should exist');

  const canvasBgMatch = canvasRule[1].match(/background:\s*(#[0-9a-f]{6});/i);
  const overlayBgMatch = overlayRule[1].match(
    /background:\s*rgba\(\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*,\s*([0-9.]+)\s*\);/i,
  );
  const disabledOpacityMatch = disabledRule[1].match(/opacity:\s*([0-9.]+);/);
  assert.ok(canvasBgMatch, ".flipper-screen canvas should define an explicit hex background");
  assert.ok(overlayBgMatch, ".overlay should define an rgba() background");
  assert.ok(disabledOpacityMatch, 'button.btn[aria-disabled="true"] should define opacity');

  const canvasRgb = parseHex(canvasBgMatch[1]);
  const overlayRgb = [
    Number(overlayBgMatch[1]),
    Number(overlayBgMatch[2]),
    Number(overlayBgMatch[3]),
  ];
  const overlayAlpha = Number(overlayBgMatch[4]);
  const compositedOverlayRgb = compositeOver(overlayRgb, overlayAlpha, canvasRgb);

  const btnRule = css.match(/\.overlay\s+\.btn,\s*\.overlay\s+button\.btn\.primary\s*\{([^}]*)\}/);
  assert.ok(
    btnRule,
    ".overlay .btn, .overlay button.btn.primary rule should exist to beat button.btn.primary (0,2,1) specificity",
  );
  const fillMatch = btnRule[1].match(/background:\s*(#[0-9a-f]{6});/i);
  const textMatch = btnRule[1].match(/color:\s*(#[0-9a-f]{6});/i);
  const borderMatch = btnRule[1].match(/border-color:\s*(#[0-9a-f]{6});/i);
  assert.ok(
    fillMatch && textMatch && borderMatch,
    ".overlay button rule should define explicit hex fill, text, and border",
  );

  const fillContrast = contrastRatioRgb(parseHex(fillMatch[1]), compositedOverlayRgb);
  assert.ok(
    fillContrast >= 3,
    `Expected .overlay button fill (${fillMatch[1]}) against composited overlay >= 3:1, got ${fillContrast.toFixed(2)}:1`,
  );

  const textContrast = contrastRatio(textMatch[1], fillMatch[1]);
  assert.ok(
    textContrast >= 4.5,
    `Expected .overlay button text (${textMatch[1]}) on fill (${fillMatch[1]}) >= 4.5:1, got ${textContrast.toFixed(2)}:1`,
  );

  const focusRule = css.match(/\.overlay\s+\.btn:focus-visible\s*\{([^}]*)\}/);
  assert.ok(focusRule, ".overlay .btn:focus-visible rule should exist");
  const outlineMatch = focusRule[1].match(/outline:\s*(\d+)px\s+solid\s+(#[0-9a-f]{6});/i);
  assert.ok(
    outlineMatch,
    ".overlay .btn:focus-visible should define an explicit solid hex outline",
  );
  assert.ok(
    Number(outlineMatch[1]) >= 2,
    `Expected focus outline width >= 2px, got ${outlineMatch[1]}px`,
  );
  assert.match(focusRule[1], /outline-offset:\s*3px;/);

  const outlineRgb = parseHex(outlineMatch[2]);
  const activeFocusContrast = contrastRatioRgb(outlineRgb, compositedOverlayRgb);
  assert.ok(
    activeFocusContrast >= 3,
    `Expected active .overlay .btn:focus-visible (${outlineMatch[2]}) against composited overlay >= 3:1, got ${activeFocusContrast.toFixed(2)}:1`,
  );

  const disabledOpacity = Number(disabledOpacityMatch[1]);
  const disabledOutlineRgb = compositeOver(outlineRgb, disabledOpacity, compositedOverlayRgb);
  const disabledFocusContrast = contrastRatioRgb(disabledOutlineRgb, compositedOverlayRgb);
  assert.ok(
    disabledFocusContrast >= 3,
    `Expected aria-disabled .overlay .btn:focus-visible (${outlineMatch[2]} at opacity ${disabledOpacity}) against composited overlay >= 3:1, got ${disabledFocusContrast.toFixed(2)}:1`,
  );
});

test("centralized @media (forced-colors: active) styles progress bars, indicator dots, pressed descendants, and focus outlines with system colors", () => {
  const forcedBlocks = [
    ...css.matchAll(/@media\s*\(forced-colors:\s*active\)\s*\{([\s\S]*?)\n\}/g),
  ].map((m) => m[1]);
  assert.ok(forcedBlocks.length >= 2, "Expected centralized @media (forced-colors: active) block");
  const block = forcedBlocks[1];

  // No hard-coded hex or rgb/rgba values inside forced-colors rules.
  assert.doesNotMatch(
    block,
    /#[0-9a-f]{3,8}\b/i,
    "forced-colors rules must not use hard-coded hex colors",
  );
  assert.doesNotMatch(
    block,
    /\brgba?\s*\(/i,
    "forced-colors rules must not use hard-coded rgb/rgba colors",
  );

  // Progress bar tracks and fills (.progress and .pack-progress).
  const trackRule = block.match(/\.progress\s+\.bar,\s*\.pack-progress\s+\.bar\s*\{([^}]*)\}/);
  assert.ok(trackRule, "forced-colors should style .progress .bar and .pack-progress .bar tracks");
  assert.match(trackRule[1], /background-color:\s*Canvas;/);
  assert.match(trackRule[1], /border(?:-color)?:\s*(?:[^;]*\b)?(?:ButtonBorder|CanvasText);/);

  const fillRule = block.match(
    /\.progress\s+\.bar\s+span,\s*\.pack-progress\s+\.bar\s+span\s*\{([^}]*)\}/,
  );
  assert.ok(
    fillRule,
    "forced-colors should style .progress .bar span and .pack-progress .bar span fills",
  );
  assert.match(fillRule[1], /forced-color-adjust:\s*none;/);
  assert.match(fillRule[1], /background-color:\s*(?:Highlight|SelectedItem);/);

  // Asset pack slide dots.
  const dotRule = block.match(/\.pack-dot::after\s*\{([^}]*)\}/);
  assert.ok(dotRule, "forced-colors should style inactive .pack-dot::after");
  assert.match(dotRule[1], /border:\s*1px solid ButtonText;/);
  assert.match(dotRule[1], /background-color:\s*Canvas;/);

  const activeDotRule = block.match(/\.pack-dot\.active::after\s*\{([^}]*)\}/);
  assert.ok(activeDotRule, "forced-colors should style active .pack-dot.active::after");
  assert.match(activeDotRule[1], /forced-color-adjust:\s*none;/);
  assert.match(activeDotRule[1], /background-color:\s*SelectedItem;/);
  assert.match(activeDotRule[1], /border-color:\s*SelectedItem;/);

  // Waveform polarity tooltip dots.
  const waveDotRule = block.match(/\.waveform-tooltip-dot\s*\{([^}]*)\}/);
  assert.ok(waveDotRule, "forced-colors should style .waveform-tooltip-dot");
  assert.match(waveDotRule[1], /border:\s*1px solid CanvasText;/);

  const waveHighRule = block.match(/\.waveform-tooltip-dot\.is-high\s*\{([^}]*)\}/);
  assert.ok(waveHighRule, "forced-colors should style .waveform-tooltip-dot.is-high");
  assert.match(waveHighRule[1], /forced-color-adjust:\s*none;/);
  assert.match(waveHighRule[1], /background-color:\s*Highlight;/);

  const waveLowRule = block.match(/\.waveform-tooltip-dot\.is-low\s*\{([^}]*)\}/);
  assert.ok(waveLowRule, "forced-colors should style .waveform-tooltip-dot.is-low");
  assert.match(waveLowRule[1], /background-color:\s*Canvas;/);
  assert.match(waveLowRule[1], /border:\s*2px solid CanvasText;/);

  // Pressed toggle button text descendants (preserving <canvas> rendering).
  const pressedDescRule = block.match(
    /button\[aria-pressed="true"\]\s+\*:not\(canvas\)[^\{]*\{([^}]*)\}/,
  );
  assert.ok(
    pressedDescRule,
    'forced-colors should propagate SelectedItemText to button[aria-pressed="true"] *:not(canvas)',
  );
  assert.match(pressedDescRule[1], /color:\s*SelectedItemText\s*!important;/);
  assert.doesNotMatch(
    pressedDescRule[1],
    /background/i,
    "descendant rule must not override child backgrounds",
  );

  // Visible focus outlines on pressed controls and pack dots.
  const focusRule = block.match(
    /button\[aria-pressed\]:focus-visible[\s\S]*?\.pack-dot:focus-visible\s*\{([^}]*)\}/,
  );
  assert.ok(
    focusRule,
    "forced-colors should preserve Highlight focus outline on button[aria-pressed] and .pack-dot",
  );
  assert.match(focusRule[1], /outline:\s*2px solid Highlight\s*!important;/);
  assert.match(focusRule[1], /outline-offset:\s*2px\s*!important;/);

  // Paint canvases preserve --lcd background against #111111 ink pixels.
  const paintCanvasRule = block.match(
    /#paint-canvas,\s*\.paint-dither-bezel\s+canvas\s*\{([^}]*)\}/,
  );
  assert.ok(
    paintCanvasRule,
    "forced-colors should opt #paint-canvas and .paint-dither-bezel canvas out of forced color overrides",
  );
  assert.match(paintCanvasRule[1], /forced-color-adjust:\s*none;/);

  // Paint bezels keep visible CanvasText borders against Canvas.
  const paintBezelRule = block.match(/\.paint-bezel,\s*\.paint-dither-bezel\s*\{([^}]*)\}/);
  assert.ok(
    paintBezelRule,
    "forced-colors should style .paint-bezel and .paint-dither-bezel with CanvasText borders",
  );
  assert.match(paintBezelRule[1], /border:\s*1px solid CanvasText;/);

  // Paint canvas keyboard focus outline uses Highlight system color.
  const paintFocusRule = block.match(/#paint-canvas:focus-visible\s*\{([^}]*)\}/);
  assert.ok(
    paintFocusRule,
    "forced-colors should preserve Highlight focus outline on #paint-canvas:focus-visible",
  );
  assert.match(paintFocusRule[1], /outline:\s*2px solid Highlight(?:\s*!important)?;/);
  assert.match(paintFocusRule[1], /outline-offset:\s*3px(?:\s*!important)?;/);

  // Live screen container, modal screen, overlay, and bezel focus ring.
  const lcdBezelFocusRule = block.match(/\.lcd-bezel:focus-visible\s*\{([^}]*)\}/);
  assert.ok(
    lcdBezelFocusRule,
    "forced-colors should preserve Highlight focus outline on .lcd-bezel:focus-visible",
  );
  assert.match(lcdBezelFocusRule[1], /outline:\s*2px solid Highlight;/);
  assert.match(lcdBezelFocusRule[1], /outline-offset:\s*2px;/);

  const lcdScreenRule = block.match(
    /\.lcd-screen,\s*\.lcd-screen\[data-lcd-theme\],\s*\.lcd-screen\.live-modal-screen\s*\{([^}]*)\}/,
  );
  assert.ok(
    lcdScreenRule,
    "forced-colors should style .lcd-screen, .lcd-screen[data-lcd-theme], and .lcd-screen.live-modal-screen",
  );
  assert.match(lcdScreenRule[1], /background-color:\s*Canvas;/);
  assert.match(lcdScreenRule[1], /border-color:\s*CanvasText;/);

  const lcdOverlayRule = block.match(/\.lcd-overlay\s*\{([^}]*)\}/);
  assert.ok(lcdOverlayRule, "forced-colors should style .lcd-overlay with system colors");
  assert.match(lcdOverlayRule[1], /background-color:\s*Canvas;/);
  assert.match(lcdOverlayRule[1], /color:\s*CanvasText;/);
});

function parseRgba(value) {
  const m = /^rgba\(\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*,\s*([0-9.]+)\s*\)$/i.exec(value.trim());
  assert.ok(m, `Expected rgba() color, got: ${value}`);
  return {
    rgb: [Number(m[1]), Number(m[2]), Number(m[3])],
    alpha: Number(m[4]),
  };
}

test("--wave-marker and --wave-overlay-divider meet WCAG 2.2 SC 1.4.11 (>= 3:1) across light, dark, and forced-colors modes", () => {
  const lightMatch = css.match(/^:root\s*\{([^}]*)\}/m);
  const darkMatch = css.match(
    /@media\s*\(prefers-color-scheme:\s*dark\)\s*\{\s*:root\s*\{([^}]*)\}/,
  );
  assert.ok(lightMatch, "Light :root block should exist");
  assert.ok(darkMatch, "Dark :root block should exist");

  const light = extractVars(lightMatch[1]);
  const dark = extractVars(darkMatch[1]);

  assert.equal(light["--wave-marker"], "rgba(20, 20, 19, 0.55)");
  assert.equal(light["--wave-overlay-divider"], "rgba(29, 78, 216, 0.72)");
  assert.equal(dark["--wave-marker"], "rgba(242, 242, 238, 0.55)");
  assert.equal(dark["--wave-overlay-divider"], "rgba(111, 155, 255, 0.7)");

  for (const [themeName, vars] of [
    ["light", light],
    ["dark", dark],
  ]) {
    const waveBg = parseHex(vars["--wave-bg"]);
    const overlayGap = parseRgba(vars["--wave-overlay-gap"]);
    const overlayBitBg = parseRgba(vars["--wave-overlay-bit-bg"]);

    const surfaces = [
      ["--wave-bg", waveBg],
      ["--wave-overlay-gap", compositeOver(overlayGap.rgb, overlayGap.alpha, waveBg)],
      ["--wave-overlay-bit-bg", compositeOver(overlayBitBg.rgb, overlayBitBg.alpha, waveBg)],
    ];
    if (themeName === "light") {
      surfaces.push(["#ffffff", parseHex("#ffffff")]);
    }

    for (const token of ["--wave-marker", "--wave-overlay-divider"]) {
      const stroke = parseRgba(vars[token]);
      for (const [surfaceName, bgRgb] of surfaces) {
        const composited = compositeOver(stroke.rgb, stroke.alpha, bgRgb);
        const ratio = contrastRatioRgb(composited, bgRgb);
        assert.ok(
          ratio >= 3,
          `Expected ${themeName} ${token} (${vars[token]}) on ${surfaceName} >= 3:1, got ${ratio.toFixed(2)}:1`,
        );
      }
    }
  }

  const forcedBlocks = [
    ...css.matchAll(/@media\s*\(forced-colors:\s*active\)\s*\{([\s\S]*?)\n\}/g),
  ].map((m) => m[1]);
  assert.ok(forcedBlocks.length >= 2, "Expected centralized @media (forced-colors: active) block");
  const forcedRoot = forcedBlocks[1].match(/:root\s*\{([^}]*)\}/);
  assert.ok(
    forcedRoot,
    "Centralized @media (forced-colors: active) should define a :root override",
  );
  const forcedVars = extractVars(forcedRoot[1]);
  assert.equal(forcedVars["--wave-marker"], "CanvasText");
  assert.equal(forcedVars["--wave-overlay-divider"], "Highlight");
});

test(".release .release-actions .release-github-link inherits --control-border and hover --ink from .btn:not(.primary)", () => {
  const secondaryBtnRule = css.match(
    /\.release\s+\.release-actions\s+\.btn:not\(\.primary\)\s*\{([^}]*)\}/,
  );
  const secondaryBtnHoverRule = css.match(
    /\.release\s+\.release-actions\s+\.btn:not\(\.primary\):hover\s*\{([^}]*)\}/,
  );
  const githubLinkRule = css.match(
    /\.release\s+\.release-actions\s+\.release-github-link\s*\{([^}]*)\}/,
  );
  const githubLinkHoverRule = css.match(
    /\.release\s+\.release-actions\s+\.release-github-link:hover\s*\{([^}]*)\}/,
  );

  assert.ok(secondaryBtnRule, ".release .release-actions .btn:not(.primary) rule should exist");
  assert.ok(
    secondaryBtnHoverRule,
    ".release .release-actions .btn:not(.primary):hover rule should exist",
  );
  assert.ok(githubLinkRule, ".release .release-actions .release-github-link rule should exist");
  assert.ok(
    githubLinkHoverRule,
    ".release .release-actions .release-github-link:hover rule should exist",
  );

  assert.match(secondaryBtnRule[1], /border-color:\s*var\(--control-border\);/);
  assert.match(secondaryBtnHoverRule[1], /border-color:\s*var\(--ink\);/);

  assert.match(githubLinkRule[1], /color:\s*var\(--muted\);/);
  assert.doesNotMatch(
    githubLinkRule[1],
    /border-color:\s*var\(--line\)/,
    ".release-github-link must not override border-color with low-contrast var(--line)",
  );
  assert.doesNotMatch(
    githubLinkRule[1],
    /border(?:-color)?\s*:/,
    ".release-github-link should inherit border-color from .btn:not(.primary)",
  );

  assert.match(githubLinkHoverRule[1], /color:\s*var\(--ink\);/);
  assert.doesNotMatch(
    githubLinkHoverRule[1],
    /border(?:-color)?\s*:/,
    ".release-github-link:hover should inherit hover border-color from .btn:not(.primary):hover",
  );
});
