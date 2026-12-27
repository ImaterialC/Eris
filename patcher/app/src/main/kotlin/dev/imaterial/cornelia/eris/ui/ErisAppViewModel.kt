package dev.imaterial.cornelia.eris.ui

import android.app.Application
import android.os.Build
import android.net.Uri
import androidx.compose.runtime.*
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import dev.imaterial.cornelia.eris.core.pack.*
import dev.imaterial.cornelia.eris.crypto.KeystoreManager
import dev.imaterial.cornelia.eris.data.*
import dev.imaterial.cornelia.eris.installer.*
import dev.imaterial.cornelia.eris.service.PatchingService
import dev.imaterial.cornelia.eris.storage.StorageAccessManager
import dev.imaterial.cornelia.eris.unpack.SenbeiJniUnpacker
import kotlinx.coroutines.*
import okhttp3.HttpUrl.Companion.toHttpUrl
import rikka.shizuku.Shizuku

class ErisAppViewModel(private val app: Application) : AndroidViewModel(app) {
    private val prefs = AppPreferences(app)
    private val keys = KeystoreManager(app)
    val storage = StorageAccessManager(app, prefs)
    val libraries = mutableStateMapOf<String, Uri>()
    var libraryPicker = ""
    var mode by mutableStateOf(prefs.mode)
        private set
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
    var installed by mutableStateOf<InstalledPackState?>(null)
    var canInstall by mutableStateOf(false)
    var hasStorage by mutableStateOf(false)
    var shizuku by mutableStateOf(ShizukuInstaller.status())
    var signer by mutableStateOf("")
    var fallback by mutableStateOf(false)
    var signature by mutableStateOf<SignaturePreflightCheck?>(null)
    var log by mutableStateOf("")
    var runtime by mutableStateOf(false)
    var senbei by mutableStateOf(false)
    var busy by mutableStateOf(false)
    var progress by mutableStateOf("")
    var message by mutableStateOf<String?>(null)
    var importUri by mutableStateOf<Uri?>(null)
    var exportUri by mutableStateOf<Uri?>(null)
    private var refreshJob: Job? = null
    private val permission = Shizuku.OnRequestPermissionResultListener { _, _ -> refresh() }
    private val binder = Shizuku.OnBinderReceivedListener { refresh() }
    private val disconnected = Shizuku.OnBinderDeadListener { refresh() }

    init {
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
                hasStorage = withContext(Dispatchers.IO) { storage.hasAccess() }
                installed = withContext(Dispatchers.IO) { storage.installed() }
                log = withContext(Dispatchers.IO) { storage.logTail() }
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                message = e.message ?: "Could not refresh status"
            }
        }
    }

    fun attempt(action: () -> Unit) {
        try { action() } catch (e: Exception) { message = e.message ?: "Action unavailable" }
    }

    private fun work(label: String, block: suspend () -> Unit) {
        if (busy) return
        busy = true
        progress = label
        viewModelScope.launch {
            try {
                block()
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                message = e.message ?: e.javaClass.simpleName
            } finally {
                busy = false
                progress = ""
                refresh()
            }
        }
    }

    fun grant(uri: Uri) = attempt { storage.grant(uri); refresh() }

    fun setInternal(enable: Boolean) {
        mode = if (enable) StorageMode.INTERNAL_PROVIDER else StorageMode.ANDROID_MEDIA
        prefs.mode = mode
        hasStorage = false
        installed = null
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

    fun previewPack(repo: String = selected) = work("Checking release") {
        select(repo)
        val token = tokens[repo]
        preview = withContext(Dispatchers.IO) { GitHubReleaseClient().fetchLatestManifest(repo, token).manifest }
    }

    fun install(local: List<Uri> = emptyList()) = work("Preparing pack") {
        val repo = selected
        val token = tokens[repo]
        val result = withContext(Dispatchers.IO) {
            storage.install(repo, token, local) { text -> viewModelScope.launch { progress = text } }
        }
        message = "Installed ${result.packId} · ${result.version}. Restart Priconne to load it."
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
