package dev.imaterial.cornelia.eris.core.pack

enum class PackProgressUnit { NONE, BYTES, FILES }

/** Stages are one-based. A zero total means discovery is still in progress. */
data class PackProgress(
    val title: String,
    val stageIndex: Int,
    val stageTotal: Int,
    val stageLabel: String,
    val detailCurrent: Long = 0,
    val detailTotal: Long = 0,
    val detailUnit: PackProgressUnit = PackProgressUnit.NONE,
    val detailText: String = "",
) {
    companion object {
        const val INSTALL = "Installing translation pack"
    }
}
