package com.openverisure.alarm.crypto

import org.json.JSONObject
import java.nio.ByteBuffer
import java.nio.ByteOrder
import javax.crypto.Cipher
import javax.crypto.spec.GCMParameterSpec
import javax.crypto.spec.SecretKeySpec

/**
 * OpenVerisure E2E v1 AES-256-GCM cryptography.
 *
 * Byte-for-byte compatible with `868Receiver/src/e2e_crypto.cpp` (mbedTLS) and
 * `cloud/worker/test/worker.test.ts` (Web Crypto).
 *
 * Binary envelope (27 bytes overhead):
 *   [0]      version    = 0x01
 *   [1]      direction  = 0x01 (GW -> App) or 0x02 (App -> GW)
 *   [2]      senderSlot = 0 (Gateway) or 1..8 (paired client slot)
 *   [3..10]  seq        = 64-bit unsigned big-endian monotonic counter (>= 1)
 *   [11..N]  ciphertext
 *   [N+1..N+16] 16-byte GCM authentication tag
 *
 * Nonce (12 bytes): [direction, senderSlot, 0x00, 0x00, seq (8 bytes BE)]
 * AAD   (27 bytes): header[0..10] || gatewayId[0..15]
 */
object E2eCrypto {
    const val VERSION: Byte = 0x01
    const val DIR_GW_TO_APP: Byte = 0x01
    const val DIR_APP_TO_GW: Byte = 0x02
    const val HEADER_LEN = 11
    const val NONCE_LEN = 12
    const val TAG_LEN = 16
    const val TAG_BITS = TAG_LEN * 8
    const val OVERHEAD = HEADER_LEN + TAG_LEN
    const val KEY_LEN = 32
    const val GATEWAY_ID_LEN = 16

    data class OpenedEnvelope(
        val plaintext: ByteArray,
        val senderSlot: Int,
        val seq: Long
    )

    data class PairingPayload(
        val version: Int,
        val cloudUrl: String,
        val gatewayIdHex: String,
        val slot: Int,
        val groupKeyHex: String,
        val clientKeyHex: String,
        val pairingTokenHex: String
    )

    fun seal(
        key: ByteArray,
        gatewayId: ByteArray,
        direction: Byte,
        senderSlot: Int,
        seq: Long,
        plaintext: ByteArray
    ): ByteArray {
        require(key.size == KEY_LEN) { "Key must be 32 bytes" }
        require(gatewayId.size == GATEWAY_ID_LEN) { "Gateway ID must be 16 bytes" }
        require(direction == DIR_GW_TO_APP || direction == DIR_APP_TO_GW) { "Invalid direction" }
        require(senderSlot in 0..8) { "Invalid senderSlot" }
        require(seq > 0L) { "Sequence number must be >= 1" }

        val header = buildHeader(direction, senderSlot, seq)
        val nonce = buildNonce(direction, senderSlot, seq)
        val aad = buildAad(header, gatewayId)

        val cipher = Cipher.getInstance("AES/GCM/NoPadding")
        cipher.init(
            Cipher.ENCRYPT_MODE,
            SecretKeySpec(key, "AES"),
            GCMParameterSpec(TAG_BITS, nonce)
        )
        cipher.updateAAD(aad)
        val ctAndTag = cipher.doFinal(plaintext)

        val out = ByteArray(HEADER_LEN + ctAndTag.size)
        System.arraycopy(header, 0, out, 0, HEADER_LEN)
        System.arraycopy(ctAndTag, 0, out, HEADER_LEN, ctAndTag.size)
        return out
    }

    fun open(
        key: ByteArray,
        gatewayId: ByteArray,
        expectedDirection: Byte,
        packet: ByteArray
    ): OpenedEnvelope {
        require(key.size == KEY_LEN) { "Key must be 32 bytes" }
        require(gatewayId.size == GATEWAY_ID_LEN) { "Gateway ID must be 16 bytes" }
        if (packet.size < OVERHEAD) {
            throw SecurityException("E2E packet too short")
        }
        if (packet[0] != VERSION) {
            throw SecurityException("Unsupported E2E version")
        }
        val direction = packet[1]
        if (direction != expectedDirection) {
            throw SecurityException("Unexpected E2E direction")
        }
        val senderSlot = packet[2].toInt() and 0xFF
        if (expectedDirection == DIR_GW_TO_APP && senderSlot != 0) {
            throw SecurityException("Gateway packets must use senderSlot 0")
        }
        if (expectedDirection == DIR_APP_TO_GW && senderSlot !in 1..8) {
            throw SecurityException("Client packets must use senderSlot 1..8")
        }
        val seq = ByteBuffer.wrap(packet, 3, 8).order(ByteOrder.BIG_ENDIAN).long
        if (seq <= 0L) {
            throw SecurityException("Invalid sequence number")
        }

        val header = packet.copyOfRange(0, HEADER_LEN)
        val nonce = buildNonce(direction, senderSlot, seq)
        val aad = buildAad(header, gatewayId)

        val cipher = Cipher.getInstance("AES/GCM/NoPadding")
        cipher.init(
            Cipher.DECRYPT_MODE,
            SecretKeySpec(key, "AES"),
            GCMParameterSpec(TAG_BITS, nonce)
        )
        cipher.updateAAD(aad)
        val plaintext = cipher.doFinal(packet, HEADER_LEN, packet.size - HEADER_LEN)
        return OpenedEnvelope(plaintext = plaintext, senderSlot = senderSlot, seq = seq)
    }

    /** Parse the local QR pairing JSON emitted by `POST /api/e2e/pair`. */
    fun parsePairingJson(rawJson: String): PairingPayload {
        val obj = JSONObject(rawJson)
        val version = obj.getInt("v")
        require(version == 1) { "Unsupported pairing version: $version" }
        val cloudUrl = obj.optString("url", "").trim()
        if (cloudUrl.isNotEmpty()) {
            require(cloudUrl.startsWith("https://")) { "cloud_url must use https://" }
        }
        val gw = obj.getString("gw").lowercase()
        val slot = obj.getInt("slot")
        val gk = obj.getString("k").lowercase()
        val ck = obj.getString("ck").lowercase()
        val tok = obj.getString("t").lowercase()

        require(gw.length == 32 && isHex(gw)) { "Invalid gateway ID" }
        require(slot in 1..8) { "Invalid client slot" }
        require(gk.length == 64 && isHex(gk)) { "Invalid group key" }
        require(ck.length == 64 && isHex(ck)) { "Invalid client key" }
        require(tok.length == 32 && isHex(tok)) { "Invalid pairing token" }

        return PairingPayload(
            version = version,
            cloudUrl = cloudUrl,
            gatewayIdHex = gw,
            slot = slot,
            groupKeyHex = gk,
            clientKeyHex = ck,
            pairingTokenHex = tok
        )
    }

    fun hexToBytes(hex: String): ByteArray {
        require(hex.length % 2 == 0) { "Odd hex length" }
        val out = ByteArray(hex.length / 2)
        for (i in out.indices) {
            val hi = Character.digit(hex[i * 2], 16)
            val lo = Character.digit(hex[i * 2 + 1], 16)
            require(hi >= 0 && lo >= 0) { "Invalid hex character" }
            out[i] = ((hi shl 4) or lo).toByte()
        }
        return out
    }

    fun bytesToHex(bytes: ByteArray): String {
        val sb = StringBuilder(bytes.size * 2)
        for (b in bytes) {
            sb.append(String.format("%02x", b.toInt() and 0xFF))
        }
        return sb.toString()
    }

    private fun isHex(s: String): Boolean = s.all { it in '0'..'9' || it in 'a'..'f' || it in 'A'..'F' }

    private fun buildHeader(direction: Byte, senderSlot: Int, seq: Long): ByteArray {
        val buf = ByteBuffer.allocate(HEADER_LEN).order(ByteOrder.BIG_ENDIAN)
        buf.put(VERSION)
        buf.put(direction)
        buf.put(senderSlot.toByte())
        buf.putLong(seq)
        return buf.array()
    }

    private fun buildNonce(direction: Byte, senderSlot: Int, seq: Long): ByteArray {
        val buf = ByteBuffer.allocate(NONCE_LEN).order(ByteOrder.BIG_ENDIAN)
        buf.put(direction)
        buf.put(senderSlot.toByte())
        buf.put(0)
        buf.put(0)
        buf.putLong(seq)
        return buf.array()
    }

    private fun buildAad(header: ByteArray, gatewayId: ByteArray): ByteArray {
        val aad = ByteArray(HEADER_LEN + GATEWAY_ID_LEN)
        System.arraycopy(header, 0, aad, 0, HEADER_LEN)
        System.arraycopy(gatewayId, 0, aad, HEADER_LEN, GATEWAY_ID_LEN)
        return aad
    }
}
