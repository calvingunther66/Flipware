// Flipware demo Worker: one container per visitor, FlipperEmu inside.
import { Container } from "@cloudflare/containers";
import { handle } from "./router.js";

export class EmulatorSession extends Container {
  // bridge.py listens here
  defaultPort = 8080;
  // The bridge exits by itself when the visitor goes or time is up; this is
  // the backstop if it does not.
  sleepAfter = "2m";
  // The emulated Flipper has no use for the internet, and nobody should be
  // able to reach out from it.
  enableInternet = false;

  constructor(ctx, env) {
    super(ctx, env);
    this.envVars = {
      SESSION_SECONDS: String(Number(env?.SESSION_SECONDS) || 180),
    };
  }
}

export default { fetch: handle };
