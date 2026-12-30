package dev.imaterial.cornelia.eris.installer

import dev.imaterial.cornelia.eris.core.source.GameApks
import dev.imaterial.cornelia.eris.installer.SignaturePreflightCheck.*
import org.junit.Assert.assertEquals
import org.junit.Test

class SignaturePreflightCheckTest {
    @Test fun currentCertificateControlsTheTrackEvenWithoutLocalMaterial() {
        val local = "a".repeat(64)
        val game = "b".repeat(64)
        val stock = GameApks.CYGAMES_JP_SHA256
        fun route(cert: String?, key: String? = null, pin: String = game) =
            SignaturePreflightCheck.classify(cert, key, pin)
        assertEquals(NotInstalled, route(null))
        assertEquals(TrackAMatch, route(local.uppercase(), local))
        assertEquals(TrackBMatch, route(game))
        assertEquals(TrackBMatch, route(game, game))
        assertEquals(StockCygamesJp, route(stock, stock, stock))
        assertEquals(IncompatibleOther, route(local))
        assertEquals(IncompatibleOther, route(game, local, ""))
        assertEquals(IncompatibleOther, route("", ""))
        assertEquals(listOf(NotInstalled, TrackAMatch), SignaturePreflightCheck.entries.filter { it.localInstallAllowed })
    }
}
