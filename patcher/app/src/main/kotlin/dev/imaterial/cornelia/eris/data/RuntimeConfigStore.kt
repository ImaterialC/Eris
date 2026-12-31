package dev.imaterial.cornelia.eris.data

import kotlinx.serialization.json.*

/** Unedited values retain their original JSON types. */
object RuntimeConfigStore {
    const val SCOPES = "texture_scope_overrides"

    data class ScopeChanges(val add: Set<String> = emptySet(), val remove: Set<String> = emptySet()) {
        init {
            require(add.size <= 256 && remove.size <= 256 && add.intersect(remove).isEmpty())
            require((add + remove).all { RuntimeConfigStore.validScopeName(it) })
        }

        fun change(name: String, state: Boolean?) = ScopeChanges(
            if (state == true) add + name else add - name,
            if (state == false) remove + name else remove - name
        )
    }

    fun validScopeName(name: String) = name.isNotEmpty() && name.trim(' ') == name &&
        name !in setOf(".", "..") && name.encodeToByteArray().size <= 256 &&
        name.none { it.code < 32 || it.code == 127 || it in "/\\:*?[];" }

    fun scopeChanges(root: JsonObject): ScopeChanges {
        val block = root[SCOPES]?.jsonObject ?: return ScopeChanges()
        fun read(key: String): Set<String> {
            val items = block.getValue(key).jsonArray.map {
                require(it.jsonPrimitive.isString)
                it.jsonPrimitive.content
            }
            return items.toSet().also { require(it.size == items.size) }
        }
        return ScopeChanges(read("add"), read("remove"))
    }

    class ScopeEdit(private val prior: JsonElement?, val updated: JsonObject) {
        fun undo(raw: String?): JsonObject {
            val root = parse(requireNotNull(raw))
            check(root[SCOPES] == updated[SCOPES]) { "Texture settings changed. Undo cancelled." }
            return JsonObject(if (prior == null) root - SCOPES else root + (SCOPES to prior))
        }
    }

    fun editScopes(raw: String?, expected: JsonElement?, changes: ScopeChanges?): ScopeEdit {
        val root = parse(raw)
        check(root[SCOPES] == expected) { "Texture settings changed. Reload settings." }
        if (changes == null) return ScopeEdit(expected, JsonObject(root - SCOPES))
        scopeChanges(root)
        val block = buildJsonObject {
            expected?.jsonObject?.forEach { (key, value) -> put(key, value) }
            put("add", JsonArray(changes.add.sorted().map { JsonPrimitive(it) }))
            put("remove", JsonArray(changes.remove.sorted().map { JsonPrimitive(it) }))
        }
        return ScopeEdit(expected, JsonObject(root + (SCOPES to block)))
    }

    const val SKILL = "mod_skill_detail"
    const val REGEX = "mod_ui_regex"
    const val ALIAS = "mod_unit_search_alias"
    const val REMOTE = "enable_remote_textures"
    const val MONSTER = "mod_monster_detail"
    const val BULLET = "shadow_bullet_symbol"
    const val DEFAULT_BULLET = "►"
    const val STORY = "mod_story_instant_auto"
    const val MIN = "auto_min_wait_ms"
    const val MAX = "auto_max_wait_ms"
    data class Timing(val key: String, val label: String, val default: Int, val range: IntRange)
    val timings = listOf(
        Timing("auto_base_wait_ms", "Base wait", 450, 0..5000),
        Timing("auto_ms_per_char", "Per visible character", 40, 10..200),
        Timing(MIN, "Minimum wait", 1000, 200..10000),
        Timing(MAX, "Maximum wait", 12000, 1000..60000),
        Timing("auto_post_voice_pad_ms", "After voice", 300, 0..5000),
        Timing("auto_voice_timeout_ms", "Voice watchdog", 60000, 5000..180000)
    )
    val levels = listOf("debug", "info", "warn", "error")
    private val storyDefaults = buildJsonObject {
        put("enabled", false)
        put("instant_text_reveal", true)
        timings.forEach { put(it.key, it.default) }
    }
    val defaults = buildJsonObject {
        put("fps_unlock", true)
        put("target_fps", 60)
        put("enable_ui_translation", true)
        put("enable_master_translation", true)
        put("enable_story_translation", true)
        put("enable_story_bundle_swap", true)
        put("enable_texture_replacement", true)
        put(REMOTE, true)
        put("enable_custom_font", true)
        put("enable_text_settings", true)
        put("enable_bundle_redirection", true)
        put("dump_missing_strings", false)
        put("allow_legacy_font_bundles", false)
        put("log_level", "info")
        putJsonObject("modules") {
            put(STORY, storyDefaults)
            putJsonObject(SKILL) { put("enabled", true) }
            putJsonObject(REGEX) { put("enabled", true) }
            putJsonObject(ALIAS) { put("enabled", true) }
            putJsonObject(MONSTER) {
                put("enabled", true)
                put(BULLET, DEFAULT_BULLET)
            }
        }
    }

    enum class Category(val title: String, vararg fields: String) {
        BASIC("Basic settings", "enable_ui_translation", "enable_master_translation", "enable_story_translation",
            "enable_texture_replacement", "enable_custom_font", "enable_text_settings"),
        GRAPHICS("Graphics", "fps_unlock", "target_fps"),
        DEBUG("Debug & runtime", "enable_story_bundle_swap", "enable_bundle_redirection",
            "dump_missing_strings", "allow_legacy_font_bundles", "log_level");

        val keys = fields.toSet()
    }

    val storyRequirements = mapOf(
        "enable_story_translation" to "Story translation",
        "enable_bundle_redirection" to "Bundle redirection"
    )

    fun enableStoryRequirements(text: String?): JsonObject {
        val root = parse(text)
        val missing = storyRequirements.keys.filterNot { flag(root, it) }
        return JsonObject(root + missing.associateWith { JsonPrimitive(true) })
    }

    private fun categoryDefaults(keys: Collection<String>): Map<String, JsonElement> {
        require(keys.isNotEmpty() && "modules" !in keys && defaults.keys.containsAll(keys))
        return keys.associateWith { defaults.getValue(it) }
    }

    private fun moduleDefaults(moduleId: String) =
        defaults.getValue("modules").jsonObject.getValue(moduleId).jsonObject

    private fun JsonObject.fields(moduleId: String?): Map<String, JsonElement> =
        if (moduleId == null) this else get("modules")?.jsonObject?.get(moduleId)?.jsonObject.orEmpty()

    private fun JsonObject.replaceFields(moduleId: String?, fields: Map<String, JsonElement>): JsonObject {
        if (moduleId == null) return JsonObject(fields)
        val modules = get("modules")?.jsonObject.orEmpty() + (moduleId to JsonObject(fields))
        return JsonObject(this + ("modules" to JsonObject(modules)))
    }

    fun isCategoryCustomized(root: JsonObject, keys: Collection<String>) =
        categoryDefaults(keys).any { (key, default) -> key in root && root[key] != default }

    fun isModuleCustomized(root: JsonObject, moduleId: String): Boolean {
        val current = root.fields(moduleId)
        return moduleDefaults(moduleId).any { (key, default) -> key in current && current[key] != default }
    }

    class Reset internal constructor(
        val previousJson: JsonObject,
        private val owned: Map<String, JsonElement>,
        private val moduleId: String? = null
    ) {
        private val prior = previousJson.fields(moduleId).filterKeys { it in owned }
        val updated = if (prior.any { (key, value) -> value != owned[key] })
            previousJson.replaceFields(moduleId, previousJson.fields(moduleId) + owned)
        else previousJson

        // Rebase Undo on the latest document. Reject conflicting edits inside this scope.
        fun undo(text: String?): JsonObject {
            val latest = parse(requireNotNull(text) { "config.json is missing. Undo cancelled." })
            if (updated == previousJson) return latest
            val current = latest.fields(moduleId)
            check(owned.all { (key, value) -> current[key] == value }) {
                "These settings changed after reset. Undo cancelled."
            }
            return latest.replaceFields(moduleId, (current - owned.keys) + prior)
        }
    }

    fun resetCategory(text: String?, keys: Collection<String>) = Reset(parse(text), categoryDefaults(keys))

    fun resetModule(text: String?, moduleId: String) = Reset(parse(text), moduleDefaults(moduleId), moduleId)

    private val number = Regex("""-?(?:0|[1-9]\d*)(?:\.\d+)?(?:[eE][+-]?\d+)?""")

    // JsonElement can accept bare literals and collapse duplicate keys. Neither is safe to rewrite.
    private fun countFields(node: JsonElement): Int = when (node) {
        is JsonObject -> node.size + node.values.sumOf(::countFields)
        is JsonArray -> node.sumOf(::countFields)
        is JsonPrimitive -> {
            require(node.isString || node === JsonNull || node.content in listOf("true", "false") ||
                number.matches(node.content))
            0
        }
    }

    fun parse(text: String?): JsonObject {
        if (text == null) return defaults
        var quoted = false
        var escaped = false
        var fields = 0
        var depth = 0
        for (c in text) {
            when {
                quoted && c < ' ' -> throw IllegalArgumentException("Unescaped control character")
                escaped -> escaped = false
                quoted && c == '\\' -> escaped = true
                c == '"' -> quoted = !quoted
                quoted -> continue
                c == ':' -> fields++
                c == '{' || c == '[' -> require(++depth <= 128)
                c == '}' || c == ']' -> depth--
            }
        }
        val root = Json.parseToJsonElement(text)
        require(root is JsonObject && countFields(root) == fields)
        val modules = root["modules"]
        require(modules == null || modules is JsonObject)
        val story = (modules as? JsonObject)?.get(STORY)
        require(story == null || story is JsonObject)
        val monster = (modules as? JsonObject)?.get(MONSTER)
        require(monster == null || monster is JsonObject)
        for (id in listOf(REGEX, ALIAS, SKILL)) {
            val block = (modules as? JsonObject)?.get(id)
            require(block == null || block is JsonObject)
        }
        return root
    }

    fun moduleEnabled(root: JsonObject, id: String) =
        (root.fields(id)["enabled"] ?: JsonPrimitive(true)) == JsonPrimitive(true)

    fun mergeSwitch(text: String?, id: String, enabled: Boolean): JsonObject {
        require(id == REGEX || id == ALIAS || id == SKILL)
        val root = parse(text)
        return root.replaceFields(id, root.fields(id) + ("enabled" to JsonPrimitive(enabled)))
    }

    fun monsterEnabled(root: JsonObject) = (root.fields(MONSTER)["enabled"] ?: JsonPrimitive(true)) == JsonPrimitive(true)

    fun normalizeSymbol(value: String): String? = value.trim(' ', '\u3000').takeIf { s ->
        s.length in 1..8 && s.none {
            it in "[]<>" || it.code <= 32 || it.code in 127..160 || it.code in 0x2000..0x200f ||
                it.code in 0x2028..0x202f || it.code in 0x205f..0x206f ||
                it.isSurrogate() || it in "\u3000\ufeff\ufffd"
        }
    }

    fun bullet(root: JsonObject): String =
        (root.fields(MONSTER)[BULLET] as? JsonPrimitive)?.takeIf { it.isString }
            ?.let { normalizeSymbol(it.content) } ?: DEFAULT_BULLET

    fun mergeMonster(text: String?, key: String, edit: JsonPrimitive): JsonObject {
        val root = parse(text)
        val next = when (key) {
            BULLET -> {
                require(edit.isString)
                JsonPrimitive(requireNotNull(normalizeSymbol(edit.content)))
            }
            "enabled" -> edit.also { require(!it.isString && it.booleanOrNull != null) }
            else -> error("Unknown Monster Details setting")
        }
        return root.replaceFields(MONSTER, root.fields(MONSTER) + (key to next))
    }

    private fun story(root: JsonObject) = root["modules"]?.jsonObject?.get(STORY)?.jsonObject

    private fun value(root: JsonObject, key: String): JsonPrimitive {
        val nested = key in storyDefaults
        val source = if (nested) story(root) else root
        val fallback = if (nested) storyDefaults else defaults
        return source?.get(key) as? JsonPrimitive ?: fallback.getValue(key).jsonPrimitive
    }

    fun flag(root: JsonObject, key: String): Boolean {
        val item = value(root, key)
        if (!item.isString) {
            item.booleanOrNull?.let { return it }
            item.longOrNull?.let { return it != 0L }
        }
        return (storyDefaults[key] ?: defaults.getValue(key)).jsonPrimitive.boolean
    }

    fun level(root: JsonObject) = value(root, "log_level").content.lowercase().takeIf { it in levels } ?: "info"

    fun fps(root: JsonObject) = (value(root, "target_fps").intOrNull ?: 60).coerceIn(30..60)

    fun duration(root: JsonObject, key: String): Int {
        val spec = timings.first { it.key == key }
        return (value(root, key).intOrNull ?: spec.default).coerceIn(spec.range)
    }

    fun merge(text: String?, key: String, edit: JsonPrimitive): JsonObject {
        val root = parse(text)
        val timing = timings.find { it.key == key }
        val next = when {
            key == "log_level" -> edit.also { require(it.isString && it.content in levels) }
            key == "target_fps" -> JsonPrimitive(edit.int.coerceIn(30..60))
            timing != null -> JsonPrimitive(edit.int.coerceIn(timing.range))
            else -> {
                require(key in storyDefaults || key in defaults && key != "modules")
                require(!edit.isString && edit.booleanOrNull != null)
                edit
            }
        }
        if (key !in storyDefaults) return JsonObject(root + (key to next))
        val modules: Map<String, JsonElement> = root["modules"]?.jsonObject ?: emptyMap()
        val updated = JsonObject(story(root).orEmpty() + (key to next))
        val result = JsonObject(root + ("modules" to JsonObject(modules + (STORY to updated))))
        require(duration(result, MIN) <= duration(result, MAX)) { "Minimum wait must not exceed maximum wait" }
        return result
    }
}
