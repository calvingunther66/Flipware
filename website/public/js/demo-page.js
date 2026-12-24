// The /demo/ page: an emulated Flipper (website/demo/ runs it) on a canvas.
//
// The server sends the Flipper's 128x64 screen as binary messages (0x01, then
// 1024 bytes: 16 bytes a row, the leftmost pixel in a byte's top bit, 1 is a
// dark pixel) and small JSON messages (state, backlight, time left). The page
// sends "press ok" / "release ok" for the six buttons. See demo/bridge.py.

import { transferFocus } from "./flipper/focus.js";
import { resolveForcedColorsPalette } from "./flipper/screen.js";

export const W = 128;
export const H = 64;
export const FRAME = 0x01;
export const KEYS = ["up", "down", "left", "right", "ok", "back"];
const KEY_OF = {
  ArrowUp: "up",
  ArrowDown: "down",
  ArrowLeft: "left",
  ArrowRight: "right",
  Enter: "ok",
  Backspace: "back",
  Escape: "back",
};

// The LCD lit, as FlipperEmu's own window draws it.
const BG = [0xff, 0x8c, 0x1a];
const FG = [0x1a, 0x0e, 0x04];

/** 1024 bytes of screen -> RGBA for a 128x64 ImageData (`backlight` 0-255). */
export function frameToRgba(
  bytes,
  backlight = 255,
  out = new Uint8ClampedArray(W * H * 4),
  palette = null,
) {
  let bg;
  let fg;
  if (palette) {
    bg = palette.bg;
    fg = palette.ink;
  } else {
    const lit = 0.18 + 0.82 * (Math.max(0, Math.min(255, backlight)) / 255);
    bg = BG.map((c) => Math.round(c * lit));
    fg = FG.map((c) => Math.round(c * lit));
  }
  for (let y = 0; y < H; y++) {
    for (let x = 0; x < W; x++) {
      const on = (bytes[y * 16 + (x >> 3)] >> (7 - (x & 7))) & 1;
      const c = on ? fg : bg;
      const i = (y * W + x) * 4;
      out[i] = c[0];
      out[i + 1] = c[1];
      out[i + 2] = c[2];
      out[i + 3] = 255;
    }
  }
  return out;
}

export function clock(seconds) {
  const s = Math.max(0, Math.floor(seconds));
  return `${Math.floor(s / 60)}:${String(s % 60).padStart(2, "0")}`;
}

/** Where the session WebSocket is: the page's own <meta>, or ?endpoint= when testing on localhost. */
export function endpoint(doc, loc) {
  const meta = doc.querySelector('meta[name="demo-endpoint"]')?.content || "";
  const local = ["localhost", "127.0.0.1", "[::1]"].includes(loc.hostname);
  const override = local ? new URLSearchParams(loc.search).get("endpoint") : null;
  return override || meta;
}

const MESSAGES = {
  connecting: "Finding a free Flipper…",
  starting: "Starting the Flipper…",
  running: "Flipware is running. Use the buttons or your keyboard.",
  ended: "Time's up. Start again for a fresh Flipper.",
  off: "The Flipper was switched off. Start again for a fresh one.",
  halted: "The firmware stopped. Start again for a fresh Flipper.",
  failed: "The Flipper didn't start. Try again in a minute.",
  busy: "All the demo Flippers are in use right now. Try again in a minute.",
  limited: "That's a lot of sessions. Try again in a minute.",
  unavailable: "The demo isn't available right now. Try again later.",
  left: "The session ended. Start again for a fresh Flipper.",
};

export function setupDemo(doc = document, loc = location, WS = globalThis.WebSocket) {
  const $ = (id) => doc.getElementById(id);
  const canvas = $("screen");
  const ctx = canvas.getContext("2d");
  const status = $("status");
  const timer = $("timer");
  const overlay = $("overlay");
  const startBtn = $("start");
  const pad = doc.querySelector(".pad");
  const keyButtons = [...doc.querySelectorAll(".pad .key")];
  const okBtn = doc.querySelector('.pad .key[data-key="ok"]');
  const url = endpoint(doc, loc);

  if (!WS || !ctx || !url) {
    $("unsupported").hidden = false;
    startBtn.disabled = true;
    return null;
  }

  const image = ctx.createImageData(W, H);
  let ws = null;
  let backlight = 255;
  let last = null;
  let live = false; // the Flipper is up and takes buttons
  let ending = null; // why it ended, from the server
  const held = new Set();

  function say(text, kind = "") {
    status.textContent = text;
    status.className = `status ${kind}`.trim();
  }
  function draw() {
    if (!last) return;
    const palette = resolveForcedColorsPalette(doc, doc.defaultView);
    frameToRgba(last, backlight, image.data, palette);
    ctx.putImageData(image, 0, 0);
  }
  function setLive(on) {
    live = on;
    keyButtons.forEach((b) => {
      b.disabled = !on;
    });
    doc.getElementById("demo").dataset.state = on ? "live" : "idle";
  }
  function send(text) {
    if (ws && ws.readyState === WS.OPEN) ws.send(text);
  }
  function press(key) {
    if (!live || held.has(key)) return;
    held.add(key);
    send(`press ${key}`);
  }
  function release(key) {
    if (!held.delete(key)) return;
    send(`release ${key}`);
  }
  function releaseAll() {
    [...held].forEach(release);
  }

  function finish(kind, message) {
    held.clear();
    timer.hidden = true;
    say(MESSAGES[message] || message, kind);
    overlay.hidden = false;
    startBtn.textContent = "Start again";
    startBtn.disabled = false;
    startBtn.removeAttribute("aria-disabled");
    transferFocus(pad, startBtn);
    setLive(false);
    ws = null;
  }

  function onJson(m) {
    if (m.t === "state") {
      if (m.state === "running") {
        setLive(true);
        say(MESSAGES.running, "ok");
        transferFocus(overlay, okBtn);
        overlay.hidden = true;
      } else if (m.state === "starting") {
        say(MESSAGES.starting);
      } else if (m.state === "ended") {
        ending = "ended";
      } else if (["off", "halted", "failed"].includes(m.state)) {
        ending = m.state;
      }
    } else if (m.t === "backlight") {
      backlight = m.v;
      draw();
    } else if (m.t === "time") {
      timer.hidden = false;
      timer.textContent = `${clock(m.left)} left`;
    }
  }

  function start() {
    if (ws || startBtn.getAttribute("aria-disabled") === "true") return;
    ending = null;
    last = null;
    backlight = 255;
    ctx.clearRect(0, 0, W, H);
    startBtn.setAttribute("aria-disabled", "true");
    say(MESSAGES.connecting);
    let opened = false;
    let socket;
    try {
      socket = new WS(url);
    } catch {
      finish("bad", "unavailable");
      return;
    }
    socket.binaryType = "arraybuffer";
    ws = socket;
    socket.onopen = () => {
      opened = true;
      say(MESSAGES.starting);
    };
    socket.onmessage = (e) => {
      if (typeof e.data === "string") {
        try {
          onJson(JSON.parse(e.data));
        } catch {
          /* not for us */
        }
      } else {
        const bytes = new Uint8Array(e.data);
        if (bytes.length === 1 + (W * H) / 8 && bytes[0] === FRAME) {
          last = bytes.subarray(1);
          draw();
        }
      }
    };
    socket.onerror = () => {};
    socket.onclose = (e) => {
      if (ws !== socket) return;
      if (ending === "ended") finish("", "ended");
      else if (ending) finish("warn", ending);
      else if (e.code === 1013) finish("warn", "busy");
      else if (!opened) finish("bad", "unavailable");
      else finish("warn", "left");
    };
  }

  startBtn.addEventListener("click", start);

  const isActivateKey = (k) => k === "Enter" || k === " " || k === "Spacebar";

  keyButtons.forEach((b) => {
    const key = b.dataset.key;
    let pointerActive = false;
    let pointerTimer = null;
    const clearPointer = () => {
      if (pointerTimer) clearTimeout(pointerTimer);
      pointerTimer = setTimeout(() => {
        pointerActive = false;
        pointerTimer = null;
      }, 0);
    };
    b.addEventListener("pointerdown", (e) => {
      if (pointerTimer) {
        clearTimeout(pointerTimer);
        pointerTimer = null;
      }
      pointerActive = true;
      e.preventDefault();
      b.setPointerCapture?.(e.pointerId);
      press(key);
    });
    ["pointerup", "pointercancel", "lostpointercapture"].forEach((t) => {
      b.addEventListener(t, () => {
        release(key);
        clearPointer();
      });
    });
    b.addEventListener("keydown", (e) => {
      if (!isActivateKey(e.key) || e.ctrlKey || e.metaKey || e.altKey || !live) return;
      e.preventDefault();
      e.stopPropagation();
      if (!e.repeat) press(key);
    });
    b.addEventListener("keyup", (e) => {
      if (!isActivateKey(e.key)) return;
      e.preventDefault();
      e.stopPropagation();
      release(key);
    });
    b.addEventListener("blur", () => release(key));
    b.addEventListener("click", () => {
      if (pointerActive) {
        if (pointerTimer) {
          clearTimeout(pointerTimer);
          pointerTimer = null;
        }
        pointerActive = false;
        return;
      }
      if (!live) return;
      press(key);
      release(key);
    });
  });

  doc.addEventListener("keydown", (e) => {
    const key = KEY_OF[e.key];
    if (!key || !live || e.ctrlKey || e.metaKey || e.altKey) return;
    // other controls keep their own keys; the Flipper's own buttons pass them on
    const t = e.target;
    if (/^(input|select|textarea|a|button)$/i.test(t?.tagName || "") && !t.closest?.(".pad"))
      return;
    e.preventDefault();
    if (!e.repeat) press(key);
  });
  doc.addEventListener("keyup", (e) => {
    const key = KEY_OF[e.key];
    if (key) release(key);
  });
  doc.defaultView?.addEventListener("blur", releaseAll);
  doc.addEventListener("visibilitychange", () => {
    if (doc.hidden) releaseAll();
  });

  const win = doc.defaultView;
  const matchMediaFn =
    win && typeof win.matchMedia === "function"
      ? win.matchMedia.bind(win)
      : typeof matchMedia === "function"
        ? matchMedia
        : null;
  if (matchMediaFn) {
    const onColorSchemeChange = () => draw();
    for (const query of ["(forced-colors: active)", "(prefers-color-scheme: dark)"]) {
      try {
        const mql = matchMediaFn(query);
        if (mql && typeof mql.addEventListener === "function") {
          mql.addEventListener("change", onColorSchemeChange);
        } else if (mql && typeof mql.addListener === "function") {
          mql.addListener(onColorSchemeChange);
        }
      } catch {
        /* ignore in minimal test mocks */
      }
    }
  }

  setLive(false);
  return {
    start,
    press,
    release,
    get live() {
      return live;
    },
  };
}

if (typeof document !== "undefined" && document.getElementById("screen")) setupDemo();
