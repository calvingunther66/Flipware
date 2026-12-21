// Unit tests for website/public/js/markdown.js: link href protection against
// @mention and emphasis regexes, NUL-byte handling, and standard Markdown rendering.
import { test } from "node:test";
import assert from "node:assert/strict";
import { inline, render } from "../public/js/markdown.js";

test("protects Markdown link hrefs containing /@handle from @mention rewriting", () => {
  const html = render("[profile](https://example.com/@alice)");
  assert.equal(html, '<p><a href="https://example.com/@alice">profile</a></p>');
});

test("protects bare https:// URLs containing /@handle from @mention rewriting", () => {
  const html = render("See https://example.com/@alice/posts and @bob");
  assert.equal(
    html,
    '<p>See <a href="https://example.com/@alice/posts">https://example.com/@alice/posts</a> and <a href="https://github.com/bob">@bob</a></p>',
  );
});

test("protects Markdown and bare URLs containing * and ** from emphasis rewriting", () => {
  const mdLink = render(
    "[glob](https://example.com/a*b*c) and [two](https://example.com/**star**)",
  );
  assert.equal(
    mdLink,
    '<p><a href="https://example.com/a*b*c">glob</a> and <a href="https://example.com/**star**">two</a></p>',
  );

  const twoSingleStars = render("[a](https://example.com/a*b) and [b](https://example.com/c*d)");
  assert.equal(
    twoSingleStars,
    '<p><a href="https://example.com/a*b">a</a> and <a href="https://example.com/c*d">b</a></p>',
  );

  const bareUrl = render("Visit https://example.com/a*b*c/**d** now");
  assert.equal(
    bareUrl,
    '<p>Visit <a href="https://example.com/a*b*c/**d**">https://example.com/a*b*c/**d**</a> now</p>',
  );
});

test("preserves emphasis and inline code inside Markdown link labels while protecting href", () => {
  assert.equal(
    render("[**docs**](https://example.com/@alice)"),
    '<p><a href="https://example.com/@alice"><strong>docs</strong></a></p>',
  );
  assert.equal(
    render("[*notes*](https://example.com/@alice)"),
    '<p><a href="https://example.com/@alice"><em>notes</em></a></p>',
  );
  assert.equal(
    render("[**`api`**](https://example.com/@alice/v*1)"),
    '<p><a href="https://example.com/@alice/v*1"><strong><code>api</code></strong></a></p>',
  );
  assert.equal(
    render("**[docs](https://example.com/@alice)**"),
    '<p><strong><a href="https://example.com/@alice">docs</a></strong></p>',
  );
});

test("strips literal NUL bytes without throwing or colliding with placeholders", () => {
  assert.equal(render("\u00000\u0000"), "<p>0</p>");
  assert.equal(render("\u0000a0\u0000 \u0000c0\u0000"), "<p>a0 c0</p>");
  assert.equal(
    inline("`\u00000\u0000` and `\u0000hello\u0000`"),
    "<code>0</code> and <code>hello</code>",
  );
});

test("renders normal @username mentions, inline code, emphasis, and rejects unsafe URLs", () => {
  assert.equal(
    render("Thanks @octocat and (@alice) for **bold** and *italic* and `@not-a-mention`!"),
    '<p>Thanks <a href="https://github.com/octocat">@octocat</a> and (<a href="https://github.com/alice">@alice</a>) for <strong>bold</strong> and <em>italic</em> and <code>@not-a-mention</code>!</p>',
  );
  assert.equal(render("[**click**](javascript:alert)"), "<p><strong>click</strong></p>");
});

test("renders fenced code blocks as keyboard-focusable group elements with unique labels", () => {
  const html = render('```sh\necho <ok> & "done"\n```\n\n```\nplain 1\n```\n\n```\nplain 2\n```');
  assert.equal(
    html,
    [
      '<pre tabindex="0" role="group" aria-label="sh code block"><code>echo &lt;ok&gt; &amp; &quot;done&quot;</code></pre>',
      '<pre tabindex="0" role="group" aria-label="Code block"><code>plain 1</code></pre>',
      '<pre tabindex="0" role="group" aria-label="Code block 2"><code>plain 2</code></pre>',
    ].join("\n"),
  );
});

test("renders tables inside keyboard-focusable group wrappers with unique fallback labels", () => {
  const html = render(
    [
      "| Name | Link |",
      "| --- | --- |",
      "| Guide | [docs](https://example.com/docs) |",
      "",
      "| Col |",
      "| --- |",
      "| Val |",
    ].join("\n"),
  );
  assert.equal(
    html,
    [
      '<div class="table" tabindex="0" role="group" aria-label="Table"><table><thead><tr><th>Name</th><th>Link</th></tr></thead><tbody><tr><td>Guide</td><td><a href="https://example.com/docs">docs</a></td></tr></tbody></table></div>',
      '<div class="table" tabindex="0" role="group" aria-label="Table 2"><table><thead><tr><th>Col</th></tr></thead><tbody><tr><td>Val</td></tr></tbody></table></div>',
    ].join("\n"),
  );
});

test("derives unique heading-based labels, data-copy-label, and aria-label for repeated tables and code blocks", () => {
  const md = [
    "# Expansion Modules",
    "",
    "## Pinout & `UART`",
    "",
    "| Pin | Signal |",
    "| --- | --- |",
    "| 1 | TX |",
    "",
    "| Pin | Signal |",
    "| --- | --- |",
    "| 2 | RX |",
    "",
    "```python",
    "print(1)",
    "```",
    "",
    "```python",
    "print(2)",
    "```",
    "",
    "```",
    "raw",
    "```",
  ].join("\n");

  const html = render(md, { headingIds: true, stripFirstH1: true, codeCopyButtons: true });
  assert.match(
    html,
    /<div class="table" tabindex="0" role="group" aria-label="Pinout &amp; UART table">/,
  );
  assert.match(
    html,
    /<div class="table" tabindex="0" role="group" aria-label="Pinout &amp; UART table 2">/,
  );
  assert.match(
    html,
    /<button class="copy doc-copy-btn" type="button" data-copy="doc-code-1" data-copy-label="Pinout &amp; UART python code block" aria-label="Copy Pinout &amp; UART python code block">Copy<\/button><\/div><pre tabindex="0" role="group" aria-label="Pinout &amp; UART python code block">/,
  );
  assert.match(
    html,
    /<button class="copy doc-copy-btn" type="button" data-copy="doc-code-2" data-copy-label="Pinout &amp; UART python code block 2" aria-label="Copy Pinout &amp; UART python code block 2">Copy<\/button><\/div><pre tabindex="0" role="group" aria-label="Pinout &amp; UART python code block 2">/,
  );
  assert.match(
    html,
    /<button class="copy doc-copy-btn" type="button" data-copy="doc-code-3" data-copy-label="Pinout &amp; UART code block" aria-label="Copy Pinout &amp; UART code block">Copy<\/button><\/div><pre tabindex="0" role="group" aria-label="Pinout &amp; UART code block">/,
  );
  assert.doesNotMatch(html, /role="region"/);
});
