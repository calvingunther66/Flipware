// The /releases/ page: lists GitHub releases (see releases-api.js).
import { render } from "./markdown.js";
import { loadReleases } from "./releases-api.js";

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
const ORDER = [/\.tgz$/, /\.zip$/, /\.dfu$/, /^SHA256SUMS$/];
function rank(name) {
  const i = ORDER.findIndex((re) => re.test(name));
  return i < 0 ? 99 : i;
}

function show(releases) {
  box.removeAttribute("aria-busy");
  box.textContent = "";
  status?.classList.remove("bad", "sr-only");
  if (!releases.length) {
    if (status) status.textContent = "No releases yet.";
    return;
  }
  for (const r of releases) {
    const date = r.date ? new Date(r.date).toLocaleDateString(undefined, { year: "numeric", month: "long", day: "numeric" }) : "";
    const head = el(
      "header",
      {},
      el("h2", {}, r.name),
      el("span", { class: "meta" }, [r.tag !== r.name ? r.tag : "", date, r.prerelease ? "pre-release" : ""].filter(Boolean).join(" · ")),
    );
    const notes = el("div", { class: "notes" });
    // render() escapes everything and keeps only http(s) links.
    notes.innerHTML = r.notes ? render(r.notes, { headingOffset: 1 }) : "<p>No notes.</p>";
    const assets = el("div", { class: "assets" });
    if (r.package) {
      assets.append(el("a", { class: "btn primary", href: "/update/", "data-cta": "release_install" }, "Install in browser"));
    }
    for (const a of [...r.assets].filter((a) => rank(a.name) < 99).sort((x, y) => rank(x.name) - rank(y.name))) {
      assets.append(el("a", { class: "btn", href: a.url }, `${a.name}${a.size ? ` (${mb(a.size)})` : ""}`));
    }
    assets.append(el("a", { class: "btn", href: r.url }, "On GitHub"));
    box.append(el("article", { class: "release", id: r.tag }, head, notes, assets));
  }
  if (status) {
    status.classList.add("sr-only");
    status.textContent = `Loaded ${releases.length} ${releases.length === 1 ? "release" : "releases"}.`;
  }
  if (location.hash) document.getElementById(decodeURIComponent(location.hash.slice(1)))?.scrollIntoView();
}

loadReleases()
  .then((data) => show(data.releases))
  .catch(() => {
    box.removeAttribute("aria-busy");
    box.textContent = "";
    if (status) {
      status.classList.remove("sr-only");
      status.classList.add("bad");
      status.textContent = "Couldn't load the releases right now.";
    }
    box.append(
      el("p", { class: "note" },
        el("a", { href: "https://github.com/calvingunther66/flipware/releases" }, "See them on GitHub"), "."),
    );
  });
