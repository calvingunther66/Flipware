// Tests for the shared native <dialog> analytics consent banner and modal across
// all the public pages.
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
  "files/index.html",
  "asset-packs/index.html",
  "releases/index.html",
  "docs/index.html",
  "faq/index.html",
  "404.html",
  "demo/index.html",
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

async function loadPage(
  t,
  relPath,
  {
    storedChoice = null,
    sessionDismissed = false,
    blockSessionStorage = false,
    nativeDialog = true,
    dialogRect = null,
    resizeObserver = null,
    initialFocusSelector = null,
  } = {},
) {
  const html = fs.readFileSync(path.join(publicDir, relPath), "utf8");
  const dom = new JSDOM(html, {
    url: "https://flipware-fw.dev/" + relPath.replace(/index\.html$/, ""),
    runScripts: "outside-only",
  });
  const { window } = dom;
  t.after(() => window.close());
  window.setInterval = () => 0;

  const scrollCalls = [];
  window.scrollBy = function (x, y) {
    scrollCalls.push([x, y]);
  };

  if (resizeObserver !== null) {
    window.ResizeObserver = resizeObserver;
  }

  if (storedChoice !== null) {
    window.localStorage.setItem("flipware-analytics-consent", storedChoice);
  }
  if (sessionDismissed) {
    window.sessionStorage.setItem("flipware-analytics-consent-dismissed", "1");
  }
  if (blockSessionStorage) {
    Object.defineProperty(window, "sessionStorage", {
      configurable: true,
      get() {
        throw new window.DOMException("Storage is disabled", "SecurityError");
      },
    });
  }
  const dialog = window.document.getElementById("consent");
  if (dialogRect) {
    dialog.getBoundingClientRect = () =>
      typeof dialogRect === "function" ? dialogRect() : dialogRect;
  }
  const shim = nativeDialog ? installDialogShim(window, dialog) : null;
  if (!nativeDialog) {
    dialog.showModal = undefined;
    dialog.show = undefined;
    dialog.close = undefined;
  }

  if (initialFocusSelector) {
    const initialEl = window.document.querySelector(initialFocusSelector);
    assert.ok(initialEl, `initialFocusSelector matched ${initialFocusSelector}`);
    initialEl.focus();
  }

  const ready =
    window.document.readyState === "loading"
      ? new Promise((resolve) =>
          window.document.addEventListener("DOMContentLoaded", resolve, { once: true }),
        )
      : Promise.resolve();

  window.eval(analyticsScript);
  await ready;

  const reopen = window.document.getElementById("consent-open");
  const allowBtn = dialog.querySelector('[data-consent="granted"]');
  const denyBtn = dialog.querySelector('[data-consent="denied"]');
  const closeBtn = dialog.querySelector("[data-consent-close]");

  return { dom, window, dialog, reopen, allowBtn, denyBtn, closeBtn, shim, scrollCalls };
}

test("all six pages render native <dialog> and <button id='consent-open'> with Close action", () => {
  for (const page of PAGES) {
    const html = fs.readFileSync(path.join(publicDir, page), "utf8");
    const dom = new JSDOM(html, { url: "https://flipware-fw.dev/" });
    const doc = dom.window.document;

    const trigger = doc.getElementById("consent-open");
    assert.ok(trigger, `${page}: #consent-open exists`);
    assert.equal(trigger.tagName, "BUTTON", `${page}: #consent-open is a <button>`);
    assert.equal(
      trigger.getAttribute("type"),
      "button",
      `${page}: #consent-open has type="button"`,
    );
    assert.ok(trigger.classList.contains("link-btn"), `${page}: #consent-open has link-btn class`);

    const dialog = doc.getElementById("consent");
    assert.ok(dialog, `${page}: #consent exists`);
    assert.equal(dialog.tagName, "DIALOG", `${page}: #consent is a <dialog>`);
    assert.equal(dialog.getAttribute("aria-label"), "Analytics consent", `${page}: aria-label set`);
    assert.equal(dialog.hasAttribute("hidden"), false, `${page}: no hidden attribute on <dialog>`);
    assert.equal(
      dialog.getAttribute("role"),
      null,
      `${page}: redundant role removed from <dialog>`,
    );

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

  window.document.dispatchEvent(
    new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true }),
  );
  assert.equal(dialog.open, false);
  assert.equal(window.localStorage.getItem("flipware-analytics-consent"), null);
});

test("Close button dismisses dialog without changing stored consent choice or calling gtag update", async (t) => {
  const { window, dialog, closeBtn } = await loadPage(t, "index.html");
  const updatesBefore = window.dataLayer.filter(
    (args) => args[0] === "consent" && args[1] === "update",
  );
  assert.equal(updatesBefore.length, 0);

  closeBtn.click();
  assert.equal(dialog.open, false);
  assert.equal(window.localStorage.getItem("flipware-analytics-consent"), null);
  const updatesAfter = window.dataLayer.filter(
    (args) => args[0] === "consent" && args[1] === "update",
  );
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

  window.document.dispatchEvent(
    new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true }),
  );
  assert.equal(dialog.hasAttribute("open"), false);
  assert.equal(dialog.hidden, true);
  assert.equal(window.document.activeElement, reopen);
});

test("style.css defines --consent-clearance, html scroll-padding-bottom, and dynamic footer padding", () => {
  const css = fs.readFileSync(path.join(publicDir, "style.css"), "utf8");
  assert.match(css, /--consent-clearance:\s*0px;/);
  assert.match(css, /html\s*\{[^}]*scroll-padding-bottom:\s*var\(--consent-clearance,\s*0px\);/);
  assert.match(
    css,
    /footer\s*\{[^}]*padding:\s*24px 16px calc\(24px \+ var\(--consent-clearance,\s*0px\)\);/,
  );
});

test("openNonModal sets --consent-clearance and closeBanner/Escape/native close/openModal clear it", async (t) => {
  const desktopRect = { top: 612, bottom: 784, height: 171.4 };

  // Close button clears --consent-clearance
  {
    const { window, closeBtn } = await loadPage(t, "index.html", { dialogRect: desktopRect });
    assert.equal(
      window.document.documentElement.style.getPropertyValue("--consent-clearance"),
      "204px",
    );
    closeBtn.click();
    assert.equal(window.document.documentElement.style.getPropertyValue("--consent-clearance"), "");
  }

  // Allow button clears --consent-clearance
  {
    const { window, allowBtn } = await loadPage(t, "index.html", { dialogRect: desktopRect });
    assert.equal(
      window.document.documentElement.style.getPropertyValue("--consent-clearance"),
      "204px",
    );
    allowBtn.click();
    assert.equal(window.document.documentElement.style.getPropertyValue("--consent-clearance"), "");
  }

  // No thanks button clears --consent-clearance
  {
    const { window, denyBtn } = await loadPage(t, "index.html", { dialogRect: desktopRect });
    assert.equal(
      window.document.documentElement.style.getPropertyValue("--consent-clearance"),
      "204px",
    );
    denyBtn.click();
    assert.equal(window.document.documentElement.style.getPropertyValue("--consent-clearance"), "");
  }

  // Escape key clears --consent-clearance
  {
    const { window } = await loadPage(t, "index.html", { dialogRect: desktopRect });
    assert.equal(
      window.document.documentElement.style.getPropertyValue("--consent-clearance"),
      "204px",
    );
    window.document.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true }),
    );
    assert.equal(window.document.documentElement.style.getPropertyValue("--consent-clearance"), "");
  }

  // Native close event clears --consent-clearance
  {
    const { window, dialog } = await loadPage(t, "index.html", { dialogRect: desktopRect });
    assert.equal(
      window.document.documentElement.style.getPropertyValue("--consent-clearance"),
      "204px",
    );
    dialog.close();
    assert.equal(window.document.documentElement.style.getPropertyValue("--consent-clearance"), "");
  }

  // Transitioning to modal via #consent-open clears --consent-clearance
  {
    const { window, reopen, shim } = await loadPage(t, "index.html", { dialogRect: desktopRect });
    assert.equal(
      window.document.documentElement.style.getPropertyValue("--consent-clearance"),
      "204px",
    );
    reopen.click();
    assert.equal(shim.isModal(), true);
    assert.equal(window.document.documentElement.style.getPropertyValue("--consent-clearance"), "");
  }

  // Returning visitor with stored choice does not set --consent-clearance on load or modal open
  {
    const { window, reopen } = await loadPage(t, "index.html", {
      storedChoice: "granted",
      dialogRect: desktopRect,
    });
    assert.equal(window.document.documentElement.style.getPropertyValue("--consent-clearance"), "");
    reopen.click();
    assert.equal(window.document.documentElement.style.getPropertyValue("--consent-clearance"), "");
  }
});

test("ResizeObserver and window resize fallback keep --consent-clearance updated while open non-modally", async (t) => {
  let currentHeight = 172;
  let observerCallback = null;
  let observedTarget = null;
  let disconnected = false;

  class FakeResizeObserver {
    constructor(cb) {
      observerCallback = cb;
    }
    observe(target) {
      observedTarget = target;
    }
    disconnect() {
      disconnected = true;
    }
  }

  const { window, dialog, closeBtn } = await loadPage(t, "index.html", {
    dialogRect: () => ({ top: 640 - 16 - currentHeight, bottom: 624, height: currentHeight }),
    resizeObserver: FakeResizeObserver,
  });

  assert.equal(observedTarget, dialog);
  assert.equal(
    window.document.documentElement.style.getPropertyValue("--consent-clearance"),
    "204px",
  );

  // Simulate viewport narrowing / 200% zoom increasing dialog height
  currentHeight = 269;
  observerCallback();
  assert.equal(
    window.document.documentElement.style.getPropertyValue("--consent-clearance"),
    "301px",
  );

  // Closing disconnects observer and stops resize updates
  closeBtn.click();
  assert.equal(disconnected, true);
  assert.equal(window.document.documentElement.style.getPropertyValue("--consent-clearance"), "");

  currentHeight = 300;
  window.dispatchEvent(new window.Event("resize"));
  assert.equal(window.document.documentElement.style.getPropertyValue("--consent-clearance"), "");

  // Fallback without ResizeObserver updates on window resize
  let fallbackHeight = 180;
  const fallback = await loadPage(t, "index.html", {
    dialogRect: () => ({ top: 600, bottom: 600 + fallbackHeight, height: fallbackHeight }),
    resizeObserver: undefined,
  });
  assert.equal(
    fallback.window.document.documentElement.style.getPropertyValue("--consent-clearance"),
    "212px",
  );

  fallbackHeight = 250;
  fallback.window.dispatchEvent(new fallback.window.Event("resize"));
  assert.equal(
    fallback.window.document.documentElement.style.getPropertyValue("--consent-clearance"),
    "282px",
  );
});

test("focusin scrolls obscured focused elements above dialog.consent and stops when closed or modal", async (t) => {
  const { window, allowBtn, reopen, scrollCalls } = await loadPage(t, "index.html", {
    dialogRect: { top: 612, bottom: 784, height: 172 },
  });
  assert.deepEqual(scrollCalls, []);

  // Element already clear above dialogRect.top - 16 (596): no scroll
  const clearLink = window.document.querySelector("header nav a");
  clearLink.getBoundingClientRect = () => ({ top: 120, bottom: 144, height: 24 });
  clearLink.dispatchEvent(new window.FocusEvent("focusin", { bubbles: true }));
  assert.deepEqual(scrollCalls, []);

  // Element extending behind dialog (bottom 650 > safeBottom 596): scrolls by 54px
  const obscuredLink = window.document.querySelector("main a");
  obscuredLink.getBoundingClientRect = () => ({ top: 620, bottom: 650, height: 30 });
  obscuredLink.dispatchEvent(new window.FocusEvent("focusin", { bubbles: true }));
  assert.deepEqual(scrollCalls, [[0, 54]]);

  // Element inside dialog.consent itself: ignored
  allowBtn.getBoundingClientRect = () => ({ top: 720, bottom: 760, height: 40 });
  allowBtn.dispatchEvent(new window.FocusEvent("focusin", { bubbles: true }));
  assert.deepEqual(scrollCalls, [[0, 54]]);

  // After transitioning to modal mode, focusin no longer scrolls
  reopen.click();
  obscuredLink.dispatchEvent(new window.FocusEvent("focusin", { bubbles: true }));
  assert.deepEqual(scrollCalls, [[0, 54]]);
});

test("non-modal dismiss via Allow, No thanks, Close, and Escape restores last focused external control", async (t) => {
  const actions = [
    {
      name: "Allow",
      run: ({ allowBtn }) => {
        allowBtn.focus();
        allowBtn.click();
      },
    },
    {
      name: "No thanks",
      run: ({ denyBtn }) => {
        denyBtn.focus();
        denyBtn.click();
      },
    },
    {
      name: "Close",
      run: ({ closeBtn }) => {
        closeBtn.focus();
        closeBtn.click();
      },
    },
    {
      name: "Escape",
      run: ({ window, closeBtn }) => {
        closeBtn.focus();
        window.document.dispatchEvent(
          new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true }),
        );
      },
    },
  ];

  for (const action of actions) {
    const ctx = await loadPage(t, "index.html");
    const { window, dialog } = ctx;
    // Simulate native browser behavior where dialog.close() resets focus to body before firing close
    const origClose = dialog.close;
    dialog.close = function () {
      if (
        dialog.contains(window.document.activeElement) &&
        typeof window.document.activeElement.blur === "function"
      ) {
        window.document.activeElement.blur();
      }
      return origClose.call(this);
    };

    const navLink = window.document.querySelector("header nav a");
    navLink.focus();
    navLink.dispatchEvent(new window.FocusEvent("focusin", { bubbles: true }));

    // Focusing body or elements inside #consent must not overwrite the tracked external control
    window.document.body.dispatchEvent(new window.FocusEvent("focusin", { bubbles: true }));
    ctx.allowBtn.focus();
    ctx.allowBtn.dispatchEvent(new window.FocusEvent("focusin", { bubbles: true }));

    action.run(ctx);
    assert.equal(dialog.open, false, `${action.name}: dialog closes`);
    assert.equal(
      window.document.activeElement,
      navLink,
      `${action.name}: focus returns to last focused external control`,
    );
  }
});

test("openNonModal captures initial external activeElement at load time and restores it on dismiss", async (t) => {
  const { window, dialog, closeBtn } = await loadPage(t, "index.html", {
    initialFocusSelector: "header nav a",
  });
  const navLink = window.document.querySelector("header nav a");
  assert.equal(window.document.activeElement, navLink);

  closeBtn.focus();
  closeBtn.click();
  assert.equal(dialog.open, false);
  assert.equal(window.document.activeElement, navLink);
});

test("non-modal dismiss falls back to #consent-open when no prior external control exists or tracked target is unusable", async (t) => {
  // No prior external control focused before dismissing from inside #consent
  {
    const { window, dialog, allowBtn, reopen } = await loadPage(t, "index.html");
    allowBtn.focus();
    allowBtn.click();
    assert.equal(dialog.open, false);
    assert.equal(window.document.activeElement, reopen);
  }

  // Tracked external control detached from DOM
  {
    const { window, dialog, closeBtn, reopen } = await loadPage(t, "index.html");
    const externalBtn = window.document.createElement("button");
    externalBtn.textContent = "Temp";
    window.document.querySelector("main").appendChild(externalBtn);
    externalBtn.focus();
    externalBtn.dispatchEvent(new window.FocusEvent("focusin", { bubbles: true }));
    externalBtn.remove();

    closeBtn.focus();
    closeBtn.click();
    assert.equal(dialog.open, false);
    assert.equal(window.document.activeElement, reopen);
  }

  // Tracked external control disabled
  {
    const { window, dialog, closeBtn, reopen } = await loadPage(t, "index.html");
    const externalBtn = window.document.createElement("button");
    externalBtn.textContent = "Temp";
    window.document.querySelector("main").appendChild(externalBtn);
    externalBtn.focus();
    externalBtn.dispatchEvent(new window.FocusEvent("focusin", { bubbles: true }));
    externalBtn.disabled = true;

    closeBtn.focus();
    closeBtn.click();
    assert.equal(dialog.open, false);
    assert.equal(window.document.activeElement, reopen);
  }

  // Tracked external control hidden via display: none
  {
    const { window, dialog, closeBtn, reopen } = await loadPage(t, "index.html");
    const navLink = window.document.querySelector("header nav a");
    navLink.focus();
    navLink.dispatchEvent(new window.FocusEvent("focusin", { bubbles: true }));
    navLink.style.display = "none";

    closeBtn.focus();
    closeBtn.click();
    assert.equal(dialog.open, false);
    assert.equal(window.document.activeElement, reopen);
  }
});

test("non-modal dismiss falls back to #main when #consent-open is missing or hidden", async (t) => {
  // #consent-open removed
  {
    const { window, dialog, closeBtn, reopen } = await loadPage(t, "index.html");
    const main = window.document.getElementById("main");
    reopen.remove();

    closeBtn.focus();
    closeBtn.click();
    assert.equal(dialog.open, false);
    assert.equal(window.document.activeElement, main);
  }

  // #consent-open hidden
  {
    const { window, dialog, denyBtn, reopen } = await loadPage(t, "index.html");
    const main = window.document.getElementById("main");
    reopen.hidden = true;

    denyBtn.focus();
    denyBtn.click();
    assert.equal(dialog.open, false);
    assert.equal(window.document.activeElement, main);
  }
});

test("Escape while focused on an external control closes non-modal banner without moving focus or scrolling", async (t) => {
  const { window, dialog, scrollCalls } = await loadPage(t, "index.html", {
    dialogRect: { top: 612, bottom: 784, height: 172 },
  });
  const navLink = window.document.querySelector("header nav a");
  navLink.getBoundingClientRect = () => ({ top: 100, bottom: 124, height: 24 });
  navLink.focus();
  navLink.dispatchEvent(new window.FocusEvent("focusin", { bubbles: true }));

  let focusCalls = 0;
  const origFocus = navLink.focus.bind(navLink);
  navLink.focus = function (...args) {
    focusCalls += 1;
    return origFocus(...args);
  };

  window.document.dispatchEvent(
    new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true }),
  );
  assert.equal(dialog.open, false);
  assert.equal(window.document.activeElement, navLink);
  assert.equal(focusCalls, 0);
  assert.deepEqual(scrollCalls, []);
});

test("legacy non-dialog fallback restores prior external focus or #consent-open on non-modal dismiss", async (t) => {
  // Prior external control restored
  {
    const { window, dialog, closeBtn } = await loadPage(t, "index.html", { nativeDialog: false });
    const navLink = window.document.querySelector("header nav a");
    navLink.focus();
    navLink.dispatchEvent(new window.FocusEvent("focusin", { bubbles: true }));

    closeBtn.focus();
    closeBtn.click();
    assert.equal(dialog.hasAttribute("open"), false);
    assert.equal(dialog.hidden, true);
    assert.equal(window.document.activeElement, navLink);
  }

  // Fallback to #consent-open when no prior external control exists
  {
    const { window, dialog, allowBtn, reopen } = await loadPage(t, "index.html", {
      nativeDialog: false,
    });
    allowBtn.focus();
    window.document.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true }),
    );
    assert.equal(dialog.hasAttribute("open"), false);
    assert.equal(dialog.hidden, true);
    assert.equal(window.document.activeElement, reopen);
  }
});

test("Close and Escape persist session dismissal in sessionStorage without modifying localStorage or gtag", async (t) => {
  // Close button on / writes sessionStorage dismissal flag and prevents reopening on /docs/
  {
    const { window, dialog, closeBtn } = await loadPage(t, "index.html");
    assert.equal(dialog.open, true);
    closeBtn.click();
    assert.equal(dialog.open, false);
    assert.equal(window.sessionStorage.getItem("flipware-analytics-consent-dismissed"), "1");
    assert.equal(window.localStorage.getItem("flipware-analytics-consent"), null);
    const updates = window.dataLayer.filter(
      (args) => args[0] === "consent" && args[1] === "update",
    );
    assert.equal(updates.length, 0);

    const docs = await loadPage(t, "docs/index.html", { sessionDismissed: true });
    assert.equal(docs.dialog.open, false);
    assert.deepEqual(docs.shim.calls, []);
    assert.equal(
      docs.window.document.documentElement.style.getPropertyValue("--consent-clearance"),
      "",
    );
  }

  // Escape on / writes sessionStorage dismissal flag and prevents reopening on /docs/
  {
    const { window, dialog } = await loadPage(t, "index.html");
    assert.equal(dialog.open, true);
    window.document.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true }),
    );
    assert.equal(dialog.open, false);
    assert.equal(window.sessionStorage.getItem("flipware-analytics-consent-dismissed"), "1");
    assert.equal(window.localStorage.getItem("flipware-analytics-consent"), null);
    const updates = window.dataLayer.filter(
      (args) => args[0] === "consent" && args[1] === "update",
    );
    assert.equal(updates.length, 0);
  }
});

test("#consent-open opens centered modal even when session-dismissed, and Allow/No thanks clear session dismissal", async (t) => {
  for (const [btnKey, expectedChoice] of [
    ["allowBtn", "granted"],
    ["denyBtn", "denied"],
  ]) {
    const ctx = await loadPage(t, "index.html", { sessionDismissed: true });
    const { window, dialog, reopen, closeBtn, shim } = ctx;
    assert.equal(dialog.open, false);
    assert.equal(window.sessionStorage.getItem("flipware-analytics-consent-dismissed"), "1");

    // Reopen as modal, then close without choosing: focus restores and session flag remains
    reopen.focus();
    reopen.click();
    assert.equal(dialog.open, true);
    assert.equal(shim.isModal(), true);
    closeBtn.click();
    assert.equal(dialog.open, false);
    assert.equal(window.document.activeElement, reopen);
    assert.equal(window.sessionStorage.getItem("flipware-analytics-consent-dismissed"), "1");

    // Reopen as modal and make a choice: saves to localStorage, updates gtag, clears sessionStorage flag
    reopen.click();
    assert.equal(dialog.open, true);
    ctx[btnKey].click();
    assert.equal(dialog.open, false);
    assert.equal(window.localStorage.getItem("flipware-analytics-consent"), expectedChoice);
    assert.equal(window.sessionStorage.getItem("flipware-analytics-consent-dismissed"), null);
    const updates = window.dataLayer.filter(
      (args) => args[0] === "consent" && args[1] === "update",
    );
    assert.equal(updates.length, 1);
    assert.deepEqual({ ...updates[0][2] }, { analytics_storage: expectedChoice });
  }
});

test("blocked sessionStorage does not throw during load, Close, Escape, Allow, or No thanks", async (t) => {
  {
    const { dialog, closeBtn } = await loadPage(t, "index.html", { blockSessionStorage: true });
    assert.equal(dialog.open, true);
    assert.doesNotThrow(() => closeBtn.click());
    assert.equal(dialog.open, false);
  }
  {
    const { window, dialog } = await loadPage(t, "index.html", { blockSessionStorage: true });
    assert.equal(dialog.open, true);
    assert.doesNotThrow(() => {
      window.document.dispatchEvent(
        new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true }),
      );
    });
    assert.equal(dialog.open, false);
  }
  {
    const { window, dialog, allowBtn } = await loadPage(t, "index.html", {
      blockSessionStorage: true,
    });
    assert.equal(dialog.open, true);
    assert.doesNotThrow(() => allowBtn.click());
    assert.equal(dialog.open, false);
    assert.equal(window.localStorage.getItem("flipware-analytics-consent"), "granted");
  }
});

test("legacy non-dialog fallback persists session dismissal on Close and Escape and skips reopening", async (t) => {
  {
    const { window, dialog, closeBtn } = await loadPage(t, "index.html", { nativeDialog: false });
    assert.equal(dialog.hasAttribute("open"), true);
    closeBtn.click();
    assert.equal(dialog.hasAttribute("open"), false);
    assert.equal(window.sessionStorage.getItem("flipware-analytics-consent-dismissed"), "1");
  }
  {
    const { window, dialog } = await loadPage(t, "index.html", { nativeDialog: false });
    assert.equal(dialog.hasAttribute("open"), true);
    window.document.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true }),
    );
    assert.equal(dialog.hasAttribute("open"), false);
    assert.equal(window.sessionStorage.getItem("flipware-analytics-consent-dismissed"), "1");
  }
  {
    const { dialog } = await loadPage(t, "docs/index.html", {
      nativeDialog: false,
      sessionDismissed: true,
    });
    assert.equal(dialog.hasAttribute("open"), false);
  }
});

test("style.css docks non-modal dialog.consent as a full-width bottom bar and keeps centered dialog.consent:modal", () => {
  const css = fs.readFileSync(path.join(publicDir, "style.css"), "utf8");
  assert.match(
    css,
    /dialog\.consent\s*\{[^}]*left:\s*0;[^}]*right:\s*0;[^}]*bottom:\s*0;[^}]*width:\s*100%;/s,
  );
  assert.match(
    css,
    /dialog\.consent:modal\s*\{[^}]*display:\s*block;[^}]*margin:\s*auto;[^}]*border:\s*2px solid var\(--ink\);/s,
  );
});

test("Escape with defaultPrevented leaves non-modal #consent open and sessionStorage unset", async (t) => {
  const { window, dialog } = await loadPage(t, "index.html");
  assert.equal(dialog.open, true);

  const btn = window.document.getElementById("nav-tools-btn");
  btn.addEventListener("keydown", (e) => {
    if (e.key === "Escape") e.preventDefault();
  });

  btn.dispatchEvent(
    new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true, cancelable: true }),
  );
  assert.equal(dialog.open, true);
  assert.equal(window.sessionStorage.getItem("flipware-analytics-consent-dismissed"), null);
});

test("Escape while another modal <dialog> is open leaves non-modal #consent open and sessionStorage unset", async (t) => {
  // Native/fallback open <dialog> on /apps/ (JSDOM lacks CSS :modal support, exercising safe try/catch fallback)
  {
    const { window, dialog } = await loadPage(t, "apps/index.html");
    assert.equal(dialog.open, true);

    const detailDialog = window.document.getElementById("app-detail-dialog");
    assert.ok(detailDialog, "#app-detail-dialog exists");
    installDialogShim(window, detailDialog);
    detailDialog.hidden = false;
    detailDialog.showModal();
    assert.equal(detailDialog.open, true);

    detailDialog.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true, cancelable: true }),
    );
    assert.equal(dialog.open, true);
    assert.equal(window.sessionStorage.getItem("flipware-analytics-consent-dismissed"), null);

    // Once the other modal closes, Escape on idle document dismisses #consent
    detailDialog.close();
    window.document.body.focus();
    window.document.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true, cancelable: true }),
    );
    assert.equal(dialog.open, false);
    assert.equal(window.sessionStorage.getItem("flipware-analytics-consent-dismissed"), "1");
  }

  // Browser environment where querySelectorAll("dialog:modal") succeeds
  {
    const { window, dialog } = await loadPage(t, "apps/index.html");
    const detailDialog = window.document.getElementById("app-detail-dialog");
    const origQsa = window.document.querySelectorAll.bind(window.document);
    window.document.querySelectorAll = (selector) => {
      if (selector === "dialog:modal") return [detailDialog];
      return origQsa(selector);
    };

    window.document.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true, cancelable: true }),
    );
    assert.equal(dialog.open, true);
    assert.equal(window.sessionStorage.getItem("flipware-analytics-consent-dismissed"), null);
  }
});

test("Escape while a non-consent disclosure, menu, or drawer is expanded leaves #consent open", async (t) => {
  // Header Tools menu expanded (#nav-tools-btn aria-expanded="true")
  {
    const { window, dialog } = await loadPage(t, "index.html");
    const toolsBtn = window.document.getElementById("nav-tools-btn");
    toolsBtn.setAttribute("aria-expanded", "true");

    window.document.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true, cancelable: true }),
    );
    assert.equal(dialog.open, true);
    assert.equal(window.sessionStorage.getItem("flipware-analytics-consent-dismissed"), null);

    // Collapsing the menu restores idle Escape dismissal
    toolsBtn.setAttribute("aria-expanded", "false");
    window.document.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true, cancelable: true }),
    );
    assert.equal(dialog.open, false);
    assert.equal(window.sessionStorage.getItem("flipware-analytics-consent-dismissed"), "1");
  }

  // Mobile navigation drawer expanded (#nav-toggle aria-expanded="true")
  {
    const { window, dialog } = await loadPage(t, "index.html");
    const navToggle = window.document.getElementById("nav-toggle");
    navToggle.setAttribute("aria-expanded", "true");

    window.document.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true, cancelable: true }),
    );
    assert.equal(dialog.open, true);
    assert.equal(window.sessionStorage.getItem("flipware-analytics-consent-dismissed"), null);
  }

  // Idle /docs/ page has static [data-toggle-group][aria-expanded="true"] groups by default;
  // Escape on document.body must still dismiss #consent.
  {
    const { window, dialog } = await loadPage(t, "docs/index.html");
    assert.ok(
      window.document.querySelector('[data-toggle-group][aria-expanded="true"]'),
      "docs page has default expanded sidebar groups",
    );
    window.document.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true, cancelable: true }),
    );
    assert.equal(dialog.open, false);
    assert.equal(window.sessionStorage.getItem("flipware-analytics-consent-dismissed"), "1");
  }
});

test("Escape inside #docs-search-input or other editable controls leaves non-modal #consent open", async (t) => {
  // Focused non-empty #docs-search-input
  {
    const { window, dialog } = await loadPage(t, "docs/index.html");
    const searchInput = window.document.getElementById("docs-search-input");
    searchInput.value = "passkey";
    searchInput.focus();

    searchInput.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true, cancelable: true }),
    );
    assert.equal(dialog.open, true);
    assert.equal(window.sessionStorage.getItem("flipware-analytics-consent-dismissed"), null);
  }

  // Focused empty #docs-search-input that blurs on Escape without preventDefault() (matches docs-page.js)
  {
    const { window, dialog } = await loadPage(t, "docs/index.html");
    const searchInput = window.document.getElementById("docs-search-input");
    searchInput.value = "";
    searchInput.addEventListener("keydown", (e) => {
      if (e.key === "Escape") searchInput.blur();
    });
    searchInput.focus();

    searchInput.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true, cancelable: true }),
    );
    assert.equal(window.document.activeElement, window.document.body);
    assert.equal(dialog.open, true);
    assert.equal(window.sessionStorage.getItem("flipware-analytics-consent-dismissed"), null);
  }

  // Other editable controls: <textarea>, <select>, and [contenteditable="true"]
  for (const tag of ["textarea", "select", "div"]) {
    const { window, dialog } = await loadPage(t, "index.html");
    const el = window.document.createElement(tag);
    if (tag === "div") {
      el.setAttribute("contenteditable", "true");
      el.setAttribute("tabindex", "0");
    }
    window.document.querySelector("main").appendChild(el);
    el.focus();

    el.dispatchEvent(
      new window.KeyboardEvent("keydown", { key: "Escape", bubbles: true, cancelable: true }),
    );
    assert.equal(dialog.open, true, `${tag}: #consent stays open`);
    assert.equal(
      window.sessionStorage.getItem("flipware-analytics-consent-dismissed"),
      null,
      `${tag}: sessionStorage stays unset`,
    );
  }
});
