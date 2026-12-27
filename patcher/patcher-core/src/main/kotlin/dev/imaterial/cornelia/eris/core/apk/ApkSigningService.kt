package dev.imaterial.cornelia.eris.core.apk

import com.android.apksig.ApkSigner
import com.android.apksig.ApkVerifier
import com.android.apksig.KeyConfig
import org.bouncycastle.asn1.x500.X500Name
import org.bouncycastle.asn1.x509.SubjectPublicKeyInfo
import org.bouncycastle.cert.X509v3CertificateBuilder
import org.bouncycastle.cert.jcajce.JcaX509CertificateConverter
import org.bouncycastle.jce.provider.BouncyCastleProvider
import org.bouncycastle.operator.jcajce.JcaContentSignerBuilder
import java.io.File
import java.io.FileInputStream
import java.io.FileOutputStream
import java.math.BigInteger
import java.security.KeyPairGenerator
import java.security.KeyStore
import java.security.MessageDigest
import java.security.PrivateKey
import java.security.SecureRandom
import java.security.cert.X509Certificate
import java.util.Date
import java.util.Locale

/**
 * Signs APKs with APK Signature Scheme v2 + v3 using standard PKCS12 (.p12) or JKS (.jks)
 * keystores, and verifies signed APKs via com.android.apksig.ApkVerifier.
 */
object ApkSigningService {
    const val DEFAULT_CN = "Project Eris"
    const val DEFAULT_ALIAS = "eris"

    data class SigningMaterial(
        val privateKey: PrivateKey,
        val certificates: List<X509Certificate>,
        val signerName: String = DEFAULT_CN,
    ) {
        val primaryCertSha256: String
            get() = sha256Hex(certificates.first().encoded)
    }

    data class KeystoreConfig(
        val file: File,
        val storePassword: String,
        val alias: String? = null,
        val keyPassword: String = storePassword,
    )

    data class VerificationReport(
        val verified: Boolean,
        val verifiedV2: Boolean,
        val verifiedV3: Boolean,
        val signerCertSha256s: List<String>,
        val errors: List<String>,
    )

    private val bcProvider by lazy { BouncyCastleProvider() }

    fun generatePkcs12Keystore(
        outFile: File,
        password: String,
        alias: String = DEFAULT_ALIAS,
        commonName: String = DEFAULT_CN,
    ): KeystoreConfig {
        val keyGen = KeyPairGenerator.getInstance("RSA")
        keyGen.initialize(2048, SecureRandom())
        val pair = keyGen.generateKeyPair()

        val random = SecureRandom()
        var serial: BigInteger
        do {
            serial = BigInteger(63, random)
        } while (serial <= BigInteger.ZERO)

        val now = System.currentTimeMillis()
        val notBefore = Date(now - 30L * 24 * 60 * 60 * 1000)
        val notAfter = Date(now + 30L * 365 * 24 * 60 * 60 * 1000)
        val subject = X500Name("CN=$commonName")

        val certBuilder = X509v3CertificateBuilder(
            subject,
            serial,
            notBefore,
            notAfter,
            Locale.ENGLISH,
            subject,
            SubjectPublicKeyInfo.getInstance(pair.public.encoded),
        )
        val contentSigner = JcaContentSignerBuilder("SHA256withRSA").setProvider(bcProvider).build(pair.private)
        val cert = JcaX509CertificateConverter()
            .setProvider(bcProvider)
            .getCertificate(certBuilder.build(contentSigner))

        val ks = KeyStore.getInstance("PKCS12")
        val pwd = password.toCharArray()
        ks.load(null, pwd)
        ks.setKeyEntry(alias, pair.private, pwd, arrayOf(cert))

        outFile.parentFile?.mkdirs()
        FileOutputStream(outFile).use { fos ->
            ks.store(fos, pwd)
        }
        return KeystoreConfig(outFile, password, alias, password)
    }

    fun loadSigningMaterial(config: KeystoreConfig, signerName: String = DEFAULT_CN): SigningMaterial {
        require(config.file.isFile) { "Keystore not found: ${config.file.absolutePath}" }

        val candidateTypes = when (config.file.extension.lowercase(Locale.ROOT)) {
            "jks", "keystore" -> listOf("JKS", "PKCS12")
            "p12", "pfx" -> listOf("PKCS12", "JKS")
            else -> listOf("PKCS12", "JKS")
        }

        var loadedKs: KeyStore? = null
        var lastError: Throwable? = null
        val storePwd = config.storePassword.toCharArray()

        for (type in candidateTypes) {
            try {
                val ks = KeyStore.getInstance(type)
                FileInputStream(config.file).use { fis -> ks.load(fis, storePwd) }
                loadedKs = ks
                break
            } catch (t: Throwable) {
                lastError = t
            }
        }
        // Older Android PKCS12 readers may reject the PBES2 profiles emitted by desktop JDKs.
        if (loadedKs == null) {
            try {
                val fallback = KeyStore.getInstance("PKCS12", bcProvider)
                FileInputStream(config.file).use { fallback.load(it, storePwd) }
                loadedKs = fallback
            } catch (e: Exception) {
                lastError?.addSuppressed(e)
            }
        }
        val ks = loadedKs ?: throw IllegalArgumentException(
            "Failed to load keystore ${config.file.name}: ${lastError?.message}",
            lastError,
        )

        val resolvedAlias = config.alias?.takeIf { it.isNotBlank() }
            ?: ks.aliases().asSequence().firstOrNull { ks.isKeyEntry(it) }
            ?: throw IllegalArgumentException("Keystore ${config.file.name} contains no private key entry")

        val key = ks.getKey(resolvedAlias, config.keyPassword.toCharArray()) as? PrivateKey
            ?: throw IllegalArgumentException("Alias '$resolvedAlias' is not a private key")

        val chain = ks.getCertificateChain(resolvedAlias)
            ?.mapNotNull { it as? X509Certificate }
            ?.takeIf { it.isNotEmpty() }
            ?: listOfNotNull(ks.getCertificate(resolvedAlias) as? X509Certificate)
        require(chain.isNotEmpty()) { "No X.509 certificate found for alias '$resolvedAlias'" }

        return SigningMaterial(key, chain, signerName)
    }

    fun signApk(
        inputApk: File,
        outputApk: File,
        material: SigningMaterial,
        minSdkVersion: Int = 24,
    ) {
        outputApk.parentFile?.mkdirs()
        if (outputApk.exists()) outputApk.delete()

        val signerConfig = ApkSigner.SignerConfig.Builder(
            material.signerName,
            KeyConfig.Jca(material.privateKey),
            material.certificates,
        ).build()

        ApkSigner.Builder(listOf(signerConfig))
            .setMinSdkVersion(minSdkVersion)
            .setV1SigningEnabled(false)
            .setV2SigningEnabled(true)
            .setV3SigningEnabled(true)
            .setV4SigningEnabled(false)
            .setCreatedBy(material.signerName)
            .setInputApk(inputApk)
            .setOutputApk(outputApk)
            .build()
            .sign()
    }

    fun verifyApk(apkFile: File, minSdkVersion: Int = 24): VerificationReport {
        val result = ApkVerifier.Builder(apkFile)
            .setMinCheckedPlatformVersion(minSdkVersion)
            .build()
            .verify()

        val certs = result.signerCertificates.map { sha256Hex(it.encoded) }
        val errors = result.allErrors.map { it.toString() }
        return VerificationReport(
            verified = result.isVerified,
            verifiedV2 = result.isVerifiedUsingV2Scheme,
            verifiedV3 = result.isVerifiedUsingV3Scheme,
            signerCertSha256s = certs,
            errors = errors,
        )
    }

    private fun sha256Hex(bytes: ByteArray): String =
        MessageDigest.getInstance("SHA-256")
            .digest(bytes)
            .joinToString("") { "%02x".format(it) }
}
