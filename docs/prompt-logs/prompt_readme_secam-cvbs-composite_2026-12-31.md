# Prompt log: SECAM CVBS commit review (AleSla/vhs-decode-bg dba5c9f)

- Started: 2026-12-31
- Session: ses_d3961ac01ffdrbG3Fl7RCDzmQB (OpenCode, model claude-opus-5-5)
- Follows: [2026-12-30 NTSC 2D-3D chroma for 240p and tbc-video-export hang - prompt log.md](<2026-12-30 NTSC 2D-3D chroma for 240p and tbc-video-export hang - prompt log.md>)
- Last turn finished: not yet

## Input

### 2026-12-31

> much better I need to get some new samples also there was this code https://github.com/AleSla/vhs-decode-bg/commit/dba5c9fa5adc6446178becf4d956122b73c4647c for SECAM support for CVBS which might have some merit

- "much better" = the user's visual check of the NES 2D/3D chroma fix (tbc-tools ffbec470).
- The user is making new samples.

## Work log

### The commit (read from the public .patch)

- vhs-decode fork (Python), one file `cvbsdecode/process.py`, +126/-26, 2026-12-28, no tests or samples.
- Adds `--system SECAM` to cvbs-decode: PAL raster/levels/4fsc grid; splits the composite at capture rate with a 4th-order Butterworth band-pass 3.75-4.95 MHz (`sosfiltfilt`), luma = composite - chroma; writes `.tbc` (luma) + `_chroma.tbc` (TBC'd FM subcarrier, not demodulated); disables the fsc chroma trap for SECAM; sidecar system "SECAM".
- Side fixes: clip chroma before uint16 (wraparound), PALM sidecar name, calcsnr on tuple pictures.

### What already exists

- Tape Decode Rust master 4f967ef: `SECAM_CVBS`, `SECAM_CVBS_288P` (single composite `.tbc`, system SECAM, 625 raster); output samples clamped (`decode/mod.rs:78`, `:465`). `--chroma-trap` builds `ChromaSepClass(freq, fsc_mhz)` without a SECAM exception (`spec.rs:911`).
- tbc-tools origin/main: `secam` decoder detects a combined input (>1% of samples below sync) and notches the FM block out of the luma (`secamdecoder.cpp` ~748, ~820). e2e `secam-bars` (Y/C) and `secam-bars-cvbs` (composite built by `build_secam_composite`) both check the etienne bars; both passed in the 2026-12-30 full ctest.
- tbc-tools mono decoder: luma passes through unless luma NR is set.

- Rust `--chroma-trap` = half-cycle comb at fsc (`decode/mod.rs:1077`); SECAM's fsc_mhz is the PAL grid value (`spec.rs:417`), response |cos(pi f / 2 fsc)|: FM block down ~15 dB at 3.9 MHz, ~24 dB at foB, ~39 dB at foR. Strips SECAM chroma about as well as PAL; the commit's trap exception is not needed in Rust.

### A/B measurement (Decode PC, `/tmp/cvbs_progressive/secam_ab/`)

- Scripts: `secam_ab.py` (build / split / compare / merge), `run_secam_ab.sh` (local copies in `AppData\Local\Temp\opencode\secam-ab\`).
- etienne fixture (real Quadruplex SECAM bars, 10 frames): composite = luma + restored block at 23% (the e2e `build_secam_composite`). A = `tbc-chroma-decoder -f secam` on the composite (detected `SECAMINPUT combined=1`). B = the commit's split on the composite (4th-order Butterworth 3.75-4.95 MHz, sosfiltfilt), luma `-f mono`, `_chroma` `-f secam` (`combined=0`). Reference = original luma (mono) + original `_chroma.tbc` (secam).
- First compare read the mono y4m (Cmono16) as 3 planes: 1 reference frame against 10 A frames. Fixed; numbers below are the corrected run.
- RMS error vs reference, % of nominal range: luma A 0.231 / B 0.388 (3.5-5.2 MHz band: A 0.170 / B 0.388; below 3.5 MHz A 0.156 / B 0.006); U A 0.440 / B 0.649; V A 0.453 / B 0.481. Luma offset -0.9 (16-bit) both, gain 0.99993 / 1.00004.
- Bars (7): worst coloured bar A 1.27% saturation / 0.72 deg, B 0.83% / 0.46 deg. Luma sd inside bars: A = reference (0.31-0.42%), B higher (magenta 0.44 vs 0.32, yellow 0.49 vs 0.42) = FM carrier left in B's luma.
- hacktv SECAM (tape-decode SECAM_CVBS output), interlaced and 288p: both A and B decode the testsrc2 bars with the same colours; B shows fine vertical stripes in the bars, A clean. Confirms SECAM_CVBS_288P decodes in tbc-tools.
- PNGs: `M:\Decode\240p-288p Samples\SECAM CVBS - composite path vs vhs-decode-bg split (A-B)\` (7 files, 4.1 MB).

### Assessment

- Nothing to port for picture quality: the composite path is as good or better (cleaner luma, lower U error; bar means equal within ~1%).
- Already in Tape Decode Rust: SECAM CVBS, 625 raster, sidecar system, output clamping; trap not needed.
- The one thing a split gives: the SECAM Y/C-only options (`--secam-luma-guide`, `--secam-auto`, bleed) need a clean luma TBC; on a composite capture the guide would carry the FM carrier. Better done in tbc-tools (notch the guide when it is a combined input) than by a decode-time split. Not implemented; asked the user.

### 2026-12-31 (2)

> 1 there is already real samples for cvbs here locally

- Found on `L:\000 RF Captures & Decode Stuff\` (MISRC V2.5 + HackDAC v2, 40 MSPS 12-bit FLAC, header 40 kHz by the MISRC convention): `EBU_HackDac2_MISRC_V2.5\SECAM\10sec\cvbs-secam-ebu_2026.10.21_14.40.52_CVBS_12-bit.flac` (hacktv EBU bars) and `EBU_HackDac2_MISRC_V2.5\SECAM\cvbs_secam_philips_test_pattern_cvbs_12-bit.flac` (PM5544 hardware generator); also two more cvbs-secam-ebu files in the root. Described in `2026-11-16_misrc-gui-testgen-accuracy-vectorscope.md`.
- ffprobe + MediaInfo: FLAC, 40000 Hz header, 12-bit, mono, ~10 s. STREAMINFO total samples 399,507 but the stream holds 399,507,456 (MISRC divides the count by 1000 too); ffmpeg decodes to EOF. `flac` refuses raw output for 12-bit.
- Copied to the Decode PC `/tmp/cvbs_progressive/secam_real/` (`ebu.flac`, `pm5544.flac`, SHA-256 verified) and decoded to `.s16` with ffmpeg.
- Installed vhs-decode (pipx and `~/vhs-decode-dev`) has `cvbsdecode/process.py` blob 7ee6b2362 = the commit's parent: patched a copy (`commitpkg/`, PYTHONPATH), `FieldSECAMCVBS` present. But cvbs-decode, stock (`--system PAL`) or patched (`--system SECAM`), writes 0 fields on both captures ("Unable to determine start of field"; `--no_auto_sync`: "Unable to find any sync pulses"); tried `-C`, `--no_auto_sync`, both, `--skip_hsync_refine`, `-C --right_hand_hsync`. `-f 40` and `.s16` loading checked in `make_loader`. So the commit's real code could not be run on these; B = its exact filter on the tape-decode TBC.
- My mistake: first tape-decode runs on the FLACs gave 0 fields because `--input-format` defaults to `u8` (`cli.rs:161-163`), not inferred from `.flac`. With `--input-format flac`: 498 fields, rate taken from the header, TBC byte-identical to the raw s16 decode. No reader bug. (Side tests: header count fixed, 16-bit re-encode, NES FLAC: all 0 fields for the same reason.)
- tape-decode `cvbs-decode --profile SECAM_CVBS` (target-v3 build): ebu 498 fields, pm5544 497 (7 dropped field starts). tbc-chroma-decoder `secam` detects `combined=1` on both.
- Bars vs nominal 75% (BT.601 Cb/Cr), 20 frames (`measure_real.py`):
  - EBU (hacktv): A hue within 3.6 deg (cyan; others <= 1.6), saturation 95.9-102.9%; B within 0.15 deg / 0.7% of A. Chroma spread A 0.699% / B 0.853% (+22%). Luma spread A 0.551 / B 0.425.
  - PM5544 (green/magenta windows moved off the centre box): A hue within 1.7 deg, saturation 92.4-99.7%; B the same within 0.4 deg / 0.8%. Chroma spread A 0.851% / B 1.278% (+50%). Luma spread A 0.993 / B 1.249.
- Luma spectrum (`luma_spectrum.py`, `luma_diff.py`): B keeps FM carrier in 3.5-5.2 MHz (58-90% of its along-line power in flat bars; the visible hatching). A has nothing above 4 MHz, but its A-B difference below 3.5 MHz is a fixed pattern (same on every line) peaking at 3.3-3.5 MHz: ringing next to strong vertical edges, ~1.7% of range just after the picture's left edge, decaying over ~100 px, ~0.5% in the EBU white bar. Matches the etienne run (A error below 3.5 MHz 0.156% vs B 0.006%). Likely the sharp edges of the combined-input luma mask in `secamdecoder.cpp` (`filterRowLuma`). The frame-varying part of A-B is mostly low colour sidebands that B keeps.
- PNGs: `real_capture_*` in `M:\Decode\240p-288p Samples\SECAM CVBS - composite path vs vhs-decode-bg split (A-B)\`.

### 2026-12-31 (3)

> keep improving it

- Read as: go ahead with the three offered improvements to SECAM CVBS, in order: (1) tbc-tools composite luma ringing, (2) tape-decode `--input-format` from the file extension, (3) SECAM luma guide on composite input.

#### Step 1: tbc-tools composite SECAM luma (branch `fix/secam-composite-luma`, commit d745b3f)

- Cause was a bug, not tuning: in `buildChromaMasks` (`src/tbc-chroma-decoder/secamdecoder.cpp`) the luma roll-off was written rising (`0.5 - 0.5 cos(pi t)`). Gain fell to 0 at 3.10 MHz, climbed to 1 at 3.35 MHz, dropped again. Measured on the old decoder's output: 0.10 at 3.15 MHz, 0.36 at 3.2, 0.91 at 3.3.
- Fix: `0.5 + 0.5 cos(pi t)`, roll-off 2.90-3.50 MHz (half amplitude 3.2 MHz). Constants `kCombinedLumaPassBelowHz = 1428125.0`, `kCombinedLumaStopBelowHz = 828125.0` (below the FM block centre).
- Edges from a sweep (`luma_sweep.py`) against carrier-free luma: 2.90-3.50 equal or better than a correct 3.10-3.35 on all three sources; lower pass edge damages the PM5544 2.8 MHz grating, higher stop edge lets in colour-edge sidebands.
- Tried and dropped: carrier subtraction ("remod") luma leaves 0.16-0.6% carrier/noise where the low-pass leaves none.
- Luma RMS error vs carrier-free luma, % of black-white, before -> after (real decoder, `eval_decoder.py`):
  - EBU bars: flat areas 0.595 -> 0.048; 8-45 samples from an edge 0.569 -> 0.438; whole 0.971 -> 0.874.
  - PM5544: bars 1.852 -> 1.807, overshoot 0.381 -> 0.169, gratings 4.452 -> 4.424 (capture has ~1.7% noise/jitter everywhere).
  - etienne composite: 0.228 -> 0.220.
  - U/V bit-identical before/after on all three.
- New ctest `chroma-secam-composite-luma` (`scripts/test-secam-composite-luma`): sine bands 0.5-5.0 MHz through the decoder. New build passes (1.000 to 2.9 MHz, 0.500 at 3.2, 0.000 from 3.6); the ffbec47 decoder fails it ("response rises from 0.101 at 3.15 MHz to 0.357 at 3.2 MHz").
- `ninja`, `ci/check_ci_contracts.py`, `ctest -j 1`: 51/51 passed (207 s); again after step 3: 51/51 (246 s).
- README note added in `src/tbc-chroma-decoder/README.md`.
- PNGs: `*_luma_fix_base*.png` / `*_luma_fix_new*.png` in the `M:\` A-B folder.

#### Step 2: Tape Decode Rust `--input-format` from the extension (branch `feat/input-format-from-extension`, commit 4de56ec on master 4f967ef)

- Worktree on the Decode PC: `~/tape-decode-rust-inputfmt` (from `~/tape-decode-rust-progressive`, whose `origin` is the local `~/tape-decode-rust-hifi`; 4f967ef = GitHub master, checked from Windows after `git fetch`).
- `--input-format` is now optional in `decode`, `cvbs-decode`, `hifi-decode`. Without it: by extension, the launcher's table (`_EXTENSION_FORMATS`, decode_detect.py); other names and stdin stay `u8`. Given explicitly it wins, so the launcher (always passes it) is unchanged.
- A file starting with `fLaC` about to be read as raw samples is refused with "is a FLAC file, but the input format is u8; use --input-format flac".
- Code: `SampleFormat::from_extension`, `resolve_input_format` in `crates/tape-decode-cli/src/reader.rs` (+4 unit tests), used in `cli.rs` and `hifi.rs`; README help text updated (both copies).
- First build attempt did nothing: `cargo` is not on PATH in a non-interactive ssh shell (`export PATH=$HOME/.cargo/bin:$PATH`).
- `build_inputfmt.sh`: build ok; `cargo test --workspace` 56 + 21 passed; clippy clean on the changed lines.
- Real capture (`ebu.flac`, 12-bit 40 MSPS): `.flac` with no option -> 498 fields, TBC byte-identical to the explicit decode; `.s16` with no option -> identical; explicit `--input-format flac` -> identical; `--input-format u8` on the `.flac` -> refused; `.flac` renamed `.bin` -> refused; 60 MB raw s16 named `.bin` with `--input-format s16le` -> 36 fields (same file with the `u8` default: 0 fields, as before, no way to tell from the name).

#### Step 3: tbc-tools SECAM luma guide on composite input (same branch, commit 2a523b2)

- Before: `--secam-luma-guide` read the guide file's samples as they are (`decoderpool.cpp`), and for a composite capture the only file to give is the composite, FM carrier included.
- Now: when both fields of a frame are composite (`combinedInput`), the guide is `work.lumaFiltered` (the low-passed luma of the Y output). One info line: "SECAM: composite input, the luma guide is the input's own low-passed luma". Covers `--secam-auto` and the bleed options (same guide).
- Split luma/chroma input with a guide file: output byte-identical to the previous build.
- `run_guide_eval.sh` / `guide_eval.py` / `guide_trans.py`:
  - etienne composite, U/V RMS error vs the Y/C decode guided by the separate luma TBC: no guide 2.394%, raw composite as guide 2.511%, own luma 0.544%.
  - etienne transition widths (10-90%, samples): Y/C no guide 19.4, Y/C guided 25.0, composite raw guide 37.1, composite own guide 24.4.
  - EBU capture: transitions no guide 17.3, raw guide 38.7, own 21.7; spread in bars 0.699 / 0.638 / 0.628%.
  - PM5544 capture: transitions 20.8 / 40.8 / 23.0; spread 0.851 / 2.216 / 1.197%.
  - Note: by this 10-90% metric the guided stage itself widens transitions a little even on Y/C with the true luma (19.4 -> 25.0), and on the noisy PM5544 capture it raises the colour spread over no guide (0.85 -> 1.20). That is the stage, not this change; the change makes composite behave like Y/C.
- Test: `scripts/test-secam-composite-luma --fixtures test-data/secam` builds a composite from the etienne pair and requires the self-guided colour within 1% of the Y/C guided colour: 0.542% now, 2.450% on the build before the change (fails).
- Help text and README updated for `--secam-luma-guide`.
- PNGs: `*_luma_guide_{noguide,rawguide,ownguide}.png` in the `M:\` A-B folder.

## Status

- tbc-tools: branch `fix/secam-composite-luma` on the Decode PC (`~/tbc-tools-progressive`) = origin/main ffbec47 + d745b3f (luma roll-off) + 2a523b2 (own-luma guide), both `[skip ci]`; ctest 51/51 on each. Not pushed.
- Tape Decode Rust: branch `feat/input-format-from-extension` = master 4f967ef + 4de56ec `[skip ci]`; on the Decode PC (`~/tape-decode-rust-inputfmt`) and fetched into the Windows repo as a branch. Not pushed.
- Waiting on the user: look at the luma before/after and guide PNGs / a real export; go-ahead to push either repo.
- No 288p or new SECAM hardware samples yet (user is making them).
