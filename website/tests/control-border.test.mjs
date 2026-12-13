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
