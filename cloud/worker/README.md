# OpenVerisure Cloud Relay (Cloudflare Worker + Durable Object)

Zero-knowledge HTTPS/WSS relay and Firebase Cloud Messaging (FCM v1) push bridge between the
`868Receiver` gateway (ESP32-S3) and the native Android app.

## Zero-Knowledge Security Model

- **What Cloudflare sees:** Only routing metadata — an anonymous random 128-bit `gateway_id`,
  paired client slots (`1..8`), FCM tokens, heartbeat timestamps, and a coarse `urgency`
  (`"alarm"` or `"info"`) so FCM can use `android.priority = "HIGH"` to wake Android out of Doze.
- **What Cloudflare never sees:** The gateway's `e2eGroupKey`, alarm state, sensor names, PIN
  codes, event details, remote commands, or camera JPEGs. All payloads and images are sealed
  end-to-end with **AES-256-GCM** (`868Receiver/src/e2e_crypto.cpp`) before leaving the gateway
  or Android device.
- **Offline Watchdog:** Each `GatewayHub` Durable Object schedules a Durable Object Alarm
  (`OFFLINE_TIMEOUT_MS`, default 3 minutes). If the gateway stops heartbeating (power cut or
  cut internet), the Durable Object pushes a high-priority `gateway_offline` FCM alert to all
  paired phones.
- **Targeted Rekey Routing:** Outbound gateway `push` frames with an optional `target_slot`
  (`1..8`) are delivered exclusively to that slot's FCM token (`kind: "e2e_rekey"`), enabling
  per-client `clientKey`-sealed `groupKey` rotation after a revocation without leaking ciphertext
  to other slots.

## Local Tests

Requires Node.js 22+ (uses built-in `node --test` and Web Crypto — zero runtime dependencies):

```bash
cd cloud/worker
npm test
```

For TypeScript typechecking and deployment:

```bash
npm install
npm run typecheck
```

## Deployment to Cloudflare

1. Create a Firebase project, generate a **Service Account JSON** key (with Firebase Cloud Messaging
   API enabled), and store it as a Cloudflare Worker secret (never commit it):
   ```bash
   npx wrangler secret put FCM_SERVICE_ACCOUNT_JSON
   ```
2. *(Recommended)* Set a provisioning secret so only your own gateway can register a new `gateway_id`:
   ```bash
   npx wrangler secret put RELAY_PROVISION_SECRET
   ```
3. Deploy:
   ```bash
   npm run deploy
   ```

> [!NOTE]
> `wrangler.toml` uses SQLite-backed Durable Objects (`new_sqlite_classes = ["GatewayHub"]`) and
> the WebSocket Hibernation API, which is supported on Cloudflare's Free Tier as well as Paid plans.
