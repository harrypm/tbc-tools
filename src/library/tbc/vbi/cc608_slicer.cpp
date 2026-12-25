/*
 * File:        cc608_slicer.cpp
 * Module:      tbc-library (shared VBI services)
 * Purpose:     Slice an analog line 21 (CTA-608) data line into its two bytes
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Harry Munday
 *
 * See cc608_slicer.h. Timing references are ANSI/CTA-608-E Table 2:
 *   - bit period D = 1 / (32 fH)                               (note 1)
 *   - run-in: 7 cycles of a 1/D sine, symmetrical about the
 *     slicing level, 6.5 D between its first and last midpoint (B, note 2)
 *   - the run-in's negative-going midpoints are coherent with the
 *     start/data bit transitions                               (note 3)
 *   - the third start bit begins 2.0 D after the run-in's last
 *     midpoint, so the first start bit begins at that midpoint (C)
 *   - start bits 0,0,1, then 2 x (7 data bits LSB first + odd parity)
 *
 * Signal model used for the run-in fit, in IRE, with tb any bit boundary:
 *     x(n) = c - A sin(w (n - tb)),   w = 2 pi / D
 * Correlating the mean-removed window with cos(w n) and sin(w n) gives
 *     I = A sin(w tb) L / 2,   Q = -A cos(w tb) L / 2
 * so the bit-boundary phase is atan2(I, -Q) / w, the amplitude is
 * 2 |(I, Q)| / L and the slicing level is the window mean c. All window sums
 * come from prefix sums, so the whole search is linear in the line length.
 */

#include "cc608_slicer.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace tbc::vbi {

namespace {

constexpr double kPi = 3.14159265358979323846;

constexpr int kTotalBits = kCc608StartBits + kCc608PayloadBits;

// The I/Q window spans a whole number of run-in cycles so the cos/sin basis
// stays orthogonal to the DC level. Four cycles fit inside the nominal 6.5 D
// run-in with room to slide and average over four times the noise of one;
// a line that yields nothing is tried again with two cycles, which still
// fits the shortest run-in decoders must accept (Table 2 note 4: 4.25 us).
constexpr int kRunInWindowCycles[] = {4, 2};

// Nominal run-in length (Table 2, interval B) and the start-bit search span
// around it: the first start bit begins where the run-in ends.
constexpr double kRunInBits = 6.5;

// The blanking reference is the gap between the end of the search start
// (the colour burst end) and the run-in, whose sine leaves 0 IRE a quarter
// cycle before its first midpoint, 6.75 D before the first start bit. Keep
// 0.15 D clear of both ends, and use the gap only if it is half a bit long.
constexpr double kRunInLeadBits = 6.9;

// Nominal first start bit position from 0H: 10.5 us (interval A, a 63.556 us
// line of 32 D) plus the 6.5 D run-in.
constexpr double kNominalOriginBits = 32.0 * 10.5 / 63.5556 + kRunInBits;
constexpr double kBlankMarginBits = 0.15;
constexpr double kMinBlankBits = 0.5;

// Integrate each bit over its centre: 60% of D keeps the integration inside
// the bit for timing errors up to +-0.2 D even with the slowest permitted
// decoder-side rise time (0.48 us, about 0.24 D).
constexpr double kBitIntegrationFraction = 0.6;

// Residual timing search after the run-in lock: +-0.15 D in 0.025 D steps,
// maximising the eye opening over all 19 bits.
constexpr double kTimingSearchBits = 0.15;
constexpr int kTimingSearchSteps = 6;

// Below four samples per bit there is nothing to integrate.
constexpr double kMinimumSamplesPerBit = 4.0;

struct LineBuffers {
  std::vector<double> x;    // line in IRE
  std::vector<double> px;   // prefix sums, size n + 1
  std::vector<double> pxx;
  std::vector<double> pxc;
  std::vector<double> pxs;
  std::vector<double> pc;   // prefix sums of the basis alone
  std::vector<double> ps;
  std::vector<double> cosTable;
  std::vector<double> sinTable;
  std::vector<double> blank;  // scratch for the blanking median
  size_t tableCount = 0;
  double tableSamplesPerBit = 0.0;
};

LineBuffers& lineBuffers() {
  thread_local LineBuffers buffers;
  return buffers;
}

// Integral of the line from -0.5 to |t|, each sample n covering [n-0.5, n+0.5).
double cumulative(const LineBuffers& b, size_t count, double t) {
  const double u = t + 0.5;
  if (u <= 0.0) {
    return 0.0;
  }
  if (u >= static_cast<double>(count)) {
    return b.px[count];
  }
  const size_t j = static_cast<size_t>(u);
  return b.px[j] + b.x[j] * (u - static_cast<double>(j));
}

double rangeMean(const LineBuffers& b, size_t count, double from, double to) {
  return (cumulative(b, count, to) - cumulative(b, count, from)) / (to - from);
}

// Mean level of bit |index| on a grid whose bit 0 begins at |origin|.
double bitMean(const LineBuffers& b, size_t count, double origin,
               double samplesPerBit, int index) {
  const double margin = 0.5 * (1.0 - kBitIntegrationFraction) * samplesPerBit;
  const double start = origin + static_cast<double>(index) * samplesPerBit;
  return rangeMean(b, count, start + margin, start + samplesPerBit - margin);
}

struct RunInFit {
  bool valid = false;
  size_t windowStart = 0;
  double amplitude = 0.0;
  double level = 0.0;
  double coherence = 0.0;
  double boundaryPhase = 0.0;  // bit boundary position modulo D, in samples
};

}  // namespace

Cc608LineSlice slice_cc608_line(const uint16_t* samples, size_t sampleCount,
                                double samplesPerLine,
                                double blackLevel, double whiteLevel,
                                size_t searchStart, size_t searchEnd,
                                const Cc608SliceOptions& options) {
  Cc608LineSlice result;

  if (samples == nullptr || sampleCount == 0 || !(samplesPerLine > 0.0)
      || !(whiteLevel > blackLevel)) {
    return result;
  }
  const double samplesPerBit = samplesPerLine / kCc608BitsPerLine;
  if (samplesPerBit < kMinimumSamplesPerBit) {
    return result;
  }
  const double dataSpan = kTotalBits * samplesPerBit;
  if (static_cast<double>(sampleCount) < (2.0 + kTotalBits + 1.0) * samplesPerBit) {
    return result;
  }

  // Level-map the line to IRE and build the prefix sums the window fit and
  // the bit integration read from.
  LineBuffers& b = lineBuffers();
  if (b.tableCount != sampleCount || b.tableSamplesPerBit != samplesPerBit) {
    b.cosTable.resize(sampleCount);
    b.sinTable.resize(sampleCount);
    const double w = 2.0 * kPi / samplesPerBit;
    for (size_t n = 0; n < sampleCount; ++n) {
      b.cosTable[n] = std::cos(w * static_cast<double>(n));
      b.sinTable[n] = std::sin(w * static_cast<double>(n));
    }
    b.pc.assign(sampleCount + 1, 0.0);
    b.ps.assign(sampleCount + 1, 0.0);
    for (size_t n = 0; n < sampleCount; ++n) {
      b.pc[n + 1] = b.pc[n] + b.cosTable[n];
      b.ps[n + 1] = b.ps[n] + b.sinTable[n];
    }
    b.tableCount = sampleCount;
    b.tableSamplesPerBit = samplesPerBit;
  }
  b.x.resize(sampleCount);
  b.px.resize(sampleCount + 1);
  b.pxx.resize(sampleCount + 1);
  b.pxc.resize(sampleCount + 1);
  b.pxs.resize(sampleCount + 1);
  const double ireScale = 100.0 / (whiteLevel - blackLevel);
  b.px[0] = b.pxx[0] = b.pxc[0] = b.pxs[0] = 0.0;
  for (size_t n = 0; n < sampleCount; ++n) {
    const double v = (static_cast<double>(samples[n]) - blackLevel) * ireScale;
    b.x[n] = v;
    b.px[n + 1] = b.px[n] + v;
    b.pxx[n + 1] = b.pxx[n] + v * v;
    b.pxc[n + 1] = b.pxc[n] + v * b.cosTable[n];
    b.pxs[n + 1] = b.pxs[n] + v * b.sinTable[n];
  }

  if (searchStart == 0 && searchEnd == 0) {
    searchStart = static_cast<size_t>(0.12 * samplesPerLine);
  }
  const double lastOrigin = static_cast<double>(sampleCount) - dataSpan - 1.0;

  RunInFit best;
  double origin = -1.0;
  bool originBlankMeasured = false;
  double originBlankLevel = 0.0;
  double originBlankNoise2 = 0.0;
  for (const int cycles : kRunInWindowCycles) {
    // Search bounds for the run-in window: the window can sit as late as the
    // end of the run-in, after which the start bits and data must still fit.
    const size_t windowLength = static_cast<size_t>(std::lround(cycles * samplesPerBit));
    const double length = static_cast<double>(windowLength);
    const double lastWindow = static_cast<double>(sampleCount) - length - dataSpan;
    size_t windowSearchEnd = searchEnd;
    if (windowSearchEnd == 0 || static_cast<double>(windowSearchEnd) > lastWindow) {
      windowSearchEnd = static_cast<size_t>(std::max(0.0, lastWindow));
    }
    if (searchStart >= windowSearchEnd) {
      continue;
    }

    // Slide the I/Q window and keep the position where the strongest
    // coherent 1/D sine sits: amplitude weighted by how much of the window
    // it explains.
    best = RunInFit{};
    double bestScore = 0.0;
    for (size_t start = searchStart; start <= windowSearchEnd; ++start) {
      const size_t end = start + windowLength;
      const double mean = (b.px[end] - b.px[start]) / length;
      const double variance = (b.pxx[end] - b.pxx[start]) / length - mean * mean;
      if (!(variance > 0.0)) {
        continue;
      }
      const double i = (b.pxc[end] - b.pxc[start]) - mean * (b.pc[end] - b.pc[start]);
      const double q = (b.pxs[end] - b.pxs[start]) - mean * (b.ps[end] - b.ps[start]);
      const double amplitude = 2.0 * std::sqrt(i * i + q * q) / length;
      const double coherence = std::min(1.0, 0.5 * amplitude * amplitude / variance);
      const double score = amplitude * coherence;
      if (score > bestScore) {
        bestScore = score;
        best.valid = true;
        best.windowStart = start;
        best.amplitude = amplitude;
        best.level = mean;
        best.coherence = coherence;
        double phase = std::atan2(i, -q) / (2.0 * kPi / samplesPerBit);
        phase = std::fmod(phase, samplesPerBit);
        if (phase < 0.0) {
          phase += samplesPerBit;
        }
        best.boundaryPhase = phase;
      }
    }
    if (!best.valid || best.amplitude < options.minRunInAmplitudeIre
        || best.coherence < options.minRunInCoherence) {
      continue;
    }

    // The first start bit begins at the run-in's last midpoint, a bit
    // boundary between the end of the fitted window and the end of a
    // full-length run-in. Take the boundary whose next three bits read 0,0,1
    // most decisively, with the 0s at blanking level.
    const double windowStart = static_cast<double>(best.windowStart);
    const double earliest = windowStart + length - 1.5 * samplesPerBit;
    const double latest = windowStart + (kRunInBits + 1.5) * samplesPerBit;
    double bestMargin = 0.0;
    originBlankMeasured = false;
    originBlankLevel = 0.0;
    originBlankNoise2 = 0.0;
    const double firstK = std::ceil((earliest - best.boundaryPhase) / samplesPerBit);
    for (double k = firstK;; k += 1.0) {
      const double candidate = best.boundaryPhase + k * samplesPerBit;
      if (candidate > latest || candidate > lastOrigin) {
        break;
      }
      if (candidate < 0.0
          || std::abs(candidate - kNominalOriginBits * samplesPerBit)
                 > options.originToleranceBits * samplesPerBit) {
        continue;
      }

      // Blanking level and noise in the gap before this candidate's run-in,
      // as median and 1.4826 x median absolute deviation (sigma for Gaussian
      // noise) so impulses and dropouts in the gap do not inflate them.
      const size_t blankFrom = static_cast<size_t>(std::ceil(
          static_cast<double>(searchStart) + kBlankMarginBits * samplesPerBit));
      const double blankTo = candidate - kRunInLeadBits * samplesPerBit;
      const bool blankMeasured = blankTo - static_cast<double>(blankFrom) >= kMinBlankBits * samplesPerBit;
      double blankLevel = 0.0;
      double blankNoise2 = 0.0;
      if (blankMeasured) {
        const size_t to = static_cast<size_t>(blankTo);
        b.blank.assign(b.x.begin() + static_cast<std::ptrdiff_t>(blankFrom),
                       b.x.begin() + static_cast<std::ptrdiff_t>(to));
        const auto middle = b.blank.begin() + static_cast<std::ptrdiff_t>(b.blank.size() / 2);
        std::nth_element(b.blank.begin(), middle, b.blank.end());
        blankLevel = *middle;
        for (double& v : b.blank) {
          v = std::abs(v - blankLevel);
        }
        std::nth_element(b.blank.begin(), middle, b.blank.end());
        const double sigma = 1.4826 * *middle;
        blankNoise2 = sigma * sigma;
      }

      const double zero0 = bitMean(b, sampleCount, candidate, samplesPerBit, 0);
      const double zero1 = bitMean(b, sampleCount, candidate, samplesPerBit, 1);
      const double one = bitMean(b, sampleCount, candidate, samplesPerBit, 2);
      const double m0 = (best.level - zero0) / best.amplitude;
      const double m1 = (best.level - zero1) / best.amplitude;
      const double m2 = (one - best.level) / best.amplitude;
      const double zeroLevel = 0.5 * (zero0 + zero1);
      const auto zeroInRange = [&](double level) {
        return level >= options.minZeroLevelIre && level <= options.maxZeroLevelIre;
      };
      if (m0 < options.minStartBitMargin || m1 < options.minStartBitMargin
          || m2 < options.minStartBitMargin
          || !(zeroInRange(zeroLevel) || (blankMeasured && zeroInRange(zeroLevel - blankLevel)))) {
        continue;
      }
      const double margin = m0 + m1 + m2;
      if (margin > bestMargin) {
        bestMargin = margin;
        origin = candidate;
        originBlankMeasured = blankMeasured;
        originBlankLevel = blankLevel;
        originBlankNoise2 = blankNoise2;
      }
    }

    // A clean line must carry a clean run-in: hold the fit's coherence to a
    // fraction of what a real run-in of this amplitude reaches at the noise
    // measured in the blanking.
    if (origin >= 0.0 && originBlankMeasured) {
      const double sinePower = 0.5 * best.amplitude * best.amplitude;
      const double expected = sinePower / (sinePower + originBlankNoise2);
      const double maxNoise = options.maxNoiseToAmplitude * best.amplitude;
      if (best.coherence < options.minCoherenceFraction * expected
          || originBlankNoise2 > maxNoise * maxNoise) {
        origin = -1.0;
      }
    }
    if (origin >= 0.0) {
      break;
    }
  }
  if (origin < 0.0) {
    return result;
  }
  const double threshold = best.level;
  const double amplitude = best.amplitude;

  // Trim the residual timing error left by the run-in fit (noise, or a
  // transmission path that delays edges and the sine differently) by
  // maximising the opening of all 19 bits.
  double bestOrigin = origin;
  double bestOpening = -1.0;
  for (int step = -kTimingSearchSteps; step <= kTimingSearchSteps; ++step) {
    const double candidate = origin
        + (kTimingSearchBits * step / kTimingSearchSteps) * samplesPerBit;
    if (candidate < 0.0 || candidate > lastOrigin) {
      continue;
    }
    double opening = 0.0;
    for (int bit = 0; bit < kTotalBits; ++bit) {
      opening += std::abs(bitMean(b, sampleCount, candidate, samplesPerBit, bit) - threshold);
    }
    if (opening > bestOpening) {
      bestOpening = opening;
      bestOrigin = candidate;
    }
  }
  origin = bestOrigin;

  // Soft values of the 16 payload bits on the final grid, and how evenly all
  // 19 bits sit away from the slicing level: data is binary, so every |soft
  // value| is about the same (each is a ~17-sample mean, so noise barely
  // spreads them), while picture content gives a spread of levels.
  std::array<double, kCc608PayloadBits> payload{};
  double eyeOpening = 0.0;
  double sumAbs = 0.0;
  double sumAbs2 = 0.0;
  for (int bit = 0; bit < kTotalBits; ++bit) {
    const double soft = (bitMean(b, sampleCount, origin, samplesPerBit, bit) - threshold) / amplitude;
    sumAbs += std::abs(soft);
    sumAbs2 += soft * soft;
    if (bit >= kCc608StartBits) {
      payload[bit - kCc608StartBits] = soft;
      eyeOpening += std::abs(soft);
    }
  }
  eyeOpening /= kCc608PayloadBits;
  const double meanAbs = sumAbs / kTotalBits;
  const double levelSpread = meanAbs > 0.0
      ? std::sqrt(std::max(0.0, sumAbs2 / kTotalBits - meanAbs * meanAbs)) / meanAbs
      : 1.0;
  if (levelSpread > options.maxLevelSpread) {
    return result;
  }

  result.found = true;
  result.startBitPosition = origin;
  result.runInAmplitudeIre = amplitude;
  result.sliceLevelIre = threshold;
  result.runInCoherence = best.coherence;
  result.zeroLevelIre = 0.5 * (bitMean(b, sampleCount, origin, samplesPerBit, 0)
                               + bitMean(b, sampleCount, origin, samplesPerBit, 1));
  result.eyeOpening = eyeOpening;
  result.levelSpread = levelSpread;
  result.blankingLevelIre = originBlankLevel;
  result.noiseIre = originBlankMeasured ? std::sqrt(originBlankNoise2) : -1.0;

  // Check odd parity per byte and repair the single least certain bit when
  // it is genuinely ambiguous.
  for (int byte = 0; byte < 2; ++byte) {
    std::array<double, 8> soft{};
    int ones = 0;
    uint8_t value = 0;
    for (int bit = 0; bit < 8; ++bit) {
      soft[bit] = payload[byte * 8 + bit];
      if (soft[bit] > 0.0) {
        value |= static_cast<uint8_t>(1u << bit);
        ++ones;
      }
    }

    bool parityOk = (ones % 2) == 1;
    if (!parityOk && options.parityRepairLimit > 0.0) {
      int weakest = 0;
      for (int bit = 1; bit < 8; ++bit) {
        if (std::abs(soft[bit]) < std::abs(soft[weakest])) {
          weakest = bit;
        }
      }
      if (std::abs(soft[weakest]) < options.parityRepairLimit) {
        value ^= static_cast<uint8_t>(1u << weakest);
        soft[weakest] = -soft[weakest];
        parityOk = true;
        result.repaired[byte] = true;
      }
    }

    double confidence = std::abs(soft[0]);
    for (int bit = 1; bit < 8; ++bit) {
      confidence = std::min(confidence, std::abs(soft[bit]));
    }

    result.rawBytes[byte] = value;
    result.parityOk[byte] = parityOk;
    result.confidence[byte] = static_cast<float>(confidence);
    result.data[byte] = parityOk ? (value & 0x7F) : -1;
  }

  // A line that needs a repair in both bytes is far more likely picture
  // content than data: real CC lines on tape, LaserDisc and CVBS needed no
  // repair at all, while a third of the picture lines that passed the other
  // gates needed both. Trust neither byte then (rawBytes and repaired still
  // show what the repair would have given).
  if (result.repaired[0] && result.repaired[1]) {
    for (int byte = 0; byte < 2; ++byte) {
      result.parityOk[byte] = false;
      result.data[byte] = -1;
    }
  }

  return result;
}

}  // namespace tbc::vbi
