# Flipware website

The site at [flipware-fw.dev](https://flipware-fw.dev): static pages served by
a Cloudflare Worker with static assets (`wrangler.jsonc`), plus a small Worker
script for the web installer.

## What's where

- `public/`: the site. Plain HTML, CSS and JavaScript modules, no build step.
  - `index.html`: home page. `update/`: the web installer. `releases/`,
    `docs/`, `faq/`: the other pages. `404.html`: not found.
  - `js/flipper/`: the installer itself, with no page code: the Flipper RPC
    protocol over Web Serial (`rpc.js`, `protobuf.js`), reading update
    packages (`tar.js`), MD5 (`md5.js`) and the install steps (`installer.js`).
  - `js/update-page.js`, `js/releases-page.js`, `js/markdown.js`: page code.
  - `demo/`, `js/demo-page.js`: the web demo page (see below).
  - `analytics.js`: Google Analytics with a consent banner; the events it
    sends are listed at the top. The installer sends nothing about the Flipper.
  - Images in `public/img` come from the firmware's brand art
    (`scripts/flipware_branding.py`).
- `src/worker.js`: answers `/api/*` only; everything else is a static file.
  - `GET /api/releases`: the repository's releases from the GitHub API, trimmed
    (including each release's `assets` list). Cached for five minutes. Checksums
    are fetched on demand during install via `/api/download/<tag>/SHA256SUMS`.
  - `GET /api/download/<tag>/<file>`: a release's update package (or
    `SHA256SUMS`), fetched from GitHub. github.com release downloads send no
    CORS headers, so the browser can't fetch them itself. Only
    `flipper-z-f7-update-*.tgz` and `SHA256SUMS` of this repository's releases
    are served.
  - An optional `GITHUB_TOKEN` secret raises the GitHub API rate limit; it
    works without one.
- `tests/`: `npm test` runs them (Node 22). The installer is tested against a
  mock Flipper that speaks the firmware's own `.proto` files (needs the
  `assets/protobuf` submodule), the update page in jsdom, and the Worker with
  GitHub mocked. Set `FLIPWARE_PACKAGE=path/to/flipper-z-f7-update-*.tgz` to
  also install a real release package into the mock. CI runs them in
  `.github/workflows/website.yml`.

## The web demo

`public/demo/` is the page that runs Flipware in an emulated Flipper and shows its screen; the emulator
runs in a container behind a Worker of its own in `demo/` (own `wrangler.jsonc`, deployed apart from the
site). How it works, what it costs and how to deploy it: [demo/README.md](demo/README.md).

## How the web installer works

The same steps as qFlipper and Momentum's web updater: switch the Flipper's USB
CLI to RPC (`start_rpc_session`), copy the unpacked package to
`/ext/update/<folder>/`, check each file's MD5 on the Flipper, ask the updater
to check `update.fuf` (`SystemUpdateRequest`), then restart into the updater
(`RebootRequest` mode `UPDATE`). It needs Web Serial (Chromium browsers on
desktop). A PIN-locked Flipper keeps its USB CLI closed, so the page asks the
person to unlock it.

The idea and the overall flow come from Momentum's web updater
([Next-Flip/Momentum-Website](https://github.com/Next-Flip/Momentum-Website), GPL-3.0)
and Flipper Devices' [lab.flipper.net](https://github.com/flipperdevices/lab.flipper.net)
(GPL-3.0). The code here was written for Flipware from the firmware's protocol
definitions and is GPL-3.0 like the rest of the repository.

## Working on it

```bash
cd website
npm ci                 # test dependencies only
npm test
npx wrangler dev       # local preview with the Worker, at http://localhost:8787
```

Deploying is manual: `npx wrangler deploy` from this folder, by the owner of
the Cloudflare account.
