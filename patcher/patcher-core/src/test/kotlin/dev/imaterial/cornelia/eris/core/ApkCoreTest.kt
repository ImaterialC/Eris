package dev.imaterial.cornelia.eris.core

import dev.imaterial.cornelia.eris.core.apk.ApkRebuilder
import dev.imaterial.cornelia.eris.core.apk.ApkSigningService
import dev.imaterial.cornelia.eris.core.apk.Elf16KbValidator
import dev.imaterial.cornelia.eris.core.apk.InputSplitDetector
import dev.imaterial.cornelia.eris.core.apk.ZipSafeExtractor
import dev.imaterial.cornelia.eris.core.dex.DexInjector
import dev.imaterial.cornelia.eris.core.manifest.PriconneManifestPatcher
import dev.imaterial.cornelia.eris.core.pipeline.ErisPatchPipeline
import com.reandroid.arsc.chunk.xml.AndroidManifestBlock
import org.junit.jupiter.api.Assertions.assertEquals
import org.junit.jupiter.api.Assertions.assertFalse
import org.junit.jupiter.api.Assertions.assertNotNull
import org.junit.jupiter.api.Assertions.assertThrows
import org.junit.jupiter.api.Assertions.assertTrue
import org.junit.jupiter.api.Test
import org.junit.jupiter.api.io.TempDir
import java.io.File
import java.io.RandomAccessFile
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.zip.ZipEntry
import java.util.zip.ZipFile
import java.util.zip.ZipOutputStream

class ApkCoreTest {

    @Test
    fun zipPathNormalizationAndZipSlipGuard(@TempDir tmp: File) {
        assertEquals("lib/arm64-v8a/liberis.so", ZipSafeExtractor.normalizeZipPath("lib\\arm64-v8a\\liberis.so"))
        assertTrue(ZipSafeExtractor.isSafeRelativePath("stories/index.json"))
        assertFalse(ZipSafeExtractor.isSafeRelativePath("../evil.so"))
        assertFalse(ZipSafeExtractor.isSafeRelativePath("a/../../escape"))

        assertThrows(SecurityException::class.java) {
            ZipSafeExtractor.resolveSafeChild(tmp, "../outside.txt")
        }
    }

    @Test
    fun elf16KbValidatorRequiresEveryPtLoadAligned(@TempDir tmp: File) {
        val valid16k = File(tmp, "valid16k.so")
        valid16k.writeBytes(buildSyntheticElf64(Elf16KbValidator.EM_AARCH64, listOf(0x4000L, 0x10000L)))
        val okReport = Elf16KbValidator.inspect(valid16k)
        assertNotNull(okReport)
        assertTrue(okReport!!.is16KbCompatible)
        assertEquals(0x4000L, okReport.minLoadAlignment)

        // Mixed 4 KB + 16 KB must FAIL (fixes HachiDroid's maxAlignment bug)
        val mixed = File(tmp, "mixed.so")
        mixed.writeBytes(buildSyntheticElf64(Elf16KbValidator.EM_AARCH64, listOf(0x1000L, 0x4000L)))
        val mixedReport = Elf16KbValidator.inspect(mixed)
        assertNotNull(mixedReport)
        assertFalse(mixedReport!!.is16KbCompatible)
        assertThrows(IllegalArgumentException::class.java) {
            Elf16KbValidator.requireAarch6416Kb(mixed)
        }

        // Wrong machine (x86_64) must FAIL requireAarch6416Kb
        val x86 = File(tmp, "x86.so")
        x86.writeBytes(buildSyntheticElf64(Elf16KbValidator.EM_X86_64, listOf(0x4000L)))
        assertThrows(IllegalArgumentException::class.java) {
            Elf16KbValidator.requireAarch6416Kb(x86)
        }
    }

    @Test
    fun packerStubAndSignatureStripRules() {
        assertTrue(InputSplitDetector.isPackerStub("lib__1b40__.so"))
        assertTrue(InputSplitDetector.isPackerStub("lib/arm64-v8a/lib__abcdef01__.so"))
        assertFalse(InputSplitDetector.isPackerStub("libil2cpp.so"))
        assertFalse(InputSplitDetector.isPackerStub("liberis.so"))

        assertTrue(ApkRebuilder.shouldStripSignatureEntry("stamp-cert-sha256"))
        assertTrue(ApkRebuilder.shouldStripSignatureEntry("META-INF/BNDLTOOL.SF"))
        assertTrue(ApkRebuilder.shouldStripSignatureEntry("META-INF/BNDLTOOL.RSA"))
        assertTrue(ApkRebuilder.shouldStripSignatureEntry("META-INF/MANIFEST.MF"))
        assertFalse(ApkRebuilder.shouldStripSignatureEntry("META-INF/services/kotlinx.coroutines.CoroutineExceptionHandler"))
        assertFalse(ApkRebuilder.shouldStripSignatureEntry("META-INF/androidx.core_core.version"))
    }

    @Test
    fun dexInjectorIsIdempotentAndPicksNextSlot(@TempDir tmp: File) {
        val bridgeDex = DexInjector.loadEmbeddedBridgeDex()
        assertTrue(DexInjector.isValidDexHeader(bridgeDex))
        assertTrue(bridgeDex.size <= 256 * 1024)
        val descriptors = requireNotNull(DexInjector.readDexClassDescriptors(bridgeDex))
        val prefix = "Ldev/imaterial/cornelia/eris/bridge/"
        assertTrue(descriptors.all { it.startsWith(prefix) })
        assertTrue("${prefix}ErisBootToast;" in descriptors)

        for (name in listOf("classes.dex", "classes2.dex", "classes3.dex", "classes4.dex")) {
            File(tmp, name).writeBytes("dex\n039\u0000dummy".toByteArray())
        }

        val first = DexInjector.injectBridgeDex(tmp, bridgeDex)
        assertEquals("classes5.dex", first.dexFileName)
        assertFalse(first.alreadyPresent)
        assertTrue(File(tmp, "classes5.dex").isFile)

        // Second run must detect existing ErisApplication and NOT create classes6.dex
        val second = DexInjector.injectBridgeDex(tmp, bridgeDex)
        assertEquals("classes5.dex", second.dexFileName)
        assertTrue(second.alreadyPresent)
        assertFalse(second.refreshed)

        // Simulate an older bridge with the same class table but a different header checksum.
        val slot = File(tmp, first.dexFileName)
        slot.writeBytes(bridgeDex.copyOf().apply { this[8] = this[8].inc() })
        assertTrue(DexInjector.injectBridgeDex(tmp, bridgeDex).refreshed)
        assertTrue(bridgeDex.contentEquals(slot.readBytes()))
        assertFalse(File(tmp, "classes6.dex").exists())
    }

    @Test
    fun rebuildAndSignRoundTripWithPkcs12(@TempDir tmp: File) {
        val extractDir = File(tmp, "extract").apply { mkdirs() }
        File(extractDir, "AndroidManifest.xml").writeBytes(buildMinimalBinaryAndroidManifest())
        File(extractDir, "resources.arsc").writeBytes(ByteArray(64) { 1 })
        File(extractDir, "classes.dex").writeBytes("dex\n039\u0000payload".toByteArray())
        File(extractDir, "stamp-cert-sha256").writeBytes(ByteArray(32))
        File(extractDir, "META-INF/BNDLTOOL.SF").apply { parentFile.mkdirs(); writeText("stale") }
        File(extractDir, "lib/arm64-v8a/liberis.so").apply {
            parentFile.mkdirs()
            writeBytes(buildSyntheticElf64(Elf16KbValidator.EM_AARCH64, listOf(0x4000L)))
        }

        val unsignedApk = File(tmp, "unsigned.apk")
        ApkRebuilder.rebuild(
            extractDir = extractDir,
            outputApk = unsignedApk,
            originalStoredEntries = emptySet(),
            forceStoredPaths = setOf("lib/arm64-v8a/liberis.so"),
        )

        ZipFile(unsignedApk).use { zf ->
            assertEquals(ZipEntry.STORED, zf.getEntry("resources.arsc").method)
            assertEquals(ZipEntry.STORED, zf.getEntry("classes.dex").method)
            assertEquals(ZipEntry.STORED, zf.getEntry("lib/arm64-v8a/liberis.so").method)
            assertTrue(zf.getEntry("stamp-cert-sha256") == null)
            assertTrue(zf.getEntry("META-INF/BNDLTOOL.SF") == null)
        }

        val ksFile = File(tmp, "test.p12")
        val ksCfg = ApkSigningService.generatePkcs12Keystore(ksFile, "changeit-test")
        val material = ApkSigningService.loadSigningMaterial(ksCfg)

        val signedApk = File(tmp, "signed.apk")
        ApkSigningService.signApk(unsignedApk, signedApk, material)

        val verified = ApkSigningService.verifyApk(signedApk)
        assertTrue(verified.verified, "Signature verification errors: ${verified.errors}")
        assertTrue(verified.verifiedV2)
        assertTrue(verified.verifiedV3)
        assertEquals(listOf(material.primaryCertSha256), verified.signerCertSha256s)

        val soDataOffset = findStoredEntryDataOffset(signedApk, "lib/arm64-v8a/liberis.so")
        assertNotNull(soDataOffset, "Missing LFH data offset for lib/arm64-v8a/liberis.so in signed APK")
        assertEquals(
            0L,
            soDataOffset!! % Elf16KbValidator.PAGE_SIZE_16_KB,
            "Signed APK lib/arm64-v8a/liberis.so data offset ($soDataOffset) must remain 16 KB aligned",
        )
    }

    @Test
    fun internalProviderTracksMarkerAcrossRepatches(@TempDir tmp: File) {
        val source = File(tmp, "source").apply { mkdirs() }
        val manifest = File(source, "AndroidManifest.xml")
        manifest.writeBytes(buildMinimalBinaryAndroidManifest())
        File(source, "classes.dex").writeText("dex\n039\u0000payload")
        val libs = File(source, "lib/arm64-v8a").apply { mkdirs() }
        val elf = buildSyntheticElf64(Elf16KbValidator.EM_AARCH64, listOf(0x4000L))
        listOf("libil2cpp.so", "libnative.so").forEach { File(libs, it).writeBytes(elf) }
        val runtime = File(tmp, "liberis.so").apply { writeBytes(elf) }
        var input = File(tmp, "base.apk")
        ApkRebuilder.rebuild(source, input, emptySet(), emptySet())
        val key = ApkSigningService.generatePkcs12Keystore(File(tmp, "app.p12"), "test-only")
        val material = ApkSigningService.loadSigningMaterial(key)
        for ((index, enabled) in listOf(false, true, true, false).withIndex()) {
            val output = File(tmp, "patched-$index.apk")
            ErisPatchPipeline.run(ErisPatchPipeline.PatchOptions(
                inputs = listOf(input), liberisArm64 = runtime, outputTarget = output,
                workDir = File(tmp, "work"), signingMaterial = material, allowAnyPackage = true,
                minFreeSpaceBytes = 0, enableInternalStorageMode = enabled,
            ))
            ZipFile(output).use { zip ->
                assertEquals(enabled, zip.getEntry("assets/eris_internal_storage") != null)
                val block = zip.getInputStream(zip.getEntry("AndroidManifest.xml")).use { AndroidManifestBlock.load(it) }
                val providers = block.getOrCreateApplicationElement().getElements("provider").asSequence().toList()
                assertEquals(if (enabled) 1 else 0, providers.size)
                if (enabled) {
                    val provider = providers.single()
                    assertEquals(PriconneManifestPatcher.DOCUMENTS_PROVIDER,
                        provider.searchAttributeByResourceId(0x01010003).valueAsString)
                    assertEquals("dev.imaterial.eris.test.eris.documents",
                        provider.searchAttributeByResourceId(0x01010018).valueAsString)
                    assertTrue(provider.searchAttributeByResourceId(0x01010010).valueAsBoolean)
                    assertTrue(provider.searchAttributeByResourceId(0x0101001b).valueAsBoolean)
                    assertEquals("android.permission.MANAGE_DOCUMENTS",
                        provider.searchAttributeByResourceId(0x01010006).valueAsString)
                    assertEquals("android.content.action.DOCUMENTS_PROVIDER", provider.getElement("intent-filter")
                        .getElement("action").searchAttributeByResourceId(0x01010003).valueAsString)
                }
            }
            input = output
        }
    }

    @Test
    fun inspectsBinaryIntegerVersionCode(@TempDir tmp: File) {
        val apk = File(tmp, "nightly.apk")
        ZipOutputStream(apk.outputStream()).use { zip ->
            zip.putNextEntry(ZipEntry("AndroidManifest.xml"))
            zip.write(buildMinimalBinaryAndroidManifest())
        }
        assertEquals(560L, InputSplitDetector.inspectApk(apk).versionCode)
    }

    @Test
    fun detectsXapkWithoutManifestJson(@TempDir tmp: File) {
        val xapk = File(tmp, "stock.xapk")
        ZipOutputStream(xapk.outputStream()).use { zos ->
            zos.putNextEntry(ZipEntry("jp.co.cygames.princessconnectredive.apk"))
            zos.write(byteArrayOf(0x50, 0x4B, 0x03, 0x04))
            zos.closeEntry()
            zos.putNextEntry(ZipEntry("config.arm64_v8a.apk"))
            zos.write(byteArrayOf(0x50, 0x4B, 0x03, 0x04))
            zos.closeEntry()
        }
        assertTrue(InputSplitDetector.isXapkContainer(xapk))
    }

    private fun buildSyntheticElf64(machine: Int, loadAligns: List<Long>): ByteArray {
        val headerSize = 64
        val phEntSize = 56
        val buf = ByteBuffer.allocate(headerSize + phEntSize * loadAligns.size).order(ByteOrder.LITTLE_ENDIAN)
        buf.put(0, 0x7F.toByte())
        buf.put(1, 'E'.code.toByte())
        buf.put(2, 'L'.code.toByte())
        buf.put(3, 'F'.code.toByte())
        buf.put(4, 2.toByte()) // ELFCLASS64
        buf.put(5, 1.toByte()) // ELFDATA2LSB
        buf.putShort(0x12, machine.toShort())
        buf.putLong(0x20, headerSize.toLong())
        buf.putShort(0x36, phEntSize.toShort())
        buf.putShort(0x38, loadAligns.size.toShort())

        loadAligns.forEachIndexed { idx, align ->
            val base = headerSize + idx * phEntSize
            buf.putInt(base, 1) // PT_LOAD
            buf.putLong(base + 0x30, align)
        }
        return buf.array()
    }

    /**
     * Builds a minimal valid Android binary XML (AXML) manifest:
     * `<manifest xmlns:android="..." android:versionCode="560" package="dev.imaterial.eris.test"><uses-sdk android:minSdkVersion="24"/><application/></manifest>`
     */
    private fun buildMinimalBinaryAndroidManifest(): ByteArray {
        val strings = listOf(
            "minSdkVersion",
            "versionCode",
            "android",
            "manifest",
            "package",
            "dev.imaterial.eris.test",
            "uses-sdk",
            "application",
            "http://schemas.android.com/apk/res/android",
        )

        // 1. String pool chunk (UTF-16LE)
        val encodedStrings = strings.map { s ->
            val bb = ByteBuffer.allocate(2 + s.length * 2 + 2).order(ByteOrder.LITTLE_ENDIAN)
            bb.putShort(s.length.toShort())
            for (ch in s) bb.putShort(ch.code.toShort())
            bb.putShort(0)
            bb.array()
        }
        val offsets = IntArray(strings.size)
        var curOff = 0
        encodedStrings.forEachIndexed { idx, bytes ->
            offsets[idx] = curOff
            curOff += bytes.size
        }
        val paddedStringsLen = (curOff + 3) and 3.inv()
        val spHeaderSize = 28
        val spStringsStart = spHeaderSize + strings.size * 4
        val spChunkSize = spStringsStart + paddedStringsLen
        val spBuf = ByteBuffer.allocate(spChunkSize).order(ByteOrder.LITTLE_ENDIAN).apply {
            putShort(0x0001) // RES_STRING_POOL_TYPE
            putShort(spHeaderSize.toShort())
            putInt(spChunkSize)
            putInt(strings.size)
            putInt(0) // styleCount
            putInt(0) // flags (UTF-16LE)
            putInt(spStringsStart)
            putInt(0) // stylesStart
            for (o in offsets) putInt(o)
            for (b in encodedStrings) put(b)
        }.array()

        // 2. Resource map for the first two string pool entries.
        val resMapBuf = ByteBuffer.allocate(16).order(ByteOrder.LITTLE_ENDIAN).apply {
            putShort(0x0180) // RES_XML_RESOURCE_MAP_TYPE
            putShort(8)
            putInt(capacity())
            putInt(0x0101020c) // minSdkVersion
            putInt(0x0101021b) // versionCode
        }.array()

        fun nsChunk(type: Int, line: Int): ByteArray =
            ByteBuffer.allocate(24).order(ByteOrder.LITTLE_ENDIAN).apply {
                putShort(type.toShort())
                putShort(16)
                putInt(24)
                putInt(line)
                putInt(-1)
                putInt(2) // "android"
                putInt(8) // "http://schemas.android.com/apk/res/android"
            }.array()

        fun startElem(
            line: Int,
            nameIdx: Int,
            attrs: List<Triple<Int, Int, Pair<Int, Int>>> = emptyList(),
            attrRawVals: List<Int> = emptyList(),
        ): ByteArray {
            val size = 36 + attrs.size * 20
            return ByteBuffer.allocate(size).order(ByteOrder.LITTLE_ENDIAN).apply {
                putShort(0x0102) // RES_XML_START_ELEMENT_TYPE
                putShort(16)
                putInt(size)
                putInt(line)
                putInt(-1)
                putInt(-1) // ns
                putInt(nameIdx)
                putShort(20) // attributeStart
                putShort(20) // attributeSize
                putShort(attrs.size.toShort())
                putShort(0) // idIndex
                putShort(0) // classIndex
                putShort(0) // styleIndex
                attrs.forEachIndexed { i, (nsIdx, attrNameIdx, typed) ->
                    putInt(nsIdx)
                    putInt(attrNameIdx)
                    putInt(attrRawVals[i])
                    putShort(8) // TypedValue.size
                    put(0) // res0
                    put(typed.first.toByte()) // dataType
                    putInt(typed.second) // data
                }
            }.array()
        }

        fun endElem(line: Int, nameIdx: Int): ByteArray =
            ByteBuffer.allocate(24).order(ByteOrder.LITTLE_ENDIAN).apply {
                putShort(0x0103) // RES_XML_END_ELEMENT_TYPE
                putShort(16)
                putInt(24)
                putInt(line)
                putInt(-1)
                putInt(-1)
                putInt(nameIdx)
            }.array()

        val chunks = listOf(
            spBuf,
            resMapBuf,
            nsChunk(0x0100, 1),
            startElem(2, 3, listOf(Triple(8, 1, 0x10 to 560), Triple(-1, 4, 0x03 to 5)), listOf(-1, 5)),
            startElem(3, 6, listOf(Triple(8, 0, 0x10 to 24)), listOf(-1)),
            endElem(3, 6),
            startElem(4, 7),
            endElem(4, 7),
            endElem(5, 3),
            nsChunk(0x0101, 5),
        )
        val totalSize = 8 + chunks.sumOf { it.size }
        return ByteBuffer.allocate(totalSize).order(ByteOrder.LITTLE_ENDIAN).apply {
            putShort(0x0003) // RES_XML_TYPE
            putShort(8)
            putInt(totalSize)
            for (c in chunks) put(c)
        }.array()
    }

    private fun findStoredEntryDataOffset(zipFile: File, targetEntryName: String): Long? {
        RandomAccessFile(zipFile, "r").use { raf ->
            val len = raf.length()
            val searchLen = minOf(len, 65_557L).toInt()
            val tail = ByteArray(searchLen)
            raf.seek(len - searchLen)
            raf.readFully(tail)
            val tailBuf = ByteBuffer.wrap(tail).order(ByteOrder.LITTLE_ENDIAN)
            var eocdPos = -1
            for (p in searchLen - 22 downTo 0) {
                if (tailBuf.getInt(p) == 0x06054b50) {
                    eocdPos = p
                    break
                }
            }
            if (eocdPos < 0) return null

            val cdSize = tailBuf.getInt(eocdPos + 12).toLong() and 0xFFFF_FFFFL
            val cdOffset = tailBuf.getInt(eocdPos + 16).toLong() and 0xFFFF_FFFFL
            val cdBytes = ByteArray(cdSize.toInt())
            raf.seek(cdOffset)
            raf.readFully(cdBytes)
            val cdBuf = ByteBuffer.wrap(cdBytes).order(ByteOrder.LITTLE_ENDIAN)

            var pos = 0
            val lfh = ByteArray(30)
            while (pos + 46 <= cdBytes.size && cdBuf.getInt(pos) == 0x02014b50) {
                val method = cdBuf.getShort(pos + 10).toInt() and 0xFFFF
                val nameLen = cdBuf.getShort(pos + 28).toInt() and 0xFFFF
                val extraLen = cdBuf.getShort(pos + 30).toInt() and 0xFFFF
                val commentLen = cdBuf.getShort(pos + 32).toInt() and 0xFFFF
                val lfhOffset = cdBuf.getInt(pos + 42).toLong() and 0xFFFF_FFFFL
                val name = String(cdBytes, pos + 46, nameLen, Charsets.UTF_8)
                if (name == targetEntryName && method == ZipEntry.STORED) {
                    raf.seek(lfhOffset)
                    raf.readFully(lfh)
                    val lfhBuf = ByteBuffer.wrap(lfh).order(ByteOrder.LITTLE_ENDIAN)
                    if (lfhBuf.getInt(0) == 0x04034b50) {
                        val lfhNameLen = lfhBuf.getShort(26).toInt() and 0xFFFF
                        val lfhExtraLen = lfhBuf.getShort(28).toInt() and 0xFFFF
                        return lfhOffset + 30L + lfhNameLen + lfhExtraLen
                    }
                }
                pos += 46 + nameLen + extraLen + commentLen
            }
        }
        return null
    }
}
