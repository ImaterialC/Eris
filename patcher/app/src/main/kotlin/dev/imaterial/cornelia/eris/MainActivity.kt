package dev.imaterial.cornelia.eris

import android.content.pm.ActivityInfo
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.viewModels
import androidx.compose.runtime.LaunchedEffect
import dev.imaterial.cornelia.eris.data.AppOrientation
import dev.imaterial.cornelia.eris.ui.ErisAppViewModel
import dev.imaterial.cornelia.eris.ui.ErisApp
import dev.imaterial.cornelia.eris.ui.theme.ErisTheme

class MainActivity : ComponentActivity() {
    private val vm by viewModels<ErisAppViewModel>()

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        applyOrientation(vm.appearance.orientation)
        enableEdgeToEdge()
        setContent {
            val orientation = vm.appearance.orientation
            LaunchedEffect(orientation) { applyOrientation(orientation) }
            ErisTheme(vm.appearance.themeMode, vm.appearance.dynamic) { ErisApp(vm) }
        }
    }

    private fun applyOrientation(orientation: AppOrientation) {
        val target = when (orientation) {
            AppOrientation.PORTRAIT -> ActivityInfo.SCREEN_ORIENTATION_PORTRAIT
            AppOrientation.AUTO -> ActivityInfo.SCREEN_ORIENTATION_UNSPECIFIED
        }
        if (requestedOrientation != target) requestedOrientation = target
    }
}
