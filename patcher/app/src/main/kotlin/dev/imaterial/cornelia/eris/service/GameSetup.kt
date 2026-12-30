package dev.imaterial.cornelia.eris.service

import android.content.Context
import android.net.Uri
import dev.imaterial.cornelia.eris.BuildConfig
import dev.imaterial.cornelia.eris.core.dex.DexInjector
import dev.imaterial.cornelia.eris.core.pack.PackManifest
import dev.imaterial.cornelia.eris.core.pack.PackProgress
import dev.imaterial.cornelia.eris.core.pack.PackProgressUnit
import dev.imaterial.cornelia.eris.core.pipeline.ErisPatchPipeline
import dev.imaterial.cornelia.eris.core.release.ErisGameRelease
import dev.imaterial.cornelia.eris.core.source.ApkPureClient
import dev.imaterial.cornelia.eris.core.source.GameApks
import dev.imaterial.cornelia.eris.crypto.KeystoreManager
import dev.imaterial.cornelia.eris.data.AppPreferences
import dev.imaterial.cornelia.eris.data.StorageMode
import dev.imaterial.cornelia.eris.installer.InstalledGame
import dev.imaterial.cornelia.eris.installer.SessionPackageInstaller
import dev.imaterial.cornelia.eris.installer.SignaturePreflightCheck as Signature
import dev.imaterial.cornelia.eris.storage.PackCapabilities
import dev.imaterial.cornelia.eris.storage.StorageAccessManager
import dev.imaterial.cornelia.eris.storage.copyDocument
import dev.imaterial.cornelia.eris.unpack.SenbeiJniUnpacker
import java.io.File
import java.security.MessageDigest
import java.util.zip.ZipFile

private val PackManifest.indexedTextures: Boolean
    get() = capabilities?.texturesIndex == true || counts.texturesIndex > 0

internal fun PackManifest.completeEnglish() =
    language.equals("en", ignoreCase = true) && capabilities?.fullStories == true &&
        (tiers?.textures != null || indexedTextures)

internal fun PackManifest.confirmEnglish(installed: PackCapabilities?, indexValid: (String) -> Boolean): Boolean {
    val state = installed?.state ?: return false
    val packTiers = tiers ?: return false
    if (state.packId != id || state.version != version || state.coreSha256 != packTiers.core.sha256) return false
    val stories = installed.androidStoryBundles ?: return false
    val expected = capabilities?.androidStoryBundles
    if (stories <= 0 || (expected != null && stories != expected)) return false
    val legacy = packTiers.textures
    return (legacy != null && state.texturesEnabled && state.texturesSha256 == legacy.sha256) ||
        (indexedTextures && indexValid(packTiers.core.checksumsFile))
}

internal class GameSetup(
    private val context: Context,
    private val dir: File,
    private val log: (String) -> Unit,
    private val report: (PackProgress, Boolean) -> Unit,
) {
    private val pin = BuildConfig.TRACK_B_SIGNER_SHA256
    private val prefs = AppPreferences(context)
    private val storage = StorageAccessManager(context, prefs)
    private val receipts = context.getSharedPreferences("game_install", Context.MODE_PRIVATE)
    private val title = "Priconne JP + complete English"

    private fun step(index: Int, label: String): PackProgress {
        val progress = PackProgress(title, index, 11, label)
        report(progress, false)
        log(label)
        return progress
    }

    private fun downloadProgress(step: PackProgress): (Long, Long) -> Unit = { done, total ->
        report(step.copy(detailUnit = PackProgressUnit.BYTES, detailCurrent = done, detailTotal = total), false)
    }

    suspend fun run(prepatched: Boolean, original: Uri?, englishOnly: Boolean) {
        step(1, "Checking installed game and signing key")
        val before = Signature.inspect(context)
        check(before.localInstallAllowed || before == Signature.TrackBMatch) { before.guidance }
        val installed = InstalledGame.inspect(context.packageManager, null)
        check((installed == null) == (before == Signature.NotInstalled)) { "Game changed. Refresh and retry." }
        val trackB = before == Signature.TrackBMatch || prepatched
        check(!prepatched || before == Signature.NotInstalled || before == Signature.TrackBMatch) { before.guidance }
        require(!trackB || original == null)
        val mode = installed?.mode ?: StorageMode.ANDROID_MEDIA
        check(mode == prefs.mode && (!trackB || mode == StorageMode.ANDROID_MEDIA)) { "Match game storage first" }
        val expected = if (trackB) Signature.TrackBMatch else Signature.TrackAMatch
        if (englishOnly) {
            check(before == expected && installed?.mode != null) { "Install the patched game first" }
            val runtime = if (trackB) {
                val recorded = receipts.getString("version", null)
                if (recorded != null && installed.runtimeSha256 == receipts.getString("runtime", null)) {
                    recorded
                } else {
                    step(2, "Checking Track B release metadata")
                    val release = ErisGameRelease.fetch(pin)
                    check(installed.runtimeSha256 == release.runtimeSha256) {
                        "Use Install / Update All to match the Track B runtime first"
                    }
                    release.runtimeVersion
                }
            } else BuildConfig.ERIS_RUNTIME_VERSION
            english(runtime, 0)
            return
        }

        val archive = File(dir, "game.apk")
        if (trackB) step(2, "Checking Track B release metadata")
        else if (original == null) step(2, "Checking APKPure game metadata")
        val release = if (trackB) ErisGameRelease.fetch(pin) else null
        val source = ApkPureClient()
        val stock = if (!trackB && original == null) source.fetchLatestMetadata() else null
        val code = release?.code ?: stock?.code
        val version = release?.version ?: stock?.version
        val runtime = release?.runtimeSha256 ?: checkNotNull(InstalledGame.computeBundledRuntimeSha256(context)) {
            "Bundled runtime unavailable"
        }
        val bridge = release?.bridgeSha256 ?: sha(DexInjector.loadEmbeddedBridgeDex())
        val previousCode = installed?.versionCode ?: 0L
        if (code != null) check(code >= previousCode) { "A newer game is installed. Downgrade blocked." }
        if (release != null && installed != null) {
            check(release.revision >= receipts.getLong("revision", 0L)) { "Older Track B release blocked" }
        }
        val current = installed != null && installed.versionCode == code && installed.versionName == version &&
            installed.mode == mode && installed.runtimeSha256 == runtime && hasBridge(installed.sourceApkPaths, bridge)
        var targetCode = code
        if (!current) {
            val files: List<File>
            if (release != null) {
                release.download(pin, archive, downloadProgress(step(2, "Downloading pre-patched game")))
                step(3, "Verifying Track B signatures and splits")
                val splits = GameApks.verify(archive, File(dir, "signed"), release.code, release.version, pin)
                files = splits.map { it.file }
                val paths = files.map { it.absolutePath }
                check(InstalledGame.runtimeDigest(paths) == runtime && hasBridge(paths, bridge)) {
                    "Track B runtime or bridge differs from the release manifest"
                }
                step(4, "Keeping original Track B signatures")
            } else {
                check(SenbeiJniUnpacker.isAvailable) { "Local patching requires the Senbei edition of Eris" }
                if (original != null) {
                    val reading = step(2, "Reading original XAPK")
                    context.copyDocument(original, archive) { report(reading, false) }
                } else {
                    source.download(checkNotNull(stock), archive, downloadProgress(step(2, "Downloading stock Priconne JP")))
                }
                step(3, "Verifying Cygames JP signatures and splits")
                val splits = GameApks.verify(archive, File(dir, "stock"), code, version)
                targetCode = requireNotNull(splits.first().versionCode)
                check(targetCode >= previousCode) { "Older game files cannot replace the installed version" }
                val patch = step(4, "Patching and signing with your personal key")
                check(Signature.inspect(context) == before) { "Game signing key changed" }
                val keys = KeystoreManager(context)
                val key = if (before == Signature.NotInstalled) keys.material() else checkNotNull(keys.existingMaterial())
                check(Signature.classify(key.primaryCertSha256, key.primaryCertSha256, pin) == Signature.TrackAMatch) {
                    "Choose a personal signing key distinct from the game distribution keys"
                }
                val library = File(dir, "liberis.so")
                context.assets.open(PatchingService.RUNTIME).use { input ->
                    library.outputStream().use { input.copyTo(it) }
                }
                files = ErisPatchPipeline.run(ErisPatchPipeline.PatchOptions(
                    inputs = splits.map { it.file }, liberisArm64 = library,
                    outputTarget = File(dir, "result"), workDir = File(dir, "pipeline"),
                    signingMaterial = key, unpacker = SenbeiJniUnpacker,
                    enableInternalStorageMode = mode == StorageMode.INTERNAL_PROVIDER,
                    logger = { line -> log(line); report(patch.copy(detailText = line), false) },
                )).patchedSplitFiles
                check(keys.existingMaterial()?.primaryCertSha256 == key.primaryCertSha256) { "Personal key changed" }
            }
            step(5, "Confirm installation in Android")
            check(Signature.inspect(context) == before &&
                InstalledGame.inspect(context.packageManager, null)?.versionCode == installed?.versionCode) {
                "Installed game changed. Refresh and retry."
            }
            SessionPackageInstaller.install(context, files)
        }
        val game = checkNotNull(InstalledGame.inspect(context.packageManager, null))
        check(Signature.inspect(context) == expected && game.mode == mode &&
            game.versionCode == targetCode && game.runtimeSha256 == runtime && hasBridge(game.sourceApkPaths, bridge)) {
            "Could not verify installed Eris game and runtime"
        }
        if (release != null) {
            receipts.edit().putLong("revision", release.revision).putString("runtime", runtime)
                .putString("version", release.runtimeVersion).apply()
        }
        dir.deleteRecursively()
        english(release?.runtimeVersion ?: BuildConfig.ERIS_RUNTIME_VERSION, 5)
    }

    private fun english(runtime: String, offset: Int) {
        log("Setting up complete English")
        report(PackProgress(title, offset + 1, offset + 6, "Checking English pack"), true)
        check(storage.hasAccess()) { "Grant storage access and resume English setup" }
        val previous = storage.installed()?.state
        var expected: PackManifest? = null
        storage.install(AppPreferences.DEFAULT_REPO, null, emptyList(), includeTextures = true,
            runtimeVersion = runtime,
            onProgress = { p ->
                report(p.copy(title = title, stageIndex = offset + p.stageIndex,
                    stageTotal = offset + (p.stageTotal.takeIf { it > 0 } ?: 6)), true)
            },
            validateManifest = { pack ->
                check(previous == null || previous.packId == pack.id) { "Review pack replacement in Packs first" }
                check(pack.language.equals("en", ignoreCase = true)) { "Expected an English pack" }
                check(pack.completeEnglish()) {
                    "English release lacks full stories or textures"
                }
                expected = pack
            }, log = log)
        check(expected?.confirmEnglish(storage.installed(), storage::validTextureIndex) == true) {
            "Could not confirm full stories and textures"
        }
        prefs.textures = true
    }

    private fun sha(bytes: ByteArray) = MessageDigest.getInstance("SHA-256").digest(bytes)
        .joinToString("") { "%02x".format(it) }

    private fun hasBridge(paths: List<String>, expected: String) = paths.any { path ->
        ZipFile(path).use { apk ->
            apk.entries().asSequence().any { entry ->
                entry.size in 1..262144L && entry.name.matches(Regex("classes[0-9]+[.]dex")) &&
                    apk.getInputStream(entry).use { sha(it.readBytes()) == expected }
            }
        }
    }
}
