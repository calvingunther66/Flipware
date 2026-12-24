import { announcePolite } from "./a11y-announce.js";

export const BUG_REPORT_URL =
  "https://github.com/calvingunther66/Flipware/issues/new?template=01_bug_report.yml";

function createToolbar(doc) {
  const actions = doc.createElement("div");
  actions.className = "log-actions";

  const status = doc.createElement("span");
  status.id = "log-status";
  status.className = "small";
  status.setAttribute("role", "status");
  status.setAttribute("aria-live", "polite");

  const copyBtn = doc.createElement("button");
  copyBtn.type = "button";
  copyBtn.className = "btn-inline";
  copyBtn.id = "copy-log";
  copyBtn.textContent = "Copy log";

  const downloadBtn = doc.createElement("button");
  downloadBtn.type = "button";
  downloadBtn.className = "btn-inline";
  downloadBtn.id = "download-log";
  downloadBtn.textContent = "Download log";

  const reportLink = doc.createElement("a");
  reportLink.className = "btn-inline";
  reportLink.id = "report-issue";
  reportLink.href = BUG_REPORT_URL;
  reportLink.target = "_blank";
  reportLink.rel = "noopener";
  reportLink.textContent = "Report issue";

  actions.append(status, copyBtn, downloadBtn, reportLink);
  return actions;
}

function ensureToolbar(details, logEl) {
  const doc = details.ownerDocument;
  let actions = details.querySelector(".log-actions");
  if (!actions) {
    actions = createToolbar(doc);
    details.insertBefore(actions, logEl);
  }

  let status = details.querySelector("#log-status");
  if (!status) {
    status = doc.createElement("span");
    status.id = "log-status";
    status.className = "small";
    status.setAttribute("role", "status");
    status.setAttribute("aria-live", "polite");
    actions.prepend(status);
  }

  let copyBtn = details.querySelector("#copy-log");
  if (!copyBtn) {
    copyBtn = doc.createElement("button");
    copyBtn.type = "button";
    copyBtn.className = "btn-inline";
    copyBtn.id = "copy-log";
    copyBtn.textContent = "Copy log";
    actions.append(copyBtn);
  }

  let downloadBtn = details.querySelector("#download-log");
  if (!downloadBtn) {
    downloadBtn = doc.createElement("button");
    downloadBtn.type = "button";
    downloadBtn.className = "btn-inline";
    downloadBtn.id = "download-log";
    downloadBtn.textContent = "Download log";
    actions.append(downloadBtn);
  }

  let reportLink = details.querySelector("#report-issue");
  if (!reportLink) {
    reportLink = doc.createElement("a");
    reportLink.className = "btn-inline";
    reportLink.id = "report-issue";
    reportLink.textContent = "Report issue";
    actions.append(reportLink);
  }
  reportLink.href = BUG_REPORT_URL;
  reportLink.target = "_blank";
  reportLink.rel = "noopener";

  return { status, copyBtn, downloadBtn, reportLink };
}

function hasOpenModalDialog(doc) {
  if (!doc || typeof doc.querySelector !== "function") return false;
  try {
    if (doc.querySelector("dialog:modal")) return true;
  } catch {
    // JSDOM and older engines may not support the :modal pseudo-class.
  }
  return Boolean(doc.querySelector("dialog[open] > [data-a11y-announce]"));
}

export function initLogToolbar({ filename = "flipware-log.txt", doc = document } = {}) {
  const logEl = doc.getElementById("log");
  if (!logEl) return null;
  const details = logEl.closest("details.log");
  if (!details) return null;

  const { status, copyBtn, downloadBtn, reportLink } = ensureToolbar(details, logEl);

  async function copyLog() {
    const text = logEl.textContent || "";
    const nav = typeof navigator !== "undefined" ? navigator : null;
    if (nav && nav.clipboard && typeof nav.clipboard.writeText === "function") {
      try {
        await nav.clipboard.writeText(text);
        if (status) status.textContent = "Copied.";
        return true;
      } catch {
        // Fall through to unavailable status below.
      }
    }
    if (status) status.textContent = "Copy unavailable — use Download log.";
    return false;
  }

  function downloadLog() {
    const text = logEl.textContent || "";
    const blob = new Blob([text], { type: "text/plain;charset=utf-8" });
    const url = URL.createObjectURL(blob);
    const a = doc.createElement("a");
    a.href = url;
    a.download = filename;
    doc.body.append(a);
    a.click();
    a.remove();
    URL.revokeObjectURL(url);
    if (status) status.textContent = "Downloaded.";
    if (!details.open || hasOpenModalDialog(doc)) {
      announcePolite(`Downloaded ${filename}.`, { force: true });
    }
  }

  if (details.dataset.logToolbarBound !== "1") {
    details.dataset.logToolbarBound = "1";
    copyBtn.addEventListener("click", copyLog);
    downloadBtn.addEventListener("click", downloadLog);
  }

  return { copyLog, downloadLog, status, copyBtn, downloadBtn, reportLink };
}
