package dev.imaterial.cornelia.eris.core.apk

import java.io.File
import java.io.RandomAccessFile
import java.nio.ByteBuffer
import java.nio.ByteOrder

/**
 * Header-only streaming ELF64 validator (reads <= 64 KB via RandomAccessFile, zero full-file heap load).
 *
 * Unlike HachiDroid's NativeLibAlignment.kt (which checks maxLoadAlignment >= 16 KB and misses mixed
 * 4 KB / 16 KB segments), this enforces that EVERY PT_LOAD segment has p_align >= 16384 (0x4000),
 * matching runtime/scripts/verify_elf_16kb.py.
 */
object Elf16KbValidator {
    const val PAGE_SIZE_16_KB: Long = 16_384L
    const val EM_AARCH64: Int = 183
    const val EM_X86_64: Int = 62

    private const val ELF_CLASS_64 = 2
    private const val ELF_DATA_LSB = 1
    private const val PT_LOAD = 1
    private const val HEADER_SIZE_64 = 64
    private const val PHDR_SIZE_64 = 56
    private const val MAX_PHDRS = 512
    private const val MAX_PROBE_BYTES = 64 * 1024

    data class Report(
        val machine: Int,
        val loadSegmentCount: Int,
        val minLoadAlignment: Long,
        val maxLoadAlignment: Long,
        val is16KbCompatible: Boolean,
    )

    fun inspect(file: File): Report? {
        if (!file.isFile || file.length() < HEADER_SIZE_64) return null
        return runCatching {
            RandomAccessFile(file, "r").use { raf ->
                val header = ByteArray(HEADER_SIZE_64)
                raf.readFully(header)
                if (header[0] != 0x7F.toByte() ||
                    header[1] != 'E'.code.toByte() ||
                    header[2] != 'L'.code.toByte() ||
                    header[3] != 'F'.code.toByte()
                ) {
                    return null
                }
                if (header[4].toInt() != ELF_CLASS_64) return null
                if (header[5].toInt() != ELF_DATA_LSB) return null

                val hdrBuf = ByteBuffer.wrap(header).order(ByteOrder.LITTLE_ENDIAN)
                val machine = hdrBuf.getShort(0x12).toInt() and 0xFFFF
                val phoff = hdrBuf.getLong(0x20)
                val phentsize = hdrBuf.getShort(0x36).toInt() and 0xFFFF
                val phnum = hdrBuf.getShort(0x38).toInt() and 0xFFFF

                if (phnum <= 0 || phnum > MAX_PHDRS || phentsize < PHDR_SIZE_64) return null
                val tableSize = phentsize.toLong() * phnum
                if (phoff < 0 || tableSize > MAX_PROBE_BYTES || phoff + tableSize > file.length()) return null

                val tableBytes = ByteArray(tableSize.toInt())
                raf.seek(phoff)
                raf.readFully(tableBytes)
                val tblBuf = ByteBuffer.wrap(tableBytes).order(ByteOrder.LITTLE_ENDIAN)

                var loadCount = 0
                var minAlign = Long.MAX_VALUE
                var maxAlign = 0L

                for (i in 0 until phnum) {
                    val base = i * phentsize
                    val pType = tblBuf.getInt(base)
                    if (pType != PT_LOAD) continue
                    loadCount++
                    val pAlign = tblBuf.getLong(base + 0x30)
                    if (pAlign < minAlign) minAlign = pAlign
                    if (pAlign > maxAlign) maxAlign = pAlign
                }

                if (loadCount == 0) return null
                Report(
                    machine = machine,
                    loadSegmentCount = loadCount,
                    minLoadAlignment = minAlign,
                    maxLoadAlignment = maxAlign,
                    is16KbCompatible = minAlign >= PAGE_SIZE_16_KB,
                )
            }
        }.getOrNull()
    }

    fun requireAarch6416Kb(file: File, label: String = file.name): Report {
        val report = inspect(file)
            ?: throw IllegalArgumentException("$label is not a valid ELF64 binary: ${file.absolutePath}")
        require(report.machine == EM_AARCH64) {
            "$label has unexpected ELF machine=${report.machine} (expected EM_AARCH64=$EM_AARCH64)"
        }
        require(report.is16KbCompatible) {
            "$label failed 16 KB PT_LOAD alignment gate: min p_align=0x${report.minLoadAlignment.toString(16)} (< 0x4000)"
        }
        return report
    }
}
