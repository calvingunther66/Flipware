import { test } from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { JSDOM } from "jsdom";

import { initLogToolbar, BUG_REPORT_URL } from "../public/js/log-toolbar.js";

const here = path.dirname(fileURLToPath(import.meta.url));
const publicDir = path.join(here, "../public");

function createDom(bodyHtml, { clipboard = undefined } = {}) {
  const dom = new JSDOM(`<!doctype html><html><body>${bodyHtml}</body></html>`, {
    url: "https://flipware-fw.dev/files/",
  });
  const { window } = dom;
  const origDoc = globalThis.document;
  const origNav = Object.getOwnPropertyDescriptor(globalThis, "navigator");

  globalThis.document = window.document;
  Object.defineProperty(globalThis, "navigator", {
    value: clipboard !== undefined ? { clipboard } : {},
    configurable: true,
    writable: true,
  });

  const cleanup = () => {
    globalThis.document = origDoc;
    if (origNav) Object.defineProperty(globalThis, "navigator", origNav);
    dom.window.close();
  };

  return { dom, window, doc: window.document, cleanup };
}

test("initLogToolbar injects controls into a bare details.log and sets bug report link attributes", () => {
  const { doc, cleanup } = createDom(`
    <details class="log">
      <summary>Details for bug reports</summary>
      <pre id="log" tabindex="0" role="region" aria-label="Bug report log"></pre>
    </details>
  `);
  try {
    const api = initLogToolbar({ filename: "flipware-files-log.txt", doc });
    assert.ok(api, "returns toolbar API");
    assert.ok(doc.querySelector(".log-actions"), "renders .log-actions");
    assert.equal(doc.getElementById("log-status").getAttribute("role"), "status");
    assert.equal(doc.getElementById("log-status").getAttribute("aria-live"), "polite");
    assert.equal(doc.getElementById("copy-log").textContent, "Copy log");
    assert.equal(doc.getElementById("download-log").textContent, "Download log");
    const report = doc.getElementById("report-issue");
    assert.equal(report.textContent, "Report issue");
    assert.equal(report.getAttribute("href"), BUG_REPORT_URL);
    assert.equal(report.getAttribute("target"), "_blank");
    assert.equal(report.getAttribute("rel"), "noopener");
  } finally {
    cleanup();
  }
});

test("copyLog uses navigator.clipboard.writeText and handles empty logs cleanly", async () => {
  const copied = [];
  const { doc, cleanup } = createDom(
    `<details class="log"><summary>Details</summary><pre id="log"></pre></details>`,
    {
      clipboard: {
        writeText: async (text) => {
          copied.push(text);
        },
      },
    },
  );
  try {
    const api = initLogToolbar({ filename: "test.txt", doc });
    // Empty log copy
    await api.copyLog();
    assert.deepEqual(copied, [""]);
    assert.equal(doc.getElementById("log-status").textContent, "Copied.");

    // Populated log copy
    doc.getElementById("log").textContent = "[12:00:00] info: hello\n";
    await api.copyLog();
    assert.deepEqual(copied, ["", "[12:00:00] info: hello\n"]);
    assert.equal(doc.getElementById("log-status").textContent, "Copied.");
  } finally {
    cleanup();
  }
});

test("copyLog falls back to document.execCommand when clipboard is missing or rejects", async () => {
  const { doc, cleanup } = createDom(
    `<details class="log"><summary>Details</summary><pre id="log">line 1\n</pre></details>`,
    {
      clipboard: {
        writeText: async () => {
          throw new Error("clipboard denied");
        },
      },
    },
  );
  try {
    let execCalls = 0;
    doc.execCommand = (cmd) => {
      execCalls += 1;
      assert.equal(cmd, "copy");
      return true;
    };
    const api = initLogToolbar({ filename: "test.txt", doc });
    const ok = await api.copyLog();
    assert.equal(ok, true);
    assert.equal(execCalls, 1);
    assert.equal(doc.getElementById("log-status").textContent, "Copied.");
    assert.equal(doc.querySelectorAll("textarea").length, 0, "removes temporary textarea");

    // When execCommand returns false, shows fallback message.
    doc.execCommand = () => false;
    const failed = await api.copyLog();
    assert.equal(failed, false);
    assert.equal(
      doc.getElementById("log-status").textContent,
      "Copy unavailable — use Download log.",
    );

    // When execCommand is missing, shows fallback message without throwing.
    delete doc.execCommand;
    const missing = await api.copyLog();
    assert.equal(missing, false);
    assert.equal(
      doc.getElementById("log-status").textContent,
      "Copy unavailable — use Download log.",
    );
  } finally {
    cleanup();
  }
});

test("downloadLog exports with configured filename and handles empty log cleanly", async () => {
  const { doc, cleanup } = createDom(
    `<details class="log"><summary>Details</summary><pre id="log"></pre></details>`,
  );
  const origCreate = URL.createObjectURL;
  const origRevoke = URL.revokeObjectURL;
  const blobs = [];
  const revoked = [];
  const downloads = [];

  URL.createObjectURL = (blob) => {
    blobs.push(blob);
    return `blob:mock-${blobs.length}`;
  };
  URL.revokeObjectURL = (url) => {
    revoked.push(url);
  };

  const origCreateElement = doc.createElement.bind(doc);
  doc.createElement = (tag, ...rest) => {
    const el = origCreateElement(tag, ...rest);
    if (String(tag).toLowerCase() === "a") {
      el.click = () => {
        downloads.push({ href: el.href, download: el.download });
      };
    }
    return el;
  };

  try {
    initLogToolbar({ filename: "flipware-cli-log.txt", doc });

    // Empty log download
    doc.getElementById("download-log").click();
    assert.equal(blobs.length, 1);
    assert.equal(await blobs[0].text(), "");
    assert.deepEqual(downloads[0], { href: "blob:mock-1", download: "flipware-cli-log.txt" });
    assert.equal(revoked[0], "blob:mock-1");
    assert.equal(doc.getElementById("log-status").textContent, "Downloaded.");

    // Non-empty log download
    doc.getElementById("log").textContent = "webserial_supported: true\n";
    doc.getElementById("download-log").click();
    assert.equal(blobs.length, 2);
    assert.equal(await blobs[1].text(), "webserial_supported: true\n");
    assert.deepEqual(downloads[1], { href: "blob:mock-2", download: "flipware-cli-log.txt" });
    assert.equal(revoked[1], "blob:mock-2");
  } finally {
    URL.createObjectURL = origCreate;
    URL.revokeObjectURL = origRevoke;
    cleanup();
  }
});

test("all five web tool pages include the log toolbar and faq includes #sd-card", () => {
  const toolPages = [
    "update/index.html",
    "files/index.html",
    "apps/index.html",
    "asset-packs/index.html",
    "cli/index.html",
  ];
  for (const rel of toolPages) {
    const html = fs.readFileSync(path.join(publicDir, rel), "utf8");
    const doc = new JSDOM(html, { url: `https://flipware-fw.dev/${rel}` }).window.document;
    const details = doc.querySelector("details.log");
    assert.ok(details, `${rel}: has details.log`);
    assert.ok(details.querySelector("#log-status"), `${rel}: has #log-status`);
    assert.ok(details.querySelector("#copy-log"), `${rel}: has #copy-log`);
    assert.ok(details.querySelector("#download-log"), `${rel}: has #download-log`);
    const report = details.querySelector("#report-issue");
    assert.ok(report, `${rel}: has #report-issue`);
    assert.equal(
      report.getAttribute("href"),
      BUG_REPORT_URL,
      `${rel}: #report-issue points to bug report template`,
    );
    assert.equal(report.getAttribute("target"), "_blank", `${rel}: #report-issue opens in new tab`);
    assert.equal(report.getAttribute("rel"), "noopener", `${rel}: #report-issue sets rel=noopener`);
    const logEl = details.querySelector("#log");
    assert.equal(logEl.getAttribute("tabindex"), "0", `${rel}: #log tabindex=0`);
    assert.equal(logEl.getAttribute("role"), "region", `${rel}: #log role=region`);
    assert.equal(logEl.getAttribute("aria-label"), "Bug report log", `${rel}: #log aria-label`);
  }

  const faqHtml = fs.readFileSync(path.join(publicDir, "faq/index.html"), "utf8");
  const faqDoc = new JSDOM(faqHtml, { url: "https://flipware-fw.dev/faq/" }).window.document;
  const sdFaq = faqDoc.getElementById("sd-card");
  assert.ok(sdFaq, "faq/index.html has #sd-card");
  assert.match(sdFaq.textContent, /reseat/i);
  assert.match(sdFaq.textContent, /FAT32/);
  assert.match(sdFaq.textContent, /Re-check SD/);
});
