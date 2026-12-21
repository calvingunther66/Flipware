// The /releases/ page: lists GitHub releases (see releases-api.js).
import { render } from "./markdown.js";
import { loadReleases, buildMobileInstallUrl } from "./releases-api.js";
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

const ORDER = [/\.tgz$/, /\.zip$/, /\.uf2$/, /\.dfu$/, /^SHA256SUMS$/];
function rank(name) {
  if (isHostAuthAsset(name)) return 99;
  const i = ORDER.findIndex((re) => re.test(name));
  return i < 0 ? 99 : i;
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

function show(releases) {
  box.removeAttribute("aria-busy");
  box.textContent = "";
  const tagged = releases.filter((r) => !isDevRelease(r));
  if (!tagged.length) {
    setStatus(status, "No releases yet.", "", { extraClass: "note" });
    return;
  }
  for (const r of tagged) {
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
    // render() escapes everything and keeps only http(s) links.
    notes.innerHTML = r.notes ? render(r.notes, { headingOffset: 1 }) : "<p>No notes.</p>";
    const label = releaseLabel(r);
    const qualify = (text) => (label ? `${text} for ${label}` : text);
    const assets = el("div", { class: "assets" });
    if (r.package) {
      assets.append(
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
        assets.append(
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
      assets.append(
        el(
          "a",
          { class: "btn", href: "/vgm/", "data-cta": "release_vgm_viewer" },
          "Open VGM Viewer",
        ),
      );
    }
    for (const a of [...(r.assets || [])]
      .filter((a) => rank(a.name) < 99)
      .sort((x, y) => rank(x.name) - rank(y.name))) {
      const assetText = `${a.name}${a.size && a.size >= 104858 ? ` (${mb(a.size)})` : ""}`;
      const assetAttrs = { class: "btn", href: a.url };
      if (label && (!r.tag || !a.name.includes(r.tag))) {
        assetAttrs["aria-label"] = qualify(assetText);
      }
      assets.append(el("a", assetAttrs, assetText));
    }
    assets.append(
      el(
        "a",
        {
          class: "btn",
          href: r.url,
          ...(label ? { "aria-label": qualify("On GitHub") } : {}),
        },
        "On GitHub",
      ),
    );
    const firmwareBlock = el(
      "div",
      { class: "firmware-packages" },
      el("h3", { class: "section-label" }, "Firmware packages"),
      assets,
    );
    const article = el("article", { class: "release", id: r.tag }, head, notes, firmwareBlock);
    const hostAuthPanel = buildHostAuthPanel(r);
    if (hostAuthPanel) {
      box.append(el("div", { class: "release-entry" }, article, hostAuthPanel));
    } else {
      box.append(el("div", { class: "release-entry" }, article));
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
  if (location.hash)
    document.getElementById(decodeURIComponent(location.hash.slice(1)))?.scrollIntoView();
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
