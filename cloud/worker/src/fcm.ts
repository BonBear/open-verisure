/**
 * Zero-dependency Firebase Cloud Messaging (FCM) HTTP v1 client for Cloudflare Workers.
 *
 * Uses Web Crypto RS256 to sign a short-lived Google OAuth2 JWT from the Service Account
 * JSON stored in Cloudflare Secrets (`FCM_SERVICE_ACCOUNT_JSON`). Sends data-only messages
 * with `android.priority = "HIGH"` for urgent alarms so Android wakes the app out of Doze.
 */

import { base64UrlEncode, base64UrlEncodeJson } from "./auth.ts";

export interface FcmServiceAccount {
  project_id: string;
  client_email: string;
  private_key: string;
  token_uri?: string;
}

export interface FcmPushResult {
  ok: boolean;
  unregistered: boolean;
  status: number;
  error?: string;
}

export interface FcmClient {
  sendDataMessage(
    fcmToken: string,
    data: Record<string, string>,
    urgency: "alarm" | "info"
  ): Promise<FcmPushResult>;
}

const DEFAULT_TOKEN_URI = "https://oauth2.googleapis.com/token";
const FCM_SCOPE = "https://www.googleapis.com/auth/firebase.messaging";

function pemToDer(pem: string): ArrayBuffer {
  const body = pem
    .replace(/-----BEGIN [A-Z ]+-----/g, "")
    .replace(/-----END [A-Z ]+-----/g, "")
    .replace(/\s+/g, "");
  const bin = atob(body);
  const bytes = new Uint8Array(bin.length);
  for (let i = 0; i < bin.length; i++) {
    bytes[i] = bin.charCodeAt(i);
  }
  return bytes.buffer;
}

export async function createGoogleJwt(
  sa: FcmServiceAccount,
  nowSec: number = Math.floor(Date.now() / 1000)
): Promise<string> {
  const tokenUri = sa.token_uri || DEFAULT_TOKEN_URI;
  const header = base64UrlEncodeJson({ alg: "RS256", typ: "JWT" });
  const claim = base64UrlEncodeJson({
    iss: sa.client_email,
    scope: FCM_SCOPE,
    aud: tokenUri,
    iat: nowSec,
    exp: nowSec + 3600,
  });
  const signingInput = `${header}.${claim}`;

  const key = await crypto.subtle.importKey(
    "pkcs8",
    pemToDer(sa.private_key),
    { name: "RSASSA-PKCS1-v1_5", hash: "SHA-256" },
    false,
    ["sign"]
  );
  const sig = await crypto.subtle.sign(
    "RSASSA-PKCS1-v1_5",
    key,
    new TextEncoder().encode(signingInput)
  );
  return `${signingInput}.${base64UrlEncode(new Uint8Array(sig))}`;
}

export class FcmV1Client implements FcmClient {
  private readonly sa: FcmServiceAccount;
  private readonly fetchImpl: typeof fetch;
  private cachedToken: string | null = null;
  private cachedExpiryMs = 0;

  constructor(sa: FcmServiceAccount, fetchImpl: typeof fetch = fetch) {
    this.sa = sa;
    this.fetchImpl = fetchImpl;
  }

  private async getAccessToken(): Promise<string> {
    const now = Date.now();
    if (this.cachedToken && now < this.cachedExpiryMs - 120_000) {
      return this.cachedToken;
    }
    const jwt = await createGoogleJwt(this.sa, Math.floor(now / 1000));
    const tokenUri = this.sa.token_uri || DEFAULT_TOKEN_URI;
    const resp = await this.fetchImpl(tokenUri, {
      method: "POST",
      headers: { "Content-Type": "application/x-www-form-urlencoded" },
      body: `grant_type=urn%3Aietf%3Aparams%3Aoauth%3Agrant-type%3Ajwt-bearer&assertion=${encodeURIComponent(jwt)}`,
    });
    if (!resp.ok) {
      throw new Error(`OAuth2 token exchange failed: HTTP ${resp.status}`);
    }
    const body = (await resp.json()) as { access_token?: string; expires_in?: number };
    if (!body.access_token) {
      throw new Error("OAuth2 response missing access_token");
    }
    this.cachedToken = body.access_token;
    this.cachedExpiryMs = now + (body.expires_in ?? 3600) * 1000;
    return this.cachedToken;
  }

  async sendDataMessage(
    fcmToken: string,
    data: Record<string, string>,
    urgency: "alarm" | "info"
  ): Promise<FcmPushResult> {
    let accessToken: string;
    try {
      accessToken = await this.getAccessToken();
    } catch (err) {
      return {
        ok: false,
        unregistered: false,
        status: 500,
        error: err instanceof Error ? err.message : "OAuth2 error",
      };
    }

    const url = `https://fcm.googleapis.com/v1/projects/${encodeURIComponent(this.sa.project_id)}/messages:send`;
    const payload = {
      message: {
        token: fcmToken,
        data,
        android: {
          priority: urgency === "alarm" ? "HIGH" : "NORMAL",
          ttl: urgency === "alarm" ? "60s" : "300s",
        },
      },
    };

    let resp: Response;
    try {
      resp = await this.fetchImpl(url, {
        method: "POST",
        headers: {
          Authorization: `Bearer ${accessToken}`,
          "Content-Type": "application/json",
        },
        body: JSON.stringify(payload),
      });
    } catch (err) {
      return {
        ok: false,
        unregistered: false,
        status: 500,
        error: err instanceof Error ? err.message : "FCM network error",
      };
    }

    if (resp.ok) {
      return { ok: true, unregistered: false, status: resp.status };
    }

    const errText = await resp.text().catch(() => "");
    const unregistered = resp.status === 404 || errText.includes("UNREGISTERED");
    return {
      ok: false,
      unregistered,
      status: resp.status,
      error: errText.slice(0, 200),
    };
  }
}

export function parseServiceAccount(raw: string | undefined): FcmServiceAccount | null {
  if (!raw || raw.trim().length === 0) return null;
  try {
    const parsed = JSON.parse(raw) as Partial<FcmServiceAccount>;
    if (
      typeof parsed.project_id === "string" &&
      typeof parsed.client_email === "string" &&
      typeof parsed.private_key === "string"
    ) {
      return parsed as FcmServiceAccount;
    }
  } catch {
    // malformed secret
  }
  return null;
}
