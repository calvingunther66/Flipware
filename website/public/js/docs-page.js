// Client-side full-text search, category filtering, collapsible sidebar groups,
// and scroll-spy TOC for flipware-fw.dev/docs/ and /docs/<slug>/.
// SPDX-License-Identifier: GPL-3.0-or-later

import { announcePolite } from "./a11y-announce.js";
import { restoreFocusKey, setDisabledWithFocus } from "./flipper/focus.js";

const INDEX_URL = "/docs/search-index.json";

export function tokenizeQuery(query) {
  return String(query ?? "")
    .toLowerCase()
    .trim()
    .split(/\s+/)
    .filter(Boolean);
}

export function buildSnippet(text, terms, maxLen = 170) {
  const source = String(text ?? "").trim();
  if (!source) return "";
  if (!terms || terms.length === 0) {
    return source.length <= maxLen ? source : source.slice(0, maxLen).replace(/\s+\S*$/, "") + "…";
  }

  const lower = source.toLowerCase();
  let bestPos = -1;
  for (const term of terms) {
    const idx = lower.indexOf(term);
    if (idx !== -1 && (bestPos === -1 || idx < bestPos)) {
      bestPos = idx;
    }
  }

  if (bestPos === -1 || source.length <= maxLen) {
    return source.length <= maxLen ? source : source.slice(0, maxLen).replace(/\s+\S*$/, "") + "…";
  }

  const start = Math.max(0, bestPos - 48);
  let slice = source.slice(start, start + maxLen);
  if (start > 0) {
    slice = "…" + slice.replace(/^\S*\s+/, "");
  }
  if (start + maxLen < source.length) {
    slice = slice.replace(/\s+\S*$/, "") + "…";
  }
  return slice;
}

const DEFAULT_QUERY_LIMIT = 12;
const SEARCH_DEBOUNCE_MS = 100;

const normalizedEntryCache = new WeakMap();

function normalizeSearchEntry(entry) {
  if (entry && typeof entry === "object") {
    const cached = normalizedEntryCache.get(entry);
    if (cached) return cached;
  }
  const sections =
    Array.isArray(entry.sections) && entry.sections.length > 0
      ? entry.sections.map((sec) => ({
          sec,
          textLower: String(sec.text || "").toLowerCase(),
          excerptLower: String(sec.excerpt || "").toLowerCase(),
        }))
      : null;
  const headings = Array.isArray(entry.headings) ? entry.headings : [];
  const headingsLower = !sections
    ? headings.map((h) => ({
        heading: h,
        lower: String(h.text || "").toLowerCase(),
      }))
    : [];
  const normalized = {
    titleLower: String(entry.title || "").toLowerCase(),
    summaryLower: String(entry.summary || "").toLowerCase(),
    excerptLower: String(entry.excerpt || "").toLowerCase(),
    categoryLower: String(entry.category || "").toLowerCase(),
    sections,
    headingsLower,
  };
  if (entry && typeof entry === "object") {
    normalizedEntryCache.set(entry, normalized);
  }
  return normalized;
}

export function prepareSearchEntries(entries) {
  if (!Array.isArray(entries)) return [];
  for (const entry of entries) {
    normalizeSearchEntry(entry);
  }
  return entries;
}

export function searchDocs(entries, query, { category = "All", limit = DEFAULT_QUERY_LIMIT } = {}) {
  const list = Array.isArray(entries) ? entries : [];
  const terms = tokenizeQuery(query);
  const filtered =
    category && category !== "All" ? list.filter((e) => e.category === category) : list;

  if (terms.length === 0) {
    if (category && category !== "All") {
      return filtered.map((entry) => ({
        entry,
        score: 1,
        matchedHeading: null,
        snippet: buildSnippet(entry.summary || entry.excerpt, []),
      }));
    }
    return [];
  }

  const fullQuery = terms.join(" ");
  const results = [];

  for (const entry of filtered) {
    const { titleLower, summaryLower, excerptLower, categoryLower, sections, headingsLower } =
      normalizeSearchEntry(entry);

    let score = 0;
    let matchedTerms = 0;
    let matchedHeading = null;
    let bestSection = null;
    let bestSectionMatchedTerms = 0;
    let bestSectionScore = 0;
    let bestSectionExcerptHit = false;

    if (titleLower === fullQuery) score += 120;
    else if (titleLower.startsWith(fullQuery)) score += 70;
    else if (titleLower.includes(fullQuery)) score += 45;

    let sectionTermHits = null;
    if (sections) {
      sectionTermHits = new Array(terms.length).fill(false);
      for (const { sec, textLower: secTextLower, excerptLower: secExcerptLower } of sections) {
        let secScore = 0;
        let secMatched = 0;
        let secExcerptHit = false;

        if (secTextLower) {
          if (secTextLower === fullQuery) secScore += 30;
          else if (secTextLower.includes(fullQuery)) secScore += 16;
        }
        if (secExcerptLower && terms.length > 1 && secExcerptLower.includes(fullQuery)) {
          secScore += 10;
        }

        for (let i = 0; i < terms.length; i++) {
          const term = terms[i];
          let hit = false;
          if (secTextLower && secTextLower.includes(term)) {
            secScore += 18;
            hit = true;
          }
          if (secExcerptLower && secExcerptLower.includes(term)) {
            secScore += 8;
            hit = true;
            secExcerptHit = true;
          }
          if (hit) {
            secMatched++;
            sectionTermHits[i] = true;
          }
        }

        if (
          secScore > 0 &&
          (secMatched > bestSectionMatchedTerms ||
            (secMatched === bestSectionMatchedTerms && secScore > bestSectionScore))
        ) {
          bestSection = sec;
          bestSectionMatchedTerms = secMatched;
          bestSectionScore = secScore;
          bestSectionExcerptHit = secExcerptHit;
        }
      }
    }

    for (let i = 0; i < terms.length; i++) {
      const term = terms[i];
      let termHit = false;
      if (titleLower.includes(term)) {
        score += titleLower.startsWith(term) ? 35 : 25;
        termHit = true;
      }
      if (sections) {
        if (sectionTermHits[i]) {
          termHit = true;
        }
      } else {
        for (const h of headingsLower) {
          if (h.lower.includes(term)) {
            score += 18;
            if (!matchedHeading) matchedHeading = h.heading;
            termHit = true;
            break;
          }
        }
      }
      if (summaryLower.includes(term)) {
        score += 12;
        termHit = true;
      }
      if (excerptLower.includes(term)) {
        score += 8;
        termHit = true;
      }
      if (categoryLower.includes(term)) {
        score += 6;
        termHit = true;
      }
      if (termHit) matchedTerms++;
    }

    if (matchedTerms < terms.length) continue;

    if (bestSection) {
      score += bestSectionScore;
      if (bestSection.id && bestSection.text) {
        matchedHeading = { id: bestSection.id, text: bestSection.text };
      }
    }

    let snippetSource;
    if (bestSection && bestSection.excerpt && bestSectionExcerptHit) {
      snippetSource = bestSection.excerpt;
    } else if (bestSection && bestSection.excerpt && !terms.some((t) => summaryLower.includes(t))) {
      snippetSource = bestSection.excerpt;
    } else {
      snippetSource =
        terms.some((t) => summaryLower.includes(t)) && !terms.every((t) => excerptLower.includes(t))
          ? entry.summary
          : entry.excerpt || entry.summary;
    }

    results.push({
      entry,
      score,
      matchedHeading,
      snippetSource,
    });
  }

  results.sort((a, b) => b.score - a.score || a.entry.title.localeCompare(b.entry.title));
  if (Number.isFinite(limit)) {
    const sliced = results.slice(0, limit);
    for (const item of sliced) {
      item.snippet = buildSnippet(item.snippetSource, terms);
    }
    return sliced;
  }
  return results;
}

export function buildHighlightRegex(terms) {
  if (!terms || terms.length === 0) return null;
  const escaped = terms
    .filter((t) => t.length > 0)
    .map((t) => t.replace(/[.*+?^${}()|[\]\\]/g, "\\$&"));
  if (escaped.length === 0) return null;
  return new RegExp(`(${escaped.join("|")})`, "gi");
}

function appendHighlightedText(doc, parent, text, highlightRe) {
  const str = String(text);
  if (!highlightRe) {
    parent.append(doc.createTextNode(str));
    return;
  }
  const parts = str.split(highlightRe);
  for (let i = 0; i < parts.length; i++) {
    const part = parts[i];
    if (!part) continue;
    if (i % 2 === 1) {
      const mark = doc.createElement("mark");
      mark.textContent = part;
      parent.append(mark);
    } else {
      parent.append(doc.createTextNode(part));
    }
  }
}

function isEditableElement(el) {
  if (!el) return false;
  const tag = el.tagName;
  return tag === "INPUT" || tag === "TEXTAREA" || tag === "SELECT" || Boolean(el.isContentEditable);
}

function isMacPlatform(nav) {
  if (!nav) return false;
  const uaDataPlatform = String(nav.userAgentData?.platform || "");
  if (uaDataPlatform) return /mac/i.test(uaDataPlatform);
  const platform = String(nav.platform || "");
  if (platform) return /^mac/i.test(platform);
  const ua = String(nav.userAgent || "");
  return /Macintosh/i.test(ua) && !/iPhone|iPad|iPod/i.test(ua);
}

export function initDocsPage(doc = document, opts = {}) {
  const win = doc.defaultView || (typeof window !== "undefined" ? window : null);
  const input = doc.getElementById("docs-search-input");
  const kbd = doc.querySelector(".docs-search-kbd");
  const resultsEl = doc.getElementById("docs-search-results");
  const filterBtns = Array.from(doc.querySelectorAll("[data-docs-category]"));
  const toggleBtns = Array.from(doc.querySelectorAll("[data-toggle-group]"));
  const sidebarToggle = doc.getElementById("docs-sidebar-toggle");
  const sidebar = doc.getElementById("docs-sidebar");

  const nav =
    opts.navigator ?? win?.navigator ?? (typeof navigator !== "undefined" ? navigator : null);
  if (kbd && isMacPlatform(nav)) {
    kbd.textContent = "⌘K";
  }

  let activeCategory = "All";
  let cachedEntries = Array.isArray(opts.entries) ? prepareSearchEntries(opts.entries) : null;
  let loadPromise = null;
  let showAllResults = false;
  let searchSeq = 0;
  let searchDebounceTimer = null;

  function cancelPendingSearch() {
    if (searchDebounceTimer !== null) {
      clearTimeout(searchDebounceTimer);
      searchDebounceTimer = null;
    }
  }

  function scheduleSearch() {
    cancelPendingSearch();
    searchDebounceTimer = setTimeout(() => {
      searchDebounceTimer = null;
      void runSearch();
    }, SEARCH_DEBOUNCE_MS);
    if (
      searchDebounceTimer &&
      typeof searchDebounceTimer === "object" &&
      typeof searchDebounceTimer.unref === "function"
    ) {
      searchDebounceTimer.unref();
    }
  }

  async function ensureIndex() {
    if (cachedEntries) return cachedEntries;
    if (!loadPromise) {
      const loader =
        opts.fetchIndex ||
        (async () => {
          const res = await fetch(INDEX_URL);
          if (!res.ok) throw new Error(`Failed to load search index (${res.status})`);
          const data = await res.json();
          return Array.isArray(data?.entries) ? data.entries : [];
        });
      loadPromise = Promise.resolve()
        .then(() => loader())
        .then((entries) => {
          cachedEntries = prepareSearchEntries(Array.isArray(entries) ? entries : []);
          return cachedEntries;
        })
        .catch((err) => {
          loadPromise = null;
          throw err;
        });
    }
    return loadPromise;
  }

  function renderResults(matches, query, { error = null } = {}) {
    if (!resultsEl) return;
    const trimmed = String(query ?? "").trim();
    const shouldShow = trimmed.length > 0 || activeCategory !== "All";
    if (!shouldShow) {
      resultsEl.hidden = true;
      resultsEl.textContent = "";
      return;
    }

    const terms = tokenizeQuery(trimmed);
    resultsEl.textContent = "";
    resultsEl.hidden = false;

    const header = doc.createElement("div");
    header.className = "docs-results-header";

    const clearBtn = doc.createElement("button");
    clearBtn.type = "button";
    clearBtn.className = "link-btn docs-results-clear";
    clearBtn.textContent = "Clear";
    clearBtn.addEventListener("click", () => {
      cancelPendingSearch();
      if (input) input.value = "";
      activeCategory = "All";
      showAllResults = false;
      searchSeq++;
      syncCategoryButtons();
      renderResults([], "");
      announcePolite("Search cleared");
      if (input) input.focus();
    });

    if (error) {
      const errorTitle = "Could not load search index";
      const countSpan = doc.createElement("span");
      countSpan.textContent = errorTitle;
      header.append(countSpan, clearBtn);
      resultsEl.append(header);

      const errorBox = doc.createElement("div");
      errorBox.className = "docs-results-error";

      const errorMsg = doc.createElement("p");
      errorMsg.className = "docs-results-error-msg";
      errorMsg.textContent =
        "Unable to load the documentation search index. Check your connection and try again.";

      const retryBtn = doc.createElement("button");
      retryBtn.type = "button";
      retryBtn.className = "btn-inline docs-results-retry";
      retryBtn.textContent = "Retry";
      retryBtn.addEventListener("click", () => {
        cancelPendingSearch();
        loadPromise = null;
        cachedEntries = null;
        setDisabledWithFocus(retryBtn, true, [input, clearBtn]);
        void runSearch();
      });

      errorBox.append(errorMsg, retryBtn);
      resultsEl.append(errorBox);
      announcePolite(`${errorTitle}. Check your connection and try again.`, { debounceMs: 0 });
      return;
    }

    const isCapped = trimmed.length > 0 && !showAllResults && matches.length > DEFAULT_QUERY_LIMIT;
    const visibleMatches = isCapped ? matches.slice(0, DEFAULT_QUERY_LIMIT) : matches;

    const summaryText =
      matches.length === 0
        ? trimmed
          ? `No documentation results for "${trimmed}"`
          : `No documentation entries in ${activeCategory}`
        : trimmed
          ? isCapped
            ? `Showing ${visibleMatches.length} of ${matches.length} results for "${trimmed}"`
            : `${matches.length} ${matches.length === 1 ? "result" : "results"} for "${trimmed}"`
          : `${matches.length} ${activeCategory} ${matches.length === 1 ? "entry" : "entries"}`;

    const countSpan = doc.createElement("span");
    countSpan.textContent = summaryText;
    header.append(countSpan, clearBtn);
    resultsEl.append(header);

    if (matches.length === 0) {
      const empty = doc.createElement("p");
      empty.className = "docs-results-empty";
      empty.textContent = "Try searching for passkey, DFU, VGM, rebuild, OTA, or fbt.";
      resultsEl.append(empty);
      announcePolite(summaryText, { debounceMs: 120 });
      return;
    }

    const highlightRe = buildHighlightRegex(terms);
    const ul = doc.createElement("ul");
    ul.className = "docs-results-list";

    for (const match of visibleMatches) {
      if (match.snippet === undefined) {
        match.snippet = buildSnippet(match.snippetSource, terms);
      }
      const { entry, matchedHeading, snippet } = match;
      const li = doc.createElement("li");
      li.className = "docs-result-item";

      const targetUrl =
        matchedHeading && matchedHeading.id && !entry.url.includes("#")
          ? `${entry.url}#${matchedHeading.id}`
          : entry.url;

      const link = doc.createElement("a");
      link.className = "docs-result-link";
      link.href = targetUrl;

      const topRow = doc.createElement("span");
      topRow.className = "docs-result-top";

      const titleSpan = doc.createElement("span");
      titleSpan.className = "docs-result-title";
      appendHighlightedText(doc, titleSpan, entry.title, highlightRe);
      topRow.append(titleSpan);

      const badge = doc.createElement("span");
      badge.className = "docs-result-badge";
      badge.textContent = entry.category;
      topRow.append(badge);

      link.append(topRow);

      if (matchedHeading && matchedHeading.text) {
        const headingSpan = doc.createElement("span");
        headingSpan.className = "docs-result-heading";
        headingSpan.append(doc.createTextNode("Section: "));
        appendHighlightedText(doc, headingSpan, matchedHeading.text, highlightRe);
        link.append(headingSpan);
      }

      if (snippet) {
        const snippetSpan = doc.createElement("span");
        snippetSpan.className = "docs-result-snippet";
        appendHighlightedText(doc, snippetSpan, snippet, highlightRe);
        link.append(snippetSpan);
      }

      li.append(link);
      ul.append(li);
    }

    resultsEl.append(ul);

    if (isCapped) {
      const footer = doc.createElement("div");
      footer.className = "docs-results-footer";
      const moreBtn = doc.createElement("button");
      moreBtn.type = "button";
      moreBtn.className = "btn-inline docs-results-more";
      moreBtn.textContent = `Show all (${matches.length})`;
      moreBtn.addEventListener("click", () => {
        const hadFocus = doc.activeElement === moreBtn;
        showAllResults = true;
        renderResults(matches, query);
        if (hadFocus) {
          const links = resultsEl.querySelectorAll("a.docs-result-link");
          restoreFocusKey(resultsEl, null, [
            links[DEFAULT_QUERY_LIMIT],
            links[0],
            resultsEl.querySelector(".docs-results-clear"),
            input,
          ]);
        }
      });
      footer.append(moreBtn);
      resultsEl.append(footer);
    }

    announcePolite(summaryText, { debounceMs: 120 });
  }

  async function runSearch() {
    cancelPendingSearch();
    if (!input) return;
    const query = input.value;
    const seq = ++searchSeq;
    if (!query.trim() && activeCategory === "All") {
      renderResults([], "");
      return;
    }
    try {
      const entries = await ensureIndex();
      if (seq !== searchSeq) return;
      const matches = searchDocs(entries, query, {
        category: activeCategory,
        limit: Number.POSITIVE_INFINITY,
      });
      renderResults(matches, query);
    } catch (err) {
      if (seq !== searchSeq) return;
      renderResults([], query, { error: err instanceof Error ? err : new Error(String(err)) });
    }
  }

  function syncCategoryButtons() {
    for (const btn of filterBtns) {
      const cat = btn.getAttribute("data-docs-category") || "All";
      btn.setAttribute("aria-pressed", String(cat === activeCategory));
    }
  }

  if (input) {
    input.addEventListener("focus", () => {
      void ensureIndex().catch(() => {});
    });
    input.addEventListener("input", () => {
      showAllResults = false;
      if (!input.value.trim() && activeCategory === "All") {
        cancelPendingSearch();
        void runSearch();
        return;
      }
      scheduleSearch();
    });
    input.addEventListener("keydown", (e) => {
      if (e.key === "Enter") {
        cancelPendingSearch();
        showAllResults = false;
        void runSearch();
        return;
      }
      if (e.key === "Escape") {
        cancelPendingSearch();
        if (input.value || activeCategory !== "All") {
          e.preventDefault();
          input.value = "";
          activeCategory = "All";
          showAllResults = false;
          searchSeq++;
          syncCategoryButtons();
          renderResults([], "");
          announcePolite("Search cleared");
        } else {
          input.blur();
        }
      }
    });
  }

  for (const btn of filterBtns) {
    btn.addEventListener("click", () => {
      cancelPendingSearch();
      activeCategory = btn.getAttribute("data-docs-category") || "All";
      showAllResults = false;
      syncCategoryButtons();
      void runSearch();
    });
  }

  // Global Ctrl+K / Cmd+K shortcut to focus search
  doc.addEventListener("keydown", (e) => {
    if (!input) return;
    if (
      (e.ctrlKey || e.metaKey) &&
      !e.altKey &&
      !e.shiftKey &&
      typeof e.key === "string" &&
      e.key.toLowerCase() === "k"
    ) {
      if (doc.activeElement !== input && !isEditableElement(doc.activeElement)) {
        e.preventDefault();
        input.focus();
        void ensureIndex().catch(() => {});
      }
    }
  });

  // Collapsible sidebar groups
  for (const btn of toggleBtns) {
    btn.addEventListener("click", () => {
      const groupId = btn.getAttribute("data-toggle-group");
      const list = doc.getElementById(`group-${groupId}`);
      if (!list) return;
      const expanded = btn.getAttribute("aria-expanded") === "true";
      btn.setAttribute("aria-expanded", String(!expanded));
      list.hidden = expanded;
    });
  }

  // Mobile sidebar drawer toggle
  if (sidebarToggle && sidebar) {
    sidebarToggle.addEventListener("click", () => {
      const expanded = sidebarToggle.getAttribute("aria-expanded") === "true";
      sidebarToggle.setAttribute("aria-expanded", String(!expanded));
      sidebar.classList.toggle("open", !expanded);
    });
  }

  // Scroll-spy for right-rail TOC
  const tocLinks = Array.from(doc.querySelectorAll(".docs-toc nav a[href^='#']"));
  if (tocLinks.length > 1 && win && "IntersectionObserver" in win) {
    const targets = tocLinks
      .map((a) => ({ link: a, el: doc.getElementById(a.getAttribute("href").slice(1)) }))
      .filter((t) => t.el);

    if (targets.length > 0) {
      const io = new win.IntersectionObserver(
        (entries) => {
          for (const entry of entries) {
            if (entry.isIntersecting) {
              for (const t of targets) {
                const isActive = t.el === entry.target;
                t.link.classList.toggle("active", isActive);
                if (isActive) {
                  t.link.setAttribute("aria-current", "location");
                } else {
                  t.link.removeAttribute("aria-current");
                }
              }
              break;
            }
          }
        },
        { rootMargin: "-10% 0px -75% 0px", threshold: 0 },
      );
      for (const t of targets) io.observe(t.el);
    }
  }

  return { runSearch, ensureIndex };
}

if (typeof document !== "undefined" && document.getElementById("docs-search-input")) {
  if (document.readyState === "loading") {
    document.addEventListener("DOMContentLoaded", () => initDocsPage(document));
  } else {
    initDocsPage(document);
  }
}
