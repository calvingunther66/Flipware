// A small, safe Markdown renderer for release notes: headings, lists, code,
// emphasis, links and tables. Everything is escaped first; links are kept
// only when they are http(s). Anything it doesn't know stays plain text.

const esc = (s) =>
  s.replace(
    /[&<>"']/g,
    (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" })[c],
  );

function safeUrl(u, base) {
  try {
    const url = new URL(u, base);
    return url.protocol === "https:" || url.protocol === "http:" ? url.href : null;
  } catch {
    return null;
  }
}

function isAllowedHref(href) {
  return (
    typeof href === "string" &&
    href.length > 0 &&
    (href.startsWith("/") ||
      href.startsWith("#") ||
      href.startsWith("https://") ||
      href.startsWith("http://"))
  );
}

function formatEmphasis(s) {
  return s
    .replace(/\*\*([^*]+)\*\*/g, "<strong>$1</strong>")
    .replace(/(^|[^*\w])\*([^*\s][^*]*)\*/g, "$1<em>$2</em>");
}

export function stripMarkdownInline(text) {
  return String(text ?? "")
    .replace(/!\[([^\]]*)\]\([^)]+\)/g, "$1")
    .replace(/\[([^\]]+)\]\([^)]+\)/g, "$1")
    .replace(/`([^`]+)`/g, "$1")
    .replace(/\*\*([^*]+)\*\*/g, "$1")
    .replace(/(^|[^*\w])\*([^*\s][^*]*)\*/g, "$1$2")
    .replace(/\s+/g, " ")
    .trim();
}

export function parseHeadingAnchor(rawText) {
  const m = /\s*\{#([A-Za-z0-9_-]+)\}\s*$/.exec(rawText);
  if (m) {
    return { text: rawText.slice(0, m.index).trim(), explicitId: m[1] };
  }
  return { text: rawText.trim(), explicitId: null };
}

export function slugifyHeading(text) {
  const plain = stripMarkdownInline(text)
    .toLowerCase()
    .replace(/[^a-z0-9\s_-]+/g, "")
    .trim()
    .replace(/[\s_]+/g, "-")
    .replace(/-+/g, "-")
    .replace(/^-|-$/g, "");
  return plain || "section";
}

export function inline(text, base, opts = {}) {
  const { rewriteHref = null, rewriteImageSrc = null } = opts;
  const codes = [];
  const links = [];
  const stashLink = (html) => {
    links.push(html);
    return `\u0000a${links.length - 1}\u0000`;
  };
  // biome-ignore lint/suspicious/noControlCharactersInRegex: intentional NUL sentinel placeholder
  let s = text.replace(/\u0000/g, "").replace(/`([^`]+)`/g, (_, c) => {
    codes.push(c);
    return `\u0000c${codes.length - 1}\u0000`;
  });
  s = esc(s);
  if (rewriteImageSrc) {
    s = s.replace(/!\[([^\]]*)\]\(([^)\s]+)\)/g, (m, alt, src) => {
      const rawSrc = src.replace(/&amp;/g, "&");
      const resolved = rewriteImageSrc(rawSrc);
      if (isAllowedHref(resolved)) {
        return stashLink(`<img src="${esc(resolved)}" alt="${alt}" loading="lazy">`);
      }
      return alt;
    });
  }
  s = s.replace(/\[([^\]]+)\]\(([^)\s]+)\)/g, (m, label, href) => {
    const rawHref = href.replace(/&amp;/g, "&");
    const rewritten = rewriteHref ? rewriteHref(rawHref) : null;
    const url = isAllowedHref(rewritten) ? rewritten : safeUrl(rawHref, base);
    return url
      ? stashLink(`<a href="${esc(url)}">${formatEmphasis(label)}</a>`)
      : formatEmphasis(label);
  });
  s = s.replace(
    /(^|[\s(])(https:\/\/[^\s<)]+)/g,
    (m, pre, href) => `${pre}${stashLink(`<a href="${href}">${href}</a>`)}`,
  );
  s = formatEmphasis(s);
  s = s.replace(/(^|\W)@([A-Za-z0-9-]{1,39})\b/g, '$1<a href="https://github.com/$2">@$2</a>');
  // biome-ignore lint/suspicious/noControlCharactersInRegex: intentional NUL sentinel placeholder
  s = s.replace(/\u0000a(\d+)\u0000/g, (m, i) => {
    const idx = Number(i);
    return idx >= 0 && idx < links.length ? links[idx] : m;
  });
  // biome-ignore lint/suspicious/noControlCharactersInRegex: intentional NUL sentinel placeholder
  s = s.replace(/\u0000c(\d+)\u0000/g, (m, i) => {
    const idx = Number(i);
    return idx >= 0 && idx < codes.length ? `<code>${esc(codes[idx])}</code>` : m;
  });
  return s;
}

const ALERT_LABELS = {
  NOTE: "Note",
  TIP: "Tip",
  IMPORTANT: "Important",
  WARNING: "Warning",
  CAUTION: "Caution",
};

export function render(
  md,
  {
    base = "https://github.com/calvingunther66/flipware/blob/dev/",
    headingOffset = 0,
    headingIds = false,
    stripFirstH1 = false,
    rewriteHref = null,
    rewriteImageSrc = null,
    onHeading = null,
    codeCopyButtons = false,
  } = {},
) {
  const inlineOpts = { rewriteHref, rewriteImageSrc };
  const lines = md.replace(/\r\n?/g, "\n").split("\n");
  const out = [];
  let list = null; // "ul" | "ol"
  let para = [];
  let quote = [];
  let seenH1 = false;
  let codeCounter = 0;
  let currentHeading = "";
  const usedIds = new Map();
  const usedBlockLabels = new Map();

  const nextBlockLabel = (baseLabel) => {
    const key = baseLabel.toLowerCase();
    const count = (usedBlockLabels.get(key) || 0) + 1;
    usedBlockLabels.set(key, count);
    return count === 1 ? baseLabel : `${baseLabel} ${count}`;
  };

  const nextHeadingId = (rawText) => {
    const { text, explicitId } = parseHeadingAnchor(rawText);
    const baseId = explicitId || slugifyHeading(text);
    const count = usedIds.get(baseId) || 0;
    usedIds.set(baseId, count + 1);
    const id = count === 0 ? baseId : `${baseId}-${count + 1}`;
    return { text, id };
  };

  const flushPara = () => {
    if (para.length) out.push(`<p>${inline(para.join(" "), base, inlineOpts)}</p>`);
    para = [];
  };
  const closeList = () => {
    if (list) out.push(`</${list}>`);
    list = null;
  };
  const flushQuote = () => {
    if (!quote.length) return;
    let alertKind = null;
    const first = quote[0].trim();
    const alertMatch = /^\[!(NOTE|TIP|IMPORTANT|WARNING|CAUTION)\]\s*$/i.exec(first);
    if (alertMatch) {
      alertKind = alertMatch[1].toUpperCase();
      quote.shift();
    }
    const body = quote.filter((l) => l.trim().length > 0).join(" ");
    if (alertKind) {
      const cls = `doc-callout doc-callout-${alertKind.toLowerCase()}`;
      out.push(
        `<blockquote class="${cls}"><p class="doc-callout-title">${ALERT_LABELS[alertKind]}</p><p>${inline(body, base, inlineOpts)}</p></blockquote>`,
      );
    } else if (body) {
      out.push(`<blockquote><p>${inline(body, base, inlineOpts)}</p></blockquote>`);
    }
    quote = [];
  };

  for (let i = 0; i < lines.length; i++) {
    const line = lines[i];
    if (/^```/.test(line)) {
      flushPara();
      closeList();
      flushQuote();
      const lang = line.slice(3).trim();
      const code = [];
      while (++i < lines.length && !/^```/.test(lines[i])) code.push(lines[i]);
      const codeBaseLabel = currentHeading
        ? lang
          ? `${currentHeading} ${lang} code block`
          : `${currentHeading} code block`
        : lang
          ? `${lang} code block`
          : "Code block";
      const ariaLabel = nextBlockLabel(codeBaseLabel);
      if (codeCopyButtons) {
        codeCounter++;
        const codeId = `doc-code-${codeCounter}`;
        const labelText = lang || "code";
        out.push(
          `<div class="doc-code code"><div class="doc-code-bar"><span class="doc-code-lang">${esc(labelText)}</span><button class="copy doc-copy-btn" type="button" data-copy="${codeId}" data-copy-label="${esc(ariaLabel)}" aria-label="Copy ${esc(ariaLabel)}">Copy</button></div><pre tabindex="0" role="group" aria-label="${esc(ariaLabel)}"><code id="${codeId}">${esc(code.join("\n"))}</code></pre><span class="sr-only" role="status" aria-live="polite" aria-atomic="true" data-copy-status></span></div>`,
        );
      } else {
        out.push(
          `<pre tabindex="0" role="group" aria-label="${esc(ariaLabel)}"><code>${esc(code.join("\n"))}</code></pre>`,
        );
      }
      continue;
    }
    const bq = /^\s*>\s?(.*)$/.exec(line);
    if (bq) {
      flushPara();
      closeList();
      quote.push(bq[1]);
      continue;
    }
    flushQuote();

    if (/^\s*(?:---+|\*\*\*+|___+)\s*$/.test(line)) {
      flushPara();
      closeList();
      out.push("<hr>");
      continue;
    }

    const h = /^(#{1,6})\s+(.*)$/.exec(line);
    if (h) {
      flushPara();
      closeList();
      let rawLevel = h[1].length;
      const { text, id } = headingIds ? nextHeadingId(h[2]) : { text: h[2], id: null };
      if (stripFirstH1 && rawLevel === 1) {
        if (!seenH1) {
          seenH1 = true;
          const h1Plain = stripMarkdownInline(text);
          currentHeading = h1Plain;
          if (onHeading) onHeading({ level: 1, id, text: h1Plain });
          continue;
        }
        rawLevel = 2;
      }
      const level = Math.min(6, rawLevel + headingOffset);
      const plainText = stripMarkdownInline(headingIds ? text : parseHeadingAnchor(text).text);
      currentHeading = plainText;
      if (onHeading) onHeading({ level, id, text: plainText });
      if (headingIds && id) {
        const anchorLabel = plainText ? `Link to section: ${plainText}` : "Link to section";
        const anchor =
          level >= 2
            ? `<a class="heading-anchor" href="#${esc(id)}" aria-label="${esc(anchorLabel)}"><span aria-hidden="true">#</span></a>`
            : "";
        out.push(
          `<h${level} id="${esc(id)}">${inline(text, base, inlineOpts)}${anchor}</h${level}>`,
        );
      } else {
        out.push(`<h${level}>${inline(text, base, inlineOpts)}</h${level}>`);
      }
      continue;
    }
    if (
      /^\s*\|.*\|\s*$/.test(line) &&
      i + 1 < lines.length &&
      /^\s*\|[\s:|-]+\|\s*$/.test(lines[i + 1])
    ) {
      flushPara();
      closeList();
      const cells = (l) =>
        l
          .trim()
          .replace(/^\||\|$/g, "")
          .split("|")
          .map((c) => inline(c.trim(), base, inlineOpts));
      const head = cells(line);
      i++;
      const rows = [];
      while (i + 1 < lines.length && /^\s*\|.*\|\s*$/.test(lines[i + 1]))
        rows.push(cells(lines[++i]));
      const tableLabel = nextBlockLabel(currentHeading ? `${currentHeading} table` : "Table");
      out.push(
        `<div class="table" tabindex="0" role="group" aria-label="${esc(tableLabel)}"><table><thead><tr>${head.map((c) => `<th>${c}</th>`).join("")}</tr></thead><tbody>` +
          rows.map((r) => `<tr>${r.map((c) => `<td>${c}</td>`).join("")}</tr>`).join("") +
          "</tbody></table></div>",
      );
      continue;
    }
    const li = /^\s*([-*+]|\d+\.)\s+(.*)$/.exec(line);
    if (li) {
      flushPara();
      const kind = /\d/.test(li[1]) ? "ol" : "ul";
      if (list !== kind) {
        closeList();
        out.push(`<${kind}>`);
        list = kind;
      }
      out.push(`<li>${inline(li[2], base, inlineOpts)}</li>`);
      continue;
    }
    if (!line.trim()) {
      flushPara();
      closeList();
      continue;
    }
    if (list && /^\s{2,}\S/.test(line)) {
      // continuation of the last list item
      out[out.length - 1] = out[out.length - 1].replace(
        /<\/li>$/,
        ` ${inline(line.trim(), base, inlineOpts)}</li>`,
      );
      continue;
    }
    closeList();
    para.push(line.trim());
  }
  flushPara();
  closeList();
  flushQuote();
  return out.join("\n");
}
