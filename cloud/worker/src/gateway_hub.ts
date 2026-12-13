/**
 * GatewayHub Durable Object — one isolated instance per 32-hex `gateway_id`.
 *
 * Responsibilities (Zero-Knowledge):
 * 1. Maintains the gateway's outbound WebSocket (Hibernation API).
 * 2. Fans out opaque E2E-encrypted push blobs to registered Android clients via FCM v1.
 * 3. Relays opaque E2E-encrypted commands from authenticated Android clients to the gateway.
 * 4. Caches opaque E2E-encrypted camera JPEG blobs with a 24 h TTL (max 10 images).
 * 5. Runs an offline watchdog via Durable Object Alarms to notify clients if the gateway
 *    loses power or internet connectivity.
 */

import {
  extractBearer,
  isHex64,
  isValidBase64,
  isValidImageId,
  isValidSlot,
  sha256Hex,
  timingSafeEqualStr,
} from "./auth.ts";
import { FcmV1Client, parseServiceAccount } from "./fcm.ts";
import type { FcmClient } from "./fcm.ts";

export interface RelayEnv {
  GATEWAY_HUB: DurableObjectNamespace;
  FCM_SERVICE_ACCOUNT_JSON?: string;
  RELAY_PROVISION_SECRET?: string;
  OFFLINE_TIMEOUT_MS?: string;
  IMAGE_TTL_MS?: string;
  CMD_TIMEOUT_MS?: string;
}

export interface PairedClient {
  slot: number;
  clientSecretHash: string;
  fcmToken: string;
  pairedAt: number;
}

interface PairingWindow {
  slot: number;
  tokenHash: string;
  expiresAt: number;
}

interface CachedImage {
  imageId: string;
  payloadB64: string;
  expiresAt: number;
}

interface PendingCmd {
  ws: WebSocket;
  resolve: (payloadB64: string) => void;
  reject: (err: Error) => void;
  timer: ReturnType<typeof setTimeout>;
}

const MAX_CMD_B64_LEN = 4096;
const MAX_REST_BODY_BYTES = 8192;
const MAX_PUSH_B64_LEN = 3072; // fits inside FCM 4 KB data payload limit with metadata
const MAX_IMAGE_B64_LEN = 180_000; // ~135 KB raw encrypted JPEG
const MAX_CACHED_IMAGES = 10;
const MAX_FCM_TOKEN_LEN = 512;

async function readJsonBody(
  request: Request,
  maxBytes: number = MAX_REST_BODY_BYTES
): Promise<{ ok: true; data: Record<string, unknown> } | { ok: false; status: number; error: string }> {
  const cl = request.headers.get("Content-Length");
  if (cl !== null) {
    const n = Number(cl);
    if (Number.isFinite(n) && n > maxBytes) {
      return { ok: false, status: 413, error: "payload_too_large" };
    }
  }
  const reader = request.body?.getReader();
  if (!reader) {
    return { ok: false, status: 400, error: "invalid_json" };
  }
  const chunks: Uint8Array[] = [];
  let total = 0;
  try {
    for (;;) {
      const { done, value } = await reader.read();
      if (done) break;
      if (value) {
        total += value.byteLength;
        if (total > maxBytes) {
          await reader.cancel().catch(() => {});
          return { ok: false, status: 413, error: "payload_too_large" };
        }
        chunks.push(value);
      }
    }
  } catch {
    return { ok: false, status: 400, error: "invalid_json" };
  }
  const buf = new Uint8Array(total);
  let offset = 0;
  for (const c of chunks) {
    buf.set(c, offset);
    offset += c.byteLength;
  }
  try {
    const parsed = JSON.parse(new TextDecoder().decode(buf));
    if (!parsed || typeof parsed !== "object" || Array.isArray(parsed)) {
      return { ok: false, status: 400, error: "invalid_json" };
    }
    return { ok: true, data: parsed as Record<string, unknown> };
  } catch {
    return { ok: false, status: 400, error: "invalid_json" };
  }
}

const KEY_GW_SECRET_HASH = "gw:secret_hash";
const KEY_LAST_SEEN = "gw:last_seen";
const KEY_OFFLINE_SENT = "gw:offline_sent";
const KEY_PAIRING = "gw:pairing";
const KEY_IMAGES = "gw:images";
const clientKey = (slot: number) => `client:${slot}`;

function jsonResp(status: number, body: Record<string, unknown>): Response {
  return new Response(JSON.stringify(body), {
    status,
    headers: { "Content-Type": "application/json", "Cache-Control": "no-store" },
  });
}

export class GatewayHub {
  private readonly state: DurableObjectState;
  private readonly env: RelayEnv;
  private readonly pendingCmds = new Map<string, PendingCmd>();
  private fcmClient: FcmClient | null | undefined = undefined;
  private readonly nowFn: () => number;

  constructor(
    state: DurableObjectState,
    env: RelayEnv,
    opts?: { fcmClient?: FcmClient | null; now?: () => number }
  ) {
    this.state = state;
    this.env = env;
    if (opts && "fcmClient" in opts) {
      this.fcmClient = opts.fcmClient ?? null;
    }
    this.nowFn = opts?.now ?? (() => Date.now());
  }

  private offlineTimeoutMs(): number {
    const n = Number(this.env.OFFLINE_TIMEOUT_MS ?? 180_000);
    return Number.isFinite(n) && n >= 10_000 ? n : 180_000;
  }

  private imageTtlMs(): number {
    const n = Number(this.env.IMAGE_TTL_MS ?? 86_400_000);
    return Number.isFinite(n) && n >= 60_000 ? n : 86_400_000;
  }

  private cmdTimeoutMs(): number {
    const n = Number(this.env.CMD_TIMEOUT_MS ?? 10_000);
    return Number.isFinite(n) && n >= 500 ? n : 10_000;
  }

  private getFcm(): FcmClient | null {
    if (this.fcmClient !== undefined) return this.fcmClient;
    const sa = parseServiceAccount(this.env.FCM_SERVICE_ACCOUNT_JSON);
    this.fcmClient = sa ? new FcmV1Client(sa) : null;
    return this.fcmClient;
  }

  private getActiveGatewayWs(): WebSocket | null {
    const sockets = this.state.getWebSockets("gateway");
    return sockets.length > 0 ? sockets[sockets.length - 1]! : null;
  }

  async fetch(request: Request): Promise<Response> {
    const url = new URL(request.url);
    const path = url.pathname;

    if (path === "/ws" && request.headers.get("Upgrade")?.toLowerCase() === "websocket") {
      return this.handleGatewayWsUpgrade(request);
    }
    if (path === "/pair" && request.method === "POST") {
      return this.handleClientPair(request);
    }
    if (path === "/cmd" && request.method === "POST") {
      return this.handleClientCmd(request);
    }
    if (path === "/fcm-token" && request.method === "POST") {
      return this.handleClientFcmToken(request);
    }
    if (path.startsWith("/image/") && request.method === "GET") {
      const imgId = path.slice("/image/".length);
      return this.handleClientImageGet(request, imgId);
    }
    if (path === "/status" && request.method === "GET") {
      return this.handleClientStatus(request);
    }

    return jsonResp(404, { error: "not_found" });
  }

  private async handleGatewayWsUpgrade(request: Request): Promise<Response> {
    const gwSecret = extractBearer(request.headers.get("Authorization"));
    if (!gwSecret || gwSecret.length < 32) {
      return jsonResp(401, { error: "missing_gateway_secret" });
    }

    const presentedHash = await sha256Hex(gwSecret);
    const storedHash = await this.state.storage.get<string>(KEY_GW_SECRET_HASH);

    if (!storedHash) {
      // First-time binding of this gateway_id; check optional RELAY_PROVISION_SECRET.
      if (this.env.RELAY_PROVISION_SECRET) {
        const prov = request.headers.get("X-Provision-Secret") ?? "";
        if (!timingSafeEqualStr(prov, this.env.RELAY_PROVISION_SECRET)) {
          return jsonResp(403, { error: "invalid_provision_secret" });
        }
      }
      await this.state.storage.put(KEY_GW_SECRET_HASH, presentedHash);
    } else if (!timingSafeEqualStr(presentedHash, storedHash)) {
      return jsonResp(403, { error: "invalid_gateway_secret" });
    }

    // Close any stale gateway sockets before accepting the fresh connection.
    for (const old of this.state.getWebSockets("gateway")) {
      try {
        old.close(1000, "replaced");
      } catch {
        // ignore
      }
    }

    const pair = new WebSocketPair();
    const client = pair[0];
    const server = pair[1];
    this.state.acceptWebSocket(server, ["gateway"]);

    await this.markGatewayAlive();
    return new Response(null, { status: 101, webSocket: client });
  }

  private async markGatewayAlive(): Promise<void> {
    const now = this.nowFn();
    const wasOffline = (await this.state.storage.get<boolean>(KEY_OFFLINE_SENT)) ?? false;
    await this.state.storage.put(KEY_LAST_SEEN, now);
    await this.state.storage.put(KEY_OFFLINE_SENT, false);
    await this.state.storage.setAlarm(now + this.offlineTimeoutMs());

    if (wasOffline) {
      await this.fanOutFcm({ kind: "gateway_online", ts: String(Math.floor(now / 1000)) }, "info");
    }
  }

  async webSocketMessage(ws: WebSocket, message: string | ArrayBuffer): Promise<void> {
    if (typeof message !== "string" || message.length > MAX_IMAGE_B64_LEN + 2048) {
      return;
    }

    let msg: Record<string, unknown>;
    try {
      msg = JSON.parse(message) as Record<string, unknown>;
    } catch {
      return;
    }

    const type = msg.type;
    if (type === "ping") {
      await this.markGatewayAlive();
      try {
        ws.send(JSON.stringify({ type: "pong", ts: this.nowFn() }));
      } catch {
        // ignore
      }
      return;
    }

    if (type === "push") {
      await this.markGatewayAlive();
      const urgency = msg.urgency === "alarm" ? "alarm" : "info";
      const payloadB64 = typeof msg.payload_b64 === "string" ? msg.payload_b64 : "";
      if (!isValidBase64(payloadB64, MAX_PUSH_B64_LEN)) return;

      if (msg.target_slot !== undefined) {
        if (!isValidSlot(msg.target_slot)) return;
        const client = await this.state.storage.get<PairedClient>(clientKey(msg.target_slot));
        const fcm = this.getFcm();
        if (!client || !client.fcmToken || !fcm) return;
        const data: Record<string, string> = {
          kind: "e2e_rekey",
          urgency: "info",
          payload_b64: payloadB64,
          ts: String(Math.floor(this.nowFn() / 1000)),
        };
        try {
          const res = await fcm.sendDataMessage(client.fcmToken, data, "info");
          if (!res.ok && res.unregistered) {
            client.fcmToken = "";
            await this.state.storage.put(clientKey(msg.target_slot), client);
          }
        } catch {
          // Non-fatal; gateway reconnect or next rekey can retry.
        }
        return;
      }

      const data: Record<string, string> = {
        kind: "e2e_event",
        urgency,
        payload_b64: payloadB64,
        ts: String(Math.floor(this.nowFn() / 1000)),
      };
      if (typeof msg.image_id === "string" && isValidImageId(msg.image_id)) {
        data.image_id = msg.image_id;
      }
      await this.fanOutFcm(data, urgency);
      return;
    }

    if (type === "cmd_reply") {
      const reqId = typeof msg.req_id === "string" ? msg.req_id : "";
      const payloadB64 = typeof msg.payload_b64 === "string" ? msg.payload_b64 : "";
      const pending = this.pendingCmds.get(reqId);
      if (pending && isValidBase64(payloadB64, MAX_CMD_B64_LEN)) {
        clearTimeout(pending.timer);
        this.pendingCmds.delete(reqId);
        pending.resolve(payloadB64);
      }
      return;
    }

    if (type === "pairing_open") {
      const slot = msg.slot;
      const tokenHash = typeof msg.token_hash === "string" ? msg.token_hash : "";
      const ttlSec = typeof msg.ttl_sec === "number" ? Math.min(Math.max(msg.ttl_sec, 10), 300) : 120;
      if (!isValidSlot(slot) || !isHex64(tokenHash)) return;
      const win: PairingWindow = {
        slot,
        tokenHash: tokenHash.toLowerCase(),
        expiresAt: this.nowFn() + ttlSec * 1000,
      };
      await this.state.storage.put(KEY_PAIRING, win);
      return;
    }

    if (type === "revoke_client") {
      if (!isValidSlot(msg.slot)) return;
      await this.state.storage.delete(clientKey(msg.slot));
      return;
    }

    if (type === "image_upload") {
      const imageId = typeof msg.image_id === "string" ? msg.image_id : "";
      const payloadB64 = typeof msg.payload_b64 === "string" ? msg.payload_b64 : "";
      if (!isValidImageId(imageId) || !isValidBase64(payloadB64, MAX_IMAGE_B64_LEN)) return;
      await this.storeEncryptedImage(imageId, payloadB64);
    }
  }

  async webSocketClose(ws: WebSocket): Promise<void> {
    try {
      ws.close(1000, "closed");
    } catch {
      // ignore
    }
    for (const [reqId, pending] of this.pendingCmds) {
      if (pending.ws === ws) {
        clearTimeout(pending.timer);
        pending.reject(new Error("gateway_disconnected"));
        this.pendingCmds.delete(reqId);
      }
    }
  }

  async webSocketError(ws: WebSocket): Promise<void> {
    await this.webSocketClose(ws);
  }

  /** Durable Object Alarm: Offline Watchdog. */
  async alarm(): Promise<void> {
    const now = this.nowFn();
    const lastSeen = (await this.state.storage.get<number>(KEY_LAST_SEEN)) ?? 0;
    const alreadySent = (await this.state.storage.get<boolean>(KEY_OFFLINE_SENT)) ?? false;
    if (lastSeen === 0 || alreadySent) return;

    const elapsed = now - lastSeen;
    if (elapsed >= this.offlineTimeoutMs()) {
      const res = await this.fanOutFcm(
        {
          kind: "gateway_offline",
          last_seen: String(Math.floor(lastSeen / 1000)),
          ts: String(Math.floor(now / 1000)),
        },
        "alarm"
      );
      if (res.attempted === 0 || res.delivered > 0) {
        await this.state.storage.put(KEY_OFFLINE_SENT, true);
      } else {
        // Retry in 60 s if all FCM deliveries failed due to a transient error.
        await this.state.storage.setAlarm(now + 60_000);
      }
    } else {
      await this.state.storage.setAlarm(lastSeen + this.offlineTimeoutMs());
    }
  }

  private async authenticateClient(request: Request): Promise<PairedClient | null> {
    const slotRaw = Number(request.headers.get("X-Client-Slot") ?? "");
    const secret = extractBearer(request.headers.get("Authorization"));
    if (!isValidSlot(slotRaw) || !secret || secret.length < 32) return null;

    const client = await this.state.storage.get<PairedClient>(clientKey(slotRaw));
    if (!client) return null;
    const hash = await sha256Hex(secret);
    if (!timingSafeEqualStr(hash, client.clientSecretHash)) return null;
    return client;
  }

  private async handleClientPair(request: Request): Promise<Response> {
    const parsed = await readJsonBody(request);
    if (!parsed.ok) return jsonResp(parsed.status, { error: parsed.error });
    const body = parsed.data;

    const slot = body.slot;
    const pairingToken = typeof body.pairing_token === "string" ? body.pairing_token : "";
    const clientSecret = typeof body.client_secret === "string" ? body.client_secret : "";
    const fcmToken = typeof body.fcm_token === "string" ? body.fcm_token.trim() : "";

    if (
      !isValidSlot(slot) ||
      pairingToken.length < 16 ||
      pairingToken.length > 128 ||
      clientSecret.length < 32 ||
      clientSecret.length > 128 ||
      fcmToken.length < 10 ||
      fcmToken.length > MAX_FCM_TOKEN_LEN
    ) {
      return jsonResp(400, { error: "invalid_pairing_fields" });
    }

    const win = await this.state.storage.get<PairingWindow>(KEY_PAIRING);
    const tokenHash = await sha256Hex(pairingToken);
    if (
      !win ||
      this.nowFn() > win.expiresAt ||
      win.slot !== slot ||
      !timingSafeEqualStr(tokenHash, win.tokenHash)
    ) {
      return jsonResp(403, { error: "pairing_rejected" });
    }

    // Consume the pairing window (single-use) and save client slot.
    await this.state.storage.delete(KEY_PAIRING);
    const client: PairedClient = {
      slot,
      clientSecretHash: await sha256Hex(clientSecret),
      fcmToken,
      pairedAt: this.nowFn(),
    };
    await this.state.storage.put(clientKey(slot), client);
    return jsonResp(200, { ok: true, slot });
  }

  private async handleClientFcmToken(request: Request): Promise<Response> {
    const client = await this.authenticateClient(request);
    if (!client) return jsonResp(401, { error: "unauthorized" });

    const parsed = await readJsonBody(request);
    if (!parsed.ok) return jsonResp(parsed.status, { error: parsed.error });
    const body = parsed.data;
    const fcmToken = typeof body.fcm_token === "string" ? body.fcm_token.trim() : "";
    if (fcmToken.length < 10 || fcmToken.length > MAX_FCM_TOKEN_LEN) {
      return jsonResp(400, { error: "invalid_fcm_token" });
    }
    client.fcmToken = fcmToken;
    await this.state.storage.put(clientKey(client.slot), client);
    return jsonResp(200, { ok: true });
  }

  private async handleClientStatus(request: Request): Promise<Response> {
    const client = await this.authenticateClient(request);
    if (!client) return jsonResp(401, { error: "unauthorized" });

    const lastSeen = (await this.state.storage.get<number>(KEY_LAST_SEEN)) ?? 0;
    const online = this.getActiveGatewayWs() !== null;
    return jsonResp(200, { online, last_seen_ms: lastSeen, slot: client.slot });
  }

  private async handleClientCmd(request: Request): Promise<Response> {
    const client = await this.authenticateClient(request);
    if (!client) return jsonResp(401, { error: "unauthorized" });

    const parsed = await readJsonBody(request);
    if (!parsed.ok) return jsonResp(parsed.status, { error: parsed.error });
    const body = parsed.data;
    const payloadB64 = typeof body.payload_b64 === "string" ? body.payload_b64 : "";
    if (!isValidBase64(payloadB64, MAX_CMD_B64_LEN)) {
      return jsonResp(400, { error: "invalid_payload" });
    }

    const ws = this.getActiveGatewayWs();
    if (!ws) return jsonResp(503, { error: "gateway_offline" });

    const reqId = crypto.randomUUID();
    const replyPromise = new Promise<string>((resolve, reject) => {
      const timer = setTimeout(() => {
        this.pendingCmds.delete(reqId);
        reject(new Error("gateway_timeout"));
      }, this.cmdTimeoutMs());
      this.pendingCmds.set(reqId, { ws, resolve, reject, timer });
    });

    try {
      ws.send(JSON.stringify({ type: "cmd", req_id: reqId, slot: client.slot, payload_b64: payloadB64 }));
    } catch {
      const p = this.pendingCmds.get(reqId);
      if (p) {
        clearTimeout(p.timer);
        this.pendingCmds.delete(reqId);
      }
      return jsonResp(503, { error: "gateway_send_failed" });
    }

    try {
      const replyB64 = await replyPromise;
      return jsonResp(200, { ok: true, payload_b64: replyB64 });
    } catch (err) {
      const msg = err instanceof Error ? err.message : "gateway_timeout";
      return jsonResp(msg === "gateway_timeout" ? 504 : 503, { error: msg });
    }
  }

  private async storeEncryptedImage(imageId: string, payloadB64: string): Promise<void> {
    const now = this.nowFn();
    const existing = (await this.state.storage.get<CachedImage[]>(KEY_IMAGES)) ?? [];
    const active = existing.filter((img) => img.expiresAt > now && img.imageId !== imageId);
    active.push({ imageId, payloadB64, expiresAt: now + this.imageTtlMs() });
    while (active.length > MAX_CACHED_IMAGES) {
      active.shift();
    }
    await this.state.storage.put(KEY_IMAGES, active);
  }

  private async handleClientImageGet(request: Request, imageId: string): Promise<Response> {
    const client = await this.authenticateClient(request);
    if (!client) return jsonResp(401, { error: "unauthorized" });
    if (!isValidImageId(imageId)) return jsonResp(400, { error: "invalid_image_id" });

    const now = this.nowFn();
    const images = (await this.state.storage.get<CachedImage[]>(KEY_IMAGES)) ?? [];
    const match = images.find((img) => img.imageId === imageId && img.expiresAt > now);
    if (!match) return jsonResp(404, { error: "image_not_found" });

    return jsonResp(200, { image_id: match.imageId, payload_b64: match.payloadB64 });
  }

  private async fanOutFcm(
    data: Record<string, string>,
    urgency: "alarm" | "info"
  ): Promise<{ attempted: number; delivered: number }> {
    const fcm = this.getFcm();
    if (!fcm) return { attempted: 0, delivered: 0 };

    const entries = await this.state.storage.list<PairedClient>({ prefix: "client:" });
    let attempted = 0;
    let delivered = 0;
    for (const [key, client] of entries) {
      if (!client || !client.fcmToken) continue;
      attempted++;
      let res: FcmPushResult;
      try {
        res = await fcm.sendDataMessage(client.fcmToken, data, urgency);
      } catch {
        res = { ok: false, unregistered: false, status: 500 };
      }
      if (res.ok) {
        delivered++;
      } else if (res.unregistered) {
        // Clear dead FCM token while keeping the client slot paired until re-registered.
        client.fcmToken = "";
        await this.state.storage.put(key, client);
      }
    }
    return { attempted, delivered };
  }
}
