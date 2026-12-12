package com.example.revrelay

import kotlin.math.abs
import kotlin.math.exp
import kotlin.math.ln
import kotlin.math.roundToInt

/**
 * Works out the gear from RPM / speed. In a given gear that ratio is fixed, so steady riding
 * builds one cluster per gear. The clusters are learned from riding (no gearbox data needed)
 * and kept between rides.
 *
 * Gears are only reported once all [gears] clusters have been found, because with fewer
 * the numbering is ambiguous (for example 3rd-5th found but not 1st-2nd).
 */
class GearEstimator(private val gears: Int = 5) {

    companion object {
        private val LN_MIN = ln(10.0)       // ratio = rpm per km/h; covers top gear at speed
        private val LN_MAX = ln(400.0)      // ...to 1st gear at walking pace
        private const val BIN = 0.015       // 1.5 % wide bins in log space
        val BINS = ((LN_MAX - LN_MIN) / BIN).toInt() + 1

        const val MIN_KMH = 15.0            // below this: neutral / clutch / too coarse
        const val MIN_RPM = 1200
        private const val STEADY_SPREAD = 0.05   // last 3 ratios within 5 % = steady riding
        private const val MIN_PEAK = 8.0         // samples needed before a cluster counts as a gear
        private val MIN_SEPARATION = ln(1.10)    // gears are at least 10 % apart
        private val MATCH = ln(1.06)             // within 6 % of a cluster = in that gear
        private const val DECAY = 0.9995         // slowly forget old data (e.g. after a sprocket change)
    }

    private val bins = DoubleArray(BINS)
    private val recent = ArrayDeque<Double>()
    private var learnedSinceUpdate = 0
    private var candidate = 0
    private var candidateCount = 0

    /** Ratios (rpm per km/h) of the learned gears, 1st gear first. Empty until all are found. */
    var centers: List<Double> = emptyList()
        private set

    /** How many distinct gears have been seen so far (0..gears). */
    var gearsFound = 0
        private set

    /** Gear currently shown, 0 = unknown (clutch in, changing gear, too slow, or still learning). */
    var gear = 0
        private set

    /** Feed one RPM + speed pair taken at the same moment. Returns the current gear (0 = unknown). */
    fun addSample(rpm: Int, kmh: Double): Int {
        if (kmh < MIN_KMH || rpm < MIN_RPM) {
            recent.clear()
            setGear(0)
            return gear
        }
        val lr = ln(rpm / kmh)
        recent.addLast(lr)
        while (recent.size > 3) recent.removeFirst()

        // Learn only from steady riding: accelerating, braking or slipping the clutch makes
        // the ratio wander (GPS speed also lags), which would smear the clusters.
        if (recent.size == 3 && (recent.max() - recent.min()) <= STEADY_SPREAD) learn(lr)

        setGear(classify(lr))
        return gear
    }

    private fun learn(lr: Double) {
        val i = ((lr - LN_MIN) / BIN).roundToInt()
        if (i !in bins.indices) return
        for (k in bins.indices) bins[k] *= DECAY
        bins[i] += 1.0
        if (++learnedSinceUpdate >= 10) {
            learnedSinceUpdate = 0
            updateCenters()
        }
    }

    /** Finds the strongest well-separated peaks in the (lightly smoothed) histogram. */
    private fun updateCenters() {
        val smooth = DoubleArray(BINS) { i ->
            (if (i > 0) bins[i - 1] else 0.0) * 0.5 + bins[i] + (if (i < BINS - 1) bins[i + 1] else 0.0) * 0.5
        }
        val peaks = ArrayList<Int>()
        for (i in smooth.indices) {
            val left = if (i > 0) smooth[i - 1] else 0.0
            val right = if (i < BINS - 1) smooth[i + 1] else 0.0
            if (smooth[i] >= MIN_PEAK && smooth[i] >= left && smooth[i] > right) peaks += i
        }
        // Strongest first; drop any peak too close to a stronger one.
        val chosen = ArrayList<Int>()
        for (p in peaks.sortedByDescending { smooth[it] }) {
            if (chosen.none { abs(it - p) * BIN < MIN_SEPARATION }) chosen += p
            if (chosen.size == gears) break
        }
        gearsFound = chosen.size
        centers = if (chosen.size == gears) {
            // Refine each peak to the weighted mean of its neighbourhood; 1st gear = highest ratio.
            chosen.map { refine(it) }.sortedDescending()
        } else {
            emptyList()
        }
    }

    private fun refine(peak: Int): Double {
        var sum = 0.0
        var w = 0.0
        for (k in (peak - 2)..(peak + 2)) {
            if (k !in bins.indices) continue
            sum += bins[k] * (LN_MIN + k * BIN)
            w += bins[k]
        }
        return exp(if (w > 0) sum / w else LN_MIN + peak * BIN)
    }

    private fun classify(lr: Double): Int {
        if (centers.isEmpty()) return 0
        var best = 0
        var bestDist = Double.MAX_VALUE
        centers.forEachIndexed { i, c ->
            val d = abs(lr - ln(c))
            if (d < bestDist) {
                bestDist = d
                best = i + 1
            }
        }
        return if (bestDist <= MATCH) best else 0
    }

    /** Needs the same answer twice in a row before changing, so a single odd sample is ignored. */
    private fun setGear(g: Int) {
        if (g == candidate) candidateCount++ else {
            candidate = g
            candidateCount = 1
        }
        if (candidateCount >= 2 || g == 0) gear = g
    }

    fun reset() {
        bins.fill(0.0)
        recent.clear()
        centers = emptyList()
        gearsFound = 0
        gear = 0
        candidate = 0
        candidateCount = 0
    }

    /** Learned data as a compact string, for saving between rides. */
    fun save(): String = bins.joinToString(",") { if (it < 0.05) "" else "%.1f".format(java.util.Locale.ROOT, it) }

    fun load(s: String?) {
        if (s.isNullOrEmpty()) return
        val parts = s.split(",")
        if (parts.size != BINS) return  // format changed: start again
        parts.forEachIndexed { i, p -> bins[i] = p.toDoubleOrNull() ?: 0.0 }
        updateCenters()
    }
}
