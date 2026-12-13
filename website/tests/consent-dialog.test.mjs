// Tests for the shared native <dialog> analytics consent banner and modal across
// all five public pages.
import { test } from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { JSDOM } from "jsdom";

const here = path.dirname(fileURLToPath(import.meta.url));
const publicDir = path.join(here, "../public");
const analyticsScript = fs.readFileSync(path.join(publicDir, "analytics.js"), "utf8");

const PAGES = [
  "index.html",
  "update/index.html",
  "asset-packs/index.html",
  "releases/index.html",
  "docs/index.html",
  "faq/index.html",
];

function installDialogShim(window, dialog) {
  let modal = false;
  const calls = [];
  Object.defineProperty(dialog, "open", {
    configurable: true,
    get() {
      return dialog.hasAttribute("open");
    },
    set(v) {
      if (v) dialog.setAttribute("open", "");
      else dialog.removeAttribute("open");
    },
  });
  dialog.show = function () {
    calls.push("show");
    if (dialog.open) return;
    modal = false;
    dialog.setAttribute("open", "");
    const first = dialog.querySelector("button");
    if (first) first.focus();
  };
  dialog.showModal = function () {
    calls.push("showModal");
    if (dialog.open) {
      throw new window.DOMException("Dialog is already open", "InvalidStateError");
    }
    modal = true;
    dialog.setAttribute("open", "");
    const first = dialog.querySelector("button");
    if (first) first.focus();
  };
  dialog.close = function () {
    calls.push("close");
    if (!dialog.open) return;
    modal = false;
    dialog.removeAttribute("open");
    dialog.dispatchEvent(new window.Event("close"));
  };
  return {
    calls,
    isModal: () => modal,
  };
}

async function loadPage(t, relPath, { storedChoice = null, nativeDialog = true } = {}) {
  const html = fs.readFileSync(path.join(publicDir, relPath), "utf8");
  const dom = new JSDOM(html, {
    url: "https://flipware-fw.dev/" + relPath.replace(/index\.html$/, ""),
    runScripts: "outside-only",
  });
  const { window } = dom;
  t.after(() => window.close());
  window.setInterval = () => 0;

  if (storedChoice !== null) {
    window.localStorage.setItem("flipware-analytics-consent", storedChoice);
  }
  const dialog = window.document.getElementById("consent");
  const shim = nativeDialog ? installDialogShim(window, dialog) : null;
  if (!nativeDialog) {
    dialog.showModal = undefined;
    dialog.show = undefined;
    dialog.close = undefined;
  }

  const ready =
    window.document.readyState === "loading"
      ? new Promise((resolve) => window.document.addEventListener("DOMContentLoaded", resolve, { once: true }))
      : Promise.resolve();

  window.eval(analyticsScript);
  await ready;

  const reopen = window.document.getElementById("consent-open");
  const allowBtn = dialog.querySelector('[data-consent="granted"]');
  const denyBtn = dialog.querySelector('[data-consent="denied"]');
  const closeBtn = dialog.querySelector("[data-consent-close]");

  return { dom, window, dialog, reopen, allowBtn, denyBtn, closeBtn, shim };
}

test("all five pages render native <dialog> and <button id='consent-open'> with Close action", () => {
  for (const page of PAGES) {
    const html = fs.readFileSync(path.join(publicDir, page), "utf8");
    const dom = new JSDOM(html, { url: "https://flipware-fw.dev/" });
    const doc = dom.window.document;

    const trigger = doc.getElementById("consent-open");
    assert.ok(trigger, `${page}: #consent-open exists`);
    assert.equal(trigger.tagName, "BUTTON", `${page}: #consent-open is a <button>`);
    assert.equal(trigger.getAttribute("type"), "button", `${page}: #consent-open has type="button"`);
    assert.ok(trigger.classList.contains("link-btn"), `${page}: #consent-open has link-btn class`);

    const dialog = doc.getElementById("consent");
    assert.ok(dialog, `${page}: #consent exists`);
    assert.equal(dialog.tagName, "DIALOG", `${page}: #consent is a <dialog>`);
    assert.equal(dialog.getAttribute("aria-label"), "Analytics consent", `${page}: aria-label set`);
    assert.equal(dialog.hasAttribute("hidden"), false, `${page}: no hidden attribute on <dialog>`);
    assert.equal(dialog.getAttribute("role"), null, `${page}: redundant role removed from <dialog>`);

    assert.ok(dialog.querySelector('[data-consent="granted"]'), `${page}: Allow button exists`);
    assert.ok(dialog.querySelector('[data-consent="denied"]'), `${page}: No thanks button exists`);
    const closeBtn = dialog.querySelector("[data-consent-close]");
    assert.ok(closeBtn, `${page}: Close button exists`);
    assert.equal(closeBtn.textContent.trim(), "Close", `${page}: Close button text`);
    dom.window.close();
  }
});

test("first visit opens non-modal dialog via show(), preserves initial focus, and dismisses with Escape", async (t) => {
  const { window, dialog, shim } = await loadPage(t, "index.html");
  assert.deepEqual(shim.calls, ["show"]);
  assert.equal(dialog.open, true);
  assert.equal(shim.isModal(), false);
  assert.equal(window.document.activeElement, window.document.body);

  window.document.dispatchEvent(new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true }));
  assert.equal(dialog.open, false);
  assert.equal(window.localStorage.getItem("flipware-analytics-consent"), null);
});

test("Close button dismisses dialog without changing stored consent choice or calling gtag update", async (t) => {
  const { window, dialog, closeBtn } = await loadPage(t, "index.html");
  const updatesBefore = window.dataLayer.filter((args) => args[0] === "consent" && args[1] === "update");
  assert.equal(updatesBefore.length, 0);

  closeBtn.click();
  assert.equal(dialog.open, false);
  assert.equal(window.localStorage.getItem("flipware-analytics-consent"), null);
  const updatesAfter = window.dataLayer.filter((args) => args[0] === "consent" && args[1] === "update");
  assert.equal(updatesAfter.length, 0);
});

test("Allow and No thanks persist choice to localStorage and call gtag consent update", async (t) => {
  const { window, dialog, allowBtn, denyBtn, reopen } = await loadPage(t, "index.html");

  allowBtn.click();
  assert.equal(dialog.open, false);
  assert.equal(window.localStorage.getItem("flipware-analytics-consent"), "granted");
  let updates = window.dataLayer.filter((args) => args[0] === "consent" && args[1] === "update");
  assert.equal(updates.length, 1);
  assert.deepEqual({ ...updates[0][2] }, { analytics_storage: "granted" });

  reopen.click();
  assert.equal(dialog.open, true);
  denyBtn.click();
  assert.equal(dialog.open, false);
  assert.equal(window.localStorage.getItem("flipware-analytics-consent"), "denied");
  updates = window.dataLayer.filter((args) => args[0] === "consent" && args[1] === "update");
  assert.equal(updates.length, 2);
  assert.deepEqual({ ...updates[1][2] }, { analytics_storage: "denied" });
});

test("reopening via #consent-open opens modal via showModal() and restores focus on close and Escape cancel", async (t) => {
  const { window, dialog, reopen, allowBtn, closeBtn, shim } = await loadPage(t, "index.html", {
    storedChoice: "granted",
  });
  assert.equal(dialog.open, false);

  reopen.focus();
  reopen.click();
  assert.equal(dialog.open, true);
  assert.equal(shim.isModal(), true);
  assert.equal(window.document.activeElement, allowBtn);

  closeBtn.click();
  assert.equal(dialog.open, false);
  assert.equal(window.document.activeElement, reopen);

  // Reopen again and simulate native Escape (cancel followed by close)
  reopen.click();
  assert.equal(dialog.open, true);
  assert.equal(window.document.activeElement, allowBtn);
  dialog.dispatchEvent(new window.Event("cancel", { cancelable: true }));
  dialog.close();
  assert.equal(dialog.open, false);
  assert.equal(window.document.activeElement, reopen);
});

test("clicking #consent-open while non-modal banner is already open transitions cleanly to modal without throwing", async (t) => {
  const { window, dialog, reopen, allowBtn, closeBtn, shim } = await loadPage(t, "index.html");
  assert.equal(dialog.open, true);
  assert.equal(shim.isModal(), false);

  reopen.click();
  assert.equal(dialog.open, true);
  assert.equal(shim.isModal(), true);
  assert.equal(window.document.activeElement, allowBtn);

  closeBtn.click();
  assert.equal(dialog.open, false);
  assert.equal(window.document.activeElement, reopen);
});

test("legacy fallback without showModal still opens, closes with Escape, and restores focus", async (t) => {
  const { window, dialog, reopen, allowBtn } = await loadPage(t, "index.html", {
    storedChoice: "denied",
    nativeDialog: false,
  });
  assert.equal(dialog.hasAttribute("open"), false);

  reopen.focus();
  reopen.click();
  assert.equal(dialog.hasAttribute("open"), true);
  assert.equal(dialog.hidden, false);
  assert.equal(window.document.activeElement, allowBtn);

  window.document.dispatchEvent(new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true }));
  assert.equal(dialog.hasAttribute("open"), false);
  assert.equal(dialog.hidden, true);
  assert.equal(window.document.activeElement, reopen);
});
