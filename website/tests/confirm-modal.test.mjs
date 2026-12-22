// Unit tests for website/public/js/flipper/confirm-modal.js
import { test } from "node:test";
import assert from "node:assert/strict";
import { JSDOM } from "jsdom";
import { createDialogFocus } from "../public/js/flipper/focus.js";
import { createConfirmModal } from "../public/js/flipper/confirm-modal.js";

function setupDialogDom(dialogHtml) {
  const dom = new JSDOM(
    `<!doctype html><html><body>
      <button id="trigger" type="button">Trigger</button>
      <button id="fallback" type="button">Fallback</button>
      ${dialogHtml}
    </body></html>`,
    { url: "https://flipware-fw.dev/" },
  );
  const { window } = dom;
  const doc = window.document;
  const dialog = doc.getElementById("confirm-dialog");
  if (dialog) {
    dialog.showModal = function showModal() {
      this.open = true;
      this.setAttribute("open", "");
    };
    dialog.close = function close() {
      this.open = false;
      this.removeAttribute("open");
    };
  }
  return { window, doc, dialog };
}

test("createConfirmModal updates dynamic text, toggles primary/btn-danger, and resolves true/false", async () => {
  const { doc, dialog } = setupDialogDom(`
    <dialog id="confirm-dialog">
      <h2 id="confirm-title">Confirm</h2>
      <p id="confirm-message"></p>
      <button id="confirm-cancel" type="button" class="btn">Cancel</button>
      <button id="confirm-ok" type="button" class="btn primary">Confirm</button>
    </dialog>
  `);
  const trigger = doc.getElementById("trigger");
  const titleEl = doc.getElementById("confirm-title");
  const messageEl = doc.getElementById("confirm-message");
  const cancelBtn = doc.getElementById("confirm-cancel");
  const okBtn = doc.getElementById("confirm-ok");
  const dialogFocus = createDialogFocus({ fallback: () => doc.getElementById("fallback") });

  const confirmAction = createConfirmModal({
    dialog,
    titleEl,
    messageEl,
    cancelBtn,
    okBtn,
    dialogFocus,
  });

  trigger.focus();
  const p1 = confirmAction({
    title: "Delete file?",
    message: "Permanent action",
    confirmText: "Delete",
    danger: true,
  });

  assert.equal(dialog.open, true);
  assert.equal(titleEl.textContent, "Delete file?");
  assert.equal(messageEl.textContent, "Permanent action");
  assert.equal(okBtn.textContent, "Delete");
  assert.equal(okBtn.classList.contains("btn-danger"), true);
  assert.equal(okBtn.classList.contains("primary"), false);
  assert.equal(doc.activeElement, cancelBtn, "Cancel receives initial focus");

  okBtn.click();
  assert.equal(await p1, true);
  assert.equal(dialog.open, false);
  assert.equal(doc.activeElement, trigger, "focus restored to trigger");

  // Non-danger call restores primary and removes btn-danger
  const p2 = confirmAction({
    title: "Proceed?",
    message: "Safe action",
    confirmText: "Continue",
    danger: false,
  });
  assert.equal(okBtn.classList.contains("btn-danger"), false);
  assert.equal(okBtn.classList.contains("primary"), true);
  cancelBtn.click();
  assert.equal(await p2, false);
});

test("createConfirmModal preserves static markup when titleEl/messageEl are omitted and called with no args", async () => {
  const { doc, dialog } = setupDialogDom(`
    <dialog id="confirm-dialog">
      <h2 id="confirm-title">Clear .mfkey32.log?</h2>
      <p id="confirm-message">Delete <code>/ext/nfc/.mfkey32.log</code> and keep <code>/ext/nfc/assets/mf_classic_dict_user.nfc</code>.</p>
      <button id="confirm-cancel" type="button" class="btn">Cancel</button>
      <button id="confirm-ok" type="button" class="btn primary">Delete log</button>
    </dialog>
  `);
  const trigger = doc.getElementById("trigger");
  const cancelBtn = doc.getElementById("confirm-cancel");
  const okBtn = doc.getElementById("confirm-ok");
  const dialogFocus = createDialogFocus({ fallback: () => doc.getElementById("fallback") });

  const confirmDelete = createConfirmModal({
    dialog,
    cancelBtn,
    okBtn,
    dialogFocus,
  });

  trigger.focus();
  const pending = confirmDelete();

  assert.equal(dialog.open, true);
  assert.equal(doc.getElementById("confirm-title").textContent, "Clear .mfkey32.log?");
  const codes = [...doc.getElementById("confirm-message").querySelectorAll("code")].map(
    (c) => c.textContent,
  );
  assert.deepEqual(codes, ["/ext/nfc/.mfkey32.log", "/ext/nfc/assets/mf_classic_dict_user.nfc"]);
  assert.equal(okBtn.textContent, "Delete log");
  assert.equal(okBtn.classList.contains("primary"), true);
  assert.equal(okBtn.classList.contains("btn-danger"), false);
  assert.equal(doc.activeElement, cancelBtn);

  okBtn.click();
  assert.equal(await pending, true);
  assert.equal(doc.activeElement, trigger);
});

test("createConfirmModal preservePrimaryOnDanger keeps primary alongside btn-danger", async () => {
  const { doc, dialog } = setupDialogDom(`
    <dialog id="confirm-dialog">
      <h2 id="confirm-title">Confirm</h2>
      <p id="confirm-message"></p>
      <button id="confirm-cancel" type="button" class="btn">Cancel</button>
      <button id="confirm-ok" type="button" class="btn primary">Confirm</button>
    </dialog>
  `);
  const okBtn = doc.getElementById("confirm-ok");
  const cancelBtn = doc.getElementById("confirm-cancel");
  const dialogFocus = createDialogFocus({ fallback: () => doc.getElementById("fallback") });

  const confirmAction = createConfirmModal({
    dialog,
    titleEl: doc.getElementById("confirm-title"),
    messageEl: doc.getElementById("confirm-message"),
    cancelBtn,
    okBtn,
    dialogFocus,
    preservePrimaryOnDanger: true,
  });

  const p1 = confirmAction({
    title: "Factory reset?",
    message: "Erases /int",
    confirmText: "Factory reset",
    danger: true,
  });
  assert.equal(okBtn.classList.contains("primary"), true);
  assert.equal(okBtn.classList.contains("btn-danger"), true);
  cancelBtn.click();
  assert.equal(await p1, false);

  const p2 = confirmAction({
    title: "Reboot?",
    message: "Restarts OS",
    confirmText: "Reboot",
    danger: false,
  });
  assert.equal(okBtn.classList.contains("primary"), true);
  assert.equal(okBtn.classList.contains("btn-danger"), false);
  cancelBtn.click();
  assert.equal(await p2, false);
});

test("createConfirmModal .cancel() resolves active promise to false, closes dialog, and detaches listeners", async () => {
  const { doc, dialog } = setupDialogDom(`
    <dialog id="confirm-dialog">
      <h2 id="confirm-title">Confirm</h2>
      <p id="confirm-message"></p>
      <button id="confirm-cancel" type="button" class="btn">Cancel</button>
      <button id="confirm-ok" type="button" class="btn primary">Confirm</button>
    </dialog>
  `);
  const trigger = doc.getElementById("trigger");
  const okBtn = doc.getElementById("confirm-ok");
  const cancelBtn = doc.getElementById("confirm-cancel");
  const dialogFocus = createDialogFocus({ fallback: () => doc.getElementById("fallback") });

  const confirmAction = createConfirmModal({
    dialog,
    titleEl: doc.getElementById("confirm-title"),
    messageEl: doc.getElementById("confirm-message"),
    cancelBtn,
    okBtn,
    dialogFocus,
  });

  // Safe no-op when inactive
  confirmAction.cancel();
  assert.equal(dialog.open, false);

  trigger.focus();
  const pending = confirmAction({
    title: "Reboot DFU?",
    message: "Enters DFU mode",
    confirmText: "Reboot DFU",
  });
  assert.equal(dialog.open, true);

  let removedCount = 0;
  const origOkRemove = okBtn.removeEventListener.bind(okBtn);
  okBtn.removeEventListener = (...args) => {
    removedCount++;
    return origOkRemove(...args);
  };

  confirmAction.cancel();
  assert.equal(await pending, false);
  assert.equal(dialog.open, false);
  assert.equal(doc.activeElement, trigger);
  assert.equal(removedCount, 1, "okBtn listener was detached");

  // Re-opening while active cleans up the previous promise with false
  const first = confirmAction({ title: "First", message: "1", confirmText: "One" });
  const second = confirmAction({ title: "Second", message: "2", confirmText: "Two" });
  assert.equal(await first, false);
  assert.equal(doc.getElementById("confirm-title").textContent, "Second");
  okBtn.click();
  assert.equal(await second, true);
});

test("createConfirmModal traps Tab/Shift+Tab and dismisses on Escape and backdrop click", async () => {
  const { window, doc, dialog } = setupDialogDom(`
    <dialog id="confirm-dialog">
      <h2 id="confirm-title">Confirm</h2>
      <p id="confirm-message">Message</p>
      <button id="confirm-cancel" type="button" class="btn">Cancel</button>
      <button id="confirm-ok" type="button" class="btn primary">OK</button>
    </dialog>
  `);
  const trigger = doc.getElementById("trigger");
  const cancelBtn = doc.getElementById("confirm-cancel");
  const okBtn = doc.getElementById("confirm-ok");
  const dialogFocus = createDialogFocus({ fallback: () => doc.getElementById("fallback") });

  const confirmAction = createConfirmModal({
    dialog,
    titleEl: doc.getElementById("confirm-title"),
    messageEl: doc.getElementById("confirm-message"),
    cancelBtn,
    okBtn,
    dialogFocus,
  });

  // 1. Tab & Shift+Tab wrapping + Escape dismissal
  trigger.focus();
  const pEsc = confirmAction({ title: "Trap test", message: "Check Tab", confirmText: "OK" });
  assert.equal(doc.activeElement, cancelBtn);

  // Shift+Tab from first (Cancel) wraps to last (OK)
  const shiftTab = new window.KeyboardEvent("keydown", {
    key: "Tab",
    shiftKey: true,
    bubbles: true,
    cancelable: true,
  });
  dialog.dispatchEvent(shiftTab);
  assert.equal(shiftTab.defaultPrevented, true);
  assert.equal(doc.activeElement, okBtn);

  // Tab from last (OK) wraps to first (Cancel)
  const fwdTab = new window.KeyboardEvent("keydown", {
    key: "Tab",
    shiftKey: false,
    bubbles: true,
    cancelable: true,
  });
  dialog.dispatchEvent(fwdTab);
  assert.equal(fwdTab.defaultPrevented, true);
  assert.equal(doc.activeElement, cancelBtn);

  // Escape dismisses and restores focus
  const esc = new window.KeyboardEvent("keydown", {
    key: "Escape",
    bubbles: true,
    cancelable: true,
  });
  dialog.dispatchEvent(esc);
  assert.equal(esc.defaultPrevented, true);
  assert.equal(await pEsc, false);
  assert.equal(dialog.open, false);
  assert.equal(doc.activeElement, trigger);

  // 2. Backdrop click dismisses; clicks on inner content do not
  trigger.focus();
  const pBackdrop = confirmAction({
    title: "Backdrop test",
    message: "Click outside",
    confirmText: "OK",
  });
  doc.getElementById("confirm-message").click();
  assert.equal(dialog.open, true, "clicking inner element does not dismiss");

  dialog.dispatchEvent(new window.MouseEvent("click", { bubbles: true }));
  assert.equal(await pBackdrop, false);
  assert.equal(dialog.open, false);
  assert.equal(doc.activeElement, trigger);
});
