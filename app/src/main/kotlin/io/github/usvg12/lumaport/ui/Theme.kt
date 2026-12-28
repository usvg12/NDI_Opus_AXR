package io.github.usvg12.lumaport.ui

import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.LocalContentColor
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Shapes
import androidx.compose.material3.Typography
import androidx.compose.material3.darkColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp

// Neutral greys, because anything with a tint next to a picture changes how its colours look.
private val Greys = darkColorScheme(
    primary = Color(0xFFFFCA6B), onPrimary = Color(0xFF2A1C00),
    primaryContainer = Color(0xFF47361A), onPrimaryContainer = Color(0xFFFFE3B3),
    secondary = Color(0xFFCDD0D5), onSecondary = Color(0xFF1B1C1E),
    secondaryContainer = Color(0xFF383A3E), onSecondaryContainer = Color(0xFFF1F1F2),
    tertiary = Color(0xFFCDD0D5), onTertiary = Color(0xFF1B1C1E),
    background = Color(0xFF131415), onBackground = Color(0xFFF1F1F2),
    surface = Color(0xFF18191A), onSurface = Color(0xFFF1F1F2),
    surfaceVariant = Color(0xFF2A2B2D), onSurfaceVariant = Color(0xFFB9BBBE),
    surfaceContainerLowest = Color(0xFF0E0F10), surfaceContainerLow = Color(0xFF1C1D1F), surfaceContainer = Color(0xFF212224),
    surfaceContainerHigh = Color(0xFF292A2C), surfaceContainerHighest = Color(0xFF333437),
    outline = Color(0xFF6B6D71), outlineVariant = Color(0xFF383A3D),
    error = Color(0xFFFFB4A8), onError = Color(0xFF5F1410), errorContainer = Color(0xFF55201A), onErrorContainer = Color(0xFFFFDAD4),
)

/** Colours whose meaning is fixed in television. Used for nothing else. */
object Signal {
    val Live = Color(0xFF7ED99A)
    val Caution = Color(0xFFFFB95C)
    val Program = Color(0xFFE5322D)
    val Preview = Color(0xFF1E9E4A)
}

private val Corners = Shapes(
    extraSmall = RoundedCornerShape(8.dp), small = RoundedCornerShape(12.dp), medium = RoundedCornerShape(16.dp),
    large = RoundedCornerShape(24.dp), extraLarge = RoundedCornerShape(32.dp),
)

private val Type = Typography().run {
    copy(titleLarge = titleLarge.copy(fontWeight = FontWeight.SemiBold), titleMedium = titleMedium.copy(fontWeight = FontWeight.SemiBold))
}

@Composable
fun LumaPortTheme(content: @Composable () -> Unit) = MaterialTheme(Greys, shapes = Corners, typography = Type) {
    // Material only knows which text goes with its own colours, and assumes black elsewhere.
    CompositionLocalProvider(LocalContentColor provides Greys.onSurface, content)
}
