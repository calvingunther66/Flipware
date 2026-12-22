// Unit tests for website/public/js/a11y-announce.js:
// eager pre-mounting on module load / DOMContentLoaded, per-element readiness
// tracking, synchronous writes on ready regions, deferred writes on newly
// created body/modal regions, coalescing during readiness, cancellation on
// clearAnnouncements/popAnnouncementHost, debounceMs, throttleMs, duplicate
// suppression, forced re-announcement, and modal host stacking.
import { test } from "node:test";
import assert from "node:assert/strict";
import { JSDOM } from "jsdom";

import {
  announcePolite,
  announceAssertive,
  clearAnnouncements,
  pushAnnouncementHost,
  popAnnouncementHost,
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
    dom,
    window,
    document: window.document,
    polite: () => window.document.getElementById("a11y-announce-polite"),
    assertive: () => window.document.getElementById("a11y-announce-assertive"),
  };
}

const wait = (ms) => new Promise((r) => setTimeout(r, ms));

const waitReady = () => wait(70);

test("eagerly mounts empty polite and assertive .sr-only regions on module init when document.body is ready", async () => {
  const { document, polite, assertive } = setupDom();

  assert.equal(polite(), null, "regions absent before module load");
  assert.equal(assertive(), null, "regions absent before module load");

  const mod = await import(`../public/js/a11y-announce.js?eager-body=${Date.now()}`);

  const p = polite();
  const a = assertive();
  assert.ok(p, "polite region eagerly mounted on module load");
  assert.ok(a, "assertive region eagerly mounted on module load");
  assert.equal(p.parentNode, document.body);
  assert.equal(a.parentNode, document.body);
  assert.equal(p.textContent, "", "pre-mounted polite region starts empty");
  assert.equal(a.textContent, "", "pre-mounted assertive region starts empty");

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

  // After the readiness paint boundary, writes to pre-mounted regions are immediate (zero delay).
  await waitReady();
  mod.announcePolite("Immediate status");
  mod.announceAssertive("Immediate alert");
  assert.equal(p.textContent, "Immediate status", "ready polite region updates synchronously");
  assert.equal(a.textContent, "Immediate alert", "ready assertive region updates synchronously");
});

test("eagerly mounts body regions on DOMContentLoaded when document.body is not yet available", async () => {
  const { window, document, polite, assertive } = setupDom();
  const realBody = document.body;

  let bodyReady = false;
  Object.defineProperty(document, "body", {
    configurable: true,
    get: () => (bodyReady ? realBody : null),
  });

  await import(`../public/js/a11y-announce.js?eager-dcl=${Date.now()}`);
  assert.equal(polite(), null, "polite region waits until DOMContentLoaded when body is null");
  assert.equal(
    assertive(),
    null,
    "assertive region waits until DOMContentLoaded when body is null",
  );

  bodyReady = true;
  document.dispatchEvent(new window.Event("DOMContentLoaded"));

  const p = polite();
  const a = assertive();
  assert.ok(p, "polite region mounted on DOMContentLoaded");
  assert.ok(a, "assertive region mounted on DOMContentLoaded");
  assert.equal(p.textContent, "");
  assert.equal(a.textContent, "");
});

test("defers first write on newly created body regions and coalesces rapid calls during readiness", async () => {
  const { document, polite, assertive } = setupDom();

  // clearAnnouncements before mounting is a no-op and does not mount regions.
  clearAnnouncements();
  assert.equal(polite(), null);
  assert.equal(assertive(), null);

  announcePolite("First status");
  const p = polite();
  const a = assertive();
  assert.ok(p, "polite region mounted on first call in fresh document");
  assert.ok(a, "assertive region mounted on first call in fresh document");
  assert.equal(p.parentNode, document.body);
  assert.equal(a.parentNode, document.body);
  assert.equal(p.textContent, "", "newly inserted region must not be populated synchronously");
  assert.equal(a.textContent, "");

  // Multiple announcements while unready coalesce to the latest message.
  announcePolite("Second status");
  announcePolite("Final status");
  assert.equal(p.textContent, "", "still empty before paint boundary");

  await waitReady();
  assert.equal(p.textContent, "Final status", "coalesced to latest message after readiness");
  assert.equal(a.textContent, "");

  // Subsequent writes to the now-ready region are synchronous.
  announcePolite("Instant follow-up");
  assert.equal(p.textContent, "Instant follow-up");
});

test("falls back to setTimeout when requestAnimationFrame is unavailable", async () => {
  const { window, polite } = setupDom();
  window.requestAnimationFrame = undefined;
  window.cancelAnimationFrame = undefined;

  announcePolite("Fallback timer status");
  assert.equal(polite().textContent, "", "deferred synchronously even without rAF");

  await waitReady();
  assert.equal(polite().textContent, "Fallback timer status", "flushed via setTimeout fallback");
});

test("routes polite and assertive announcements independently", async () => {
  const { polite, assertive } = setupDom();

  announcePolite("Showing 4 apps");
  announceAssertive("No SD card detected");

  assert.equal(polite().textContent, "");
  assert.equal(assertive().textContent, "");

  await waitReady();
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

test("throttleMs emits leading update immediately on ready region and coalesces rapid updates to trailing edge", async () => {
  const { polite } = setupDom();
  const observed = [];

  // Mount and let region become ready first so leading edge writes immediately.
  announcePolite("Ready");
  await waitReady();
  clearAnnouncements();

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
  await waitReady();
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

test("clearAnnouncements cancels pending readiness writes and debounce timers while keeping regions mounted", async () => {
  const { document, polite, assertive } = setupDom();

  // Pending readiness write on a brand-new unready region must be cancelled by clearAnnouncements.
  announcePolite("Stale pending polite");
  announceAssertive("Stale pending alert");
  assert.equal(polite().textContent, "");
  assert.equal(assertive().textContent, "");

  clearAnnouncements();
  await waitReady();
  assert.equal(polite().textContent, "", "cancelled pending readiness polite write did not flush");
  assert.equal(
    assertive().textContent,
    "",
    "cancelled pending readiness alert write did not flush",
  );
  assert.equal(polite().parentNode, document.body, "polite region remains mounted");
  assert.equal(assertive().parentNode, document.body, "assertive region remains mounted");

  // Now mount & reach ready state, then test debounce cancellation and re-announcement.
  announcePolite("Initial polite");
  announceAssertive("Initial alert");
  await waitReady();
  assert.equal(polite().textContent, "Initial polite");
  assert.equal(assertive().textContent, "Initial alert");

  announcePolite("Pending debounced", { debounceMs: 50 });
  clearAnnouncements();

  assert.equal(polite().textContent, "");
  assert.equal(assertive().textContent, "");

  await wait(80);
  assert.equal(polite().textContent, "", "pending debounced timer was cancelled");

  // Same message can now be announced again synchronously because region is ready.
  announcePolite("Initial polite");
  assert.equal(polite().textContent, "Initial polite");
});

test("pushAnnouncementHost and popAnnouncementHost stack modal live regions, defer initial writes, cancel on pop, and restore to document.body", async () => {
  const { document, polite, assertive } = setupDom();

  const dialog1 = document.createElement("dialog");
  const dialog2 = document.createElement("dialog");
  document.body.append(dialog1, dialog2);

  announcePolite("Body polite");
  announceAssertive("Body alert");
  await waitReady();
  assert.equal(polite().textContent, "Body polite");
  assert.equal(assertive().textContent, "Body alert");

  // Push first modal: mounts polite and assertive .sr-only regions immediately
  pushAnnouncementHost(dialog1);
  const d1Polite = dialog1.querySelector('[role="status"][aria-live="polite"]');
  const d1Assertive = dialog1.querySelector('[role="alert"][aria-live="assertive"]');
  assert.ok(d1Polite, "dialog1 polite region pre-mounted on push");
  assert.ok(d1Assertive, "dialog1 assertive region pre-mounted on push");
  assert.equal(d1Polite.className, "sr-only");
  assert.equal(d1Polite.getAttribute("aria-atomic"), "true");
  assert.equal(d1Assertive.className, "sr-only");
  assert.equal(d1Assertive.getAttribute("aria-atomic"), "true");

  // Immediate announcements in the same turn as modal mount defer across paint boundary
  announcePolite("Modal 1 status");
  announceAssertive("Modal 1 error");
  assert.equal(d1Polite.textContent, "", "newly mounted modal polite region defers first write");
  assert.equal(
    d1Assertive.textContent,
    "",
    "newly mounted modal assertive region defers first write",
  );
  assert.equal(polite().textContent, "Body polite");
  assert.equal(assertive().textContent, "Body alert");

  await waitReady();
  assert.equal(d1Polite.textContent, "Modal 1 status");
  assert.equal(d1Assertive.textContent, "Modal 1 error");

  // Push second stacked modal: routes to dialog2 and cancels pending write if popped immediately
  pushAnnouncementHost(dialog2);
  const d2Polite = dialog2.querySelector('[role="status"][aria-live="polite"]');
  const d2Assertive = dialog2.querySelector('[role="alert"][aria-live="assertive"]');
  assert.ok(d2Polite && d2Assertive);

  // Same text as previous host is NOT suppressed after host switch
  announcePolite("Modal 1 status");
  announceAssertive("Modal 2 error");
  assert.equal(d2Polite.textContent, "");
  assert.equal(d2Assertive.textContent, "");

  // Pop dialog2 before readiness completes: cancels pending writes and cleans up regions
  popAnnouncementHost(dialog2);
  assert.equal(dialog2.querySelector('[role="status"]'), null);
  assert.equal(dialog2.querySelector('[role="alert"]'), null);
  await waitReady();
  assert.equal(d2Polite.textContent, "", "popped modal region never receives stale pending text");
  assert.equal(d2Assertive.textContent, "", "popped modal alert never receives stale pending text");

  // Routing restored to already-ready dialog1 (synchronous write)
  announcePolite("Back in modal 1");
  assert.equal(d1Polite.textContent, "Back in modal 1");
  assert.equal(polite().textContent, "Body polite");

  // clearAnnouncements clears active modal regions as well as body regions
  clearAnnouncements();
  assert.equal(d1Polite.textContent, "");
  assert.equal(d1Assertive.textContent, "");
  assert.equal(polite().textContent, "");

  // Pop dialog1: cleans up dialog1 regions and restores routing to already-ready document.body
  popAnnouncementHost(dialog1);
  assert.equal(dialog1.querySelector('[role="status"]'), null);
  assert.equal(dialog1.querySelector('[role="alert"]'), null);

  announcePolite("Back on body");
  announceAssertive("Body alert restored");
  assert.equal(polite().textContent, "Back on body");
  assert.equal(assertive().textContent, "Body alert restored");
});

test("safety fallback detects unregistered dialog:modal, defers first write, and cleans up on native close event", async () => {
  const { window, document, polite } = setupDom();

  const rawDialog = document.createElement("dialog");
  rawDialog.setAttribute("open", "");
  document.body.append(rawDialog);

  // Simulate browser dialog:modal matching for an unregistered modal dialog
  let isModalOpen = true;
  const origQsa = document.querySelectorAll.bind(document);
  document.querySelectorAll = (selector) => {
    if (selector === "dialog:modal") {
      return isModalOpen ? [rawDialog] : [];
    }
    return origQsa(selector);
  };

  announcePolite("Raw modal status");
  const modalPolite = rawDialog.querySelector('[role="status"][aria-live="polite"]');
  assert.ok(modalPolite, "fallback mounts live region inside unregistered dialog:modal");
  assert.equal(
    modalPolite.textContent,
    "",
    "unregistered modal defers write on newly mounted node",
  );
  assert.equal(polite(), null, "body region was not touched while raw modal was open");

  await waitReady();
  assert.equal(modalPolite.textContent, "Raw modal status");

  // Native close event pops the fallback host and restores routing to document.body
  isModalOpen = false;
  rawDialog.removeAttribute("open");
  rawDialog.dispatchEvent(new window.Event("close"));
  assert.equal(rawDialog.querySelector('[role="status"]'), null);

  announcePolite("After raw modal closed");
  assert.equal(polite().textContent, "", "newly mounted body region defers first write");
  await waitReady();
  assert.equal(polite().textContent, "After raw modal closed");
});
