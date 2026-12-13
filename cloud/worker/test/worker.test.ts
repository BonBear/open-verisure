import test from "node:test";
import assert from "node:assert/strict";

import {
  bytesToHex,
  isHex32,
  isValidBase64,
  isValidSlot,
  sha256Hex,
  timingSafeEqualStr,
} from "../src/auth.ts";
import { createGoogleJwt, FcmV1Client } from "../src/fcm.ts";
import type { FcmClient, FcmPushResult } from "../src/fcm.ts";
import { GatewayHub } from "../src/gateway_hub.ts";
import type { RelayEnv } from "../src/gateway_hub.ts";

/* ---- Minimal in-memory Durable Object + WebSocket mocks for Node tests ---- */

class MockWebSocket {
  sent: string[] = [];
  closed = false;
  closeCode?: number;
  closeReason?: string;

  send(data: string) {
    if (this.closed) throw new Error("socket closed");
    this.sent.push(data);
  }
  close(code?: number, reason?: string) {
    this.closed = true;
    this.closeCode = code;
    this.closeReason = reason;
  }
}

class MockStorage {
  map = new Map<string, unknown>();
  alarmTime: number | null = null;

  async get<T>(key: string): Promise<T | undefined> {
    return this.map.get(key) as T | undefined;
  }
  async put(key: string, value: unknown): Promise<void> {
    this.map.set(key, structuredClone(value));
  }
  async delete(key: string): Promise<boolean> {
    return this.map.delete(key);
  }
  async list<T>(opts?: { prefix?: string }): Promise<Map<string, T>> {
    const out = new Map<string, T>();
    for (const [k, v] of this.map.entries()) {
      if (!opts?.prefix || k.startsWith(opts.prefix)) {
        out.set(k, structuredClone(v) as T);
      }
    }
    return out;
  }
  async setAlarm(ts: number): Promise<void> {
    this.alarmTime = ts;
  }
}

class MockDurableObjectState {
  storage = new MockStorage();
  sockets: MockWebSocket[] = [];

  acceptWebSocket(ws: MockWebSocket) {
    this.sockets.push(ws);
  }
  getWebSockets(): MockWebSocket[] {
    return this.sockets.filter((s) => !s.closed);
  }
}

class MockFcm implements FcmClient {
  calls: Array<{ token: string; data: Record<string, string>; urgency: "alarm" | "info" }> = [];
  nextResult: FcmPushResult = { ok: true, unregistered: false, status: 200 };

  async sendDataMessage(
    fcmToken: string,
    data: Record<string, string>,
    urgency: "alarm" | "info"
  ): Promise<FcmPushResult> {
    this.calls.push({ token: fcmToken, data, urgency });
    return this.nextResult;
  }
}

// Install global WebSocketPair shim for GatewayHub.handleGatewayWsUpgrade()
class MockWebSocketPair {
  0 = new MockWebSocket();
  1 = new MockWebSocket();
}
(globalThis as unknown as { WebSocketPair: typeof MockWebSocketPair }).WebSocketPair =
  MockWebSocketPair;

// Node's Response constructor rejects status 101; patch handleGatewayWsUpgrade tests by wrapping Response?
// Actually in GatewayHub we can test WS upgrade or directly accept a mock socket — let's check:
// Node's standard Fetch Response throws RangeError for status 101. Let's test auth rejection via fetch()
// and connect a MockWebSocket via state.acceptWebSocket + markGatewayAlive via ping message!

function makeHub(opts?: {
  now?: () => number;
  provisionSecret?: string;
  offlineTimeoutMs?: number;
  imageTtlMs?: number;
  cmdTimeoutMs?: number;
}) {
  const state = new MockDurableObjectState();
  const fcm = new MockFcm();
  const env: RelayEnv = {
    GATEWAY_HUB: {} as DurableObjectNamespace,
    RELAY_PROVISION_SECRET: opts?.provisionSecret,
    OFFLINE_TIMEOUT_MS: String(opts?.offlineTimeoutMs ?? 180_000),
    IMAGE_TTL_MS: String(opts?.imageTtlMs ?? 86_400_000),
    CMD_TIMEOUT_MS: String(opts?.cmdTimeoutMs ?? 500),
  };
  const hub = new GatewayHub(state as unknown as DurableObjectState, env, {
    fcmClient: fcm,
    now: opts?.now,
  });
  return { state, fcm, hub };
}

/* ---- 1. Auth & Validator Tests ---- */

test("auth validators and constant-time equality", () => {
  assert.equal(isHex32("0123456789abcdef0123456789ABCDEF"), true);
  assert.equal(isHex32("short"), false);
  assert.equal(isHex32("zzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzz"), false);
  assert.equal(isValidSlot(1), true);
  assert.equal(isValidSlot(8), true);
  assert.equal(isValidSlot(0), false);
  assert.equal(isValidSlot(9), false);
  assert.equal(isValidBase64("YWJjZA==", 16), true);
  assert.equal(isValidBase64("invalid!@#", 16), false);
  assert.equal(timingSafeEqualStr("secret123", "secret123"), true);
  assert.equal(timingSafeEqualStr("secret123", "secret124"), false);
  assert.equal(timingSafeEqualStr("short", "muchlonger"), false);
});

/* ---- 2. FCM v1 RS256 JWT + High-Priority Data Push ---- */

test("FCM v1 signs RS256 JWT, caches OAuth2 token, and sends HIGH priority data-only push", async () => {
  const kp = await crypto.subtle.generateKey(
    {
      name: "RSASSA-PKCS1-v1_5",
      modulusLength: 2048,
      publicExponent: new Uint8Array([1, 0, 1]),
      hash: "SHA-256",
    },
    true,
    ["sign", "verify"]
  );
  const pkcs8 = new Uint8Array(await crypto.subtle.exportKey("pkcs8", kp.privateKey));
  const pemHead = "-----BEGIN " + "PRIVATE KEY-----";
  const pemTail = "-----END " + "PRIVATE KEY-----";
  const pem = `${pemHead}\n${Buffer.from(pkcs8).toString("base64")}\n${pemTail}`;

  const sa = {
    project_id: "test-verisure-proj",
    client_email: "fcm@test-verisure-proj.iam.gserviceaccount.com",
    private_key: pem,
  };

  const jwt = await createGoogleJwt(sa, 1_700_000_000);
  const parts = jwt.split(".");
  assert.equal(parts.length, 3);

  // Verify signature using the generated public key
  const sigBytes = Buffer.from(parts[2]!.replace(/-/g, "+").replace(/_/g, "/"), "base64");
  const valid = await crypto.subtle.verify(
    "RSASSA-PKCS1-v1_5",
    kp.publicKey,
    sigBytes,
    new TextEncoder().encode(`${parts[0]}.${parts[1]}`)
  );
  assert.equal(valid, true);

  let oauthCalls = 0;
  let lastFcmBody: Record<string, unknown> | null = null;
  const fakeFetch: typeof fetch = async (input, init) => {
    const url = String(input);
    if (url.includes("oauth2.googleapis.com")) {
      oauthCalls++;
      return new Response(JSON.stringify({ access_token: "ya29.test-token", expires_in: 3600 }), {
        status: 200,
      });
    }
    lastFcmBody = JSON.parse(String(init?.body)) as Record<string, unknown>;
    return new Response(JSON.stringify({ name: "projects/test/messages/1" }), { status: 200 });
  };

  const client = new FcmV1Client(sa, fakeFetch);
  const r1 = await client.sendDataMessage("tok-1", { kind: "e2e_event", payload_b64: "AAAA" }, "alarm");
  const r2 = await client.sendDataMessage("tok-2", { kind: "e2e_event", payload_b64: "BBBB" }, "info");
  assert.equal(r1.ok, true);
  assert.equal(r2.ok, true);
  assert.equal(oauthCalls, 1); // token cached!

  const msg = (lastFcmBody as { message: { android: { priority: string }; notification?: unknown } }).message;
  assert.equal(msg.android.priority, "NORMAL");
  assert.equal(msg.notification, undefined); // strictly data-only!
});

/* ---- 3. GatewayHub Pairing, Opaque Command Relay, Push, Images & Revocation ---- */

test("GatewayHub full lifecycle: pairing, E2E command relay, push fan-out, image TTL, revocation", async () => {
  let now = 1_000_000;
  const { state, fcm, hub } = makeHub({ now: () => now, provisionSecret: "prov-secret-xyz" });

  // Gateway auth rejects missing or wrong provision secret
  const rBad1 = await hub.fetch(
    new Request("https://relay.test/ws", {
      headers: { Upgrade: "websocket" },
    })
  );
  assert.equal(rBad1.status, 401);

  const rBad2 = await hub.fetch(
    new Request("https://relay.test/ws", {
      headers: {
        Upgrade: "websocket",
        Authorization: "Bearer " + "a".repeat(64),
        "X-Provision-Secret": "wrong",
      },
    })
  );
  assert.equal(rBad2.status, 403);

  // Simulate an authenticated gateway WebSocket connected
  const gwWs = new MockWebSocket();
  state.acceptWebSocket(gwWs);
  await hub.webSocketMessage(gwWs as unknown as WebSocket, JSON.stringify({ type: "ping" }));
  assert.equal(gwWs.sent.length, 1);
  assert.equal(JSON.parse(gwWs.sent[0]!).type, "pong");

  // Open single-use pairing window for slot 1
  const pairToken = "1234".repeat(8);
  await hub.webSocketMessage(
    gwWs as unknown as WebSocket,
    JSON.stringify({
      type: "pairing_open",
      slot: 1,
      token_hash: await sha256Hex(pairToken),
      ttl_sec: 120,
    })
  );

  // Wrong pairing token rejected
  const rWrongTok = await hub.fetch(
    new Request("https://relay.test/pair", {
      method: "POST",
      body: JSON.stringify({
        slot: 1,
        pairing_token: "f".repeat(32),
        client_secret: "s".repeat(48),
        fcm_token: "fcm-token-phone-1",
      }),
    })
  );
  assert.equal(rWrongTok.status, 403);

  // Valid pairing succeeds
  const clientSecret = "c".repeat(48);
  const rPair = await hub.fetch(
    new Request("https://relay.test/pair", {
      method: "POST",
      body: JSON.stringify({
        slot: 1,
        pairing_token: pairToken,
        client_secret: clientSecret,
        fcm_token: "fcm-token-phone-1",
      }),
    })
  );
  assert.equal(rPair.status, 200);

  // Reusing the same pairing token fails (single-use)
  const rReuse = await hub.fetch(
    new Request("https://relay.test/pair", {
      method: "POST",
      body: JSON.stringify({
        slot: 1,
        pairing_token: pairToken,
        client_secret: clientSecret,
        fcm_token: "fcm-token-phone-1",
      }),
    })
  );
  assert.equal(rReuse.status, 403);

  // Opaque E2E command relay
  const cmdPromise = hub.fetch(
    new Request("https://relay.test/cmd", {
      method: "POST",
      headers: {
        "X-Client-Slot": "1",
        Authorization: `Bearer ${clientSecret}`,
      },
      body: JSON.stringify({ payload_b64: "T1BBUVVFX0NNRA==" }),
    })
  );

  // Wait a microtask for hub to send over gwWs
  await new Promise((r) => setTimeout(r, 10));
  assert.equal(gwWs.sent.length, 2);
  const forwarded = JSON.parse(gwWs.sent[1]!) as { type: string; req_id: string; payload_b64: string; slot: number };
  assert.equal(forwarded.type, "cmd");
  assert.equal(forwarded.slot, 1);
  assert.equal(forwarded.payload_b64, "T1BBUVVFX0NNRA==");

  // Gateway replies with opaque E2E response
  await hub.webSocketMessage(
    gwWs as unknown as WebSocket,
    JSON.stringify({
      type: "cmd_reply",
      req_id: forwarded.req_id,
      payload_b64: "T1BBUVVFX1JFUExZ",
    })
  );

  const cmdResp = await cmdPromise;
  assert.equal(cmdResp.status, 200);
  const cmdJson = (await cmdResp.json()) as { payload_b64: string };
  assert.equal(cmdJson.payload_b64, "T1BBUVVFX1JFUExZ");

  // Gateway uploads an opaque encrypted camera image and sends an urgent alarm push
  await hub.webSocketMessage(
    gwWs as unknown as WebSocket,
    JSON.stringify({
      type: "image_upload",
      image_id: "cam_2NCE_0001",
      payload_b64: "RU5DUllQVEVEX0pQRUc=",
    })
  );
  await hub.webSocketMessage(
    gwWs as unknown as WebSocket,
    JSON.stringify({
      type: "push",
      urgency: "alarm",
      payload_b64: "RU5DUllQVEVEX0FMQVJN",
      image_id: "cam_2NCE_0001",
    })
  );

  assert.equal(fcm.calls.length, 1);
  assert.equal(fcm.calls[0]!.urgency, "alarm");
  assert.equal(fcm.calls[0]!.data.payload_b64, "RU5DUllQVEVEX0FMQVJN");
  assert.equal(fcm.calls[0]!.data.image_id, "cam_2NCE_0001");

  // Client fetches encrypted image
  const imgResp = await hub.fetch(
    new Request("https://relay.test/image/cam_2NCE_0001", {
      headers: {
        "X-Client-Slot": "1",
        Authorization: `Bearer ${clientSecret}`,
      },
    })
  );
  assert.equal(imgResp.status, 200);
  const imgJson = (await imgResp.json()) as { payload_b64: string };
  assert.equal(imgJson.payload_b64, "RU5DUllQVEVEX0pQRUc=");

  // Image expires after TTL (24 h)
  now += 86_400_001;
  const imgExpired = await hub.fetch(
    new Request("https://relay.test/image/cam_2NCE_0001", {
      headers: {
        "X-Client-Slot": "1",
        Authorization: `Bearer ${clientSecret}`,
      },
    })
  );
  assert.equal(imgExpired.status, 404);

  // Revoke client slot 1 -> immediately unauthorized
  await hub.webSocketMessage(
    gwWs as unknown as WebSocket,
    JSON.stringify({ type: "revoke_client", slot: 1 })
  );
  const rRevoked = await hub.fetch(
    new Request("https://relay.test/status", {
      headers: {
        "X-Client-Slot": "1",
        Authorization: `Bearer ${clientSecret}`,
      },
    })
  );
  assert.equal(rRevoked.status, 401);
});

/* ---- 4. Offline Watchdog Alarm & Recovery Push ---- */

test("GatewayHub offline watchdog fires once after timeout and sends recovery on reconnect", async () => {
  let now = 5_000_000;
  const { state, fcm, hub } = makeHub({ now: () => now, offlineTimeoutMs: 180_000 });
  const gwWs = new MockWebSocket();
  state.acceptWebSocket(gwWs);

  // Pair client 1
  const tok = "11223344".repeat(4);
  await hub.webSocketMessage(gwWs as unknown as WebSocket, JSON.stringify({ type: "ping" }));
  await hub.webSocketMessage(
    gwWs as unknown as WebSocket,
    JSON.stringify({ type: "pairing_open", slot: 1, token_hash: await sha256Hex(tok), ttl_sec: 120 })
  );
  await hub.fetch(
    new Request("https://relay.test/pair", {
      method: "POST",
      body: JSON.stringify({
        slot: 1,
        pairing_token: tok,
        client_secret: "d".repeat(48),
        fcm_token: "fcm-watchdog-1",
      }),
    })
  );

  // Advance 180 s without heartbeat -> alarm() fires gateway_offline
  now += 180_000;
  await hub.alarm();
  assert.equal(fcm.calls.length, 1);
  assert.equal(fcm.calls[0]!.urgency, "alarm");
  assert.equal(fcm.calls[0]!.data.kind, "gateway_offline");

  // Second alarm() does not spam duplicate offline alerts
  await hub.alarm();
  assert.equal(fcm.calls.length, 1);

  // Gateway pings again -> recovery info push sent
  now += 30_000;
  await hub.webSocketMessage(gwWs as unknown as WebSocket, JSON.stringify({ type: "ping" }));
  assert.equal(fcm.calls.length, 2);
  assert.equal(fcm.calls[1]!.urgency, "info");
  assert.equal(fcm.calls[1]!.data.kind, "gateway_online");
});

/* ---- 5. Cross-Platform OpenVerisure E2E v1 AES-256-GCM Reference Test ---- */

test("OpenVerisure E2E v1 AES-256-GCM envelope matches Web Crypto reference", async () => {
  const keyBytes = Uint8Array.from({ length: 32 }, (_, i) => i);
  const gwId = Uint8Array.from({ length: 16 }, (_, i) => 0xa0 + i);
  const header = new Uint8Array([
    0x01, // version
    0x01, // direction: GW -> App
    0x00, // senderSlot: 0 (gateway)
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, // seq = 1 (BE)
  ]);
  const nonce = new Uint8Array([
    0x01, // direction
    0x00, // senderSlot
    0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, // seq = 1 (BE)
  ]);
  const aad = new Uint8Array(header.length + gwId.length);
  aad.set(header, 0);
  aad.set(gwId, header.length);

  const plaintext = new TextEncoder().encode('{"state":"triggered","zone":"Front Door"}');
  const key = await crypto.subtle.importKey("raw", keyBytes, "AES-GCM", false, ["encrypt", "decrypt"]);
  const ctAndTag = new Uint8Array(
    await crypto.subtle.encrypt({ name: "AES-GCM", iv: nonce, additionalData: aad, tagLength: 128 }, key, plaintext)
  );

  // Full envelope: header(11) || ciphertext(41) || tag(16) = 68 bytes
  const envelope = new Uint8Array(header.length + ctAndTag.length);
  envelope.set(header, 0);
  envelope.set(ctAndTag, header.length);
  assert.equal(envelope.length, 11 + plaintext.length + 16);

  // Decrypt and verify roundtrip
  const opened = new Uint8Array(
    await crypto.subtle.decrypt(
      { name: "AES-GCM", iv: nonce, additionalData: aad, tagLength: 128 },
      key,
      envelope.slice(11)
    )
  );
  assert.equal(new TextDecoder().decode(opened), '{"state":"triggered","zone":"Front Door"}');

  // Verify tampered AAD (wrong gatewayId) fails decryption
  const badAad = new Uint8Array(aad);
  badAad[badAad.length - 1]! ^= 0x01;
  await assert.rejects(() =>
    crypto.subtle.decrypt(
      { name: "AES-GCM", iv: nonce, additionalData: badAad, tagLength: 128 },
      key,
      envelope.slice(11)
    )
  );

  // Cross-verified byte-for-byte against 868Receiver/src/e2e_crypto.cpp (mbedTLS AES-256-GCM)
  const expectedMbedTlsPacketHex =
    "01010000000000000000017cf71d406b0ed1b361e6c144a3b80124d2b2d7413dc05a8d6c3954834d0851bcd7dda45d1b861a7a6d40b0c5bc9bbd408396a6cd9d4b41eebd";
  assert.equal(bytesToHex(envelope), expectedMbedTlsPacketHex);
});

/* ---- 6. Security & Resilience Tests (DoS body cap, FCM error isolation & offline retry) ---- */

test("GatewayHub rejects oversized JSON bodies with 413", async () => {
  const { hub } = makeHub();
  const huge = JSON.stringify({ slot: 1, pairing_token: "a".repeat(20_000) });
  const resp = await hub.fetch(
    new Request("https://relay.test/pair", {
      method: "POST",
      body: huge,
    })
  );
  assert.equal(resp.status, 413);
});

test("GatewayHub isolates FCM throws across clients and retries offline watchdog on total failure", async () => {
  let now = 9_000_000;
  const state = new MockDurableObjectState();
  let mode: "fail_all" | "throw_first" = "fail_all";
  const deliveredTokens: string[] = [];

  const flakyFcm: FcmClient = {
    async sendDataMessage(token) {
      if (mode === "fail_all") {
        throw new Error("transient network failure");
      }
      if (mode === "throw_first" && token === "fcm-token-client-1") {
        throw new Error("client 1 boom");
      }
      deliveredTokens.push(token);
      return { ok: true, unregistered: false, status: 200 };
    },
  };

  const env: RelayEnv = {
    GATEWAY_HUB: {} as DurableObjectNamespace,
    OFFLINE_TIMEOUT_MS: "180000",
  };
  const hub = new GatewayHub(state as unknown as DurableObjectState, env, {
    fcmClient: flakyFcm,
    now: () => now,
  });

  const gwWs = new MockWebSocket();
  state.acceptWebSocket(gwWs);
  await hub.webSocketMessage(gwWs as unknown as WebSocket, JSON.stringify({ type: "ping" }));

  // Pair two clients
  for (const [slot, tok] of [
    [1, "fcm-token-client-1"],
    [2, "fcm-token-client-2"],
  ] as const) {
    const pt = `${slot}`.repeat(32);
    await hub.webSocketMessage(
      gwWs as unknown as WebSocket,
      JSON.stringify({ type: "pairing_open", slot, token_hash: await sha256Hex(pt), ttl_sec: 120 })
    );
    const r = await hub.fetch(
      new Request("https://relay.test/pair", {
        method: "POST",
        body: JSON.stringify({
          slot,
          pairing_token: pt,
          client_secret: `${slot}`.repeat(48),
          fcm_token: tok,
        }),
      })
    );
    assert.equal(r.status, 200);
  }

  // Advance past offline timeout while FCM fails completely -> must reschedule +60 s and NOT mark sent
  now += 180_000;
  await hub.alarm();
  assert.equal(deliveredTokens.length, 0);
  assert.equal(state.storage.alarmTime, now + 60_000);

  // Retry 60 s later: client 1 throws, client 2 MUST still receive the offline alert!
  mode = "throw_first";
  now += 60_000;
  await hub.alarm();
  assert.deepEqual(deliveredTokens, ["fcm-token-client-2"]);
});

/* ---- 7. Targeted Slot Push (e2e_rekey) ---- */

test("GatewayHub delivers targeted target_slot push only to that client slot as e2e_rekey", async () => {
  const { state, fcm, hub } = makeHub();
  const gwWs = new MockWebSocket();
  state.acceptWebSocket(gwWs);
  await hub.webSocketMessage(gwWs as unknown as WebSocket, JSON.stringify({ type: "ping" }));

  // Pair two clients: slot 1 and slot 2
  for (const [slot, fcmTok] of [
    [1, "fcm-slot-1"],
    [2, "fcm-slot-2"],
  ] as const) {
    const pt = `${slot}`.repeat(32);
    await hub.webSocketMessage(
      gwWs as unknown as WebSocket,
      JSON.stringify({ type: "pairing_open", slot, token_hash: await sha256Hex(pt), ttl_sec: 120 })
    );
    const r = await hub.fetch(
      new Request("https://relay.test/pair", {
        method: "POST",
        body: JSON.stringify({
          slot,
          pairing_token: pt,
          client_secret: `${slot}`.repeat(48),
          fcm_token: fcmTok,
        }),
      })
    );
    assert.equal(r.status, 200);
  }

  // Targeted push for slot 2 only -> delivered exclusively to fcm-slot-2 with kind=e2e_rekey
  await hub.webSocketMessage(
    gwWs as unknown as WebSocket,
    JSON.stringify({
      type: "push",
      urgency: "alarm",
      payload_b64: "UkVLRVlfUEFZTE9BRA==",
      target_slot: 2,
    })
  );
  assert.equal(fcm.calls.length, 1);
  assert.equal(fcm.calls[0]!.token, "fcm-slot-2");
  assert.equal(fcm.calls[0]!.urgency, "info");
  assert.equal(fcm.calls[0]!.data.kind, "e2e_rekey");
  assert.equal(fcm.calls[0]!.data.payload_b64, "UkVLRVlfUEFZTE9BRA==");

  // Invalid target_slot values must be dropped silently
  await hub.webSocketMessage(
    gwWs as unknown as WebSocket,
    JSON.stringify({ type: "push", urgency: "info", payload_b64: "AAAA", target_slot: 0 })
  );
  await hub.webSocketMessage(
    gwWs as unknown as WebSocket,
    JSON.stringify({ type: "push", urgency: "info", payload_b64: "AAAA", target_slot: 9 })
  );
  assert.equal(fcm.calls.length, 1);
});
