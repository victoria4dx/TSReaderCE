package io.github.victoria4dx.tsremote.data

import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import java.security.GeneralSecurityException
import java.security.KeyStore
import javax.crypto.Cipher
import javax.crypto.KeyGenerator
import javax.crypto.SecretKey
import javax.crypto.spec.GCMParameterSpec

private const val STORE = "AndroidKeyStore"
private const val ALIAS = "tsremote-tokens"
private const val TRANSFORMATION = "AES/GCM/NoPadding"
private const val IV_SIZE = 12
private const val TAG_BITS = 128

/** AES-256-GCM with a key that never leaves the Android Keystore. */
class KeystoreCipher : TokenCipher {
    override fun encrypt(plain: ByteArray, context: ByteArray): ByteArray {
        val cipher = Cipher.getInstance(TRANSFORMATION)
        try {
            cipher.init(Cipher.ENCRYPT_MODE, key() ?: createKey())
        } catch (_: GeneralSecurityException) {
            // A key that has become unusable is replaced; what it encrypted has to be paired again
            cipher.init(Cipher.ENCRYPT_MODE, createKey())
        }
        cipher.updateAAD(context)
        return cipher.iv + cipher.doFinal(plain)
    }

    override fun decrypt(sealed: ByteArray, context: ByteArray): ByteArray? {
        if (sealed.size <= IV_SIZE) return null
        return try {
            val cipher = Cipher.getInstance(TRANSFORMATION)
            cipher.init(Cipher.DECRYPT_MODE, key() ?: return null, GCMParameterSpec(TAG_BITS, sealed, 0, IV_SIZE))
            cipher.updateAAD(context)
            cipher.doFinal(sealed, IV_SIZE, sealed.size - IV_SIZE)
        } catch (_: GeneralSecurityException) {
            null
        }
    }

    private fun key(): SecretKey? = KeyStore.getInstance(STORE).run { load(null); getKey(ALIAS, null) as? SecretKey }

    private fun createKey(): SecretKey =
        KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES, STORE).run {
            init(
                KeyGenParameterSpec.Builder(ALIAS, KeyProperties.PURPOSE_ENCRYPT or KeyProperties.PURPOSE_DECRYPT)
                    .setKeySize(256)
                    .setBlockModes(KeyProperties.BLOCK_MODE_GCM)
                    .setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE)
                    .build(),
            )
            generateKey()
        }
}
