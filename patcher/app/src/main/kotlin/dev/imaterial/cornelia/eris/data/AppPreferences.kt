package dev.imaterial.cornelia.eris.data

import android.content.Context
import android.net.Uri
import android.util.AtomicFile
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
        get() = prefs.getBoolean("autoCheck", false)
        set(value) { prefs.edit().putBoolean("autoCheck", value).apply() }

    var mode: StorageMode
        get() = StorageMode.valueOf(prefs.getString("mode", null) ?: StorageMode.ANDROID_MEDIA.name)
        set(value) { prefs.edit().putString("mode", value.name).apply() }
    var tree: Uri?
        get() = prefs.getString("tree", null)?.let(Uri::parse)
        set(value) { prefs.edit().putString("tree", value?.toString()).apply() }
    var delivery: Delivery
        get() = Delivery.valueOf(prefs.getString("delivery", null) ?: Delivery.SESSION.name)
        set(value) { prefs.edit().putString("delivery", value.name).apply() }
    var textures: Boolean
        get() = prefs.getBoolean("textures", false)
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

    companion object { const val DEFAULT_REPO = "ImaterialC/PriconneRe-TL" }
}
