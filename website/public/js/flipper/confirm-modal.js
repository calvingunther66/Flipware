// Shared accessible <dialog> confirmation modal helper for Flipware web tools.
// Matches the #confirm-dialog pattern in /files/, traps Tab focus inside the
// dialog, supports Escape to cancel, and restores focus to the trigger control.
// SPDX-License-Identifier: GPL-3.0-or-later

import { isFocusable } from "./focus.js";

const FOCUSABLE_SELECTOR =
  'button:not([disabled]), [href], input:not([disabled]), select:not([disabled]), textarea:not([disabled]), [tabindex]:not([tabindex="-1"])';

function getDialogFocusables(dialog) {
  return [...dialog.querySelectorAll(FOCUSABLE_SELECTOR)].filter((el) => isFocusable(el));
}

/**
 * Create a reusable confirmation controller bound to a #confirm-dialog element.
 */
export function createConfirmModal({
  dialog,
  titleEl = null,
  messageEl = null,
  cancelBtn,
  okBtn,
  dialogFocus,
  preservePrimaryOnDanger = false,
}) {
  let activeCleanup = null;

  function confirmAction({
    title,
    message,
    confirmText,
    danger = false,
    trigger = null,
    focusKey = null,
    container = null,
    fallback = null,
  } = {}) {
    if (!dialog || !cancelBtn || !okBtn) {
      return Promise.resolve(false);
    }
    if (activeCleanup) {
      activeCleanup(false);
    }

    if (titleEl && title !== undefined) {
      titleEl.textContent = title;
    }
    if (messageEl && message !== undefined) {
      messageEl.textContent = message;
    }
    if (confirmText !== undefined) {
      okBtn.textContent = confirmText;
    }
    okBtn.classList.toggle("btn-danger", Boolean(danger));
    if (!preservePrimaryOnDanger) {
      okBtn.classList.toggle("primary", !danger);
    }

    return new Promise((resolve) => {
      let settled = false;

      const finish = (result) => {
        if (settled) return;
        settled = true;
        activeCleanup = null;
        okBtn.removeEventListener("click", onOk);
        cancelBtn.removeEventListener("click", onCancel);
        dialog.removeEventListener("cancel", onCancel);
        dialog.removeEventListener("keydown", onKeyDown);
        dialog.removeEventListener("click", onBackdropClick);
        dialogFocus.close(dialog, { fallback });
        resolve(result);
      };

      const onOk = () => finish(true);
      const onCancel = (e) => {
        if (e && e.type === "cancel") e.preventDefault();
        finish(false);
      };
      const onBackdropClick = (e) => {
        if (e.target === dialog) finish(false);
      };
      const onKeyDown = (e) => {
        if (e.key === "Escape") {
          e.preventDefault();
          e.stopPropagation();
          finish(false);
          return;
        }
        if (e.key !== "Tab") return;
        const focusables = getDialogFocusables(dialog);
        if (!focusables.length) return;
        const doc = dialog.ownerDocument || document;
        const active = doc.activeElement;
        const first = focusables[0];
        const last = focusables[focusables.length - 1];
        if (e.shiftKey) {
          if (active === first || !dialog.contains(active)) {
            e.preventDefault();
            last.focus();
          }
        } else if (active === last || !dialog.contains(active)) {
          e.preventDefault();
          first.focus();
        }
      };

      activeCleanup = finish;
      okBtn.addEventListener("click", onOk);
      cancelBtn.addEventListener("click", onCancel);
      dialog.addEventListener("cancel", onCancel);
      dialog.addEventListener("keydown", onKeyDown);
      dialog.addEventListener("click", onBackdropClick);

      dialogFocus.open(dialog, { trigger, focusKey, container });
      if (isFocusable(cancelBtn)) {
        cancelBtn.focus();
      }
    });
  }

  confirmAction.cancel = () => {
    if (activeCleanup) {
      activeCleanup(false);
    }
  };

  return confirmAction;
}
