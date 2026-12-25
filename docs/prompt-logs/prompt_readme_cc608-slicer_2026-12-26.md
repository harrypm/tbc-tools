# Prompt README - Line 21 (CTA-608) closed caption slicer

- Date: 2026-12-25 to 2026-12-26
- Base: `main` @ 37296bc
- Result: `closedcaption.cpp` (port of eshaz/cc_decoder) replaced by `tbc::vbi::slice_cc608_line`
  (`src/library/tbc/vbi/cc608_slicer.{h,cpp}`), unit test `testcc608slicer`.

## User input (prompts)

> Review existing high-accuracy closed caption decoder projects, then replace the tbc-tools CC decoder
> entirely with a fast, highly accurate C++ and/or Rust decoder. (SCCyou is a good example candidate.)

> Test on some more varied samples, then directly commit and push the update to GitHub tbc-tools main
> after verifying builds locally.

## Projects reviewed

- FFmpeg `vf_readeia608` (the engine SCCyou wraps; SCCyou runs it with `chp=0`, no parity check):
  run-length slicer tuned for 720-wide captures.
- zvbi `bit_slicer.c`: hard decisions, no parity repair.
- eshaz/cc_decoder: the source of the old tbc-tools decoder.
- CCExtractor, caption-inspector, libcaption, the `cea608-types` crate: byte-pair decoders only, no
  waveform slicing.

None slices raw TBC samples well enough, so a new Qt-free slicer was written in the shared VBI library,
following the `teletext_slicer` pattern. Timing from ANSI/CTA-608-E Table 2.

## Algorithm

1. Line mapped to IRE; prefix sums give O(1) window sums.
2. Run-in fitted by I/Q correlation at 1/D over a 4-cycle window (2-cycle retry for short run-ins):
   sub-sample bit-boundary phase, slicing level, amplitude, coherence.
3. Start bits 0,0,1 searched on that grid within 1.6 D of the Table 2 position
   (10.5 us + 6.5 D after 0H), then a +-0.15 D eye-opening trim.
4. Gates against picture content: run-in amplitude >= 10 IRE, coherence >= 0.45 and >= 0.7 x what the
   blanking noise allows, blanking noise (median/MAD) <= 0.9 x amplitude, logic 0 within -15..20 IRE of
   0 IRE or the measured blanking, level spread of the 19 bits <= 0.4.
5. Bits integrated over their centre 60%. A byte failing odd parity has its least certain bit flipped
   when that bit is ambiguous (|soft| < 0.55). A line needing a repair in both bytes reports both as
   parity failures.
6. No per-line heap allocations (thread_local buffers).

Also changed: the SCC export and the tbc-analyse caption view use field 1 (CC1/CC2) only; the SCC writer
restores the parity bit, keeps a failed byte's slot as 0x80, and writes drop-frame timecode for NTSC.

## Validation

Comparison harness (not in the repo): OLD = previous decoder, FF = FFmpeg readeia608 on a 720-wide crop
of the same line, NEW = this slicer.

Synthetic (1000 lines per condition, CTA-608 Table 2 waveforms):

| condition | FF ok % | NEW ok % | NEW wrong % |
|---|---|---|---|
| clean, noise 4-8 IRE | 99.95 | 100 | 0 |
| noise 12 / 16 / 20 IRE | 98.7 / 88.3 / 65.6 | 99.9 / 98.2 / 87.3 | 0 |
| 3-cycle run-in, noise 6 | 0 | 100 | 0 |
| impulses 1% / 3% / 5% | 83.5 / 57.0 / 35.2 | 100 / 98.7 / 93.3 | 0 |
| 1000 lines without CC (false positives) | 0 | 0 | - |

OLD detects 100% of synthetic lines but reports CC on 675 of 1000 lines that carry none.
Speed: NEW 7-10 us/line, OLD ~21, FF ~43.

Real captures (line 21 NTSC, line 22 625-line):

- With captions: NTSC VHS tape (6271 lines), NTSC CVBS capture (2166), NTSC LaserDisc (1300),
  NTSC commercial VHS (1017): NEW and FF decode identical pairs wherever both find a line (0 differ).
  On the commercial VHS NEW also decodes 512 second-field lines FF misses (run-in coherence 0.97-0.99,
  XDS-like content).
- Without captions: 15 NTSC captures (VHS, Video8, CVBS, LaserDisc, a full 26913-field tape) and 7
  PAL/SECAM captures plus all repo fixtures: no CC written (FF also none). OLD wrote junk pairs on all.
- The gates were set from these distributions: real lines coherence 0.86-0.99, level spread <= 0.35,
  no parity repairs at all; picture content that a run-in fit alone accepts scored coherence 0.30-0.77,
  spread mostly >= 0.44, and a third needed repairs in both bytes.

Build and tests (Linux, Nix dev shell, Release): build clean; `ctest` 47/47 passed when run serially.
With `ctest -j 12`, 5 tests fail (`decode-pretbc-*`, which share a `testout/` folder, and
`chroma-ntsc-rgb`); the base commit 37296bc fails the same way at `-j 12`, and both pass serially.

## Rules followed

- Validation on local machines only; pushed to GitHub with `[skip ci]` (GitHub-hosted runners are for
  full releases only).
