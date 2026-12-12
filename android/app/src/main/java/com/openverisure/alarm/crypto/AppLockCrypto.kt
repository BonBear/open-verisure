package com.openverisure.alarm.crypto

import java.security.MessageDigest
import java.security.SecureRandom

/**
 * Pure JVM-testable salted SHA-256 PIN hashing and brute-force lockout math for the Android app lock.
 */
object AppLockCrypto {
    private const val DOMAIN_PREFIX = "openverisure-applock-pin:"
    const val SALT_LEN = 16
    const val MAX_FAILS = 5
    const val LOCKOUT_MS = 30_000L
    const val FAIL_WINDOW_MS = 600_000L

    fun isValidPin(pin: String): Boolean =
        pin.length in 4..8 && pin.all { it in '0'..'9' }

    fun generateSalt(): ByteArray {
        val salt = ByteArray(SALT_LEN)
        SecureRandom().nextBytes(salt)
        return salt
    }

    fun hashPin(salt: ByteArray, pin: String): ByteArray {
        val md = MessageDigest.getInstance("SHA-256")
        md.update(DOMAIN_PREFIX.toByteArray(Charsets.UTF_8))
        md.update(salt)
        md.update(pin.toByteArray(Charsets.UTF_8))
        return md.digest()
    }

    fun verifyPin(salt: ByteArray, expectedHash: ByteArray, candidatePin: String): Boolean {
        if (!isValidPin(candidatePin)) return false
        val actual = hashPin(salt, candidatePin)
        val ok = MessageDigest.isEqual(actual, expectedHash)
        actual.fill(0)
        return ok
    }
}
