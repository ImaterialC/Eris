package dev.imaterial.cornelia.eris.crypto

import dev.imaterial.cornelia.eris.core.apk.ApkSigningService.SigningMaterial
import dev.imaterial.cornelia.eris.installer.GAME
import dev.imaterial.cornelia.eris.storage.RecoveryFolder
import java.io.ByteArrayOutputStream
import java.io.OutputStream
import java.security.KeyStore
import java.security.PrivateKey
import java.security.SecureRandom
import java.security.Signature
import java.security.cert.X509Certificate

internal object SigningRecovery {
    const val KEY = "eris-signing.p12"
    const val META = "key-meta.json"
    // Portable after uninstall. Anyone with access to this file can use the key.
    private const val PASSWORD = "Eris:$GAME:recovery:1"

    fun verify(material: SigningMaterial) {
        val algorithm = when (material.privateKey.algorithm) {
            "RSA" -> "SHA256withRSA"
            "EC", "ECDSA" -> "SHA256withECDSA"
            "DSA" -> "SHA256withDSA"
            else -> error("Unsupported signing key")
        }
        val challenge = ByteArray(32).also(SecureRandom()::nextBytes)
        val signature = Signature.getInstance(algorithm)
        signature.initSign(material.privateKey)
        signature.update(challenge)
        val proof = signature.sign()
        signature.initVerify(material.certificates.first())
        signature.update(challenge)
        require(signature.verify(proof)) { "Key does not match certificate" }
    }

    fun store(material: SigningMaterial, password: String, output: OutputStream) {
        val pass = password.toCharArray()
        val store = KeyStore.getInstance("PKCS12")
        store.load(null, pass)
        store.setKeyEntry("eris", material.privateKey, pass, material.certificates.toTypedArray())
        store.store(output, pass)
    }

    private fun decode(bytes: ByteArray): SigningMaterial {
        val pass = PASSWORD.toCharArray()
        val ks = KeyStore.getInstance("PKCS12")
        bytes.inputStream().use { ks.load(it, pass) }
        require(ks.size() == 1)
        return SigningMaterial(ks.getKey("eris", pass) as PrivateKey,
            ks.getCertificateChain("eris").map { it as X509Certificate }).also(::verify)
    }

    fun match(folder: RecoveryFolder, installed: String): SigningMaterial? {
        if (!installed.matches(Regex("[0-9a-fA-F]{64}"))) return null
        val raw = folder.read(KEY) ?: return null
        return decode(raw).takeIf { it.primaryCertSha256.equals(installed, true) }
    }

    fun save(folder: RecoveryFolder, key: SigningMaterial, installed: () -> String?): Boolean {
        val sha = key.primaryCertSha256
        val before = installed()
        val old = folder.read(KEY)
        val previous = old?.let(::decode)?.primaryCertSha256
        // Fail closed on unreadable backups, unrelated imports and changes during staging.
        if (before != null && !before.equals(sha, true)) return false
        val meta = folder.read(META)
        if (!sha.equals(previous, true)) {
            val encoded = ByteArrayOutputStream().also { store(key, PASSWORD, it) }.toByteArray()
            check(decode(encoded).primaryCertSha256 == sha)
            check(before == installed())
            folder.publish(KEY, encoded, old)
            check(match(folder, sha) != null)
        } else if (meta?.decodeToString()?.contains(sha) == true) return true
        val json = """{"schema_version":1,"cert_sha256":"$sha","updated_at":${System.currentTimeMillis()}}"""
        folder.publish(META, json.encodeToByteArray(), meta)
        return true
    }
}
