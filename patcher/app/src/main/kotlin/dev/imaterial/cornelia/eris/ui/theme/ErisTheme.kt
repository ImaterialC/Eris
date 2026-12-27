package dev.imaterial.cornelia.eris.ui.theme

import android.os.Build
import androidx.compose.foundation.isSystemInDarkTheme
import androidx.compose.material3.*
import androidx.compose.runtime.Composable
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalContext

@Composable
fun ErisTheme(content: @Composable () -> Unit) {
    val dark = isSystemInDarkTheme()
    val context = LocalContext.current
    val colors = when {
        Build.VERSION.SDK_INT >= 31 && dark -> dynamicDarkColorScheme(context)
        Build.VERSION.SDK_INT >= 31 -> dynamicLightColorScheme(context)
        dark -> darkColorScheme(primary = Color(0xFFFFCF85), onPrimary = Color(0xFF402B04),
            primaryContainer = Color(0xFF513D76), onPrimaryContainer = Color(0xFFF8EFFF),
            secondaryContainer = Color(0xFF62354E), background = Color(0xFF181427), surface = Color(0xFF181427))
        else -> lightColorScheme(primary = Color(0xFF6F417E), secondary = Color(0xFF91495B),
            primaryContainer = Color(0xFFFFE5BC), onPrimaryContainer = Color(0xFF422800),
            secondaryContainer = Color(0xFFFFD9E2), background = Color(0xFFFFF8F4), surface = Color(0xFFFFF8F4))
    }
    MaterialTheme(colorScheme = colors, content = content)
}
