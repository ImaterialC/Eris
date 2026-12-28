package dev.imaterial.cornelia.eris

import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.lifecycle.viewmodel.compose.viewModel
import dev.imaterial.cornelia.eris.ui.ErisAppViewModel
import dev.imaterial.cornelia.eris.ui.ErisApp
import dev.imaterial.cornelia.eris.ui.theme.ErisTheme

class MainActivity : ComponentActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge()
        setContent {
            val vm: ErisAppViewModel = viewModel()
            ErisTheme(vm.themeMode, vm.dynamic) { ErisApp(vm) }
        }
    }
}
