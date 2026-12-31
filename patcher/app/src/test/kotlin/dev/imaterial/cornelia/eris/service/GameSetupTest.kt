package dev.imaterial.cornelia.eris.service

import dev.imaterial.cornelia.eris.core.pack.*
import dev.imaterial.cornelia.eris.storage.PackCapabilities
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class GameSetupTest {
    private val core = TierDescriptor("core.zip", 100, "a".repeat(64), true, 3, "pack-checksums.core.json")
    private val full = PackManifestCapabilities(androidStoryBundles = 2, fullStories = true)
    private val pack = PackManifest(1, "en", "English", "en", version = "1", author = "Test",
        minRuntimeVersion = "1", generatedAt = "", counts = PackCounts(), tiers = PackTiers(core),
        capabilities = full)
    private val state = InstalledPackState(packId = "en", version = "1", coreSha256 = core.sha256)
    private val installed = PackCapabilities(state, pack.counts, 2, "1")

    @Test fun indexedCoreNeedsItsFileAndMatchingStoriesWithoutLegacyFlag() {
        for (indexed in listOf(pack.copy(capabilities = full.copy(scopedTextures = true)),
            pack.copy(capabilities = full.copy(texturesIndex = true)),
            pack.copy(counts = PackCounts(texturesIndex = 3725)))) {
            val result = installed.copy(counts = indexed.counts)
            assertTrue(indexed.completeEnglish())
            assertTrue(indexed.confirmEnglish(result) { it == core.checksumsFile })
            assertFalse(indexed.confirmEnglish(result) { false })
            assertFalse(indexed.confirmEnglish(result.copy(androidStoryBundles = 1)) { true })
            assertFalse(indexed.confirmEnglish(result.copy(state = state.copy(version = "0"))) { true })
            assertFalse(indexed.copy(capabilities = full.copy(fullStories = false, texturesIndex = true))
                .completeEnglish())
        }
    }

    @Test fun missingTexturesFailAndLegacyTierStillRequiresInstallation() {
        assertFalse(pack.completeEnglish())
        assertFalse(pack.confirmEnglish(installed) { true })
        val textures = core.copy(sha256 = "b".repeat(64))
        val legacy = pack.copy(tiers = PackTiers(core, textures))
        assertTrue(legacy.completeEnglish())
        assertFalse(legacy.confirmEnglish(installed) { true })
        val enabled = state.copy(texturesEnabled = true, texturesSha256 = textures.sha256)
        assertTrue(legacy.confirmEnglish(installed.copy(state = enabled)) { false })
    }
}
