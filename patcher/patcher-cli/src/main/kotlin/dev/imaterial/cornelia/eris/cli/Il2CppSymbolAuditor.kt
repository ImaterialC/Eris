package dev.imaterial.cornelia.eris.cli

import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable
import java.io.File
import java.io.IOException

/**
 * Audits an unpacked `libil2cpp.so` against the exact Il2CppApi symbol table declared in
 * `runtime/src/il2cpp/il2cpp_api.cpp` (6 required + 1 bootstrap + 22 optional = 28 symbols + il2cpp_init).
 */
object Il2CppSymbolAuditor {
    val REQUIRED_SYMBOLS: List<String> = listOf(
        "il2cpp_domain_get",
        "il2cpp_domain_assembly_open",
        "il2cpp_assembly_get_image",
        "il2cpp_class_from_name",
        "il2cpp_class_get_method_from_name",
        "il2cpp_string_new_utf16",
    )

    const val BOOTSTRAP_SYMBOL: String = "il2cpp_init"

    val OPTIONAL_SYMBOLS: List<String> = listOf(
        "il2cpp_class_get_methods",
        "il2cpp_class_get_fields",
        "il2cpp_class_get_field_from_name",
        "il2cpp_field_get_name",
        "il2cpp_field_get_offset",
        "il2cpp_class_get_parent",
        "il2cpp_class_get_element_class",
        "il2cpp_object_get_class",
        "il2cpp_class_array_element_size",
        "il2cpp_class_value_size",
        "il2cpp_class_instance_size",
        "il2cpp_resolve_icall",
        "il2cpp_string_new",
        "il2cpp_thread_attach",
        "il2cpp_method_get_pointer",
        "il2cpp_method_get_name",
        "il2cpp_method_get_param_count",
        "il2cpp_method_get_param_name",
        "il2cpp_gchandle_new",
        "il2cpp_gchandle_free",
        "il2cpp_array_new",
        "il2cpp_object_new",
    )

    @Serializable
    data class AuditReport(
        val file: String,
        val passed: Boolean,
        @SerialName("bootstrap_il2cpp_init_present") val bootstrapInitPresent: Boolean,
        @SerialName("required_resolved") val requiredResolved: Int,
        @SerialName("required_total") val requiredTotal: Int,
        @SerialName("optional_resolved") val optionalResolved: Int,
        @SerialName("optional_total") val optionalTotal: Int,
        @SerialName("total_resolved") val totalResolved: Int,
        @SerialName("total_checked") val totalChecked: Int,
        @SerialName("missing_required") val missingRequired: List<String>,
        @SerialName("missing_optional") val missingOptional: List<String>,
        @SerialName("total_exported_il2cpp_dynsyms") val totalExportedIl2CppDynsyms: Int,
    )

    fun audit(libIl2Cpp: File, readelfTool: String = "llvm-readelf"): AuditReport {
        require(libIl2Cpp.isFile) { "libil2cpp.so not found: ${libIl2Cpp.absolutePath}" }

        val proc = ProcessBuilder(readelfTool, "--dyn-syms", "-W", libIl2Cpp.absolutePath)
            .redirectErrorStream(false)
            .start()
        val stdout = proc.inputStream.bufferedReader().readText()
        val stderr = proc.errorStream.bufferedReader().readText()
        val exitCode = proc.waitFor()
        if (exitCode != 0) {
            throw IOException("$readelfTool failed (exit $exitCode): $stderr")
        }

        val exported = parseExportedDynamicSymbols(stdout)
        val missingRequired = REQUIRED_SYMBOLS.filter { it !in exported }
        val missingOptional = OPTIONAL_SYMBOLS.filter { it !in exported }
        val reqResolved = REQUIRED_SYMBOLS.size - missingRequired.size
        val optResolved = OPTIONAL_SYMBOLS.size - missingOptional.size
        val totalChecked = REQUIRED_SYMBOLS.size + OPTIONAL_SYMBOLS.size
        val totalResolved = reqResolved + optResolved

        return AuditReport(
            file = libIl2Cpp.name,
            passed = missingRequired.isEmpty(),
            bootstrapInitPresent = BOOTSTRAP_SYMBOL in exported,
            requiredResolved = reqResolved,
            requiredTotal = REQUIRED_SYMBOLS.size,
            optionalResolved = optResolved,
            optionalTotal = OPTIONAL_SYMBOLS.size,
            totalResolved = totalResolved,
            totalChecked = totalChecked,
            missingRequired = missingRequired,
            missingOptional = missingOptional,
            totalExportedIl2CppDynsyms = exported.count { it.startsWith("il2cpp_") },
        )
    }

    internal fun parseExportedDynamicSymbols(readelfOutput: String): Set<String> {
        val result = hashSetOf<String>()
        for (line in readelfOutput.lineSequence()) {
            val parts = line.trim().split(Regex("\\s+"))
            if (parts.size < 8) continue
            val bind = parts[4]
            val vis = parts[5]
            val ndx = parts[6]
            val name = parts[7].substringBefore('@')
            if (ndx != "UND" && vis == "DEFAULT" && (bind == "GLOBAL" || bind == "WEAK") && name.isNotEmpty()) {
                result += name
            }
        }
        return result
    }
}
