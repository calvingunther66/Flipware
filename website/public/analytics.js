/*
 * Google Analytics 4 for flipware-fw.dev (property "Flipware Website").
 *
 * - Consent Mode v2: ads storage is always denied. Analytics storage starts
 *   denied in the EEA, UK and Switzerland until the visitor allows it, and is
 *   granted elsewhere unless the visitor declines. Either way the banner lets
 *   anyone change their mind, and the choice is remembered in this browser.
 * - Besides GA's own page views, scrolls, outbound clicks and engagement
 *   time, this sends:
 *     cta_click      {cta}            Download / How to install / Source code / nav links
 *     section_view   {section}        a section scrolled at least 40% into view
 *     read_time      {seconds}        visible time on page passed 15/30/60/120/300 s
 *     copy_command   {command}        build command copied
 *   and from the web installer (/update/; never anything about the Flipper):
 *     installer_unsupported            the browser has no Web Serial
 *     installer_package  {source, release}  a package was chosen and checked
 *     installer_connect  {result}      ok / no_answer / error
 *     installer_start    {source}      Install pressed
 *     installer_done                   the Flipper restarted into its updater
 *     installer_error    {kind}        install / an RPC status name / other
 */
(() => {
  const GA_ID = "G-Y6HF4R88SX";
  const KEY = "flipware-analytics-consent";
  const DISMISS_KEY = "flipware-analytics-consent-dismissed";

  window.dataLayer = window.dataLayer || [];
  function gtag() {
    window.dataLayer.push(arguments);
  }
  window.gtag = gtag;

  const strict = [
    "AT",
    "BE",
    "BG",
    "HR",
    "CY",
    "CZ",
    "DK",
    "EE",
    "FI",
    "FR",
    "DE",
    "GR",
    "HU",
    "IE",
    "IT",
    "LV",
    "LT",
    "LU",
    "MT",
    "NL",
    "PL",
    "PT",
    "RO",
    "SK",
    "SI",
    "ES",
    "SE",
    "IS",
    "LI",
    "NO",
    "GB",
    "CH",
  ];
  const adsDenied = {
    ad_storage: "denied",
    ad_user_data: "denied",
    ad_personalization: "denied",
  };
  gtag("consent", "default", { analytics_storage: "granted", ...adsDenied });
  gtag("consent", "default", { analytics_storage: "denied", region: strict, ...adsDenied });

  function readChoice() {
    try {
      return localStorage.getItem(KEY);
    } catch {
      return null;
    }
  }
  function saveChoice(v) {
    try {
      localStorage.setItem(KEY, v);
    } catch {}
  }
  function readDismissed() {
    try {
      return sessionStorage.getItem(DISMISS_KEY) === "1";
    } catch {
      return false;
    }
  }
  function saveDismissed() {
    try {
      sessionStorage.setItem(DISMISS_KEY, "1");
    } catch {}
  }
  function clearDismissed() {
    try {
      sessionStorage.removeItem(DISMISS_KEY);
    } catch {}
  }

  let choice = readChoice();
  if (choice === "granted" || choice === "denied") {
    gtag("consent", "update", { analytics_storage: choice });
  }

  gtag("js", new Date());
  gtag("config", GA_ID);

  const s = document.createElement("script");
  s.async = true;
  s.src = `https://www.googletagmanager.com/gtag/js?id=${GA_ID}`;
  document.head.appendChild(s);

  function track(name, params) {
    gtag("event", name, params || {});
  }

  function setupBanner() {
    const banner = document.getElementById("consent");
    if (!banner) return;
    const reopen = document.getElementById("consent-open");
    const hasDialogApi =
      typeof banner.showModal === "function" &&
      typeof banner.show === "function" &&
      typeof banner.close === "function";
    let returnFocusTo = null;
    let lastExternalFocus = null;
    let shouldRestoreNonModalFocus = false;
    let isModalOpen = false;
    const root = document.documentElement;
    let resizeObserver = null;
    let watchingClearance = false;

    function isTrackableExternalElement(el) {
      if (
        !el ||
        el === document ||
        el === window ||
        el === document.body ||
        el === document.documentElement
      ) {
        return false;
      }
      if (banner.contains(el)) return false;
      return typeof el.focus === "function";
    }

    function isUsableFocusTarget(el) {
      if (!isTrackableExternalElement(el)) return false;
      if (typeof el.isConnected === "boolean" ? !el.isConnected : !document.contains(el)) {
        return false;
      }
      if (el.disabled || (typeof el.hasAttribute === "function" && el.hasAttribute("disabled"))) {
        return false;
      }
      if (typeof el.matches === "function") {
        try {
          if (el.matches(":disabled")) return false;
        } catch {}
      }
      let node = el;
      while (node && node.nodeType === 1) {
        if (
          node.hidden ||
          (typeof node.hasAttribute === "function" && node.hasAttribute("hidden"))
        ) {
          return false;
        }
        if (typeof node.hasAttribute === "function" && node.hasAttribute("inert")) {
          return false;
        }
        if (typeof window.getComputedStyle === "function") {
          const nodeStyle = window.getComputedStyle(node);
          if (nodeStyle?.display === "none") return false;
        }
        node = node.parentElement;
      }
      if (typeof window.getComputedStyle === "function") {
        const elStyle = window.getComputedStyle(el);
        if (elStyle?.visibility === "hidden" || elStyle?.visibility === "collapse") {
          return false;
        }
      }
      if (
        typeof el.checkVisibility === "function" &&
        !el.checkVisibility({ checkVisibilityCSS: true })
      ) {
        return false;
      }
      return true;
    }

    function resolveNonModalFocusTarget(tracked) {
      if (isUsableFocusTarget(tracked)) return tracked;
      if (isUsableFocusTarget(reopen)) return reopen;
      const main = document.getElementById("main");
      if (isUsableFocusTarget(main)) return main;
      return null;
    }

    function isOpen() {
      return hasDialogApi ? banner.open : banner.hasAttribute("open") && !banner.hidden;
    }

    function isNonModalOpen() {
      return isOpen() && !isModalOpen;
    }

    function updateClearance() {
      if (!isNonModalOpen()) {
        clearClearance();
        return;
      }
      const rect = banner.getBoundingClientRect();
      root.style.setProperty("--consent-clearance", `${Math.ceil(rect.height + 32)}px`);
    }

    function handleFocusIn(e) {
      if (!isNonModalOpen()) return;
      const target = e.target;
      if (!target || target === document || target === window) return;
      if (banner.contains(target)) return;
      if (isTrackableExternalElement(target)) {
        lastExternalFocus = target;
      }
      if (typeof target.getBoundingClientRect !== "function") return;
      const dialogRect = banner.getBoundingClientRect();
      if (dialogRect.height <= 0) return;
      const safeBottom = dialogRect.top - 16;
      const targetRect = target.getBoundingClientRect();
      if (targetRect.bottom > safeBottom) {
        let delta = Math.ceil(targetRect.bottom - safeBottom);
        if (Number.isFinite(targetRect.top)) {
          const maxDelta = Math.max(0, Math.floor(targetRect.top - 16));
          if (delta > maxDelta) delta = maxDelta;
        }
        if (delta > 0 && typeof window.scrollBy === "function") {
          window.scrollBy(0, delta);
        }
      }
    }

    function startClearance() {
      updateClearance();
      if (watchingClearance) return;
      watchingClearance = true;
      if (typeof window.ResizeObserver === "function") {
        resizeObserver = new window.ResizeObserver(updateClearance);
        resizeObserver.observe(banner);
      }
      window.addEventListener("resize", updateClearance);
      document.addEventListener("focusin", handleFocusIn);
    }

    function clearClearance() {
      root.style.removeProperty("--consent-clearance");
      if (resizeObserver) {
        resizeObserver.disconnect();
        resizeObserver = null;
      }
      if (watchingClearance) {
        watchingClearance = false;
        window.removeEventListener("resize", updateClearance);
        document.removeEventListener("focusin", handleFocusIn);
      }
    }

    function restoreFocus() {
      if (isOpen()) return;
      const restoreNonModal = shouldRestoreNonModalFocus;
      const trackedFocus = lastExternalFocus;
      shouldRestoreNonModalFocus = false;
      lastExternalFocus = null;
      isModalOpen = false;
      clearClearance();
      let target = returnFocusTo;
      returnFocusTo = null;
      if (!target && restoreNonModal) {
        target = resolveNonModalFocusTarget(trackedFocus);
      }
      if (typeof target?.focus === "function") {
        target.focus();
      }
    }

    function openNonModal() {
      returnFocusTo = null;
      shouldRestoreNonModalFocus = false;
      isModalOpen = false;
      const prevFocus = document.activeElement;
      lastExternalFocus = isTrackableExternalElement(prevFocus) ? prevFocus : null;
      if (hasDialogApi) {
        if (!banner.open) {
          banner.show();
          if (banner.contains(document.activeElement)) {
            if (prevFocus && prevFocus !== document.body && typeof prevFocus.focus === "function") {
              prevFocus.focus({ preventScroll: true });
            } else if (typeof document.activeElement.blur === "function") {
              document.activeElement.blur();
            }
          }
        }
      } else {
        banner.setAttribute("open", "");
        banner.hidden = false;
      }
      startClearance();
    }

    function openModal(trigger) {
      shouldRestoreNonModalFocus = false;
      lastExternalFocus = null;
      clearClearance();
      if (hasDialogApi) {
        if (banner.open) banner.close();
        returnFocusTo = trigger || null;
        isModalOpen = true;
        banner.showModal();
      } else {
        returnFocusTo = trigger || null;
        isModalOpen = true;
        banner.setAttribute("open", "");
        banner.hidden = false;
        const firstBtn = banner.querySelector("button");
        if (typeof firstBtn?.focus === "function") firstBtn.focus();
      }
    }

    function closeBanner() {
      shouldRestoreNonModalFocus =
        isNonModalOpen() &&
        Boolean(document.activeElement && banner.contains(document.activeElement));
      clearClearance();
      if (hasDialogApi) {
        if (banner.open) banner.close();
        restoreFocus();
      } else {
        banner.removeAttribute("open");
        banner.hidden = true;
        restoreFocus();
      }
    }

    if (!choice && !readDismissed()) openNonModal();

    banner.addEventListener("click", (e) => {
      const target = e.target?.closest
        ? e.target.closest("[data-consent], [data-consent-close]")
        : e.target;
      if (!target) return;
      if (target.hasAttribute("data-consent-close")) {
        if (isNonModalOpen()) saveDismissed();
        closeBanner();
        return;
      }
      const v = target.getAttribute("data-consent");
      if (!v) return;
      choice = v;
      saveChoice(v);
      clearDismissed();
      gtag("consent", "update", { analytics_storage: v });
      closeBanner();
    });

    banner.addEventListener("cancel", () => {
      if (!hasDialogApi) closeBanner();
    });
    banner.addEventListener("close", restoreFocus);

    function hasOtherOpenDialog() {
      try {
        for (const dialog of document.querySelectorAll("dialog:modal")) {
          if (dialog !== banner) return true;
        }
      } catch {}
      for (const dialog of document.querySelectorAll("dialog")) {
        if (dialog === banner || dialog.hidden) continue;
        if (dialog.open || dialog.hasAttribute("open")) return true;
      }
      return false;
    }

    function hasExpandedExternalDisclosure() {
      for (const el of document.querySelectorAll('[aria-expanded="true"]')) {
        if (banner.contains(el)) continue;
        if (el.hasAttribute("data-toggle-group")) continue;
        return true;
      }
      return false;
    }

    function isEditableControl(el) {
      if (el?.nodeType !== 1 || banner.contains(el)) return false;
      const tag = el.tagName?.toUpperCase() || "";
      if (tag === "TEXTAREA" || tag === "SELECT") return true;
      if (tag === "INPUT") {
        const type = (el.getAttribute("type") || "text").toLowerCase();
        return (
          type !== "button" &&
          type !== "submit" &&
          type !== "reset" &&
          type !== "checkbox" &&
          type !== "radio" &&
          type !== "file" &&
          type !== "image" &&
          type !== "hidden"
        );
      }
      if (el.isContentEditable) return true;
      if (typeof el.closest === "function") {
        const editableAncestor = el.closest("[contenteditable]");
        if (editableAncestor && !banner.contains(editableAncestor)) {
          const attr = editableAncestor.getAttribute("contenteditable");
          if (attr !== null && attr.toLowerCase() !== "false") return true;
        }
      }
      return false;
    }

    document.addEventListener("keydown", (e) => {
      if (e.key !== "Escape" || e.defaultPrevented || !isOpen()) return;
      if (isModalOpen) {
        if (!hasDialogApi) {
          closeBanner();
        }
        return;
      }
      if (
        hasOtherOpenDialog() ||
        hasExpandedExternalDisclosure() ||
        isEditableControl(e.target) ||
        isEditableControl(document.activeElement)
      ) {
        return;
      }
      saveDismissed();
      closeBanner();
    });

    if (reopen) {
      reopen.addEventListener("click", (e) => {
        e.preventDefault();
        openModal(reopen);
      });
    }
  }

  function setupCtas() {
    document.querySelectorAll("[data-cta]").forEach((el) => {
      el.addEventListener("click", () => {
        track("cta_click", { cta: el.getAttribute("data-cta") });
      });
    });
  }

  function setupSections() {
    if (!("IntersectionObserver" in window)) return;
    const seen = {};
    const io = new IntersectionObserver(
      (entries) => {
        entries.forEach((en) => {
          const id = en.target.id;
          if (en.isIntersecting && id && !seen[id]) {
            seen[id] = true;
            track("section_view", { section: id });
          }
        });
      },
      { threshold: 0.4 },
    );
    document.querySelectorAll("section[id]").forEach((el) => {
      io.observe(el);
    });
  }

  function setupReadTime() {
    const marks = [15, 30, 60, 120, 300];
    let visibleMs = 0;
    let last = Date.now();
    setInterval(() => {
      const now = Date.now();
      if (document.visibilityState === "visible") visibleMs += now - last;
      last = now;
      while (marks.length && visibleMs >= marks[0] * 1000) {
        track("read_time", { seconds: marks.shift() });
      }
    }, 1000);
  }

  function setupCopy() {
    document.querySelectorAll("[data-copy]").forEach((btn) => {
      let resetTimer = null;
      let announceTimer = null;
      const clearTimers = () => {
        if (announceTimer !== null) {
          clearTimeout(announceTimer);
          announceTimer = null;
        }
        if (resetTimer !== null) {
          clearTimeout(resetTimer);
          resetTimer = null;
        }
      };
      btn.addEventListener("click", () => {
        const target = document.getElementById(btn.getAttribute("data-copy"));
        if (!target) return;
        const container = btn.closest?.(".code") ?? null;
        const status = container?.querySelector("[data-copy-status]") ?? null;
        const pre = container ? container.querySelector("pre") : (target.closest?.("pre") ?? null);
        const label =
          (btn.getAttribute("data-copy-label") || pre?.getAttribute("aria-label") || "").trim() ||
          "Code";
        const failMessage =
          (btn.getAttribute("data-copy-error") || "").trim() ||
          "Copy failed. Select and copy the text manually.";
        const text = target.innerText || target.textContent || "";
        const announce = (message) => {
          if (!status) return;
          if (announceTimer !== null) {
            clearTimeout(announceTimer);
            announceTimer = null;
          }
          status.textContent = "";
          announceTimer = setTimeout(() => {
            announceTimer = null;
            status.textContent = message;
          }, 0);
        };
        const done = () => {
          clearTimers();
          btn.textContent = "Copied";
          announce(`${label} copied to clipboard`);
          resetTimer = setTimeout(() => {
            btn.textContent = "Copy";
            if (status) status.textContent = "";
            resetTimer = null;
          }, 1500);
        };
        const fail = () => {
          clearTimers();
          btn.textContent = "Copy";
          announce(failMessage);
        };
        if (typeof navigator.clipboard?.writeText === "function") {
          try {
            Promise.resolve(navigator.clipboard.writeText(text)).then(done, fail);
          } catch {
            fail();
          }
        } else {
          fail();
        }
        track("copy_command", { command: btn.getAttribute("data-copy") });
      });
    });
  }

  function init() {
    setupBanner();
    setupCtas();
    setupSections();
    setupReadTime();
    setupCopy();
  }
  if (document.readyState === "loading") document.addEventListener("DOMContentLoaded", init);
  else init();
})();
