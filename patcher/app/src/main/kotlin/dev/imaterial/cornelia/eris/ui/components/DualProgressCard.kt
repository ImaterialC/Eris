package dev.imaterial.cornelia.eris.ui.components

import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.tween
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.*
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import dev.imaterial.cornelia.eris.core.pack.PackProgress
import dev.imaterial.cornelia.eris.core.pack.PackProgressUnit

@OptIn(ExperimentalLayoutApi::class)
@Composable
internal fun DualProgressCard(step: PackProgress, modifier: Modifier = Modifier) {
    val known = step.detailTotal > 0
    val fraction = if (known) (step.detailCurrent.toFloat() / step.detailTotal).coerceIn(0f, 1f) else 0f
    val planned = step.stageTotal > 0
    val overall by animateFloatAsState(
        if (planned) (step.stageIndex - 1 + fraction) / step.stageTotal else 0f,
        animationSpec = tween(150, easing = LinearEasing), label = "Overall progress",
    )
    val counter = when (step.detailUnit) {
        PackProgressUnit.BYTES -> if (known) "%.1f / %.1f MB · %d%%".format(
            step.detailCurrent / 1e6, step.detailTotal / 1e6, (fraction * 100).toInt()
        ) else "%.1f MB".format(step.detailCurrent / 1e6)
        PackProgressUnit.FILES -> if (known) "%,d / %,d files".format(step.detailCurrent, step.detailTotal)
            else "%,d files".format(step.detailCurrent)
        PackProgressUnit.NONE -> ""
    }

    Card(modifier.widthIn(max = 640.dp).fillMaxWidth().padding(horizontal = 16.dp, vertical = 6.dp),
        shape = RoundedCornerShape(18.dp),
        colors = CardDefaults.cardColors(containerColor = Color(0xFF241B3B), contentColor = Color(0xFFF8EFFF))) {
        Column(Modifier.padding(horizontal = 16.dp, vertical = 12.dp),
            verticalArrangement = Arrangement.spacedBy(6.dp)) {
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                Text(step.title, Modifier.weight(1f), style = MaterialTheme.typography.titleSmall)
                Text("Stage ${step.stageIndex} / ${if (planned) step.stageTotal else "…"}",
                    fontFamily = FontFamily.Monospace, style = MaterialTheme.typography.labelMedium)
            }
            val bar = Modifier.fillMaxWidth().height(6.dp)
            val track = Color(0xFF483861)
            val purple = Color(0xFFC4A6FF)
            val gold = Color(0xFFFFCF85)
            if (planned) LinearProgressIndicator(progress = { overall }, modifier = bar, color = purple, trackColor = track)
            else LinearProgressIndicator(modifier = bar, color = purple, trackColor = track)
            FlowRow(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
                Text(step.stageLabel, Modifier.padding(end = 8.dp), style = MaterialTheme.typography.bodySmall)
                if (counter.isNotEmpty()) Text(counter, fontFamily = FontFamily.Monospace,
                    style = MaterialTheme.typography.labelSmall, color = gold)
            }
            if (known) LinearProgressIndicator(progress = { fraction }, modifier = bar, color = gold, trackColor = track)
            else LinearProgressIndicator(modifier = bar, color = gold, trackColor = track)
            if (step.detailText.isNotBlank()) {
                Text(step.detailText, maxLines = 1, overflow = TextOverflow.Ellipsis,
                    style = MaterialTheme.typography.bodySmall, color = Color(0xFFD4C6E7))
            }
        }
    }
}
