/*
 * File:        teletext_slicer.cpp
 * Module:      tbc-library (shared VBI services)
 * Purpose:     Slice an analog VBI data line into teletext packet bytes
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Harry Munday
 *
 * See teletext_slicer.h. The sync patterns and bit rates follow libzvbi's
 * service table as decode-orc's vbi_teletext_service.cpp configures it:
 * the 16-bit clock run-in and the framing code together are 0xAAAAE4
 * (System B, transmitted MSB first) or 0xAAAAE7 (NABTS), and the payload
 * bytes are LSB first (EN 300 706 section 7.1 / CEA-516 section 2.2).
 */

#include "teletext_slicer.h"

#include <algorithm>

namespace tbc::vbi {

namespace {

// Sixteen clock run-in bits plus the eight-bit framing code.
constexpr uint32_t kSyncBits = 24;

// libzvbi cri_frc patterns in transmission order, MSB first.
constexpr uint32_t kSystemBCriFrc = 0xAAAAE4u;
constexpr uint32_t kNabtsCriFrc = 0xAAAAE7u;

// EN 300 706 section 5.3: data logic 0 sits at blanking (0 IRE) and logic 1
// at 66% of the nominal white level.
constexpr double kTeletextOneFraction = 0.66;

// The CRI alternates at half the bit rate, so two samples per bit is the
// least a line can carry and still show it (decode-orc's template minimum).
constexpr double kMinimumSamplesPerBit = 2.0;

// A framing code must match completely; the run-in is allowed two bad bits
// of its sixteen, which holds on tape captures without accepting noise.
constexpr int kFramingBitsRequired = 8;
constexpr int kCriBitsAllowedBad = 2;

double interpolatedSample(const uint16_t* samples, size_t sampleCount,
                          double position) {
  if (sampleCount == 0) {
    return 0.0;
  }
  if (position <= 0.0) {
    return samples[0];
  }
  const double last = static_cast<double>(sampleCount - 1);
  if (position >= last) {
    return samples[sampleCount - 1];
  }
  const size_t lower = static_cast<size_t>(position);
  const size_t upper = std::min(lower + 1u, sampleCount - 1);
  const double fraction = position - static_cast<double>(lower);
  return samples[lower] + fraction * (samples[upper] - samples[lower]);
}

int patternBit(uint32_t pattern, uint32_t bitCount, uint32_t index) {
  return static_cast<int>((pattern >> (bitCount - 1u - index)) & 1u);
}

// EN 300 706 section 9.3: a display byte carries odd parity in its eighth bit.
bool hasOddParity(uint8_t byte) {
  int ones = 0;
  for (int bit = 0; bit < 8; ++bit) {
    ones += (byte >> bit) & 1;
  }
  return (ones % 2) == 1;
}

}  // namespace

TeletextLineSlice slice_teletext_line(TeletextSystem system,
                                      const uint16_t* samples, size_t sampleCount,
                                      double blackLevel, double whiteLevel,
                                      double sampleRate,
                                      size_t searchStart, size_t searchEnd) {
  TeletextLineSlice result;

  const double bitRate = teletext_bit_rate(system);
  if (samples == nullptr || sampleCount < kSyncBits * kMinimumSamplesPerBit
      || !(bitRate > 0.0) || !(sampleRate > 0.0)
      || !(whiteLevel > blackLevel)) {
    return result;
  }
  const double samplesPerBit = sampleRate / bitRate;
  if (samplesPerBit < kMinimumSamplesPerBit) {
    return result;
  }

  const size_t packetBytes = teletext_packet_bytes(system);
  const size_t totalBits = kSyncBits + packetBytes * 8;
  const uint32_t pattern =
      (system == TeletextSystem::kNabts525) ? kNabtsCriFrc : kSystemBCriFrc;

  // Logic 1 sits at 66% of white; slice at the midpoint of the two data
  // levels, which is independent of the line's actual data content.
  const double oneLevel = blackLevel + (whiteLevel - blackLevel) * kTeletextOneFraction;
  const double threshold = blackLevel + (oneLevel - blackLevel) * 0.5;

  // Bound the search so a complete packet fits inside the line.
  if (searchEnd == 0 || searchEnd > sampleCount) {
    searchEnd = sampleCount;
  }
  const double packetSpan = static_cast<double>(totalBits) * samplesPerBit;
  const double lastUsableStart =
      static_cast<double>(sampleCount) - packetSpan - 1.0;
  if (static_cast<double>(searchStart) >= lastUsableStart) {
    return result;
  }
  if (static_cast<double>(searchEnd) > lastUsableStart) {
    searchEnd = static_cast<size_t>(lastUsableStart);
  }
  if (searchStart >= searchEnd) {
    return result;
  }

  // Correlate the CRI + framing pattern at quarter-bit steps: the data can
  // start at any sample phase, and a quarter bit keeps every bit's sampling
  // point within an eighth of a bit of its eye centre.
  const double step = std::max(1.0, samplesPerBit / 4.0);
  double bestOffset = -1.0;
  int bestScore = -1;
  for (double offset = static_cast<double>(searchStart);
       offset <= static_cast<double>(searchEnd); offset += step) {
    int score = 0;
    for (uint32_t index = 0; index < kSyncBits; ++index) {
      const double position = offset + (index + 0.5) * samplesPerBit;
      const int level =
          interpolatedSample(samples, sampleCount, position) >= threshold ? 1 : 0;
      if (level == patternBit(pattern, kSyncBits, index)) {
        ++score;
      }
    }
    if (score > bestScore) {
      bestScore = score;
      bestOffset = offset;
    }
  }
  if (bestOffset < 0.0) {
    return result;
  }

  // The framing code (the last eight sync bits) must be whole, and the run-in
  // is allowed its two bad bits. Anything less is a line with no data on it.
  int framingScore = 0;
  for (uint32_t index = 16; index < kSyncBits; ++index) {
    const double position = bestOffset + (index + 0.5) * samplesPerBit;
    const int level =
        interpolatedSample(samples, sampleCount, position) >= threshold ? 1 : 0;
    if (level == patternBit(pattern, kSyncBits, index)) {
      ++framingScore;
    }
  }
  if (framingScore < kFramingBitsRequired
      || bestScore < static_cast<int>(kSyncBits) - kCriBitsAllowedBad) {
    return result;
  }

  result.found = true;
  result.syncStart = bestOffset;
  result.framingQuality =
      static_cast<double>(bestScore) / static_cast<double>(kSyncBits);
  const double dataStart = bestOffset + kSyncBits * samplesPerBit;

  // Slice the packet, LSB first (EN 300 706 section 7.1).
  for (size_t byteIndex = 0; byteIndex < packetBytes; ++byteIndex) {
    uint8_t value = 0;
    for (int bit = 0; bit < 8; ++bit) {
      const double position =
          dataStart + (static_cast<double>(byteIndex * 8 + bit) + 0.5) * samplesPerBit;
      if (interpolatedSample(samples, sampleCount, position) >= threshold) {
        value |= static_cast<uint8_t>(1u << bit);
      }
    }
    result.bytes[byteIndex] = value;
  }
  result.slicedBytes = static_cast<int>(packetBytes);

  // Protection accounting over the Hamming 8/4 prefix, then System B
  // addressing (the MRAG layout the T42 decoder reads: byte 0 carries the
  // magazine and the row's LSB, byte 1 the row's remaining bits).
  const size_t prefixBytes = teletext_hamming_prefix_bytes(system);
  for (size_t index = 0; index < prefixBytes; ++index) {
    const int value = teletext_hamming84_decode(result.bytes[index]);
    if (value < 0) {
      ++result.failedPrefixBytes;
    } else if (teletext_hamming84_encode(static_cast<uint8_t>(value))
               != result.bytes[index]) {
      ++result.correctedPrefixBytes;
    }
  }

  if (system != TeletextSystem::kNabts525 && result.failedPrefixBytes == 0) {
    const int mragLow = teletext_hamming84_decode(result.bytes[0]);
    const int mragHigh = teletext_hamming84_decode(result.bytes[1]);
    int magazine = mragLow & 0x07;
    if (magazine == 0) {
      magazine = 8;
    }
    result.magazine = magazine;
    result.row = (mragLow >> 3) | (mragHigh << 1);

    // Display-byte parity over the packet's display payload: rows 1-24 carry
    // it from byte 2, the row-0 header from byte 10 (bytes 2-9 are
    // Hamming-protected control, not display).
    if (result.row >= 0 && result.row <= 24) {
      const size_t displayStart = (result.row == 0) ? 10 : 2;
      for (size_t index = displayStart; index < packetBytes; ++index) {
        if (!hasOddParity(result.bytes[index])) {
          ++result.parityErrors;
        }
      }
    }
  }

  return result;
}

}  // namespace tbc::vbi
