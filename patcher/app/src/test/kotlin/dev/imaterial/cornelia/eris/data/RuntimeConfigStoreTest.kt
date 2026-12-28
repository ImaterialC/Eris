package dev.imaterial.cornelia.eris.data

import dev.imaterial.cornelia.eris.data.RuntimeConfigStore as Store
import kotlinx.serialization.json.*
import org.junit.Assert.*
import org.junit.Test

class RuntimeConfigStoreTest {
    @Test fun isolatedEditsRetainUnknownValues() {
        val text = """{"windows":{"path":"C:\\Eris"},"modules":{"future":[null,3],"mod_story_instant_auto":{"x":42}}}"""
        val original = Store.parse(text)
        val first = Store.merge(text, "enable_story_bundle_swap", JsonPrimitive(true))
        assertEquals(original + ("enable_story_bundle_swap" to JsonPrimitive(true)), first)
        val second = Store.merge(first.toString(), "enabled", JsonPrimitive(true))
        val modules = second.getValue("modules").jsonObject
        assertEquals(original["windows"], second["windows"])
        assertEquals(original.getValue("modules").jsonObject["future"], modules["future"])
        assertEquals(mapOf("x" to JsonPrimitive(42), "enabled" to JsonPrimitive(true)), modules[Store.STORY])
    }

    @Test fun malformedDocumentsAreNeverTreatedAsMissing() {
        for (bad in listOf("", "{", "[]", """{"x":oops}""", """{"x":1,"x":2}""",
            """{"modules":null}""", """{"modules":{"mod_story_instant_auto":[]}}""")) {
            assertThrows(IllegalArgumentException::class.java) { Store.merge(bad, "fps_unlock", JsonPrimitive(true)) }
        }
    }

    @Test fun clampBoundsAndRejectInvertedWaits() {
        assertFalse(Store.flag(Store.parse(null), "enabled"))
        assertTrue(Store.flag(Store.parse(null), "instant_text_reveal"))
        assertEquals(JsonPrimitive(60), Store.merge(null, "target_fps", JsonPrimitive(120))["target_fps"])
        assertEquals(JsonPrimitive(30), Store.merge(null, "target_fps", JsonPrimitive(10))["target_fps"])
        for (spec in Store.timings) {
            for ((input, expected) in listOf(-1 to spec.range.first, Int.MAX_VALUE to spec.range.last)) {
                val root = Store.merge(null, spec.key, JsonPrimitive(input))
                assertEquals(JsonPrimitive(expected), root.getValue("modules").jsonObject.getValue(Store.STORY).jsonObject[spec.key])
            }
        }
        val high = Store.merge(null, Store.MIN, JsonPrimitive(8000))
        assertThrows(IllegalArgumentException::class.java) {
            Store.merge(high.toString(), Store.MAX, JsonPrimitive(2000))
        }
    }
}
