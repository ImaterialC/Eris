package dev.imaterial.cornelia.eris.data

import android.content.Context
import android.net.Uri
import android.util.AtomicFile
import dev.imaterial.cornelia.eris.BuildConfig
import dev.imaterial.cornelia.eris.core.release.UpdateChannel
import kotlinx.serialization.json.Json
import java.io.File

enum class ThemeMode { DARK, LIGHT, SYSTEM }
enum class AppOrientation { PORTRAIT, AUTO }
enum class StartTab { HOME, ABOUT }
enum class StorageMode(val label: String) {
    ANDROID_MEDIA("Android/media"), INTERNAL_PROVIDER("Internal storage")
}
enum class Delivery(val label: String) {
    SESSION("Android installer"), SHIZUKU("Shizuku"), SAVE("Save to file"), SHARE("Share")
}

data class Appearance(
    val orientation: AppOrientation = AppOrientation.PORTRAIT,
    val themeMode: ThemeMode = ThemeMode.DARK,
    val dynamic: Boolean = false,
    val showIntro: Boolean = true,
    val startTab: StartTab = StartTab.HOME
)

class AppPreferences(context: Context) {
    private val prefs = context.getSharedPreferences("eris", Context.MODE_PRIVATE)
    private val repos = AtomicFile(File(context.filesDir, "pack_repos.json"))

    init {
        migrateLegacyDefaultRepo()
    }

    var permissionWizardSkipped: Boolean
        get() = prefs.getBoolean("permissionWizardSkipped", false)
        set(value) { prefs.edit().putBoolean("permissionWizardSkipped", value).apply() }

    internal fun markUpdate(session: Int, code: Int, commit: String, channel: String, prepatched: Boolean) {
        check(prefs.edit().putLong("pendingUpdateAllAtMs", System.currentTimeMillis())
            .putInt("pendingSession", session).putInt("pendingCode", code)
            .putString("pendingCommit", commit).putString("pendingChannel", channel)
            .putBoolean("pendingPrepatched", prepatched).commit()) { "Cannot save update progress" }
    }

    internal fun clearUpdate(session: Int? = null) {
        if (session == null || prefs.getInt("pendingSession", -1) == session)
            prefs.edit().remove("pendingUpdateAllAtMs").remove("pendingSession").remove("pendingCode")
                .remove("pendingCommit").remove("pendingChannel").remove("pendingPrepatched").commit()
    }

    internal fun pendingUpdate(): Boolean? {
        val at = prefs.getLong("pendingUpdateAllAtMs", 0)
        if (at == 0L) return null
        if (resumeMatches(at, System.currentTimeMillis(), prefs.getInt("pendingCode", -1),
                prefs.getString("pendingCommit", null), prefs.getString("pendingChannel", null),
                BuildConfig.VERSION_CODE, BuildConfig.GIT_SHA, updateChannel.id))
            return prefs.getBoolean("pendingPrepatched", false)
        clearUpdate()
        return null
    }

    private fun migrateLegacyDefaultRepo() {
        if (prefs.getBoolean(KEY_MIGRATED_DEFAULT_REPO, false)) return
        val selectedRepo = prefs.getString("selected", null)
        if (selectedRepo == null || selectedRepo in LEGACY_DEFAULT_REPOS) {
            val stored = if (repos.baseFile.exists()) {
                runCatching {
                    repos.openRead().bufferedReader().use { Json.decodeFromString<List<String>>(it.readText()) }
                }.getOrElse { return }
            } else null
            val onlyRepo = stored?.singleOrNull()
            if (stored == null || onlyRepo == DEFAULT_REPO || onlyRepo in LEGACY_DEFAULT_REPOS) {
                if (onlyRepo in LEGACY_DEFAULT_REPOS) repositories = listOf(DEFAULT_REPO)
                if (selectedRepo != null) selected = DEFAULT_REPO
            }
        }
        prefs.edit().putBoolean(KEY_MIGRATED_DEFAULT_REPO, true).apply()
    }

    var appearance: Appearance
        get() = Appearance(
            if (prefs.getBoolean("autoOrientation", false)) AppOrientation.AUTO else AppOrientation.PORTRAIT,
            ThemeMode.valueOf(prefs.getString("theme", null) ?: ThemeMode.DARK.name),
            prefs.getBoolean("dynamic", false),
            prefs.getBoolean("splash", true),
            StartTab.valueOf(prefs.getString("startTab", null) ?: StartTab.HOME.name)
        )
        set(value) {
            prefs.edit()
                .putBoolean("autoOrientation", value.orientation == AppOrientation.AUTO)
                .putString("theme", value.themeMode.name)
                .putBoolean("dynamic", value.dynamic)
                .putBoolean("splash", value.showIntro)
                .putString("startTab", value.startTab.name)
                .apply()
        }

    var seenAboutLanding: Boolean
        get() = prefs.getBoolean("seenAboutLanding", false)
        set(value) { prefs.edit().putBoolean("seenAboutLanding", value).apply() }
    var autoCheckPackUpdates: Boolean
        get() = prefs.getBoolean("autoCheck", true)
        set(value) { prefs.edit().putBoolean("autoCheck", value).apply() }

    var updateChannel: UpdateChannel
        get() = UpdateChannel.fromIdOrNull(prefs.getString("updateChannel", null)) ?: defaultChannel()
        set(value) { prefs.edit().putString("updateChannel", value.id).apply() }

    var mode: StorageMode
        get() = StorageMode.valueOf(prefs.getString("mode", null) ?: StorageMode.ANDROID_MEDIA.name)
        set(value) { prefs.edit().putString("mode", value.name).apply() }
    var tree: Uri?
        get() = prefs.getString("tree", null)?.let(Uri::parse)
        set(value) { prefs.edit().putString("tree", value?.toString()).apply() }
    var delivery: Delivery
        get() = Delivery.valueOf(prefs.getString("delivery", null) ?: Delivery.SESSION.name)
        set(value) { prefs.edit().putString("delivery", value.name).apply() }
    var useReleaseBundleForBulkTextures: Boolean
        get() = prefs.getBoolean("useReleaseBundleForBulkTextures", true)
        set(value) { prefs.edit().putBoolean("useReleaseBundleForBulkTextures", value).apply() }
    var textures: Boolean
        get() = prefs.getBoolean("textures", true)
        set(value) { prefs.edit().putBoolean("textures", value).apply() }
    var selected: String
        get() = prefs.getString("selected", null) ?: DEFAULT_REPO
        set(value) { prefs.edit().putString("selected", value).apply() }

    var repositories: List<String>
        get() = runCatching {
            repos.openRead().bufferedReader().use { Json.decodeFromString<List<String>>(it.readText()) }
        }.getOrDefault(listOf(DEFAULT_REPO))
        set(value) {
            val stream = repos.startWrite()
            try {
                stream.write(Json.encodeToString(value).toByteArray())
                repos.finishWrite(stream)
            } catch (e: Throwable) {
                repos.failWrite(stream)
                throw e
            }
        }

    companion object {
        const val DEFAULT_REPO = "ImaterialC/Eris-Release@pack-en-latest"
        private val LEGACY_DEFAULT_REPOS = setOf("ImaterialC/PriconneRe-TL", "ImaterialC/Eris@pack-en-latest")
        private const val KEY_MIGRATED_DEFAULT_REPO = "migratedPublicPackRepo"

        fun defaultChannel(): UpdateChannel =
            if (BuildConfig.APP_CHANNEL.equals("nightly", ignoreCase = true)) {
                UpdateChannel.NIGHTLY
            } else {
                UpdateChannel.STABLE
            }
    }
}

internal fun resumeMatches(at: Long, now: Long, code: Int, commit: String?, channel: String?,
    installed: Int, git: String, active: String): Boolean =
    at > 0 && now >= at && now - at <= 15 * 60_000L && code == installed &&
        commit.equals(git, true) && channel == active
