package dev.imaterial.cornelia.eris.ui.components

import androidx.compose.animation.AnimatedVisibility
import androidx.compose.foundation.*
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.*
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import dev.imaterial.cornelia.eris.BuildConfig
import dev.imaterial.cornelia.eris.R
import dev.imaterial.cornelia.eris.installer.GAME
import dev.imaterial.cornelia.eris.installer.SignaturePreflightCheck
import dev.imaterial.cornelia.eris.ui.ErisAppViewModel

private val astral = Brush.horizontalGradient(listOf(Color(0xFF7C3AED), Color(0xFFA855F7), Color(0xFFC084FC)))
private val action = Brush.horizontalGradient(listOf(Color(0xFF6530D4), Color(0xFF9032CB)))

@Composable
fun CollapsibleGradientCard(
    title: String,
    initiallyExpanded: Boolean = true,
    content: @Composable ColumnScope.() -> Unit
) {
    var expanded by rememberSaveable { mutableStateOf(initiallyExpanded) }
    Card(Modifier.fillMaxWidth(), shape = RoundedCornerShape(20.dp),
        colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surfaceContainer)) {
        Row(Modifier.fillMaxWidth().background(astral)
            .semantics { heading(); stateDescription = if (expanded) "Expanded" else "Collapsed" }
            .clickable(role = Role.Button) { expanded = !expanded }
            .heightIn(min = 48.dp).padding(horizontal = 16.dp, vertical = 6.dp),
            verticalAlignment = Alignment.CenterVertically) {
            Text("✦", color = Color.White)
            Text(title, Modifier.weight(1f).padding(horizontal = 10.dp), color = Color.White,
                style = MaterialTheme.typography.titleSmall, fontWeight = FontWeight.Bold)
            Text("✧", color = Color.White.copy(alpha = 0.45f), style = MaterialTheme.typography.headlineSmall)
            Text(if (expanded) "−" else "+", Modifier.padding(start = 12.dp),
                color = Color(0xFF24083F), style = MaterialTheme.typography.titleLarge)
        }
        AnimatedVisibility(visible = expanded) {
            Column(Modifier.fillMaxWidth().padding(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp),
                content = content)
        }
    }
}

@Composable
fun GradientPillButton(label: String, modifier: Modifier = Modifier, enabled: Boolean = true, onClick: () -> Unit) {
    Surface(onClick = onClick, enabled = enabled, shape = CircleShape, color = Color.Transparent,
        modifier = modifier.alpha(if (enabled) 1f else 0.45f)) {
        Box(Modifier.background(action).heightIn(min = 48.dp).padding(horizontal = 18.dp, vertical = 8.dp),
            contentAlignment = Alignment.Center) {
            Text(label, color = Color.White, style = MaterialTheme.typography.labelLarge, textAlign = TextAlign.Center)
        }
    }
}

@Composable
fun LaunchGameFab(vm: ErisAppViewModel) {
    val context = LocalContext.current
    val missing = vm.signature == SignaturePreflightCheck.NotInstalled
    FloatingActionButton(
        onClick = {
            vm.attempt {
                val intent = if (missing) null else context.packageManager.getLaunchIntentForPackage(GAME)
                if (intent == null) vm.message = "Install Priconne JP to launch the game."
                else context.startActivity(intent)
            }
        },
        modifier = Modifier.alpha(if (missing) 0.5f else 1f).semantics {
            contentDescription = "Launch Priconne JP"
            if (missing) disabled()
        },
        shape = CircleShape, containerColor = MaterialTheme.colorScheme.primaryContainer
    ) {
        Box(Modifier.size(56.dp).background(action), contentAlignment = Alignment.Center) {
            Text("›", color = Color.White, style = MaterialTheme.typography.headlineLarge)
        }
    }
}

@Composable
fun SplashOverlay(skip: () -> Unit) {
    BoxWithConstraints(Modifier.fillMaxSize().background(Color(0xFF120E1D))
        .clickable(onClickLabel = "Skip introduction", onClick = skip)) {
        Image(painterResource(R.drawable.splash_eris), null, Modifier.fillMaxSize(),
            contentScale = if (maxWidth > maxHeight * 0.65f) ContentScale.Fit else ContentScale.Crop,
            alignment = Alignment.TopCenter)
        Box(Modifier.fillMaxSize().background(Brush.verticalGradient(
            0f to Color.Transparent, 0.5f to Color(0x224C2A78), 1f to Color(0xFF120E1D))))
        Column(Modifier.align(Alignment.BottomCenter).safeDrawingPadding().padding(28.dp),
            horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.spacedBy(12.dp)) {
            Text(stringResource(R.string.app_name), color = Color.White,
                style = MaterialTheme.typography.headlineSmall, textAlign = TextAlign.Center)
            Surface(shape = CircleShape, color = Color(0xFF4C2A78)) {
                Text("v${BuildConfig.VERSION_NAME}   ·   Runtime ${BuildConfig.ERIS_RUNTIME_VERSION}",
                    Modifier.padding(horizontal = 14.dp, vertical = 6.dp), color = Color.White,
                    style = MaterialTheme.typography.labelMedium)
            }
            LinearProgressIndicator(Modifier.widthIn(max = 180.dp))
        }
    }
}
