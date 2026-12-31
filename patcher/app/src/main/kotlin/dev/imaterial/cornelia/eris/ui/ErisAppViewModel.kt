package dev.imaterial.cornelia.eris.ui

import android.app.Application
import android.net.Uri
import android.os.Build
import androidx.compose.runtime.*
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import dev.imaterial.cornelia.eris.BuildConfig
import dev.imaterial.cornelia.eris.service.RuntimeTarget
import dev.imaterial.cornelia.eris.service.officialRelease
import dev.imaterial.cornelia.eris.core.pack.*
import dev.imaterial.cornelia.eris.core.release.ErisReleaseClient
import dev.imaterial.cornelia.eris.core.release.UpdateChannel
import dev.imaterial.cornelia.eris.crypto.KeystoreManager
import dev.imaterial.cornelia.eris.data.*
import dev.imaterial.cornelia.eris.data.RuntimeConfigStore as Store
import dev.imaterial.cornelia.eris.installer.*
import dev.imaterial.cornelia.eris.service.PatchingService
import dev.imaterial.cornelia.eris.storage.PackCapabilities
import dev.imaterial.cornelia.eris.storage.StorageAccessManager
import dev.imaterial.cornelia.eris.unpack.SenbeiJniUnpacker
import kotlinx.coroutines.*
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import okhttp3.HttpUrl.Companion.toHttpUrl
import rikka.shizuku.Shizuku

class ErisAppViewModel(private val app: Application) : AndroidViewModel(app) {
    private val prefs = AppPreferences(app)
    var appearance by mutableStateOf(prefs.appearance)
        private set
    val firstTab = if (prefs.seenAboutLanding) appearance.startTab else StartTab.ABOUT
    val introAtLaunch = appearance.showIntro
    var initialRefreshDone by mutableStateOf(false)
        private set
    var autoCheck by mutableStateOf(prefs.autoCheckPackUpdates)
        private set
    var updateChannel by mutableStateOf(prefs.updateChannel)
        private set
    private var checkOnLaunch = autoCheck
    val contributorsClient = ContributorsClient(app)
    var contributors by mutableStateOf(emptyList<Contributor>())
        private set
    var contributorsOffline by mutableStateOf(false)
        private set
    var config by mutableStateOf<JsonObject?>(null)
        private set
    var configError by mutableStateOf<String?>(null)
        private set
    var malformed by mutableStateOf<String?>(null)
        private set

    fun aboutSeen() { prefs.seenAboutLanding = true }
    fun customize(value: Appearance) {
        prefs.appearance = value
        appearance = value
    }

    internal class Undo(val title: String, val notice: String? = null, val restore: () -> Unit)
    internal var undo by mutableStateOf<Undo?>(null)
        private set

    internal fun finishUndo(action: Undo, restore: Boolean) {
        if (undo !== action) return
        undo = null
        if (restore) action.restore()
    }

    fun resetAppearance() {
        val before = appearance
        customize(Appearance())
        undo = Undo("Appearance & app") {
            if (appearance == Appearance()) customize(before)
            else message = "Appearance changed after reset. Undo cancelled."
        }
    }

    fun toggleAutoCheck(value: Boolean) { autoCheck = value; prefs.autoCheckPackUpdates = value }
    fun chooseUpdateChannel(value: UpdateChannel) {
        if (updateChannel == value) return
        updateCheckJob?.cancel()
        showSuccess = false
        checkedRelease = null
        dismissResume()
        updateChannel = value
        prefs.updateChannel = value
        updates = null
    }

    private val keys = KeystoreManager(app)
    val storage = StorageAccessManager(app, prefs)
    val libraries = mutableStateMapOf<String, Uri>()
    var libraryPicker = ""
    var mode by mutableStateOf(prefs.mode)
        private set
    internal var game by mutableStateOf<InstalledGame?>(null)
        private set
    val mismatchedMode: StorageMode? get() = game?.mode?.takeIf { it != mode }
    var delivery by mutableStateOf(prefs.delivery)
        private set
    var useReleaseBundleForBulkTextures by mutableStateOf(prefs.useReleaseBundleForBulkTextures)
        private set
    var bulkOffer by mutableStateOf<TextureSync.BulkOffer?>(null)
        private set
    private var bulkAnswer: CompletableDeferred<TextureSync.Choice>? = null
    var textures by mutableStateOf(prefs.textures)
        private set
    var repos by mutableStateOf(prefs.repositories)
        private set
    var selected by mutableStateOf(prefs.selected.takeIf { it in repos } ?: repos.firstOrNull().orEmpty())
        private set
    private val tokens = mutableMapOf<String, String>()
    var preview by mutableStateOf<PackManifest?>(null)
    private var pack by mutableStateOf<PackCapabilities?>(null)
    val installed get() = pack?.state
    private fun installAllowed() = Build.VERSION.SDK_INT < 26 || app.packageManager.canRequestPackageInstalls()
    var canInstall by mutableStateOf(installAllowed())
    var filePermission by mutableStateOf(storage.hasFilePermission())
    var wizard by mutableStateOf(!prefs.permissionWizardSkipped && !(canInstall && filePermission))
    var resolving by mutableStateOf(true)
    var conflict by mutableStateOf(false)
    var resume by mutableStateOf(prefs.pendingUpdate())
    var showSuccess by mutableStateOf(false)
    var setupError by mutableStateOf<String?>(null)
    private var backedUp: Pair<StorageMode, String>? = null
    private var checkedRelease by mutableStateOf<ErisReleaseClient.RemoteReleaseDescriptor?>(null)

    fun dismissResume() {
        resume = null
        prefs.clearUpdate()
    }

    fun closeWizard(skip: Boolean) {
        prefs.permissionWizardSkipped = skip
        wizard = false
    }

    fun needsPermissions(): Boolean {
        canInstall = installAllowed()
        filePermission = storage.hasFilePermission()
        return !(canInstall && filePermission)
    }

    private suspend fun resolveKey() {
        val restored = withContext(Dispatchers.IO) { runCatching { keys.resolve(storage) }.getOrDefault(false) }
        if (restored) message = "Signing key automatically restored from the Priconne JP folder."
        signer = withContext(Dispatchers.IO) {
            runCatching { keys.existingMaterial()?.primaryCertSha256 }.getOrNull().orEmpty()
        }
        fallback = keys.usesFallback
        val previous = signature
        signature = SignaturePreflightCheck.inspect(app, signer)
        if (signature == SignaturePreflightCheck.IncompatibleOther) {
            if (signature != previous) conflict = true
        } else if (signature != SignaturePreflightCheck.StockCygamesJp || signature != previous) {
            conflict = false
        }
        val identity = mode to signer
        if (signature == SignaturePreflightCheck.TrackAMatch && backedUp != identity && game?.mode == mode) {
            val saved = withContext(Dispatchers.IO) { runCatching { keys.backup(storage) }.getOrDefault(false) }
            if (saved) backedUp = identity
            else message = "Automatic backup unavailable. Export your signing key in Advanced."
        }
    }

    var hasStorage by mutableStateOf(false)
    var shizuku by mutableStateOf(ShizukuInstaller.status())
    var signer by mutableStateOf("")
    var fallback by mutableStateOf(false)
    var signature by mutableStateOf<SignaturePreflightCheck?>(null)
    internal val health by derivedStateOf {
        SystemHealth(game, mode, hasStorage, signature, pack, config)
    }
    var log by mutableStateOf("")
    var runtime by mutableStateOf(false)
    var bundledRuntimeSha by mutableStateOf<String?>(null)
        private set
    var senbei by mutableStateOf(false)
    var busy by mutableStateOf(false)
    var checkingUpdates by mutableStateOf(false)
        private set
    internal var updates by mutableStateOf<UnifiedUpdateSummary?>(null)
        private set
    internal var selfUpdateMismatch by mutableStateOf<AppSelfUpdater.Result.SignatureMismatch?>(null)
    internal val localRuntimeStatus by derivedStateOf {
        UpdateEvaluator.evaluateRuntime(
            game = game,
            signature = signature,
            bundledRuntimeSha = bundledRuntimeSha,
            bundledRuntimeVersion = BuildConfig.ERIS_RUNTIME_VERSION,
            appStatus = UpdateEvaluator.evaluateApp(updateChannel, checkedRelease, null,
                BuildConfig.VERSION_CODE, BuildConfig.GIT_SHA, BuildConfig.INCLUDE_SENBEI),
            release = checkedRelease,
        )
    }
    internal val updateBadge by derivedStateOf {
        val summary = updates
        if (summary != null) {
            summary.copy(runtime = localRuntimeStatus).badgeLabel
        } else if (localRuntimeStatus is RuntimeUpdateStatus.RepatchWithBundled) {
            "Repatch ready"
        } else {
            null
        }
    }
    var progress by mutableStateOf("")
    // Conflate fast file events instead of queueing a main-thread coroutine for every entry.
    private val progressEvents = MutableStateFlow<PackProgress?>(null)
    val taskProgress = progressEvents.asStateFlow()
    var message by mutableStateOf<String?>(null)
    var importUri by mutableStateOf<Uri?>(null)
    var exportUri by mutableStateOf<Uri?>(null)
    // Serialize resume refreshes with writes so late reads cannot roll back displayed config or pack state.
    private val configLock = Mutex()
    private val packLock = Mutex()
    private var refreshJob: Job? = null
    private var updateCheckJob: Job? = null
    private val permission = Shizuku.OnRequestPermissionResultListener { _, _ -> refresh() }
    private val binder = Shizuku.OnBinderReceivedListener { refresh() }
    private val disconnected = Shizuku.OnBinderDeadListener { refresh() }

    private val textureCleanup = viewModelScope.launch(Dispatchers.IO) {
        TextureSync.cleanupStaleUpdates(app.cacheDir)
    }

    init {
        viewModelScope.launch(Dispatchers.IO) {
            AppSelfUpdater.cleanupStaleUpdates(app)
            val runtimeSha = InstalledGame.computeBundledRuntimeSha256(app)
            withContext(Dispatchers.Main) { bundledRuntimeSha = runtimeSha }
        }
        viewModelScope.launch(Dispatchers.IO) {
            try {
                contributorsClient.load { people ->
                    viewModelScope.launch { contributors = people }
                }
            } catch (e: Exception) {
                withContext(Dispatchers.Main) { contributorsOffline = true }
            }
        }
        Shizuku.addRequestPermissionResultListener(permission)
        Shizuku.addBinderReceivedListener(binder)
        Shizuku.addBinderDeadListener(disconnected)
    }

    override fun onCleared() {
        Shizuku.removeRequestPermissionResultListener(permission)
        Shizuku.removeBinderReceivedListener(binder)
        Shizuku.removeBinderDeadListener(disconnected)
    }

    fun refresh() {
        showSuccess = false
        if (needsPermissions() && !prefs.permissionWizardSkipped) wizard = true
        if (PatchingService.state.value.busy || busy) return
        resolving = true
        textures = prefs.textures
        refreshJob?.cancel()
        refreshJob = viewModelScope.launch {
            game = withContext(Dispatchers.IO) { InstalledGame.inspect(app.packageManager, game) }
            shizuku = ShizukuInstaller.status()
            senbei = withContext(Dispatchers.IO) { SenbeiJniUnpacker.isAvailable }
            if (bundledRuntimeSha == null) {
                bundledRuntimeSha = withContext(Dispatchers.IO) { InstalledGame.computeBundledRuntimeSha256(app) }
            }
            runtime = bundledRuntimeSha != null || withContext(Dispatchers.IO) {
                runCatching { app.assets.open(PatchingService.RUNTIME).close() }.isSuccess
            }
            try {
                resolveKey()
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                signature = null
                message = e.message ?: "Could not check signing key"
            }
            resolving = false
            try {
                hasStorage = withContext(Dispatchers.IO) { storage.hasAccess() }
                configLock.withLock { loadConfig() }
                packLock.withLock {
                    pack = withContext(Dispatchers.IO) { storage.installed() }
                }
                log = withContext(Dispatchers.IO) { runCatching { storage.logTail() }.getOrDefault("") }
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                pack = null
                log = ""
                message = e.message ?: "Could not refresh status"
            }
            initialRefreshDone = true
            // Simple once-per-app-open silent auto-check (badge only, no modal pop-up or error snackbars).
            if (checkOnLaunch && !busy && !PatchingService.state.value.busy) {
                checkOnLaunch = false
                checkAllUpdates(automatic = true)
            }
        }
    }

    fun checkAllUpdates(automatic: Boolean = false) {
        if (checkingUpdates) return
        if (!automatic) showSuccess = false
        updateCheckJob?.cancel()
        checkingUpdates = true
        val targetChannel = updateChannel
        val repo = selected
        val token = tokens[repo]
        updateCheckJob = viewModelScope.launch {
            try {
                val currentGame = withContext(Dispatchers.IO) { InstalledGame.inspect(app.packageManager, game) }
                game = currentGame
                val currentBundledSha = bundledRuntimeSha ?: withContext(Dispatchers.IO) {
                    InstalledGame.computeBundledRuntimeSha256(app)
                }.also { bundledRuntimeSha = it }

                val (releaseResult, packResult) = withContext(Dispatchers.IO) {
                    coroutineScope {
                        val relDeferred = async {
                            runCatching { officialRelease(targetChannel) }
                        }
                        val packDeferred = async {
                            if (repo.isBlank()) null
                            else runCatching { GitHubReleaseClient().fetchLatestManifest(repo, token).manifest }
                        }
                        relDeferred.await() to packDeferred.await()
                    }
                }

                releaseResult.getOrNull()?.let { checkedRelease = it }
                val appStatus = UpdateEvaluator.evaluateApp(
                    channel = targetChannel,
                    release = releaseResult.getOrNull(),
                    error = releaseResult.exceptionOrNull(),
                    localVersionCode = BuildConfig.VERSION_CODE,
                    localGitSha = BuildConfig.GIT_SHA,
                    includeSenbei = BuildConfig.INCLUDE_SENBEI,
                )
                val runtimeStatus = UpdateEvaluator.evaluateRuntime(
                    game = currentGame,
                    signature = signature,
                    bundledRuntimeSha = currentBundledSha,
                    bundledRuntimeVersion = BuildConfig.ERIS_RUNTIME_VERSION,
                    appStatus = appStatus,
                    release = releaseResult.getOrNull(),
                )
                val packStatus = UpdateEvaluator.evaluatePack(
                    selectedRepo = repo,
                    installed = withContext(Dispatchers.IO) { storage.installed() },
                    remoteManifest = packResult?.getOrNull(),
                    error = packResult?.exceptionOrNull(),
                    texturesWanted = textures,
                    activeRuntimeVersion = (runtimeStatus as? RuntimeUpdateStatus.UpToDate)?.version
                        ?: BuildConfig.ERIS_RUNTIME_VERSION,
                )

                updates = UnifiedUpdateSummary(
                    channel = targetChannel,
                    app = appStatus,
                    runtime = runtimeStatus,
                    pack = if (selected == repo) packStatus else PackUpdateStatus.Unknown,
                    checkedAtMs = System.currentTimeMillis(),
                )
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                if (!automatic) {
                    message = e.message ?: "Update check failed"
                }
            } finally {
                checkingUpdates = false
            }
        }
    }

    internal fun startAppSelfUpdate(release: ErisReleaseClient.RemoteReleaseDescriptor) = work("Updating Eris", refreshAfter = false) {
        val result = withContext(Dispatchers.IO) {
            AppSelfUpdater.downloadAndInstall(app, release) { progressEvents.value = it }
        }
        when (result) {
            AppSelfUpdater.Result.Installed -> message = "Eris update committed."
            is AppSelfUpdater.Result.SignatureMismatch -> selfUpdateMismatch = result
        }
    }

    internal fun repatchInstalledGame(
        remoteRuntimeRelease: ErisReleaseClient.RemoteReleaseDescriptor? = null,
        dest: Uri? = null,
        oneTap: Boolean = false,
    ) {
        val gameMode = game?.mode ?: return
        if (oneTap && needsPermissions()) {
            wizard = true
            return
        }
        work("Preparing Priconne JP update", refreshAfter = false) {
            setupError = null
            try {
                val release = remoteRuntimeRelease ?: if (bundledRuntimeSha == null) {
                    withContext(Dispatchers.IO) { officialRelease(updateChannel) }
                } else null
                if (release != null) checkedRelease = release
                val file = withContext(Dispatchers.IO) {
                    val target = RuntimeTarget.forApp(app, release)
                    if (target.download == null) null else target.prepare(app, app.cacheDir) { done, total ->
                        progressEvents.value = PackProgress("Updating Priconne JP", 1, 2, "Downloading liberis.so",
                            detailCurrent = done, detailTotal = total, detailUnit = PackProgressUnit.BYTES)
                    }
                }
                PatchingService.repatchInstalled(app, if (oneTap) Delivery.SESSION else delivery,
                    gameMode == StorageMode.INTERNAL_PROVIDER, file, dest)
            } catch (e: Exception) {
                setupError = "Priconne JP runtime pending. ${e.message}"
                throw e
            }
        }
    }

    private suspend fun loadConfig() {
        try {
            val raw = if (hasStorage) withContext(Dispatchers.IO) { storage.readRuntimeConfigText() } else null
            val parsed = if (hasStorage) withContext(Dispatchers.Default) {
                try {
                    Store.parse(raw)
                } catch (_: IllegalArgumentException) {
                    null
                }
            } else null
            config = parsed
            malformed = raw.takeIf { parsed == null }
            configError = if (malformed != null) "Invalid or unsupported config.json. Edits are blocked. Repair the file or reset it." else null
        } catch (e: CancellationException) {
            throw e
        } catch (e: Exception) {
            config = null
            malformed = null
            configError = "Could not read config.json. Check access and UTF-8 encoding."
        }
    }

    var textureRules by mutableStateOf<TextureSync.ScopeInfo?>(null)
        private set

    fun loadTextureRules() = work("Reading texture scopes", refreshAfter = false) {
        textureRules = null
        configLock.withLock { loadConfig() }
        textureRules = withContext(Dispatchers.IO) { storage.textureScopes() }
    }

    fun saveTextureRules(rules: TextureSync.ScopeInfo, changes: Store.ScopeChanges?) {
        val previous = config?.get(Store.SCOPES)
        val originalMode = mode
        fun checkPack() {
            check(mode == originalMode && storage.textureScopes().pack == rules.pack) {
                "Pack or storage changed. Reload texture scopes."
            }
        }
        saveConfig { raw ->
            checkPack()
            val edit = Store.editScopes(raw, previous, changes)
            val restore = Undo("Texture scopes", "Texture scopes updated. Restart game to apply.") {
                saveConfig { latest ->
                    checkPack()
                    ConfigEdit(edit.undo(latest), restart = true)
                }
            }
            ConfigEdit(edit.updated, restore)
        }
    }

    private class ConfigEdit(val updated: JsonObject, val undo: Undo? = null, val restart: Boolean = false)

    private fun saveConfig(transform: (String?) -> ConfigEdit) {
        if (config == null || !hasStorage || busy) {
            message = "Settings unavailable. Check storage and try again."
            return
        }
        work("Saving config.json", refreshAfter = false) {
            configLock.withLock {
                val edit = withContext(Dispatchers.IO) {
                    val raw = storage.readRuntimeConfigText()
                    val change = transform(raw)
                    storage.writeRuntimeConfigAtomic(change.updated.toString(), expected = raw)
                    change
                }
                config = edit.updated
                edit.undo?.let { undo = it }
                if (edit.restart) message = "Texture scopes restored. Restart game to apply."
            }
        }
    }

    fun edit(key: String, value: JsonPrimitive) = saveConfig { ConfigEdit(Store.merge(it, key, value)) }

    fun enableStoryRequirements() = saveConfig { ConfigEdit(Store.enableStoryRequirements(it)) }

    fun resetCategory(category: Store.Category) = reset(category.title) { Store.resetCategory(it, category.keys) }

    fun editMonster(key: String, value: JsonPrimitive) = saveConfig { ConfigEdit(Store.mergeMonster(it, key, value)) }
    fun editSwitch(id: String, value: Boolean) = saveConfig { ConfigEdit(Store.mergeSwitch(it, id, value)) }
    fun resetSwitch(id: String, label: String) = reset(label) { Store.resetModule(it, id) }
    fun resetRemote() = reset("Remote textures") { Store.resetCategory(it, setOf(Store.REMOTE)) }

    fun preferReleaseBundle(value: Boolean) {
        prefs.useReleaseBundleForBulkTextures = value
        useReleaseBundleForBulkTextures = value
    }

    fun chooseTextureDownload(choice: TextureSync.Choice) {
        bulkAnswer?.complete(choice)
    }

    private suspend fun askTextureDownload(offer: TextureSync.BulkOffer) = withContext(Dispatchers.Main) {
        val answer = CompletableDeferred<TextureSync.Choice>()
        bulkAnswer = answer
        bulkOffer = offer
        try {
            answer.await()
        } finally {
            bulkOffer = null
            bulkAnswer = null
        }
    }

    fun syncTextures(all: Boolean) = work(if (all) "Download all textures offline" else "Sync UI Atlases") {
        textureCleanup.join()
        val count = packLock.withLock {
            withContext(Dispatchers.IO) {
                storage.syncTextures(all, ::askTextureDownload) { progressEvents.value = it }
            }
        } ?: return@work
        message = when {
            count > 0 -> "Downloaded $count files. Restart the game to refresh textures."
            all -> "All textures are already cached offline."
            else -> "UI atlases are up to date."
        }
    }

    fun resetMonsterModule() = reset("Monster Details") { Store.resetModule(it, Store.MONSTER) }

    fun resetStoryModule() = reset("Story Instant & Auto") { Store.resetModule(it, Store.STORY) }

    private fun reset(title: String, transform: (String?) -> Store.Reset) {
        val originalMode = mode
        saveConfig { raw ->
            val reset = transform(raw)
            check(raw != null && reset.updated != reset.previousJson) { "Settings changed. Review them again." }
            ConfigEdit(reset.updated, Undo(title) {
                if (mode != originalMode) message = "Storage changed. Undo cancelled."
                else saveConfig { ConfigEdit(reset.undo(it)) }
            })
        }
    }

    fun resetConfig(confirmed: String) = work("Resetting config.json", refreshAfter = false) {
        configLock.withLock {
            check(malformed == confirmed) { "Config changed. Review it again." }
            withContext(Dispatchers.IO) {
                storage.writeRuntimeConfigAtomic(Store.defaults.toString(), confirmed)
            }
            config = Store.defaults
            malformed = null
            configError = null
            undo = null
        }
    }

    fun attempt(action: () -> Unit) {
        try { action() } catch (e: Exception) { message = e.message ?: "Action unavailable" }
    }

    private fun work(label: String, refreshAfter: Boolean = true, block: suspend () -> Unit) {
        if (busy || PatchingService.state.value.busy) return
        showSuccess = false
        busy = true
        progress = label
        viewModelScope.launch {
            var completed = false
            try {
                block()
                completed = true
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                message = e.message ?: e.javaClass.simpleName
            } finally {
                progressEvents.value = null
                busy = false
                progress = ""
                if (refreshAfter || !completed) refresh()
            }
        }
    }

    fun grant(uri: Uri) = attempt { storage.grant(uri); refresh() }

    fun setInternal(enable: Boolean) {
        if (busy) return
        mode = if (enable) StorageMode.INTERNAL_PROVIDER else StorageMode.ANDROID_MEDIA
        prefs.mode = mode
        hasStorage = false
        pack = null
        config = null
        malformed = null
        configError = null
        log = ""
        refresh()
    }

    fun chooseDelivery(value: Delivery) { delivery = value; prefs.delivery = value }
    fun toggleTextures(value: Boolean) {
        if (textures == value) return
        textures = value
        prefs.textures = value
        updates = updates?.copy(pack = PackUpdateStatus.Unknown)
    }

    fun inspect(uris: List<Uri>) {
        if (uris.isNotEmpty()) attempt { PatchingService.inspect(app, uris) }
    }

    fun setup(prepatched: Boolean, original: Uri?, englishOnly: Boolean) {
        val automatic = original == null && !englishOnly
        if (automatic && needsPermissions()) {
            wizard = true
            return
        }
        work("Checking permissions and signing key", refreshAfter = false) {
            refreshJob?.cancel()
            resolving = false
            updateCheckJob?.cancel()
            updates = null
            setupError = null
            dismissResume()
            if (automatic) {
                resolveKey()
                val route = signature
                if (route?.localInstallAllowed != true && route != SignaturePreflightCheck.TrackBMatch) {
                    conflict = true
                    return@work
                }
                if (!withContext(Dispatchers.IO) { storage.hasAccess() }) {
                    setupError = "Grant access to the Priconne JP folder. Eris, game and English updates pending."
                    return@work
                }
                progress = "Checking Eris for updates"
                try {
                    val release = withContext(Dispatchers.IO) { officialRelease(updateChannel) }
                    checkedRelease = release
                    val status = UpdateEvaluator.evaluateApp(updateChannel, release, null,
                        BuildConfig.VERSION_CODE, BuildConfig.GIT_SHA, BuildConfig.INCLUDE_SENBEI)
                    if (status is AppUpdateStatus.UpdateAvailable) {
                        val result = withContext(Dispatchers.IO) {
                            AppSelfUpdater.downloadAndInstall(app, release, beforeCommit = { session ->
                                prefs.markUpdate(session, release.manifest.app.versionCode, release.manifest.commitSha,
                                    release.manifest.channel, prepatched)
                            }) { progressEvents.value = it }
                        }
                        when (result) {
                            AppSelfUpdater.Result.Installed ->
                                message = "Reopen Eris to continue updating Priconne JP and English."
                            is AppSelfUpdater.Result.SignatureMismatch -> {
                                prefs.clearUpdate()
                                selfUpdateMismatch = result
                                setupError = "Eris update blocked by a different signature. Game and English pending."
                            }
                        }
                        return@work
                    }
                    check(status is AppUpdateStatus.UpToDate || status is AppUpdateStatus.InstalledNewerThanChannel)
                } catch (e: Exception) {
                    prefs.clearUpdate()
                    setupError = "Eris update incomplete. ${e.message} Priconne JP and English pending."
                    throw e
                }
            }
            PatchingService.setup(app, prepatched, original, englishOnly)
        }
    }

    fun patch(dest: Uri? = null) = attempt {
        PatchingService.start(app, delivery, mode == StorageMode.INTERNAL_PROVIDER, libraries.toMap(), dest)
    }

    fun select(repo: String) {
        if (selected != repo) updates = updates?.copy(pack = PackUpdateStatus.Unknown)
        selected = repo
        prefs.selected = selected
        preview = null
    }

    fun saveRepo(original: String?, input: String, token: String) = attempt {
        val repo = input.trim().trimEnd('/')
        val url = GitHubReleaseClient.resolveManifestUrl(repo).toHttpUrl()
        require(url.isHttps && url.username.isEmpty() && url.password.isEmpty() && url.query == null && url.fragment == null) {
            "Use owner/repo, owner/repo@tag, or a public HTTPS URL. Enter credentials separately."
        }
        require(repo == original || repo !in repos) { "Repository already listed" }
        val next = if (original == null) repos + repo else repos.map { if (it == original) repo else it }
        prefs.repositories = next
        repos = next
        if (original != null) tokens.remove(original)
        if (token.isNotBlank()) tokens[repo] = token.trim()
        select(repo)
    }

    fun removeRepo() = attempt {
        prefs.repositories = repos - selected
        tokens.remove(selected)
        repos = repos - selected
        select(repos.firstOrNull().orEmpty())
    }

    fun previewPack(repo: String = selected, automatic: Boolean = false) = work("Checking release", refreshAfter = false) {
        select(repo)
        val token = tokens[repo]
        val latest = withContext(Dispatchers.IO) { GitHubReleaseClient().fetchLatestManifest(repo, token).manifest }
        if (!automatic || installed?.packId != latest.id || installed?.version != latest.version) preview = latest
    }

    private class ReviewRequired(val manifest: PackManifest) : Exception()

    val packAction: String
        get() {
            val action = if (installed == null) "Install" else "Update"
            return when {
                !textures -> "$action core pack"
                selected == AppPreferences.DEFAULT_REPO -> "$action full pack"
                else -> "$action pack"
            }
        }

    fun install(local: List<Uri> = emptyList(), reviewed: PackManifest? = null) = work("Preparing pack") {
        // Cancel any in-flight resume refresh (e.g. returning from the SAF picker) and serialize
        // pack state updates so PackPills refreshes immediately without stale overwrites.
        refreshJob?.cancel()
        val repo = selected
        val token = tokens[repo]
        var latest: PackManifest? = null
        val result = try {
            packLock.withLock {
                val previous = pack
                val mismatch = mismatchedMode != null
                val include = textures
                val expectFull = include && repo == AppPreferences.DEFAULT_REPO

                // Validate the actual download. A rolling release can change after preview.
                fun checkManifest(manifest: PackManifest) {
                    latest = manifest
                    if (manifest == reviewed) return
                    val replacesPack = previous != null && previous.state.packId != manifest.id
                    val missingStories = (expectFull || (previous?.androidStoryBundles ?: 0) > 0) &&
                        manifest.capabilities?.fullStories != true
                    val missingTextures = (expectFull || previous?.state?.texturesEnabled == true) &&
                        manifest.capabilities?.scopedTextures != true && manifest.counts.texturesIndex == 0 && (!include || manifest.tiers?.textures == null)
                    val incompatible = !PackManifestParser.isRuntimeVersionCompatible(
                        BuildConfig.ERIS_RUNTIME_VERSION, manifest.minRuntimeVersion)
                    if (reviewed != null || mismatch || replacesPack || missingStories || missingTextures || incompatible) {
                        throw ReviewRequired(manifest)
                    }
                }

                val installedResult = withContext(Dispatchers.IO) {
                    storage.install(repo, token, local,
                        onProgress = { progressEvents.value = it },
                        validateManifest = ::checkManifest,
                        log = { android.util.Log.i("ErisPack", it) },
                    )
                }
                pack = withContext(Dispatchers.IO) { storage.installed() }
                installedResult
            }
        } catch (review: ReviewRequired) {
            preview = review.manifest
            return@work
        }
        updates?.let { current ->
            updates = current.copy(
                pack = UpdateEvaluator.evaluatePack(
                    selectedRepo = repo,
                    installed = pack,
                    remoteManifest = latest,
                    error = null,
                    texturesWanted = textures,
                    activeRuntimeVersion = BuildConfig.ERIS_RUNTIME_VERSION,
                )
            )
        }
        val next = mismatchedMode?.let { "Priconne JP uses ${it.label}. Repatch to use this pack." }
            ?: "Restart Priconne to load it."
        message = "Installed ${result.packId} · ${result.version} in ${mode.label}. $next"
    }

    fun importKey(uri: Uri, password: String, alias: String, keyPass: String) = work("Importing signer") {
        val saved = withContext(Dispatchers.IO) {
            keys.importKey(uri, password, alias.ifBlank { null }, keyPass)
            runCatching { keys.backup(storage) }.getOrDefault(false)
        }
        message = if (saved) "Signing key imported and backed up."
            else "Key imported. Automatic backup unavailable or protected. Keep your original file."
    }

    fun exportKey(uri: Uri, password: String) = work("Saving backup") {
        withContext(Dispatchers.IO) { keys.export(uri, password) }
        message = "Backup saved. Keep your password somewhere safe."
    }

    fun regenerate() = work("Generating signer") {
        withContext(Dispatchers.IO) { keys.regenerate() }
        message = "New signer ready"
    }
}

internal class SystemHealth(
    val game: InstalledGame?,
    val mode: StorageMode,
    val access: Boolean,
    val signature: SignaturePreflightCheck?,
    val pack: PackCapabilities?,
    config: JsonObject?
) {
    val patched = game?.mode != null
    val storageMatches = game?.mode == mode
    val packReady = pack?.counts != null
    val ready = patched && storageMatches && access && packReady && config != null
    val newerRuntime = pack?.requiredRuntime?.takeUnless {
        PackManifestParser.isRuntimeVersionCompatible(BuildConfig.ERIS_RUNTIME_VERSION, it)
    }
    val missingParents = Store.storyRequirements.filterKeys { config != null && !Store.flag(config, it) }.values
    val canSwap = missingParents.isEmpty() && (pack?.androidStoryBundles ?: 0) > 0
    val swapRequested = config != null && Store.flag(config, "enable_story_bundle_swap")
    val riskyFonts = config != null && Store.flag(config, "allow_legacy_font_bundles")
    val missingTextures = config != null && Store.flag(config, "enable_texture_replacement") &&
        pack?.state?.texturesEnabled == false && (pack.counts?.texturesIndex ?: 0) == 0
    val missingFonts = config != null && Store.flag(config, "enable_custom_font") &&
        !riskyFonts && pack?.counts?.fonts == 0
}
