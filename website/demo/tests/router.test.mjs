// Tests for the demo Worker's routes (src/router.js) with the Durable Object mocked.
import test from "node:test";
import assert from "node:assert/strict";
import { handle, allowedOrigins, originAllowed } from "../src/router.js";

function emulator(log = []) {
  return {
    idFromName: (name) => ({ name }),
    get: (id) => ({
      fetch: async (req) => {
        log.push({ id: id.name, url: req.url, upgrade: req.headers.get("upgrade") });
        return new Response("inner", { status: 200 });
      },
    }),
  };
}
const ws = (origin = "https://flipware-fw.dev", extra = {}) => ({
  headers: { upgrade: "websocket", ...(origin ? { origin } : {}), ...extra },
});
const call = (path, init, env) =>
  handle(new Request(`https://demo.flipware-fw.dev${path}`, init), env);

test("a visitor from the site gets a session in its own Durable Object", async () => {
  const log = [];
  const env = { EMULATOR: emulator(log) };
  const res = await call("/session", ws(), env);
  assert.equal(res.status, 200);
  assert.equal(log.length, 1);
  assert.equal(new URL(log[0].url).pathname, "/ws");
  assert.equal(log[0].upgrade, "websocket");
  await call("/session", ws(), env);
  assert.notEqual(log[0].id, log[1].id, "two visitors never share an emulator");
});

test("only the site's pages may open one", async () => {
  const env = { EMULATOR: emulator() };
  assert.equal((await call("/session", ws("https://evil.example"), env)).status, 403);
  assert.equal((await call("/session", ws(null), env)).status, 403);
  assert.equal((await call("/session", ws("https://www.flipware-fw.dev"), env)).status, 200);
  const custom = { EMULATOR: emulator(), ALLOWED_ORIGINS: "http://localhost:8787" };
  assert.equal((await call("/session", ws("http://localhost:8787"), custom)).status, 200);
  assert.equal((await call("/session", ws("https://flipware-fw.dev"), custom)).status, 403);
});

test("not a WebSocket, wrong method, wrong path", async () => {
  const env = { EMULATOR: emulator() };
  assert.equal(
    (await call("/session", { headers: { origin: "https://flipware-fw.dev" } }, env)).status,
    426,
  );
  assert.equal((await call("/session", { method: "POST" }, env)).status, 405);
  assert.equal((await call("/nope", {}, env)).status, 404);
});

test("the kill switch and a missing binding turn it off", async () => {
  assert.equal(
    (await call("/session", ws(), { EMULATOR: emulator(), DEMO_DISABLED: "1" })).status,
    503,
  );
  assert.equal((await call("/session", ws(), {})).status, 503);
  const info = await (await call("/", {}, { EMULATOR: emulator(), DEMO_DISABLED: "1" })).json();
  assert.equal(info.enabled, false);
});

test("info for the page", async () => {
  const res = await call(
    "/",
    { headers: { origin: "https://flipware-fw.dev" } },
    { EMULATOR: emulator(), SESSION_SECONDS: "120" },
  );
  assert.equal(res.headers.get("access-control-allow-origin"), "https://flipware-fw.dev");
  assert.deepEqual(await res.json(), { name: "flipware-demo", enabled: true, seconds: 120 });
  const other = await call(
    "/",
    { headers: { origin: "https://evil.example" } },
    { EMULATOR: emulator() },
  );
  assert.equal(other.headers.get("access-control-allow-origin"), null);
});

test("no container left is a 503 the page can show", async () => {
  const env = {
    EMULATOR: {
      idFromName: () => ({}),
      get: () => ({
        fetch: async () => {
          throw new Error("max instances");
        },
      }),
    },
  };
  const res = await call("/session", ws(), env);
  assert.equal(res.status, 503);
  assert.match((await res.json()).error, /busy/);
});

test("the rate limit turns a visitor away before a container starts", async () => {
  const log = [];
  const env = {
    EMULATOR: emulator(log),
    RATE_LIMIT: { limit: async ({ key }) => ({ success: key !== "1.2.3.4" }) },
  };
  const res = await call(
    "/session",
    ws("https://flipware-fw.dev", { "cf-connecting-ip": "1.2.3.4" }),
    env,
  );
  assert.equal(res.status, 429);
  assert.equal(log.length, 0);
  assert.equal(
    (await call("/session", ws("https://flipware-fw.dev", { "cf-connecting-ip": "5.6.7.8" }), env))
      .status,
    200,
  );
});

test("origin helpers", () => {
  assert.deepEqual(allowedOrigins({}), ["https://flipware-fw.dev", "https://www.flipware-fw.dev"]);
  assert.equal(
    originAllowed(
      new Request("https://x/", { headers: { origin: "https://flipware-fw.dev" } }),
      {},
    ),
    true,
  );
});
