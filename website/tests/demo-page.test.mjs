// Tests for the /demo/ page: the emulated Flipper's screen on a canvas, and its buttons.
import { test } from "node:test";
import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { JSDOM } from "jsdom";
import { frameToRgba, clock, endpoint, setupDemo, W, H, FRAME } from "../public/js/demo-page.js";

const here = path.dirname(fileURLToPath(import.meta.url));
const html = fs.readFileSync(path.join(here, "../public/demo/index.html"), "utf8");
const LCD = (W * H) / 8;

class FakeSocket {
  static all = [];
  static OPEN = 1;
  constructor(url) {
    this.url = url;
    this.readyState = 0;
    this.sent = [];
    FakeSocket.all.push(this);
  }
  send(t) {
    this.sent.push(t);
  }
  open() {
    this.readyState = 1;
    this.onopen?.();
  }
  json(o) {
    this.onmessage?.({ data: JSON.stringify(o) });
  }
  frame(fill, tag = FRAME) {
    const b = new Uint8Array(1 + LCD).fill(fill, 1);
    b[0] = tag;
    this.onmessage?.({ data: b.buffer });
  }
  close(code = 1000) {
    this.readyState = 3;
    this.onclose?.({ code });
  }
}

function page(url = "https://flipware-fw.dev/demo/") {
  FakeSocket.all = [];
  const dom = new JSDOM(html, { url });
  const { document, window } = dom.window;
  const puts = [];
  document.getElementById("screen").getContext = () => ({
    createImageData: (w, h) => ({ data: new Uint8ClampedArray(w * h * 4), width: w, height: h }),
    putImageData: (img) => puts.push(Uint8ClampedArray.from(img.data)),
    clearRect() {},
  });
  const demo = setupDemo(document, window.location, FakeSocket);
  return { dom, document, window, demo, puts, socket: () => FakeSocket.all.at(-1) };
}
const text = (d, id) => d.getElementById(id).textContent;
const key = (window, type, k, extra = {}) =>
  window.document.dispatchEvent(
    new window.KeyboardEvent(type, { key: k, bubbles: true, cancelable: true, ...extra }),
  );

test("a dark pixel and a lit one, leftmost pixel in the top bit", () => {
  const bytes = new Uint8Array(LCD);
  bytes[0] = 0b10000000; // x=0,y=0 dark
  bytes[16 * 3 + 1] = 0b00000001; // x=15,y=3
  const px = frameToRgba(bytes);
  assert.deepEqual([...px.slice(0, 4)], [0x1a, 0x0e, 0x04, 255]);
  assert.deepEqual([...px.slice(4, 8)], [0xff, 0x8c, 0x1a, 255]);
  const i = (3 * W + 15) * 4;
  assert.deepEqual([...px.slice(i, i + 3)], [0x1a, 0x0e, 0x04]);
  assert.deepEqual(
    [...frameToRgba(bytes, 0).slice(4, 7)],
    [Math.round(0xff * 0.18), Math.round(0x8c * 0.18), Math.round(0x1a * 0.18)],
  );
});

test("the clock", () => {
  assert.equal(clock(161), "2:41");
  assert.equal(clock(5), "0:05");
  assert.equal(clock(-3), "0:00");
});

test("the endpoint comes from the page, and only localhost may change it", () => {
  const { document, window } = page();
  assert.equal(endpoint(document, window.location), "wss://demo.flipware-fw.dev/session");
  const evil = new JSDOM(html, {
    url: "https://flipware-fw.dev/demo/?endpoint=wss://evil.example/s",
  }).window;
  assert.equal(endpoint(evil.document, evil.location), "wss://demo.flipware-fw.dev/session");
  const local = new JSDOM(html, {
    url: "http://localhost:8787/demo/?endpoint=ws://localhost:8080/ws",
  }).window;
  assert.equal(endpoint(local.document, local.location), "ws://localhost:8080/ws");
});

test("nothing connects until Start is pressed", () => {
  const { document, demo } = page();
  assert.equal(FakeSocket.all.length, 0);
  assert.equal(demo.live, false);
  assert.ok([...document.querySelectorAll(".pad .key")].every((b) => b.disabled));
  document.getElementById("start").click();
  assert.equal(FakeSocket.all.length, 1);
  assert.equal(FakeSocket.all[0].url, "wss://demo.flipware-fw.dev/session");
});

test("a session: pictures are drawn, buttons and keys are sent, time is shown", () => {
  const { document, window, puts, socket } = page();
  document.getElementById("start").click();
  const s = socket();
  s.open();
  s.json({ t: "state", state: "starting" });
  assert.match(text(document, "status"), /Starting/);
  s.json({ t: "state", state: "running" });
  s.frame(0xff);
  assert.equal(document.getElementById("overlay").hidden, true);
  assert.equal(puts.length, 1);
  assert.deepEqual([...puts[0].slice(0, 3)], [0x1a, 0x0e, 0x04]);
  s.json({ t: "time", left: 161 });
  assert.equal(text(document, "timer"), "2:41 left");
  s.json({ t: "backlight", v: 0 });
  assert.equal(puts.length, 2);

  // buttons on the page
  const ok = document.querySelector('[data-key="ok"]');
  assert.equal(ok.disabled, false);
  ok.dispatchEvent(new window.MouseEvent("pointerdown", { bubbles: true }));
  ok.dispatchEvent(new window.MouseEvent("pointerup", { bubbles: true }));
  // the keyboard
  key(window, "keydown", "ArrowUp");
  key(window, "keydown", "ArrowUp", { repeat: true });
  key(window, "keyup", "ArrowUp");
  key(window, "keydown", "Backspace");
  key(window, "keyup", "Backspace");
  key(window, "keydown", "Escape");
  key(window, "keydown", "a"); // nothing
  key(window, "keydown", "Enter", { ctrlKey: true }); // not ours
  assert.deepEqual(s.sent, [
    "press ok",
    "release ok",
    "press up",
    "release up",
    "press back",
    "release back",
    "press back",
  ]);
  // a key still down when the page loses focus is let go
  window.dispatchEvent(new window.Event("blur"));
  assert.equal(s.sent.at(-1), "release back");
});

test("a picture of the wrong size or kind is ignored", () => {
  const { document, puts, socket } = page();
  document.getElementById("start").click();
  const s = socket();
  s.open();
  s.json({ t: "state", state: "running" });
  s.onmessage({ data: new Uint8Array(10).buffer });
  s.frame(0, 0x07);
  s.onmessage({ data: "not json" });
  assert.equal(puts.length, 0);
});

test("the end of a session and a new one", () => {
  const { document, socket } = page();
  document.getElementById("start").click();
  let s = socket();
  s.open();
  s.json({ t: "state", state: "running" });
  s.json({ t: "state", state: "ended", reason: "time" });
  s.close(1000);
  assert.match(text(document, "status"), /Time's up/);
  assert.equal(document.getElementById("overlay").hidden, false);
  assert.equal(document.getElementById("start").textContent, "Start again");
  assert.equal(document.getElementById("timer").hidden, true);
  document.getElementById("start").click();
  assert.notEqual(socket(), s);
  assert.equal(FakeSocket.all.length, 2);
});

test("the keys do nothing once it is over", () => {
  const { window, document, socket } = page();
  document.getElementById("start").click();
  const s = socket();
  s.open();
  s.json({ t: "state", state: "running" });
  s.close(1006);
  key(window, "keydown", "Enter");
  assert.deepEqual(s.sent, []);
});

test("busy, power off, never connected", () => {
  let p = page();
  p.document.getElementById("start").click();
  p.socket().close(1013);
  assert.match(text(p.document, "status"), /in use/);

  p = page();
  p.document.getElementById("start").click();
  p.socket().open();
  p.socket().json({ t: "state", state: "running" });
  p.socket().json({ t: "state", state: "off" });
  p.socket().close(1000);
  assert.match(text(p.document, "status"), /switched off/);

  p = page();
  p.document.getElementById("start").click();
  p.socket().close(1006);
  assert.match(text(p.document, "status"), /isn't available/);
  assert.equal(p.document.getElementById("start").disabled, false);
});

test("a browser with no WebSocket is told so", () => {
  const dom = new JSDOM(html, { url: "https://flipware-fw.dev/demo/" });
  const { document } = dom.window;
  document.getElementById("screen").getContext = () => ({});
  assert.equal(setupDemo(document, dom.window.location, null), null);
  assert.equal(document.getElementById("unsupported").hidden, false);
});

test("focus stays on #start while connecting, moves to OK pad button when running, and returns to #start on finish", () => {
  const { document, socket } = page();
  const startBtn = document.getElementById("start");
  const okBtn = document.querySelector('.pad .key[data-key="ok"]');
  const upBtn = document.querySelector('.pad .key[data-key="up"]');

  startBtn.focus();
  startBtn.click();
  assert.equal(startBtn.disabled, false, "#start is not disabled while connecting");
  assert.equal(
    startBtn.getAttribute("aria-disabled"),
    "true",
    "#start has aria-disabled=true while connecting",
  );
  assert.equal(document.activeElement, startBtn, "focus stays on #start while connecting");

  // Second click while connecting is ignored by early-return guard
  startBtn.click();
  assert.equal(FakeSocket.all.length, 1);

  // Transition to running moves focus from #overlay to OK pad button
  const s = socket();
  s.open();
  s.json({ t: "state", state: "running" });
  assert.equal(document.getElementById("overlay").hidden, true);
  assert.equal(
    document.activeElement,
    okBtn,
    "focus moves to OK button when session starts running",
  );

  // Finish while a pad key is focused returns focus to #start
  upBtn.focus();
  s.json({ t: "state", state: "ended" });
  s.close(1000);
  assert.equal(startBtn.getAttribute("aria-disabled"), null, "aria-disabled cleared on finish");
  assert.equal(document.activeElement, startBtn, "focus returns to #start when session ends");

  // Does not steal focus when focus is outside #overlay / .pad
  const otherLink = document.querySelector("header nav a");
  otherLink.focus();
  startBtn.click();
  const s2 = socket();
  s2.open();
  s2.json({ t: "state", state: "running" });
  assert.equal(
    document.activeElement,
    otherLink,
    "does not steal focus on running when outside #overlay",
  );
  s2.close(1000);
  assert.equal(
    document.activeElement,
    otherLink,
    "does not steal focus on finish when outside .pad",
  );
});

test("keypad buttons activate with Space and Enter without triggering ok", () => {
  const { document, window, socket } = page();
  document.getElementById("start").click();
  const s = socket();
  s.open();
  s.json({ t: "state", state: "running" });

  const up = document.querySelector('[data-key="up"]');
  const back = document.querySelector('[data-key="back"]');
  const dispatch = (el, type, k, extra = {}) =>
    el.dispatchEvent(
      new window.KeyboardEvent(type, { key: k, bubbles: true, cancelable: true, ...extra }),
    );

  dispatch(up, "keydown", " ");
  dispatch(up, "keydown", " ", { repeat: true });
  dispatch(up, "keyup", " ");
  dispatch(back, "keydown", "Enter");
  dispatch(back, "keydown", "Enter", { repeat: true });
  dispatch(back, "keyup", "Enter");
  // Modified keys are ignored so browser shortcuts keep working
  dispatch(up, "keydown", "Enter", { ctrlKey: true });
  dispatch(up, "keydown", " ", { altKey: true });
  dispatch(back, "keydown", "Enter", { metaKey: true });

  assert.deepEqual(s.sent, ["press up", "release up", "press back", "release back"]);
  assert.equal(s.sent.includes("press ok"), false);
});

test("blur releases a held keypad button and global Enter still triggers ok", () => {
  const { document, window, socket } = page();
  document.getElementById("start").click();
  const s = socket();
  s.open();
  s.json({ t: "state", state: "running" });

  const left = document.querySelector('[data-key="left"]');
  left.dispatchEvent(
    new window.KeyboardEvent("keydown", { key: " ", bubbles: true, cancelable: true }),
  );
  left.dispatchEvent(new window.Event("blur"));
  key(window, "keydown", "Enter");
  key(window, "keyup", "Enter");

  assert.deepEqual(s.sent, ["press left", "release left", "press ok", "release ok"]);
});

test("click activates keypad buttons for assistive tech without duplicating pointer taps", () => {
  const { document, window, socket } = page();
  document.getElementById("start").click();
  const s = socket();
  s.open();
  s.json({ t: "state", state: "running" });

  const right = document.querySelector('[data-key="right"]');
  right.click();
  assert.deepEqual(s.sent, ["press right", "release right"]);

  // Pointer tap followed by synthetic click sends only one press/release pair
  const down = document.querySelector('[data-key="down"]');
  down.dispatchEvent(new window.MouseEvent("pointerdown", { bubbles: true }));
  down.dispatchEvent(new window.MouseEvent("pointerup", { bubbles: true }));
  down.dispatchEvent(new window.MouseEvent("click", { bubbles: true }));
  assert.deepEqual(s.sent, ["press right", "release right", "press down", "release down"]);
});

test("demo markup exposes flipper region role, controls table headers, and high-contrast focus ring", () => {
  const { document } = page();
  const flipper = document.querySelector(".flipper");
  assert.equal(flipper.getAttribute("role"), "region");
  assert.equal(flipper.getAttribute("aria-label"), "Emulated Flipper Zero");

  const headers = [...document.querySelectorAll("table.keys thead th")];
  assert.deepEqual(
    headers.map((th) => [th.getAttribute("scope"), th.textContent.trim()]),
    [
      ["col", "Key"],
      ["col", "Flipper button"],
    ],
  );
  assert.equal(document.querySelectorAll("table.keys tbody tr").length, 3);

  const css = fs.readFileSync(path.join(here, "../public/style.css"), "utf8");
  assert.match(
    css,
    /\.key:focus-visible\s*\{[^}]*outline:\s*3px\s+solid\s+#17110a;[^}]*outline-offset:\s*2px;/,
  );
});
