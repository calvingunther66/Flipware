// Unit tests for website/public/js/a11y-announce.js:
// lazy mounting, polite vs assertive routing, debounceMs, throttleMs,
// duplicate suppression, forced re-announcement, and clearAnnouncements.
import { test } from "node:test";
import assert from "node:assert/strict";
import { JSDOM } from "jsdom";

import {
  announcePolite,
  announceAssertive,
  clearAnnouncements,
} from "../public/js/a11y-announce.js";

function setupDom() {
  const dom = new JSDOM("<!doctype html><html><body><main>App</main></body></html>", {
    url: "https://flipware-fw.dev/",
  });
  const { window } = dom;
  Object.assign(globalThis, {
    window,
    document: window.document,
  });
  return {
    window,
    document: window.document,
    polite: () => window.document.getElementById("a11y-announce-polite"),
    assertive: () => window.document.getElementById("a11y-announce-assertive"),
  };
}

const wait = (ms) => new Promise((r) => setTimeout(r, ms));

test("lazily mounts persistent polite and assertive .sr-only regions on first call", () => {
  const { document, polite, assertive } = setupDom();

  assert.equal(polite(), null, "polite region is not mounted before first call");
  assert.equal(assertive(), null, "assertive region is not mounted before first call");

  // clearAnnouncements before mounting is a no-op and does not mount regions.
  clearAnnouncements();
  assert.equal(polite(), null);
  assert.equal(assertive(), null);

  announcePolite("Catalog loaded");

  const p = polite();
  const a = assertive();
  assert.ok(p, "polite region mounted on first call");
  assert.ok(a, "assertive region mounted on first call");
  assert.equal(p.parentNode, document.body);
  assert.equal(a.parentNode, document.body);

  assert.equal(p.className, "sr-only");
  assert.equal(p.getAttribute("role"), "status");
  assert.equal(p.getAttribute("aria-live"), "polite");
  assert.equal(p.getAttribute("aria-atomic"), "true");
  assert.equal(p.hidden, false);
  assert.notEqual(p.style.display, "none");

  assert.equal(a.className, "sr-only");
  assert.equal(a.getAttribute("role"), "alert");
  assert.equal(a.getAttribute("aria-live"), "assertive");
  assert.equal(a.getAttribute("aria-atomic"), "true");
  assert.equal(a.hidden, false);
  assert.notEqual(a.style.display, "none");

  assert.equal(p.textContent, "Catalog loaded");
  assert.equal(a.textContent, "");
});

test("routes polite and assertive announcements independently", () => {
  const { polite, assertive } = setupDom();

  announcePolite("Showing 4 apps");
  announceAssertive("No SD card detected");

  assert.equal(polite().textContent, "Showing 4 apps");
  assert.equal(assertive().textContent, "No SD card detected");
});

test("debounceMs coalesces rapid calls into a single announcement and empty string cancels pending", async () => {
  const { polite } = setupDom();

  announcePolite("Showing 10 apps", { debounceMs: 50 });
  await wait(15);
  announcePolite("Showing 5 apps", { debounceMs: 50 });
  await wait(15);
  announcePolite("Showing 2 apps", { debounceMs: 50 });

  assert.equal(polite().textContent, "", "nothing announced while still debouncing");
  await wait(80);
  assert.equal(polite().textContent, "Showing 2 apps", "only final debounced value announced");

  // Pending debounce cancelled by empty string
  announcePolite("Showing 1 app", { debounceMs: 50 });
  await wait(15);
  announcePolite("");
  await wait(80);
  assert.equal(polite().textContent, "Showing 2 apps", "cancelled debounce did not overwrite");
});

test("throttleMs emits leading update immediately and coalesces rapid updates to trailing edge", async () => {
  const { polite } = setupDom();
  const observed = [];

  announcePolite("Uploading 10%", { throttleMs: 80 });
  observed.push(polite().textContent);
  assert.equal(polite().textContent, "Uploading 10%", "leading edge fires immediately");

  announcePolite("Uploading 30%", { throttleMs: 80 });
  announcePolite("Uploading 60%", { throttleMs: 80 });
  announcePolite("Uploading 100%", { throttleMs: 80 });

  assert.equal(polite().textContent, "Uploading 10%", "rapid updates throttled during window");

  await wait(110);
  observed.push(polite().textContent);
  assert.equal(polite().textContent, "Uploading 100%", "trailing edge emits final update");
  assert.deepEqual(observed, ["Uploading 10%", "Uploading 100%"]);
});

test("suppresses consecutive duplicate messages unless force: true is requested", async () => {
  const { window, polite } = setupDom();

  announcePolite("Connected");
  assert.equal(polite().textContent, "Connected");

  let mutations = 0;
  const observer = new window.MutationObserver(() => {
    mutations++;
  });
  observer.observe(polite(), { childList: true, characterData: true, subtree: true });

  // Duplicate without force should not mutate DOM
  announcePolite("Connected");
  await Promise.resolve();
  assert.equal(mutations, 0, "duplicate message suppressed without DOM mutation");

  // Duplicate with force: true clears synchronously and re-writes on microtask
  announcePolite("Connected", { force: true });
  assert.equal(polite().textContent, "", "force clears text synchronously");
  await Promise.resolve();
  assert.equal(polite().textContent, "Connected", "force restores text on microtask");
  assert.ok(mutations >= 1, "forced re-announcement mutated live region");
  observer.disconnect();
});

test("clearAnnouncements cancels pending timers and clears text while keeping regions mounted", async () => {
  const { document, polite, assertive } = setupDom();

  announcePolite("Initial polite");
  announceAssertive("Initial alert");
  announcePolite("Pending debounced", { debounceMs: 50 });

  clearAnnouncements();

  assert.equal(polite().textContent, "");
  assert.equal(assertive().textContent, "");
  assert.equal(polite().parentNode, document.body, "polite region remains mounted");
  assert.equal(assertive().parentNode, document.body, "assertive region remains mounted");

  await wait(80);
  assert.equal(polite().textContent, "", "pending debounced timer was cancelled");

  // Same message can now be announced again after clearAnnouncements()
  announcePolite("Initial polite");
  assert.equal(polite().textContent, "Initial polite");
});
