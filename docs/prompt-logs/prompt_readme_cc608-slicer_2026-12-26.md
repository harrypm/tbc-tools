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

> Use more samples, stop using Crafters, it is a horrible example.

> Rewrite [the figures]: a horrific edge case is useful but not the norm baseline.

> Do tests to validate working state for me. -> (after the run) It works. Commit and push also.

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

Real captures (line 21 NTSC, line 22 625-line). RF captures were decoded with vhs-decode / ld-decode.

Baseline, captioned (NEW and FF decode identical pairs wherever both find a line, 0 differ):

| source | captioned lines | notes |
|---|---|---|
| commercial VHS (rental) | 197 | |
| commercial VHS | 602 | both fields |
| VHS LP off-air recording | 931 | CC plus XDS |
| commercial VHS | 1017 | NEW also decodes 512 second-field lines FF misses (coherence 0.96-0.99, XDS-like) |
| NTSC LaserDisc | 1080 | |
| NTSC LaserDisc | 1300 | |

Over those 5127 lines: run-in 17-28 IRE, coherence 0.96-1.00, logic 0 at -10..15 IRE, level spread
<= 0.25, noise/amplitude <= 0.45, no parity repairs. Also captioned: an NTSC CVBS capture (2166 lines of
null padding; burst tail in the blanking, noise/amplitude 0.48) and, as an edge case only, a badly worn
VHS tape (6271 lines; coherence down to 0.86, spread up to 0.35), both identical to FF.

Real-waveform noise test: the baseline lines FF and NEW agree on are the truth; Gaussian noise or
impulses are added to those real lines and both decoders are scored (bytes, % correct / % wrong, mean
over the six baseline sources):

| added | FF ok / wrong | NEW ok / wrong |
|---|---|---|
| noise 12 IRE | 93 / 0.1 | 99.2 / 0 |
| noise 16 IRE | 75 / 1.6 | 90.6 / 0 |
| noise 20 IRE | 50 / 2.7 | 68.9 / 0 |
| impulses 2% | 61 / 3.7 | 99.5 / 0 |
| impulses 5% | 25 / 10 | 87.5 / 0.01 |

NEW's errors are erasures (parity failures), not substituted bytes; FF substitutes up to 13%.
Not yet measured: accuracy at the caption-text (word) level, and against an independent transcript.

Without captions: 15 NTSC VHS/Video8/CVBS/LaserDisc captures (one a full 26913-field tape), 7
PAL/SECAM captures, 44 short NTSC LaserDisc test-disc decodes and all repo fixtures: no CC written
(FF also none). OLD wrote junk pairs on nearly all of them.

The gates come from these distributions: baseline as above; picture content that a run-in fit alone
accepts scored run-in 6.7-34 IRE, coherence 0.30-0.77, spread mostly 0.44-1.3, and a third of it
needed repairs in both bytes.

End-to-end tool run (199ed595 vs an old-decoder build of 37296bc): `tbc-process-vbi -n -t 8
--output-metadata`, then `tbc-export-metadata --output-json --closed-captions`. Metadata was compared
field by field with a separate slicer decode. The SCC was checked for its header, NTSC drop-frame `;`
timecode, odd parity on every byte and increasing timestamps, and converted to SRT with ffmpeg.

| source | CC fields | mismatches | SCC pairs | ffmpeg text |
|---|---|---|---|---|
| commercial VHS | 602 | 0 | 84 | "Jinkies, that's impressive. / And yourself? / I've been working at NASA, ..." |
| commercial VHS | 1017 | 0 | 120 | "SHARP STEEL FOR MOBY DICK! / Crew: AYE! AYE! / GOD BLESS YE, MEN." |
| NTSC LaserDisc | 1300 | 0 | 96 | "[ Indistinct Booming Noise ] DO YOU FEEL THAT ?" |
| commercial VHS (rental) | 197 | 0 | 8 | control codes only |
| NTSC LaserDisc | 1080 | 0 | 6 | control codes only |
| VHS LP off-air | 931 | 0 (see below) | 0 | field 1 is null padding; field 2 XDS: network "YTV", program "REBOOT" |
| 2 caption-free decodes | 0 | 0 | 0 | none (the old build wrote 491 and 1605 junk CC fields) |

ffmpeg found no captions in any SCC from the old build (no parity bits, non-drop-frame timestamps).
The off-air tape's source metadata has a seqNo break at field 543, and its metadata ends up one field
shorter than the .tbc (1154 vs 1155). The old build does the same, so this is pre-existing and not
related to CC; allowing for that offset, every field matches. tbc-process-vbi: ~1155 fields in 0.05 s.
The tbc-analyse CC window was checked by hand and confirmed working.

Build and tests (Linux, Nix dev shell, Release): build clean; `ctest` 47/47 passed when run serially.
With `ctest -j 12`, 5 tests fail (`decode-pretbc-*`, which share a `testout/` folder, and
`chroma-ntsc-rgb`); the base commit 37296bc fails the same way at `-j 12`, and both pass serially.

## Rules followed

- Validation on local machines only; pushed to GitHub with `[skip ci]` (GitHub-hosted runners are for
  full releases only).
