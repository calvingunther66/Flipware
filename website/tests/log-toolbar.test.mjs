import { test } from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { JSDOM } from "jsdom";

import {
  clearAnnouncements,
  popAnnouncementHost,
  pushAnnouncementHost,
} from "../public/js/a11y-announce.js";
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
    clearAnnouncements();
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

test("copyLog reports unavailable when clipboard is missing or writeText rejects", async () => {
  const rejectedDom = createDom(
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
    const api = initLogToolbar({ filename: "test.txt", doc: rejectedDom.doc });
    const ok = await api.copyLog();
    assert.equal(ok, false);
    assert.equal(
      rejectedDom.doc.getElementById("log-status").textContent,
      "Copy unavailable — use Download log.",
    );
    assert.equal(
      rejectedDom.doc.querySelectorAll("textarea").length,
      0,
      "creates no temporary textarea",
    );
  } finally {
    rejectedDom.cleanup();
  }

  const missingDom = createDom(
    `<details class="log"><summary>Details</summary><pre id="log">line 2\n</pre></details>`,
  );
  try {
    const api = initLogToolbar({ filename: "test.txt", doc: missingDom.doc });
    const ok = await api.copyLog();
    assert.equal(ok, false);
    assert.equal(
      missingDom.doc.getElementById("log-status").textContent,
      "Copy unavailable — use Download log.",
    );
    assert.equal(
      missingDom.doc.querySelectorAll("textarea").length,
      0,
      "creates no temporary textarea",
    );
  } finally {
    missingDom.cleanup();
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

test("downloadLog announces via modal live region when collapsed or modal is open, repeats on consecutive clicks, and avoids duplicates when expanded", async () => {
  const { doc, cleanup } = createDom(`
    <details class="log">
      <summary>Details</summary>
      <pre id="log"></pre>
    </details>
    <dialog id="test-modal" open></dialog>
  `);
  const origCreate = URL.createObjectURL;
  const origRevoke = URL.revokeObjectURL;
  URL.createObjectURL = () => "blob:mock-announce";
  URL.revokeObjectURL = () => {};

  const origCreateElement = doc.createElement.bind(doc);
  doc.createElement = (tag, ...rest) => {
    const el = origCreateElement(tag, ...rest);
    if (String(tag).toLowerCase() === "a") {
      el.click = () => {};
    }
    return el;
  };

  try {
    const details = doc.querySelector("details.log");
    const dialog = doc.getElementById("test-modal");
    const api = initLogToolbar({ filename: "flipware-installer-log.txt", doc });

    // 1. Collapsed details.log with an active modal host routes to the modal live region
    pushAnnouncementHost(dialog);
    await new Promise((r) => setTimeout(r, 70));

    const modalPolite = dialog.querySelector('[data-a11y-announce="polite"]');
    assert.ok(modalPolite, "modal polite live region mounted");

    api.downloadLog();
    assert.equal(doc.getElementById("log-status").textContent, "Downloaded.");
    assert.equal(modalPolite.textContent, "Downloaded flipware-installer-log.txt.");

    // 2. Consecutive click re-announces via { force: true } clear-and-reinsert
    api.downloadLog();
    assert.equal(modalPolite.textContent, "", "force clears existing text before re-inserting");
    await Promise.resolve();
    assert.equal(modalPolite.textContent, "Downloaded flipware-installer-log.txt.");

    // 3. Open details.log while modal dialog is still open still announces via modal host
    details.open = true;
    api.downloadLog();
    assert.equal(
      modalPolite.textContent,
      "",
      "re-announces in modal even when details.log is open",
    );
    await Promise.resolve();
    assert.equal(modalPolite.textContent, "Downloaded flipware-installer-log.txt.");

    // 4. Expanded details.log with no modal open avoids duplicate announcePolite()
    popAnnouncementHost(dialog);
    dialog.removeAttribute("open");
    clearAnnouncements();

    api.downloadLog();
    await new Promise((r) => setTimeout(r, 70));
    assert.equal(doc.getElementById("log-status").textContent, "Downloaded.");
    assert.equal(
      doc.getElementById("a11y-announce-polite")?.textContent || "",
      "",
      "does not duplicate announcement when details.log is open without a modal",
    );

    // 5. Collapsed details.log with no modal open announces via body live region
    details.open = false;
    api.downloadLog();
    await new Promise((r) => setTimeout(r, 70));
    assert.equal(
      doc.getElementById("a11y-announce-polite")?.textContent,
      "Downloaded flipware-installer-log.txt.",
    );
  } finally {
    URL.createObjectURL = origCreate;
    URL.revokeObjectURL = origRevoke;
    cleanup();
  }
});
