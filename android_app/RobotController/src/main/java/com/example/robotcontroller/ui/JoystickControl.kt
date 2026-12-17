package com.example.robotcontroller.ui

import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.Spring
import androidx.compose.animation.core.VectorConverter
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.spring
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.drawscope.DrawScope
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.launch
import kotlin.math.min

/**
 * An analogue thumb stick.
 *
 * Touching anywhere inside the pad engages it immediately -- there is no
 * movement threshold to cross first, which matters when the operator's thumb
 * lands off-centre in a hurry. Releasing springs the knob home and emits a
 * neutral reading in the same frame, so letting go always means stop.
 */
@Composable
fun JoystickControl(
    label: String,
    accent: Color,
    modifier: Modifier = Modifier,
    onChange: (JoystickGeometry.Polar) -> Unit,
) {
    val haptics = LocalHapticFeedback.current
    val scope = rememberCoroutineScope()
    val emit by rememberUpdatedState(onChange)

    val knob = remember { Animatable(Offset.Zero, Offset.VectorConverter) }
    var engaged by remember { mutableStateOf(false) }

    // Glow swells while the stick is held; purely a presence cue.
    val glow by animateFloatAsState(
        targetValue = if (engaged) 1f else 0f,
        animationSpec = spring(stiffness = Spring.StiffnessMediumLow),
        label = "joystick-glow",
    )

    Box(
        modifier = modifier
            .aspectRatio(1f)
            .semantics { contentDescription = label }
            .pointerInput(Unit) {
                awaitEachGesture {
                    val centre = Offset(size.width / 2f, size.height / 2f)
                    val travel = min(size.width, size.height) / 2f * KNOB_TRAVEL_FRACTION

                    fun report(position: Offset) {
                        val raw = position - centre
                        val clamped = raw.clampTo(travel)
                        scope.launch { knob.snapTo(clamped) }
                        emit(JoystickGeometry.fromOffset(clamped.x, clamped.y, travel))
                    }

                    val down = awaitFirstDown(requireUnconsumed = false)
                    engaged = true
                    haptics.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                    down.consume()
                    report(down.position)

                    while (true) {
                        val event = awaitPointerEvent()
                        val change = event.changes.firstOrNull { it.id == down.id } ?: break
                        if (!change.pressed) break
                        change.consume()
                        report(change.position)
                    }

                    engaged = false
                    // Emit neutral before the animation, not after it: the
                    // machine must stop the instant the thumb lifts, not when
                    // the knob finishes sliding home.
                    emit(JoystickGeometry.Polar.CENTRE)
                    haptics.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                    scope.launch {
                        knob.animateTo(
                            Offset.Zero,
                            spring(
                                dampingRatio = Spring.DampingRatioMediumBouncy,
                                stiffness = Spring.StiffnessMedium,
                            ),
                        )
                    }
                }
            },
    ) {
        Canvas(modifier = Modifier.fillMaxSize()) {
            val centre = Offset(size.width / 2f, size.height / 2f)
            val travel = min(size.width, size.height) / 2f * KNOB_TRAVEL_FRACTION
            drawPad(centre = centre, travel = travel, accent = accent, glow = glow)
            drawKnob(centre = centre + knob.value, travel = travel, accent = accent, glow = glow)
        }
    }
}

private fun DrawScope.drawPad(centre: Offset, travel: Float, accent: Color, glow: Float) {
    val outer = travel * 1.28f

    // Dished base: lighter toward the rim so the pad reads as recessed.
    drawCircle(
        brush = Brush.radialGradient(
            colors = listOf(
                accent.copy(alpha = 0.05f + 0.07f * glow),
                Color.Black.copy(alpha = 0.28f),
            ),
            center = centre,
            radius = outer,
        ),
        radius = outer,
        center = centre,
    )
    drawCircle(
        color = accent.copy(alpha = 0.22f + 0.30f * glow),
        radius = outer,
        center = centre,
        style = Stroke(width = 2.dp.toPx()),
    )

    // Travel limit, where the knob stops.
    drawCircle(
        color = accent.copy(alpha = 0.14f),
        radius = travel,
        center = centre,
        style = Stroke(width = 1.dp.toPx()),
    )

    // Dead zone, so the operator can see why small movements do nothing.
    drawCircle(
        color = accent.copy(alpha = 0.10f),
        radius = travel * JoystickGeometry.DEAD_ZONE,
        center = centre,
    )

    // Cardinal ticks: up is the firmware's zero degrees.
    val tick = travel * 0.10f
    listOf(
        Offset(0f, -1f), Offset(0f, 1f), Offset(-1f, 0f), Offset(1f, 0f),
    ).forEach { direction ->
        drawLine(
            color = accent.copy(alpha = 0.30f),
            start = centre + direction * (outer - tick),
            end = centre + direction * outer,
            strokeWidth = 2.dp.toPx(),
        )
    }
}

private fun DrawScope.drawKnob(centre: Offset, travel: Float, accent: Color, glow: Float) {
    val knobRadius = travel * 0.42f

    if (glow > 0f) {
        drawCircle(
            brush = Brush.radialGradient(
                colors = listOf(accent.copy(alpha = 0.30f * glow), Color.Transparent),
                center = centre,
                radius = knobRadius * 2.2f,
            ),
            radius = knobRadius * 2.2f,
            center = centre,
        )
    }

    drawCircle(
        brush = Brush.radialGradient(
            colors = listOf(accent, accent.copy(alpha = 0.72f)),
            center = centre - Offset(knobRadius * 0.3f, knobRadius * 0.3f),
            radius = knobRadius * 1.6f,
        ),
        radius = knobRadius,
        center = centre,
    )
    drawCircle(
        color = Color.White.copy(alpha = 0.16f + 0.2f * glow),
        radius = knobRadius,
        center = centre,
        style = Stroke(width = 1.5.dp.toPx()),
    )
}

/** Shortens an offset to at most [limit] without changing its direction. */
private fun Offset.clampTo(limit: Float): Offset {
    val length = getDistance()
    return if (length <= limit || length == 0f) this else this * (limit / length)
}

/** Fraction of the pad radius the knob centre may travel. */
private const val KNOB_TRAVEL_FRACTION = 0.72f
