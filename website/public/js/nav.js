// Shared primary navigation controller for all Flipware web pages:
// - Accessible 3-column Tools dropdown on desktop
// - Collapsible mobile navigation drawer below 768px
// - Full keyboard support (Enter, Space, Escape, Arrow keys) and focus management

const MOBILE_MEDIA_QUERY = "(max-width: 767px)";

export function initNav(doc = document, win = window) {
  const header = doc.querySelector("header.top");
  if (!header) return null;

  const nav = header.querySelector('nav[aria-label="Primary"]');
  const navToggle = header.querySelector("#nav-toggle");
  const toolsWrap = header.querySelector(".nav-tools");
  const toolsBtn = header.querySelector("#nav-tools-btn");
  const toolsPanel = header.querySelector("#nav-tools-menu");

  if (!nav) return null;

  const isMobile = () => {
    if (typeof win.matchMedia === "function") {
      return win.matchMedia(MOBILE_MEDIA_QUERY).matches;
    }
    return false;
  };

  const getToolLinks = () => (toolsPanel ? Array.from(toolsPanel.querySelectorAll("a[href]")) : []);

  const isToolsOpen = () =>
    Boolean(
      toolsBtn &&
        toolsPanel &&
        !toolsPanel.hidden &&
        toolsBtn.getAttribute("aria-expanded") === "true",
    );

  const isDrawerOpen = () =>
    Boolean(
      navToggle &&
        nav.classList.contains("is-open") &&
        navToggle.getAttribute("aria-expanded") === "true",
    );

  const isWithinDrawer = (node) =>
    Boolean(
      node &&
        typeof node === "object" &&
        "nodeType" in node &&
        (nav.contains(node) || navToggle?.contains(node)),
    );

  const setToolsOpen = (open, { focusFirst = false, restoreFocus = false } = {}) => {
    if (!toolsBtn || !toolsPanel) return;
    toolsBtn.setAttribute("aria-expanded", open ? "true" : "false");
    toolsPanel.hidden = !open;
    if (toolsWrap) toolsWrap.classList.toggle("is-open", open);
    if (open && focusFirst) {
      const first = getToolLinks()[0];
      if (first && typeof first.focus === "function") first.focus();
    } else if (!open && restoreFocus && typeof toolsBtn.focus === "function") {
      toolsBtn.focus();
    }
  };

  const setDrawerOpen = (open, { restoreFocus = false } = {}) => {
    if (!navToggle) return;
    navToggle.setAttribute("aria-expanded", open ? "true" : "false");
    nav.classList.toggle("is-open", open);
    header.classList.toggle("nav-open", open);
    const labelEl = navToggle.querySelector(".nav-toggle-label");
    if (labelEl) labelEl.textContent = open ? "Close" : "Menu";
    if (open) {
      setToolsOpen(true);
    } else {
      setToolsOpen(false);
      if (restoreFocus && typeof navToggle.focus === "function") {
        navToggle.focus();
      }
    }
  };

  if (toolsBtn && toolsPanel) {
    toolsBtn.addEventListener("click", (e) => {
      e.preventDefault();
      setToolsOpen(!isToolsOpen());
    });

    toolsBtn.addEventListener("keydown", (e) => {
      if (e.key === "ArrowDown") {
        e.preventDefault();
        setToolsOpen(true, { focusFirst: true });
      } else if (e.key === "Escape" && isToolsOpen()) {
        e.preventDefault();
        setToolsOpen(false, { restoreFocus: true });
      }
    });

    toolsPanel.addEventListener("keydown", (e) => {
      const links = getToolLinks();
      if (!links.length) return;
      const idx = links.indexOf(doc.activeElement);

      if (e.key === "ArrowDown") {
        e.preventDefault();
        const next = idx < 0 || idx === links.length - 1 ? 0 : idx + 1;
        links[next].focus();
      } else if (e.key === "ArrowUp") {
        e.preventDefault();
        const prev = idx <= 0 ? links.length - 1 : idx - 1;
        links[prev].focus();
      } else if (e.key === "Home") {
        e.preventDefault();
        links[0].focus();
      } else if (e.key === "End") {
        e.preventDefault();
        links[links.length - 1].focus();
      } else if (e.key === "Escape") {
        e.preventDefault();
        e.stopPropagation();
        setToolsOpen(false, { restoreFocus: true });
      }
    });

    if (toolsWrap) {
      toolsWrap.addEventListener("focusout", (e) => {
        if (isMobile() || !isToolsOpen()) return;
        const nextFocus = e.relatedTarget;
        if (nextFocus && !toolsWrap.contains(nextFocus)) {
          setToolsOpen(false);
        }
      });
    }
  }

  if (navToggle) {
    navToggle.addEventListener("click", (e) => {
      e.preventDefault();
      setDrawerOpen(!isDrawerOpen());
    });
  }

  const onDocumentClick = (e) => {
    const target = e.target;
    if (!target) return;

    if (isDrawerOpen()) {
      if (!header.contains(target)) {
        setDrawerOpen(false);
        return;
      }
      if (target.closest && target.closest('nav[aria-label="Primary"] a[href]')) {
        setDrawerOpen(false);
        return;
      }
    }

    if (!isMobile() && isToolsOpen() && toolsWrap && !toolsWrap.contains(target)) {
      setToolsOpen(false);
    }
  };

  const onHeaderFocusout = (e) => {
    if (!isDrawerOpen()) return;
    const nextFocus = e.relatedTarget;
    if (nextFocus && !isWithinDrawer(nextFocus)) {
      setDrawerOpen(false);
    }
  };

  const onDocumentFocusin = (e) => {
    if (!isDrawerOpen()) return;
    const target = e.target || doc.activeElement;
    if (target && !isWithinDrawer(target)) {
      setDrawerOpen(false);
    }
  };

  const onDocumentKeydown = (e) => {
    if (e.key !== "Escape") return;
    if (isDrawerOpen()) {
      e.preventDefault();
      const restoreFocus =
        isWithinDrawer(doc.activeElement) || !doc.activeElement || doc.activeElement === doc.body;
      setDrawerOpen(false, { restoreFocus });
    } else if (isToolsOpen()) {
      e.preventDefault();
      setToolsOpen(false, { restoreFocus: true });
    }
  };

  const onResize = () => {
    if (!isMobile() && isDrawerOpen()) {
      setDrawerOpen(false);
    }
  };

  header.addEventListener("focusout", onHeaderFocusout);
  doc.addEventListener("focusin", onDocumentFocusin);
  doc.addEventListener("click", onDocumentClick);
  doc.addEventListener("keydown", onDocumentKeydown);
  if (typeof win.addEventListener === "function") {
    win.addEventListener("resize", onResize);
  }

  return {
    setToolsOpen,
    setDrawerOpen,
    isToolsOpen,
    isDrawerOpen,
    destroy() {
      header.removeEventListener("focusout", onHeaderFocusout);
      doc.removeEventListener("focusin", onDocumentFocusin);
      doc.removeEventListener("click", onDocumentClick);
      doc.removeEventListener("keydown", onDocumentKeydown);
      if (typeof win.removeEventListener === "function") {
        win.removeEventListener("resize", onResize);
      }
    },
  };
}

if (typeof document !== "undefined" && typeof window !== "undefined") {
  if (document.readyState === "loading") {
    document.addEventListener("DOMContentLoaded", () => initNav(document, window), { once: true });
  } else {
    initNav(document, window);
  }
}
