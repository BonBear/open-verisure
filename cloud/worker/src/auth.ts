/**
 * Constant-time comparison, strict input validators, and encoding helpers.
 *
 * Zero-knowledge invariant: the Cloudflare Worker NEVER holds the gateway's
 * E2E group key and NEVER decrypts alarm events, commands, or camera images.
 */

const HEX_32_RE = /^[0-9a-fA-F]{32}$/;
const HEX_64_RE = /^[0-9a-fA-F]{64}$/;
const IMAGE_ID_RE = /^[A-Za-z0-9_-]{8,48}$/;
const BASE64_RE = /^[A-Za-z0-9+/=_-]+$/;

export function isHex32(s: string): boolean {
  return HEX_32_RE.test(s);
}

export function isHex64(s: string): boolean {
  return HEX_64_RE.test(s);
}

export function isValidImageId(s: string): boolean {
  return IMAGE_ID_RE.test(s);
}

export function isValidBase64(s: string, maxLen: number): boolean {
  return s.length > 0 && s.length <= maxLen && BASE64_RE.test(s);
}

export function isValidSlot(n: unknown): n is number {
  return typeof n === "number" && Number.isInteger(n) && n >= 1 && n <= 8;
}

/** Constant-time equality over UTF-8 strings (leaks no prefix timing). */
export function timingSafeEqualStr(a: string, b: string): boolean {
  const enc = new TextEncoder();
  const ba = enc.encode(a);
  const bb = enc.encode(b);
  const maxLen = Math.max(ba.length, bb.length);
  let diff = ba.length ^ bb.length;
  for (let i = 0; i < maxLen; i++) {
    diff |= (ba[i] ?? 0) ^ (bb[i] ?? 0);
  }
  return diff === 0;
}

export function bytesToHex(bytes: Uint8Array): string {
  let out = "";
  for (let i = 0; i < bytes.length; i++) {
    out += bytes[i]!.toString(16).padStart(2, "0");
  }
  return out;
}

export function hexToBytes(hex: string): Uint8Array {
  if (hex.length % 2 !== 0) throw new Error("Invalid hex length");
  const out = new Uint8Array(hex.length / 2);
  for (let i = 0; i < out.length; i++) {
    const byte = Number.parseInt(hex.slice(i * 2, i * 2 + 2), 16);
    if (Number.isNaN(byte)) throw new Error("Invalid hex byte");
    out[i] = byte;
  }
  return out;
}

export async function sha256Hex(input: string): Promise<string> {
  const data = new TextEncoder().encode(input);
  const digest = await crypto.subtle.digest("SHA-256", data);
  return bytesToHex(new Uint8Array(digest));
}

export function base64UrlEncode(bytes: Uint8Array): string {
  let bin = "";
  for (let i = 0; i < bytes.length; i++) {
    bin += String.fromCharCode(bytes[i]!);
  }
  return btoa(bin).replace(/\+/g, "-").replace(/\//g, "_").replace(/=+$/g, "");
}

export function base64UrlEncodeJson(obj: unknown): string {
  return base64UrlEncode(new TextEncoder().encode(JSON.stringify(obj)));
}

export function extractBearer(authHeader: string | null): string | null {
  if (!authHeader || !authHeader.startsWith("Bearer ")) return null;
  const token = authHeader.slice(7).trim();
  return token.length > 0 && token.length <= 256 ? token : null;
}
