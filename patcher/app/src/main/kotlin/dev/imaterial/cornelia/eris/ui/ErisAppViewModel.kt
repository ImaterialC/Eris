package dev.imaterial.cornelia.eris.ui

import android.app.Application
import android.os.Build
import android.net.Uri
import androidx.compose.runtime.*
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import dev.imaterial.cornelia.eris.BuildConfig
import dev.imaterial.cornelia.eris.core.pack.*
import dev.imaterial.cornelia.eris.data.RuntimeConfigStore as Store
import dev.imaterial.cornelia.eris.storage.PackCapabilities
import dev.imaterial.cornelia.eris.crypto.KeystoreManager
import dev.imaterial.cornelia.eris.data.*
import dev.imaterial.cornelia.eris.installer.*
import dev.imaterial.cornelia.eris.service.PatchingService
import dev.imaterial.cornelia.eris.storage.StorageAccessManager
import dev.imaterial.cornelia.eris.unpack.SenbeiJniUnpacker
import kotlinx.coroutines.*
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

    internal class Undo(val title: String, val restore: () -> Unit)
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
    var canInstall by mutableStateOf(false)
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
    var senbei by mutableStateOf(false)
    var busy by mutableStateOf(false)
    var progress by mutableStateOf("")
    var message by mutableStateOf<String?>(null)
    var importUri by mutableStateOf<Uri?>(null)
    var exportUri by mutableStateOf<Uri?>(null)
    // Serialize resume refreshes with writes so late reads cannot roll back displayed config or pack state.
    private val configLock = Mutex()
    private val packLock = Mutex()
    private var refreshJob: Job? = null
    private val permission = Shizuku.OnRequestPermissionResultListener { _, _ -> refresh() }
    private val binder = Shizuku.OnBinderReceivedListener { refresh() }
    private val disconnected = Shizuku.OnBinderDeadListener { refresh() }

    init {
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
        refreshJob?.cancel()
        refreshJob = viewModelScope.launch {
            game = withContext(Dispatchers.IO) { InstalledGame.inspect(app.packageManager, game) }
            canInstall = Build.VERSION.SDK_INT < 26 || app.packageManager.canRequestPackageInstalls()
            shizuku = ShizukuInstaller.status()
            senbei = withContext(Dispatchers.IO) { SenbeiJniUnpacker.isAvailable }
            runtime = withContext(Dispatchers.IO) {
                runCatching { app.assets.open(PatchingService.RUNTIME).close() }.isSuccess
            }
            try {
                signer = withContext(Dispatchers.IO) { keys.material().primaryCertSha256 }
                fallback = keys.usesFallback
                signature = SignaturePreflightCheck.inspect(app, signer)
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                signature = null
                message = e.message ?: "Could not check signing key"
            }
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
            if (checkOnLaunch && !busy && !PatchingService.state.value.busy) {
                checkOnLaunch = false
                val repo = selected
                if (repo.isNotEmpty()) previewPack(repo, automatic = true)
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

    private class ConfigEdit(val updated: JsonObject, val undo: Undo? = null)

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
            }
        }
    }

    fun edit(key: String, value: JsonPrimitive) = saveConfig { ConfigEdit(Store.merge(it, key, value)) }

    fun enableStoryRequirements() = saveConfig { ConfigEdit(Store.enableStoryRequirements(it)) }

    fun resetCategory(category: Store.Category) = reset(category.title) { Store.resetCategory(it, category.keys) }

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
        if (busy) return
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
    fun toggleTextures(value: Boolean) { textures = value; prefs.textures = value }

    fun inspect(uris: List<Uri>) {
        if (uris.isNotEmpty()) attempt { PatchingService.inspect(app, uris) }
    }

    fun patch(dest: Uri? = null) = attempt {
        PatchingService.start(app, delivery, mode == StorageMode.INTERNAL_PROVIDER, libraries.toMap(), dest)
    }

    fun select(repo: String) {
        selected = repo
        prefs.selected = selected
        preview = null
    }

    fun saveRepo(original: String?, input: String, token: String) = attempt {
        val repo = input.trim().trimEnd('/')
        val url = GitHubReleaseClient.resolveManifestUrl(repo).toHttpUrl()
        require(url.isHttps && url.username.isEmpty() && url.password.isEmpty() && url.query == null && url.fragment == null) {
            "Use owner/repo or a public HTTPS URL. Enter credentials separately."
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

    fun install(local: List<Uri> = emptyList()) = work("Preparing pack") {
        // Cancel any in-flight resume refresh (e.g. returning from the SAF picker) and serialize
        // pack state updates so PackPills refreshes immediately without stale overwrites.
        refreshJob?.cancel()
        val repo = selected
        val token = tokens[repo]
        val result = packLock.withLock {
            val installedResult = withContext(Dispatchers.IO) {
                storage.install(repo, token, local) { text -> viewModelScope.launch { progress = text } }
            }
            pack = withContext(Dispatchers.IO) { storage.installed() }
            installedResult
        }
        val next = mismatchedMode?.let { "Priconne JP uses ${it.label}. Repatch to use this pack." }
            ?: "Restart Priconne to load it."
        message = "Installed ${result.packId} · ${result.version} in ${mode.label}. $next"
    }

    fun importKey(uri: Uri, password: String, alias: String, keyPass: String) = work("Importing signer") {
        withContext(Dispatchers.IO) { keys.importKey(uri, password, alias.ifBlank { null }, keyPass) }
        message = "Signing key imported"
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
        pack?.state?.texturesEnabled == false
    val missingFonts = config != null && Store.flag(config, "enable_custom_font") &&
        !riskyFonts && pack?.counts?.fonts == 0
}
