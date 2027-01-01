/************************************************************************

    secamdecoder.cpp

    tbc-chroma-decoder - Colourisation filter for the tbc format.

    Copyright (C) 2026 Harry Munday

    This file is part of tbc-tools.

    tbc-chroma-decoder is free software: you can redistribute it and/or
    modify it under the terms of the GNU General Public License as
    published by the Free Software Foundation, either version 3 of the
    License, or (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with this program.  If not, see <http://www.gnu.org/licenses/>.

************************************************************************/

#include "secamdecoder.h"

#include "decoderpool.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <atomic>

#include "tbc/logging.h"

// The SECAM tuning diagnostics below (SECAMCFG, SECAMINPUT, SECAMPROBE,
// BOTTLEDIAG, BARDIAG, SECAMDIAG) go to stderr only when --debug is set, so
// an ordinary decode or export log carries none of them.

// The demodulation pipeline, its parameters and its comments are ported from
// libchromadec v0.1.0 (the SECAM decoder vapoursynth-analog uses),
// src/decoders/secam/secam_decoder.cpp -- the reference the user asked to
// copy. tbc-tools-specific stages (colour killer, V-interval neutralization,
// one-line hold to a full U/V raster, hue rotation, OutputWriter scaling,
// diagnostics) are carried over from the previous tbc-tools decoder; see the
// pre-port restore point in development-logs/ for that version.

namespace {

// BT.1700 Part C Table 4 (identical in BT.470-6 Table 2).
constexpr double kNominalFob = 4250000.0;   // Db undeviated subcarrier, 272*fH
constexpr double kNominalFor = 4406250.0;   // Dr undeviated subcarrier, 282*fH
constexpr double kDeviationDb = 230000.0;   // nominal deviation for D'B = 1
constexpr double kDeviationDr = 280000.0;   // nominal deviation for D'R = 1
constexpr double kBellCentre = 4286000.0;   // HF pre-correction f0
constexpr double kLfBreak = 85000.0;        // LF pre-correction f1
constexpr double kDbScale = 1.505;          // D'B = +1.505 (E'B - E'Y)
constexpr double kDrScale = -1.902;         // D'R = -1.902 (E'R - E'Y)

// Chroma band limits (Hz): flat over the FM block's nominal occupancy,
// raised-cosine transitions. Start point is the JVC BPF-1 takeoff curve
// (3.38-5.25 MHz, -3 dB at 3.9/4.75). This is the SPLIT-CHROMA input band
// (libchromadec's): it assumes the TBC carries no luma, so nothing out-of-
// block can leak. A COMBINED luma+chroma input needs the narrow band below
// instead (see kCombinedBandFlatHz).
constexpr double kBandStopLo = 2900000.0;
constexpr double kBandPassLo = 3500000.0;
constexpr double kBandPassHi = 5100000.0;
constexpr double kBandStopHi = 5700000.0;

// Combined-input band: flat over the legal +-428 kHz subcarrier excursion
// (BT.470) with a small margin, raised-cosine transitions out to +-580 kHz,
// centred on the FM block centre (the pre-port decoder's 8c7d00e tuning:
// 600 kHz let sync/V-interval noise through as coloured garbage, 450 kHz
// cut the combined-source luma dots with the block still covered; the
// libchromadec wide band on a combined source lets luma HF dominate the
// discriminator wherever the restored carrier is weak). Out-of-block luma
// cannot be removed by any filter -- luma INSIDE the band (3.9-4.756 MHz)
// is spectrally identical to chroma -- but the narrow band removes the rest.
constexpr double kCombinedBandFlatHz = 450000.0;
constexpr double kCombinedBandStopHz = 580000.0;

// Combined-input luma low-pass, as offsets below the FM block centre (Hz):
// flat to 2.90 MHz, raised-cosine to zero at 3.50 MHz for a block at its
// nominal place (half amplitude at 3.20 MHz). See buildChromaMasks.
constexpr double kCombinedLumaPassBelowHz = 1428125.0;
constexpr double kCombinedLumaStopBelowHz = 828125.0;

// Combined-input luma with a clean carrier (see separateLuma). The low-pass
// above is a compromise with two costs measured on real CVBS captures: its
// roll-off rings beside every sharp luma edge (haloes along the white grid
// lines of a PM5544 card), and it still passes the sidebands a colour edge
// throws below 3.5 MHz (line-alternating dots along the edges of colour
// bars, 2.8-3.0 MHz). Both go when the carrier itself is taken out of the
// composite where it is steady, and the low-pass is narrowed only where the
// colour changes:
//  - steady carrier: its envelope and phase are smoothed, the result is put
//    back through the encoder's anti-bell and subtracted; what is left keeps
//    the luma up to the wide low-pass, so edges do not ring;
//  - colour transition (the carrier's frequency on the move, or its envelope
//    broken): a low-pass flat to 2.20 MHz, zero from 3.50 MHz.
// All frequencies are offsets from the FM block centre like the ones above;
// lengths are in samples at 4fsc PAL and scale with the sample rate.
constexpr double kCombinedLumaNarrowPassBelowHz = 2128125.0;  // 2.20 MHz
constexpr double kLumaWidePassAboveHz = 271875.0;             // 4.60 MHz
constexpr double kLumaWideStopAboveHz = 1471875.0;            // 5.80 MHz
constexpr double kLumaCarrierStopBelowHz = 1728125.0;         // 2.60 MHz
constexpr double kLumaCarrierPassBelowHz = 1328125.0;         // 3.00 MHz
constexpr double kLumaCarrierPassAboveHz = 1271875.0;         // 5.60 MHz
constexpr double kLumaCarrierStopAboveHz = 1671875.0;         // 6.00 MHz
constexpr double kLumaReferenceRate = 17734375.0;
constexpr double kLumaEnvelopeRadius = 25.0;   // envelope smoothing (three running means, sigma about the radius)
constexpr double kLumaPhaseRadius = 4.0;       // smoothing of the carrier's phasor
constexpr double kLumaSlewRadius = 5.0;        // smoothing of the frequency its slew is read from
constexpr double kLumaSlewLoHz = 3000.0;       // Hz per sample: below this the carrier counts as steady
constexpr double kLumaSlewHiHz = 9000.0;       // Hz per sample: from here it is a colour transition
constexpr double kLumaReach = 70.0;            // how far a transition's narrow low-pass reaches either side
constexpr double kLumaEnvelopeDrop = 0.55;     // envelope below this share of the field's median: no carrier to subtract
constexpr double kLumaEnvelopeDropWidth = 0.25;
// The subtraction needs a carrier that can be modelled: present, and at the
// constant amplitude the bell leaves it with. Measured as the spread of the
// bell-filtered envelope over the middle of the picture, (p90 - p10) / median:
// 0.04 and 0.08 on the two CVBS captures (a PM5544 generator, hacktv bars),
// 0.53 on the composite summed from the etienne VHS pair, whose noisy
// colour-under carrier the subtraction turns into luma noise (error against
// the true luma 0.22 % -> 0.84 % of black-white). Below the first figure the
// carrier is trusted in full, above the second not at all.
constexpr double kLumaTrustSpreadFull = 0.15;
constexpr double kLumaTrustSpreadOff = 0.35;
constexpr double kLumaCarrierMinLevel = 0.03;  // envelope median as a share of black-white

// Line-pair cancellation at colour transitions (see separateLuma). The
// subcarrier restarts on every line with its phase at 0 or 180 degrees (two
// lines one way, the third the other), so two lines of the same colour
// component - two apart in the field - that carry the same colour carry the
// same carrier waveform with the same or the opposite sign. Where the sign is
// opposite, their mean has no carrier and none of the sidebands the narrow
// low-pass still lets through beside a colour edge. Only the band between the
// split and the narrow low-pass's stop edge is averaged (the luma below the
// split stays the line's own), only within kLumaPairReach samples of a
// transition, and only where the two lines' carriers are opposite and their
// low-frequency luma agrees; everywhere else the narrow low-pass stands.
constexpr double kLumaPairReach = 20.0;
constexpr double kLumaPairSplitPassHz = 1000000.0;
constexpr double kLumaPairSplitStopHz = 2000000.0;
constexpr double kLumaPairSmooth = 10.0;       // running mean of the similarity measures, samples either side
constexpr double kLumaPairOppositeLo = 0.90;   // -(normalised correlation of the two carriers): from here ...
constexpr double kLumaPairOppositeHi = 0.98;   // ... to here the pair is used
constexpr double kLumaPairLumaLo = 0.02;       // mean difference of the low-frequency luma, share of black-white:
constexpr double kLumaPairLumaHi = 0.05;       // used in full below the first, not at all above the second
double bandGain(double f, double stopLo, double passLo, double passHi, double stopHi)
{
    const double af = std::abs(f);
    if (af <= stopLo || af >= stopHi) return 0.0;
    if (af < passLo) {
        const double t = (af - stopLo) / (passLo - stopLo);
        return 0.5 - 0.5 * std::cos(M_PI * t);
    }
    if (af > passHi) {
        const double t = (stopHi - af) / (stopHi - passHi);
        return 0.5 - 0.5 * std::cos(M_PI * t);
    }
    return 1.0;
}

// The receiver's HF "bell" (cloche) network: the closed-form inverse of
// the encoder's HF pre-correction (Table 4 item 10d, the "anti-bell"),
// A_HFP(f) = (1 + j16F) / (1 + j1.26F), F = f/f0 - f0/f. First-order
// networks invert exactly; evaluated at true analog frequencies. `centre`
// is where the encoder's f0 sits in this capture: heterodyne converters
// (VHS colour-under) translate the whole FM block, anti-bell shaping
// included, so the bell must follow the measured carriers, not nominal.
std::complex<double> bellNetwork(double f, double centre)
{
    if (f <= 0.0) return {0.0, 0.0};
    const double F = f / centre - centre / f;
    const std::complex<double> num(1.0, 1.26 * F);
    const std::complex<double> den(1.0, 16.0 * F);
    return num / den;
}

// Exact inverse of the LF pre-correction (Table 4 item 8):
// A_LFP(f) = (1 + jf/f1) / (1 + jf/3f1)  ->  inverse swaps the factors.
// Hermitian by construction when evaluated at signed frequencies.
std::complex<double> inverseLf(double f)
{
    const std::complex<double> num(1.0, f / (3.0 * kLfBreak));
    const std::complex<double> den(1.0, f / kLfBreak);
    return num / den;
}

// Minimum valid rows for a carrier-pair measurement, and the acceptable
// separation between the fitted rest-carrier cluster medians (Hz): the
// nominal pair is 156.25 kHz apart, so anything much tighter is one smeared
// cluster and anything much wider is noise/bottle carriers, not a pair.
constexpr qint32 kCalibrationMinRows = 8;
constexpr double kCalibrationMinSeparationHz = 90000.0;
constexpr double kCalibrationMaxSeparationHz = 230000.0;

// Recentre the band/bell masks when the measured block centre sits this far
// from the centre the masks were built for (Hz).
constexpr double kRecentreThresholdHz = 10000.0;

// Carrier-pair sanity gate: a real converter/colour-under offset is small
// next to the carrier spacing (ME-SECAM LO arithmetic lands ~+105 kHz; the
// block centre never moves more than about one full deviation, 350 kHz).
// A "measured" pair further from nominal than that is not a measurement --
// the etienne fixture's second field has no usable porch carrier at all, and
// its noise-only rows cluster ~1.6 MHz low while happening to pass the
// separation gate. (The pre-port decoder carried the same idea as its
// 200 kHz MAX_REF_DEV_HZ clamp; libchromadec has no equivalent because its
// sources always measure a real porch pair.)
constexpr double kCalibrationMaxCarrierOffsetHz = 350000.0;
// Per-line rest refinement: largest distance of one line's porch reading from
// the field's measured carrier that can still be the rest carrier. Once the
// field pair is calibrated, a real rest only moves by wow/flutter (a few kHz).
constexpr double kRowRestMaxDevHz = 30000.0;

// Bleed measurement: one frame in this many is analysed, and at most this
// many step profiles (160 floats each) are kept per component.
constexpr size_t kBleedMeasureMaxSteps = 100000;
// Step-profile window for the LF shelf measurement (samples each side of the
// luma edge, and samples averaged for each end level): shorter than the
// bleed's, so that enough clean edges are found on busy pictures.
constexpr int kLfStepPre = 60;
constexpr int kLfStepPost = 60;
constexpr int kLfStepPlateau = 12;
// Picture-border detection (lfMeasure): lines searched at the top and bottom
// of the picture, how far a line must stand out from the median line, the
// right-edge columns examined and the colour shift that marks them damaged.
constexpr qint32 kBorderTopLines = 16;
constexpr qint32 kBorderBottomLines = 24;
constexpr double kBorderLineFactor = 2.5;
constexpr qint32 kEdgeColumns = 128;
constexpr double kEdgeShift = 0.05;

// Maximum frequency deviation per unit of colour difference, in D'B/D'R
// units (the transmitter clips the pre-corrected signal to these, so
// demodulated excursions beyond them are never legitimate signal).
constexpr double kDevDbLo = -350000.0 / kDeviationDb;
constexpr double kDevDbHi =  506000.0 / kDeviationDb;
constexpr double kDevDrLo = -506000.0 / kDeviationDr;
constexpr double kDevDrHi =  350000.0 / kDeviationDr;

// Colour step restoration (see restoreColourSteps). Lengths in samples at the
// reference rate, levels in D'B / D'R units.
constexpr double kStepReferenceRate = 17734375.0;
constexpr double kStepSpan = 4.0;          // a step is measured as d(x + span) - d(x - span) ...
constexpr double kStepEdgeLo = 0.45;       // ... and counts from here,
constexpr double kStepEdgeHi = 0.65;       // in full from here
constexpr double kStepApart = 6.0;         // the largest within this many samples either side
constexpr double kStepMargin = 10.0;       // steps this close to the ends of the active line are left alone
constexpr double kStepPre = 8.0;           // the level before the step is read this far ahead of it
constexpr double kStepLook = 48.0;         // the overshoot is looked for this far past the step
constexpr double kStepFar = 6.0;           // the last samples of that stretch: the far level
constexpr double kStepPlateau = 0.10;      // within this of its extreme the overshoot has arrived ...
constexpr double kStepLag = 3.0;           // ... and the de-emphasised colour this much later
constexpr double kStepRelease = 0.25;      // ... and has let go once it is this share of the way back to the far level
constexpr double kStepSkip = 10.0;         // the decay is fitted from this far after it let go,
constexpr double kStepFit = 34.0;          // over this many samples
constexpr std::array<double, 8> kStepTaus = {8.0, 9.5, 11.07, 13.0, 15.0, 17.0, 20.0, 24.0};
constexpr double kStepResidualLo = 0.02;   // RMS residual of the fit: used in full below this,
constexpr double kStepResidualHi = 0.05;   // not at all above this
constexpr double kStepSizeLo = 0.25;       // the same for the size of the colour step
constexpr double kStepSizeHi = 0.40;
constexpr double kStepOvershootLo = 0.01;  // and for the fitted overshoot: without one it is not
constexpr double kStepOvershootHi = 0.04;  // a pre-emphasised step
constexpr double kStepMaxShare = 0.75;     // never raised by more than this share of the step
constexpr double kStepMaxGain = 3.0;       // nor the rise stretched by more than this
constexpr double kStepFade = 10.0;         // the correction fades out over the end of the fitted stretch

// Colour killer: below this fraction of the field's median carrier envelope
// there is no carrier to read a frequency from, so the reading is noise.
constexpr double kColourKillerRatio = 0.25;

// Colour-difference bandwidth filter (Hz, demod baseband): the D'B/D'R
// signals are band-limited by the encoding chain; discriminator noise above
// this band (in-band luma pull, tape noise) is not signal.
constexpr double kColourDiffLpfPass = 1600000.0;
constexpr double kColourDiffLpfStop = 1950000.0;

// OutputWriter's RGB48 path (outputwriter.cpp) converts Y'UV with the fixed
// matrix R = Y + 1.139883*V, G = Y - 0.394642*U - 0.580622*V,
// B = Y + 2.032062*U -- the standard PAL/NTSC matrix, where U/V are the
// *normalized* (B-Y)/(R-Y). SECAM's D'R/D'B demodulate straight to (R'-Y')
// and (B'-Y'), so storing them pre-divided by these same constants makes
// the existing matrix reproduce the correct SECAM inverse (R = Y+Dr, B = Y+Db,
// G = Y-(kr.Dr+kb.Db)/kg) without touching OutputWriter at all -- verified by
// direct substitution.
constexpr double DR_TO_V_SCALE = 1.139883;
constexpr double DB_TO_U_SCALE = 2.032062;

/// Median of the values in [first, last), reordering them in the process
double medianInPlace(std::vector<double> &values)
{
    if (values.empty()) return 0.0;
    const size_t mid = values.size() / 2;
    std::nth_element(values.begin(), values.begin() + mid, values.end());
    return values[mid];
}

/// Raised-cosine low-pass gain: 1 up to pass, 0 from stop
double lowPassGain(double af, double pass, double stop)
{
    if (af <= pass) return 1.0;
    if (af >= stop) return 0.0;
    return 0.5 + 0.5 * std::cos(M_PI * (af - pass) / (stop - pass));
}

/// Three running means of the given radius, one after the other: close to a
/// Gaussian whose sigma is about the radius, at a cost that does not grow
/// with it. The ends hold their last sample.
void smoothBox3(std::vector<float> &data, std::vector<float> &scratch, qint64 radius)
{
    const qint64 n = static_cast<qint64>(data.size());
    if (radius < 1 || n < 2) return;
    scratch.resize(data.size());
    float *src = data.data();
    float *dst = scratch.data();
    const double norm = 1.0 / static_cast<double>(2 * radius + 1);
    for (qint32 pass = 0; pass < 3; pass++) {
        double sum = 0.0;
        for (qint64 k = -radius; k <= radius; k++) sum += src[std::clamp<qint64>(k, 0, n - 1)];
        for (qint64 i = 0; i < n; i++) {
            dst[i] = static_cast<float>(sum * norm);
            sum += static_cast<double>(src[std::min<qint64>(i + radius + 1, n - 1)])
                   - static_cast<double>(src[std::max<qint64>(i - radius, 0)]);
        }
        std::swap(src, dst);
    }
    // Three passes leave the result in the scratch buffer
    data.swap(scratch);
}

/// Running maximum over [i - radius, i + radius], in place. Block maxima from
/// each block's start (ahead) and to each block's end (behind): a window
/// spans at most two blocks, so its maximum is the larger of the two.
void maxFilter(std::vector<float> &data, std::vector<float> &ahead, std::vector<float> &behind, qint64 radius)
{
    const qint64 n = static_cast<qint64>(data.size());
    if (radius < 1 || n < 2) return;
    const qint64 block = 2 * radius + 1;
    ahead.resize(data.size());
    behind.resize(data.size());
    for (qint64 start = 0; start < n; start += block) {
        const qint64 end = std::min(start + block, n);
        ahead[start] = data[start];
        for (qint64 i = start + 1; i < end; i++) ahead[i] = std::max(ahead[i - 1], data[i]);
        behind[end - 1] = data[end - 1];
        for (qint64 i = end - 2; i >= start; i--) behind[i] = std::max(behind[i + 1], data[i]);
    }
    for (qint64 i = 0; i < n; i++) {
        const qint64 lo = i - radius;
        const qint64 hi = i + radius;
        if (lo < 0) {
            // Still inside the first block: its running maximum is the window's
            data[i] = ahead[std::min(hi, n - 1)];
        } else if (hi > n - 1) {
            data[i] = (lo / block == (n - 1) / block) ? behind[lo] : std::max(behind[lo], ahead[n - 1]);
        } else {
            data[i] = std::max(behind[lo], ahead[hi]);
        }
    }
}

/// Bidirectional nearest-row fill (one-line hold): rows not marked valid in
/// `has` are replaced by the average of the nearest valid rows above and
/// below, or by whichever side exists.
void fillChannel(std::vector<double> &buffer, const std::vector<bool> &has,
                 qint32 fieldHeight, qint32 fieldWidth)
{
    std::vector<qint32> prevValid(fieldHeight, -1);
    qint32 last = -1;
    for (qint32 row = 0; row < fieldHeight; row++) {
        if (has[row]) last = row;
        prevValid[row] = last;
    }

    std::vector<qint32> nextValid(fieldHeight, -1);
    last = -1;
    for (qint32 row = fieldHeight - 1; row >= 0; row--) {
        if (has[row]) last = row;
        nextValid[row] = last;
    }

    for (qint32 row = 0; row < fieldHeight; row++) {
        if (has[row]) continue;

        double *dst = &buffer[row * fieldWidth];
        const qint32 p = prevValid[row];
        const qint32 n = nextValid[row];

        if (p >= 0 && n >= 0) {
            const double *pRow = &buffer[p * fieldWidth];
            const double *nRow = &buffer[n * fieldWidth];
            for (qint32 x = 0; x < fieldWidth; x++) dst[x] = 0.5 * (pRow[x] + nRow[x]);
        } else if (p >= 0) {
            const double *pRow = &buffer[p * fieldWidth];
            for (qint32 x = 0; x < fieldWidth; x++) dst[x] = pRow[x];
        } else if (n >= 0) {
            const double *nRow = &buffer[n * fieldWidth];
            for (qint32 x = 0; x < fieldWidth; x++) dst[x] = nRow[x];
        } else {
            for (qint32 x = 0; x < fieldWidth; x++) dst[x] = 0.0;
        }
    }
}

// Box mean over a clamped (shrinking) window, from a 2D prefix-sum table.
// `src` is h x w row-major; returns the h x w mean image.
void boxMean(const std::vector<double> &src, qint32 w, qint32 h, qint32 rx, qint32 ry,
             std::vector<double> &out)
{
    std::vector<double> sums(static_cast<size_t>(w + 1) * (h + 1), 0.0);
    for (qint32 y = 0; y < h; y++) {
        double run = 0.0;
        for (qint32 x = 0; x < w; x++) {
            run += src[static_cast<size_t>(y) * w + x];
            sums[static_cast<size_t>(y + 1) * (w + 1) + x + 1] = sums[static_cast<size_t>(y) * (w + 1) + x + 1] + run;
        }
    }
    out.resize(static_cast<size_t>(w) * h);
    for (qint32 y = 0; y < h; y++) {
        const qint32 y0 = std::max(0, y - ry), y1 = std::min(h - 1, y + ry);
        for (qint32 x = 0; x < w; x++) {
            const qint32 x0 = std::max(0, x - rx), x1 = std::min(w - 1, x + rx);
            const double sum = sums[static_cast<size_t>(y1 + 1) * (w + 1) + x1 + 1]
                             - sums[static_cast<size_t>(y0) * (w + 1) + x1 + 1]
                             - sums[static_cast<size_t>(y1 + 1) * (w + 1) + x0]
                             + sums[static_cast<size_t>(y0) * (w + 1) + x0];
            out[static_cast<size_t>(y) * w + x] = sum / static_cast<double>((x1 - x0 + 1) * (y1 - y0 + 1));
        }
    }
}

// Guided filter (He, Sun & Tang, "Guided Image Filtering", ECCV 2010 /
// TPAMI 2013): within each window the output is an affine function of the
// guide I, q = a*I + b, with a, b the least-squares fit of p on I
// regularised by eps; the per-window coefficients are then averaged. Where
// the window holds a luma edge, the colour difference p follows it; in flat
// luma it is just smoothed. This is the software counterpart of the chroma
// transient improvement (CTI) stage of SECAM receivers: colour-under plus
// the SECAM bandwidth leave the colour difference ~1-2 us soft, while the
// luma keeps its edges. O(1) per sample whatever the radii.
void guidedFilter(const std::vector<double> &I, std::vector<double> &p, qint32 w, qint32 h,
                  qint32 rx, qint32 ry, double eps)
{
    const size_t n = static_cast<size_t>(w) * h;
    std::vector<double> meanI, meanP, meanIP, meanII, tmp(n);
    boxMean(I, w, h, rx, ry, meanI);
    boxMean(p, w, h, rx, ry, meanP);
    for (size_t i = 0; i < n; i++) tmp[i] = I[i] * p[i];
    boxMean(tmp, w, h, rx, ry, meanIP);
    for (size_t i = 0; i < n; i++) tmp[i] = I[i] * I[i];
    boxMean(tmp, w, h, rx, ry, meanII);
    std::vector<double> a(n), b(n);
    for (size_t i = 0; i < n; i++) {
        const double varI = meanII[i] - meanI[i] * meanI[i];
        const double covIP = meanIP[i] - meanI[i] * meanP[i];
        a[i] = covIP / (varI + eps);
        b[i] = meanP[i] - a[i] * meanI[i];
    }
    std::vector<double> meanA, meanB;
    boxMean(a, w, h, rx, ry, meanA);
    boxMean(b, w, h, rx, ry, meanB);
    for (size_t i = 0; i < n; i++) p[i] = meanA[i] * I[i] + meanB[i];
}

// Set once the composite-input guide note has been logged.
std::atomic_flag ownGuideNoted = ATOMIC_FLAG_INIT;

} // namespace

void SecamDecoder::FieldWork::init(qint32 fftBlockSize, qint32 fieldHeight, qint32 fieldWidth)
{
    const size_t size = static_cast<size_t>(fieldHeight) * fieldWidth;
    fftIn = fftw_alloc_complex(fftBlockSize);
    fftFreq = fftw_alloc_complex(fftBlockSize);
    fftWork = fftw_alloc_complex(fftBlockSize);
    fftOut = fftw_alloc_complex(fftBlockSize);
    analytic.assign(size, {0.0, 0.0});
    analyticRef.assign(size, {0.0, 0.0});
    fInst.assign(size, 0.0);
    fInstRef.assign(size, 0.0);
    demod.assign(size, 0.0);
    deemph.assign(size, 0.0);
    lumaFiltered.assign(size, 0.0);
    dr.assign(size, 0.0);
    db.assign(size, 0.0);
    lineIsRed.assign(fieldHeight, false);
    maskChroma.assign(fftBlockSize, {0.0, 0.0});
    maskBand.assign(fftBlockSize, 0.0);
    maskLuma.assign(fftBlockSize, 0.0);
    porchFreq.assign(fieldHeight, 0.0);
    porchEnvelope.assign(fieldHeight, 0.0);
    rowValid.assign(fieldHeight, false);
    carrierOffset = 0.0;
    mixFrequency = 0.0;
    fob = kNominalFob;
    for_ = kNominalFor;
    calibrated = false;
    lastGoodFob = 0.0;
    lastGoodFor = 0.0;
    haveLastGoodCalibration = false;
    combinedInput = false;
    useNarrowBand = false;
    inputChecked = false;
}

SecamDecoder::FieldWork::~FieldWork()
{
    if (fftIn != nullptr) fftw_free(fftIn);
    if (fftFreq != nullptr) fftw_free(fftFreq);
    if (fftWork != nullptr) fftw_free(fftWork);
    if (fftOut != nullptr) fftw_free(fftOut);
}

SecamDecoder::SecamDecoder()
{
}

SecamDecoder::SecamDecoder(const SecamDecoder::SecamConfiguration &config)
{
    // Only the settings are taken here; DecoderPool calls configure() with the
    // real video parameters before any decoding happens.
    secamConfig = config;
    secamConfig.videoParameters = TbcMetaData::VideoParameters();
}

SecamDecoder::~SecamDecoder()
{
    freeFftwState();
}

void SecamDecoder::freeFftwState()
{
    if (forwardPlan != nullptr) { fftw_destroy_plan(forwardPlan); forwardPlan = nullptr; }
    if (inversePlan != nullptr) { fftw_destroy_plan(inversePlan); inversePlan = nullptr; }
    if (planScratchIn != nullptr) { fftw_free(planScratchIn); planScratchIn = nullptr; }
    if (planScratchOut != nullptr) { fftw_free(planScratchOut); planScratchOut = nullptr; }
    blockSize = 0;
    fftMargin = 0;
}

bool SecamDecoder::updateConfiguration(const TbcMetaData::VideoParameters &videoParameters,
                                       const SecamDecoder::SecamConfiguration &configuration)
{
    if (!configure(videoParameters)) return false;
    secamConfig.chromaGain = configuration.chromaGain;
    secamConfig.chromaPhase = configuration.chromaPhase;
    secamConfig.clickNrLevel = configuration.clickNrLevel;
    secamConfig.nominalFirstActiveFieldLine = configuration.nominalFirstActiveFieldLine;

    return true;
}

bool SecamDecoder::configure(const TbcMetaData::VideoParameters &videoParameters)
{
    // SECAM/ME-SECAM sources carry the PAL line structure (625-line), and
    // vhs-decode reports them as SECAM, MESECAM, or PAL. All three are valid
    // here -- the decoder works on any 625-line PAL-geometry source.
    if (videoParameters.system != PAL && videoParameters.system != PAL_M
        && videoParameters.system != SECAM && videoParameters.system != MESECAM) {
        qCritical() << "This decoder is for PAL-line (SECAM/MESECAM) video only";
        return false;
    }

    secamConfig.videoParameters = videoParameters;
    const qint32 width = videoParameters.fieldWidth;
    sampleRate = videoParameters.sampleRate;

    // Block geometry: power of two with at least 256 samples of context on
    // each side of a row (the longest filter memory here is the bell
    // network's ~16/(2*pi*f0) tail, well under a microsecond).
    freeFftwState();
    blockSize = 1;
    while (blockSize < width + 512) blockSize <<= 1;
    fftMargin = (blockSize - width) / 2;

    // Plans are created here, once, before any decoder thread exists; the
    // per-FieldWork buffers are passed to the thread-safe new-array execute
    // (fftw_execute_dft) instead of the plan's own arrays.
    planScratchIn = fftw_alloc_complex(blockSize);
    planScratchOut = fftw_alloc_complex(blockSize);
    forwardPlan = fftw_plan_dft_1d(blockSize, planScratchIn, planScratchOut,
                                   FFTW_FORWARD, FFTW_ESTIMATE);
    inversePlan = fftw_plan_dft_1d(blockSize, planScratchIn, planScratchOut,
                                   FFTW_BACKWARD, FFTW_ESTIMATE);

    // Exact LF pre-correction inverse, offset-independent: built once here
    // and shared read-only by all decoder threads.
    maskDeemphasis.assign(blockSize, {0.0, 0.0});
    maskDeemphasisDr.assign(blockSize, {0.0, 0.0});
    const double ratioDb = secamConfig.lfExtraRatioDb > 0.0 ? secamConfig.lfExtraRatioDb : secamConfig.lfExtraRatio;
    const double ratioDr = secamConfig.lfExtraRatioDr > 0.0 ? secamConfig.lfExtraRatioDr : secamConfig.lfExtraRatio;
    maskColourLpf.assign(blockSize, 0.0);
    for (qint32 k = 0; k < blockSize; k++) {
        const double f = (k <= blockSize / 2 ? k : k - blockSize) * sampleRate / blockSize;
        maskDeemphasis[k] = inverseLf(f);
        maskDeemphasisDr[k] = maskDeemphasis[k];
        if (secamConfig.lfExtraBreak > 0.0) {
            const std::complex<double> den(1.0, f / secamConfig.lfExtraBreak);
            maskDeemphasis[k] *= std::complex<double>(1.0, f / (ratioDb * secamConfig.lfExtraBreak)) / den;
            maskDeemphasisDr[k] *= std::complex<double>(1.0, f / (ratioDr * secamConfig.lfExtraBreak)) / den;
        }
        // Colour-difference bandwidth filter: the discriminator's output is
        // per-sample and carries every in-band disturbance (tape noise, the
        // luma pull near colour edges) across the whole demod baseband,
        // while the D'B/D'R signal itself is band-limited by the encoding
        // chain. Everything above the colour bandwidth is noise; remove it
        // before the colour differences are scaled into the output.
        const double af = std::abs(f);
        if (af <= kColourDiffLpfPass) maskColourLpf[k] = 1.0;
        else if (af < kColourDiffLpfStop) {
            const double t = (af - kColourDiffLpfPass) / (kColourDiffLpfStop - kColourDiffLpfPass);
            maskColourLpf[k] = 0.5 - 0.5 * std::cos(M_PI * t);
        }
    }

    // Differentiating FIR, applied after the analytic signal is mixed down
    // to near-DC: any differentiator's fractional gain error is multiplied
    // by the absolute frequency it operates at, so discriminating at the
    // carrier would leak carrier-scale error into the small deviations.
    // At baseband a maximally-flat central difference (error O(w^9)) is
    // exact to sub-Hz across the +-1 MHz the mixed-down FM block spans.
    constexpr qint32 K = 4;
    constexpr double kMaxFlat[K] = {4.0 / 5.0, -1.0 / 5.0, 4.0 / 105.0, -1.0 / 280.0};
    diffTaps.assign(2 * K + 1, 0.0);
    for (qint32 k = 1; k <= K; k++) {
        diffTaps[K - k] = kMaxFlat[k - 1];
        diffTaps[K + k] = -kMaxFlat[k - 1];
    }

    // Porch measurement window: the tail of the back porch, directly before
    // active video. The reference carrier runs across the whole porch, but
    // the early porch still carries the sweep from the previous line's
    // carrier switch, so measure where the carrier has had the longest to
    // settle (libchromadec). The tail stops 10 samples short of the declared
    // active start (libchromadec uses -5): on combined luma+chroma captures
    // the picture turn-on transient begins a few samples before
    // activeVideoStart (measured on the etienne fixture: edge ringing from
    // ~activeVideoStart-10 at an amplitude that swamps the weak rest
    // carrier), and a poisoned median reads a false carrier pair. Split
    // chroma TBCs carry carrier-level signal across the whole blanking, so
    // the shorter tail costs nothing there. When activeVideoStart has been
    // widened into the horizontal margin (tbc-analyse full-frame/hybrid
    // decode bounds), fall back to a back-porch window just past
    // colourBurstEnd -- the burst bounds describe the input signal and are
    // untouched by the widening -- and only then to libchromadec's
    // fraction-of-line last resort.
    if (videoParameters.activeVideoStart > 70 && videoParameters.activeVideoStart < width) {
        porchEnd = videoParameters.activeVideoStart - 10;
        porchStart = porchEnd - 60;
    } else if (videoParameters.colourBurstEnd > videoParameters.colourBurstStart
               && videoParameters.colourBurstEnd <= width) {
        const qint32 burstWidth = videoParameters.colourBurstEnd - videoParameters.colourBurstStart;
        porchStart = videoParameters.colourBurstStart;
        porchEnd = std::min(videoParameters.colourBurstEnd + burstWidth / 2, width);
    } else {
        porchStart = static_cast<qint32>(width * 0.085);
        porchEnd = static_cast<qint32>(width * 0.155);
    }
    if (porchStart < 0 || porchEnd <= porchStart || porchEnd > width || width < 2) {
        qCritical() << "SECAM decoder: no usable porch measurement window in these video parameters";
        return false;
    }

    // Diagnostic: confirm window bounds vs blanking layout.
    if (getDebugState()) std::fprintf(stderr, "SECAMCFG sampleRate=%.1f fieldWidth=%d colourBurstStart=%d colourBurstEnd=%d activeVideoStart=%d activeVideoEnd=%d firstActiveFieldLine=%d -> blockSize=%d margin=%d porchStart=%d porchEnd=%d (len=%d)\n",
                 videoParameters.sampleRate, videoParameters.fieldWidth,
                 videoParameters.colourBurstStart, videoParameters.colourBurstEnd,
                 videoParameters.activeVideoStart, videoParameters.activeVideoEnd,
                 videoParameters.firstActiveFieldLine, blockSize, fftMargin,
                 porchStart, porchEnd, porchEnd - porchStart);

    return true;
}

QThread *SecamDecoder::makeThread(QAtomicInt& abort, DecoderPool& decoderPool) {
    return new SecamThread(abort, decoderPool, secamConfig);
}

// (Re)build the carrier-relative frequency masks with the FM block centred
// at nominal + work.carrierOffset. Heterodyne converters translate the whole
// block (anti-bell shaping included), so the band, the bell network, and the
// discriminator's mix-down all follow the measured carrier pair.
void SecamDecoder::buildChromaMasks(FieldWork &work) const
{
    work.maskChroma.assign(blockSize, {0.0, 0.0});
    work.maskBand.assign(blockSize, 0.0);
    work.maskLumaNarrow.assign(blockSize, 0.0);
    work.maskLumaWide.assign(blockSize, 0.0);
    work.maskLumaCarrier.assign(blockSize, {0.0, 0.0});
    work.maskLumaPairBand.assign(blockSize, 0.0);
    // Band limits: libchromadec's wide band for a split-chroma input; the
    // narrow block-centred band for a combined luma+chroma input (detected
    // in decodeField; see the constants above). Both are evaluated on the
    // offset-shifted frequency, so the band follows the measured block.
    double stopLo = kBandStopLo, passLo = kBandPassLo, passHi = kBandPassHi, stopHi = kBandStopHi;
    if (work.useNarrowBand) {
        const double centre = 0.5 * (kNominalFob + kNominalFor);
        stopLo = centre - kCombinedBandStopHz;
        passLo = centre - kCombinedBandFlatHz;
        passHi = centre + kCombinedBandFlatHz;
        stopHi = centre + kCombinedBandStopHz;
    }
    for (qint32 k = 0; k < blockSize; k++) {
        const double f = (k <= blockSize / 2 ? k : k - blockSize) * sampleRate / blockSize;
        // Analytic-signal factor: keep positive frequencies doubled, drop
        // negative ones (exact Hilbert via the block FFT).
        double analyticFactor = 0.0;
        if (k == 0 || k == blockSize / 2) analyticFactor = 1.0;
        else if (k < blockSize / 2)       analyticFactor = 2.0;
        const double fShifted = std::abs(f) - work.carrierOffset;
        work.maskChroma[k] = analyticFactor * bandGain(fShifted, stopLo, passLo, passHi, stopHi)
                             * bellNetwork(std::abs(f), kBellCentre + work.carrierOffset);
        // Combined-input luma path: a low-pass below the FM block. A notch
        // around the steady block cannot catch the transient sidebands a
        // colour edge sweeps across the band skirts (dot crawl on colour
        // transitions), and luma inside/above the block band is
        // unrecoverable in a CVBS source. Half amplitude is at 3.2 MHz, the
        // corner of the separated-mode decode the user validated (a 3.2 MHz
        // order-12 luma LPF), with a raised-cosine roll-off from 2.90 to
        // 3.50 MHz, anchored on the measured block centre + offset like the
        // chroma masks. Real symmetric gain: applied to the raw composite.
        //
        // The roll-off must FALL from 1 at lumaPass to 0 at lumaStop. It was
        // written rising (0.5 - 0.5 cos), which made the gain drop to 0 at
        // 3.10 MHz, climb back to 1 at 3.35 MHz and drop again: two brick
        // walls, measured in the output as 3.3 MHz ringing for some 100
        // samples after every strong vertical edge and a faint carrier-locked
        // pattern inside flat colour. Measured against carrier-free luma on
        // two real CVBS captures (hacktv EBU bars, a PM5544 card) and the
        // etienne composite, 2.90-3.50 MHz then has a lower error than the
        // former 3.10-3.35 MHz edges on each; a lower pass edge costs real
        // detail (the card's 2.8 MHz grating), a higher stop edge lets in
        // more of the colour edges' sidebands.
        {
            const double blockCentre = 0.5 * (kNominalFob + kNominalFor) + work.carrierOffset;
            const double lumaPass = blockCentre - kCombinedLumaPassBelowHz;
            const double lumaStop = blockCentre - kCombinedLumaStopBelowHz;
            if (std::abs(f) <= lumaPass) work.maskLuma[k] = 1.0;
            else if (std::abs(f) < lumaStop) {
                const double t = (std::abs(f) - lumaPass) / (lumaStop - lumaPass);
                work.maskLuma[k] = 0.5 + 0.5 * std::cos(M_PI * t);
            } else {
                work.maskLuma[k] = 0.0;
            }
            // The masks of the clean-carrier luma separation (see
            // separateLuma): the narrow low-pass of the colour transitions,
            // the wide one the carrier is subtracted under, and the way back
            // into the composite for the carrier estimate - positive
            // frequencies only, limited to where the carrier and its
            // sidebands live, through the encoder's anti-bell (the inverse of
            // the bell the estimate was taken behind) and the wide low-pass.
            const double af = std::abs(f);
            work.maskLumaNarrow[k] = lowPassGain(af, blockCentre - kCombinedLumaNarrowPassBelowHz, lumaStop);
            const double wide = lowPassGain(af, blockCentre + kLumaWidePassAboveHz,
                                            blockCentre + kLumaWideStopAboveHz);
            work.maskLumaWide[k] = wide;
            // The band the line-pair cancellation averages: the narrow
            // low-pass without what lies below the split.
            work.maskLumaPairBand[k] = work.maskLumaNarrow[k]
                * (1.0 - lowPassGain(af, kLumaPairSplitPassHz, kLumaPairSplitStopHz));
            work.maskLumaCarrier[k] = {0.0, 0.0};
            if (k > 0 && k < blockSize / 2) {
                const double band = bandGain(af, blockCentre - kLumaCarrierStopBelowHz,
                                             blockCentre - kLumaCarrierPassBelowHz,
                                             blockCentre + kLumaCarrierPassAboveHz,
                                             blockCentre + kLumaCarrierStopAboveHz);
                if (band > 0.0 && wide > 0.0) {
                    work.maskLumaCarrier[k] = band * wide / bellNetwork(af, kBellCentre + work.carrierOffset);
                }
            }
        }
        // Bell-free analytic band: its real part is the plain band-filtered
        // signal (the analytic factor restores the Hermitian half exactly),
        // and the complex signal is the calibration reference. Keeping the
        // bell out of this path matters: the bell network shapes noise and
        // switch transients asymmetrically around its centre, which biases
        // the discriminated porch medians and ties them to the mask state.
        work.maskBand[k] = analyticFactor * bandGain(fShifted, stopLo, passLo, passHi, stopHi);
    }
    work.mixFrequency = 0.5 * (kNominalFob + kNominalFor) + work.carrierOffset;
}

// FFT one row into the bell+band and bell-free mixed-down analytic signals.
// Each TBC line's carrier phase is independent of its neighbours', but the
// rows are contiguous in time, so the block window reads context samples
// from the adjacent rows (clamped at the field edges) and the mix-down
// phasor is phase-continuous across the whole field via the global sample
// index -- the discriminator then sees a continuous phase track.
void SecamDecoder::filterRowAnalytic(const quint16 *fieldData, qint32 numSamples, qint32 row,
                                     FieldWork &work) const
{
    const qint32 width = secamConfig.videoParameters.fieldWidth;
    const qint32 base = row * width;

    for (qint32 i = 0; i < blockSize; i++) {
        qint32 s = base - fftMargin + i;
        s = std::clamp(s, 0, numSamples - 1);
        work.fftIn[i][0] = static_cast<double>(fieldData[s]);
        work.fftIn[i][1] = 0.0;
    }
    fftw_execute_dft(forwardPlan, work.fftIn, work.fftFreq);

    const double scale = 1.0 / blockSize;
    for (qint32 k = 0; k < blockSize; k++) {
        const std::complex<double> s(work.fftFreq[k][0], work.fftFreq[k][1]);
        const std::complex<double> v = s * work.maskChroma[k];
        work.fftWork[k][0] = v.real();
        work.fftWork[k][1] = v.imag();
    }
    fftw_execute_dft(inversePlan, work.fftWork, work.fftOut);
    // Mix the analytic chroma down to near-DC (phase-continuous across the
    // field: rows are contiguous in time, so the global sample index is the
    // time base).
    const double wMix = 2.0 * M_PI * work.mixFrequency / sampleRate;
    const std::complex<double> phasor0 =
        std::polar(1.0, -std::fmod(wMix * base, 2.0 * M_PI));
    const std::complex<double> step = std::polar(1.0, -wMix);
    std::complex<double> phasor = phasor0;
    for (qint32 x = 0; x < width; x++) {
        work.analytic[static_cast<size_t>(base) + x] =
            std::complex<double>(work.fftOut[fftMargin + x][0], work.fftOut[fftMargin + x][1])
            * scale * phasor;
        phasor *= step;
    }

    // Bell-free band pass: the mixed-down complex signal is the reference the
    // carrier calibration discriminates.
    for (qint32 k = 0; k < blockSize; k++) {
        work.fftWork[k][0] = work.fftFreq[k][0] * work.maskBand[k];
        work.fftWork[k][1] = work.fftFreq[k][1] * work.maskBand[k];
    }
    fftw_execute_dft(inversePlan, work.fftWork, work.fftOut);
    phasor = phasor0;
    for (qint32 x = 0; x < width; x++) {
        const std::complex<double> v(work.fftOut[fftMargin + x][0], work.fftOut[fftMargin + x][1]);
        work.analyticRef[static_cast<size_t>(base) + x] = v * scale * phasor;
        phasor *= step;
    }
}

// A tape recording, going by the metadata: any tapeFormat but CVBS (a direct
// composite capture) or LaserDisc.
static bool isTapeRecording(const TbcMetaData::VideoParameters &videoParameters)
{
    return videoParameters.isTapeSource()
        && videoParameters.tapeFormat.trimmed().compare(QLatin1String("cvbs"), Qt::CaseInsensitive) != 0;
}

// FFT one row and notch the FM block band out of it: the combined-input luma
// (the composite with the subcarrier block removed) that replaces the raw
// passthrough in the Y output. Same block-FFT context scheme as the analytic
// filter; maskLuma is a real symmetric gain (1 - band), so the result is the
// zero-phase notched composite. Only used when work.combinedInput.
void SecamDecoder::filterRowLuma(const quint16 *fieldData, qint32 numSamples, qint32 row,
                                 FieldWork &work) const
{
    const qint32 width = secamConfig.videoParameters.fieldWidth;
    const qint32 base = row * width;

    for (qint32 i = 0; i < blockSize; i++) {
        qint32 s = base - fftMargin + i;
        s = std::clamp(s, 0, numSamples - 1);
        work.fftIn[i][0] = static_cast<double>(fieldData[s]);
        work.fftIn[i][1] = 0.0;
    }
    fftw_execute_dft(forwardPlan, work.fftIn, work.fftFreq);

    const double scale = 1.0 / blockSize;
    for (qint32 k = 0; k < blockSize; k++) {
        work.fftWork[k][0] = work.fftFreq[k][0] * work.maskLuma[k];
        work.fftWork[k][1] = work.fftFreq[k][1] * work.maskLuma[k];
    }
    fftw_execute_dft(inversePlan, work.fftWork, work.fftOut);
    for (qint32 x = 0; x < width; x++) {
        work.lumaFiltered[static_cast<size_t>(base) + x] = work.fftOut[fftMargin + x][0] * scale;
    }
}

// Luma of a combined (composite) input for the whole field, into
// work.lumaFiltered. Runs once the field's masks have settled.
//
// With a carrier that cannot be modelled (weak, noisy, or the narrow-band
// fallback in use) this is the plain low-pass of filterRowLuma. With a clean
// one it is, sample by sample, a mix of the composite with the carrier
// subtracted and of a narrower low-pass, by how much the sample belongs to a
// colour transition (see the kLuma constants); at the core of a transition
// the narrower low-pass has its upper band averaged with a line two away
// whose carrier is the same one upside down (kLumaPair). Measured against
// carrier-free luma (rows of a static pattern averaged so the carrier
// cancels), RMS error in % of black-white, plain low-pass -> without the
// line pairs -> this:
//   PM5544 grid lines   within 7 samples of an edge 1.33 -> 0.88 -> 0.88, overshoot 1.73 -> 0.81 -> 0.81
//   PM5544 colour bars  within 7 samples 1.05 -> 0.57 -> 0.18, 8-45 samples away 0.26 -> 0.13 -> 0.10
//   EBU bars (hacktv)   within 7 samples 1.99 -> 1.45 -> 0.95, 8-45 samples away 0.44 -> 0.24 -> 0.13
// and the line-alternating dots along the EBU bars' edges, 0.83-1.48 % ->
// 0.45-0.98 % -> 0.12-0.28 %.
// The slew thresholds are a balance: higher ones leave a slow colour step half
// subtracted (the smoothed estimate lags it; scripts/test-secam-composite-luma
// measures 0.16 % against 0.05 %), lower ones let the noise of the frequency
// (0.2-2 kHz per sample on those captures) narrow the low-pass beside luma edges.
void SecamDecoder::separateLuma(const quint16 *fieldData, qint32 numSamples, FieldWork &work) const
{
    const TbcMetaData::VideoParameters &videoParameters = secamConfig.videoParameters;
    const qint32 width = videoParameters.fieldWidth;
    const qint32 height = videoParameters.fieldHeight;
    const std::complex<double> *carrier = work.analytic.data();

    // How far the carrier can be trusted: the level and the spread of its
    // bell-filtered envelope over the middle of the picture. work.analytic is
    // that signal as long as the wide band is in use; the narrow-band
    // fallback means the block was too weak to measure, so no subtraction.
    double trust = 0.0, envelopeMedian = 0.0, spread = 0.0;
    if (!work.useNarrowBand) {
        const qint32 x0 = std::clamp<qint32>(videoParameters.activeVideoStart + 30, 0, width);
        const qint32 x1 = std::clamp<qint32>(videoParameters.activeVideoEnd - 30, x0, width);
        std::vector<float> &sample = work.lumaScratchA;
        sample.clear();
        for (qint32 row = height / 6; row < height - height / 6; row += 2) {
            const std::complex<double> *line = carrier + static_cast<size_t>(row) * width;
            for (qint32 x = x0; x < x1; x += 3) sample.push_back(static_cast<float>(std::abs(line[x])));
        }
        if (sample.size() >= 100) {
            const auto at = [&](double share) {
                const size_t index = static_cast<size_t>(share * static_cast<double>(sample.size() - 1));
                std::nth_element(sample.begin(), sample.begin() + index, sample.end());
                return static_cast<double>(sample[index]);
            };
            const double p10 = at(0.1);
            const double p90 = at(0.9);
            envelopeMedian = at(0.5);
            const double range = static_cast<double>(videoParameters.white16bIre - videoParameters.black16bIre);
            if (range > 0.0 && envelopeMedian > kLumaCarrierMinLevel * range) {
                spread = (p90 - p10) / envelopeMedian;
                trust = std::clamp((kLumaTrustSpreadOff - spread) / (kLumaTrustSpreadOff - kLumaTrustSpreadFull),
                                   0.0, 1.0);
            }
        }
    }
    // A tape recording is never trusted. Its envelope reads clean or not
    // with the picture (a 1986 Quadruplex tape: spread 0.12 on black frames,
    // 0.25-0.31 on graphics; a 1972 one 0.30-0.35), so the trust, and with it
    // the luma and the colour timing, would come and go with the content.
    // Only a direct composite capture (tapeFormat CVBS, or none given) is
    // measured.
    const bool tape = isTapeRecording(videoParameters);
    if (tape) trust = 0.0;
    work.lumaTrust = trust;
    static std::atomic<bool> noted{false};
    if (getDebugState() && !noted.exchange(true)) {
        std::fprintf(stderr, "SECAMLUMA trust=%.2f envelopeSpread=%.3f envelopeMedian=%.1f narrowBand=%d tape=%d\n",
                     trust, spread, envelopeMedian, work.useNarrowBand ? 1 : 0, tape ? 1 : 0);
    }

    if (trust < 1.0) {
        for (qint32 row = 0; row < height; row++) filterRowLuma(fieldData, numSamples, row, work);
    }
    if (trust <= 0.0) return;
    // Only a partly trusted carrier needs the plain low-pass kept for the mix
    std::vector<double> plain;
    if (trust < 1.0) plain = work.lumaFiltered;

    // Lengths and slews are set at 4fsc PAL
    const double rate = sampleRate / kLumaReferenceRate;
    const qint64 total = numSamples;
    const size_t size = static_cast<size_t>(total);
    work.lumaCarrier.resize(size);
    work.lumaWeight.resize(size);
    std::vector<float> &envelope = work.lumaScratchA;
    std::vector<float> &bufB = work.lumaScratchB;
    std::vector<float> &bufC = work.lumaScratchC;
    std::vector<float> &weight = work.lumaWeight;
    envelope.resize(size);
    bufB.resize(size);
    bufC.resize(size);

    // The rows are contiguous in time and the mix-down is phase-continuous
    // over the field, so everything here runs along the field as one signal.
    // The smoothing is three running means each time (close to a Gaussian,
    // and no dearer for being long).
    //
    // Envelope and unit phasor of the mixed-down carrier; the phasor smoothed
    // (this is what takes the noise and the luma riding in the band out of
    // the estimate's phase) and brought back to unit length.
    for (qint64 i = 0; i < total; i++) {
        const double re = carrier[i].real();
        const double im = carrier[i].imag();
        const double magnitude = std::sqrt(re * re + im * im);
        envelope[i] = static_cast<float>(magnitude);
        const double inverse = (magnitude > 1e-6) ? 1.0 / magnitude : 0.0;
        bufB[i] = static_cast<float>(re * inverse);
        bufC[i] = static_cast<float>(im * inverse);
    }
    const qint64 phaseRadius = std::max<qint64>(1, static_cast<qint64>(kLumaPhaseRadius * rate + 0.5));
    smoothBox3(bufB, weight, phaseRadius);
    smoothBox3(bufC, weight, phaseRadius);
    for (qint64 i = 0; i < total; i++) {
        const float magnitude = std::sqrt(bufB[i] * bufB[i] + bufC[i] * bufC[i]);
        const float inverse = (magnitude > 1e-9f) ? 1.0f / magnitude : 0.0f;
        work.lumaCarrier[i] = std::complex<float>(bufB[i] * inverse, bufC[i] * inverse);
    }

    // Transition weight: the slew of the smoothed instantaneous frequency
    // (Hz per sample), or a broken envelope, spread to kLumaReach either side.
    {
        // work.fInst is this carrier's discriminated frequency (the caller
        // runs this before anything rewrites it); where the envelope is gone
        // it reads 0, a jump the envelope term covers anyway.
        for (qint64 i = 0; i < total; i++) bufB[i] = static_cast<float>(work.fInst[i] - work.mixFrequency);
        smoothBox3(bufB, weight, std::max<qint64>(1, static_cast<qint64>(kLumaSlewRadius * rate + 0.5)));
        const double lo = kLumaSlewLoHz / rate;
        const double hi = kLumaSlewHiHz / rate;
        for (qint64 i = 0; i < total; i++) {
            const double slew = 0.5 * std::abs(static_cast<double>(bufB[std::min<qint64>(i + 1, total - 1)])
                                               - static_cast<double>(bufB[std::max<qint64>(i - 1, 0)]));
            const double moving = std::clamp((slew - lo) / (hi - lo), 0.0, 1.0);
            const double broken = std::clamp((kLumaEnvelopeDrop - envelope[i] / envelopeMedian)
                                             / kLumaEnvelopeDropWidth, 0.0, 1.0);
            bufC[i] = static_cast<float>(std::max(moving, broken));
        }
        const qint64 reach = std::max<qint64>(1, static_cast<qint64>(kLumaReach * rate + 0.5));
        // The same measure with a short reach: the core of the transition,
        // where its sidebands ring and the line-pair cancellation works.
        const qint64 pairReach = std::max<qint64>(1, static_cast<qint64>(kLumaPairReach * rate + 0.5));
        work.lumaPairWeight.assign(bufC.begin(), bufC.end());
        maxFilter(work.lumaPairWeight, bufB, weight, pairReach);
        smoothBox3(work.lumaPairWeight, bufB, std::max<qint64>(1, pairReach / 2));
        maxFilter(bufC, bufB, weight, reach);
        smoothBox3(bufC, bufB, std::max<qint64>(1, reach / 2));
        weight.swap(bufC);
    }

    // The carrier estimate, still mixed down: the smoothed envelope on the
    // smoothed phasor.
    smoothBox3(envelope, bufB, std::max<qint64>(1, static_cast<qint64>(kLumaEnvelopeRadius * rate + 0.5)));
    for (qint64 i = 0; i < total; i++) work.lumaCarrier[i] *= envelope[i];

    // Row by row, first pass: the composite under the narrow low-pass and the
    // part of that the line-pair cancellation averages (both kept for the
    // field: a row needs its neighbours'), and under the wide low-pass with
    // the carrier estimate (mixed back up, through its mask) taken out of it
    // in the frequency domain.
    std::vector<float> &narrow = bufB;
    std::vector<float> &pairBand = bufC;
    const double scale = 1.0 / blockSize;
    const double wMix = 2.0 * M_PI * work.mixFrequency / sampleRate;
    const double stepRe = std::cos(wMix), stepIm = std::sin(wMix);
    for (qint32 row = 0; row < height; row++) {
        const qint64 base = static_cast<qint64>(row) * width;
        for (qint32 i = 0; i < blockSize; i++) {
            const qint64 s = std::clamp<qint64>(base - fftMargin + i, 0, total - 1);
            work.fftIn[i][0] = static_cast<double>(fieldData[s]);
            work.fftIn[i][1] = 0.0;
        }
        fftw_execute_dft(forwardPlan, work.fftIn, work.fftFreq);
        for (qint32 k = 0; k < blockSize; k++) {
            work.fftWork[k][0] = work.fftFreq[k][0] * work.maskLumaNarrow[k];
            work.fftWork[k][1] = work.fftFreq[k][1] * work.maskLumaNarrow[k];
        }
        fftw_execute_dft(inversePlan, work.fftWork, work.fftOut);
        for (qint32 x = 0; x < width; x++) {
            narrow[static_cast<size_t>(base) + x] = static_cast<float>(work.fftOut[fftMargin + x][0] * scale);
        }
        for (qint32 k = 0; k < blockSize; k++) {
            work.fftWork[k][0] = work.fftFreq[k][0] * work.maskLumaPairBand[k];
            work.fftWork[k][1] = work.fftFreq[k][1] * work.maskLumaPairBand[k];
        }
        fftw_execute_dft(inversePlan, work.fftWork, work.fftOut);
        for (qint32 x = 0; x < width; x++) {
            pairBand[static_cast<size_t>(base) + x] = static_cast<float>(work.fftOut[fftMargin + x][0] * scale);
        }
        for (qint32 k = 0; k < blockSize; k++) {
            work.fftWork[k][0] = work.fftFreq[k][0] * work.maskLumaWide[k];
            work.fftWork[k][1] = work.fftFreq[k][1] * work.maskLumaWide[k];
        }

        // The mix-down multiplied sample n by exp(-j wMix n); undo it
        const double startPhase = std::fmod(wMix * static_cast<double>(base - fftMargin), 2.0 * M_PI);
        double phasorRe = std::cos(startPhase), phasorIm = std::sin(startPhase);
        for (qint32 i = 0; i < blockSize; i++) {
            const qint64 s = std::clamp<qint64>(base - fftMargin + i, 0, total - 1);
            const double re = work.lumaCarrier[s].real();
            const double im = work.lumaCarrier[s].imag();
            work.fftIn[i][0] = re * phasorRe - im * phasorIm;
            work.fftIn[i][1] = re * phasorIm + im * phasorRe;
            const double nextRe = phasorRe * stepRe - phasorIm * stepIm;
            phasorIm = phasorRe * stepIm + phasorIm * stepRe;
            phasorRe = nextRe;
        }
        fftw_execute_dft(forwardPlan, work.fftIn, work.fftFreq);
        // Only the positive half carries the mask
        for (qint32 k = 1; k < blockSize / 2; k++) {
            const double maskRe = work.maskLumaCarrier[k].real();
            const double maskIm = work.maskLumaCarrier[k].imag();
            work.fftWork[k][0] -= work.fftFreq[k][0] * maskRe - work.fftFreq[k][1] * maskIm;
            work.fftWork[k][1] -= work.fftFreq[k][0] * maskIm + work.fftFreq[k][1] * maskRe;
        }
        fftw_execute_dft(inversePlan, work.fftWork, work.fftOut);
        for (qint32 x = 0; x < width; x++) {
            work.lumaFiltered[static_cast<size_t>(base) + x] = work.fftOut[fftMargin + x][0] * scale;
        }
    }

    // Second pass: the blend. At a transition the narrow low-pass, with its
    // upper band averaged with the row two above or two below where that
    // row's carrier is this one's upside down (see kLumaPair above).
    const qint64 smooth = std::max<qint64>(1, static_cast<qint64>(kLumaPairSmooth * rate + 0.5));
    const double range = static_cast<double>(videoParameters.white16bIre - videoParameters.black16bIre);
    std::vector<double> opposite(width), strength(width), lumaGap(width), running(width);
    std::vector<double> best(width), partnerGap(width);
    // Mean over [x - smooth, x + smooth], the ends holding their last sample
    const auto runningMean = [&](std::vector<double> &values) {
        double sum = 0.0;
        for (qint64 k = -smooth; k <= smooth; k++) sum += values[std::clamp<qint64>(k, 0, width - 1)];
        for (qint32 x = 0; x < width; x++) {
            running[x] = sum / static_cast<double>(2 * smooth + 1);
            sum += values[std::min<qint64>(x + smooth + 1, width - 1)] - values[std::max<qint64>(x - smooth, 0)];
        }
        values.swap(running);
    };
    for (qint32 row = 0; row < height; row++) {
        const size_t base = static_cast<size_t>(row) * width;
        bool atTransition = false;
        for (qint32 x = 0; x < width && !atTransition; x++) {
            atTransition = work.lumaPairWeight[base + x] > 0.01f && weight[base + x] > 0.01f;
        }
        std::fill(best.begin(), best.end(), 0.0);
        std::fill(partnerGap.begin(), partnerGap.end(), 0.0);
        for (qint32 shift = -2; atTransition && shift <= 2; shift += 4) {
            const qint32 other = row + shift;
            if (other < 0 || other >= height) continue;
            const size_t otherBase = static_cast<size_t>(other) * width;
            // The two rows' mix-down phasors differ by the rows between them
            const double turn = std::fmod(wMix * static_cast<double>(row - other) * width, 2.0 * M_PI);
            const double turnRe = std::cos(turn), turnIm = std::sin(turn);
            for (qint32 x = 0; x < width; x++) {
                const std::complex<double> &mine = carrier[base + x];
                const std::complex<double> &theirs = carrier[otherBase + x];
                const double re = mine.real() * theirs.real() + mine.imag() * theirs.imag();
                const double im = mine.imag() * theirs.real() - mine.real() * theirs.imag();
                opposite[x] = -(re * turnRe - im * turnIm);
                strength[x] = std::sqrt(std::norm(mine) * std::norm(theirs));
                lumaGap[x] = std::abs((static_cast<double>(narrow[base + x]) - pairBand[base + x])
                                      - (static_cast<double>(narrow[otherBase + x]) - pairBand[otherBase + x]));
            }
            runningMean(opposite);
            runningMean(strength);
            runningMean(lumaGap);
            for (qint32 x = 0; x < width; x++) {
                if (strength[x] <= 1e-9) continue;
                const double q =
                    std::clamp((opposite[x] / strength[x] - kLumaPairOppositeLo)
                               / (kLumaPairOppositeHi - kLumaPairOppositeLo), 0.0, 1.0)
                    * std::clamp((kLumaPairLumaHi - lumaGap[x] / range) / (kLumaPairLumaHi - kLumaPairLumaLo), 0.0, 1.0);
                if (q > best[x]) {
                    best[x] = q;
                    partnerGap[x] = static_cast<double>(pairBand[otherBase + x]) - pairBand[base + x];
                }
            }
        }
        for (qint32 x = 0; x < width; x++) {
            const size_t i = base + x;
            const double w = weight[i];
            const double use = work.lumaPairWeight[i] * best[x];
            const double atEdge = narrow[i] + 0.5 * use * partnerGap[x];
            const double separated = (1.0 - w) * work.lumaFiltered[i] + w * atEdge;
            work.lumaFiltered[i] = (trust >= 1.0) ? separated : trust * separated + (1.0 - trust) * plain[i];
        }
    }
}
// Instantaneous frequency (Hz) over one row via the differentiating FIR on
// the mixed-down analytic signal. Im(conj(a) * a') / |a|^2 is the exact
// phase derivative: the envelope's own derivative lands in the real part,
// so a separate limiter stage is unnecessary and per-line AGC scaling cancels.
void SecamDecoder::discriminateRow(const std::complex<double> *analyticData, qint32 numSamples,
                                    qint32 row, double *fInstRow, FieldWork &work) const
{
    const qint32 width = secamConfig.videoParameters.fieldWidth;
    const qint32 K = (static_cast<qint32>(diffTaps.size()) - 1) / 2;
    const qint32 base = row * width;
    const double freqScale = sampleRate / (2.0 * M_PI);

    for (qint32 x = 0; x < width; x++) {
        const std::complex<double> a = analyticData[static_cast<size_t>(base) + x];
        const double mag2 = std::norm(a);
        if (mag2 < 1e-9) {
            fInstRow[x] = 0.0;
            continue;
        }
        std::complex<double> d(0.0, 0.0);
        for (qint32 m = -K; m <= K; m++) {
            if (m == 0) continue;
            const qint32 s = std::clamp(base + x - m, 0, numSamples - 1);
            d += diffTaps[m + K] * analyticData[s];
        }
        fInstRow[x] = work.mixFrequency
                      + freqScale * (a.real() * d.imag() - a.imag() * d.real()) / mag2;
    }
}

// Apply the exact LF de-emphasis mask to one row of the deviation signal
// (overlap-save over the flat per-field buffer, like the analytic filter).
void SecamDecoder::filterRowDeemphasis(FieldWork &work, qint32 numSamples, qint32 row, bool isRed) const
{
    const std::vector<std::complex<double>> &mask = isRed ? maskDeemphasisDr : maskDeemphasis;
    const qint32 width = secamConfig.videoParameters.fieldWidth;
    const qint32 base = row * width;

    for (qint32 i = 0; i < blockSize; i++) {
        qint32 s = base - fftMargin + i;
        s = std::clamp(s, 0, numSamples - 1);
        work.fftIn[i][0] = work.demod[static_cast<size_t>(s)];
        work.fftIn[i][1] = 0.0;
    }
    fftw_execute_dft(forwardPlan, work.fftIn, work.fftFreq);

    const double scale = 1.0 / blockSize;
    for (qint32 k = 0; k < blockSize; k++) {
        const std::complex<double> s(work.fftFreq[k][0], work.fftFreq[k][1]);
        const std::complex<double> v = s * mask[k] * maskColourLpf[k];
        work.fftWork[k][0] = v.real();
        work.fftWork[k][1] = v.imag();
    }
    fftw_execute_dft(inversePlan, work.fftWork, work.fftOut);
    for (qint32 x = 0; x < width; x++) {
        work.deemph[static_cast<size_t>(base) + x] = work.fftOut[fftMargin + x][0] * scale;
    }
}

// Colour step restoration, one de-emphasised row (work.deemph, D units).
//
// The encoder's LF pre-emphasis turns a colour step into three times the
// step, decaying to the new level with a time constant of 0.62 us; its
// deviation limiter (BT.470 Table 4) cuts the top of that off. What the
// limiter took, the de-emphasis cannot give back: the colour makes part of
// the step at once and creeps to the new level over tens of samples - a
// band of the wrong colour right of the edge (yellow to cyan in 75 % bars:
// half the step, then 40 samples for the rest). The larger the step, the
// longer the cut.
//
// The level itself is still in the signal: the deviation settles at it. So,
// per step of the deviation (the largest |d(x + 4) - d(x - 4)| around, 0.45
// or more):
//   - find the overshoot's extreme within 48 samples, where the deviation
//     first comes within 0.10 of it (the end of its rise; the colour's is 3
//     samples later) and where it lets go again (a quarter of the way back
//     to the level 48 samples on);
//   - fit c + B exp(-t / tau) to the deviation over 34 samples from 10 past
//     that point, tau the best of a few around the pre-emphasis's 11 samples
//     (encoders differ); c is the level the colour is heading for;
//   - from the end of the rise to the end of the fitted stretch, raise the
//     colour to c wherever it is short of it, and stretch the rise to meet
//     it. Never past c, never by more than 3/4 of the step.
// Everything is weighted by how large and sharp the step is and how well the
// decay fits an exponential (a colour that is not flat after the edge does
// not), so nothing switches from one line to the next; where the colour is
// not short, nothing changes at all.
void SecamDecoder::restoreColourSteps(FieldWork &work, qint32 row, double strength) const
{
    const TbcMetaData::VideoParameters &videoParameters = secamConfig.videoParameters;
    const qint32 width = videoParameters.fieldWidth;
    const double rate = sampleRate / kStepReferenceRate;
    const auto samples = [&](double count) { return std::max<qint32>(1, static_cast<qint32>(count * rate + 0.5)); };
    const qint32 span = samples(kStepSpan), apart = samples(kStepApart), margin = samples(kStepMargin);
    const qint32 pre = samples(kStepPre), look = samples(kStepLook), far = samples(kStepFar);
    const qint32 skip = samples(kStepSkip), fit = samples(kStepFit), fade = samples(kStepFade);
    const qint32 lag = samples(kStepLag);
    const qint32 x0 = std::clamp<qint32>(videoParameters.activeVideoStart, 0, width);
    const qint32 x1 = std::clamp<qint32>(videoParameters.activeVideoEnd, x0, width);
    const qint32 first = std::max(x0 + margin, std::max(span + apart, pre));
    const qint32 last = std::min(x1 - margin, width - span - apart);
    if (last <= first) return;

    const double *d = &work.demod[static_cast<size_t>(row) * width];
    double *y = &work.deemph[static_cast<size_t>(row) * width];

    // exp(-t / tau) over the fitted stretch, per time constant
    if (work.stepDecay.size() != kStepTaus.size() * static_cast<size_t>(fit)) {
        work.stepDecay.resize(kStepTaus.size() * static_cast<size_t>(fit));
        for (size_t k = 0; k < kStepTaus.size(); k++) {
            for (qint32 i = 0; i < fit; i++) {
                work.stepDecay[k * fit + i] = std::exp(-static_cast<double>(skip + i) / (kStepTaus[k] * rate));
            }
        }
    }

    std::vector<double> &gradient = work.stepGradient;
    gradient.assign(width, 0.0);
    const auto smoothed = [&](qint32 x) {
        return (x <= 0 || x >= width - 1) ? d[x] : (d[x - 1] + d[x] + d[x + 1]) / 3.0;
    };
    for (qint32 x = std::max(span, first - apart); x < std::min(width - span, last + apart + 1); x++) {
        gradient[x] = smoothed(x + span) - smoothed(x - span);
    }
    const auto ramp = [](double value, double lo, double hi) { return std::clamp((value - lo) / (hi - lo), 0.0, 1.0); };

    qint32 x = first;
    while (x < last) {
        const double size = std::abs(gradient[x]);
        bool largest = size >= kStepEdgeLo;
        for (qint32 k = x - apart; largest && k <= x + apart; k++) largest = std::abs(gradient[k]) <= size;
        if (!largest) {
            x++;
            continue;
        }
        const qint32 step = x;
        x += apart + 1;
        const double sign = gradient[step] > 0.0 ? 1.0 : -1.0;
        const qint32 end = step + look;
        if (end + skip + fit >= width - 2) continue;
        const qint32 start = step - pre;
        const double before = sign * y[start];

        double extreme = sign * d[step], farLevel = 0.0;
        for (qint32 t = step; t < end; t++) extreme = std::max(extreme, sign * d[t]);
        for (qint32 t = end - far; t < end; t++) farLevel += sign * d[t];
        farLevel /= far;
        qint32 risen = step;
        while (sign * d[risen] < extreme - kStepPlateau) risen++;
        risen += lag;
        const double releaseLevel = extreme - std::max(kStepPlateau, kStepRelease * (extreme - farLevel));
        qint32 released = end - 1;
        while (sign * d[released] < releaseLevel) released--;

        // Least squares of the deviation on level + overshoot * exp(-t / tau)
        const qint32 fitStart = released + skip, fitEnd = fitStart + fit;
        double residual = -1.0, level = 0.0, overshoot = 0.0;
        for (size_t k = 0; k < kStepTaus.size(); k++) {
            const double *decay = &work.stepDecay[k * fit];
            double s1 = 0.0, s2 = 0.0, sy = 0.0, sey = 0.0;
            for (qint32 i = 0; i < fit; i++) {
                const double value = sign * d[fitStart + i];
                s1 += decay[i];
                s2 += decay[i] * decay[i];
                sy += value;
                sey += decay[i] * value;
            }
            const double det = fit * s2 - s1 * s1;
            if (det <= 1e-12) continue;
            const double c = (s2 * sy - s1 * sey) / det;
            const double b = (fit * sey - s1 * sy) / det;
            double sum = 0.0;
            for (qint32 i = 0; i < fit; i++) {
                const double miss = sign * d[fitStart + i] - c - b * decay[i];
                sum += miss * miss;
            }
            const double rms = std::sqrt(sum / fit);
            if (residual < 0.0 || rms < residual) {
                residual = rms;
                level = c;
                overshoot = b;
            }
        }
        if (residual < 0.0 || overshoot <= 0.0) continue;
        const double weight = strength * ramp(size, kStepEdgeLo, kStepEdgeHi)
            * (1.0 - ramp(residual, kStepResidualLo, kStepResidualHi))
            * ramp(level - before, kStepSizeLo, kStepSizeHi)
            * ramp(overshoot, kStepOvershootLo, kStepOvershootHi);
        if (weight <= 0.0) continue;
        const double atRise = sign * y[risen];
        const double target = std::min(level, atRise + kStepMaxShare * (level - before));
        if (target <= atRise) continue;

        for (qint32 t = risen; t < fitEnd; t++) {
            const double value = sign * y[t];
            const double shortfall = target - value;
            if (shortfall > 0.0) {
                y[t] = sign * (value + weight * shortfall * ramp(static_cast<double>(fitEnd - t), 0.0, static_cast<double>(fade)));
            }
        }
        if (atRise - before > 0.05 * (level - before)) {
            const double gain = std::min((sign * y[risen] - before) / (atRise - before), kStepMaxGain);
            for (qint32 t = start; t < risen; t++) y[t] = sign * (before + (sign * y[t] - before) * gain);
        }
    }
}

void SecamDecoder::decodeField(const SourceVideo::Data &data, FieldWork &work) const
{    const TbcMetaData::VideoParameters &videoParameters = secamConfig.videoParameters;
    const qint32 fieldWidth = videoParameters.fieldWidth;
    const qint32 fieldHeight = videoParameters.fieldHeight;
    const qint32 firstLine = videoParameters.firstActiveFieldLine;
    // The V-interval cutoff for chroma output: the original first active
    // field line before any full-frame widening. Rows below this are
    // V-interval (bottles/test-signal lines) that carry real carrier but are
    // not picture, so their chroma must render neutral even in full-frame
    // mode. They are still demodulated and read for carrier calibration.
    const qint32 chromaFirstLine = (secamConfig.nominalFirstActiveFieldLine >= 0)
                                    ? secamConfig.nominalFirstActiveFieldLine
                                    : firstLine;
    const qint32 numSamples = fieldHeight * fieldWidth;
    const quint16 *fieldData = data.data();

    // Detect a combined luma+chroma input once per work (per decodeFrames
    // call). A chroma TBC carries only the restored FM block riding around
    // the midpoint -- nothing below the block floor (the fixtures measure
    // >= 20k on the 16-bit scale); a combined source carries the full
    // composite, with sync tips far below black on every line (the etienne
    // combined fixture clips at 0). Sync-tip presence selects the narrow
    // combined band; without it the wide libchromadec band lets luma HF
    // own the discriminator wherever the restored carrier is weak (the
    // etienne combined fixture's +deviation carriers sit below the
    // in-band luma noise and decoded as a false ~4.14 MHz cluster).
    if (!work.inputChecked) {
        const double syncLevel = videoParameters.black16bIre
            - 0.25 * static_cast<double>(videoParameters.white16bIre - videoParameters.black16bIre);
        qint32 below = 0, total = 0;
        for (qint32 i = 0; i < numSamples; i += 7) {
            if (static_cast<double>(fieldData[i]) < syncLevel) below++;
            total++;
        }
        work.combinedInput = (total > 0 && below * 100 > total); // >1% of samples below the sync level
        work.inputChecked = true;
        // Combined input starts on the WIDE band: with the block at full
        // level the carrier owns the band and its gentle skirts do not
        // modulate it (the narrow band's steep edges amplitude-modulate and
        // pull a strong carrier - measured: U/V cluster std 724 -> 404 on
        // the wide band). decodeField's calibration falls back to the
        // narrow band when the porch fit fails on it (weak-block capture).
        work.useNarrowBand = false;
        buildChromaMasks(work); // rebuild at the selected band
        if (getDebugState()) {
            std::fprintf(stderr, "SECAMINPUT combined=%d (below-sync %.2f%%)\n",
                         work.combinedInput ? 1 : 0, total > 0 ? 100.0 * below / total : 0.0);
        }
    }

    // Central-window per-row stats over the picture region: the reference
    // envelope scale for validity gating, and the frequency inputs the
    // content-statistics ident fallback reads (libchromadec's centreStats;
    // the bell-free reference path).
    const qint32 centreStart = std::max<qint32>(0, videoParameters.activeVideoStart + 30);
    const qint32 centreEnd = std::max(centreStart + 64,
                                      std::min<qint32>(fieldWidth, videoParameters.activeVideoEnd - 30));
    const auto centreStats = [&](qint32 row, double &freqOut, double &envOut) {
        double freqSum = 0.0, envSum = 0.0;
        qint32 n = 0;
        for (qint32 x = centreStart; x < centreEnd; x++) {
            const size_t i = static_cast<size_t>(row) * fieldWidth + x;
            freqSum += work.fInstRef[i];
            envSum += std::abs(work.analyticRef[i]);
            n++;
        }
        freqOut = (n > 0) ? freqSum / n : 0.0;
        envOut = (n > 0) ? envSum / n : 0.0;
    };
    const auto centreEnvelope = [&](qint32 row) -> double {
        double f, e;
        centreStats(row, f, e);
        return e;
    };

    double activeEnvMedian = 0.0;

    // Filter, discriminate, and calibrate; when the measured carrier pair
    // shows the FM block sits away from where the masks were built (VHS
    // colour-under converters translate the whole block, anti-bell included),
    // recentre the masks on the measurement and redo the field once. The
    // porch measurement runs on the bell-free band path, where a steady
    // in-band carrier is untouched by mask recentring (only the distant band
    // edges move), so one recentre settles it.
    for (qint32 pass = 0; pass < 2; pass++) {
        for (qint32 row = 0; row < fieldHeight; row++) {
            filterRowAnalytic(fieldData, numSamples, row, work);
        }
        for (qint32 row = 0; row < fieldHeight; row++) {
            discriminateRow(work.analytic.data(), numSamples, row,
                            &work.fInst[static_cast<size_t>(row) * fieldWidth], work);
            discriminateRow(work.analyticRef.data(), numSamples, row,
                            &work.fInstRef[static_cast<size_t>(row) * fieldWidth], work);
        }

        // Diagnostic: one-shot per-sample frequency profile across the
        // blanking/front-porch of one picture line, to locate the rest carrier.
        static std::atomic<bool> dumped{false};
        if (getDebugState() && !dumped.exchange(true)) {
            const qint32 probeRow = 30; // a picture line in both trimmed and full-frame
            if (probeRow < fieldHeight) {
                const double *fl = &work.fInst[static_cast<size_t>(probeRow) * fieldWidth];
                std::fprintf(stderr, "SECAMPROBE row=%d firstActiveFieldLine=%d porchStart=%d porchEnd=%d\n",
                             probeRow, firstLine, porchStart, porchEnd);
                for (qint32 x = 0; x <= 210; x += 2) {
                    std::fprintf(stderr, "PROBE x=%d freq=%.1f\n", x, fl[x]);
                }
            }
        }

        // Back-porch reference measurement: per row, the median discriminated
        // frequency and mean analytic envelope over the porch window, both
        // from the bell-free reference path. The median rides out FM clicks
        // and window-edge transients on noisy tape; the flat band response
        // keeps the noise around each carrier symmetric, so the median sits
        // on the carrier instead of being dragged toward the bell centre.
        for (qint32 row = 0; row < fieldHeight; row++) {
            work.porchFreq[row] = 0.0;
            work.porchEnvelope[row] = 0.0;
            std::vector<double> windowFreqs;
            windowFreqs.reserve(static_cast<size_t>(porchEnd - porchStart));
            double envSum = 0.0;
            qint32 n = 0;
            for (qint32 x = porchStart; x < porchEnd; x++) {
                const size_t i = static_cast<size_t>(row) * fieldWidth + x;
                windowFreqs.push_back(work.fInstRef[i]);
                envSum += std::abs(work.analyticRef[i]);
                n++;
            }
            if (n > 0) {
                std::sort(windowFreqs.begin(), windowFreqs.end());
                work.porchFreq[row] = windowFreqs[windowFreqs.size() / 2];
                work.porchEnvelope[row] = envSum / n;
            }
        }

        {
            std::vector<double> activeEnv;
            for (qint32 row = firstLine; row < fieldHeight; row++) {
                activeEnv.push_back(centreEnvelope(row));
            }
            activeEnvMedian = 0.0;
            if (!activeEnv.empty()) activeEnvMedian = medianInPlace(activeEnv);
        }

        // Rows with a usable porch carrier: the reference carrier has the
        // same order of amplitude as the picture FM block, so gate against
        // the picture envelope. A blanked porch leaves only filter leakage,
        // which this rejects.
        const double envThreshold = kColourKillerRatio * activeEnvMedian;
        work.rowValid.assign(fieldHeight, false);
        std::vector<double> validFreqs;
        for (qint32 row = 0; row < fieldHeight; row++) {
            if (envThreshold > 0.0 && work.porchEnvelope[row] > envThreshold) {
                work.rowValid[row] = true;
                validFreqs.push_back(work.porchFreq[row]);
            }
        }

        // Carrier calibration: split the per-line porch frequencies into the
        // two undeviated carriers. The measured pair absorbs converter
        // offsets (ME-SECAM LO arithmetic), so absolute positions are never
        // assumed. A field whose pair fails the separation gate reuses the
        // last good field's pair: the block shift is a property of the
        // capture, not the field, so a stale measurement stays close while
        // the nominal carriers can sit a full deviation away.
        work.fob = work.haveLastGoodCalibration ? work.lastGoodFob : kNominalFob;
        work.for_ = work.haveLastGoodCalibration ? work.lastGoodFor : kNominalFor;
        work.calibrated = false;
        if (static_cast<qint32>(validFreqs.size()) >= kCalibrationMinRows) {
            std::sort(validFreqs.begin(), validFreqs.end());
            const size_t half = validFreqs.size() / 2;
            // Per-cluster medians: FM clicks put long tails on the porch
            // frequency distributions, and a tail-dragged carrier estimate
            // becomes a constant colour-difference offset downstream.
            const double lowMedian = validFreqs[half / 2];
            const double highMedian = validFreqs[half + (validFreqs.size() - half) / 2];
            const double separation = highMedian - lowMedian;
            if (separation > kCalibrationMinSeparationHz && separation < kCalibrationMaxSeparationHz
                && std::abs(lowMedian - kNominalFob) <= kCalibrationMaxCarrierOffsetHz
                && std::abs(highMedian - kNominalFor) <= kCalibrationMaxCarrierOffsetHz) {
                // BT.470: the rest-carrier pair sits EXACTLY 10 x line rate
                // apart (D'b 272 fH, D'r 282 fH -> 156250 Hz on 625/50), and
                // the tape/TBC time base locks the played-back line rate, so
                // the separation is exact in the sample clock. The cluster
                // medians locate the block CENTRE reliably, but their SPLIT
                // is skewed by porch ringing and in-band luma (the etienne
                // combined input measures ~178 kHz against the true
                // 156.25 kHz - that over-split zeroed every neutral line's
                // demod off its rest and tinted the whites). Lock the
                // separation; keep the measured centre.
                const double centre = 0.5 * (lowMedian + highMedian);
                work.fob = centre - 78125.0;
                work.for_ = centre + 78125.0;
                work.calibrated = true;
            }
        }

        if (pass == 0 && work.calibrated) {
            const double measuredOffset =
                0.5 * (work.fob + work.for_) - 0.5 * (kNominalFob + kNominalFor);
            if (std::abs(measuredOffset - work.carrierOffset) > kRecentreThresholdHz) {
                work.carrierOffset = measuredOffset;
                buildChromaMasks(work);
                continue;
            }
        } else if (pass == 0 && !work.calibrated && work.combinedInput && !work.useNarrowBand) {
            // The wide band's porch fit failed on a combined source: the
            // block is too weak to own the wide band (the luma HF takes the
            // discriminator over). Fall back to the narrow block-centred
            // band and re-discriminate.
            work.useNarrowBand = true;
            work.carrierOffset = 0.0;
            buildChromaMasks(work);
            continue;
        }
        break;
    }

    // Combined-input luma, once the masks have settled (they follow the
    // measured block and are rebuilt on recentre): the composite with the FM
    // block taken out. A split chroma TBC has no luma to separate.
    work.lumaTrust = 0.0;
    if (work.combinedInput) separateLuma(fieldData, numSamples, work);

    if (work.calibrated) {
        work.lastGoodFob = work.fob;
        work.lastGoodFor = work.for_;
        work.haveLastGoodCalibration = true;
    } else if (work.haveLastGoodCalibration) {
        qInfo() << "SecamDecoder: porch carrier pair not measurable;"
                << "reusing the last measured subcarriers";
    } else {
        qWarning() << "SecamDecoder: porch carrier pair not measurable;"
                   << "using nominal subcarriers";
    }

    const double split = 0.5 * (work.fob + work.for_);

    // D'R sits on the upper rest carrier, D'B on the lower. The sequence
    // alternates strictly at line rate (BT.470), so rather than trusting each
    // line's own measurement, fit the better of the two possible parities
    // over the measurable picture rows: a noisy line can land on the wrong
    // side, the majority never does. The measured pair (not the fixed block
    // centre) splits the clusters, so a converter offset that moves both
    // carriers cannot break the vote.
    qint32 agreeEvenIsRed = 0;
    qint32 picture = 0;
    for (qint32 row = firstLine; row < fieldHeight; row++) {
        if (!work.rowValid[row]) continue;
        const bool measuredRed = work.porchFreq[row] > split;
        if (measuredRed == ((row % 2) == 0)) agreeEvenIsRed++;
        picture++;
    }
    // A porch fit is only trusted when it measured enough rows decisively
    // (libchromadec Auto's gate: >= 8 rows at >= 0.6 confidence). A combined
    // luma+chroma source whose restored rest carrier is weak (the etienne
    // fixture's porch carrier sits ~5 dB above the in-band noise) votes at
    // coin-flip confidence -- trusting it flickers the D'R/D'B lattice
    // field to field.
    qint32 identSource = 0;
    work.identSource = 0; // Diagnostic: 0 = porch, 1 = content, 2 = bottles
    const double porchConfidence = (picture > 0)
        ? static_cast<double>(std::max(agreeEvenIsRed, picture - agreeEvenIsRed)) / picture
        : 0.0;
    // libchromadec Auto accepts a porch fit at >= 0.6 confidence; a marginal
    // fit on a weak-porch source (the etienne fixture's field 2 voted 0.62
    // and landed on the wrong side of the BR.469 four-field cycle) is also
    // cross-checked here against a decisive bottles fit, which wins from
    // 0.75 upward (the same bar libchromadec requires of the bottles fit
    // itself). A decisive porch fit (>= 0.75) is never replaced.
    if (picture < 8 || porchConfidence < 0.75) {
        // Field-ident bottles (BT.470-6 option B, libchromadec Auto's second
        // mechanism): trapezoids on the early vertical-interval lines, Dr
        // lines deviated far positive and Db lines far negative, so the
        // carrier split separates them trivially. The etienne capture
        // carries them (rows 6-14 read the Db bottle at ~3.90 MHz, ~0.35 MHz
        // below foB) while its weak restored porch carrier cannot vote.
        qint32 bottleRows = 0;
        qint32 bottleAgreeEvenIsRed = 0;
        const qint32 bottleLast = std::min<qint32>(15, fieldHeight - 1);
        // Bottle plausibility: the BT.470-6 option-B trapezoids deviate the
        // subcarrier to the full-scale extremes, fob-350 kHz (Db) / for+350 kHz
        // (Dr), following the measured carrier pair. libchromadec's fitBottles
        // trusts the envelope gate alone (its sources carry level bottles on
        // every ident line); on captures whose one polarity of bottles is
        // barely above the noise (the etienne capture's Dr bottles sit ~20 dB
        // under its Db bottles), a noise-floor row can pass the envelope gate
        // yet read a band-edge frequency, voting garbage. Only rows that read
        // an actual bottle plateau vote.
        const double bottleDb = work.fob - 350000.0;
        const double bottleDr = work.for_ + 350000.0;
        constexpr double kBottleToleranceHz = 200000.0;
        for (qint32 row = 5; row <= bottleLast; row++) {
            double f, e;
            centreStats(row, f, e);
            if (activeEnvMedian <= 0.0 || e < 0.5 * activeEnvMedian) continue;
            if (std::abs(f - bottleDb) > kBottleToleranceHz
                && std::abs(f - bottleDr) > kBottleToleranceHz) continue;
            const bool measuredRed = f > split;
            if (measuredRed == ((row % 2) == 0)) bottleAgreeEvenIsRed++;
            bottleRows++;
        }
        const double bottleConfidence = (bottleRows > 0)
            ? static_cast<double>(std::max(bottleAgreeEvenIsRed, bottleRows - bottleAgreeEvenIsRed)) / bottleRows
            : 0.0;
        // Diagnostic: dump the per-row bottle inputs on the first field
        // whose bottles fit fails to win, to see why.
        static std::atomic<bool> bottleDumped{false};
        if (getDebugState() && !(bottleRows >= 4 && bottleConfidence >= 0.75) && !bottleDumped.exchange(true)) {
            for (qint32 row = 5; row <= bottleLast && row < fieldHeight; row++) {
                double f, e;
                centreStats(row, f, e);
                std::fprintf(stderr, "BOTTLEDIAG row=%d freq=%.1f env=%.1f gate=%.1f %s\n",
                             row, f, e, 0.5 * activeEnvMedian,
                             (activeEnvMedian > 0.0 && e >= 0.5 * activeEnvMedian) ? "PASS" : "fail");
            }
            std::fprintf(stderr, "BOTTLEDIAG summary rows=%d agree=%d conf=%.2f\n",
                         bottleRows, bottleAgreeEvenIsRed, bottleConfidence);
        }
        if (bottleRows >= 4 && bottleConfidence >= 0.75) {
            agreeEvenIsRed = bottleAgreeEvenIsRed;
            picture = bottleRows;
            identSource = 2;
            work.identSource = 2;
        } else {
            // Content-statistics fallback (libchromadec Auto's last resort):
            // a line's mean discriminated frequency sits near its own
            // carrier (real content averages toward low saturation), so a
            // median split over the active rows recovers the alternation
            // without trusting absolute carrier positions.
            std::vector<qint32> contentRows;
            std::vector<double> contentFreqs;
            for (qint32 row = firstLine; row < fieldHeight; row++) {
                double f, e;
                centreStats(row, f, e);
                if (activeEnvMedian <= 0.0 || e < 0.3 * activeEnvMedian) continue;
                contentRows.push_back(row);
                contentFreqs.push_back(f);
            }
            if (static_cast<qint32>(contentRows.size()) >= 16) {
                std::vector<double> sorted = contentFreqs;
                const double median = medianInPlace(sorted);
                agreeEvenIsRed = 0;
                picture = 0;
                for (size_t i = 0; i < contentRows.size(); i++) {
                    const bool measuredRed = contentFreqs[i] > median;
                    if (measuredRed == ((contentRows[i] % 2) == 0)) agreeEvenIsRed++;
                    picture++;
                }
                identSource = 1;
                work.identSource = 1;
            }
        }
    }
    const bool drOnEven = (picture == 0) ? false : (agreeEvenIsRed * 2) >= picture;

    for (qint32 row = 0; row < fieldHeight; row++) {
        work.lineIsRed[row] = ((row % 2) == 0) == drOnEven;
    }

    // Diagnostic: capture vote tally + calibration. Confidence is the
    // majority share whichever parity won.
    work.parityEvenIsRed = agreeEvenIsRed;
    work.parityPicture = picture;
    work.parityDrOnEven = drOnEven;
    work.parityConfidence = (picture > 0)
        ? static_cast<double>(std::max(agreeEvenIsRed, picture - agreeEvenIsRed)) / picture
        : 0.0;

    // Per-line rest refinement (smoothed): tape wow/flutter moves the FM
    // block line to line, so a field-constant zero tints every line
    // differently (colour bleeding into whites/neutrals, where the deviation
    // is pure rest) and smears the U/V clusters. Each valid row's porch
    // median IS that line's rest carrier; the raw reading carries ~5 kHz of
    // porch noise (more than the wow it corrects on clean captures), so the
    // per-row rests are smoothed with a same-parity moving average (17 rows
    // ~ 2 ms - tracks wow/flutter components to a few hundred Hz, averages
    // the porch noise ~4x). Rows with an unusable or implausible porch read
    // (beyond the calibration sanity gate) contribute nothing and inherit
    // the smoothed neighbourhood, falling back to the field pair.
    std::vector<double> rowZero(fieldHeight);
    std::vector<char> rowRestUsable(fieldHeight, 0);
    for (qint32 row = 0; row < fieldHeight; row++) {
        const double fieldZero = work.lineIsRed[row] ? work.for_ : work.fob;
        // fieldZero already carries the measured carrier pair, so a porch read
        // further than kRowRestMaxDevHz from it is not the rest carrier: VHS
        // fields whose restored porch is corrupt read ~+-100 kHz there, and
        // trusting them tints the whole field magenta. When the field's own
        // pair failed to calibrate, its porch reads are not trusted at all.
        const bool usable = row >= chromaFirstLine && work.rowValid[row] && work.calibrated
            && std::abs(work.porchFreq[row] - fieldZero) <= kRowRestMaxDevHz;
        rowRestUsable[row] = usable ? 1 : 0;
        rowZero[row] = usable ? work.porchFreq[row] : fieldZero;
    }
    {
        const qint32 half = 16; // same-parity rows +-16 = 17 samples ~ 2 ms
        for (qint32 row = 0; row < fieldHeight; row++) {
            double sum = 0.0;
            qint32 n = 0;
            for (qint32 r = row - 2 * half; r <= row + 2 * half; r += 2) {
                if (r < 0 || r >= fieldHeight || !rowRestUsable[r]) continue;
                sum += rowZero[r];
                n++;
            }
            if (n >= 3) rowZero[row] = sum / n;
            // else: keep the raw value (valid rows keep their own porch
            // median; invalid rows keep the field pair)
        }
    }

    std::vector<bool> hasDr(fieldHeight, false);
    std::vector<bool> hasDb(fieldHeight, false);

    // Chroma noise floor from the same porch windows used for calibration:
    // median absolute deviation of the per-line porch frequencies about their
    // component's carrier (feeds the click concealment threshold below).
    // Only meaningful when the porch pair measured well -- on a source whose
    // porch readings are noise (weak combined-source rest carrier), the MAD
    // is garbage and its concealment-overshoot term would disable the stage,
    // so it is zeroed and the level-based threshold stands alone.
    if (identSource == 0) {
        std::vector<double> porchDeviations;
        for (qint32 row = firstLine; row < fieldHeight; row++) {
            if (!work.rowValid[row]) continue;
            const double centre = work.porchFreq[row] > split ? work.for_ : work.fob;
            porchDeviations.push_back(std::abs(work.porchFreq[row] - centre));
        }
        work.noiseMadHz = medianInPlace(porchDeviations);
    } else {
        work.noiseMadHz = 0.0;
    }

    // Phase A: raw per-sample deviation in D'B/D'R units. One component per
    // line, matching the SECAM line sequence; the other component's slot is
    // left for the one-line hold. No de-emphasis yet -- click concealment and
    // the deviation rail run on the raw deviation so a spike is bounded
    // before the LF boost can amplify it. The colour killer zeroes samples
    // with no carrier (sync/V-interval, dropouts) so the deviation rail does
    // not clamp that noise to a coloured value, and rows below the nominal
    // first active line (V-interval bottles/test lines) are zeroed too: they
    // carry carrier but are not picture, so their demodulated deviation would
    // render as coloured garbage in full-frame.
    const double killerLevel = kColourKillerRatio * activeEnvMedian;
    for (qint32 row = 0; row < fieldHeight; row++) {
        double *demodLine = &work.demod[static_cast<size_t>(row) * fieldWidth];
        if (row < chromaFirstLine) {
            for (qint32 x = 0; x < fieldWidth; x++) demodLine[x] = 0.0;
            hasDr[row] = work.lineIsRed[row];
            hasDb[row] = !work.lineIsRed[row];
            continue;
        }
        const double *fInstLine = &work.fInst[static_cast<size_t>(row) * fieldWidth];
        const std::complex<double> *envRefLine = &work.analyticRef[static_cast<size_t>(row) * fieldWidth];
        const bool isRed = work.lineIsRed[row];
        // Per-line smoothed rest (see the rowZero table above): the zero
        // tracks this line's own rest carrier instead of the field pair.
        const double zero = rowZero[row];
        const double deviation = isRed ? kDeviationDr : kDeviationDb;
        for (qint32 x = 0; x < fieldWidth; x++) {
            demodLine[x] = (killerLevel > 0.0 && std::abs(envRefLine[x]) < killerLevel)
                               ? 0.0
                               : (fInstLine[x] - zero) / deviation;
        }
        hasDr[row] = isRed;
        hasDb[row] = !isRed;

        // Diagnostic: mean fInst/demod per 1/8th of the active area on
        // one Db row and one Dr row (row 30 and 31: the active region only).
        // One-shot, like SECAMPROBE.
        static std::atomic<bool> barDumped{false};
        if (getDebugState() && (row == 30 || row == 31) && !barDumped.load()) {
            const qint32 lo = videoParameters.activeVideoStart;
            const qint32 hi = videoParameters.activeVideoEnd;
            for (qint32 b = 0; b < 8; b++) {
                const qint32 blo = lo + (hi - lo) * b / 8;
                const qint32 bhi = lo + (hi - lo) * (b + 1) / 8;
                double fs = 0.0, ds = 0.0, es = 0.0;
                for (qint32 x = blo; x < bhi; x++) {
                    fs += fInstLine[x];
                    ds += demodLine[x];
                    es += std::abs(envRefLine[x]);
                }
                const qint32 n = bhi - blo;
                std::fprintf(stderr, "BARDIAG row=%d comp=%s band%d x[%d:%d] freq=%.0f demod=%+.3f env=%.0f\n",
                             row, isRed ? "Dr" : "Db", b, blo, bhi, fs / n, ds / n, es / n);
            }
            if (row == 31) barDumped.store(true);
        }
    }

    // Phase B: FM click concealment ("SECAM fire" suppression). On a combined
    // luma+chroma source a luma transition inside the chroma block makes the
    // discriminator spike (deviation overshoot) or the carrier envelope
    // collapse, and that sample reads as a bright dot. Detect those samples
    // and conceal them: short spans are linearly interpolated across, wider
    // spans borrow the previous same-component line (row-2, already concealed
    // since rows run top-down). Ported from libchromadec's SecamDecoder,
    // including the noise-adaptive overshoot term (a real sample never
    // exceeds the Table 4 maxima, so anything beyond them by the overshoot
    // factor -- which grows with the measured porch noise floor -- is a
    // click). Level 0 bypasses the stage entirely.
    if (secamConfig.clickNrLevel > 0.0) {
        const double level = qBound(0.0, secamConfig.clickNrLevel, 2.0);
        // Envelope dip threshold: the carrier envelope collapses to this
        // fraction of the row's median over the active region.
        const double dipDb = 12.0 - 6.0 * level;
        const double envRatio = std::pow(10.0, -dipDb / 20.0);
        // Deviation overshoot in Table 4 max-deviation multiples.
        const double overshoot = std::max(2.6 - 1.6 * level, 1.15)
                                 + 6.0 * work.noiseMadHz / 506000.0;
        const qint32 detectStart = std::max<qint32>(0, videoParameters.activeVideoStart - 8);
        const qint32 detectEnd = std::min<qint32>(fieldWidth, videoParameters.activeVideoEnd + 8);

        std::vector<double> rowEnv;
        std::vector<char> flagged(fieldWidth, 0);
        for (qint32 row = firstLine; row < fieldHeight; row++) {
            double *demodLine = &work.demod[static_cast<size_t>(row) * fieldWidth];
            const std::complex<double> *analyticLine = &work.analytic[static_cast<size_t>(row) * fieldWidth];
            const bool isRed = work.lineIsRed[row];
            const double loBound = isRed ? kDevDrLo : kDevDbLo;
            const double hiBound = isRed ? kDevDrHi : kDevDbHi;
            const double flagLo = loBound * overshoot;
            const double flagHi = hiBound * overshoot;

            // Row median envelope over the detect region is the reference
            // for the dip test; the band filter keeps even a dead carrier's
            // leakage near a quarter of nominal, so a deeper dip is needed
            // to catch real holes.
            rowEnv.clear();
            for (qint32 x = detectStart; x < detectEnd; x++) rowEnv.push_back(std::abs(analyticLine[x]));
            if (rowEnv.empty()) continue;
            std::sort(rowEnv.begin(), rowEnv.end());
            const double envRef = rowEnv[rowEnv.size() / 2];
            if (envRef <= 0.0) continue;
            const double envFloor = envRef * envRatio;

            std::fill(flagged.begin(), flagged.end(), 0);
            bool any = false;
            for (qint32 x = detectStart; x < detectEnd; x++) {
                if (demodLine[x] < flagLo || demodLine[x] > flagHi || std::abs(analyticLine[x]) < envFloor) {
                    flagged[x] = 1;
                    any = true;
                }
            }
            if (!any) continue;

            qint32 x = detectStart;
            while (x < detectEnd) {
                if (!flagged[x]) { x++; continue; }
                qint32 runEnd = x;
                while (runEnd < detectEnd && flagged[runEnd]) runEnd++;
                const qint32 spanStart = std::max<qint32>(0, x - 3);
                const qint32 spanEnd = std::min<qint32>(fieldWidth, runEnd + 3);

                if (spanEnd - spanStart <= 48 && spanStart > 0 && spanEnd < fieldWidth) {
                    // Short span: linearly interpolate across the click.
                    const double before = demodLine[spanStart - 1];
                    const double after = demodLine[spanEnd];
                    const qint32 n = spanEnd - spanStart + 1;
                    for (qint32 i = spanStart; i < spanEnd; i++) {
                        demodLine[i] = before + (after - before) * (i - spanStart + 1) / n;
                    }
                } else if (row >= 2) {
                    // Wide span: borrow the previous same-component line
                    // (row-2). It was already concealed if it needed to be.
                    const double *prev = &work.demod[static_cast<size_t>(row - 2) * fieldWidth];
                    for (qint32 i = spanStart; i < spanEnd; i++) demodLine[i] = prev[i];
                } else {
                    for (qint32 i = spanStart; i < spanEnd; i++) demodLine[i] = 0.0;
                }
                x = spanEnd;
            }
        }
    }

    // Phase C: deviation rail. Clamp every sample to the BT.470 Table 4 maxima
    // (in D'B/D'R units) before de-emphasis. Whatever clicks the concealment
    // missed (or all of them when it is bypassed) is bounded here so the LF
    // boost cannot blow a residual spike up into a visible streak.
    for (qint32 row = 0; row < fieldHeight; row++) {
        if (row < chromaFirstLine) continue;
        double *demodLine = &work.demod[static_cast<size_t>(row) * fieldWidth];
        const bool isRed = work.lineIsRed[row];
        const double loBound = isRed ? kDevDrLo : kDevDbLo;
        const double hiBound = isRed ? kDevDrHi : kDevDbHi;
        for (qint32 x = 0; x < fieldWidth; x++) {
            demodLine[x] = std::clamp(demodLine[x], loBound, hiBound);
        }
    }

    // Phase D: exact LF de-emphasis (frequency-domain inverse of the encoder
    // pre-correction) + scale from D'B/D'R to the colour-difference units the
    // output stage expects. V-interval rows stay zeroed. With a clean carrier
    // on a composite input, the colour steps the encoder's limiter left short
    // are restored on the way (the same trust as the luma separation: a
    // noisy or tape carrier is left as it is).
    const double stepRestore = std::clamp(secamConfig.stepRestore, 0.0, 1.0) * work.lumaTrust;
    // The colour of a composite signal arrives ahead of its luma here: the
    // colour low-pass of this decoder has no delay, a receiver's has, and the
    // encoders time the colour for a receiver. Measured at the 50 % points of
    // the 75 % bars' edges, colour against luma: 1.7 samples early (hacktv
    // EBU bars) and 3.0 (PM5544 generator) at 17.73 MHz.
    // Tape is not delayed unless asked: recordings differ. The 75 % bars of
    // three Quadruplex SECAM tapes decoded to composite TBCs measure 3.3 /
    // 3.9 samples early (U / V), 0.6 / 0.9 late, and on programme material
    // the colour starts early at dark-to-bright edges and ends on time or
    // late at bright-to-dark ones, which no delay mends.
    // On a direct capture the delay is all or nothing, whatever the carrier
    // trust: noise does not move the colour, and a delay that followed the
    // trust would shift the colour from field to field on a capture that
    // sits between clean and noisy.
    const bool directComposite = work.combinedInput && !isTapeRecording(secamConfig.videoParameters);
    const double colourDelay = std::max(0.0, secamConfig.compositeColourDelay) * 1e-9 * sampleRate
        * ((secamConfig.colourDelayExplicit || directComposite) ? 1.0 : 0.0);
    for (qint32 row = 0; row < fieldHeight; row++) {
        const bool isRed = work.lineIsRed[row];
        double *dst = isRed ? &work.dr[static_cast<size_t>(row) * fieldWidth]
                            : &work.db[static_cast<size_t>(row) * fieldWidth];
        if (row < chromaFirstLine) {
            for (qint32 x = 0; x < fieldWidth; x++) dst[x] = 0.0;
            continue;
        }
        filterRowDeemphasis(work, numSamples, row, isRed);
        if (stepRestore > 0.0) restoreColourSteps(work, row, stepRestore);
        const double unit = isRed ? 1.0 / kDrScale : 1.0 / kDbScale;
        const double *deemphLine = &work.deemph[static_cast<size_t>(row) * fieldWidth];
        if (colourDelay <= 0.0) {
            for (qint32 x = 0; x < fieldWidth; x++) {
                dst[x] = deemphLine[x] * unit * secamConfig.chromaGain;
            }
            continue;
        }
        // Delayed by a fraction of a sample: cubic (Lagrange) interpolation,
        // the colour being many times oversampled
        const qint32 whole = static_cast<qint32>(std::floor(colourDelay));
        const double f = 1.0 - (colourDelay - whole);          // position between the taps at -1 - whole and -whole
        const double w0 = -f * (f - 1.0) * (f - 2.0) / 6.0;
        const double w1 = (f + 1.0) * (f - 1.0) * (f - 2.0) / 2.0;
        const double w2 = -(f + 1.0) * f * (f - 2.0) / 2.0;
        const double w3 = (f + 1.0) * f * (f - 1.0) / 6.0;
        const auto at = [&](qint32 x) { return deemphLine[std::clamp<qint32>(x, 0, fieldWidth - 1)]; };
        for (qint32 x = 0; x < fieldWidth; x++) {
            const qint32 i = x - whole - 1;
            dst[x] = (w0 * at(i - 1) + w1 * at(i) + w2 * at(i + 1) + w3 * at(i + 2)) * unit * secamConfig.chromaGain;
        }
    }

    // Phase E: one-line hold. Each line carries only one component; fill the
    // other from the nearest same-component lines.
    fillChannel(work.dr, hasDr, fieldHeight, fieldWidth);
    fillChannel(work.db, hasDb, fieldHeight, fieldWidth);
}

void SecamDecoder::decodeFrames(const QVector<SourceField>& inputFields,
                                qint32 startIndex,
                                qint32 endIndex,
                                QVector<ComponentFrame>& componentFrames)
{
    const TbcMetaData::VideoParameters &videoParameters = secamConfig.videoParameters;
    bool ignoreUV = false;

    const qint32 fieldWidth = videoParameters.fieldWidth;
    const qint32 fieldHeight = videoParameters.fieldHeight;
    const qint32 frameHeight = (fieldHeight * 2) - 1;

    // ComponentFrame's Y/U/V are all expected on the same scale as the
    // original composite signal (see componentframe.h), i.e. spanning
    // black16bIre..white16bIre -- not the fraction of the luma range that the
    // colour difference signals demodulate to.
    const double yRange = static_cast<double>(videoParameters.white16bIre - videoParameters.black16bIre);

    // Optional hue rotation (--chroma-phase): rotate the (D'B, D'R) colour-
    // difference vector. dr/db are stored in (R'-Y')/(B'-Y') units (Phase D
    // divides out kDrScale/kDbScale), so a 2D rotation here is a true hue
    // rotation. Default 0 degrees is the identity (no change to the output).
    const double phaseRad = secamConfig.chromaPhase * M_PI / 180.0;
    const double cosPhase = std::cos(phaseRad);
    const double sinPhase = std::sin(phaseRad);

    FieldWork work[2];
    work[0].init(blockSize, fieldHeight, fieldWidth);
    work[1].init(blockSize, fieldHeight, fieldWidth);
    buildChromaMasks(work[0]);
    buildChromaMasks(work[1]);

    for (qint32 fieldIndex = startIndex, frameIndex = 0; fieldIndex < endIndex; fieldIndex += 2, frameIndex++) {
        componentFrames[frameIndex].init(videoParameters, ignoreUV);

        decodeField(inputFields[fieldIndex].data, work[0]);
        decodeField(inputFields[fieldIndex + 1].data, work[1]);

        // Diagnostic: per-field calibration + parity vote, keyed to the
        // absolute field seqNo so frames can be ordered across threads.
        for (int half = 0; getDebugState() && half < 2; half++) {
            const auto &sf = inputFields[fieldIndex + half].field;
            std::fprintf(stderr, "SECAMDIAG seqNo=%d isFirst=%d secamFLIR=%d half=%d fob=%.1f for=%.1f offset=%.1f calibrated=%d ident=%d drOnEven=%d agree=%d picture=%d confidence=%.2f noiseMad=%.1f\n",
                         sf.seqNo, sf.isFirstField ? 1 : 0, sf.secamFirstLineIsRed ? 1 : 0, half,
                         work[half].fob, work[half].for_, work[half].carrierOffset,
                         work[half].calibrated ? 1 : 0, work[half].identSource,
                         work[half].parityDrOnEven ? 1 : 0,
                         work[half].parityEvenIsRed, work[half].parityPicture,
                         work[half].parityConfidence, work[half].noiseMadHz);
        }

        for (qint32 y = 0; y < frameHeight; y++) {
            const qint32 half = y % 2;
            const qint32 row = y / 2;
            const SourceVideo::Data &data = inputFields[fieldIndex + half].data;
            const quint16 *inputLine = data.data() + (static_cast<size_t>(row) * fieldWidth);

            double *outY = componentFrames[frameIndex].y(y);
            double *outU = componentFrames[frameIndex].u(y);
            double *outV = componentFrames[frameIndex].v(y);
            const double *drRow = &work[half].dr[static_cast<size_t>(row) * fieldWidth];
            const double *dbRow = &work[half].db[static_cast<size_t>(row) * fieldWidth];

            for (qint32 x = 0; x < fieldWidth; x++) {
                // A chroma-only TBC has no luma content in the input line (the
                // real luma comes from the separate luma TBC downstream), so
                // the input passes straight through. A combined luma+chroma
                // input IS the composite: output the block-low-passed luma
                // instead, so the FM subcarrier block (steady carriers AND
                // colour-edge transient sidebands) does not ride into the
                // video as luma dots.
                outY[x] = work[half].combinedInput
                    ? work[half].lumaFiltered[static_cast<size_t>(row) * fieldWidth + x]
                    : inputLine[x];
                const double dbVal = dbRow[x];
                const double drVal = drRow[x];
                const double dbRot = dbVal * cosPhase - drVal * sinPhase;
                const double drRot = dbVal * sinPhase + drVal * cosPhase;
                outV[x] = (drRot * yRange) / DR_TO_V_SCALE;
                outU[x] = (dbRot * yRange) / DB_TO_U_SCALE;
            }
        }

        ComponentFrame &frame = componentFrames[frameIndex];
        const qint32 activeStart = std::max(0, videoParameters.activeVideoStart);
        const qint32 activeEnd = std::min(fieldWidth, videoParameters.activeVideoEnd);

        // End of line: fade U/V over the last rightEdgeFix samples (up to a few
        // samples past the active area, where the transient ends) toward the
        // mean of the kRightEdgeRefSamples samples just before the zone.
        if (secamConfig.rightEdgeFix > 0) {
            constexpr qint32 kRightEdgeRefSamples = 16;
            const qint32 zoneEnd = std::min(fieldWidth, videoParameters.activeVideoEnd + 6);
            const qint32 length = std::min(secamConfig.rightEdgeFix, zoneEnd / 2);
            const qint32 zoneStart = zoneEnd - length;
            for (qint32 y = 0; y < frameHeight; y++) {
                double *u = frame.u(y);
                double *v = frame.v(y);
                double refU = 0.0, refV = 0.0;
                for (qint32 x = zoneStart - kRightEdgeRefSamples; x < zoneStart; x++) {
                    refU += u[x];
                    refV += v[x];
                }
                refU /= kRightEdgeRefSamples;
                refV /= kRightEdgeRefSamples;
                for (qint32 x = zoneStart; x < fieldWidth; x++) {
                    const double t = x >= zoneEnd ? 1.0 : 0.5 - 0.5 * std::cos(M_PI * (x - zoneStart) / length);
                    u[x] = (1.0 - t) * u[x] + t * refU;
                    v[x] = (1.0 - t) * v[x] + t * refV;
                }
            }
        }

        // Head-switching lines: linear interpolation, within each field,
        // between the nearest good lines above and below the damaged span (or
        // a copy of the line above when the span reaches the picture end).
        if (secamConfig.repairCount > 0 && secamConfig.repairFromBottom > 0) {
            const qint32 pictureEnd = std::min(frameHeight, videoParameters.lastActiveFrameLine);
            const qint32 spanStart = pictureEnd - secamConfig.repairFromBottom;
            const qint32 spanEnd = std::min(pictureEnd, spanStart + secamConfig.repairCount);
            for (qint32 y = std::max(0, spanStart); y < spanEnd; y++) {
                qint32 above = y - 2;
                while (above >= spanStart) above -= 2;
                qint32 below = y + 2;
                while (below < spanEnd) below += 2;
                if (above < 0) continue;
                double *u = frame.u(y);
                double *v = frame.v(y);
                const double *uAbove = frame.u(above);
                const double *vAbove = frame.v(above);
                if (below >= pictureEnd) {
                    for (qint32 x = activeStart; x < activeEnd; x++) {
                        u[x] = uAbove[x];
                        v[x] = vAbove[x];
                    }
                    continue;
                }
                const double t = static_cast<double>(y - above) / (below - above);
                const double *uBelow = frame.u(below);
                const double *vBelow = frame.v(below);
                for (qint32 x = activeStart; x < activeEnd; x++) {
                    u[x] = (1.0 - t) * uAbove[x] + t * uBelow[x];
                    v[x] = (1.0 - t) * vAbove[x] + t * vBelow[x];
                }
            }
        }

        // First lines of the picture: copy the chroma of the first good line
        // of the same field.
        if (secamConfig.topFix > 0) {
            const qint32 top = std::max(0, videoParameters.firstActiveFrameLine - 1);
            const qint32 good = videoParameters.firstActiveFrameLine + secamConfig.topFix;
            for (qint32 y = top; y < good && y < frameHeight; y++) {
                const qint32 source = good + ((y - good) % 2 != 0 ? 1 : 0);
                if (source >= frameHeight) break;
                const double *uSource = frame.u(source);
                const double *vSource = frame.v(source);
                double *u = frame.u(y);
                double *v = frame.v(y);
                for (qint32 x = activeStart; x < activeEnd; x++) {
                    u[x] = uSource[x];
                    v[x] = vSource[x];
                }
            }
        }

        // Luma-guided chroma reconstruction over the active picture, on the
        // whole frame (both fields interleaved, so ry counts frame lines).
        const bool measureFrame = (secamConfig.bleedMeasure || secamConfig.lfMeasure)
            && (inputFields[fieldIndex].fieldNumber / 2) % std::max(1, secamConfig.measureStride) == 0;
        // A composite input is its own guide: the low-passed luma the Y
        // output carries. The guide file given with it can only be that
        // same composite, whose FM carrier the guided stages would take for
        // luma detail and imprint on the colour.
        const bool ownGuide = work[0].combinedInput && work[1].combinedInput;
        if ((secamConfig.guideRadiusX > 0 || secamConfig.bleed.enabled() || measureFrame)
            && (ownGuide
                || (!inputFields[fieldIndex].guide.isEmpty() && !inputFields[fieldIndex + 1].guide.isEmpty()))) {
            if (ownGuide && !ownGuideNoted.test_and_set()) {
                qInfo() << "SECAM: composite input, the luma guide is the input's own low-passed luma";
            }
            const qint32 x0 = std::max(0, videoParameters.activeVideoStart);
            const qint32 x1 = std::min(fieldWidth, videoParameters.activeVideoEnd);
            const qint32 y0 = std::max(0, videoParameters.firstActiveFrameLine - 1);
            const qint32 y1 = std::min(frameHeight, videoParameters.lastActiveFrameLine);
            const qint32 w = x1 - x0, h = y1 - y0;
            if (w > 0 && h > 0) {
                const double black = videoParameters.black16bIre;
                std::vector<double> guide(static_cast<size_t>(w) * h), u(guide.size()), v(guide.size());
                for (qint32 yy = 0; yy < h; yy++) {
                    const qint32 y = y0 + yy;
                    const size_t lineStart = static_cast<size_t>(y / 2) * fieldWidth;
                    const double *ownLine = ownGuide ? work[y % 2].lumaFiltered.data() + lineStart : nullptr;
                    const quint16 *guideLine = ownGuide ? nullptr
                        : inputFields[fieldIndex + (y % 2)].guide.data() + lineStart;
                    const double *uLine = componentFrames[frameIndex].u(y);
                    const double *vLine = componentFrames[frameIndex].v(y);
                    for (qint32 xx = 0; xx < w; xx++) {
                        const size_t i = static_cast<size_t>(yy) * w + xx;
                        guide[i] = ((ownGuide ? ownLine[x0 + xx] : guideLine[x0 + xx]) - black) / yRange;
                        u[i] = uLine[x0 + xx];
                        v[i] = vLine[x0 + xx];
                    }
                }
                // The bleed stage and the step measurements work in normalised
                // Cb / Cr (+-0.5 full scale): U and V carry the composite scale
                // factors 0.4921 / 0.8773 of (B'-Y') / (R'-Y'), and Cb / Cr
                // divide those by 2 (1 - Kb) and 2 (1 - Kr).
                constexpr double kCb = 2.0 * (1.0 - 0.114) * 0.49211104112248356;
                constexpr double kCr = 2.0 * (1.0 - 0.299) * 0.87728321993817867;
                // Border detection reads the chroma as decoded; the LF steps
                // read it after the guided filter.
                std::vector<double> unRaw, vnRaw;
                if (measureFrame && secamConfig.lfMeasure) {
                    unRaw.resize(u.size()); vnRaw.resize(v.size());
                    for (size_t i = 0; i < u.size(); i++) {
                        unRaw[i] = u[i] / (yRange * kCb);
                        vnRaw[i] = v[i] / (yRange * kCr);
                    }
                }
                if (secamConfig.guideRadiusX > 0) {
                    guidedFilter(guide, u, w, h, secamConfig.guideRadiusX, secamConfig.guideRadiusY, secamConfig.guideEps);
                    guidedFilter(guide, v, w, h, secamConfig.guideRadiusX, secamConfig.guideRadiusY, secamConfig.guideEps);
                }
                if (measureFrame && secamConfig.lfMeasure) {
                    std::vector<double> un(u.size()), vn(v.size());
                    for (size_t i = 0; i < u.size(); i++) {
                        un[i] = u[i] / (yRange * kCb);
                        vn[i] = v[i] / (yRange * kCr);
                    }
                    // Line anomaly: how far each line is from its same-field
                    // neighbours (second difference, one-sided at the ends),
                    // median over the line, D'B + D'R.
                    std::vector<float> rows(h, 0.0f);
                    std::vector<double> e(w);
                    for (const std::vector<double> *plane : {&unRaw, &vnRaw}) {
                        for (qint32 yy = 0; yy < h; yy++) {
                            const double *line = plane->data() + static_cast<size_t>(yy) * w;
                            const auto at = [&](qint32 r) { return plane->data() + static_cast<size_t>(r) * w; };
                            for (qint32 xx = 0; xx < w; xx++) {
                                if (yy >= 2 && yy + 2 < h) e[xx] = std::abs(line[xx] - 0.5 * (at(yy - 2)[xx] + at(yy + 2)[xx]));
                                else if (yy < 2) e[xx] = (yy + 2 < h) ? std::abs(line[xx] - at(yy + 2)[xx]) : 0.0;
                                else e[xx] = std::abs(line[xx] - at(yy - 2)[xx]);
                            }
                            std::nth_element(e.begin(), e.begin() + w / 2, e.end());
                            rows[yy] += static_cast<float>(e[w / 2]);
                        }
                    }
                    // Right edge: colour shift of each of the last kEdgeColumns
                    // samples against the 20 before them, median over the lines.
                    std::vector<float> edgeDb, edgeDr;
                    if (w > kEdgeColumns + 20 && h > 2 * kBorderBottomLines) {
                        for (const auto &[plane, out] : {std::pair{&unRaw, &edgeDb}, std::pair{&vnRaw, &edgeDr}}) {
                            std::vector<double> shift(h - 2 * kBorderBottomLines);
                            for (qint32 k = 0; k < kEdgeColumns; k++) {
                                for (qint32 yy = kBorderBottomLines; yy < h - kBorderBottomLines; yy++) {
                                    const double *line = plane->data() + static_cast<size_t>(yy) * w;
                                    double ref = 0.0;
                                    for (qint32 xx = w - kEdgeColumns - 20; xx < w - kEdgeColumns; xx++) ref += line[xx];
                                    shift[yy - kBorderBottomLines] = line[w - kEdgeColumns + k] - ref / 20.0;
                                }
                                std::nth_element(shift.begin(), shift.begin() + shift.size() / 2, shift.end());
                                out->push_back(static_cast<float>(shift[shift.size() / 2]));
                            }
                        }
                    }
                    std::vector<float> stepsDb, stepsDr;
                    SecamBleed::collectSteps(guide, un, w, h, stepsDb, kLfStepPre, kLfStepPost, kLfStepPlateau);
                    SecamBleed::collectSteps(guide, vn, w, h, stepsDr, kLfStepPre, kLfStepPost, kLfStepPlateau);
                    QMutexLocker locker(&bleedMutex);
                    if (lfStepsDb.size() < kBleedMeasureMaxSteps * (kLfStepPre + kLfStepPost))
                        lfStepsDb.insert(lfStepsDb.end(), stepsDb.begin(), stepsDb.end());
                    if (lfStepsDr.size() < kBleedMeasureMaxSteps * (kLfStepPre + kLfStepPost))
                        lfStepsDr.insert(lfStepsDr.end(), stepsDr.begin(), stepsDr.end());
                    borderRows.push_back(std::move(rows));
                    if (!edgeDb.empty()) {
                        borderEdgeDb.push_back(std::move(edgeDb));
                        borderEdgeDr.push_back(std::move(edgeDr));
                    }
                }
                if (secamConfig.bleed.enabled() || (measureFrame && secamConfig.bleedMeasure)) {
                    for (size_t i = 0; i < u.size(); i++) {
                        u[i] /= yRange * kCb;
                        v[i] /= yRange * kCr;
                    }
                    if (measureFrame && secamConfig.bleedMeasure) {
                        std::vector<float> stepsDb, stepsDr;
                        SecamBleed::collectSteps(guide, u, w, h, stepsDb);
                        SecamBleed::collectSteps(guide, v, w, h, stepsDr);
                        QMutexLocker locker(&bleedMutex);
                        if (bleedStepsDb.size() < kBleedMeasureMaxSteps * 160)
                            bleedStepsDb.insert(bleedStepsDb.end(), stepsDb.begin(), stepsDb.end());
                        if (bleedStepsDr.size() < kBleedMeasureMaxSteps * 160)
                            bleedStepsDr.insert(bleedStepsDr.end(), stepsDr.begin(), stepsDr.end());
                    }
                    if (secamConfig.bleed.enabled()) {
                        SecamBleed::reconstruct(guide, u, v, w, h, secamConfig.bleed);
                    }
                    for (size_t i = 0; i < u.size(); i++) {
                        u[i] *= yRange * kCb;
                        v[i] *= yRange * kCr;
                    }
                }
                for (qint32 yy = 0; yy < h; yy++) {
                    double *uLine = componentFrames[frameIndex].u(y0 + yy);
                    double *vLine = componentFrames[frameIndex].v(y0 + yy);
                    for (qint32 xx = 0; xx < w; xx++) {
                        const size_t i = static_cast<size_t>(yy) * w + xx;
                        uLine[x0 + xx] = u[i];
                        vLine[x0 + xx] = v[i];
                    }
                }
            }
        }
    }
}

bool SecamDecoder::writeBleedResponses(const QString &prefix)
{
    const std::pair<std::vector<float> *, const char *> components[] = {
        {&bleedStepsDb, "_db.txt"}, {&bleedStepsDr, "_dr.txt"}};
    for (const auto &component : components) {
        const size_t count = component.first->size() / 160;
        const std::vector<double> response = SecamBleed::responseFromSteps(*component.first);
        const QString path = prefix + component.second;
        if (response.empty()) {
            qCritical().noquote() << "SECAM bleed measurement: too few clean colour edges for" << path
                                  << "(" << count << "found; decode more frames)";
            return false;
        }
        std::string error;
        if (!SecamBleed::writeKernel(path.toStdString(), response, error)) {
            qCritical().noquote() << QString::fromStdString(error);
            return false;
        }
        qInfo().noquote() << "SECAM bleed response:" << path << "-" << count << "edges," << response.size() << "taps";
    }
    return true;
}

double SecamDecoder::lfMeasuredRatio(bool red, double breakHz)
{
    QMutexLocker locker(&bleedMutex);
    return SecamBleed::lfShelfRatio(red ? lfStepsDr : lfStepsDb, kLfStepPre, kLfStepPost,
                                    secamConfig.videoParameters.sampleRate, breakHz);
}

void SecamDecoder::bordersMeasured(qint32 &topFix, qint32 &repairFromBottom, qint32 &repairCount, qint32 &rightEdgeFix)
{
    QMutexLocker locker(&bleedMutex);
    topFix = repairFromBottom = repairCount = rightEdgeFix = 0;
    if (borderRows.empty()) return;
    // Median over the measured frames, per line / per column
    const auto medianOver = [](const std::vector<std::vector<float>> &frames, size_t i) {
        std::vector<float> v;
        for (const auto &f : frames) if (i < f.size()) v.push_back(f[i]);
        std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
        return static_cast<double>(v[v.size() / 2]);
    };
    const qint32 h = static_cast<qint32>(borderRows.front().size());
    if (h < 2 * kBorderBottomLines + kBorderTopLines) return;
    std::vector<double> rows(h);
    for (qint32 y = 0; y < h; y++) rows[y] = medianOver(borderRows, y);
    std::vector<double> middle(rows.begin() + kBorderTopLines, rows.end() - kBorderBottomLines);
    std::nth_element(middle.begin(), middle.begin() + middle.size() / 2, middle.end());
    const double limit = kBorderLineFactor * middle[middle.size() / 2];

    // Top: the damaged lines from the first one down (a single good line
    // inside the run does not end it)
    qint32 lastBad = -1;
    for (qint32 y = 0; y < kBorderTopLines; y++) {
        if (rows[y] > limit) lastBad = y;
        else if (y > lastBad + 1) break;
    }
    // The repair rewrites the line above the active picture and topFix more
    if (lastBad >= 0) topFix = lastBad + 1;

    // Bottom: the span from the first to the last damaged line
    qint32 first = -1, last = -1;
    for (qint32 y = h - kBorderBottomLines; y < h; y++) {
        if (rows[y] > limit) {
            if (first < 0) first = y;
            last = y;
        }
    }
    if (first >= 0) {
        repairFromBottom = h - first;
        repairCount = last - first + 1;
    }

    // Right edge: the columns, counted from the line end, whose colour is
    // shifted, plus a quarter for the transition
    if (!borderEdgeDb.empty()) {
        qint32 damaged = 0;
        for (qint32 k = kEdgeColumns - 1; k >= 0; k--) {
            const double shift = std::abs(medianOver(borderEdgeDb, k)) + std::abs(medianOver(borderEdgeDr, k));
            if (shift <= kEdgeShift) break;
            damaged++;
        }
        if (damaged > 0) rightEdgeFix = std::min(kEdgeColumns, damaged + damaged / 4);
    }
}

bool SecamDecoder::bleedMeasuredResponses(SecamBleed::Params &params)
{
    QMutexLocker locker(&bleedMutex);
    params.kernelDb = SecamBleed::responseFromSteps(bleedStepsDb);
    params.kernelDr = SecamBleed::responseFromSteps(bleedStepsDr);
    if (!params.enabled()) {
        qCritical().noquote() << "SECAM bleed measurement: too few clean colour edges ("
                              << bleedStepsDb.size() / 160 << "/" << bleedStepsDr.size() / 160 << "found)";
        return false;
    }
    return true;
}

SecamThread::SecamThread(QAtomicInt &_abort, DecoderPool &_decoderPool,
                       const SecamDecoder::SecamConfiguration &_secamConfig, QObject *parent)
    : DecoderThread(_abort, _decoderPool, parent), secamConfig(_secamConfig)
{
}

void SecamThread::decodeFrames(const QVector<SourceField> &inputFields,
                              qint32 startIndex, qint32 endIndex,
                              QVector<ComponentFrame> &componentFrames)
{
    // Delegate to the centralized, public API
    auto &baseDecoder = static_cast<SecamDecoder&>(decoderPool.getDecoder());
    baseDecoder.decodeFrames(inputFields, startIndex, endIndex, componentFrames);
}
