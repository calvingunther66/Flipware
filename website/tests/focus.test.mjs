// Unit tests for website/public/js/flipper/focus.js
import { test } from "node:test";
import assert from "node:assert/strict";
import { JSDOM } from "jsdom";
import { transferFocus, captureFocusKey, restoreFocusKey, isFocusable } from "../public/js/flipper/focus.js";

function makeDom(bodyHtml) {
  const dom = new JSDOM(`<!doctype html><html><body>${bodyHtml}</body></html>`, {
    url: "https://flipware-fw.dev/",
  });
  return dom.window.document;
}

test("transferFocus moves focus when activeElement is fromEl or inside fromEl", () => {
  const doc = makeDom(`
    <div id="from-wrap"><button id="from-btn">From</button></div>
    <button id="to-btn">To</button>
    <button id="other-btn">Other</button>
  `);
  const fromWrap = doc.getElementById("from-wrap");
  const fromBtn = doc.getElementById("from-btn");
  const toBtn = doc.getElementById("to-btn");

  // Direct match
  fromBtn.focus();
  assert.equal(doc.activeElement, fromBtn);
  assert.equal(transferFocus(fromBtn, toBtn), true);
  assert.equal(doc.activeElement, toBtn);

  // Descendant match
  fromBtn.focus();
  assert.equal(transferFocus(fromWrap, toBtn), true);
  assert.equal(doc.activeElement, toBtn);
});

test("transferFocus is a no-op when focus is elsewhere or target is hidden/disabled", () => {
  const doc = makeDom(`
    <button id="from-btn">From</button>
    <button id="to-btn">To</button>
    <button id="disabled-btn" disabled>Disabled</button>
    <div hidden><button id="hidden-child">Hidden</button></div>
    <input id="search" type="search">
  `);
  const fromBtn = doc.getElementById("from-btn");
  const toBtn = doc.getElementById("to-btn");
  const disabledBtn = doc.getElementById("disabled-btn");
  const hiddenChild = doc.getElementById("hidden-child");
  const search = doc.getElementById("search");

  // Focus elsewhere
  search.focus();
  assert.equal(transferFocus(fromBtn, toBtn), false);
  assert.equal(doc.activeElement, search);

  // Target disabled
  fromBtn.focus();
  assert.equal(transferFocus(fromBtn, disabledBtn), false);
  assert.equal(doc.activeElement, fromBtn);

  // Target inside hidden ancestor
  assert.equal(transferFocus(fromBtn, hiddenChild), false);
  assert.equal(doc.activeElement, fromBtn);

  // Target hidden directly
  toBtn.hidden = true;
  assert.equal(transferFocus(fromBtn, toBtn), false);
  assert.equal(doc.activeElement, fromBtn);
});

test("captureFocusKey and restoreFocusKey restore matching keys (including special characters) and fall back safely", () => {
  const doc = makeDom(`
    <div id="container">
      <button id="b1" data-focus-key='entry:/ext/my "file" [1].sub:download'>Download</button>
      <button id="b2" data-focus-key="entry:/ext/other.txt:delete" disabled>Delete</button>
    </div>
    <button id="fallback-hidden" hidden>Hidden Fallback</button>
    <button id="fallback-ok">Fallback</button>
    <input id="outside" type="text">
  `);
  const container = doc.getElementById("container");
  const b1 = doc.getElementById("b1");
  const b2 = doc.getElementById("b2");
  const fallbackHidden = doc.getElementById("fallback-hidden");
  const fallbackOk = doc.getElementById("fallback-ok");
  const outside = doc.getElementById("outside");

  // Capture returns null when focus is outside container
  outside.focus();
  assert.equal(captureFocusKey(container), null);

  // Capture returns key with special characters
  b1.focus();
  const key = captureFocusKey(container);
  assert.equal(key, 'entry:/ext/my "file" [1].sub:download');

  // Rebuild container and restore by key
  container.innerHTML = `<button id="b1-new" data-focus-key='entry:/ext/my "file" [1].sub:download'>Download</button>`;
  assert.equal(restoreFocusKey(container, key, fallbackOk), true);
  assert.equal(doc.activeElement, doc.getElementById("b1-new"));

  // Missing key falls back to first visible enabled fallback
  assert.equal(restoreFocusKey(container, "missing-key", [fallbackHidden, b2, fallbackOk]), true);
  assert.equal(doc.activeElement, fallbackOk);

  // Disabled matching key also falls back
  container.innerHTML = `<button data-focus-key="k-disabled" disabled>Disabled</button>`;
  assert.equal(restoreFocusKey(container, "k-disabled", fallbackOk), true);
  assert.equal(doc.activeElement, fallbackOk);
  assert.equal(isFocusable(fallbackHidden), false);
  assert.equal(isFocusable(fallbackOk), true);
});
