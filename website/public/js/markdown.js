// A small, safe Markdown renderer for release notes: headings, lists, code,
// emphasis, links and tables. Everything is escaped first; links are kept
// only when they are http(s). Anything it doesn't know stays plain text.

const esc = (s) => s.replace(/[&<>"']/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" })[c]);

function safeUrl(u, base) {
  try {
    const url = new URL(u, base);
    return url.protocol === "https:" || url.protocol === "http:" ? url.href : null;
  } catch {
    return null;
  }
}

function formatEmphasis(s) {
  return s
    .replace(/\*\*([^*]+)\*\*/g, "<strong>$1</strong>")
    .replace(/(^|[^*\w])\*([^*\s][^*]*)\*/g, "$1<em>$2</em>");
}

export function inline(text, base) {
  const codes = [];
  const links = [];
  const stashLink = (html) => {
    links.push(html);
    return `\u0000a${links.length - 1}\u0000`;
  };
  let s = text.replace(/\u0000/g, "").replace(/`([^`]+)`/g, (_, c) => {
    codes.push(c);
    return `\u0000c${codes.length - 1}\u0000`;
  });
  s = esc(s);
  s = s.replace(/\[([^\]]+)\]\(([^)\s]+)\)/g, (m, label, href) => {
    const url = safeUrl(href.replace(/&amp;/g, "&"), base);
    return url ? stashLink(`<a href="${esc(url)}">${formatEmphasis(label)}</a>`) : label;
  });
  s = s.replace(/(^|[\s(])(https:\/\/[^\s<)]+)/g, (m, pre, href) => `${pre}${stashLink(`<a href="${href}">${href}</a>`)}`);
  s = formatEmphasis(s);
  s = s.replace(/(^|\W)@([A-Za-z0-9-]{1,39})\b/g, '$1<a href="https://github.com/$2">@$2</a>');
  s = s.replace(/\u0000a(\d+)\u0000/g, (m, i) => {
    const idx = Number(i);
    return idx >= 0 && idx < links.length ? links[idx] : m;
  });
  s = s.replace(/\u0000c(\d+)\u0000/g, (m, i) => {
    const idx = Number(i);
    return idx >= 0 && idx < codes.length ? `<code>${esc(codes[idx])}</code>` : m;
  });
  return s;
}

export function render(md, { base = "https://github.com/calvingunther66/flipware/blob/dev/", headingOffset = 0 } = {}) {
  const lines = md.replace(/\r\n?/g, "\n").split("\n");
  const out = [];
  let list = null; // "ul" | "ol"
  let para = [];
  const flushPara = () => {
    if (para.length) out.push(`<p>${inline(para.join(" "), base)}</p>`);
    para = [];
  };
  const closeList = () => {
    if (list) out.push(`</${list}>`);
    list = null;
  };
  for (let i = 0; i < lines.length; i++) {
    const line = lines[i];
    if (/^```/.test(line)) {
      flushPara();
      closeList();
      const code = [];
      while (++i < lines.length && !/^```/.test(lines[i])) code.push(lines[i]);
      out.push(`<pre tabindex="0" role="region" aria-label="Code block"><code>${esc(code.join("\n"))}</code></pre>`);
      continue;
    }
    const h = /^(#{1,6})\s+(.*)$/.exec(line);
    if (h) {
      flushPara();
      closeList();
      const level = Math.min(6, h[1].length + headingOffset);
      out.push(`<h${level}>${inline(h[2], base)}</h${level}>`);
      continue;
    }
    if (/^\s*\|.*\|\s*$/.test(line) && i + 1 < lines.length && /^\s*\|[\s:|-]+\|\s*$/.test(lines[i + 1])) {
      flushPara();
      closeList();
      const cells = (l) => l.trim().replace(/^\||\|$/g, "").split("|").map((c) => inline(c.trim(), base));
      const head = cells(line);
      i++;
      const rows = [];
      while (i + 1 < lines.length && /^\s*\|.*\|\s*$/.test(lines[i + 1])) rows.push(cells(lines[++i]));
      out.push(
        `<div class="table" tabindex="0" role="region" aria-label="Table"><table><thead><tr>${head.map((c) => `<th>${c}</th>`).join("")}</tr></thead><tbody>` +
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
      out.push(`<li>${inline(li[2], base)}</li>`);
      continue;
    }
    if (!line.trim()) {
      flushPara();
      closeList();
      continue;
    }
    if (list && /^\s{2,}\S/.test(line)) {
      // continuation of the last list item
      out[out.length - 1] = out[out.length - 1].replace(/<\/li>$/, ` ${inline(line.trim(), base)}</li>`);
      continue;
    }
    closeList();
    para.push(line.trim());
  }
  flushPara();
  closeList();
  return out.join("\n");
}
