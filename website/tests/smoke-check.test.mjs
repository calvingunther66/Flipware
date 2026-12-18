import { describe, it } from "node:test";
import assert from "node:assert/strict";
import http from "node:http";
import { ROUTES, runSmokeCheck } from "../scripts/smoke-check.mjs";

function startServer(handler) {
  return new Promise((resolve, reject) => {
    const server = http.createServer(handler);
    server.on("error", reject);
    server.listen(0, "127.0.0.1", () => {
      const addr = server.address();
      resolve({
        server,
        baseUrl: `http://127.0.0.1:${addr.port}`,
      });
    });
  });
}

describe("post-deploy smoke check", () => {
  it("checks all nine required production routes", () => {
    assert.deepEqual(ROUTES, [
      "/",
      "/apps/",
      "/asset-packs/",
      "/paint/",
      "/files/",
      "/cli/",
      "/nfc/",
      "/vgm/",
      "/demo/",
      "/firmware/directory.json",
    ]);
  });

  it("passes when every route returns HTTP 200", async (t) => {
    const seen = new Set();
    const { server, baseUrl } = await startServer((req, res) => {
      seen.add(req.url);
      res.writeHead(200, { "content-type": "text/plain" });
      res.end("ok");
    });
    t.after(() => server.close());

    const result = await runSmokeCheck({
      baseUrl,
      maxAttempts: 1,
      retryDelayMs: 0,
      log: () => {},
      errorLog: () => {},
    });

    assert.equal(result.ok, true);
    assert.equal(result.checked, ROUTES.length);
    assert.equal(result.failures.length, 0);
    for (const route of ROUTES) {
      assert.equal(seen.has(route), true, `expected route ${route} to be requested`);
    }
  });

  it("fails when any route returns a non-200 status (including 404 or redirect)", async (t) => {
    const { server, baseUrl } = await startServer((req, res) => {
      if (req.url === "/apps/") {
        res.writeHead(404);
        res.end("not found");
        return;
      }
      if (req.url === "/vgm/") {
        res.writeHead(301, { location: "/" });
        res.end();
        return;
      }
      res.writeHead(200);
      res.end("ok");
    });
    t.after(() => server.close());

    const result = await runSmokeCheck({
      baseUrl,
      maxAttempts: 2,
      retryDelayMs: 1,
      log: () => {},
      errorLog: () => {},
    });

    assert.equal(result.ok, false);
    assert.deepEqual(
      result.failures.map((f) => ({ route: f.route, status: f.status })),
      [
        { route: "/apps/", status: 404 },
        { route: "/vgm/", status: 301 },
      ],
    );
  });

  it("retries transient non-200 responses and succeeds once propagated", async (t) => {
    let demoHits = 0;
    const { server, baseUrl } = await startServer((req, res) => {
      if (req.url === "/demo/") {
        demoHits += 1;
        if (demoHits < 2) {
          res.writeHead(404);
          res.end("propagating");
          return;
        }
      }
      res.writeHead(200);
      res.end("ok");
    });
    t.after(() => server.close());

    const result = await runSmokeCheck({
      baseUrl,
      maxAttempts: 3,
      retryDelayMs: 1,
      log: () => {},
      errorLog: () => {},
    });

    assert.equal(result.ok, true);
    assert.equal(demoHits, 2);
  });
});
