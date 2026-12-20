import { test } from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import vm from "node:vm";
import { fileURLToPath } from "node:url";
import { JSDOM } from "jsdom";

const here = path.dirname(fileURLToPath(import.meta.url));
const html = fs.readFileSync(path.join(here, "../public/index.html"), "utf8");
const css = fs.readFileSync(path.join(here, "../public/style.css"), "utf8");
const analyticsSrc = fs.readFileSync(path.join(here, "../public/analytics.js"), "utf8");

function openHomePage({ clipboard, pageHtml = html } = {}) {
  const dom = new JSDOM(pageHtml, { url: "https://flipware-fw.dev/" });
  const { window } = dom;
  const timers = [];
  let nextTimerId = 1;

  const setTimeoutMock = (fn, ms) => {
    const id = nextTimerId++;
    timers.push({ id, fn, ms, cleared: false });
    return id;
  };
  const clearTimeoutMock = (id) => {
    const entry = timers.find((t) => t.id === id);
    if (entry) entry.cleared = true;
  };

  Object.defineProperty(window.navigator, "clipboard", {
    value: clipboard,
    configurable: true,
  });

  const sandbox = {
    window,
    document: window.document,
    navigator: window.navigator,
    localStorage: window.localStorage,
    setTimeout: setTimeoutMock,
    clearTimeout: clearTimeoutMock,
    setInterval: () => 0,
    clearInterval: () => {},
    Promise,
    Date,
    Object,
  };
  Object.defineProperty(window.document, "readyState", {
    value: "complete",
    configurable: true,
  });
  vm.runInNewContext(analyticsSrc, sandbox);

  const runPendingTimeouts = (filterMs) => {
    for (const entry of timers) {
      if (!entry.cleared && (filterMs === undefined || entry.ms === filterMs)) {
        entry.cleared = true;
        entry.fn();
      }
    }
  };

  return { window, document: window.document, timers, runPendingTimeouts };
}

test("#build code block has keyboard focus attributes and live status region", () => {
  const { document } = openHomePage();
  const pre = document.querySelector("#build .code pre");
  assert.ok(pre, "#build .code pre exists");
  assert.equal(pre.getAttribute("tabindex"), "0");
  assert.equal(pre.getAttribute("role"), "region");
  assert.equal(pre.getAttribute("aria-label"), "Build commands");

  const copyBtn = document.querySelector('#build [data-copy="build-cmd"]');
  assert.ok(copyBtn, '#build [data-copy="build-cmd"] exists');
  assert.equal(copyBtn.getAttribute("aria-label"), "Copy build commands");

  const status = document.querySelector("#build .code [data-copy-status]");
  assert.ok(status, "[data-copy-status] exists inside .code");
  assert.equal(status.classList.contains("sr-only"), true);
  assert.equal(status.getAttribute("role"), "status");
  assert.equal(status.getAttribute("aria-live"), "polite");
  assert.equal(status.getAttribute("aria-atomic"), "true");
  assert.equal(status.textContent, "");

  assert.match(css, /pre:focus-visible\s*\{[^}]*outline:\s*2px solid var\(--accent\)/);
  assert.match(css, /pre:focus-visible\s*\{[^}]*outline-offset:\s*2px/);
  assert.match(css, /\.sr-only\s*\{/);

  const codeBlock = document.querySelector("#build .doc-code.code");
  assert.ok(codeBlock, "#build uses .doc-code.code wrapper");
  const headerBar = codeBlock.querySelector(":scope > .doc-code-bar");
  assert.ok(headerBar, "#build .doc-code.code has a direct .doc-code-bar header");
  const headerCopyBtn = headerBar.querySelector('button.copy.doc-copy-btn[data-copy="build-cmd"]');
  assert.ok(headerCopyBtn, "#build .doc-code-bar contains button.copy.doc-copy-btn");
  assert.equal(headerCopyBtn.getAttribute("data-copy-label"), "Build commands");
  assert.ok(
    Boolean(headerBar.compareDocumentPosition(pre) & 4),
    "#build .doc-code-bar precedes <pre> in document order",
  );

  const copyRule = css.match(/(?:^|\n)\.copy\s*\{([^}]*)\}/);
  assert.ok(copyRule, "style.css defines .copy rule");
  assert.doesNotMatch(
    copyRule[1],
    /\bposition\s*:\s*absolute\b/,
    ".copy must stay in normal flow and not declare position: absolute",
  );
});

test("copy button announces success asynchronously, tracks analytics, and resets after 1500ms", async () => {
  const copied = [];
  const { window, document, timers, runPendingTimeouts } = openHomePage({
    clipboard: {
      writeText: async (text) => {
        copied.push(text);
      },
    },
  });

  const btn = document.querySelector('#build [data-copy="build-cmd"]');
  const status = document.querySelector("#build [data-copy-status]");
  btn.click();
  await Promise.resolve();
  await Promise.resolve();

  assert.equal(copied.length, 1);
  assert.match(copied[0], /git clone --recursive --jobs 8/);
  assert.equal(btn.textContent, "Copied");
  assert.equal(status.textContent, "", "status clears synchronously before async announcement");
  assert.equal(timers.length, 2);
  assert.equal(timers[0].ms, 0);
  assert.equal(timers[1].ms, 1500);

  runPendingTimeouts(0);
  assert.equal(status.textContent, "Build commands copied to clipboard");

  const copyEvents = window.dataLayer.filter(
    (args) => args[0] === "event" && args[1] === "copy_command",
  );
  assert.equal(copyEvents.length, 1);
  assert.equal(copyEvents[0][2].command, "build-cmd");

  runPendingTimeouts(1500);
  assert.equal(btn.textContent, "Copy");
  assert.equal(status.textContent, "");
});

test("rapid copy clicks clear both pending announce and reset timers and re-trigger announcements", async () => {
  const { document, timers, runPendingTimeouts } = openHomePage({
    clipboard: {
      writeText: async () => {},
    },
  });

  const btn = document.querySelector('#build [data-copy="build-cmd"]');
  const status = document.querySelector("#build [data-copy-status]");

  btn.click();
  await Promise.resolve();
  await Promise.resolve();
  assert.equal(timers.length, 2);
  assert.equal(timers[0].cleared, false);
  assert.equal(timers[1].cleared, false);

  btn.click();
  await Promise.resolve();
  await Promise.resolve();
  assert.equal(timers.length, 4);
  assert.equal(timers[0].cleared, true, "previous 0ms announce timer is cancelled");
  assert.equal(timers[1].cleared, true, "previous 1500ms reset timer is cancelled");
  assert.equal(timers[2].cleared, false);
  assert.equal(timers[3].cleared, false);
  assert.equal(btn.textContent, "Copied");
  assert.equal(status.textContent, "");

  runPendingTimeouts(0);
  assert.equal(status.textContent, "Build commands copied to clipboard");

  // Clicking again while the status is already populated clears it before re-announcing on the next tick
  btn.click();
  await Promise.resolve();
  await Promise.resolve();
  assert.equal(status.textContent, "", "status is cleared before re-announcing on repeated click");
  runPendingTimeouts(0);
  assert.equal(status.textContent, "Build commands copied to clipboard");
});

test("missing navigator.clipboard announces copy failure without throwing", () => {
  const { document, runPendingTimeouts } = openHomePage({ clipboard: undefined });
  const btn = document.querySelector('#build [data-copy="build-cmd"]');
  const status = document.querySelector("#build [data-copy-status]");

  assert.doesNotThrow(() => btn.click());
  assert.equal(btn.textContent, "Copy");
  assert.equal(status.textContent, "");
  runPendingTimeouts(0);
  assert.equal(status.textContent, "Copy failed. Select and copy the text manually.");
});

test("rejected clipboard write announces copy failure and resets button text", async () => {
  const { document, runPendingTimeouts } = openHomePage({
    clipboard: {
      writeText: () => Promise.reject(new Error("permission denied")),
    },
  });

  const btn = document.querySelector('#build [data-copy="build-cmd"]');
  const status = document.querySelector("#build [data-copy-status]");

  btn.click();
  await Promise.resolve();
  await Promise.resolve();

  assert.equal(btn.textContent, "Copy");
  assert.equal(status.textContent, "");
  runPendingTimeouts(0);
  assert.equal(status.textContent, "Copy failed. Select and copy the text manually.");
});

test("setupCopy uses data-copy-label, falls back to Code, and supports custom failure messages", async () => {
  const customHtml = `<!doctype html><html><body>
    <div class="doc-code code">
      <button class="copy doc-copy-btn" type="button" data-copy="c1" data-copy-label="Host Auth python code block">Copy</button>
      <pre tabindex="0" role="group" aria-label="Ignored pre label"><code id="c1">print("hi")</code></pre>
      <span class="sr-only" role="status" aria-live="polite" aria-atomic="true" data-copy-status></span>
    </div>
    <div class="code">
      <button class="copy" type="button" data-copy="c2">Copy</button>
      <pre tabindex="0" role="group"><code id="c2">echo ok</code></pre>
      <span class="sr-only" role="status" aria-live="polite" aria-atomic="true" data-copy-status></span>
    </div>
    <div class="code">
      <button class="copy" type="button" data-copy="c3" data-copy-error="Manual copy required.">Copy</button>
      <pre tabindex="0" role="group"><code id="c3">secret</code></pre>
      <span class="sr-only" role="status" aria-live="polite" aria-atomic="true" data-copy-status></span>
    </div>
  </body></html>`;

  const { document, runPendingTimeouts } = openHomePage({
    pageHtml: customHtml,
    clipboard: {
      writeText: async (text) => {
        if (text === "secret") throw new Error("blocked");
      },
    },
  });

  const btn1 = document.querySelector('[data-copy="c1"]');
  const status1 = btn1.closest(".code").querySelector("[data-copy-status]");
  btn1.click();
  await Promise.resolve();
  await Promise.resolve();
  runPendingTimeouts(0);
  assert.equal(status1.textContent, "Host Auth python code block copied to clipboard");

  const btn2 = document.querySelector('[data-copy="c2"]');
  const status2 = btn2.closest(".code").querySelector("[data-copy-status]");
  btn2.click();
  await Promise.resolve();
  await Promise.resolve();
  runPendingTimeouts(0);
  assert.equal(status2.textContent, "Code copied to clipboard");

  const btn3 = document.querySelector('[data-copy="c3"]');
  const status3 = btn3.closest(".code").querySelector("[data-copy-status]");
  btn3.click();
  await Promise.resolve();
  await Promise.resolve();
  runPendingTimeouts(0);
  assert.equal(status3.textContent, "Manual copy required.");
});

test("home page Browser tools directory links to and describes all 10 browser utilities", () => {
  const { document } = openHomePage();
  const section = document.querySelector("section#tools");
  assert.ok(section, 'index.html has <section id="tools">');
  assert.equal(section.querySelector("h2")?.textContent.trim(), "Browser tools");

  const expected = [
    ["Install", "/update/"],
    ["Apps", "/apps/"],
    ["Files", "/files/"],
    ["Pulse Plotter", "/pulse-plotter/"],
    ["CLI", "/cli/"],
    ["NFC", "/nfc/"],
    ["Asset Packs", "/asset-packs/"],
    ["Paint", "/paint/"],
    ["Demo", "/demo/"],
    ["VGM Viewer", "/vgm/"],
  ];

  const cards = [...section.querySelectorAll("a.tool-card")];
  assert.equal(cards.length, expected.length, "lists all 10 browser utilities");

  for (const [title, href] of expected) {
    const card = cards.find((el) => el.getAttribute("href") === href);
    assert.ok(card, `Browser tools directory links to ${href}`);
    assert.equal(card.querySelector(".tool-card-title")?.textContent.trim(), title);
    const desc = card.querySelector(".tool-card-desc")?.textContent.trim() || "";
    assert.ok(desc.length >= 20, `${title} card includes a meaningful description`);
  }
});
