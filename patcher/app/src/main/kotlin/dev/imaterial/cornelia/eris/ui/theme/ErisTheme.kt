package dev.imaterial.cornelia.eris.ui.theme

import android.app.Activity
import android.os.Build
import androidx.compose.foundation.isSystemInDarkTheme
import androidx.compose.material3.*
import androidx.compose.runtime.Composable
import androidx.compose.runtime.SideEffect
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalView
import androidx.core.view.WindowCompat
import dev.imaterial.cornelia.eris.data.ThemeMode

private val twilight = darkColorScheme(
    background = Color(0xFF120E1D), surface = Color(0xFF120E1D),
    surfaceContainerLow = Color(0xFF181327), surfaceContainer = Color(0xFF201A34),
    surfaceContainerHigh = Color(0xFF2A2244), surfaceContainerHighest = Color(0xFF362C50),
    primary = Color(0xFFC084FC), onPrimary = Color(0xFF24083F),
    primaryContainer = Color(0xFF4C2A78), onPrimaryContainer = Color(0xFFF3E8FF),
    secondary = Color(0xFFF472B6), onSecondary = Color(0xFF3B0722),
    secondaryContainer = Color(0xFF5A2444), onSecondaryContainer = Color(0xFFFCE7F3),
    outline = Color(0xFF4A3F6B), error = Color(0xFFFB7185)
)
private val lavender = lightColorScheme(
    background = Color(0xFFF7F3FF), surface = Color(0xFFF7F3FF),
    surfaceContainer = Color.White, primary = Color(0xFF7C3AED),
    primaryContainer = Color(0xFFEDE0FF), onPrimaryContainer = Color(0xFF361462),
    secondary = Color(0xFF9F2461), secondaryContainer = Color(0xFFFFD9EB)
)

@Composable
fun ErisTheme(mode: ThemeMode, dynamic: Boolean, content: @Composable () -> Unit) {
    val dark = when (mode) {
        ThemeMode.DARK -> true
        ThemeMode.LIGHT -> false
        ThemeMode.SYSTEM -> isSystemInDarkTheme()
    }
    val context = LocalContext.current
    val view = LocalView.current
    SideEffect {
        (context as? Activity)?.let {
            WindowCompat.getInsetsController(it.window, view).apply {
                isAppearanceLightStatusBars = !dark
                isAppearanceLightNavigationBars = !dark
            }
        }
    }
    val colors = when {
        dynamic && Build.VERSION.SDK_INT >= 31 && dark -> dynamicDarkColorScheme(context)
        dynamic && Build.VERSION.SDK_INT >= 31 -> dynamicLightColorScheme(context)
        dark -> twilight
        else -> lavender
    }
    MaterialTheme(colorScheme = colors, content = content)
}
