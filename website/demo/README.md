# Flipware web demo

The page at [flipware-fw.dev/demo/](https://flipware-fw.dev/demo/) lets anyone press the buttons of a Flipper
running Flipware, with no Flipper at hand. The Flipper is [FlipperEmu](https://github.com/calvingunther66/FlipperEmu)
(QEMU with the Flipper Zero board) running a Flipware release, on our side, in a container. The page only
shows its screen and sends button presses.

```
browser (public/demo/, js/demo-page.js)   canvas 128x64, six buttons, arrow keys
   │  WebSocket  wss://demo.flipware-fw.dev/session
Worker "flipware-demo" (src/router.js)    checks Origin, picks a fresh Durable Object per visitor
   │
Durable Object EmulatorSession            a Cloudflare Container (src/index.js)
   │  WebSocket, port 8080
bridge.py                                 starts FlipperEmu, relays its front-panel link
   │  Unix socket devices/demo/panel.sock (FlipperEmu docs/PANEL_LINK.md)
QEMU: Flipware firmware, from a snapshot of its desktop
```

It is a Worker of its own (`wrangler.jsonc` here), apart from the site's (`../wrangler.jsonc`), so deploying
the site never builds this image and the site works if the demo is down: the page then says it isn't available.

## Why a server, not the browser

QEMU compiled to WebAssembly, in a Web Worker, was the other option. It does not fit: FlipperEmu is QEMU plus
about 15 patches and 20 devices of the STM32WB55 and the board (radio stack on the second core, USB, CC1101,
NFC, LCD, ...), no one has ported that to Emscripten, and the browser's WebAssembly runs QEMU's translator
without a JIT, so the Flipper would be several times slower than here. A server runs the same emulator
that Flipware's CI runs on every build, unchanged.

|  | Server (this) | QEMU in WebAssembly |
|---|---|---|
| Work to build | a small bridge | a port of QEMU and of our devices, then keeping it up to date |
| Fidelity | the emulator CI uses | whatever the port manages |
| Speed | native QEMU, one vCPU | a fraction of that |
| Cost | pay per session (below) | none, static files |
| Needs | Workers Paid, Docker to deploy | nothing |

## What a session costs

Containers bill the memory and disk of the instance while it runs, and CPU by use. The instance here is
`standard-2` (1 vCPU, 6 GiB, 12 GB disk); from Cloudflare's published rates at the time of writing
(about $0.000020 per vCPU-second, $0.0000025 per GiB-second, $0.00000007 per GB-second; **check the
[Containers pricing page](https://developers.cloudflare.com/containers/pricing/)**, this was not re-read when
the demo was written) one Flipper costs about 13 cents an hour with its CPU busy (QEMU keeps one vCPU busy), so a three-minute
session is roughly two thirds of a cent plus its start, and four at once is about 50 cents an hour. The Workers Paid plan's included usage covers a good number of sessions.

What bounds the bill:

- `max_instances` (4): at most four Flippers run at once; a fifth visitor gets "all busy".
- `SESSION_SECONDS` (180): the container stops itself after that, counted from when the Flipper is up.
  It also stops 45 s after the page is closed or if nobody ever connects, and the Durable Object's
  `sleepAfter` (2 min) is a backstop.
- An optional rate limit per IP (`RATE_LIMIT` in `wrangler.jsonc`, off until you add it).
- The kill switch: set `DEMO_DISABLED` to `1` and every session answers 503.
- Set a billing alert on the Cloudflare account.

## What the visitor can reach

Only the six buttons. The bridge forwards `press|release up|down|left|right|ok|back` and drops everything
else (checked in `tests/test_bridge.py`); the browser never speaks the emulator's own commands or its USB
CLI. The container has no internet (`enableInternet = false`), each visitor gets a new emulator, and the
Worker only opens a session for pages from `ALLOWED_ORIGINS`. Nothing a visitor does is kept: the device is
reloaded from the image's snapshot every time.

## Deploying

Deploying is by hand, by the owner of the Cloudflare account, like the site's:

```bash
cd website/demo
npm ci
npx wrangler deploy        # Docker must be running; the first build is ~15 min (QEMU)
```

It needs the Workers Paid plan (Containers). `wrangler deploy` builds `Dockerfile`, pushes the image to
Cloudflare, and creates the `demo.flipware-fw.dev` custom domain (the zone is already on this account).

The firmware in the image is a release tag, `FIRMWARE_TAG` in the `Dockerfile` (a release's package, checked
against its `SHA256SUMS`; `latest` takes the newest release). To show a new release, change that default and
deploy again. `FIRMWARE_URL` takes a package from anywhere else, such as a CI build's.

The image uses FlipperEmu at the commit in `.github/emulator/flipperemu.pin`, the same as the emulator CI;
`tests/test_bridge.py` fails when the `Dockerfile` has another.

## Trying it on your computer

```bash
docker build -t flipware-demo website/demo
docker run --rm -p 8080:8080 flipware-demo
python3 -m venv /tmp/v && /tmp/v/bin/pip install websockets
/tmp/v/bin/python website/demo/tests/e2e_container.py ws://127.0.0.1:8080/ws    # the page's side, as a script
```

To see it in the page, serve the site (`cd website && npx wrangler dev`, port 8787) and open
`http://localhost:8787/demo/?endpoint=ws://localhost:8080/ws`; the `endpoint` parameter works on localhost only.
The bridge does not check Origin (the Worker in front of it does).

## Tests

`npm test` in this folder: `tests/router.test.mjs` (the Worker's routes with the Durable Object mocked) and
`tests/test_bridge.py` (the bridge against a fake launcher and a fake front-panel socket; needs Python 3
with `websockets`). `.github/workflows/demo-image.yml` builds the image and runs `tests/e2e_container.py`
against it with the real emulator. The page itself is tested in `../tests/demo-page.test.mjs`.

## Files

| File | What |
|---|---|
| `bridge.py` | the server in the container: starts the emulator, relays screen and buttons |
| `Dockerfile` | builds QEMU, fetches the firmware, takes the snapshot, runs `bridge.py` |
| `fetch-firmware.sh`, `make-snapshot.sh` | the two build steps that need a script |
| `src/router.js`, `src/index.js` | the Worker and the Durable Object that owns a container |
| `wrangler.jsonc` | name, domain, container, limits |
