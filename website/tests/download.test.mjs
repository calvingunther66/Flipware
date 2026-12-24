import test from "node:test";
import assert from "node:assert/strict";
import { JSDOM } from "jsdom";
import { downloadUrl, downloadBlob, triggerDownload } from "../public/js/download.js";
import { triggerDownload as backupTriggerDownload } from "../public/js/flipper/backup.js";

function createTestDoc({ throwOnClick = false } = {}) {
  const dom = new JSDOM("<!doctype html><html><body></body></html>", {
    url: "https://flipware-fw.dev/",
  });
  const doc = dom.window.document;
  const clicks = [];
  const origCreateElement = doc.createElement.bind(doc);
  doc.createElement = (tag, ...rest) => {
    const el = origCreateElement(tag, ...rest);
    if (String(tag).toLowerCase() === "a") {
      el.click = () => {
        clicks.push({
          href: el.href,
          download: el.download,
          connected: el.isConnected,
        });
        if (throwOnClick) throw new Error("click failed");
      };
    }
    return el;
  };
  return {
    doc,
    clicks,
    cleanup: () => dom.window.close(),
  };
}

test("downloadUrl creates, clicks, and removes an anchor on an injected doc", () => {
  const { doc, clicks, cleanup } = createTestDoc();
  try {
    downloadUrl("data:image/png;base64,AAAA", "sprite.png", { doc });
    assert.deepEqual(clicks, [
      {
        href: "data:image/png;base64,AAAA",
        download: "sprite.png",
        connected: true,
      },
    ]);
    assert.equal(doc.body.querySelectorAll("a").length, 0);
  } finally {
    cleanup();
  }
});

test("downloadUrl removes the temporary anchor even when click throws", () => {
  const { doc, clicks, cleanup } = createTestDoc({ throwOnClick: true });
  try {
    assert.throws(() => downloadUrl("blob:test-err", "fail.txt", { doc }), /click failed/);
    assert.equal(clicks.length, 1);
    assert.equal(doc.body.querySelectorAll("a").length, 0);
  } finally {
    cleanup();
  }
});

test("downloadBlob returns cleanly when URL.createObjectURL is unavailable", () => {
  const { doc, clicks, cleanup } = createTestDoc();
  const origCreate = URL.createObjectURL;
  URL.createObjectURL = undefined;
  try {
    assert.doesNotThrow(() => {
      downloadBlob(new Blob(["hello"], { type: "text/plain" }), "hello.txt", { doc });
    });
    assert.equal(clicks.length, 0);
    assert.equal(doc.body.querySelectorAll("a").length, 0);
  } finally {
    URL.createObjectURL = origCreate;
    cleanup();
  }
});

test("downloadBlob revokes object URL synchronously when revokeDelayMs is 0", async () => {
  const { doc, clicks, cleanup } = createTestDoc();
  const origCreate = URL.createObjectURL;
  const origRevoke = URL.revokeObjectURL;
  const blobs = [];
  const revoked = [];

  URL.createObjectURL = (blob) => {
    blobs.push(blob);
    return `blob:sync-${blobs.length}`;
  };
  URL.revokeObjectURL = (url) => {
    revoked.push(url);
  };

  try {
    downloadBlob(new Blob(["log line\n"], { type: "text/plain;charset=utf-8" }), "log.txt", {
      doc,
      revokeDelayMs: 0,
    });
    assert.equal(blobs.length, 1);
    assert.equal(await blobs[0].text(), "log line\n");
    assert.deepEqual(clicks, [{ href: "blob:sync-1", download: "log.txt", connected: true }]);
    assert.deepEqual(revoked, ["blob:sync-1"]);
    assert.equal(doc.body.querySelectorAll("a").length, 0);
  } finally {
    URL.createObjectURL = origCreate;
    URL.revokeObjectURL = origRevoke;
    cleanup();
  }
});

test("downloadBlob still revokes synchronously in finally when click throws", () => {
  const { doc, cleanup } = createTestDoc({ throwOnClick: true });
  const origCreate = URL.createObjectURL;
  const origRevoke = URL.revokeObjectURL;
  const revoked = [];

  URL.createObjectURL = () => "blob:sync-throw";
  URL.revokeObjectURL = (url) => {
    revoked.push(url);
  };

  try {
    assert.throws(
      () => downloadBlob(new Blob(["x"]), "err.txt", { doc, revokeDelayMs: 0 }),
      /click failed/,
    );
    assert.deepEqual(revoked, ["blob:sync-throw"]);
  } finally {
    URL.createObjectURL = origCreate;
    URL.revokeObjectURL = origRevoke;
    cleanup();
  }
});

test("downloadBlob defaults to 1000 ms delayed revocation with timer.unref()", () => {
  const { doc, clicks, cleanup } = createTestDoc();
  const origCreate = URL.createObjectURL;
  const origRevoke = URL.revokeObjectURL;
  const origSetTimeout = globalThis.setTimeout;
  const revoked = [];
  const scheduled = [];

  URL.createObjectURL = () => "blob:delayed-1";
  URL.revokeObjectURL = (url) => {
    revoked.push(url);
  };
  globalThis.setTimeout = (fn, delay) => {
    const entry = { fn, delay, unrefCalled: false };
    scheduled.push(entry);
    return {
      unref() {
        entry.unrefCalled = true;
      },
    };
  };

  try {
    downloadBlob(new Blob(["abc"], { type: "text/plain" }), "delayed.txt", { doc });
    assert.deepEqual(clicks, [
      { href: "blob:delayed-1", download: "delayed.txt", connected: true },
    ]);
    assert.equal(revoked.length, 0);
    assert.equal(scheduled.length, 1);
    assert.equal(scheduled[0].delay, 1000);
    assert.equal(scheduled[0].unrefCalled, true);

    scheduled[0].fn();
    assert.deepEqual(revoked, ["blob:delayed-1"]);
  } finally {
    globalThis.setTimeout = origSetTimeout;
    URL.createObjectURL = origCreate;
    URL.revokeObjectURL = origRevoke;
    cleanup();
  }
});

test("triggerDownload wraps bytes or text in a Blob with default and custom MIME types", async () => {
  const { doc, clicks, cleanup } = createTestDoc();
  const origCreate = URL.createObjectURL;
  const origRevoke = URL.revokeObjectURL;
  const blobs = [];
  const revoked = [];

  URL.createObjectURL = (blob) => {
    blobs.push(blob);
    return `blob:trigger-${blobs.length}`;
  };
  URL.revokeObjectURL = (url) => {
    revoked.push(url);
  };

  try {
    triggerDownload(new Uint8Array([1, 2, 3]), "backup.bin", undefined, {
      doc,
      revokeDelayMs: 0,
    });
    triggerDownload("hello world", "note.txt", "text/plain;charset=utf-8", {
      doc,
      revokeDelayMs: 0,
    });

    assert.equal(blobs.length, 2);
    assert.equal(blobs[0].type, "application/octet-stream");
    assert.deepEqual(new Uint8Array(await blobs[0].arrayBuffer()), new Uint8Array([1, 2, 3]));
    assert.equal(blobs[1].type, "text/plain;charset=utf-8");
    assert.equal(await blobs[1].text(), "hello world");
    assert.deepEqual(clicks, [
      { href: "blob:trigger-1", download: "backup.bin", connected: true },
      { href: "blob:trigger-2", download: "note.txt", connected: true },
    ]);
    assert.deepEqual(revoked, ["blob:trigger-1", "blob:trigger-2"]);
  } finally {
    URL.createObjectURL = origCreate;
    URL.revokeObjectURL = origRevoke;
    cleanup();
  }
});

test("flipper/backup.js re-exports triggerDownload from download.js", () => {
  assert.equal(backupTriggerDownload, triggerDownload);
});
