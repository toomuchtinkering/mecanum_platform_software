package com.example.robotcontroller.protocol

/**
 * Status the robot reports back, as specified by `docs/ble-protocol.md`.
 *
 * Every field is optional. The firmware omits the battery when no divider is
 * fitted, and omits a driver that has not answered over UART, so absence means
 * "not reporting" rather than "zero" -- a distinction worth keeping when the
 * value is a temperature.
 */
data class Telemetry(
    val batteryVolts: Float?,
    val drivers: List<DriverStatus>,
) {
    val battery: BatteryStatus? get() = batteryVolts?.let { BatteryStatus.of(it) }

    fun driver(index: Int): DriverStatus? = drivers.firstOrNull { it.index == index }

    companion object {
        fun parse(frame: String): Telemetry? {
            val volts = BATTERY.find(frame)
                ?.groupValues?.get(1)
                ?.toFloatOrNull()
                ?.takeIf { it.isFinite() && it >= 0f }

            val drivers = DRIVER.findAll(frame).mapNotNull { match ->
                val index = match.groupValues[1].toIntOrNull() ?: return@mapNotNull null
                val band = match.groupValues[2].toIntOrNull() ?: return@mapNotNull null
                val faults = match.groupValues[3].toIntOrNull(radix = 16) ?: return@mapNotNull null
                DriverStatus(
                    index = index,
                    band = TemperatureBand.of(band),
                    faults = faults,
                )
            }.toList()

            // A frame carrying neither is not telemetry -- report nothing rather
            // than an empty reading that would look like healthy silence.
            if (volts == null && drivers.isEmpty()) return null
            return Telemetry(batteryVolts = volts, drivers = drivers)
        }

        private val BATTERY = Regex("""<V,(-?\d+(?:\.\d+)?)>""")
        private val DRIVER = Regex("""<T,(\d+),(\d+),([0-9A-Fa-f]{2})>""")
    }
}

/**
 * One stepper driver's state.
 *
 * [faults] is `DRV_STATUS[7:0]` verbatim, which is exactly the eight fault
 * flags on a TMC2209 — carried as a byte rather than re-encoded field by field.
 */
data class DriverStatus(
    val index: Int,
    val band: TemperatureBand,
    val faults: Int,
) {
    /** Name matching the stepper order in stepper_control.c. */
    val label: String get() = WHEELS.getOrElse(index) { "#$index" }

    /**
     * Open load is deliberately excluded: the TMC2209 asserts it routinely at
     * standstill and low speed, so treating it as a fault would mean a warning
     * light that is on almost all the time and therefore ignored.
     */
    val hasFault: Boolean get() = (faults and SERIOUS_MASK) != 0

    val isOverTemperature: Boolean get() = (faults and OT) != 0
    val isShorted: Boolean get() = (faults and (S2GA or S2GB or S2VSA or S2VSB)) != 0
    val isOpenLoad: Boolean get() = (faults and (OLA or OLB)) != 0

    companion object {
        private val WHEELS = listOf("FR", "FL", "RL", "RR")

        const val OTPW = 1 shl 0
        const val OT = 1 shl 1
        const val S2GA = 1 shl 2
        const val S2GB = 1 shl 3
        const val S2VSA = 1 shl 4
        const val S2VSB = 1 shl 5
        const val OLA = 1 shl 6
        const val OLB = 1 shl 7

        private const val SERIOUS_MASK = OTPW or OT or S2GA or S2GB or S2VSA or S2VSB
    }
}

/**
 * Driver temperature, as a band.
 *
 * The TMC2209 reports no absolute temperature — only four comparators against
 * fixed thresholds — so five bands is the whole resolution available.
 */
enum class TemperatureBand(val label: String) {
    OK("< 120 °C"),
    T120("≥ 120 °C"),
    T143("≥ 143 °C"),
    T150("≥ 150 °C"),
    T157("≥ 157 °C"),
    ;

    companion object {
        /** Anything beyond the known bands clamps to the hottest, not to OK. */
        fun of(value: Int): TemperatureBand =
            entries.getOrElse(value) { if (value < 0) OK else T157 }
    }
}

/**
 * Battery state for a 3S lithium pack.
 *
 * Per-cell rather than per-pack figures, because the cell chemistry is what
 * sets them: 3.5 V/cell is where a LiPo's discharge curve turns steeply
 * downward and 3.3 V/cell is close enough to damage to stop driving. Change
 * [CELLS] if the pack changes and the thresholds follow.
 */
enum class BatteryStatus {
    OK,
    WARNING,
    CRITICAL,
    ;

    companion object {
        const val CELLS = 3

        const val WARNING_VOLTS_PER_CELL = 3.50f
        const val CRITICAL_VOLTS_PER_CELL = 3.30f

        val WARNING_VOLTS = WARNING_VOLTS_PER_CELL * CELLS   // 10.50 V
        val CRITICAL_VOLTS = CRITICAL_VOLTS_PER_CELL * CELLS // 9.90 V

        /** Nominal full charge, used only to scale the display bar. */
        val FULL_VOLTS = 4.20f * CELLS                       // 12.60 V

        fun of(volts: Float): BatteryStatus = when {
            volts <= CRITICAL_VOLTS -> CRITICAL
            volts <= WARNING_VOLTS -> WARNING
            else -> OK
        }
    }
}
