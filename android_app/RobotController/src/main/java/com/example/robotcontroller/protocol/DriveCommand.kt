package com.example.robotcontroller.protocol

import java.util.Locale

/**
 * A single joystick frame, as specified by `docs/ble-protocol.md`.
 *
 * Deliberately free of Android imports so the wire format can be covered by
 * plain JVM unit tests -- the encoding is the one part of this app that has to
 * agree byte-for-byte with the firmware, and it is the cheapest part to verify.
 *
 * Values are clamped rather than rejected. The firmware *drops* a frame whose
 * fields fall outside range and feeds its data watchdog only on valid frames,
 * so letting a marginally out-of-range value through would not merely lose one
 * update -- it would stop the machine 2 s later. Clamping keeps the stream
 * valid and degrades gracefully at the limits.
 */
data class DriveCommand(
    val speed: Float,
    val angle: Float,
    val rotation: Float,
) {
    /**
     * Renders the frame exactly as the firmware's
     * `sscanf(buf, "<1,%f>\n<2,%f>\n<3,%f>", ...)` expects it.
     *
     * [Locale.US] is not optional: under a German or French locale the default
     * would emit "12,34", and `%f` stops at the comma -- the firmware would
     * read 12 and then fail the field count, silently dropping every frame.
     */
    fun encode(): String =
        String.format(Locale.US, FORMAT, speed, angle, rotation)

    val isNeutral: Boolean
        get() = speed == 0f && angle == 0f && rotation == 0f

    companion object {
        const val SPEED_MAX = 100f
        const val ANGLE_MAX = 180f
        const val ROTATION_MAX = 100f

        /** Mirrors JOYSTICK_*_MAX in esp32c3_software/main/ble_server.c. */
        private const val FORMAT = "<1,%.2f>\n<2,%.2f>\n<3,%.2f>"

        val NEUTRAL = DriveCommand(0f, 0f, 0f)

        /**
         * Builds a frame from raw joystick output, clamping each field into the
         * range the firmware accepts. Non-finite input becomes 0: `sscanf("%f")`
         * happily parses "nan" and "inf", and the firmware casts to int32 later,
         * so those values must never reach the wire.
         */
        fun of(speed: Float, angle: Float, rotation: Float) = DriveCommand(
            speed = clamp(speed, 0f, SPEED_MAX),
            angle = clamp(angle, -ANGLE_MAX, ANGLE_MAX),
            rotation = clamp(rotation, -ROTATION_MAX, ROTATION_MAX),
        )

        private fun clamp(value: Float, min: Float, max: Float): Float =
            if (!value.isFinite()) 0f else value.coerceIn(min, max)
    }
}
