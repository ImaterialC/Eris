package dev.imaterial.cornelia.eris.crypto

import dev.imaterial.cornelia.eris.core.apk.ApkSigningService.KeystoreConfig
import dev.imaterial.cornelia.eris.core.apk.ApkSigningService.SigningMaterial
import org.bouncycastle.asn1.pkcs.EncryptedPrivateKeyInfo
import java.io.DataInputStream
import java.io.File
import java.security.KeyFactory
import java.security.MessageDigest
import java.security.cert.CertificateFactory
import java.security.cert.X509Certificate
import java.security.spec.PKCS8EncodedKeySpec

/** Password-authenticated JKS v1/v2 import for Android devices without a JKS KeyStore. */
internal object JksImport {
    private const val MAGIC = 0xfeedfeed.toInt()
    fun matches(file: File) = file.inputStream().dataStream().use { it.readInt() == MAGIC }
    private fun java.io.InputStream.dataStream() = DataInputStream(this)

    fun load(config: KeystoreConfig): SigningMaterial {
        val data = config.file.inputStream().use { input ->
            ByteArray(config.file.length().toInt()).also { DataInputStream(input).readFully(it) }
        }
        require(data.size >= 32)
        val digest = MessageDigest.getInstance("SHA-1")
        digest.update(config.storePassword.toByteArray(Charsets.UTF_16BE))
        digest.update("Mighty Aphrodite".toByteArray())
        digest.update(data, 0, data.size - 20)
        require(MessageDigest.isEqual(digest.digest(), data.copyOfRange(data.size - 20, data.size))) {
            "Invalid JKS password or damaged keystore"
        }
        val input = data.inputStream(0, data.size - 20).dataStream()
        require(input.readInt() == MAGIC)
        val version = input.readInt()
        require(version in 1..2)
        fun block(): ByteArray {
            val length = input.readInt()
            require(length in 1..input.available())
            return ByteArray(length).also { input.readFully(it) }
        }
        val factory = CertificateFactory.getInstance("X.509")
        fun certificate(): X509Certificate {
            if (version == 2) require(input.readUTF().replace(".", "").equals("X509", true))
            return factory.generateCertificate(block().inputStream()) as X509Certificate
        }
        repeat(input.readInt().also { require(it in 1..10000) }) {
            val tag = input.readInt()
            val alias = input.readUTF()
            input.readLong()
            when (tag) {
                1 -> {
                    val encrypted = block()
                    val chain = List(input.readInt().also { require(it in 1..128) }) { certificate() }
                    if (config.alias.isNullOrBlank() || alias.equals(config.alias, true)) {
                        val info = EncryptedPrivateKeyInfo.getInstance(encrypted)
                        require(info.encryptionAlgorithm.algorithm.id == "1.3.6.1.4.1.42.2.17.1.1")
                        val encoded = decodeKey(info.encryptedData, config.keyPassword.toByteArray(Charsets.UTF_16BE))
                        try {
                            val key = KeyFactory.getInstance(chain.first().publicKey.algorithm)
                                .generatePrivate(PKCS8EncodedKeySpec(encoded))
                            return SigningMaterial(key, chain)
                        } finally {
                            encoded.fill(0)
                        }
                    }
                }
                2 -> certificate()
                else -> error("Invalid JKS entry")
            }
        }
        error("No matching JKS signing key")
    }

    // Legacy JKS KeyProtector format, import only. All backups use PKCS12.
    private fun decodeKey(bytes: ByteArray, password: ByteArray): ByteArray {
        require(bytes.size > 40)
        val sha = MessageDigest.getInstance("SHA-1")
        var block = bytes.copyOfRange(0, 20)
        val key = ByteArray(bytes.size - 40)
        try {
            for (i in key.indices) {
                if (i % 20 == 0) {
                    sha.update(password)
                    block = sha.digest(block)
                }
                key[i] = (bytes[i + 20].toInt() xor block[i % 20].toInt()).toByte()
            }
            sha.update(password)
            require(MessageDigest.isEqual(sha.digest(key), bytes.copyOfRange(bytes.size - 20, bytes.size))) {
                "Incorrect JKS key password"
            }
            return key
        } finally {
            password.fill(0)
            block.fill(0)
        }
    }
}
