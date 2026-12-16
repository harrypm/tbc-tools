/*
 * File:        testteletextslicer.cpp
 * Module:      tbc-library (shared VBI services)
 * Purpose:     Unit tests for the analog teletext line slicer
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Harry Munday
 *
 * Synthesizes analog VBI data lines from known packets at real bit and
 * sample rates (including non-integer samples-per-bit and non-integer data
 * start offsets, so the interpolation path is exercised) and asserts the
 * slicer recovers exactly what was transmitted, rejects lines with no data,
 * and accounts for the protection it corrected or failed.
 */

#include <cassert>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <vector>

#include "vbi/teletext_slicer.h"

using std::cerr;
using tbc::vbi::TeletextSystem;
using tbc::vbi::TeletextLineSlice;
using tbc::vbi::kTeletextPacketBytes;
using tbc::vbi::teletext_hamming84_encode;

namespace {

constexpr uint16_t kBlackLevel = 10000;
constexpr uint16_t kWhiteLevel = 50000;
constexpr double kTeletextOneFraction = 0.66;

// Render |bits| (MSB first, as the sync patterns are transmitted) followed by
// the LSB-first bytes of |packet| onto a line of |sampleCount| samples at
// |sampleRate|, starting the clock run-in at |startOffset| samples. Bits
// before and after the data sit at blanking level. The rendered levels are
// the ones the slicer expects: 0 IRE for 0, 66% of white for 1.
std::vector<uint16_t> renderLine(const std::vector<int>& syncBits,
                                 const std::vector<uint8_t>& packet,
                                 double sampleRate, double bitRate,
                                 size_t sampleCount, double startOffset) {
  std::vector<uint16_t> samples(sampleCount, kBlackLevel);
  const double samplesPerBit = sampleRate / bitRate;
  const double oneLevel = kBlackLevel + (kWhiteLevel - kBlackLevel) * kTeletextOneFraction;

  const auto paintBit = [&](int bit, double bitStart) {
    const double first = bitStart;
    const double last = bitStart + samplesPerBit;
    const size_t from = static_cast<size_t>(std::floor(first));
    const size_t to = std::min(static_cast<size_t>(std::ceil(last)) + 1, sampleCount);
    for (size_t index = from; index < to && index < sampleCount; ++index) {
      const double coveredStart = std::max(static_cast<double>(index), first);
      const double coveredEnd = std::min(static_cast<double>(index) + 1.0, last);
      if (coveredEnd <= coveredStart) {
        continue;
      }
      // Bits are painted by area coverage so fractional bit boundaries land
      // on the right side of the slicing threshold.
      const double fraction = (coveredEnd - coveredStart);
      const double value = kBlackLevel + (oneLevel - kBlackLevel) * fraction;
      samples[index] = static_cast<uint16_t>(value + 0.5);
    }
  };

  for (size_t index = 0; index < syncBits.size(); ++index) {
    if (syncBits[index] != 0) {
      paintBit(1, startOffset + index * samplesPerBit);
    }
  }
  const double dataStart = startOffset + syncBits.size() * samplesPerBit;
  for (size_t byteIndex = 0; byteIndex < packet.size(); ++byteIndex) {
    for (int bit = 0; bit < 8; ++bit) {
      if ((packet[byteIndex] >> bit) & 1) {
        paintBit(1, dataStart + (byteIndex * 8 + bit) * samplesPerBit);
      }
    }
  }
  return samples;
}

// The 16-bit clock run-in and framing code, transmission order (libzvbi
// cri_frc 0xAAAAE4 / 0xAAAAE7 over 24 bits, MSB first).
std::vector<int> syncBitsFor(uint8_t framingCode) {
  std::vector<int> bits;
  for (int index = 0; index < 16; ++index) {
    bits.push_back((index % 2) == 0 ? 1 : 0);
  }
  for (int bit = 7; bit >= 0; --bit) {
    bits.push_back((framingCode >> bit) & 1);
  }
  return bits;
}

// A System B packet: MRAG for |magazine| (1-8) / |row|, then a payload with
// correct odd parity. Row 0 packets carry their display from byte 10; this
// builder is for display rows 1-24 (payload from byte 2).
std::vector<uint8_t> displayPacket(int magazine, int row,
                                   uint8_t displayFill) {
  std::vector<uint8_t> packet(kTeletextPacketBytes, 0x00);
  const int displayedMagazine = (magazine == 8) ? 0 : magazine;
  const int mragLow = (displayedMagazine & 0x07) | ((row & 1) << 3);
  const int mragHigh = (row >> 1) & 0x0F;
  packet[0] = teletext_hamming84_encode(static_cast<uint8_t>(mragLow));
  packet[1] = teletext_hamming84_encode(static_cast<uint8_t>(mragHigh));
  for (size_t index = 2; index < packet.size(); ++index) {
    uint8_t value = displayFill + static_cast<uint8_t>(index);
    // Make the byte odd: bit 7 is the parity bit.
    int ones = 0;
    for (int bit = 0; bit < 7; ++bit) {
      ones += (value >> bit) & 1;
    }
    if (ones % 2 == 0) {
      value |= 0x80;
    }
    packet[index] = value;
  }
  return packet;
}

}  // namespace

void testSlicesCleanWst625Line()
{
  cerr << "Testing slice_teletext_line on a clean WST 625 line\n";

  // PAL 4fsc gives 2.5564 samples per bit at the 6.9375 Mbit/s data rate,
  // and the data is placed at a fractional sample offset, so the slicer's
  // interpolation path carries the whole test.
  const double sampleRate = 4.0 * 4.43361875e6;
  const double bitRate = tbc::vbi::teletext_bit_rate(TeletextSystem::kWst625);
  const double startOffset = 180.4;
  const std::vector<uint8_t> packet = displayPacket(2, 5, 0x30);
  const std::vector<uint16_t> line =
      renderLine(syncBitsFor(0xE4), packet, sampleRate, bitRate, 1135, startOffset);

  const TeletextLineSlice slice = tbc::vbi::slice_teletext_line(
      TeletextSystem::kWst625, line.data(), line.size(),
      kBlackLevel, kWhiteLevel, sampleRate, 0, 0);

  assert(slice.found);
  assert(slice.slicedBytes == static_cast<int>(kTeletextPacketBytes));
  assert(slice.magazine == 2);
  assert(slice.row == 5);
  assert(slice.parityErrors == 0);
  assert(slice.correctedPrefixBytes == 0);
  assert(slice.failedPrefixBytes == 0);
  assert(slice.framingQuality >= 23.0 / 24.0);
  assert(std::fabs(slice.syncStart - startOffset) <= 0.7);
  for (size_t index = 0; index < kTeletextPacketBytes; ++index) {
    assert(slice.bytes[index] == packet[index]);
  }
}

void testSlicesWst525AndNabts()
{
  cerr << "Testing slice_teletext_line on WST 525 and NABTS lines\n";

  // NTSC 4fsc is exactly 2.5 samples per bit at the 525-line data rate.
  const double sampleRate = 4.0 * 3.579545e6;
  const double bitRate = tbc::vbi::teletext_bit_rate(TeletextSystem::kWst525);
  const std::vector<uint8_t> packet = displayPacket(8, 0, 0x20);
  const std::vector<uint16_t> line =
      renderLine(syncBitsFor(0xE4), packet, sampleRate, bitRate, 910, 165.0);

  const TeletextLineSlice wst = tbc::vbi::slice_teletext_line(
      TeletextSystem::kWst525, line.data(), line.size(),
      kBlackLevel, kWhiteLevel, sampleRate, 0, 0);
  assert(wst.found);
  assert(wst.slicedBytes == static_cast<int>(tbc::vbi::teletext_packet_bytes(TeletextSystem::kWst525)));
  assert(wst.magazine == 8);  // magazine 0 is displayed as 8
  assert(wst.row == 0);
  for (size_t index = 0; index < tbc::vbi::teletext_packet_bytes(TeletextSystem::kWst525); ++index) {
    assert(wst.bytes[index] == packet[index]);
  }

  // NABTS differs only in its framing code and packet length, and that is
  // exactly what tells it apart on a capture: the WST slicer must reject a
  // NABTS line and vice versa. The five prefix bytes (P1-P3, CI, PS) carry
  // the same Hamming 8/4 code, so they are built as clean codewords.
  std::vector<uint8_t> nabtsPacket(33, 0x5A);
  for (int index = 0; index < 5; ++index) {
    nabtsPacket[index] = teletext_hamming84_encode(static_cast<uint8_t>(index + 1));
  }
  for (size_t index = 5; index < nabtsPacket.size(); ++index) {
    int ones = 0;
    for (int bit = 0; bit < 8; ++bit) {
      ones += (nabtsPacket[index] >> bit) & 1;
    }
    if (ones % 2 == 0) {
      nabtsPacket[index] ^= 0x01;
    }
  }
  const std::vector<uint16_t> nabtsLine =
      renderLine(syncBitsFor(0xE7), nabtsPacket, sampleRate, bitRate, 910, 170.0);
  const TeletextLineSlice nabts = tbc::vbi::slice_teletext_line(
      TeletextSystem::kNabts525, nabtsLine.data(), nabtsLine.size(),
      kBlackLevel, kWhiteLevel, sampleRate, 0, 0);
  assert(nabts.found);
  assert(nabts.slicedBytes == 33);
  assert(nabts.magazine == -1);  // NABTS addressing is reported as raw bytes
  assert(nabts.failedPrefixBytes == 0);
  for (size_t index = 0; index < 33; ++index) {
    assert(nabts.bytes[index] == nabtsPacket[index]);
  }

  const TeletextLineSlice wrongSystem = tbc::vbi::slice_teletext_line(
      TeletextSystem::kWst525, nabtsLine.data(), nabtsLine.size(),
      kBlackLevel, kWhiteLevel, sampleRate, 0, 0);
  assert(!wrongSystem.found);
}

void testRejectsNonDataLines()
{
  cerr << "Testing slice_teletext_line rejects lines without data\n";

  const double sampleRate = 4.0 * 4.43361875e6;

  // A blank line and a picture line (sync, burst, active video) carry no
  // data service: neither must correlate.
  std::vector<uint16_t> blank(1135, kBlackLevel);
  TeletextLineSlice slice = tbc::vbi::slice_teletext_line(
      TeletextSystem::kWst625, blank.data(), blank.size(),
      kBlackLevel, kWhiteLevel, sampleRate, 0, 0);
  assert(!slice.found);

  std::vector<uint16_t> picture(1135, kWhiteLevel / 2);
  picture[20] = kWhiteLevel;  // something sync-ish at the start
  slice = tbc::vbi::slice_teletext_line(
      TeletextSystem::kWst625, picture.data(), picture.size(),
      kBlackLevel, kWhiteLevel, sampleRate, 0, 0);
  assert(!slice.found);
}

void testReportsProtection()
{
  cerr << "Testing slice_teletext_line protection accounting\n";

  const double sampleRate = 4.0 * 4.43361875e6;
  const double bitRate = tbc::vbi::teletext_bit_rate(TeletextSystem::kWst625);
  const double samplesPerBit = sampleRate / bitRate;
  const double startOffset = 175.0;
  const std::vector<uint8_t> packet = displayPacket(3, 7, 0x40);
  std::vector<uint16_t> line =
      renderLine(syncBitsFor(0xE4), packet, sampleRate, bitRate, 1135, startOffset);

  // Corrupt the first MRAG byte's first bit: a single-bit error the Hamming
  // code must correct while still reporting it. Only the samples the slicer
  // interpolates across at that bit's centre are touched, so the neighbouring
  // bits keep their levels and the error stays single-bit.
  const double corruptedBitCentre =
      startOffset + (24 + 0.5) * samplesPerBit;  // packet byte 0, bit 0
  const size_t from = static_cast<size_t>(std::floor(corruptedBitCentre));
  const size_t to = static_cast<size_t>(std::ceil(corruptedBitCentre));
  for (size_t index = from; index <= to && index < line.size(); ++index) {
    line[index] = kBlackLevel;  // a transmitted 1 read as 0
  }
  TeletextLineSlice slice = tbc::vbi::slice_teletext_line(
      TeletextSystem::kWst625, line.data(), line.size(),
      kBlackLevel, kWhiteLevel, sampleRate, 0, 0);
  assert(slice.found);
  assert(slice.correctedPrefixBytes == 1);
  assert(slice.failedPrefixBytes == 0);
  assert(slice.magazine == 3);
  assert(slice.row == 7);

  // A display byte with even parity must be counted.
  std::vector<uint8_t> parityPacket = displayPacket(1, 12, 0x50);
  int ones = 0;
  for (int bit = 0; bit < 8; ++bit) {
    ones += (parityPacket[5] >> bit) & 1;
  }
  if (ones % 2 == 1) {
    parityPacket[5] ^= 0x80;  // break the parity of one display byte
  }
  const std::vector<uint16_t> parityLine =
      renderLine(syncBitsFor(0xE4), parityPacket, sampleRate, bitRate, 1135, 181.0);
  slice = tbc::vbi::slice_teletext_line(
      TeletextSystem::kWst625, parityLine.data(), parityLine.size(),
      kBlackLevel, kWhiteLevel, sampleRate, 0, 0);
  assert(slice.found);
  assert(slice.parityErrors == 1);
}

int main()
{
  testSlicesCleanWst625Line();
  testSlicesWst525AndNabts();
  testRejectsNonDataLines();
  testReportsProtection();
  return 0;
}
