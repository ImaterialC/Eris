package dev.imaterial.cornelia.eris.core.dex

import java.io.File
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.nio.charset.StandardCharsets

/**
 * Injects the compiled-from-source `eris-bridge.dex` (from :game-bridge) as the next free
 * `classesN.dex`, and safely refreshes standalone Eris bridge DEXs in-place on repatch.
 */
object DexInjector {
    const val BRIDGE_DEX_RESOURCE = "dev/imaterial/cornelia/eris/bridge/eris-bridge.dex"
    private const val BRIDGE_PREFIX = "Ldev/imaterial/cornelia/eris/bridge/"
    private const val BRIDGE_DESCRIPTOR = "${BRIDGE_PREFIX}ErisApplication;"
    private const val BOOTSTRAP_DESCRIPTOR = "${BRIDGE_PREFIX}ErisBootstrap;"
    private const val MAX_BRIDGE_DEX_BYTES = 256 * 1024L

    private val DEX_PATTERN = Regex("^classes(?:([0-9]+))?\\.dex$")

    data class InjectResult(
        val dexFileName: String,
        val alreadyPresent: Boolean,
        val refreshed: Boolean = false,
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
            if (!containsBytes(dex, markerBytes)) continue
            val existingBytes = if (dex.length() <= MAX_BRIDGE_DEX_BYTES) dex.readBytes() else null
            if (existingBytes != null && existingBytes.contentEquals(bridgeDexBytes)) {
                return InjectResult(dexFileName = dex.name, alreadyPresent = true, refreshed = false)
            }
            val descriptors = existingBytes?.let(::readDexClassDescriptors)
            val isOwnedStandaloneBridge =
                dex.name != "classes.dex" &&
                    descriptors != null &&
                    descriptors.isNotEmpty() &&
                    descriptors.all { it.startsWith(BRIDGE_PREFIX) } &&
                    BRIDGE_DESCRIPTOR in descriptors &&
                    BOOTSTRAP_DESCRIPTOR in descriptors
            require(isOwnedStandaloneBridge) {
                "Cannot safely replace a merged or unrecognized bridge DEX (${dex.name}). Patch a clean game package."
            }
            dex.writeBytes(bridgeDexBytes)
            return InjectResult(dexFileName = dex.name, alreadyPresent = true, refreshed = true)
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
        return InjectResult(dexFileName = nextName, alreadyPresent = false, refreshed = false)
    }

    /**
     * Parses `class_defs` descriptors directly from a standard little-endian DEX binary so
     * bridge refreshes never overwrite a DEX containing non-Eris classes.
     */
    internal fun readDexClassDescriptors(bytes: ByteArray): Set<String>? {
        if (bytes.size < 112 || !isValidDexHeader(bytes)) return null
        val buf = ByteBuffer.wrap(bytes).order(ByteOrder.LITTLE_ENDIAN)
        val endianTag = buf.getInt(40)
        if (endianTag != 0x12345678) return null

        val stringIdsSize = buf.getInt(56)
        val stringIdsOff = buf.getInt(60)
        val typeIdsSize = buf.getInt(64)
        val typeIdsOff = buf.getInt(68)
        val classDefsSize = buf.getInt(96)
        val classDefsOff = buf.getInt(100)

        if (stringIdsSize < 0 || typeIdsSize < 0 || classDefsSize <= 0) return null
        if (stringIdsOff < 0 || typeIdsOff < 0 || classDefsOff < 0) return null
        if (stringIdsOff.toLong() + stringIdsSize.toLong() * 4L > bytes.size) return null
        if (typeIdsOff.toLong() + typeIdsSize.toLong() * 4L > bytes.size) return null
        if (classDefsOff.toLong() + classDefsSize.toLong() * 32L > bytes.size) return null

        val descriptors = LinkedHashSet<String>(classDefsSize)
        for (i in 0 until classDefsSize) {
            val classTypeIdx = buf.getInt(classDefsOff + i * 32)
            if (classTypeIdx !in 0 until typeIdsSize) return null
            val descriptorStringIdx = buf.getInt(typeIdsOff + classTypeIdx * 4)
            if (descriptorStringIdx !in 0 until stringIdsSize) return null
            val stringDataOff = buf.getInt(stringIdsOff + descriptorStringIdx * 4)
            val descriptor = readDexString(bytes, stringDataOff) ?: return null
            descriptors += descriptor
        }
        return descriptors
    }

    private fun readDexString(bytes: ByteArray, offset: Int): String? {
        if (offset < 0 || offset >= bytes.size) return null
        var pos = offset
        // Skip ULEB128 utf16_size (up to 5 bytes)
        var shift = 0
        while (true) {
            if (pos >= bytes.size || shift >= 35) return null
            val b = bytes[pos++].toInt() and 0xFF
            if ((b and 0x80) == 0) break
            shift += 7
        }
        val start = pos
        while (pos < bytes.size && bytes[pos] != 0.toByte()) {
            pos++
        }
        if (pos >= bytes.size) return null
        return String(bytes, start, pos - start, StandardCharsets.UTF_8)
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
