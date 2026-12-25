/*
 * File:        testcc608slicer.cpp
 * Module:      tbc-library (shared VBI services)
 * Purpose:     Unit tests for the CTA-608 (line 21) slicer
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Harry Munday
 *
 * Synthesizes line 21 waveforms to ANSI/CTA-608-E Table 2 - sync and burst,
 * a 7-cycle run-in coherent with the bit transitions, start bits 0,0,1 and
 * two odd-parity bytes, with Gaussian-shaped edges - at real 4fsc line
 * lengths and non-integer start positions, then checks the slicer recovers
 * what was sent under noise, gain, offset and a truncated run-in; rejects
 * lines with no data service; and repairs a byte only when one of its bits
 * is genuinely ambiguous.
 *
 * Checks run in every build type (no assert(), which Release removes).
 */

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <random>
#include <vector>

#include "vbi/cc608_slicer.h"

using tbc::vbi::Cc608LineSlice;
using tbc::vbi::slice_cc608_line;

namespace {

int failures = 0;

#define CHECK(condition)                                                        \
  do {                                                                          \
    if (!(condition)) {                                                         \
      std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__,     \
                   #condition);                                                 \
      ++failures;                                                               \
    }                                                                           \
  } while (0)

constexpr double kPi = 3.14159265358979323846;
constexpr double kBlack = 16384.0;  // 0 IRE
constexpr double kWhite = 54272.0;  // 100 IRE

constexpr double kNtscSampleRate = 315.0e6 / 88.0 * 4.0;  // 4fsc NTSC
constexpr int kNtscLine = 910;
constexpr double kPalSampleRate = 4.43361875e6 * 4.0;     // 4fsc PAL
constexpr int kPalLine = 1135;

uint8_t withOddParity(uint8_t value) {
  value &= 0x7F;
  int ones = 0;
  for (int bit = 0; bit < 7; ++bit) {
    ones += (value >> bit) & 1;
  }
  return (ones % 2 == 0) ? static_cast<uint8_t>(value | 0x80) : value;
}

struct LineSpec {
  int samplesPerLine = kNtscLine;
  double sampleRate = kNtscSampleRate;
  uint8_t byte0 = 0x80;          // as transmitted, parity included
  uint8_t byte1 = 0x80;
  double firstStartBitUs = 0.0;  // 0 = nominal (10.5 us + 6.5 D after sync)
  double highIre = 50.0;
  double offsetIre = 0.0;        // whole line (a clamp error)
  double dataOffsetIre = 0.0;    // run-in and data only (picture-like)
  double riseUs = 0.264;         // 10-90%, CTA-608 encoder nominal
  double noiseIre = 0.0;
  double runInCycles = 7.0;
  bool dataPresent = true;
  int weakBitIndex = -1;         // payload bit (0-15) rendered on the wrong side
  int weakBitIndex2 = -1;        // a second one
  double weakBitLevel = 0.0;     // fraction of high level for those bits
  unsigned seed = 1;
};

// Render one line: continuous-time model at 16x oversampling, Gaussian edge
// filter, box-averaged to samples, quantised to 16 bits.
std::vector<uint16_t> renderLine(const LineSpec& spec) {
  const int oversample = 16;
  const int count = spec.samplesPerLine;
  const double samplesPerBit = static_cast<double>(count) / 32.0;
  const double usToSamples = spec.sampleRate / 1.0e6;
  const double firstStart = (spec.firstStartBitUs > 0.0)
      ? spec.firstStartBitUs * usToSamples
      : 10.5 * usToSamples + 6.5 * samplesPerBit;

  // Payload bits in transmission order: start bits then LSB-first bytes.
  std::vector<int> bits = {0, 0, 1};
  for (uint8_t byte : {spec.byte0, spec.byte1}) {
    for (int bit = 0; bit < 8; ++bit) {
      bits.push_back((byte >> bit) & 1);
    }
  }

  const int fine = count * oversample;
  std::vector<double> ideal(fine, 0.0);
  const double syncEnd = 4.7 * usToSamples;
  const double burstStart = 5.3 * usToSamples;
  const double burstEnd = burstStart + 9.0 / 3.579545;  // 9 cycles of fsc
  const double runInStart = firstStart + 0.25 * samplesPerBit - spec.runInCycles * samplesPerBit;
  const double runInEnd = firstStart + 0.25 * samplesPerBit;
  for (int f = 0; f < fine; ++f) {
    const double t = (f + 0.5) / oversample - 0.5;  // sample-centre time base
    double v = 0.0;
    if (t < syncEnd) {
      v = -40.0;
    } else if (t >= burstStart && t < burstEnd) {
      v = 20.0 * std::sin(2.0 * kPi * 3.579545 * (t / usToSamples));
    } else if (spec.dataPresent && t >= runInStart && t < runInEnd) {
      v = spec.dataOffsetIre + 0.5 * spec.highIre
          - 0.5 * spec.highIre * std::sin(2.0 * kPi * (t - firstStart) / samplesPerBit);
    } else if (spec.dataPresent && t >= firstStart && t < firstStart + 19.0 * samplesPerBit) {
      const int index = static_cast<int>((t - firstStart) / samplesPerBit);
      v = spec.dataOffsetIre + (bits[index] ? spec.highIre : 0.0);
      if ((spec.weakBitIndex >= 0 && index == 3 + spec.weakBitIndex)
          || (spec.weakBitIndex2 >= 0 && index == 3 + spec.weakBitIndex2)) {
        v = spec.dataOffsetIre + spec.weakBitLevel * spec.highIre;
      }
    }
    ideal[f] = v;
  }

  // Gaussian edge filter: 10-90% rise time = 2.563 sigma.
  const double sigma = (spec.riseUs * usToSamples / 2.563) * oversample;
  const int radius = static_cast<int>(std::ceil(3.5 * sigma));
  std::vector<double> kernel(2 * radius + 1);
  double kernelSum = 0.0;
  for (int k = -radius; k <= radius; ++k) {
    kernel[k + radius] = std::exp(-0.5 * (k / sigma) * (k / sigma));
    kernelSum += kernel[k + radius];
  }
  std::vector<double> filtered(fine, 0.0);
  for (int f = 0; f < fine; ++f) {
    double acc = 0.0;
    for (int k = -radius; k <= radius; ++k) {
      const int g = std::min(std::max(f + k, 0), fine - 1);
      acc += ideal[g] * kernel[k + radius];
    }
    filtered[f] = acc / kernelSum;
  }

  std::mt19937 rng(spec.seed);
  std::normal_distribution<double> noise(0.0, spec.noiseIre);
  std::vector<uint16_t> samples(count);
  for (int n = 0; n < count; ++n) {
    double acc = 0.0;
    for (int o = 0; o < oversample; ++o) {
      acc += filtered[n * oversample + o];
    }
    double ire = acc / oversample + spec.offsetIre;
    if (spec.noiseIre > 0.0) {
      ire += noise(rng);
    }
    const double value = kBlack + ire * (kWhite - kBlack) / 100.0;
    samples[n] = static_cast<uint16_t>(std::min(65535.0, std::max(0.0, std::lround(value) * 1.0)));
  }
  return samples;
}

Cc608LineSlice slice(const std::vector<uint16_t>& line, int samplesPerLine) {
  return slice_cc608_line(line.data(), line.size(), samplesPerLine, kBlack, kWhite,
                          0, 0);
}

bool decodedAs(const Cc608LineSlice& result, uint8_t byte0, uint8_t byte1) {
  return result.found && result.parityOk[0] && result.parityOk[1]
      && result.data[0] == (byte0 & 0x7F) && result.data[1] == (byte1 & 0x7F);
}

void testCleanNtscByteCoverage() {
  // Every 7-bit value in both byte positions, at varied start positions.
  for (int value = 0; value < 128; ++value) {
    LineSpec spec;
    spec.byte0 = withOddParity(static_cast<uint8_t>(value));
    spec.byte1 = withOddParity(static_cast<uint8_t>(127 - value));
    spec.firstStartBitUs = 27.38 - 2.0 * 1.986 + 0.0137 * value;  // sub-sample sweep
    const Cc608LineSlice result = slice(renderLine(spec), kNtscLine);
    CHECK(decodedAs(result, spec.byte0, spec.byte1));
    CHECK(!result.repaired[0] && !result.repaired[1]);
    CHECK(result.confidence[0] > 0.7f && result.confidence[1] > 0.7f);
    CHECK(std::fabs(result.runInAmplitudeIre - 25.0) < 3.0);
    CHECK(std::fabs(result.sliceLevelIre - 25.0) < 3.0);
    const double expectedStart = spec.firstStartBitUs * kNtscSampleRate / 1.0e6;
    CHECK(std::fabs(result.startBitPosition - expectedStart) < 0.15 * kNtscLine / 32.0);
  }
}

void testPal625Line() {
  LineSpec spec;
  spec.samplesPerLine = kPalLine;
  spec.sampleRate = kPalSampleRate;
  spec.byte0 = withOddParity(0x14);
  spec.byte1 = withOddParity(0x2C);
  CHECK(decodedAs(slice(renderLine(spec), kPalLine), spec.byte0, spec.byte1));
}

void testTimingRange() {
  // Tape time-base offsets around the nominal position: 3 us early, and as
  // late as the line allows (the last data bit ends 61.15 us after 0H
  // nominally, so +2.4 us reaches the end of the 63.56 us line).
  for (double shift = -3.0; shift <= 2.25 + 1e-9; shift += 0.25) {
    LineSpec spec;
    spec.byte0 = withOddParity('H');
    spec.byte1 = withOddParity('i');
    spec.firstStartBitUs = 10.5 + 6.5 * 1.986 + shift;
    const Cc608LineSlice result = slice(renderLine(spec), kNtscLine);
    if (!decodedAs(result, spec.byte0, spec.byte1)) {
      std::fprintf(stderr, "timing shift %+.2f us: found %d start %.2f bytes %d %d\n", shift,
                   result.found, result.startBitPosition, result.data[0], result.data[1]);
    }
    CHECK(decodedAs(result, spec.byte0, spec.byte1));
  }
}

void testNoiseGainOffset() {
  // 5 IRE rms noise is a poor tape; nothing may be lost there.
  int errors = 0;
  for (unsigned seed = 1; seed <= 400; ++seed) {
    LineSpec spec;
    spec.byte0 = withOddParity(static_cast<uint8_t>(0x20 + seed % 90));
    spec.byte1 = withOddParity(static_cast<uint8_t>(0x7E - seed % 90));
    spec.noiseIre = 5.0;
    spec.seed = seed;
    if (!decodedAs(slice(renderLine(spec), kNtscLine), spec.byte0, spec.byte1)) {
      ++errors;
    }
  }
  CHECK(errors == 0);

  LineSpec low;
  low.byte0 = withOddParity(0x14);
  low.byte1 = withOddParity(0x20);
  low.highIre = 30.0;   // below the decoder spec minimum, as on worn tape
  low.offsetIre = 8.0;  // setup/clamp error
  low.riseUs = 0.48;    // slowest decoder-side rise time
  low.noiseIre = 3.0;
  CHECK(decodedAs(slice(renderLine(low), kNtscLine), low.byte0, low.byte1));
}

void testTruncatedRunIn() {
  // CTA-608 note 4 accepts a run-in down to 4.25 us (about 2 cycles).
  LineSpec spec;
  spec.byte0 = withOddParity(0x15);
  spec.byte1 = withOddParity(0x2F);
  spec.runInCycles = 4.0;
  CHECK(decodedAs(slice(renderLine(spec), kNtscLine), spec.byte0, spec.byte1));

  // Three cycles no longer fit the four-cycle fit window; the two-cycle
  // retry must still lock.
  spec.runInCycles = 3.0;
  spec.noiseIre = 3.0;
  CHECK(decodedAs(slice(renderLine(spec), kNtscLine), spec.byte0, spec.byte1));
}

void testRejectsLinesWithoutData() {
  LineSpec blank;
  blank.dataPresent = false;
  CHECK(!slice(renderLine(blank), kNtscLine).found);

  LineSpec noisy = blank;
  noisy.noiseIre = 10.0;
  for (unsigned seed = 1; seed <= 50; ++seed) {
    noisy.seed = seed;
    CHECK(!slice(renderLine(noisy), kNtscLine).found);
  }

  // A continuous 1/D sine (a multiburst packet at the bit rate) has a
  // perfect run-in but never the 0,0,1 start bits.
  std::vector<uint16_t> sine(kNtscLine);
  for (int n = 0; n < kNtscLine; ++n) {
    const double ire = 40.0 + 30.0 * std::sin(2.0 * kPi * n / (kNtscLine / 32.0));
    sine[n] = static_cast<uint16_t>(kBlack + ire * (kWhite - kBlack) / 100.0);
  }
  CHECK(!slice(sine, kNtscLine).found);

  // A luminance ramp (picture content).
  std::vector<uint16_t> ramp(kNtscLine);
  for (int n = 0; n < kNtscLine; ++n) {
    ramp[n] = static_cast<uint16_t>(kBlack + (100.0 * n / kNtscLine) * (kWhite - kBlack) / 100.0);
  }
  CHECK(!slice(ramp, kNtscLine).found);

  // A data-shaped waveform whose 0 level sits 35 IRE above the line's
  // blanking is picture content, not line 21 data (logic 0 is blanking,
  // Table 2).
  LineSpec lifted;
  lifted.byte0 = withOddParity('~');
  lifted.byte1 = withOddParity('a');
  lifted.highIre = 30.0;
  lifted.dataOffsetIre = 35.0;
  CHECK(!slice(renderLine(lifted), kNtscLine).found);
}

void testClampError() {
  // The whole line 15 IRE high (sync at -25 IRE, as a field with a level
  // glitch in a real capture): data 0 still equals that line's blanking, so
  // it decodes.
  LineSpec spec;
  spec.byte0 = withOddParity(0x14);
  spec.byte1 = withOddParity(0x2F);
  spec.offsetIre = 15.0;
  spec.noiseIre = 2.0;
  CHECK(decodedAs(slice(renderLine(spec), kNtscLine), spec.byte0, spec.byte1));
}

void testParityRepair() {
  // Bit 2 of byte 0 sits just on the wrong side of the slicing level: the
  // byte fails parity and that bit is the only ambiguous one, so it is
  // repaired to what was sent.
  LineSpec weak;
  weak.byte0 = withOddParity('A');  // 0x41: bit 2 is 0
  weak.byte1 = withOddParity('B');
  weak.weakBitIndex = 2;
  weak.weakBitLevel = 0.62;         // 0 bit rendered at 31 of 50 IRE
  const Cc608LineSlice repaired = slice(renderLine(weak), kNtscLine);
  CHECK(decodedAs(repaired, weak.byte0, weak.byte1));
  CHECK(repaired.repaired[0] && !repaired.repaired[1]);

  // The same bit fully inverted: parity fails but every bit is decisive, so
  // the byte is reported as a parity failure rather than guessed at.
  LineSpec wrong = weak;
  wrong.weakBitLevel = 1.0;
  const Cc608LineSlice failed = slice(renderLine(wrong), kNtscLine);
  CHECK(failed.found);
  CHECK(!failed.parityOk[0] && failed.data[0] == -1 && !failed.repaired[0]);
  CHECK(failed.parityOk[1] && failed.data[1] == ('B' & 0x7F));

  // Repair disabled: the ambiguous byte stays a parity failure.
  tbc::vbi::Cc608SliceOptions strict;
  strict.parityRepairLimit = 0.0;
  const std::vector<uint16_t> line = renderLine(weak);
  const Cc608LineSlice unrepaired =
      slice_cc608_line(line.data(), line.size(), kNtscLine, kBlack, kWhite, 0, 0, strict);
  CHECK(unrepaired.found && !unrepaired.parityOk[0] && unrepaired.data[0] == -1);

  // A line needing a repair in both bytes is not trusted: both bytes are
  // reported as parity failures.
  LineSpec twoWeak = weak;
  twoWeak.weakBitIndex2 = 8 + 2;    // 'B' = 0x42: bit 2 of byte 1 is 0
  const Cc608LineSlice both = slice(renderLine(twoWeak), kNtscLine);
  CHECK(both.found && both.repaired[0] && both.repaired[1]);
  CHECK(!both.parityOk[0] && !both.parityOk[1] && both.data[0] == -1 && both.data[1] == -1);
}

}  // namespace

int main() {
  testCleanNtscByteCoverage();
  testPal625Line();
  testTimingRange();
  testNoiseGainOffset();
  testTruncatedRunIn();
  testRejectsLinesWithoutData();
  testClampError();
  testParityRepair();

  if (failures != 0) {
    std::fprintf(stderr, "testcc608slicer: %d check(s) failed\n", failures);
    return 1;
  }
  std::printf("testcc608slicer: all checks passed\n");
  return 0;
}
