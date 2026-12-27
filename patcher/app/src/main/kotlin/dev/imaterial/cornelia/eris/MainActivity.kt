package dev.imaterial.cornelia.eris

import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import dev.imaterial.cornelia.eris.ui.ErisApp
import dev.imaterial.cornelia.eris.ui.theme.ErisTheme

class MainActivity : ComponentActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge()
        setContent { ErisTheme { ErisApp() } }
    }
}
