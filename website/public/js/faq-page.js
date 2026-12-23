// FAQ page controller:
// - Expands, scrolls into view, and focuses the matching <details> item for /faq/#<id>
// - Listens for hashchange (in-page links and browser Back/Forward navigation)
// - Injects accessible per-item anchor links at runtime without altering static <summary> HTML

const REDUCED_MOTION_QUERY = "(prefers-reduced-motion: reduce)";

export function decodeHashFragment(hash) {
  if (typeof hash !== "string" || hash.length <= 1 || !hash.startsWith("#")) {
    return null;
  }
  const raw = hash.slice(1);
  if (!raw) return null;
  try {
    const decoded = decodeURIComponent(raw);
    return decoded || null;
  } catch {
    return null;
  }
}

export function findFaqDetails(doc, id) {
  if (!doc || !id) return null;
  const faqRoot = doc.querySelector(".faq");
  if (!faqRoot) return null;
  const target = doc.getElementById(id);
  if (target?.tagName !== "DETAILS" || !faqRoot.contains(target)) {
    return null;
  }
  return target;
}

function prefersReducedMotion(win) {
  if (win && typeof win.matchMedia === "function") {
    return Boolean(win.matchMedia(REDUCED_MOTION_QUERY).matches);
  }
  return false;
}

function injectAnchorLinks(faqRoot, doc, win) {
  const items = faqRoot.querySelectorAll("details[id]");
  const cleanups = [];

  for (const details of items) {
    const id = details.id;
    if (!id) continue;
    const summary = details.querySelector(":scope > summary") || details.querySelector("summary");
    if (!summary) continue;
    if (details.querySelector(".faq-anchor")) continue;

    const questionText = summary.textContent.trim();
    const targetHash = `#${encodeURIComponent(id)}`;

    const anchor = doc.createElement("a");
    anchor.className = "faq-anchor";
    anchor.setAttribute("href", targetHash);
    anchor.setAttribute(
      "aria-label",
      questionText ? `Link to FAQ: ${questionText}` : `Link to FAQ item ${id}`,
    );

    const glyph = doc.createElement("span");
    glyph.setAttribute("aria-hidden", "true");
    glyph.textContent = "#";
    anchor.appendChild(glyph);

    const onAnchorClick = (event) => {
      if (
        event.metaKey ||
        event.ctrlKey ||
        event.shiftKey ||
        event.altKey ||
        (typeof event.button === "number" && event.button !== 0)
      ) {
        return;
      }
      event.preventDefault();
      event.stopPropagation();
      details.open = true;
      if (win.location && win.location.hash !== targetHash) {
        win.location.hash = targetHash;
      }
    };

    anchor.addEventListener("click", onAnchorClick);
    cleanups.push(() => anchor.removeEventListener("click", onAnchorClick));
    details.appendChild(anchor);
  }

  return cleanups;
}

export function initFaqPage(doc = document, win = window) {
  const faqRoot = doc.querySelector(".faq");
  if (!faqRoot) return null;

  const anchorCleanups = injectAnchorLinks(faqRoot, doc, win);

  const expandFromHash = () => {
    const id = decodeHashFragment(win.location ? win.location.hash : "");
    if (!id) return null;

    const details = findFaqDetails(doc, id);
    if (!details) return null;

    details.open = true;

    if (typeof details.scrollIntoView === "function") {
      details.scrollIntoView({
        behavior: prefersReducedMotion(win) ? "auto" : "smooth",
        block: "start",
      });
    }

    const summary = details.querySelector(":scope > summary") || details.querySelector("summary");
    if (summary && typeof summary.focus === "function") {
      summary.focus({ preventScroll: true });
    }

    return details;
  };

  const onHashChange = () => {
    expandFromHash();
  };

  if (typeof win.addEventListener === "function") {
    win.addEventListener("hashchange", onHashChange);
  }

  expandFromHash();

  return {
    expandFromHash,
    destroy() {
      if (typeof win.removeEventListener === "function") {
        win.removeEventListener("hashchange", onHashChange);
      }
      for (const cleanup of anchorCleanups) {
        cleanup();
      }
    },
  };
}

if (typeof document !== "undefined" && typeof window !== "undefined") {
  if (document.readyState === "loading") {
    document.addEventListener("DOMContentLoaded", () => initFaqPage(document, window), {
      once: true,
    });
  } else {
    initFaqPage(document, window);
  }
}
