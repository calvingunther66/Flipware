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
npm ci                 # test, lint, typecheck, and deploy dependencies (including pinned wrangler)
npm run lint           # lint authored JS, MJS, CSS, and JSON files in website/ and website/demo/
npm run format:check   # verify formatting with Biome without modifying files
npm run format         # auto-format authored files in website/ and website/demo/ with Biome
npm run typecheck      # typecheck JS SDK examples and unit tests against root tsconfig.json
npm test
npm run dev            # local preview with the Worker, at http://localhost:8787
```

## Deployment

Pushes to `dev` on `calvingunther66/Flipware` that change `website/**` (or
`documentation/**` / `assets/protobuf` / `.github/workflows/website.yml`)
automatically deploy the `flipware-site` Worker to
[flipware-fw.dev](https://flipware-fw.dev) via `.github/workflows/website.yml`
after both `website-tests` and `demo-tests` pass, once automatic deploys are
enabled via the repository variable `WEBSITE_DEPLOY_ENABLED=true`. When
`WEBSITE_DEPLOY_ENABLED` is unset or not `'true'`, `push` runs skip the
`deploy` job cleanly. The `deploy` job runs only on `calvingunther66/Flipware`
(forks skip it cleanly), and pull requests run the test jobs only and never
access Cloudflare credentials. After `wrangler deploy` finishes, the workflow
runs `npm run smoke-check` against `https://flipware-fw.dev` to verify HTTP 200
on `/`, `/apps/`, `/asset-packs/`, `/files/`, `/cli/`, `/vgm/`, `/demo/`, and
`/firmware/directory.json`.

Required GitHub Actions configuration for automatic `dev` deploys:

- `WEBSITE_DEPLOY_ENABLED`: set to `true` as a **repository variable** (not a
  `production` environment variable, because job-level `if` expressions
  evaluate before GitHub loads environment variables) to enable automatic
  deploys on `dev` pushes.
- `CLOUDFLARE_API_TOKEN` (repository or `production` environment secret):
  Cloudflare API token scoped to deploy the `flipware-site` Worker (Workers
  Scripts: Edit).
- `CLOUDFLARE_ACCOUNT_ID` (repository or `production` environment secret):
  Cloudflare account ID owning `flipware-site`.

When `deploy` runs (either via `WEBSITE_DEPLOY_ENABLED=true` on `dev` pushes or
via manual `workflow_dispatch`), it checks `CLOUDFLARE_API_TOKEN` and
`CLOUDFLARE_ACCOUNT_ID` before checkout and `npm ci` and fails fast with exit
code 1 if either secret is missing so misconfigured deploys never record a
false-green `production` deployment.

Worker runtime secrets (such as the optional `GITHUB_TOKEN` for `/api/releases`)
remain managed in Cloudflare and are not overwritten by `wrangler deploy`. The
separate `flipware-demo` container Worker in `website/demo/` is not deployed by
this workflow (see [demo/README.md](demo/README.md)).

### Manual re-deploy

- **In GitHub Actions**: open the **Website** workflow, click **Run workflow**,
  select branch `dev`, and run it (`workflow_dispatch`). This always runs
  `deploy` on `dev` regardless of `WEBSITE_DEPLOY_ENABLED`, fails fast if
  either Cloudflare secret is missing, and otherwise deploys
  `website/wrangler.jsonc` and verifies live route health.
- **Local fallback**: from `website/`, run `npm ci && npm run deploy` (or
  `npx wrangler deploy`) using Cloudflare credentials with access to the
  account.
