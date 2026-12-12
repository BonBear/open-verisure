package com.openverisure.alarm.crypto

import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class AppLockCryptoTest {

    @Test
    fun pinValidationEnforcesFourToEightAsciiDigits() {
        assertTrue(AppLockCrypto.isValidPin("1234"))
        assertTrue(AppLockCrypto.isValidPin("00001234"))
        assertFalse(AppLockCrypto.isValidPin("123"))
        assertFalse(AppLockCrypto.isValidPin("123456789"))
        assertFalse(AppLockCrypto.isValidPin("12a4"))
        assertFalse(AppLockCrypto.isValidPin(""))
    }

    @Test
    fun saltedSha256VerifiesMatchingPinAndRejectsWrongPinOrSalt() {
        val saltA = ByteArray(AppLockCrypto.SALT_LEN) { (it + 1).toByte() }
        val saltB = ByteArray(AppLockCrypto.SALT_LEN) { (it + 2).toByte() }
        val hash = AppLockCrypto.hashPin(saltA, "4829")

        assertTrue(AppLockCrypto.verifyPin(saltA, hash, "4829"))
        assertFalse(AppLockCrypto.verifyPin(saltA, hash, "4828"))
        assertFalse(AppLockCrypto.verifyPin(saltB, hash, "4829"))
        assertFalse(AppLockCrypto.verifyPin(saltA, hash, "short"))
    }
}
