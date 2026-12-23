import { test } from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { JSDOM } from "jsdom";
import { decodeHashFragment, findFaqDetails, initFaqPage } from "../public/js/faq-page.js";
import { parseFaqItems } from "../scripts/build-docs.mjs";

const here = path.dirname(fileURLToPath(import.meta.url));
const publicDir = path.join(here, "../public");
const faqHtml = fs.readFileSync(path.join(publicDir, "faq/index.html"), "utf8");
const css = fs.readFileSync(path.join(publicDir, "style.css"), "utf8");

function mountFaq({ hash = "", reducedMotion = false } = {}) {
  const url = `https://flipware-fw.dev/faq/${hash}`;
  const dom = new JSDOM(faqHtml, { url });
  const { window } = dom;
  const { document } = window;
  const scrollCalls = [];

  window.matchMedia = (query) => ({
    matches: query === "(prefers-reduced-motion: reduce)" ? reducedMotion : false,
    media: query,
    addEventListener() {},
    removeEventListener() {},
  });

  for (const details of document.querySelectorAll(".faq details")) {
    details.scrollIntoView = (opts) => {
      scrollCalls.push({ id: details.id, opts });
    };
  }

  const controller = initFaqPage(document, window);
  return { window, document, scrollCalls, controller };
}

test("faq/index.html loads /js/faq-page.js as a module, has no inline scripts, and keeps all 15 items closed", () => {
  const dom = new JSDOM(faqHtml, { url: "https://flipware-fw.dev/faq/" });
  const { document } = dom.window;

  const moduleScript = document.querySelector('head script[type="module"][src="/js/faq-page.js"]');
  assert.ok(moduleScript, "faq/index.html loads /js/faq-page.js as an ES module");

  const inlineScripts = [...document.querySelectorAll("script")].filter(
    (s) => !s.getAttribute("src"),
  );
  assert.equal(inlineScripts.length, 0, "faq/index.html has no inline <script> blocks");

  const details = [...document.querySelectorAll(".faq details")];
  assert.equal(details.length, 15, "faq/index.html contains all 15 FAQ items");
  for (const item of details) {
    assert.ok(item.id, "each FAQ <details> has an id");
    assert.equal(item.open, false, `#${item.id} starts closed by default`);
  }
});

test("loading /faq/ with no hash leaves all 15 <details> closed and does not scroll", () => {
  const { document, scrollCalls, controller } = mountFaq();
  try {
    const openItems = [...document.querySelectorAll(".faq details[open]")];
    assert.equal(openItems.length, 0, "no FAQ items open when no hash is present");
    assert.equal(scrollCalls.length, 0, "scrollIntoView is not called when no hash is present");
  } finally {
    controller.destroy();
  }
});

test("initial hash load opens, scrolls, and focuses the matching <summary> for all 15 FAQ anchors", () => {
  const dom = new JSDOM(faqHtml, { url: "https://flipware-fw.dev/faq/" });
  const allIds = [...dom.window.document.querySelectorAll(".faq details[id]")].map((el) => el.id);
  assert.equal(allIds.length, 15);

  for (const id of allIds) {
    const { document, scrollCalls, controller } = mountFaq({ hash: `#${id}` });
    try {
      const target = document.getElementById(id);
      const summary = target.querySelector(":scope > summary");
      assert.equal(target.open, true, `#${id} opens on initial hash load`);

      const openItems = [...document.querySelectorAll(".faq details[open]")];
      assert.equal(openItems.length, 1, `only #${id} is opened on initial hash load`);
      assert.equal(openItems[0].id, id);

      assert.equal(scrollCalls.length, 1, `scrollIntoView called once for #${id}`);
      assert.deepEqual(scrollCalls[0], {
        id,
        opts: { behavior: "smooth", block: "start" },
      });

      assert.equal(
        document.activeElement,
        summary,
        `keyboard focus moves to #${id} > summary on deep-link arrival`,
      );
    } finally {
      controller.destroy();
    }
  }
});

test("prefers-reduced-motion: reduce uses auto scroll behavior instead of smooth", () => {
  const { scrollCalls, controller } = mountFaq({
    hash: "#no-answer",
    reducedMotion: true,
  });
  try {
    assert.equal(scrollCalls.length, 1);
    assert.deepEqual(scrollCalls[0], {
      id: "no-answer",
      opts: { behavior: "auto", block: "start" },
    });
  } finally {
    controller.destroy();
  }
});

test("hashchange opens the newly targeted FAQ item and shifts focus to its <summary>", () => {
  const { window, document, scrollCalls, controller } = mountFaq({ hash: "#no-answer" });
  try {
    const noAnswer = document.getElementById("no-answer");
    const stuck = document.getElementById("stuck");
    const passkeys = document.getElementById("passkeys");

    assert.equal(noAnswer.open, true);
    assert.equal(stuck.open, false);
    assert.equal(document.activeElement, noAnswer.querySelector(":scope > summary"));

    window.location.hash = "#stuck";
    window.dispatchEvent(new window.HashChangeEvent("hashchange"));

    assert.equal(stuck.open, true, "#stuck opens on hashchange");
    assert.equal(
      document.activeElement,
      stuck.querySelector(":scope > summary"),
      "focus shifts to #stuck > summary on hashchange",
    );
    assert.equal(scrollCalls.at(-1).id, "stuck");

    // Simulate Back/Forward navigation to another anchor
    window.location.hash = "#passkeys";
    window.dispatchEvent(new window.HashChangeEvent("hashchange"));

    assert.equal(passkeys.open, true, "#passkeys opens on subsequent hashchange");
    assert.equal(
      document.activeElement,
      passkeys.querySelector(":scope > summary"),
      "focus shifts to #passkeys > summary",
    );
  } finally {
    controller.destroy();
  }
});

test("empty, unknown, malformed, and non-FAQ fragments are ignored without throwing or mutating unrelated elements", () => {
  assert.equal(decodeHashFragment(""), null);
  assert.equal(decodeHashFragment("#"), null);
  assert.equal(decodeHashFragment("#%E0%A4%A"), null);
  assert.equal(decodeHashFragment("#no-answer"), "no-answer");

  const invalidHashes = ["", "#", "#missing", "#%E0%A4%A", "#foo[bar=1]", "#main", "#consent"];

  for (const hash of invalidHashes) {
    assert.doesNotThrow(() => {
      const { document, scrollCalls, controller } = mountFaq({ hash });
      try {
        assert.equal(
          document.querySelectorAll(".faq details[open]").length,
          0,
          `no FAQ items opened for hash "${hash}"`,
        );
        assert.equal(scrollCalls.length, 0, `no scroll triggered for hash "${hash}"`);
        const consent = document.getElementById("consent");
        assert.equal(consent.open, false, `unrelated #consent dialog untouched for "${hash}"`);
        assert.equal(
          findFaqDetails(document, "main"),
          null,
          "#main is not treated as an FAQ <details>",
        );
      } finally {
        controller.destroy();
      }
    });
  }
});

test("per-item anchor links are injected directly inside all 15 <details> items outside <summary> and keep <details> open on click", () => {
  const { window, document, controller } = mountFaq();
  try {
    const items = [...document.querySelectorAll(".faq details[id]")];
    assert.equal(items.length, 15);

    for (const details of items) {
      const summary = details.querySelector(":scope > summary");
      assert.ok(summary, `#${details.id} has a <summary>`);
      assert.equal(
        summary.querySelector("a, button, input, select, textarea, [tabindex]"),
        null,
        `#${details.id} <summary> has no interactive descendants`,
      );

      const anchor = details.querySelector(":scope > a.faq-anchor");
      assert.ok(anchor, `#${details.id} has an injected a.faq-anchor directly inside <details>`);
      assert.equal(anchor.parentElement, details);
      assert.equal(anchor.getAttribute("href"), `#${details.id}`);
      assert.match(anchor.getAttribute("aria-label") || "", /^Link to FAQ: .+/);

      const glyph = anchor.querySelector('span[aria-hidden="true"]');
      assert.ok(glyph, `#${details.id} anchor wraps decorative # in aria-hidden span`);
      assert.equal(glyph.textContent, "#");
    }

    // Clicking an anchor link opens the item and updates location.hash
    const sdCard = document.getElementById("sd-card");
    const sdAnchor = sdCard.querySelector(":scope > a.faq-anchor");
    assert.equal(sdCard.open, false);

    sdAnchor.dispatchEvent(
      new window.MouseEvent("click", { bubbles: true, cancelable: true, button: 0 }),
    );
    assert.equal(sdCard.open, true, "clicking anchor opens closed <details>");
    assert.equal(window.location.hash, "#sd-card", "clicking anchor updates location.hash");

    // Clicking the anchor link again while open must not toggle <details> closed or bubble to <summary>
    let summarySawClick = false;
    sdCard.querySelector(":scope > summary").addEventListener("click", () => {
      summarySawClick = true;
    });
    sdAnchor.dispatchEvent(
      new window.MouseEvent("click", { bubbles: true, cancelable: true, button: 0 }),
    );
    assert.equal(sdCard.open, true, "clicking anchor while open keeps <details> open");
    assert.equal(summarySawClick, false, "anchor click does not bubble to <summary>");

    // Modifier clicks (e.g. Ctrl+Click for new tab) are not intercepted
    const modEvent = new window.MouseEvent("click", {
      bubbles: true,
      cancelable: true,
      button: 0,
      ctrlKey: true,
    });
    sdAnchor.dispatchEvent(modEvent);
    assert.equal(modEvent.defaultPrevented, false, "Ctrl+Click is not prevented");
  } finally {
    controller.destroy();
  }
});

test("parseFaqItems still indexes all 15 FAQ items with clean titles and /faq/#<id> URLs", () => {
  const items = parseFaqItems(faqHtml);
  assert.equal(items.length, 15, "build-docs parses all 15 FAQ entries");
  for (const item of items) {
    assert.match(item.url, /^\/faq\/#[a-z0-9-]+$/);
    assert.doesNotMatch(item.title, /#\s*$/, `FAQ title "${item.title}" has no trailing # glyph`);
  }
  assert.equal(
    items.find((i) => i.id === "faq-no-answer")?.title,
    "The installer says my Flipper didn't answer.",
  );
  assert.equal(
    items.find((i) => i.id === "faq-sd-card")?.title,
    "My Flipper doesn't see the SD card.",
  );
  assert.equal(
    items.find((i) => i.id === "faq-passkeys")?.title,
    "Which app should I use for USB passkeys?",
  );
  assert.equal(
    items.find((i) => i.id === "faq-stuck")?.title,
    "The update stopped and the Flipper won't start.",
  );
});

test("style.css defines FAQ scroll-margin-top, :target highlight tokens, and accessible .faq-anchor and summary styles", () => {
  assert.match(css, /\.faq details\s*\{[^}]*scroll-margin-top:\s*\d+px/);
  assert.match(css, /\.faq details:target\s*\{[^}]*border-color:\s*var\(--accent\)/);
  assert.match(css, /\.faq details:target\s*\{[^}]*var\(--mark-bg\)/);
  assert.match(css, /\.faq details:target \.faq-anchor\s*\{[^}]*color:\s*var\(--ink\)/);
  assert.match(css, /\.faq summary\s*\{[^}]*min-height:\s*24px/);
  assert.match(css, /\.faq summary\s*\{[^}]*line-height:\s*1\.5/);
  assert.match(css, /\.faq-anchor\s*\{[^}]*display:\s*inline-flex/);
  assert.match(css, /\.faq-anchor\s*\{[^}]*min-width:\s*24px/);
  assert.match(css, /\.faq-anchor\s*\{[^}]*min-height:\s*24px/);
  assert.doesNotMatch(css, /\.faq-anchor\s*\{[^}]*opacity:\s*0\.45/);
  assert.match(css, /\.faq-anchor:focus-visible/);
});
