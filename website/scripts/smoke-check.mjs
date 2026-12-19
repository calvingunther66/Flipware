import { fileURLToPath } from "node:url";

export const DEFAULT_BASE_URL = "https://flipware-fw.dev";

export const ROUTES = [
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
];

function sleep(ms) {
  return new Promise((resolve) => setTimeout(resolve, ms));
}

async function checkRoute(url, { fetchImpl, timeoutMs }) {
  const controller = new AbortController();
  const timer = setTimeout(() => controller.abort(), timeoutMs);
  timer.unref?.();
  try {
    const res = await fetchImpl(url, {
      method: "GET",
      redirect: "manual",
      signal: controller.signal,
      headers: {
        "user-agent": "flipware-site-smoke-check (+https://flipware-fw.dev)",
        "cache-control": "no-cache",
      },
    });
    // Drain body so sockets are released cleanly.
    await res.body?.cancel?.();
    return { ok: res.status === 200, status: res.status };
  } catch (err) {
    return {
      ok: false,
      status: null,
      error: err instanceof Error ? err.message : String(err),
    };
  } finally {
    clearTimeout(timer);
  }
}

export async function runSmokeCheck({
  baseUrl = DEFAULT_BASE_URL,
  routes = ROUTES,
  maxAttempts = 6,
  retryDelayMs = 5000,
  timeoutMs = 15000,
  fetchImpl = globalThis.fetch,
  log = console.log,
  errorLog = console.error,
} = {}) {
  const normalizedBase = baseUrl.endsWith("/") ? baseUrl : `${baseUrl}/`;
  const pending = new Set(routes);
  const lastResults = new Map();

  for (let attempt = 1; attempt <= maxAttempts && pending.size > 0; attempt++) {
    if (attempt > 1) {
      log(
        `Retrying ${pending.size} route(s) (attempt ${attempt}/${maxAttempts}) after ${retryDelayMs}ms...`,
      );
      await sleep(retryDelayMs);
    }

    for (const route of [...pending]) {
      const targetUrl = new URL(route.replace(/^\//, ""), normalizedBase).href;
      const result = await checkRoute(targetUrl, { fetchImpl, timeoutMs });
      lastResults.set(route, result);

      if (result.ok) {
        log(`PASS ${result.status} ${targetUrl}`);
        pending.delete(route);
      } else {
        const detail = result.status !== null ? `HTTP ${result.status}` : result.error;
        errorLog(`FAIL ${detail} ${targetUrl} (attempt ${attempt}/${maxAttempts})`);
      }
    }
  }

  const failures = [...pending].map((route) => ({
    route,
    ...lastResults.get(route),
  }));

  return {
    ok: failures.length === 0,
    checked: routes.length,
    failures,
  };
}

const isMain =
  process.argv[1] && fileURLToPath(import.meta.url) === process.argv[1];

if (isMain) {
  const baseUrl = process.env.SMOKE_BASE_URL || DEFAULT_BASE_URL;
  const result = await runSmokeCheck({ baseUrl });
  if (!result.ok) {
    console.error(
      `Smoke check failed for ${result.failures.length}/${result.checked} route(s).`,
    );
    process.exit(1);
  }
  console.log(`Smoke check passed for all ${result.checked} route(s) on ${baseUrl}.`);
}
