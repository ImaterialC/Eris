package dev.imaterial.cornelia.eris.core.dex

import java.io.File
import java.nio.charset.StandardCharsets

/**
 * Injects the compiled-from-source `eris-bridge.dex` (from :game-bridge) as the next free
 * `classesN.dex`, with an idempotency guard preventing duplicate class injection on re-patch.
 */
object DexInjector {
    const val BRIDGE_DEX_RESOURCE = "dev/imaterial/cornelia/eris/bridge/eris-bridge.dex"
    private const val BRIDGE_DESCRIPTOR = "Ldev/imaterial/cornelia/eris/bridge/ErisApplication;"

    private val DEX_PATTERN = Regex("^classes(?:([0-9]+))?\\.dex$")

    data class InjectResult(
        val dexFileName: String,
        val alreadyPresent: Boolean,
    )

    fun loadEmbeddedBridgeDex(): ByteArray {
        val stream = DexInjector::class.java.classLoader.getResourceAsStream(BRIDGE_DEX_RESOURCE)
            ?: throw IllegalStateException("Missing embedded DEX resource: $BRIDGE_DEX_RESOURCE")
        return stream.use { it.readBytes() }.also { bytes ->
            require(isValidDexHeader(bytes)) { "Embedded $BRIDGE_DEX_RESOURCE has invalid DEX magic" }
        }
    }

    fun isValidDexHeader(bytes: ByteArray): Boolean =
        bytes.size >= 8 &&
            bytes[0] == 'd'.code.toByte() &&
            bytes[1] == 'e'.code.toByte() &&
            bytes[2] == 'x'.code.toByte() &&
            bytes[3] == '\n'.code.toByte() &&
            bytes[7] == 0.toByte()

    fun injectBridgeDex(
        extractDir: File,
        bridgeDexBytes: ByteArray = loadEmbeddedBridgeDex(),
    ): InjectResult {
        require(isValidDexHeader(bridgeDexBytes)) { "Invalid bridge DEX payload" }

        val existingDexFiles = extractDir.listFiles { file ->
            file.isFile && DEX_PATTERN.matches(file.name)
        }?.sortedBy { it.name }.orEmpty()

        val markerBytes = BRIDGE_DESCRIPTOR.toByteArray(StandardCharsets.UTF_8)
        for (dex in existingDexFiles) {
            if (containsBytes(dex, markerBytes)) {
                // A Phase 3A bridge lacks the provider. Refresh that standalone bridge in place.
                if (!containsBytes(dex, "Ldev/imaterial/cornelia/eris/bridge/ErisDocumentsProvider;".toByteArray())) {
                    require(dex.name != "classes.dex" && dex.length() <= 256 * 1024 &&
                        containsBytes(dex, "Ldev/imaterial/cornelia/eris/bridge/ErisBootstrap;".toByteArray())) {
                        "Cannot safely replace an unrecognized bridge. Patch a clean game package."
                    }
                    dex.writeBytes(bridgeDexBytes)
                }
                return InjectResult(dexFileName = dex.name, alreadyPresent = true)
            }
        }

        var maxIndex = 0
        for (dex in existingDexFiles) {
            val group = DEX_PATTERN.matchEntire(dex.name)?.groupValues?.get(1)
            val idx = if (group.isNullOrEmpty()) 1 else group.toIntOrNull() ?: 1
            if (idx > maxIndex) maxIndex = idx
        }
        val nextIndex = maxIndex + 1
        val nextName = if (nextIndex == 1) "classes.dex" else "classes$nextIndex.dex"
        File(extractDir, nextName).writeBytes(bridgeDexBytes)
        return InjectResult(dexFileName = nextName, alreadyPresent = false)
    }

    private fun containsBytes(file: File, needle: ByteArray): Boolean {
        if (needle.isEmpty() || file.length() < needle.size) return false
        val window = ByteArray(64 * 1024 + needle.size)
        var carry = 0
        file.inputStream().use { input ->
            while (true) {
                val read = input.read(window, carry, window.size - carry)
                if (read <= 0) break
                val total = carry + read
                if (indexOf(window, total, needle) >= 0) return true
                val keep = minOf(total, needle.size - 1)
                System.arraycopy(window, total - keep, window, 0, keep)
                carry = keep
            }
        }
        return false
    }

    private fun indexOf(haystack: ByteArray, length: Int, needle: ByteArray): Int {
        val limit = length - needle.size
        outer@ for (i in 0..limit) {
            for (j in needle.indices) {
                if (haystack[i + j] != needle[j]) continue@outer
            }
            return i
        }
        return -1
    }
}
