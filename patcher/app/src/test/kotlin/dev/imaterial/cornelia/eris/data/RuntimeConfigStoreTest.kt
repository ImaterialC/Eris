package dev.imaterial.cornelia.eris.data

import dev.imaterial.cornelia.eris.data.RuntimeConfigStore as Store
import kotlinx.serialization.json.*
import org.junit.Assert.*
import org.junit.Test

class RuntimeConfigStoreTest {
    @Test fun skillIsOnByDefaultAndResetAndUndoAreIsolated() {
        assertTrue(Store.moduleEnabled(Store.parse("{}"), Store.SKILL))
        val raw = """{"modules":{"mod_skill_detail":{"extra":7},"mod_monster_detail":{"enabled":false}}}"""
        val off = Store.mergeSwitch(raw, Store.SKILL, false)
        assertFalse(Store.moduleEnabled(off, Store.SKILL))
        val reset = Store.resetModule(off.toString(), Store.SKILL)
        assertTrue(Store.moduleEnabled(reset.updated, Store.SKILL))
        assertFalse(Store.monsterEnabled(reset.updated))
        assertEquals(JsonPrimitive(7), reset.updated.getValue("modules").jsonObject.getValue(Store.SKILL).jsonObject["extra"])
        val later = Store.mergeSwitch(reset.updated.toString(), Store.REGEX, false)
        val restored = reset.undo(later.toString())
        assertFalse(Store.moduleEnabled(restored, Store.SKILL))
        assertFalse(Store.moduleEnabled(restored, Store.REGEX))
        assertFalse(Store.monsterEnabled(restored))
    }

    @Test fun scopeResetAndUndoPreserveOtherEditsAndRejectStaleState() {
        val changes = Store.ScopeChanges().change("hint", true).change("protected", false)
        val saved = Store.editScopes("{}", null, changes).updated
        assertEquals(changes, Store.scopeChanges(saved))
        val reset = Store.editScopes(saved.toString(), saved[Store.SCOPES], null)
        assertFalse(Store.SCOPES in reset.updated)
        val later = Store.merge(reset.updated.toString(), Store.REMOTE, JsonPrimitive(false))
        val restored = reset.undo(later.toString())
        assertEquals(changes, Store.scopeChanges(restored))
        assertEquals(JsonPrimitive(false), restored[Store.REMOTE])
        assertThrows(IllegalStateException::class.java) { reset.undo(saved.toString()) }
        assertThrows(IllegalArgumentException::class.java) { changes.change("a/b", true) }
    }

    @Test fun textureAndTextResetsOnlyTouchTheirOwnSwitch() {
        val raw = """{"modules":{"mod_ui_regex":{"extra":42}}}"""
        val off = Store.mergeSwitch(raw, Store.REGEX, false)
        val both = Store.mergeSwitch(off.toString(), Store.ALIAS, false)
        val local = Store.merge(both.toString(), Store.REMOTE, JsonPrimitive(false))
        val reset = Store.resetModule(local.toString(), Store.REGEX).updated
        val modules = reset.getValue("modules").jsonObject
        assertEquals(JsonPrimitive(true), modules.getValue(Store.REGEX).jsonObject["enabled"])
        assertEquals(JsonPrimitive(42), modules.getValue(Store.REGEX).jsonObject["extra"])
        assertEquals(JsonPrimitive(false), modules.getValue(Store.ALIAS).jsonObject["enabled"])
        assertEquals(JsonPrimitive(false), reset[Store.REMOTE])
        val online = Store.resetCategory(reset.toString(), listOf(Store.REMOTE)).updated
        assertEquals(JsonPrimitive(true), online[Store.REMOTE])
        assertEquals(modules, online["modules"])
    }

    @Test fun monsterEditsValidateAndResetIndependently() {
        val raw = """{"modules":{"mod_monster_detail":{"shadow_bullet_symbol":"[tag]","extra":42}}}"""
        assertTrue(Store.monsterEnabled(Store.parse(raw)))
        assertEquals("►", Store.bullet(Store.parse(raw)))
        for (bad in listOf("", " ", "a\n", "<b>", "[x]", "\u200B")) assertNull(Store.normalizeSymbol(bad))
        val edited = Store.mergeMonster(raw, Store.BULLET, JsonPrimitive(" * "))
        assertEquals("*", Store.bullet(edited))
        val off = Store.mergeMonster(edited.toString(), "enabled", JsonPrimitive(false))
        val reset = Store.resetModule(off.toString(), Store.MONSTER)
        assertTrue(Store.monsterEnabled(reset.updated))
        val latest = Store.merge(reset.updated.toString(), "enabled", JsonPrimitive(true))
        val restored = reset.undo(latest.toString())
        assertFalse(Store.monsterEnabled(restored))
        assertTrue(Store.flag(restored, "enabled"))
        assertEquals(off["modules"]!!.jsonObject[Store.MONSTER], restored["modules"]!!.jsonObject[Store.MONSTER])
    }

    @Test fun storySwapDefaultsOnAndRespectsSavedOptOut() {
        val key = "enable_story_bundle_swap"
        assertTrue(Store.flag(Store.parse(null), key))
        assertTrue(Store.flag(Store.parse("{}"), key))
        val saved = """{"enable_story_bundle_swap":false}"""
        assertFalse(Store.flag(Store.merge(saved, "fps_unlock", JsonPrimitive(false)), key))
        val reset = Store.resetCategory(saved, Store.Category.DEBUG.keys)
        assertTrue(Store.flag(reset.updated, key))
        assertFalse(Store.flag(reset.undo(reset.updated.toString()), key))
    }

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

    @Test fun categoryResetAndUndoAreScopedEvenAfterAnotherEdit() {
        val raw = """{"fps_unlock":0,"enable_story_translation":false,"future":[1],"modules":{"next":{}}}"""
        val reset = Store.resetCategory(raw, Store.Category.GRAPHICS.keys)
        assertEquals(Store.parse(raw) + mapOf("fps_unlock" to JsonPrimitive(true), "target_fps" to JsonPrimitive(60)),
            reset.updated)
        val later = Store.merge(reset.updated.toString(), "dump_missing_strings", JsonPrimitive(true))
        assertEquals(Store.parse(raw) + ("dump_missing_strings" to JsonPrimitive(true)), reset.undo(later.toString()))
        assertThrows(IllegalStateException::class.java) { reset.undo(raw) }
        assertThrows(IllegalArgumentException::class.java) { Store.resetCategory(raw, listOf("modules")) }
    }

    @Test fun pluginResetPreservesNestedExtensionsAndSiblingModules() {
        val raw = """{"x":null,"modules":{"future":[42],"mod_story_instant_auto":{"enabled":true,"auto_min_wait_ms":4000,"x":{"a":1}}}}"""
        val reset = Store.resetModule(raw, Store.STORY)
        val modules = reset.updated.getValue("modules").jsonObject
        val defaults = Store.defaults.getValue("modules").jsonObject.getValue(Store.STORY).jsonObject
        assertEquals(defaults + ("x" to Json.parseToJsonElement("""{"a":1}""")), modules[Store.STORY])
        assertEquals(Json.parseToJsonElement("[42]"), modules["future"])
        assertEquals(JsonNull, reset.updated["x"])
        assertEquals(Store.parse(raw), reset.undo(reset.updated.toString()))
    }

    @Test fun storyRequirementsAreEnabledInOneDocument() {
        val raw = """{"enable_story_translation":false,"enable_bundle_redirection":0,"future":"keep"}"""
        val next = Store.enableStoryRequirements(raw)
        assertEquals(Store.parse("""{"enable_story_translation":true,"enable_bundle_redirection":true,"future":"keep"}"""), next)
        assertEquals(Store.parse("{}"), Store.enableStoryRequirements("{}"))
    }

    @Test fun customizedIgnoresMissingDefaultsAndUnknownKeys() {
        val raw = """{"log_level":"debug","modules":{"mod_story_instant_auto":{"x":7}}}"""
        val root = Store.parse(raw)
        assertTrue(Store.isCategoryCustomized(root, Store.Category.DEBUG.keys))
        assertFalse(Store.isCategoryCustomized(root, Store.Category.BASIC.keys))
        assertFalse(Store.isModuleCustomized(root, Store.STORY))
        assertTrue(Store.isModuleCustomized(Store.merge(raw, Store.MIN, JsonPrimitive(300)), Store.STORY))
        assertFalse(Store.isCategoryCustomized(Store.defaults, Store.Category.DEBUG.keys))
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
