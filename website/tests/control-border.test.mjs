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
  const darkMatch = css.match(/@media\s*\(prefers-color-scheme:\s*dark\)\s*\{\s*:root\s*\{([^}]*)\}/);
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

test("interactive controls use 1px solid var(--control-border) and define :focus-visible outline", () => {
  const copyRule = css.match(/\.copy\s*\{([^}]*)\}/);
  const formRule = css.match(/select,\s*input\[type="file"\]\s*\{([^}]*)\}/);
  assert.ok(copyRule, ".copy rule should exist");
  assert.ok(formRule, 'select, input[type="file"] rule should exist');

  assert.match(copyRule[1], /border:\s*1px solid var\(--control-border\);/);
  assert.match(formRule[1], /border:\s*1px solid var\(--control-border\);/);

  const focusRule = css.match(
    /\.copy:focus-visible,\s*select:focus-visible,\s*input\[type="file"\]:focus-visible\s*\{([^}]*)\}/
  );
  assert.ok(focusRule, ":focus-visible rule for .copy, select, and input[type=\"file\"] should exist");
  assert.match(focusRule[1], /outline:\s*2px solid var\(--accent\);/);
  assert.match(focusRule[1], /outline-offset:\s*2px;/);
});

test("decorative structural borders keep var(--line)", () => {
  const decorativeSelectors = [
    /section\s*\{[^}]*border-top:\s*1px solid var\(--line\);/,
    /\.cards article\s*\{[^}]*border:\s*1px solid var\(--line\);/,
    /\bpre\s*\{[^}]*border:\s*1px solid var\(--line\);/,
    /footer\s*\{[^}]*border-top:\s*1px solid var\(--line\);/,
    /\.panel\s*\{[^}]*border:\s*1px solid var\(--line\);/,
    /\.release\s*\{[^}]*border(?:-top)?:\s*1px solid var\(--line\);/,
    /th,\s*td\s*\{[^}]*border:\s*1px solid var\(--line\);/,
    /\.faq details\s*\{[^}]*border:\s*1px solid var\(--line\);/,
  ];
  for (const pattern of decorativeSelectors) {
    assert.match(css, pattern, `Expected decorative border rule to keep var(--line): ${pattern}`);
  }
});

test("VGM scale group and screen wrap do not clip focus outlines", () => {
  const scaleGroupRule = css.match(/\.vgm-scale-group\s*\{([^}]*)\}/);
  assert.ok(scaleGroupRule, ".vgm-scale-group rule should exist");
  assert.doesNotMatch(scaleGroupRule[1], /overflow:\s*hidden/, ".vgm-scale-group must not clip focus rings");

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
  const darkMatch = css.match(/@media\s*\(prefers-color-scheme:\s*dark\)\s*\{\s*:root\s*\{([^}]*)\}/);
  assert.ok(lightMatch && darkMatch, "Light and dark :root blocks should exist");

  const light = extractVars(lightMatch[1]);
  const dark = extractVars(darkMatch[1]);

  const canvasFocusRule = css.match(/(?:^|\n)#vgm-canvas:focus-visible\s*\{([^}]*)\}/);
  assert.ok(canvasFocusRule, "#vgm-canvas:focus-visible rule should exist");
  const outlineColorMatch = canvasFocusRule[1].match(/outline:\s*2px solid (#[0-9a-f]{6});/i);
  assert.ok(outlineColorMatch, "#vgm-canvas:focus-visible should define an explicit hex outline color");

  const outlineColor = outlineColorMatch[1];
  assert.ok(
    contrastRatio(outlineColor, light["--lcd"]) >= 3,
    `Expected ${outlineColor} on light --lcd (${light["--lcd"]}) >= 3:1`,
  );
  assert.ok(
    contrastRatio(outlineColor, dark["--lcd"]) >= 3,
    `Expected ${outlineColor} on dark --lcd (${dark["--lcd"]}) >= 3:1`,
  );

  const fsBezelRule = css.match(/\.vgm-bezel:fullscreen\s*\{([^}]*)\}/);
  const fsCanvasFocusRule = css.match(/\.vgm-bezel:fullscreen\s+#vgm-canvas:focus-visible\s*\{([^}]*)\}/);
  assert.ok(fsBezelRule, ".vgm-bezel:fullscreen rule should exist");
  assert.ok(fsCanvasFocusRule, ".vgm-bezel:fullscreen #vgm-canvas:focus-visible rule should exist");

  const fsBgMatch = fsBezelRule[1].match(/background:\s*(#[0-9a-f]{6});/i);
  const fsOutlineMatch = fsCanvasFocusRule[1].match(/outline:\s*2px solid (#[0-9a-f]{6});/i);
  assert.ok(fsBgMatch && fsOutlineMatch, "Fullscreen bezel background and focus outline colors should be explicit hex");
  assert.match(fsCanvasFocusRule[1], /outline-offset:\s*-\d+px;/, "Fullscreen canvas focus ring should be inset");
  assert.ok(
    contrastRatio(fsOutlineMatch[1], fsBgMatch[1]) >= 3,
    `Expected ${fsOutlineMatch[1]} on fullscreen background (${fsBgMatch[1]}) >= 3:1`,
  );
});
