package com.ubvy.voice

import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.FastOutSlowInEasing
import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.RepeatMode
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.spring
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.size
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlin.math.PI
import kotlin.math.cos
import kotlin.math.sin

@Composable
fun VoiceOrbCanvas(
    engineState: String,
    sessionActive: Boolean,
    isLoadingModels: Boolean,
    isReady: Boolean,
    audioLevel: Float,
    onTapOrb: () -> Unit,
    modifier: Modifier = Modifier
) {
    val smoothLevel by animateFloatAsState(
        targetValue = audioLevel.coerceIn(0f, 1f),
        animationSpec = spring(dampingRatio = 0.65f, stiffness = 420f),
        label = "orb_rms"
    )

    val transition = rememberInfiniteTransition(label = "orb_anim")
    val phase by transition.animateFloat(
        initialValue = 0f,
        targetValue = (2.0 * PI).toFloat(),
        animationSpec = infiniteRepeatable(
            animation = tween(durationMillis = 3200, easing = LinearEasing),
            repeatMode = RepeatMode.Restart
        ),
        label = "orb_phase"
    )
    val breathe by transition.animateFloat(
        initialValue = 0f,
        targetValue = 1f,
        animationSpec = infiniteRepeatable(
            animation = tween(durationMillis = 1900, easing = FastOutSlowInEasing),
            repeatMode = RepeatMode.Reverse
        ),
        label = "orb_breathe"
    )

    val primaryColor by animateColorAsState(
        targetValue = when {
            isLoadingModels -> Color(0xFFF59E0B)
            !isReady -> Color(0xFF475569)
            !sessionActive -> Color(0xFF38BDF8)
            engineState == "speaking" -> Color(0xFF8B5CF6)
            engineState == "thinking" -> Color(0xFFF59E0B)
            engineState == "cooldown" -> Color(0xFF0EA5E9)
            else -> Color(0xFF14B8A6)
        },
        animationSpec = tween(250),
        label = "orb_primary_color"
    )

    val secondaryColor by animateColorAsState(
        targetValue = when {
            !sessionActive -> Color(0xFF3B82F6)
            engineState == "speaking" -> Color(0xFF6366F1)
            engineState == "thinking" -> Color(0xFFFBBF24)
            engineState == "cooldown" -> Color(0xFF38BDF8)
            else -> Color(0xFF06B6D4)
        },
        animationSpec = tween(250),
        label = "orb_secondary_color"
    )

    val stateTitle = when {
        isLoadingModels -> "Loading voice engine..."
        !isReady -> "Setup needed"
        !sessionActive -> "Tap to talk"
        engineState == "speaking" -> "Speaking • tap to interrupt"
        engineState == "thinking" -> "Thinking..."
        engineState == "cooldown" -> "Listening..."
        else -> "Listening..."
    }

    Column(
        horizontalAlignment = Alignment.CenterHorizontally,
        modifier = modifier
    ) {
        Box(
            contentAlignment = Alignment.Center,
            modifier = Modifier
                .size(236.dp)
                .clickable(
                    interactionSource = remember { MutableInteractionSource() },
                    indication = null,
                    enabled = isReady && !isLoadingModels,
                    onClick = onTapOrb
                )
        ) {
            Canvas(modifier = Modifier.fillMaxSize()) {
                val cx = size.width / 2f
                val cy = size.height / 2f
                val maxR = size.minDimension * 0.44f
                val activeBoost = when {
                    !sessionActive -> breathe * 0.05f
                    engineState == "thinking" -> 0.04f + breathe * 0.04f
                    else -> smoothLevel * 0.24f + breathe * 0.03f
                }

                // Soft ambient outer halo
                val haloR = maxR * (1.02f + activeBoost * 0.9f)
                drawCircle(
                    brush = Brush.radialGradient(
                        colors = listOf(
                            primaryColor.copy(alpha = 0.28f),
                            secondaryColor.copy(alpha = 0.10f),
                            Color.Transparent
                        ),
                        center = Offset(cx, cy),
                        radius = haloR
                    ),
                    radius = haloR,
                    center = Offset(cx, cy)
                )

                // Outer fluid harmonic waveform ring (active when listening or speaking)
                val waveCount = if (engineState == "speaking") 2 else 1
                for (layer in 0 until waveCount) {
                    val path = Path()
                    val steps = 96
                    val baseRingR = maxR * (0.64f + layer * 0.09f + activeBoost * 0.45f)
                    val amp = when {
                        !sessionActive -> 1.5f
                        engineState == "thinking" -> 2.5f
                        else -> 4f + smoothLevel * 22f * (1f + layer * 0.3f)
                    }
                    val freq = if (engineState == "speaking") 5f else 4f
                    val layerPhase = phase * (if (layer == 0) 1f else -1.35f) + layer * 1.1f

                    for (i in 0..steps) {
                        val theta = (i.toFloat() / steps) * (2.0 * PI).toFloat()
                        val mod = sin(theta * freq + layerPhase) * cos(theta * 2f - layerPhase * 0.7f)
                        val r = baseRingR + mod * amp
                        val x = cx + cos(theta) * r
                        val y = cy + sin(theta) * r
                        if (i == 0) path.moveTo(x, y) else path.lineTo(x, y)
                    }
                    path.close()

                    drawPath(
                        path = path,
                        brush = Brush.linearGradient(
                            colors = listOf(
                                primaryColor.copy(alpha = 0.75f - layer * 0.25f),
                                secondaryColor.copy(alpha = 0.55f - layer * 0.20f)
                            )
                        ),
                        style = Stroke(width = if (layer == 0) 3.5f else 2.0f)
                    )
                }

                // Thinking spinner shimmer arc
                if (engineState == "thinking" || isLoadingModels) {
                    val arcSize = maxR * 1.48f
                    val sweepStart = (phase * 180f / PI.toFloat()) % 360f
                    drawArc(
                        color = primaryColor.copy(alpha = 0.90f),
                        startAngle = sweepStart,
                        sweepAngle = 110f,
                        useCenter = false,
                        topLeft = Offset(cx - arcSize / 2f, cy - arcSize / 2f),
                        size = androidx.compose.ui.geometry.Size(arcSize, arcSize),
                        style = Stroke(width = 5f, cap = StrokeCap.Round)
                    )
                }

                // Inner glowing core orb
                val coreR = maxR * (0.46f + activeBoost * 0.35f)
                drawCircle(
                    brush = Brush.radialGradient(
                        colors = listOf(
                            Color.White.copy(alpha = if (sessionActive) 0.92f else 0.75f),
                            primaryColor.copy(alpha = 0.90f),
                            secondaryColor.copy(alpha = 0.78f)
                        ),
                        center = Offset(cx - coreR * 0.22f, cy - coreR * 0.22f),
                        radius = coreR * 1.25f
                    ),
                    radius = coreR,
                    center = Offset(cx, cy)
                )
            }
        }

        Spacer(modifier = Modifier.height(8.dp))

        Text(
            text = stateTitle,
            color = Color(0xFFE5E7EB),
            fontSize = 16.sp,
            fontWeight = FontWeight.Medium,
            maxLines = 1,
            softWrap = false
        )
    }
}
