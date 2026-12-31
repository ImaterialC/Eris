package dev.imaterial.cornelia.eris.crypto

import android.content.Context
import android.net.Uri
import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import android.util.AtomicFile
import android.util.Base64
import dev.imaterial.cornelia.eris.core.apk.ApkSigningService
import dev.imaterial.cornelia.eris.core.apk.ApkSigningService.KeystoreConfig
import dev.imaterial.cornelia.eris.core.apk.ApkSigningService.SigningMaterial
import java.io.File
import java.security.KeyStore
import java.security.SecureRandom
import dev.imaterial.cornelia.eris.installer.SignaturePreflightCheck
import dev.imaterial.cornelia.eris.storage.StorageAccessManager
import javax.crypto.Cipher
import javax.crypto.KeyGenerator
import javax.crypto.SecretKey
import javax.crypto.spec.GCMParameterSpec

class KeystoreManager(private val context: Context) {
    private val prefs = context.getSharedPreferences("signing", Context.MODE_PRIVATE)
    private val dir = File(context.filesDir, "keystore").apply { mkdirs() }
    private val active = AtomicFile(File(dir, "eris-signing.p12"))
    val usesFallback get() = prefs.contains("local")

    private fun wrappingKey(): SecretKey {
        val store = KeyStore.getInstance("AndroidKeyStore").apply { load(null) }
        val alias = "eris_ks_wrap_key"
        (store.getKey(alias, null) as? SecretKey)?.let { return it }
        val spec = KeyGenParameterSpec.Builder(alias, KeyProperties.PURPOSE_ENCRYPT or KeyProperties.PURPOSE_DECRYPT)
            .setBlockModes(KeyProperties.BLOCK_MODE_GCM)
            .setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE)
            .build()
        return KeyGenerator.getInstance("AES", "AndroidKeyStore").apply { init(spec) }.generateKey()
    }

    private fun password(): String {
        prefs.getString("wrapped", null)?.let {
            val bytes = Base64.decode(it, Base64.NO_WRAP)
            val cipher = Cipher.getInstance("AES/GCM/NoPadding")
            cipher.init(Cipher.DECRYPT_MODE, wrappingKey(), GCMParameterSpec(128, bytes, 0, 12))
            return String(cipher.doFinal(bytes, 12, bytes.size - 12), Charsets.UTF_8)
        }
        prefs.getString("local", null)?.let { return it }
        check(!active.baseFile.exists()) { "Missing signing password. Restore a backup." }
        val password = Base64.encodeToString(ByteArray(32).also(SecureRandom()::nextBytes), Base64.NO_WRAP)
        val wrapped = runCatching {
            val cipher = Cipher.getInstance("AES/GCM/NoPadding")
            cipher.init(Cipher.ENCRYPT_MODE, wrappingKey())
            check(cipher.iv.size == 12)
            Base64.encodeToString(cipher.iv + cipher.doFinal(password.toByteArray()), Base64.NO_WRAP)
        }.getOrNull()
        val edit = prefs.edit()
        if (wrapped != null) edit.putString("wrapped", wrapped) else edit.putString("local", password)
        check(edit.commit()) { "Cannot save signing password" }
        return password
    }

    fun material(): SigningMaterial = synchronized(lock) {
        existingMaterial() ?: run {
            regenerate()
            checkNotNull(existingMaterial())
        }
    }

    fun existingMaterial(): SigningMaterial? = synchronized(lock) {
        if (!active.baseFile.exists() && !File(dir, "eris-signing.p12.bak").exists()) return@synchronized null
        active.openRead().close()
        ApkSigningService.loadSigningMaterial(KeystoreConfig(active.baseFile, password()))
    }

    fun regenerate() = synchronized(lock) {
        val temp = File(dir, "fresh.p12")
        try {
            replace(ApkSigningService.loadSigningMaterial(ApkSigningService.generatePkcs12Keystore(temp, password())))
        } finally {
            temp.delete()
        }
    }

    fun importKey(uri: Uri, storePass: String, alias: String?, keyPass: String) = synchronized(lock) {
        val temp = File(dir, "import.p12")
        try {
            requireNotNull(context.contentResolver.openInputStream(uri)).use { input ->
                temp.outputStream().use { output ->
                    val buffer = ByteArray(8192)
                    var total = 0
                    while (true) {
                        val n = input.read(buffer)
                        if (n < 0) break
                        total += n
                        require(total <= 4 * 1024 * 1024) { "Keystore too large" }
                        output.write(buffer, 0, n)
                    }
                }
            }
            val config = KeystoreConfig(temp, storePass, alias, keyPass.ifEmpty { storePass })
            replace(if (JksImport.matches(temp)) JksImport.load(config) else ApkSigningService.loadSigningMaterial(config))
        } finally {
            temp.delete()
        }
    }

    private fun replace(material: SigningMaterial) {
        SigningRecovery.verify(material)
        val pass = password()
        val stream = active.startWrite()
        try {
            SigningRecovery.store(material, pass, stream)
            active.finishWrite(stream)
        } catch (error: Throwable) {
            active.failWrite(stream)
            throw error
        }
    }

    internal fun resolve(storage: StorageAccessManager): Boolean = synchronized(lock) {
        if (SignaturePreflightCheck.inspect(context) != SignaturePreflightCheck.IncompatibleOther) return false
        val sha = SignaturePreflightCheck.installedSha(context) ?: return false
        val folder = storage.recovery() ?: return false
        val key = SigningRecovery.match(folder, sha) ?: return false
        if (SignaturePreflightCheck.inspect(context, key.primaryCertSha256) != SignaturePreflightCheck.TrackAMatch)
            return false
        replace(key)
        SignaturePreflightCheck.inspect(context) == SignaturePreflightCheck.TrackAMatch
    }

    internal fun backup(storage: StorageAccessManager, key: SigningMaterial = checkNotNull(existingMaterial())): Boolean =
        synchronized(lock) {
            val folder = storage.recovery() ?: return@synchronized false
            SigningRecovery.save(folder, key) { SignaturePreflightCheck.installedSha(context) }
        }

    fun export(uri: Uri, backupPassword: String) = synchronized(lock) {
        require(backupPassword.isNotBlank()) { "Enter a backup password" }
        val key = checkNotNull(existingMaterial()) { "No personal signing key to export" }
        requireNotNull(context.contentResolver.openOutputStream(uri, "wt")).use { SigningRecovery.store(key, backupPassword, it) }
    }

    private companion object { val lock = Any() }
}
