/*
 * File:        teletext_slicer.h
 * Module:      tbc-library (shared VBI services)
 * Purpose:     Slice an analog VBI data line into teletext packet bytes
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Harry Munday
 *
 * Continues the port lineage of vbi_coding.h (decode-orc
 * orc/plugins/stages/common/vbi-services): the coding constants live in
 * vbi_coding.h, and this header adds the analog side of the slicer - clock
 * run-in + framing-code correlation against level-mapped line samples and
 * LSB-first payload bit slicing - for in-GUI raw VBI inspection. It is
 * deliberately best effort: recovery-grade deconvolution stays with the
 * vendored vhs-teletext chain; this reports what a line carries, with the
 * errors it contains, at the frame the user is looking at.
 */

#ifndef TBC_VBI_TELETEXT_SLICER_H
#define TBC_VBI_TELETEXT_SLICER_H

#include <array>
#include <cstddef>
#include <cstdint>

#include "vbi_coding.h"

namespace tbc::vbi {

// What slicing one line produced. When |found| is false every other member
// holds its default and the line simply carries no decodable data service.
struct TeletextLineSlice {
  bool found = false;

  // Sample position (0-based within the line's samples) of the clock run-in's
  // first bit, and the 0..1 fraction of the 24 CRI + framing bits that
  // correlated at that position.
  double syncStart = -1.0;
  double framingQuality = 0.0;

  // System B addressing (EN 300 706 section 7.1.2), filled when the two MRAG
  // bytes decoded; magazine 0 is displayed as magazine 8 as the T42 decoder
  // does. -1 when the prefix was uncorrectable or the system is NABTS, whose
  // P1-P3/CI/PS prefix is a different addressing scheme and is reported as
  // raw bytes only.
  int magazine = -1;
  int row = -1;

  // Protection accounting over the Hamming 8/4 prefix bytes: single-bit
  // errors the code corrected, and bytes it could not (double-bit).
  int correctedPrefixBytes = 0;
  int failedPrefixBytes = 0;

  // Display bytes with failed odd parity (EN 300 706 section 9.3), counted
  // over the packet's display payload when the row is 0-24.
  int parityErrors = 0;

  // The sliced packet (MRAG or NABTS prefix onward), LSB-first bits. Only the
  // first teletext_packet_bytes(system) entries are meaningful.
  int slicedBytes = 0;
  std::array<uint8_t, kTeletextPacketBytes> bytes{};
};

// Slice one analog VBI data line of |sampleCount| raw 16-bit |samples|.
// |blackLevel| and |whiteLevel| are the sample values of 0 and 100 IRE (the
// metadata's black16bIre/white16bIre); |sampleRate| is the TBC sample rate in
// Hz. The clock run-in + framing code is searched between |searchStart| and
// |searchEnd| (sample positions; 0/0 searches the whole line), bounded so a
// complete packet fits. Teletext logic levels are 0 IRE for 0 and 66% of
// white for 1 (EN 300 706 section 5.3), sliced at their midpoint.
TeletextLineSlice slice_teletext_line(TeletextSystem system,
                                      const uint16_t* samples, size_t sampleCount,
                                      double blackLevel, double whiteLevel,
                                      double sampleRate,
                                      size_t searchStart, size_t searchEnd);

}  // namespace tbc::vbi

#endif  // TBC_VBI_TELETEXT_SLICER_H
