package dev.imaterial.cornelia.eris.service

import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.net.Uri
import android.os.Build
import androidx.core.app.NotificationCompat
import androidx.core.content.ContextCompat
import dev.imaterial.cornelia.eris.MainActivity
import dev.imaterial.cornelia.eris.R
import dev.imaterial.cornelia.eris.core.apk.Elf16KbValidator
import dev.imaterial.cornelia.eris.core.apk.InputSplitDetector
import dev.imaterial.cornelia.eris.core.apk.ZipSafeExtractor
import dev.imaterial.cornelia.eris.core.pack.PackProgress
import dev.imaterial.cornelia.eris.core.pipeline.ErisPatchPipeline
import dev.imaterial.cornelia.eris.crypto.KeystoreManager
import dev.imaterial.cornelia.eris.data.AppPreferences
import dev.imaterial.cornelia.eris.storage.StorageAccessManager
import dev.imaterial.cornelia.eris.data.Delivery
import dev.imaterial.cornelia.eris.data.StorageMode
import dev.imaterial.cornelia.eris.installer.*
import dev.imaterial.cornelia.eris.storage.copyDocument
import dev.imaterial.cornelia.eris.unpack.SenbeiJniUnpacker
import kotlinx.coroutines.*
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import java.io.File
import java.util.UUID

enum class Stage { Idle, Inspecting, Ready, Patching, Finished, Failed, TimedOut }

data class PatchJobState(
    val stage: Stage = Stage.Idle,
    val splits: List<InputSplitDetector.ApkInspection> = emptyList(),
    val log: List<String> = emptyList(),
    val share: File? = null,
    val guided: Boolean = false,
    val verifiedAll: Boolean = false,
    val repatch: Boolean = false,
    val progress: PackProgress? = null,
    val englishPending: Boolean = false,
) {
    val busy get() = stage == Stage.Inspecting || stage == Stage.Patching
    val single get() = splits.size == 1
}

class PatchingService : Service() {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.IO)
    private val work get() = File(cacheDir, "patch_work")
    private var job: Job? = null
    @Volatile private var workspace: File? = null
    private var lastId = 0
    private val notifications get() = getSystemService(NotificationManager::class.java)!!

    override fun onBind(intent: Intent?) = null

    private fun notification(text: String) = NotificationCompat.Builder(this, "patch")
        .setContentTitle("Eris · Priconne JP").setContentText(text)
        .setSmallIcon(R.drawable.star).setOngoing(true).setOnlyAlertOnce(true)
        .setProgress(0, 0, true)
        .setContentIntent(PendingIntent.getActivity(this, 0, Intent(this, MainActivity::class.java),
            PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT))
        .build()

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        if (intent == null) {
            stopSelf(startId)
            return START_NOT_STICKY
        }
        lastId = startId
        if (job?.isCompleted == false) return START_NOT_STICKY
        if (Build.VERSION.SDK_INT >= 26) notifications.createNotificationChannel(
            NotificationChannel("patch", getString(R.string.patch_channel), NotificationManager.IMPORTANCE_LOW)
        )
        val guided = intent.action == SETUP
        val inspect = intent.action == INSPECT
        val repatchInstalled = intent.action == REPATCH_INSTALLED
        val initial = when {
            guided -> "Preparing Priconne JP and English"
            inspect -> "Inspecting game files"
            repatchInstalled -> "Preparing in-place runtime repatch"
            else -> "Preparing patch"
        }
        startForeground(7, notification(initial))
        mutable.value = PatchJobState(
            stage = if (inspect) Stage.Inspecting else Stage.Patching,
            guided = guided, repatch = repatchInstalled,
            splits = if (guided || inspect || repatchInstalled) emptyList() else mutable.value.splits,
            log = listOf(initial),
        )
        job = scope.launch {
            val current = coroutineContext
            val logger: (String) -> Unit = { line ->
                current.ensureActive()
                mutable.update { it.copy(log = (it.log + line).takeLast(150)) }
                notifications.notify(7, notification(line))
            }
            var result: PatchJobState? = null
            try {
                val dir = when {
                    guided || inspect || repatchInstalled -> {
                        check(work.deleteRecursively())
                        File(work, UUID.randomUUID().toString()).apply { check(mkdirs()) }
                    }
                    else -> requireNotNull(mutable.value.splits.firstOrNull()?.file?.parentFile) { "Choose game files first" }
                }
                workspace = if (dir.name == "splits") dir.parentFile else dir
                result = when {
                    guided -> {
                        GameSetup(this@PatchingService, dir, logger) { progress, pending ->
                            current.ensureActive()
                            mutable.update { it.copy(progress = progress, englishPending = pending) }
                        }.run(intent.getBooleanExtra("prepatched", false), intent.data,
                            intent.getBooleanExtra("english", false))
                        val automatic = intent.data == null && !intent.getBooleanExtra("english", false)
                        logger(if (automatic) "Verified Eris, Priconne JP and English" else "English setup finished")
                        mutable.value.copy(stage = Stage.Finished, progress = null, englishPending = false,
                            verifiedAll = automatic)
                    }
                    inspect -> {
                        val splits = inspectInputs(intent, dir, logger)
                        logger("Ready to patch ${splits.size} APK(s)")
                        mutable.value.copy(stage = Stage.Ready, splits = splits)
                    }
                    repatchInstalled -> {
                        val share = repatchFromInstalled(intent, dir, logger)
                        logger("Completed")
                        mutable.value.copy(stage = Stage.Finished, splits = emptyList(), share = share)
                    }
                    else -> {
                        val share = patch(intent, dir, logger)
                        logger("Completed")
                        mutable.value.copy(stage = Stage.Finished, splits = emptyList(), share = share)
                    }
                }
            } catch (e: CancellationException) {
                throw e
            } catch (e: Throwable) {
                val current = mutable.value
                val pending = when {
                    current.englishPending -> "Translation Pack pending. "
                    guided && (current.progress?.stageIndex ?: 0) <= 5 -> "Priconne JP and Translation Pack pending. "
                    repatchInstalled -> "Priconne JP runtime pending. "
                    else -> ""
                }
                result = current.copy(stage = Stage.Failed, splits = emptyList(),
                    log = current.log + (pending + (e.message ?: e.javaClass.simpleName)))
            } finally {
                if (result?.stage != Stage.Ready || !current.isActive) workspace?.deleteRecursively()
                withContext(NonCancellable + Dispatchers.Main.immediate) {
                    if (current.isActive) {
                        result?.let { mutable.value = it }
                        stopForeground(STOP_FOREGROUND_REMOVE)
                        stopSelf(lastId)
                    }
                }
            }
        }
        return START_NOT_STICKY
    }

    private suspend fun inspectInputs(intent: Intent, dir: File, log: (String) -> Unit): List<InputSplitDetector.ApkInspection> {
        val current = currentCoroutineContext()
        val uris = requireNotNull(intent.getStringArrayListExtra("inputs"))
        require(uris.size in 1..64)
        val files = uris.mapIndexed { index, uri ->
            log("Reading game file ${index + 1} of ${uris.size}")
            File(dir, "input$index.apk").also { copyDocument(Uri.parse(uri), it) { current.ensureActive() } }
        }
        val apks = if (files.size == 1 && InputSplitDetector.isXapkContainer(files.single())) {
            log("Opening split archive")
            ZipSafeExtractor.extractNestedApks(files.single(), File(dir, "splits")).also { files.single().delete() }
        } else files
        require(apks.distinct().size == apks.size) { "Duplicate APK names" }
        val splits = apks.map(InputSplitDetector::inspectApk)
        require(splits.all { it.packageName == GAME }) { "Only Priconne JP is supported" }
        require(splits.count { it.hasClassesDex && it.splitName == null } == 1 && splits.any { it.hasArm64Libs }) {
            "Select one base and its arm64 split, or one merged APK"
        }
        require(splits.distinctBy { it.splitName }.size == splits.size) { "Duplicate split identifier" }
        require(splits.map { it.versionCode }.distinct().size == 1) { "Mixed game versions" }
        return splits
    }

    private fun backupPersonalKey(keys: KeystoreManager, log: (String) -> Unit) {
        val storage = StorageAccessManager(this, AppPreferences(this))
        if (!runCatching { keys.backup(storage) }.getOrDefault(false))
            log("Automatic key backup unavailable or protected. Export your key in Advanced.")
    }

    private fun defaultRuntime(dir: File): File {
        val remote = if (InstalledGame.computeBundledRuntimeSha256(this) == null)
            officialRelease(AppPreferences(this).updateChannel) else null
        return RuntimeTarget.forApp(this, remote).prepare(this, dir)
    }

    private suspend fun repatchFromInstalled(intent: Intent, dir: File, log: (String) -> Unit): File? {
        val delivery = Delivery.valueOf(requireNotNull(intent.getStringExtra("delivery")))
        check(SignaturePreflightCheck.inspect(this) == SignaturePreflightCheck.TrackAMatch) {
            "Only a game signed by your personal key can be repatched"
        }
        val key = checkNotNull(KeystoreManager(this).existingMaterial())
        val game = InstalledGame.inspect(packageManager, null)
        check(game != null && game.mode != null) {
            "Priconne JP is not patched with Eris. Patch the game from Patcher first."
        }
        if (delivery == Delivery.SESSION || delivery == Delivery.SHIZUKU) {
            check(SignaturePreflightCheck.inspect(this, key.primaryCertSha256) == SignaturePreflightCheck.TrackAMatch) {
                "Signing key mismatch with installed Priconne JP. Import your matching key first."
            }
            if (delivery == Delivery.SESSION && Build.VERSION.SDK_INT >= 26)
                check(packageManager.canRequestPackageInstalls()) { "Allow installs from Eris first" }
            if (delivery == Delivery.SHIZUKU) check(ShizukuInstaller.status() == ShizukuInstaller.Status.Ready) {
                "Grant Shizuku permission first"
            }
        }

        // Read installed /data/app/ splits directly as read-only inputs (no duplicate split copy).
        val inputApks = game.sourceApkPaths.map(::File)
        check(inputApks.isNotEmpty() && inputApks.all { it.isFile && it.canRead() }) {
            "Cannot read installed Priconne JP splits; select the game XAPK in Patcher instead."
        }
        log("Reading ${inputApks.size} installed Priconne JP split(s) in place")

        val customRuntimePath = intent.getStringExtra("runtime_file")
        val runtime = if (!customRuntimePath.isNullOrBlank()) {
            File(customRuntimePath).also {
                Elf16KbValidator.requireAarch6416Kb(it, "liberis.so")
            }
        } else {
            defaultRuntime(dir)
        }
        backupPersonalKey(KeystoreManager(this), log)

        // Preserve the installed game's active storage mode during routine runtime repatches.
        val preserveInternal = intent.getBooleanExtra("internal", game.mode == StorageMode.INTERNAL_PROVIDER)
        val export = delivery == Delivery.SAVE || delivery == Delivery.SHARE
        val out = if (export) File(dir, exportName(inputApks.size == 1)) else File(dir, "result")
        val result = ErisPatchPipeline.run(ErisPatchPipeline.PatchOptions(
            inputs = inputApks,
            liberisArm64 = runtime,
            outputTarget = out,
            workDir = File(dir, "pipeline"),
            signingMaterial = key,
            unpacker = SenbeiJniUnpacker,
            preUnpackedOverrides = emptyMap(),
            enableInternalStorageMode = preserveInternal,
            logger = log,
        ))
        val expected = dev.imaterial.cornelia.eris.core.pack.TierDownloader.sha256File(runtime)
        val share = deliver(delivery, result, out, intent, log)
        if (!export) {
            val actual = InstalledGame.inspect(packageManager, null)
            check(actual != null && actual.matchesGame(game.versionCode, game.versionName, game.mode) &&
                actual.bridgeCurrent && actual.runtimeSha256 == expected &&
                SignaturePreflightCheck.inspect(this) == SignaturePreflightCheck.TrackAMatch) {
                "Could not verify the Priconne JP runtime and bridge. Retry the update."
            }
        }
        return share
    }

    private suspend fun patch(intent: Intent, dir: File, log: (String) -> Unit): File? {
        val current = currentCoroutineContext()
        val delivery = Delivery.valueOf(requireNotNull(intent.getStringExtra("delivery")))
        val route = SignaturePreflightCheck.inspect(this)
        if (delivery == Delivery.SESSION || delivery == Delivery.SHIZUKU) {
            check(route.localInstallAllowed) { route.guidance }
            if (delivery == Delivery.SESSION && Build.VERSION.SDK_INT >= 26)
                check(packageManager.canRequestPackageInstalls()) { "Allow installs from Eris first" }
            if (delivery == Delivery.SHIZUKU) check(ShizukuInstaller.status() == ShizukuInstaller.Status.Ready) {
                "Grant Shizuku permission first"
            }
        }
        val keys = KeystoreManager(this)
        val key = if (route == SignaturePreflightCheck.TrackAMatch) checkNotNull(keys.existingMaterial()) else keys.material()
        val selected = mutable.value.splits.map { it.file }
        val overrides = mutableMapOf<String, File>()
        for (name in listOf("libil2cpp.so", "libnative.so", "liberis.so")) {
            val uri = intent.getStringExtra(name) ?: continue
            log("Reading $name")
            val file = File(dir, name)
            copyDocument(Uri.parse(uri), file) { current.ensureActive() }
            overrides[name] = file
        }
        val runtime = overrides.remove("liberis.so") ?: defaultRuntime(dir)
        Elf16KbValidator.requireAarch6416Kb(runtime, "liberis.so")
        backupPersonalKey(keys, log)
        check(overrides.size == 2 || SenbeiJniUnpacker.isAvailable) { "Choose both pre-unpacked libraries" }
        val export = delivery == Delivery.SAVE || delivery == Delivery.SHARE
        val out = if (export) File(dir, exportName(selected.size == 1)) else File(dir, "result")
        val result = ErisPatchPipeline.run(ErisPatchPipeline.PatchOptions(
            inputs = selected, liberisArm64 = runtime, outputTarget = out, workDir = File(dir, "pipeline"),
            signingMaterial = key, unpacker = SenbeiJniUnpacker, preUnpackedOverrides = overrides,
            enableInternalStorageMode = intent.getBooleanExtra("internal", false), logger = log,
        ))
        return deliver(delivery, result, out, intent, log)
    }

    private suspend fun deliver(
        delivery: Delivery,
        result: ErisPatchPipeline.PatchResult,
        out: File,
        intent: Intent,
        log: (String) -> Unit,
    ): File? {
        if (delivery == Delivery.SESSION || delivery == Delivery.SHIZUKU) {
            val route = SignaturePreflightCheck.inspect(this, result.signerCertSha256)
            check(route.localInstallAllowed) { route.guidance }
        }
        log(delivery.label)
        when (delivery) {
            Delivery.SESSION -> SessionPackageInstaller.install(this, result.patchedSplitFiles)
            Delivery.SHIZUKU -> ShizukuInstaller.install(this, result.patchedSplitFiles)
            Delivery.SAVE -> XapkExporter.save(this, out, Uri.parse(requireNotNull(intent.getStringExtra("dest"))))
            Delivery.SHARE -> {
                val exports = File(cacheDir, "exports")
                exports.deleteRecursively()
                check(exports.mkdirs())
                val file = File(exports, out.name)
                check(out.renameTo(file))
                return file
            }
        }
        return null
    }

    override fun onTimeout(startId: Int, fgsType: Int) {
        job?.cancel()
        mutable.update { it.copy(stage = Stage.TimedOut, splits = emptyList(), log = it.log + "Android timed out the patch") }
        // Never block Android's timeout callback on large trees or synchronous JNI.
        // The worker retries cleanup in finally if native code still had files open.
        workspace?.let { dir -> kotlin.concurrent.thread(name = "eris-timeout") { dir.deleteRecursively() } }
        stopForeground(STOP_FOREGROUND_REMOVE)
        stopSelf(startId)
    }

    override fun onDestroy() {
        scope.cancel()
        super.onDestroy()
    }

    companion object {
        const val RUNTIME = "runtime/arm64-v8a/liberis.so"
        private const val INSPECT = "inspect"
        private const val SETUP = "setup"
        private const val REPATCH_INSTALLED = "repatch_installed"
        private val mutable = MutableStateFlow(PatchJobState())
        val state = mutable.asStateFlow()

        internal fun consumeVerified(result: PatchJobState): Boolean =
            result.stage == Stage.Finished && result.verifiedAll &&
                mutable.compareAndSet(result, result.copy(verifiedAll = false))
        fun exportName(single: Boolean) = if (single) "Eris-Priconne.apk" else "Eris-Priconne.xapk"

        fun setup(context: Context, prepatched: Boolean, original: Uri?, englishOnly: Boolean) {
            val intent = Intent(context, PatchingService::class.java).setAction(SETUP)
                .putExtra("prepatched", prepatched).putExtra("english", englishOnly)
            if (original != null) intent.setData(original).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
            ContextCompat.startForegroundService(context, intent)
        }

        fun inspect(context: Context, inputs: List<Uri>) {
            ContextCompat.startForegroundService(context, Intent(context, PatchingService::class.java)
                .setAction(INSPECT).putStringArrayListExtra("inputs", ArrayList(inputs.map { it.toString() })))
        }

        fun start(context: Context, delivery: Delivery, internal: Boolean, libraries: Map<String, Uri>, dest: Uri?) {
            val intent = Intent(context, PatchingService::class.java)
                .putExtra("delivery", delivery.name).putExtra("internal", internal).putExtra("dest", dest?.toString())
            libraries.forEach { (name, uri) -> intent.putExtra(name, uri.toString()) }
            ContextCompat.startForegroundService(context, intent)
        }

        fun repatchInstalled(
            context: Context,
            delivery: Delivery,
            preserveInternalStorage: Boolean,
            runtimeFile: File? = null,
            dest: Uri? = null,
        ) {
            val intent = Intent(context, PatchingService::class.java)
                .setAction(REPATCH_INSTALLED)
                .putExtra("delivery", delivery.name)
                .putExtra("internal", preserveInternalStorage)
                .putExtra("dest", dest?.toString())
            if (runtimeFile != null) {
                intent.putExtra("runtime_file", runtimeFile.absolutePath)
            }
            ContextCompat.startForegroundService(context, intent)
        }
    }
}
