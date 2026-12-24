# AGENTS.md

Instructions for coding agents and contributors working in `calvingunther66/Flipware`.

## Target Branch and Pull Requests

- **`dev`** is the integration branch. Always branch from `dev` and open pull requests against `dev`.
- Keep each pull request focused on a single change.
- Fill in `.github/pull_request_template.md` completely, including the lint/formatting verification checkbox. Leave any unchecked items unticked and explain why.

## Local Hooks (`pre-commit`)

Optional staged-file hooks are configured in `.pre-commit-config.yaml`:

```bash
pre-commit install
```

This installs both `pre-commit` (offline Python formatting with `black`, Python lint with `ruff`, C/C++ lint, image lint, `actionlint`, `shellcheck`, API docs checks, JS SDK `tsc` typechecking, website Biome lint/format checks, and website generated docs freshness checks) and `pre-push` (network-dependent support link checks) hooks. The JS SDK `tsc` and website Biome hooks require installing website dependencies once (`npm --prefix website ci`); the website generated docs freshness hook only requires `npm` on `PATH`. To run all commit-stage hooks across the repository:

```bash
pre-commit run --all-files
```

## Lint and Formatting Commands

Run these before committing and pushing (they match `.github/workflows/lint.yml` and the lint/format steps in `.github/workflows/website.yml`):

```bash
./fbt format_all                         # Auto-format C/C++, Python (black), and 1-bit PNG assets
./fbt lint_all                           # Check C/C++ (scripts/lint.py), Python (black), and images (scripts/imglint.py)
ruff check --target-version py311 \
  --select UP006,UP007,UP008,UP024,UP035,UP045,DTZ003,DTZ004,W605,F401,F841 \
  --exclude 'scripts/debug/PyCortexMDebug/**' \
  --exclude 'scripts/debug/FreeRTOS/**' \
  scripts site_scons .github/workflow_data tests/host website/demo fbt_options.py  # Check Python deprecations and unused code (ruff)
actionlint                               # Lint GitHub Actions workflows (with shellcheck on PATH)
git ls-files -z -- fbt '*.sh' ':!applications/external/**' ':!lib/**' | xargs -0 shellcheck -S style
python3 scripts/check_api_docs.py        # Verify compatibility docs match targets/f7/api_symbols.csv
python3 scripts/check_support_links.py   # Verify GitHub support links in docs (requires network)
npm --prefix website ci                  # Install Node dependencies for tsc and Biome (once)
./website/node_modules/.bin/tsc --noEmit -p tsconfig.json  # Typecheck JS SDK scripts
npm --prefix website run lint            # Check website JS/CSS/JSON with Biome
npm --prefix website run format:check    # Check website formatting with Biome (or 'format' to auto-format)
```

Individual targets are also available: `./fbt lint`, `./fbt format`, `./fbt lint_py`, `./fbt format_py`, `./fbt lint_img`, and `./fbt format_img`.

Do not reformat or lint third-party code under `applications/external/` or `*/lib/` directories excluded by `SConstruct` and `scripts/lint.py`.

## Website Checks and Tests

Run these when modifying `website/`, `documentation/`, or `assets/protobuf` (matching `.github/workflows/website.yml`):

```bash
git submodule update --init --depth 1 assets/protobuf  # Required for website tests (.proto files)
npm --prefix website ci                                # Install website dependencies (once)
npm --prefix website run build:docs                    # Regenerate static docs in website/public/docs/
git status --porcelain -- website/public/docs          # Must produce no output (generated docs up to date)
npm --prefix website test                              # Run all website tests
npm --prefix website/demo test                         # Run demo Worker and WebSocket server tests
```

`npm --prefix website/demo test` runs Python `unittest` tests that require the `websockets` package on `PATH` (for example, install it in a virtual environment with `python3 -m venv /tmp/venv && /tmp/venv/bin/pip install websockets` and run `PATH=/tmp/venv/bin:$PATH npm --prefix website/demo test`).

## Host Tests

Host-side tests live in `tests/host/` and run under AddressSanitizer and UndefinedBehaviorSanitizer (matching `.github/workflows/host-tests.yml`). Local runs require a Python 3 interpreter with `cryptography`, `fido2`, `Pillow`, and `heatshrink2` installed (passed via `PYTHON`):

```bash
./fbt test_host                                    # Run all host tests via fbt
PYTHON=/path/to/venv/bin/python tests/host/run.sh  # Run all host tests directly without the fbt toolchain
```

## Building Firmware

Common build commands from `CONTRIBUTING.md`:

```bash
./fbt updater_package      # Build an update package (.tgz) in dist/
./fbt flash_usb_full       # Flash a connected Flipper over USB
./fbt launch APPSRC=appid  # Build and run one app
```

### Release and Size-Comparison Build Flags

CI builds the `f7` target with `DEBUG=0 COMPACT=1`:

```bash
./fbt TARGET_HW=7 DEBUG=0 COMPACT=1 copro_dist updater_package fap_dist
```

Always pass `DEBUG=0 COMPACT=1` when comparing firmware flash/RAM sizes against CI.

Additional CI firmware build targets:

```bash
./fbt TARGET_HW=7 FIRMWARE_APP_SET=unit_tests updater_package                          # On-device unit tests firmware (.github/workflows/unit-tests-build.yml)
./fbt TARGET_HW=7 SKIP_EXTERNAL=1 --extra-ext-apps=zerofido COMPACT=1 DEBUG=0 fap_zerofido  # ZeroFIDO .fap for f7 (.github/workflows/zerofido.yml)
```

## API Symbol Rules

Exported app API symbols are declared in both `targets/f7/api_symbols.csv` and `targets/f18/api_symbols.csv`:

- Both files **must** carry the exact same version header on lines 1–2; CI fails if they differ.
- When modifying a header in `SDK_HEADERS`, `./fbt` bumps the minor API version and adds new symbols marked `?`. Change each `?` to `+` (exposed to apps) or `-` (internal), rebuild, and commit both `.csv` files (CI fails on uncommitted changes after the build).
- **Never remove or change an existing `+` symbol** without a major API version bump agreed in a Flipware issue first.
- Whenever the API version in `targets/f7/api_symbols.csv` changes, update the compatibility docs and verify with `python3 scripts/check_api_docs.py`.

## Flash Size Budget

Flash space on `f7` is tightly constrained and enforced via `.github/size_budget.json` and `scripts/size_report.py` (`tests/host/size_report/run.sh`):

- `min_free_flash_bytes`: `8192` (8 KiB / two flash pages). Free flash may never drop below this floor, even with the `flash-budget` label.
- `max_growth_bytes`: `512`. A pull request may not grow the firmware image by more than 512 bytes unless the maintainer applies the `flash-budget` label and re-runs Build.
- If a change grows firmware flash, free equivalent space elsewhere or move code into an SD-card app.

## Changelog Updates

Add a single user-facing line to `CHANGELOG.md` under `## Unreleased` in the appropriate subsection (`### Added`, `### Updated`, `### Fixed`, or `### Removed`), including the PR number. Credit upstream authors when porting code (e.g., `UL: Add Doorbell32 protocol (by @author)`).
