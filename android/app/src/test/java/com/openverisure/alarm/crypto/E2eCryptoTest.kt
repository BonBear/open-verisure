package com.openverisure.alarm.crypto

import org.junit.Assert.assertEquals
import org.junit.Assert.assertThrows
import org.junit.Test
import javax.crypto.AEADBadTagException

class E2eCryptoTest {

    @Test
    fun goldenVectorMatchesEsp32MbedTlsAndCloudflareWebCrypto() {
        val key = ByteArray(32) { it.toByte() }
        val gwId = ByteArray(16) { (0xa0 + it).toByte() }
        val plaintext = """{"state":"triggered","zone":"Front Door"}""".toByteArray(Charsets.UTF_8)

        val packet = E2eCrypto.seal(
            key = key,
            gatewayId = gwId,
            direction = E2eCrypto.DIR_GW_TO_APP,
            senderSlot = 0,
            seq = 1L,
            plaintext = plaintext
        )

        // Exact 68-byte golden vector verified against 868Receiver/src/e2e_crypto.cpp (mbedTLS)
        // and cloud/worker/test/worker.test.ts (Web Crypto)
        val expectedHex =
            "01010000000000000000017cf71d406b0ed1b361e6c144a3b80124d2b2d7413dc05a8d6c3954834d0851bcd7dda45d1b861a7a6d40b0c5bc9bbd408396a6cd9d4b41eebd"
        assertEquals(expectedHex, E2eCrypto.bytesToHex(packet))

        val opened = E2eCrypto.open(
            key = key,
            gatewayId = gwId,
            expectedDirection = E2eCrypto.DIR_GW_TO_APP,
            packet = packet
        )
        assertEquals(0, opened.senderSlot)
        assertEquals(1L, opened.seq)
        assertEquals("""{"state":"triggered","zone":"Front Door"}""", String(opened.plaintext, Charsets.UTF_8))
    }

    @Test
    fun tamperedCiphertextAndWrongGatewayIdAreRejected() {
        val key = ByteArray(32) { (0x20 + it).toByte() }
        val gwId = ByteArray(16) { (0x10 + it).toByte() }
        val packet = E2eCrypto.seal(
            key = key,
            gatewayId = gwId,
            direction = E2eCrypto.DIR_APP_TO_GW,
            senderSlot = 2,
            seq = 42L,
            plaintext = """{"action":"disarm","pin":"1234"}""".toByteArray(Charsets.UTF_8)
        )

        val tampered = packet.copyOf()
        tampered[tampered.lastIndex] = (tampered[tampered.lastIndex].toInt() xor 0x01).toByte()
        assertThrows(AEADBadTagException::class.java) {
            E2eCrypto.open(key, gwId, E2eCrypto.DIR_APP_TO_GW, tampered)
        }

        val wrongGw = gwId.copyOf()
        wrongGw[0] = (wrongGw[0].toInt() xor 0xFF).toByte()
        assertThrows(AEADBadTagException::class.java) {
            E2eCrypto.open(key, wrongGw, E2eCrypto.DIR_APP_TO_GW, packet)
        }

        assertThrows(SecurityException::class.java) {
            E2eCrypto.open(key, gwId, E2eCrypto.DIR_GW_TO_APP, packet)
        }
    }

    @Test
    fun parsePairingJsonValidatesFieldsAndHttps() {
        val gwHex = "1234".repeat(8)
        val gkHex = "aa".repeat(32)
        val ckHex = "bb".repeat(32)
        val tokHex = "cc".repeat(16)
        val raw = """{"v":1,"url":"https://relay.example.workers.dev","gw":"$gwHex","slot":3,"k":"$gkHex","ck":"$ckHex","t":"$tokHex"}"""

        val parsed = E2eCrypto.parsePairingJson(raw)
        assertEquals(3, parsed.slot)
        assertEquals("https://relay.example.workers.dev", parsed.cloudUrl)
        assertEquals(gwHex, parsed.gatewayIdHex)
        assertEquals(ckHex, parsed.clientKeyHex)

        val insecure = """{"v":1,"url":"http://relay.example.com","gw":"$gwHex","slot":3,"k":"$gkHex","ck":"$ckHex","t":"$tokHex"}"""
        assertThrows(IllegalArgumentException::class.java) {
            E2eCrypto.parsePairingJson(insecure)
        }
    }
}
