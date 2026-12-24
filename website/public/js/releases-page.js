// The /releases/ page: lists GitHub releases (see releases-api.js).
import { render } from "./markdown.js";
import { loadReleases, loadReleaseNotes, buildMobileInstallUrl } from "./releases-api.js";
import { announcePolite } from "./a11y-announce.js";
import { preserveFocus } from "./flipper/focus.js";
import { setStatus } from "./status-banner.js";

const box = document.getElementById("releases");
const status = document.getElementById("releases-status");
const mb = (n) => (n / 1048576).toFixed(1) + " MB";

function el(tag, attrs = {}, ...kids) {
  const e = document.createElement(tag);
  for (const [k, v] of Object.entries(attrs)) {
    if (k === "class") e.className = v;
    else e.setAttribute(k, v);
  }
  e.append(...kids);
  return e;
}

// Files a person might want, in this order; the rest stay on GitHub.
const HOSTAUTH_PLATFORMS = [
  {
    key: "macos",
    title: "macOS (Universal)",
    desc: "Touch ID, background LaunchAgent, and timed grant",
    match: /^flipware-auth-macos(?:-[A-Za-z0-9._-]+)?\.tar\.gz$/,
  },
  {
    key: "windows",
    title: "Windows (64-bit)",
    desc: "Windows Hello, background logon service, and timed grant",
    match: /^flipware-auth-windows(?:-[A-Za-z0-9._-]+)?\.zip$/,
  },
  {
    key: "linux",
    title: "Linux (x86_64)",
    desc: "FIDO2 USB key, systemd user service, and udev rules",
    match: /^flipware-auth-linux(?:-[A-Za-z0-9._-]+)?\.tar\.gz$/,
  },
];

function isHostAuthAsset(name) {
  return HOSTAUTH_PLATFORMS.some((p) => p.match.test(name));
}

const RELEASE_ASSET_RULES = [
  {
    key: "qflipper-tgz",
    group: "primary",
    title: "qFlipper update (.tgz)",
    desc: "Install over USB with the qFlipper desktop app",
    shortLabel: "qFlipper .tgz",
    match: /^flipper-z-f7-update-.*\.tgz$/i,
  },
  {
    key: "sd-zip",
    group: "primary",
    title: "SD card update (.zip)",
    desc: "Copy to your SD card to update without a computer app",
    shortLabel: "SD card .zip",
    match: /^flipper-z-f7-update-.*\.zip$/i,
  },
  {
    key: "vgm-uf2",
    group: "primary",
    title: "Video Game Module firmware (.uf2)",
    desc: "Firmware for HDMI and USB desktop streaming",
    shortLabel: "VGM .uf2",
    match: /\.uf2$/i,
  },
  {
    key: "recovery-dfu",
    group: "advanced",
    title: "Recovery image (.dfu)",
    desc: "Recovery only, when the Flipper does not boot",
    shortLabel: "Recovery .dfu",
    match: /\.dfu$/i,
  },
  {
    key: "sdk-zip",
    group: "advanced",
    title: "App SDK (.zip)",
    desc: "Building apps against this release",
    shortLabel: "App SDK",
    match: /^flipper-z-f7-sdk-.*\.zip$/i,
  },
  {
    key: "checksums",
    group: "advanced",
    title: "Checksums (SHA256SUMS)",
    desc: "Checking that a download is intact",
    shortLabel: "SHA256SUMS",
    match: /^SHA256SUMS$/,
  },
];

const QUALIFYING_ASSET_RE = /\.(?:tgz|zip|uf2|dfu)$/i;
const FALLBACK_ASSET_META = {
  key: "other",
  group: "advanced",
  rank: RELEASE_ASSET_RULES.length,
  title: "Additional file",
  desc: "Other release archive",
  shortLabel: "Other files",
};

function classifyReleaseAsset(name) {
  if (typeof name !== "string" || isHostAuthAsset(name)) return null;
  const idx = RELEASE_ASSET_RULES.findIndex((rule) => rule.match.test(name));
  if (idx >= 0) return { ...RELEASE_ASSET_RULES[idx], rank: idx };
  if (QUALIFYING_ASSET_RE.test(name)) return FALLBACK_ASSET_META;
  return null;
}

function buildChevronIcon() {
  const ns = "http://www.w3.org/2000/svg";
  const svg = document.createElementNS(ns, "svg");
  svg.setAttribute("class", "release-advanced-chevron");
  svg.setAttribute("aria-hidden", "true");
  svg.setAttribute("viewBox", "0 0 20 20");
  svg.setAttribute("fill", "currentColor");
  const path = document.createElementNS(ns, "path");
  path.setAttribute("fill-rule", "evenodd");
  path.setAttribute("clip-rule", "evenodd");
  path.setAttribute(
    "d",
    "M7.21 14.77a.75.75 0 01.02-1.06L11.168 10 7.23 6.29a.75.75 0 111.04-1.08l4.5 4.25a.75.75 0 010 1.08l-4.5 4.25a.75.75 0 01-1.06-.02z",
  );
  svg.append(path);
  return svg;
}

function buildDownloadRow(asset, meta, release, label, qualify) {
  const assetText = `${asset.name}${asset.size && asset.size >= 104858 ? ` (${mb(asset.size)})` : ""}`;
  const assetAttrs = { class: "btn release-download-btn", href: asset.url };
  if (label && (!release.tag || !asset.name.includes(release.tag))) {
    assetAttrs["aria-label"] = qualify(assetText);
  }
  return el(
    "div",
    { class: "release-download-row" },
    el(
      "div",
      { class: "release-download-info" },
      el("div", { class: "release-download-title" }, meta.title),
      el("p", { class: "release-download-desc" }, meta.desc),
    ),
    el("a", assetAttrs, assetText),
  );
}

const HOSTAUTH_CMD = "flipware-auth setup";

function releaseLabel(release) {
  const name = typeof release?.name === "string" ? release.name.trim() : "";
  if (name) return name;
  return typeof release?.tag === "string" ? release.tag.trim() : "";
}

function buildHostAuthPanel(release) {
  const matched = HOSTAUTH_PLATFORMS.map((p) => ({
    platform: p,
    asset: (release.assets || []).find((a) => p.match.test(a.name)),
  })).filter((entry) => entry.asset);

  if (!matched.length) return null;

  const relLabel = releaseLabel(release);
  const grid = el("div", { class: "hostauth-grid" });
  for (const { platform, asset } of matched) {
    const label = asset.name;
    grid.append(
      el(
        "div",
        { class: "hostauth-card", "data-os": platform.key },
        el(
          "div",
          {},
          el("h4", {}, platform.title),
          el("p", { class: "hostauth-card-desc" }, platform.desc),
        ),
        el(
          "a",
          {
            class: "btn primary hostauth-btn",
            href: asset.url,
            "data-cta": `release_hostauth_${platform.key}`,
          },
          label,
        ),
      ),
    );
  }

  const copyBtn = el(
    "button",
    {
      type: "button",
      class: "copy-inline",
      "aria-label": relLabel
        ? `Copy host sign-in CLI command for ${relLabel}`
        : "Copy host sign-in CLI command",
    },
    "Copy",
  );
  copyBtn.addEventListener("click", () => {
    const clip = globalThis.navigator?.clipboard;
    if (clip && typeof clip.writeText === "function") {
      clip
        .writeText(HOSTAUTH_CMD)
        .then(() => {
          copyBtn.textContent = "Copied";
          announcePolite("Host sign-in command copied to clipboard", { force: true });
          setTimeout(() => {
            copyBtn.textContent = "Copy";
          }, 1500);
        })
        .catch(() => {
          announcePolite("Copy failed. Select and copy the command manually.", { force: true });
        });
    } else {
      announcePolite("Copy failed. Select and copy the command manually.", { force: true });
    }
  });

  const cmdBox = el(
    "div",
    { class: "hostauth-cmd" },
    el(
      "code",
      {
        tabindex: "0",
        role: "group",
        "aria-label": relLabel
          ? `Host sign-in CLI command for ${relLabel}`
          : "Host sign-in CLI command",
      },
      HOSTAUTH_CMD,
    ),
    copyBtn,
  );

  return el(
    "section",
    {
      class: "hostauth-panel",
      "aria-label": relLabel
        ? `Host sign-in desktop CLI for ${relLabel}`
        : "Host sign-in desktop CLI",
    },
    el("h3", { class: "hostauth-title" }, "Host sign-in desktop CLI (flipware-auth)"),
    el(
      "p",
      { class: "hostauth-desc" },
      "Unlock a PIN-locked Flipper Zero over USB with Touch ID, Windows Hello, or a FIDO2 security key. No build tools or Python needed.",
    ),
    grid,
    cmdBox,
  );
}

function isDevRelease(r) {
  return r?.channel === "dev" || r?.tag === "flpw-dev";
}

const EAGER_NOTES_COUNT = 2;
const NOTES_OBSERVER_MARGIN = "200px 0px";

let renderGen = 0;
let notesObserver = null;
let cardEntriesByTag = new Map();
let cardEntriesByEl = new WeakMap();

function currentHashTag() {
  if (!location.hash || location.hash === "#") return "";
  try {
    return decodeURIComponent(location.hash.slice(1));
  } catch {
    return location.hash.slice(1);
  }
}

function resetNotesState() {
  renderGen++;
  if (notesObserver) {
    notesObserver.disconnect();
    notesObserver = null;
  }
  cardEntriesByTag = new Map();
  cardEntriesByEl = new WeakMap();
}

function renderNotesHtml(notesEl, markdown) {
  // render() escapes everything and keeps only http(s) links.
  notesEl.innerHTML = markdown ? render(markdown, { headingOffset: 1 }) : "<p>No notes.</p>";
}

function loadCardNotes(entry) {
  if (!entry || entry.gen !== renderGen) return Promise.resolve();
  if (entry.state === "loaded" || entry.state === "loading") {
    return entry.promise || Promise.resolve();
  }
  notesObserver?.unobserve(entry.article);
  if (typeof entry.release.notes === "string") {
    renderNotesHtml(entry.notesEl, entry.release.notes);
    entry.notesEl.removeAttribute("aria-busy");
    entry.state = "loaded";
    return Promise.resolve();
  }
  const gen = entry.gen;
  entry.state = "loading";
  entry.notesEl.setAttribute("aria-busy", "true");
  entry.notesEl.textContent = "";
  entry.notesEl.append(el("p", { class: "note" }, "Loading release notes…"));

  const promise = loadReleaseNotes(entry.release)
    .then((data) => {
      if (gen !== renderGen || !entry.notesEl.isConnected) return;
      const text = typeof data?.notes === "string" ? data.notes : (entry.release.notes ?? "");
      renderNotesHtml(entry.notesEl, text);
      entry.notesEl.removeAttribute("aria-busy");
      entry.state = "loaded";
      entry.promise = null;
    })
    .catch(() => {
      if (gen !== renderGen || !entry.notesEl.isConnected) return;
      entry.state = "error";
      entry.promise = null;
      entry.notesEl.removeAttribute("aria-busy");
      entry.notesEl.textContent = "";
      const errP = el("p", { role: "status" });
      setStatus(errP, "Couldn't load release notes.", "bad", {
        extraClass: "note",
        focusKeyPrefix: `status:notes:${entry.release.tag}`,
        actions: [
          {
            label: "Retry",
            ariaLabel: entry.label ? `Retry loading release notes for ${entry.label}` : undefined,
            onClick: () => loadCardNotes(entry),
          },
        ],
        link: entry.release.url ? { href: entry.release.url, text: "Read on GitHub" } : null,
      });
      entry.notesEl.append(errP);
    });

  entry.promise = promise;
  return promise;
}

function onHashChange() {
  const tag = currentHashTag();
  if (!tag) return;
  const entry = cardEntriesByTag.get(tag);
  if (entry) {
    loadCardNotes(entry);
    entry.article.scrollIntoView?.();
  }
}

window.addEventListener("hashchange", onHashChange);

function show(releases) {
  resetNotesState();
  const gen = renderGen;
  box.removeAttribute("aria-busy");
  box.textContent = "";
  const tagged = releases.filter((r) => !isDevRelease(r));
  if (!tagged.length) {
    setStatus(status, "No releases yet.", "", { extraClass: "note" });
    return;
  }

  const IO = globalThis.IntersectionObserver || window.IntersectionObserver;
  const hasIO = typeof IO === "function";
  if (hasIO) {
    notesObserver = new IO(
      (entries) => {
        if (gen !== renderGen) return;
        for (const ioEntry of entries) {
          if (!ioEntry.isIntersecting) continue;
          const cardEntry = cardEntriesByEl.get(ioEntry.target);
          notesObserver?.unobserve(ioEntry.target);
          if (cardEntry) loadCardNotes(cardEntry);
        }
      },
      { rootMargin: NOTES_OBSERVER_MARGIN },
    );
  }

  const hashTag = currentHashTag();
  const fragment = document.createDocumentFragment();
  const immediateFetches = [];
  const toObserve = [];

  for (let i = 0; i < tagged.length; i++) {
    const r = tagged[i];
    const date = r.date
      ? new Date(r.date).toLocaleDateString(undefined, {
          year: "numeric",
          month: "long",
          day: "numeric",
        })
      : "";
    const head = el(
      "header",
      {},
      el("h2", {}, r.name),
      el(
        "span",
        { class: "meta" },
        [r.tag !== r.name ? r.tag : "", date, r.prerelease ? "pre-release" : ""]
          .filter(Boolean)
          .join(" · "),
      ),
    );
    const notes = el("div", { class: "notes" });
    const label = releaseLabel(r);
    const qualify = (text) => (label ? `${text} for ${label}` : text);
    const assets = el("div", { class: "assets" });
    const actionsBar = el("div", { class: "release-actions" });
    const primaryActions = el("div", { class: "release-actions-primary" });
    if (r.package) {
      primaryActions.append(
        el(
          "a",
          {
            class: "btn primary",
            href: "/update/?tag=" + encodeURIComponent(r.tag),
            "data-cta": "release_install",
            ...(label ? { "aria-label": qualify("Install in browser") } : {}),
          },
          "Install in browser",
        ),
      );
      const mobileUrl = buildMobileInstallUrl(r, window.location?.origin);
      if (mobileUrl) {
        primaryActions.append(
          el(
            "a",
            {
              class: "btn",
              href: mobileUrl,
              target: "_blank",
              rel: "noopener",
              "data-cta": "release_install_mobile",
              ...(label ? { "aria-label": qualify("Install on Mobile (Bluetooth)") } : {}),
            },
            "Install on Mobile (Bluetooth)",
          ),
        );
      }
    }
    const hasUf2 = (r.assets || []).some((a) => /\.uf2$/i.test(a.name));
    if (hasUf2) {
      primaryActions.append(
        el(
          "a",
          { class: "btn", href: "/vgm/", "data-cta": "release_vgm_viewer" },
          "Open VGM Viewer",
        ),
      );
    }
    if (primaryActions.childElementCount > 0) {
      actionsBar.append(primaryActions);
    }
    actionsBar.append(
      el(
        "a",
        {
          class: "btn release-github-link",
          href: r.url,
          ...(label ? { "aria-label": qualify("On GitHub") } : {}),
        },
        "On GitHub",
      ),
    );
    assets.append(actionsBar);

    const classified = (r.assets || [])
      .map((asset) => {
        const meta = classifyReleaseAsset(asset?.name);
        return meta ? { asset, meta } : null;
      })
      .filter(Boolean)
      .sort((x, y) => x.meta.rank - y.meta.rank);

    const primaryDownloads = classified.filter((entry) => entry.meta.group === "primary");
    const advancedDownloads = classified.filter((entry) => entry.meta.group === "advanced");

    if (primaryDownloads.length > 0) {
      const downloadsList = el("div", { class: "release-downloads" });
      for (const { asset, meta } of primaryDownloads) {
        downloadsList.append(buildDownloadRow(asset, meta, r, label, qualify));
      }
      assets.append(downloadsList);
    }

    if (advancedDownloads.length > 0) {
      const previewLabels = [...new Set(advancedDownloads.map((entry) => entry.meta.shortLabel))];
      const summary = el(
        "summary",
        { class: "release-advanced-summary" },
        el(
          "span",
          { class: "release-advanced-title" },
          buildChevronIcon(),
          el("span", {}, `Advanced files and checksums (${advancedDownloads.length})`),
        ),
        el("span", { class: "release-advanced-preview" }, previewLabels.join(", ")),
      );
      const advancedList = el("div", { class: "release-downloads release-advanced-list" });
      const details = el("details", { class: "release-advanced" }, summary, advancedList);
      let populated = false;
      const onToggle = () => {
        if (!details.open || populated) return;
        populated = true;
        details.removeEventListener("toggle", onToggle);
        const rowsFrag = document.createDocumentFragment();
        for (const { asset, meta } of advancedDownloads) {
          rowsFrag.append(buildDownloadRow(asset, meta, r, label, qualify));
        }
        advancedList.append(rowsFrag);
      };
      details.addEventListener("toggle", onToggle);
      assets.append(details);
    }
    const firmwareBlock = el(
      "div",
      { class: "firmware-packages" },
      el("h3", { class: "section-label" }, "Firmware packages"),
      assets,
    );
    const article = el("article", { class: "release", id: r.tag }, head, notes, firmwareBlock);
    const cardEntry = {
      release: r,
      article,
      notesEl: notes,
      label,
      gen,
      state: "idle",
      promise: null,
    };
    cardEntriesByTag.set(r.tag, cardEntry);
    cardEntriesByEl.set(article, cardEntry);

    const hasInlineNotes = typeof r.notes === "string";
    const isHashTarget = Boolean(hashTag && r.tag === hashTag);
    const isEager = i < EAGER_NOTES_COUNT || isHashTarget;

    if (isEager && hasInlineNotes) {
      renderNotesHtml(notes, r.notes);
      cardEntry.state = "loaded";
    } else if (isEager) {
      immediateFetches.push(cardEntry);
    } else if (hasIO) {
      toObserve.push(article);
    } else if (hasInlineNotes) {
      renderNotesHtml(notes, r.notes);
      cardEntry.state = "loaded";
    } else {
      const loadBtn = el(
        "button",
        {
          type: "button",
          class: "btn-inline",
          ...(label ? { "aria-label": qualify("Load release notes") } : {}),
        },
        "Load release notes",
      );
      loadBtn.addEventListener("click", () => loadCardNotes(cardEntry));
      notes.append(el("p", { class: "note" }, loadBtn));
    }

    const hostAuthPanel = buildHostAuthPanel(r);
    if (hostAuthPanel) {
      fragment.append(el("div", { class: "release-entry" }, article, hostAuthPanel));
    } else {
      fragment.append(el("div", { class: "release-entry" }, article));
    }
  }

  box.append(fragment);

  for (const cardEntry of immediateFetches) {
    loadCardNotes(cardEntry);
  }
  if (notesObserver) {
    for (const article of toObserve) {
      notesObserver.observe(article);
    }
  }

  setStatus(
    status,
    `Loaded ${tagged.length} ${tagged.length === 1 ? "release" : "releases"}.`,
    "",
    {
      extraClass: "note",
    },
  );
  if (hashTag) document.getElementById(hashTag)?.scrollIntoView?.();
}

let loadingReleases = false;

function fetchReleases() {
  if (loadingReleases) return Promise.resolve();
  loadingReleases = true;
  const main = document.getElementById("main") || document.body;
  return preserveFocus(
    main,
    async () => {
      box.setAttribute("aria-busy", "true");
      setStatus(status, "Loading releases…", "", { extraClass: "note" });
      try {
        const data = await loadReleases({ view: "releases" });
        show(data.releases);
      } catch {
        resetNotesState();
        box.removeAttribute("aria-busy");
        box.textContent = "";
        setStatus(status, "Couldn't load the releases right now.", "bad", {
          extraClass: "note",
          actions: [{ label: "Retry", onClick: () => fetchReleases() }],
        });
        box.append(
          el(
            "p",
            { class: "note" },
            el(
              "a",
              { href: "https://github.com/calvingunther66/flipware/releases" },
              "See them on GitHub",
            ),
            ".",
          ),
        );
      } finally {
        loadingReleases = false;
      }
    },
    { fallback: () => [box.querySelector("a[href]"), document.getElementById("main")] },
  );
}

fetchReleases();
