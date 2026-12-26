/*
 * File:        cc608_slicer.h
 * Module:      tbc-library (shared VBI services)
 * Purpose:     Slice an analog line 21 (CTA-608) data line into its two bytes
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Harry Munday
 *
 * Replaces the per-sample start-bit search tbc-process-vbi carried (adapted
 * from eshaz/cc_decoder). The waveform model is ANSI/CTA-608-E section 5.2,
 * Table 2: a bit period D = 1 / (32 fH); a clock run-in of 7 cycles of a
 * 1/D sine centred on the slicing level whose negative-going midpoints are
 * coherent with the start and data bit transitions (note 3); start bits
 * 0,0,1; then two bytes of 7 data bits LSB first plus odd parity.
 *
 * The slicer takes the bit-clock phase, the slicing level and the signal
 * amplitude from a quadrature (I/Q) fit of the run-in, so every bit is
 * sampled on a sub-sample grid locked to the transmitted clock instead of
 * the nearest sample. Bits are integrated over their centre and kept as
 * soft values, which lets a byte that fails parity be repaired when exactly
 * one of its bits sat on the slicing level (the maximum-likelihood single
 * error), and left as a parity failure otherwise.
 *
 * The code is Qt-free and allocation-free per line after the first call on
 * a thread, so the same slicer serves the batch processor and the GUI.
 */

#ifndef TBC_VBI_CC608_SLICER_H
#define TBC_VBI_CC608_SLICER_H

#include <array>
#include <cstddef>
#include <cstdint>

namespace tbc::vbi {

// CTA-608 Table 2 note 1: the bit clock is 32 times the line frequency, so a
// time-base-corrected line holds exactly 32 bit periods (both 525 and 625).
constexpr double kCc608BitsPerLine = 32.0;

// Start bits (0,0,1) plus two bytes of 7 data bits and odd parity.
constexpr int kCc608StartBits = 3;
constexpr int kCc608PayloadBits = 16;

struct Cc608SliceOptions {
  // The gates below were set from real decodes. Baseline: captioned lines
  // from three commercial VHS tapes, a VHS LP off-air recording and two
  // LaserDiscs (5127 lines): run-in 17-28 IRE, coherence 0.96-1.00, logic 0
  // at -10..15 IRE, level spread <= 0.25, no parity repairs. A CVBS capture
  // adds burst tail in the blanking (noise/amplitude 0.48). A badly worn
  // VHS tape is the edge case the gates still pass (coherence down to 0.86,
  // spread up to 0.35). Against that, picture content on line 21 of
  // caption-free tapes that a run-in fit alone takes for data: run-in
  // 6.7-34 IRE, coherence 0.30-0.77, spread mostly 0.44-1.3.

  // Reject a line whose run-in sine is weaker than this (half peak-to-peak,
  // IRE). The nominal run-in is 25 IRE and CTA-608 asks decoders to accept a
  // 40 IRE peak-to-peak minimum (20 here); this leaves room for weak tape.
  double minRunInAmplitudeIre = 10.0;

  // Fraction of the run-in window's variance the fitted sine must explain.
  // Baseline run-ins score 0.96 and up; a real 25 IRE run-in only falls to
  // 0.45 under about 18 IRE rms noise. Kept loose for noisy tapes, since
  // picture content can reach 0.77; maxLevelSpread does the rest.
  double minRunInCoherence = 0.45;

  // Where the line's blanking between the burst and the run-in can be
  // measured, its noise sets the coherence a real run-in of the fitted
  // amplitude would reach, A^2/2 / (A^2/2 + noise^2); the run-in must reach
  // this fraction of it. A clean line then demands a clean sine, which
  // picture content does not give.
  double minCoherenceFraction = 0.7;

  // The blanking's noise (robust sigma) may be at most this multiple of the
  // run-in amplitude. Baseline lines measured up to 0.18 on tape and
  // LaserDisc, 0.45-0.48 where burst tail reaches the blanking; picture
  // content on a caption-free tape measured 1.0-1.6.
  double maxNoiseToAmplitude = 0.9;

  // Data bits are binary, so all 19 sit about equally far from the slicing
  // level; this caps the spread of those distances (standard deviation over
  // mean of |soft value|). Baseline lines measured 0.02-0.25 (0.35 on the
  // worn-tape edge case); picture content that passed every other gate
  // measured 0.22-1.29, and the few below 0.4 failed parity on both bytes.
  // Noise barely moves it, as each bit is a mean of ~17 samples.
  double maxLevelSpread = 0.4;

  // The logic 0 level is blanking (Table 2: 0 IRE nominal, decoders accept
  // -2..12 IRE). The two 0 start bits must sit within this range of 0 IRE,
  // or of the line's measured blanking level (which absorbs a field whose
  // whole line is shifted by a clamp error). Decodes do not always put the
  // back porch at the data's 0 level (baseline: -10..15 IRE from 0, a CVBS
  // capture up to 25 IRE that its own blanking level accounts for), hence
  // either reference counts. Picture content's low excursions sit well
  // above both.
  double minZeroLevelIre = -15.0;
  double maxZeroLevelIre = 20.0;

  // Table 2 interval A puts the run-in 10.5 us after 0H (decoders accept
  // 10.0-11.0 us), so on a line starting at 0H, as TBC lines do, the first
  // start bit sits 10.5 us + 6.5 D in. Accept it this many bit periods
  // either side (1.6 D is about 3.2 us), which covers tape time-base offsets
  // and keeps picture content elsewhere on the line from matching.
  double originToleranceBits = 1.6;

  // Each start bit must sit at least this far (as a fraction of the run-in
  // amplitude) on its correct side of the slicing level.
  double minStartBitMargin = 0.25;

  // Repair a byte that fails parity by flipping its least certain bit, when
  // that bit's soft value is within this fraction of the amplitude of the
  // slicing level. 0 disables repair.
  double parityRepairLimit = 0.55;
};

// What slicing one line produced. When |found| is false the line carries no
// line 21 data signal and every other member holds its default.
struct Cc608LineSlice {
  bool found = false;

  // Sample position (sub-sample, 0-based within the line) of the leading
  // edge of the first start bit.
  double startBitPosition = -1.0;

  // Run-in fit: half peak-to-peak amplitude and slicing (mid) level in IRE,
  // and the fraction of the run-in window's variance the sine explains.
  double runInAmplitudeIre = 0.0;
  double sliceLevelIre = 0.0;
  double runInCoherence = 0.0;

  // Mean level of the two 0 start bits (IRE; blanking is 0), and the mean
  // |soft value| of the 16 payload bits (1 = every bit a full run-in
  // amplitude from the slicing level, 0 = all on it; a band-limited path
  // attenuates the run-in more than the data and pushes this above 1).
  double zeroLevelIre = 0.0;
  double eyeOpening = 0.0;

  // Standard deviation over mean of |soft value| across all 19 bits; small
  // for binary data, large for picture content.
  double levelSpread = 0.0;

  // The line's blanking level and rms noise (IRE) measured between the burst
  // and the run-in; noise is -1 when that gap was too short to measure.
  double blankingLevelIre = 0.0;
  double noiseIre = -1.0;

  // The two bytes as sliced, parity bit included (bit 7), after any repair.
  std::array<uint8_t, 2> rawBytes{};

  // The 7-bit data values, or -1 where the byte failed odd parity.
  std::array<int, 2> data{-1, -1};

  // Per byte: odd parity held (after repair), a bit was repaired, and the
  // smallest |soft value| of its 8 bits after repair (0 = on the slicing
  // level, 1 = a full run-in amplitude away). A line that would need a
  // repair in both bytes reports both as parity failures (data -1,
  // parityOk false) with repaired still set.
  std::array<bool, 2> parityOk{};
  std::array<bool, 2> repaired{};
  std::array<float, 2> confidence{};
};

// Slice one line of |sampleCount| raw 16-bit |samples|, starting at the
// line's 0H (the leading edge of horizontal sync, as TBC lines do).
// |samplesPerLine| is the length of one full line in samples (the TBC field
// width), which sets the bit period; |blackLevel| and |whiteLevel| are the sample values of
// 0 and 100 IRE (the metadata's black16bIre/white16bIre). The run-in is
// searched between |searchStart| and |searchEnd| (sample positions; 0/0
// searches from 12% of the line to the last position the data still fits).
Cc608LineSlice slice_cc608_line(const uint16_t* samples, size_t sampleCount,
                                double samplesPerLine,
                                double blackLevel, double whiteLevel,
                                size_t searchStart, size_t searchEnd,
                                const Cc608SliceOptions& options = {});

}  // namespace tbc::vbi

#endif  // TBC_VBI_CC608_SLICER_H
