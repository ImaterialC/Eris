package dev.imaterial.cornelia.eris.core.apk

import com.reandroid.arsc.chunk.xml.AndroidManifestBlock
import com.reandroid.arsc.chunk.xml.ResXmlAttribute
import com.reandroid.arsc.chunk.xml.ResXmlElement
import com.reandroid.arsc.value.ValueType
import java.io.ByteArrayInputStream
import java.io.File
import java.util.zip.ZipFile

/**
 * Classifies stock Priconne JP APK splits, merged APKs, and XAPK/APKS/APKM containers
 * purely by inspecting binary AndroidManifest.xml and ZIP entry lists (no XAPK manifest.json required).
 */
object InputSplitDetector {
    const val PRICONNE_JP_PACKAGE = "jp.co.cygames.princessconnectredive"

    private const val ATTR_VERSION_CODE = 0x0101021b
    private const val ATTR_VERSION_CODE_MAJOR = 0x01010576
    private const val ATTR_VERSION_NAME = 0x0101021c
    private const val ATTR_EXTRACT_NATIVE_LIBS = 0x010104ea

    private val PACKER_STUB_REGEX = Regex("^lib__[0-9a-fA-F]+__\\.so$")

    enum class SplitKind {
        BASE,
        CONFIG_ARM64,
        MERGED,
        PASSTHROUGH,
    }

    data class ApkInspection(
        val file: File,
        val kind: SplitKind,
        val packageName: String?,
        val versionName: String?,
        val versionCode: Long?,
        val splitName: String?,
        val extractNativeLibs: Boolean?,
        val hasClassesDex: Boolean,
        val hasArm64Libs: Boolean,
        val packerStubs: List<String>,
    )

    fun isPackerStub(fileName: String): Boolean =
        PACKER_STUB_REGEX.matches(fileName.substringAfterLast('/'))

    fun isXapkContainer(file: File): Boolean {
        if (!file.isFile) return false
        return runCatching {
            ZipFile(file).use { zf ->
                var hasNestedApk = false
                var hasManifest = false
                val entries = zf.entries()
                while (entries.hasMoreElements()) {
                    val name = ZipSafeExtractor.normalizeZipPath(entries.nextElement().name)
                    if (name == "AndroidManifest.xml") hasManifest = true
                    if (name.endsWith(".apk", ignoreCase = true)) hasNestedApk = true
                }
                hasNestedApk && !hasManifest
            }
        }.getOrDefault(false)
    }

    private fun ResXmlAttribute.versionPart(): Long? = when (valueType) {
        ValueType.DEC, ValueType.HEX -> data.toLong() and 0xffff_ffffL
        ValueType.STRING -> valueAsString?.toUIntOrNull()?.toLong()
        else -> null
    }

    private fun ResXmlElement.longVersionCode(): Long? {
        val low = searchAttributeByResourceId(ATTR_VERSION_CODE)?.versionPart() ?: return null
        val major = searchAttributeByResourceId(ATTR_VERSION_CODE_MAJOR) ?: return low
        val high = major.versionPart() ?: return null
        return (high shl 32) or low
    }

    fun inspectApk(apkFile: File): ApkInspection {
        ZipFile(apkFile).use { zf ->
            var hasClassesDex = false
            var hasArm64Libs = false
            val packerStubs = mutableListOf<String>()

            val entries = zf.entries()
            while (entries.hasMoreElements()) {
                val norm = ZipSafeExtractor.normalizeZipPath(entries.nextElement().name)
                if (norm == "classes.dex") hasClassesDex = true
                if (norm.startsWith("lib/arm64-v8a/") && norm.endsWith(".so")) {
                    hasArm64Libs = true
                    val baseName = norm.substringAfterLast('/')
                    if (isPackerStub(baseName)) {
                        packerStubs += baseName
                    }
                }
            }

            val manifestEntry = zf.getEntry("AndroidManifest.xml")
                ?: throw IllegalArgumentException("Missing AndroidManifest.xml in ${apkFile.name}")
            val manifestBytes = zf.getInputStream(manifestEntry).use { it.readBytes() }
            val manifest = AndroidManifestBlock.load(ByteArrayInputStream(manifestBytes))

            val root = manifest.manifestElement
            val pkg = manifest.packageName
            val splitName = root?.searchAttributeByName("split")?.valueAsString?.takeIf { it.isNotBlank() }
            val versionName = root?.searchAttributeByResourceId(ATTR_VERSION_NAME)?.valueAsString?.takeIf { it.isNotBlank() }
            val versionCode = root?.longVersionCode()
            val extractNativeLibs = manifest.applicationElement
                ?.searchAttributeByResourceId(ATTR_EXTRACT_NATIVE_LIBS)
                ?.valueAsBoolean

            val kind = when {
                hasClassesDex && hasArm64Libs -> SplitKind.MERGED
                hasClassesDex && splitName == null -> SplitKind.BASE
                hasArm64Libs -> SplitKind.CONFIG_ARM64
                else -> SplitKind.PASSTHROUGH
            }

            return ApkInspection(
                file = apkFile,
                kind = kind,
                packageName = pkg,
                versionName = versionName,
                versionCode = versionCode,
                splitName = splitName,
                extractNativeLibs = extractNativeLibs,
                hasClassesDex = hasClassesDex,
                hasArm64Libs = hasArm64Libs,
                packerStubs = packerStubs.sorted(),
            )
        }
    }
}
