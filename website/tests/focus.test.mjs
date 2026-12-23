// Unit tests for website/public/js/flipper/focus.js
import { test } from "node:test";
import assert from "node:assert/strict";
import { JSDOM } from "jsdom";
import {
  transferFocus,
  setDisabledWithFocus,
  setBusyButtonState,
  setHiddenWithFocus,
  captureFocusKey,
  restoreFocusKey,
  isFocusable,
  createDialogFocus,
  preserveFocus,
} from "../public/js/flipper/focus.js";
import { announcePolite, announceAssertive } from "../public/js/a11y-announce.js";

function makeDom(bodyHtml) {
  const dom = new JSDOM(`<!doctype html><html><body>${bodyHtml}</body></html>`, {
    url: "https://flipware-fw.dev/",
  });
  return dom.window.document;
}

test("transferFocus moves focus when activeElement is fromEl or inside fromEl", () => {
  const doc = makeDom(`
    <div id="from-wrap"><button id="from-btn">From</button></div>
    <button id="to-btn">To</button>
    <button id="other-btn">Other</button>
  `);
  const fromWrap = doc.getElementById("from-wrap");
  const fromBtn = doc.getElementById("from-btn");
  const toBtn = doc.getElementById("to-btn");

  // Direct match
  fromBtn.focus();
  assert.equal(doc.activeElement, fromBtn);
  assert.equal(transferFocus(fromBtn, toBtn), true);
  assert.equal(doc.activeElement, toBtn);

  // Descendant match
  fromBtn.focus();
  assert.equal(transferFocus(fromWrap, toBtn), true);
  assert.equal(doc.activeElement, toBtn);
});

test("transferFocus is a no-op when focus is elsewhere or target is hidden/disabled", () => {
  const doc = makeDom(`
    <button id="from-btn">From</button>
    <button id="to-btn">To</button>
    <button id="disabled-btn" disabled>Disabled</button>
    <div hidden><button id="hidden-child">Hidden</button></div>
    <input id="search" type="search">
  `);
  const fromBtn = doc.getElementById("from-btn");
  const toBtn = doc.getElementById("to-btn");
  const disabledBtn = doc.getElementById("disabled-btn");
  const hiddenChild = doc.getElementById("hidden-child");
  const search = doc.getElementById("search");

  // Focus elsewhere
  search.focus();
  assert.equal(transferFocus(fromBtn, toBtn), false);
  assert.equal(doc.activeElement, search);

  // Target disabled
  fromBtn.focus();
  assert.equal(transferFocus(fromBtn, disabledBtn), false);
  assert.equal(doc.activeElement, fromBtn);

  // Target inside hidden ancestor
  assert.equal(transferFocus(fromBtn, hiddenChild), false);
  assert.equal(doc.activeElement, fromBtn);

  // Target hidden directly
  toBtn.hidden = true;
  assert.equal(transferFocus(fromBtn, toBtn), false);
  assert.equal(doc.activeElement, fromBtn);
});

test("captureFocusKey and restoreFocusKey restore matching keys (including special characters) and fall back safely", () => {
  const doc = makeDom(`
    <div id="container">
      <button id="b1" data-focus-key='entry:/ext/my "file" [1].sub:download'>Download</button>
      <button id="b2" data-focus-key="entry:/ext/other.txt:delete" disabled>Delete</button>
    </div>
    <button id="fallback-hidden" hidden>Hidden Fallback</button>
    <button id="fallback-ok">Fallback</button>
    <input id="outside" type="text">
  `);
  const container = doc.getElementById("container");
  const b1 = doc.getElementById("b1");
  const b2 = doc.getElementById("b2");
  const fallbackHidden = doc.getElementById("fallback-hidden");
  const fallbackOk = doc.getElementById("fallback-ok");
  const outside = doc.getElementById("outside");

  // Capture returns null when focus is outside container
  outside.focus();
  assert.equal(captureFocusKey(container), null);

  // Capture returns key with special characters
  b1.focus();
  const key = captureFocusKey(container);
  assert.equal(key, 'entry:/ext/my "file" [1].sub:download');

  // Rebuild container and restore by key
  container.innerHTML = `<button id="b1-new" data-focus-key='entry:/ext/my "file" [1].sub:download'>Download</button>`;
  assert.equal(restoreFocusKey(container, key, fallbackOk), true);
  assert.equal(doc.activeElement, doc.getElementById("b1-new"));

  // Missing key falls back to first visible enabled fallback
  assert.equal(restoreFocusKey(container, "missing-key", [fallbackHidden, b2, fallbackOk]), true);
  assert.equal(doc.activeElement, fallbackOk);

  // Disabled matching key also falls back
  container.innerHTML = `<button data-focus-key="k-disabled" disabled>Disabled</button>`;
  assert.equal(restoreFocusKey(container, "k-disabled", fallbackOk), true);
  assert.equal(doc.activeElement, fallbackOk);
  assert.equal(isFocusable(fallbackHidden), false);
  assert.equal(isFocusable(fallbackOk), true);
});

test("createDialogFocus restores connected trigger, detached trigger by key, and fallback chain without stealing external focus", () => {
  const doc = makeDom(`
    <section id="explorer">
      <div id="list">
        <button id="edit-1" data-focus-key="entry:/ext/a.txt:edit">Edit a.txt</button>
      </div>
      <button id="fallback-btn">New folder</button>
    </section>
    <input id="outside" type="text">
    <dialog id="dlg">
      <button id="dlg-save">Save</button>
    </dialog>
  `);
  const explorer = doc.getElementById("explorer");
  const list = doc.getElementById("list");
  const fallbackBtn = doc.getElementById("fallback-btn");
  const outside = doc.getElementById("outside");
  const dlg = doc.getElementById("dlg");
  const dlgSave = doc.getElementById("dlg-save");

  const dialogFocus = createDialogFocus({
    container: () => explorer,
    fallback: () => [fallbackBtn],
  });

  // 1. Connected trigger restores directly
  const edit1 = doc.getElementById("edit-1");
  edit1.focus();
  dialogFocus.open(dlg);
  assert.equal(dlg.hasAttribute("open"), true);
  dlgSave.focus();
  assert.equal(dialogFocus.close(dlg), true);
  assert.equal(dlg.hasAttribute("open"), false);
  assert.equal(doc.activeElement, edit1);

  // 2. Detached trigger (rebuilt list) restores by data-focus-key
  edit1.focus();
  dialogFocus.open(dlg);
  dlgSave.focus();
  list.innerHTML = `<button id="edit-1-rebuilt" data-focus-key="entry:/ext/a.txt:edit">Edit a.txt</button>`;
  assert.equal(edit1.isConnected, false);
  assert.equal(dialogFocus.close(dlg), true);
  assert.equal(doc.activeElement, doc.getElementById("edit-1-rebuilt"));

  // 3. Detached trigger with removed key falls back to fallback chain
  const rebuilt = doc.getElementById("edit-1-rebuilt");
  rebuilt.focus();
  dialogFocus.open(dlg);
  dlgSave.focus();
  list.innerHTML = "";
  assert.equal(dialogFocus.close(dlg), true);
  assert.equal(doc.activeElement, fallbackBtn);

  // 4. Does not steal focus if user moved focus outside the dialog before close
  fallbackBtn.focus();
  dialogFocus.open(dlg);
  outside.focus();
  assert.equal(dialogFocus.close(dlg), false);
  assert.equal(doc.activeElement, outside);
});

test("preserveFocus restores focus by key or fallback across async rebuilds and respects external focus", async () => {
  const doc = makeDom(`
    <section id="panel">
      <button id="primary" data-focus-key="panel:primary">Primary</button>
      <div id="status"><button id="retry" data-focus-key="status:retry">Retry</button></div>
    </section>
    <input id="outside" type="text">
  `);
  const panel = doc.getElementById("panel");
  const primary = doc.getElementById("primary");
  const status = doc.getElementById("status");
  const outside = doc.getElementById("outside");

  // 1. Skips focus moves when focus started outside the container
  outside.focus();
  await preserveFocus(
    panel,
    async () => {
      status.innerHTML = `<button id="retry-2" data-focus-key="status:retry">Retry</button>`;
    },
    { fallback: () => [primary] },
  );
  assert.equal(doc.activeElement, outside);

  // 2. Restores focus to recreated keyed button after async rebuild
  const retry2 = doc.getElementById("retry-2");
  retry2.focus();
  await preserveFocus(
    panel,
    async () => {
      status.innerHTML = "";
      await Promise.resolve();
      status.innerHTML = `<button id="retry-3" data-focus-key="status:retry">Retry</button>`;
    },
    { fallback: () => [primary] },
  );
  assert.equal(doc.activeElement, doc.getElementById("retry-3"));

  // 3. Falls back to primary control when keyed button is removed on success
  doc.getElementById("retry-3").focus();
  await preserveFocus(
    panel,
    async () => {
      status.innerHTML = "Done";
    },
    { fallback: () => [primary] },
  );
  assert.equal(doc.activeElement, primary);

  // 4. Skips focus restoration if the user moved focus outside the container while async work ran
  primary.focus();
  await preserveFocus(
    panel,
    async () => {
      primary.disabled = true;
      outside.focus();
      await Promise.resolve();
      primary.disabled = false;
    },
    { fallback: () => [primary] },
  );
  assert.equal(doc.activeElement, outside);

  // 5. Still restores focus even if the async callback throws
  primary.focus();
  await assert.rejects(
    preserveFocus(
      panel,
      async () => {
        primary.disabled = true;
        await Promise.resolve();
        primary.disabled = false;
        throw new Error("boom");
      },
      { fallback: () => [primary] },
    ),
    /boom/,
  );
  assert.equal(doc.activeElement, primary);
});

test("createDialogFocus mounts modal live regions on open and pops on close event and programmatic close", async () => {
  const dom = new JSDOM(
    `<!doctype html><html><body>
      <button id="open-btn">Open</button>
      <dialog id="dlg"><button id="dlg-close">Close</button></dialog>
    </body></html>`,
    { url: "https://flipware-fw.dev/" },
  );
  const { window } = dom;
  const doc = window.document;
  const prev = { window: globalThis.window, document: globalThis.document };
  Object.assign(globalThis, { window, document: doc });
  const waitReady = () => new Promise((r) => setTimeout(r, 70));

  try {
    const openBtn = doc.getElementById("open-btn");
    const dlg = doc.getElementById("dlg");
    const dlgClose = doc.getElementById("dlg-close");
    const dialogFocus = createDialogFocus();

    // Before opening, announcements go to document.body (deferred on newly created node)
    announcePolite("Page ready");
    const bodyPolite = doc.getElementById("a11y-announce-polite");
    await waitReady();
    assert.equal(bodyPolite.textContent, "Page ready");

    // Opening dialog immediately mounts polite and assertive live regions inside dialog
    openBtn.focus();
    dialogFocus.open(dlg);
    const modalPolite = dlg.querySelector('[role="status"][aria-live="polite"]');
    const modalAssertive = dlg.querySelector('[role="alert"][aria-live="assertive"]');
    assert.ok(modalPolite, "polite live region mounted on dialog open");
    assert.ok(modalAssertive, "assertive live region mounted on dialog open");

    announcePolite("Transferring 50%");
    announceAssertive("Storage full");
    await waitReady();
    assert.equal(modalPolite.textContent, "Transferring 50%");
    assert.equal(modalAssertive.textContent, "Storage full");
    assert.equal(bodyPolite.textContent, "Page ready", "body region untouched while modal open");

    // Programmatic close pops modal host and restores routing to document.body
    dlgClose.focus();
    dialogFocus.close(dlg);
    assert.equal(dlg.querySelector('[role="status"]'), null);
    assert.equal(dlg.querySelector('[role="alert"]'), null);
    assert.equal(doc.activeElement, openBtn);

    announcePolite("Transfer complete");
    assert.equal(bodyPolite.textContent, "Transfer complete");

    // Reopen and simulate native Escape dismissal (fires native 'close' event without calling dialogFocus.close)
    dialogFocus.open(dlg);
    assert.ok(dlg.querySelector('[role="status"][aria-live="polite"]'));
    dlg.removeAttribute("open");
    dlg.dispatchEvent(new window.Event("close"));
    assert.equal(
      dlg.querySelector('[role="status"]'),
      null,
      "native close event cleans up modal live regions",
    );

    announcePolite("After native Escape");
    assert.equal(bodyPolite.textContent, "After native Escape");
  } finally {
    globalThis.window = prev.window;
    globalThis.document = prev.document;
    window.close();
  }
});

test("createDialogFocus restores explicit focusKey or fallback when opened with trigger=null from document.body", () => {
  const doc = makeDom(`
    <div id="list">
      <button id="row-trigger" data-focus-key="app:alpha:detail">Alpha</button>
    </div>
    <input id="fallback-search" type="search">
    <dialog id="dlg">
      <button id="dlg-close">Close</button>
    </dialog>
  `);
  const list = doc.getElementById("list");
  const rowTrigger = doc.getElementById("row-trigger");
  const fallbackSearch = doc.getElementById("fallback-search");
  const dlg = doc.getElementById("dlg");
  const dlgClose = doc.getElementById("dlg-close");

  const dialogFocus = createDialogFocus({
    container: () => list,
    fallback: () => [fallbackSearch],
  });

  // 1. Opened from document.body with trigger: null and explicit focusKey restores matching element
  assert.equal(doc.activeElement, doc.body);
  dialogFocus.open(dlg, { trigger: null, focusKey: "app:alpha:detail" });
  dlgClose.focus();
  // Re-capturing while focus is inside the dialog must not overwrite the saved record
  assert.equal(dialogFocus.capture(dlg, { trigger: null, focusKey: "app:other:detail" }), null);
  assert.equal(dialogFocus.close(dlg), true);
  assert.equal(doc.activeElement, rowTrigger);

  // 2. Opened from document.body with trigger: null and absent focusKey falls back to fallback target
  rowTrigger.blur();
  assert.equal(doc.activeElement, doc.body);
  dialogFocus.open(dlg, { trigger: null, focusKey: "app:filtered-out:detail" });
  dlgClose.focus();
  assert.equal(dialogFocus.close(dlg), true);
  assert.equal(doc.activeElement, fallbackSearch);

  // 3. Opened from document.body with no focusKey still falls back to fallback target
  fallbackSearch.blur();
  assert.equal(doc.activeElement, doc.body);
  dialogFocus.open(dlg, { trigger: null });
  dlgClose.focus();
  assert.equal(dialogFocus.close(dlg), true);
  assert.equal(doc.activeElement, fallbackSearch);

  // 4. Passing restoreFocus: false skips fallback restoration
  fallbackSearch.blur();
  assert.equal(doc.activeElement, doc.body);
  dialogFocus.open(dlg, { trigger: null, focusKey: "app:alpha:detail" });
  dlgClose.focus();
  assert.equal(dialogFocus.close(dlg, { restoreFocus: false }), false);
  assert.notEqual(doc.activeElement, rowTrigger);
  assert.notEqual(doc.activeElement, fallbackSearch);
});

test("setDisabledWithFocus and setHiddenWithFocus move focus before disabling/hiding without stealing external focus", () => {
  const doc = makeDom(`
    <div id="panel">
      <button id="btn-a">A</button>
      <button id="btn-b">B</button>
      <button id="btn-disabled" disabled>Disabled</button>
      <button id="btn-hidden" hidden>Hidden</button>
    </div>
    <button id="outside">Outside</button>
  `);
  const panel = doc.getElementById("panel");
  const btnA = doc.getElementById("btn-a");
  const btnB = doc.getElementById("btn-b");
  const btnDisabled = doc.getElementById("btn-disabled");
  const btnHidden = doc.getElementById("btn-hidden");
  const outside = doc.getElementById("outside");

  // Disabling focused button skips non-focusable and self candidates, moves to btnB
  btnA.focus();
  assert.equal(setDisabledWithFocus(btnA, true, [btnA, btnDisabled, btnHidden, btnB]), true);
  assert.equal(btnA.disabled, true);
  assert.equal(doc.activeElement, btnB);

  // Enabling does not move focus
  assert.equal(setDisabledWithFocus(btnA, false, btnB), false);
  assert.equal(btnA.disabled, false);
  assert.equal(doc.activeElement, btnB);

  // Disabling when focus is outside does not steal focus
  outside.focus();
  assert.equal(setDisabledWithFocus(btnA, true, btnB), false);
  assert.equal(btnA.disabled, true);
  assert.equal(doc.activeElement, outside);

  // Hiding container while descendant is focused moves focus to getter fallback
  btnB.focus();
  assert.equal(
    setHiddenWithFocus(panel, true, () => [btnB, outside]),
    true,
  );
  assert.equal(panel.hidden, true);
  assert.equal(doc.activeElement, outside);

  // Unhiding does not steal focus
  assert.equal(setHiddenWithFocus(panel, false, btnB), false);
  assert.equal(panel.hidden, false);
  assert.equal(doc.activeElement, outside);
});

test("createDialogFocus restores focus on native close event (Escape dismissal) without stealing external focus", () => {
  const dom = new JSDOM(
    `<!doctype html><html><body>
      <div id="list">
        <button id="trigger" data-focus-key="item:1">Open</button>
      </div>
      <button id="fallback">Fallback</button>
      <input id="outside" type="text">
      <dialog id="dlg"><button id="dlg-cancel">Cancel</button></dialog>
    </body></html>`,
    { url: "https://flipware-fw.dev/" },
  );
  const { window } = dom;
  const doc = window.document;
  const list = doc.getElementById("list");
  const trigger = doc.getElementById("trigger");
  const fallback = doc.getElementById("fallback");
  const outside = doc.getElementById("outside");
  const dlg = doc.getElementById("dlg");
  const dlgCancel = doc.getElementById("dlg-cancel");

  const dialogFocus = createDialogFocus({
    container: () => list,
    fallback: () => [fallback],
  });

  // 1. Native close event after browser resets focus to body restores connected trigger
  trigger.focus();
  dialogFocus.open(dlg);
  dlgCancel.focus();
  dlg.removeAttribute("open");
  dlgCancel.blur();
  assert.equal(doc.activeElement, doc.body);
  dlg.dispatchEvent(new window.Event("close"));
  assert.equal(doc.activeElement, trigger);

  // 2. Native close event after trigger detached restores by data-focus-key
  trigger.focus();
  dialogFocus.open(dlg);
  dlgCancel.focus();
  list.innerHTML = `<button id="trigger-rebuilt" data-focus-key="item:1">Open</button>`;
  dlg.removeAttribute("open");
  dlg.dispatchEvent(new window.Event("close"));
  assert.equal(doc.activeElement, doc.getElementById("trigger-rebuilt"));

  // 3. Native close event after key removed falls back to fallback button
  doc.getElementById("trigger-rebuilt").focus();
  dialogFocus.open(dlg);
  dlgCancel.focus();
  list.innerHTML = "";
  dlg.removeAttribute("open");
  dlgCancel.blur();
  dlg.dispatchEvent(new window.Event("close"));
  assert.equal(doc.activeElement, fallback);

  // 4. Native close event does not steal focus when user focused an external control
  fallback.focus();
  dialogFocus.open(dlg);
  outside.focus();
  dlg.removeAttribute("open");
  dlg.dispatchEvent(new window.Event("close"));
  assert.equal(doc.activeElement, outside);

  window.close();
});

test("setBusyButtonState keeps focused buttons focusable with aria-disabled and aria-busy", () => {
  const doc = makeDom(`
    <button id="connect" type="button">Connect</button>
    <button id="already-disabled" type="button" disabled>Disabled</button>
  `);
  const connect = doc.getElementById("connect");
  const alreadyDisabled = doc.getElementById("already-disabled");

  assert.equal(setBusyButtonState(null, true), false);

  connect.focus();
  assert.equal(doc.activeElement, connect);

  // Busy state preserves native enabledness and focus while setting ARIA busy/disabled.
  assert.equal(setBusyButtonState(connect, true), true);
  assert.equal(connect.disabled, false);
  assert.equal(connect.getAttribute("aria-disabled"), "true");
  assert.equal(connect.getAttribute("aria-busy"), "true");
  assert.equal(doc.activeElement, connect);

  // Idle state clears both ARIA attributes and keeps focus intact.
  assert.equal(setBusyButtonState(connect, false), false);
  assert.equal(connect.disabled, false);
  assert.equal(connect.getAttribute("aria-disabled"), null);
  assert.equal(connect.getAttribute("aria-busy"), null);
  assert.equal(doc.activeElement, connect);

  // Clears pre-existing native disabled attribute when marking busy.
  assert.equal(setBusyButtonState(alreadyDisabled, true), true);
  assert.equal(alreadyDisabled.disabled, false);
  assert.equal(alreadyDisabled.getAttribute("aria-disabled"), "true");
  assert.equal(alreadyDisabled.getAttribute("aria-busy"), "true");
});
