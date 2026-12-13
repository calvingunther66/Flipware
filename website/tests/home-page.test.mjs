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

function openHomePage({ clipboard } = {}) {
  const dom = new JSDOM(html, { url: "https://flipware-fw.dev/" });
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

  const runPendingTimeouts = () => {
    for (const entry of timers) {
      if (!entry.cleared) {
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
});

test("copy button announces success, tracks analytics, and resets after 1500ms", async () => {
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
  assert.equal(status.textContent, "Build commands copied to clipboard");
  assert.equal(timers.length, 1);
  assert.equal(timers[0].ms, 1500);

  const copyEvents = window.dataLayer.filter(
    (args) => args[0] === "event" && args[1] === "copy_command"
  );
  assert.equal(copyEvents.length, 1);
  assert.equal(copyEvents[0][2].command, "build-cmd");

  runPendingTimeouts();
  assert.equal(btn.textContent, "Copy");
  assert.equal(status.textContent, "");
});

test("rapid copy clicks clear the previous reset timer", async () => {
  const { document, timers } = openHomePage({
    clipboard: {
      writeText: async () => {},
    },
  });

  const btn = document.querySelector('#build [data-copy="build-cmd"]');
  const status = document.querySelector("#build [data-copy-status]");

  btn.click();
  await Promise.resolve();
  await Promise.resolve();
  assert.equal(timers.length, 1);
  assert.equal(timers[0].cleared, false);

  btn.click();
  await Promise.resolve();
  await Promise.resolve();
  assert.equal(timers.length, 2);
  assert.equal(timers[0].cleared, true);
  assert.equal(timers[1].cleared, false);
  assert.equal(btn.textContent, "Copied");
  assert.equal(status.textContent, "Build commands copied to clipboard");
});

test("missing navigator.clipboard announces copy failure without throwing", () => {
  const { document } = openHomePage({ clipboard: undefined });
  const btn = document.querySelector('#build [data-copy="build-cmd"]');
  const status = document.querySelector("#build [data-copy-status]");

  assert.doesNotThrow(() => btn.click());
  assert.equal(btn.textContent, "Copy");
  assert.equal(status.textContent, "Copy failed. Select and copy the commands manually.");
});

test("rejected clipboard write announces copy failure and resets button text", async () => {
  const { document } = openHomePage({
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
  assert.equal(status.textContent, "Copy failed. Select and copy the commands manually.");
});
