// The demo Worker's routes, with no imports so Node can test them.
//
//   GET /session   WebSocket: one visitor, one container (FlipperEmu running
//                  Flipware), see ../bridge.py for what goes over it
//   GET /          what this is, as JSON (the page reads `enabled`)
//
// Each session is its own Durable Object (EmulatorSession, which owns a
// container), named by a fresh random id, so visitors never share an emulator.

const DEFAULT_ORIGINS = ["https://flipware-fw.dev", "https://www.flipware-fw.dev"];

function json(data, status = 200, extra = {}) {
  return new Response(JSON.stringify(data), {
    status,
    headers: {
      "content-type": "application/json; charset=utf-8",
      "cache-control": "no-store",
      ...extra,
    },
  });
}

export function allowedOrigins(env) {
  const list = (env?.ALLOWED_ORIGINS || "")
    .split(",")
    .map((s) => s.trim())
    .filter(Boolean);
  return list.length ? list : DEFAULT_ORIGINS;
}

/** The Origin of a browser page that may open a session (a missing one, as from curl, may not). */
export function originAllowed(request, env) {
  const origin = request.headers.get("origin");
  return !!origin && allowedOrigins(env).includes(origin);
}

function cors(request, env) {
  const origin = request.headers.get("origin");
  return origin && allowedOrigins(env).includes(origin)
    ? { "access-control-allow-origin": origin, vary: "origin" }
    : {};
}

export async function handle(request, env) {
  const url = new URL(request.url);
  if (request.method !== "GET" && request.method !== "HEAD") {
    return json({ error: "Method not allowed" }, 405, { allow: "GET, HEAD" });
  }

  if (url.pathname === "/") {
    return json(
      {
        name: "flipware-demo",
        enabled: env?.DEMO_DISABLED !== "1" && !!env?.EMULATOR,
        seconds: Number(env?.SESSION_SECONDS) || 180,
      },
      200,
      cors(request, env),
    );
  }

  if (url.pathname !== "/session") return json({ error: "Not found" }, 404);

  if ((request.headers.get("upgrade") || "").toLowerCase() !== "websocket") {
    return json({ error: "Expected a WebSocket" }, 426, { upgrade: "websocket" });
  }
  if (!originAllowed(request, env)) return json({ error: "Not from this page" }, 403);
  if (env?.DEMO_DISABLED === "1" || !env?.EMULATOR) {
    return json({ error: "The demo is switched off right now" }, 503);
  }

  // Optional: a Workers rate limit binding (see ../README.md); a visitor who
  // starts too many sessions is turned away before a container starts.
  if (env.RATE_LIMIT) {
    const key = request.headers.get("cf-connecting-ip") || "unknown";
    const { success } = await env.RATE_LIMIT.limit({ key });
    if (!success)
      return json({ error: "Too many sessions from here, try again in a minute" }, 429, {
        "retry-after": "60",
      });
  }

  try {
    const id = env.EMULATOR.idFromName(crypto.randomUUID());
    const stub = env.EMULATOR.get(id);
    const inner = new URL("/ws", request.url);
    return await stub.fetch(new Request(inner, request));
  } catch (e) {
    // no instance left (max_instances), or the container would not start
    return json({ error: "All demo Flippers are busy, try again in a minute" }, 503, {
      "retry-after": "30",
    });
  }
}
