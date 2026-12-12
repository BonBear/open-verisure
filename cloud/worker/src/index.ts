/**
 * Cloudflare Worker entrypoint for the OpenVerisure Zero-Knowledge E2E Relay.
 *
 * Routes:
 *   GET  /health                     -> liveness probe
 *   GET  /ws/gateway/:gwId           -> Gateway outbound WebSocket (TLS + Hibernation)
 *   POST /api/gw/:gwId/pair          -> Android client one-time pairing
 *   POST /api/gw/:gwId/cmd           -> Opaque E2E command relay to gateway
 *   POST /api/gw/:gwId/fcm-token     -> Refresh client FCM token
 *   GET  /api/gw/:gwId/image/:imgId  -> Fetch opaque E2E-encrypted camera image
 *   GET  /api/gw/:gwId/status        -> Gateway online/last-seen metadata
 */

import { isHex32 } from "./auth.ts";
import { GatewayHub } from "./gateway_hub.ts";
import type { RelayEnv } from "./gateway_hub.ts";

export { GatewayHub };

function jsonErr(status: number, error: string): Response {
  return new Response(JSON.stringify({ error }), {
    status,
    headers: { "Content-Type": "application/json", "Cache-Control": "no-store" },
  });
}

export default {
  async fetch(request: Request, env: RelayEnv): Promise<Response> {
    const url = new URL(request.url);
    const path = url.pathname;

    if (path === "/health" && request.method === "GET") {
      return new Response(JSON.stringify({ ok: true, service: "openverisure-relay" }), {
        status: 200,
        headers: { "Content-Type": "application/json" },
      });
    }

    // Gateway WebSocket: /ws/gateway/<32-hex-gwId>
    const wsMatch = /^\/ws\/gateway\/([0-9a-fA-F]{32})$/.exec(path);
    if (wsMatch) {
      const gwId = wsMatch[1]!.toLowerCase();
      const stub = env.GATEWAY_HUB.get(env.GATEWAY_HUB.idFromName(gwId));
      const fwdUrl = new URL(request.url);
      fwdUrl.pathname = "/ws";
      return stub.fetch(new Request(fwdUrl.toString(), request));
    }

    // Client REST API: /api/gw/<32-hex-gwId>/<subpath>
    const apiMatch = /^\/api\/gw\/([0-9a-fA-F]{32})(\/.*)$/.exec(path);
    if (apiMatch) {
      const gwId = apiMatch[1]!.toLowerCase();
      const subPath = apiMatch[2]!;
      if (!isHex32(gwId)) return jsonErr(400, "invalid_gateway_id");
      const stub = env.GATEWAY_HUB.get(env.GATEWAY_HUB.idFromName(gwId));
      const fwdUrl = new URL(request.url);
      fwdUrl.pathname = subPath;
      return stub.fetch(new Request(fwdUrl.toString(), request));
    }

    return jsonErr(404, "not_found");
  },
};
