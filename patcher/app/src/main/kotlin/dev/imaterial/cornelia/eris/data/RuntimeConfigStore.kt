package dev.imaterial.cornelia.eris.data

import kotlinx.serialization.json.*

/** A single field is committed at a time. Unedited values retain their original JSON types. */
object RuntimeConfigStore {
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
        put("enable_story_bundle_swap", false)
        put("enable_texture_replacement", true)
        put("enable_custom_font", true)
        put("enable_text_settings", true)
        put("enable_bundle_redirection", true)
        put("dump_missing_strings", false)
        put("allow_legacy_font_bundles", false)
        put("log_level", "info")
        putJsonObject("modules") { put(STORY, storyDefaults) }
    }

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
        return root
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
