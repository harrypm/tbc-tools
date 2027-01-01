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

### 2026-12-31 (4)

> on the B/w images there is something wrong with that signal frame decoding wise luma is patchy

> Yeah it is not uniform and there is shifting of the image

- Read as: the PM5544 decode in the PNGs has uneven luma and horizontally displaced lines; find out why and fix it.
- Both faults are in the luma TBC from Tape Decode Rust, before tbc-tools (`patchy.py`, `patchy2.py`: raw TBC fields as grey PNGs and level statistics).
- Patchy luma: the capture is AC-coupled and its DC level drifts down each field with the picture content. Back porch within one field: PM5544 28 IRE peak to peak (sd 5.9), EBU 20 IRE (sd 3.6). My decodes were made without `--clamp-agc` (per-line clamp to the back porch, exists already, opt-in; launcher checkbox "Clamp + AGC"). With it: drift sd 0.35 IRE (PM5544), 0.33 (EBU). The ADC does not clip the sync tips (sync depth uniform after the clamp); the -43.5 IRE floor in the unclamped TBC is the u16 output floor.
- Shifting (`gridshift.py`, `gridrows.py`: centre of the PM5544 vertical grid lines per row, low-passed below the colour block): row shift sd 0.52 samples, up to +2.57; left and right grid lines move together (correlation 0.99), so whole rows are displaced. Only first-field rows, in blocks (48-100, 228-240, 268-296), where the DC level is lowest. `--clamp-agc` does not change it (it runs after the timing is set); nor do `--disable-right-hsync`, `--disable-burst-hsync`, `--ire0-adjust backporch`; `--skip-hsync-refine` and `--right-hand-hsync` are worse.
- Cause, from temporary debug output in `refine_linelocs_hsync` (`crates/tape-decode/src/decode/field.rs`; `dbg_hsync.py`, `dbg_read.py`, reverted): the refinement crosses each pulse at the field's threshold (-21.4 IRE), then at the line's own porch/sync midpoint, and accepts the second only within 0.5 us (20 samples at 40 MSPS) of the first. The field's levels come from the vertical sync area, 10-20 IRE above these lines; with the line's porch at -20 IRE the threshold cuts the pulse at its top and the two crossings are 21-41 samples apart. The line is marked bad and keeps the pulse detector's start (1-5 input samples off). The second field escaped by luck (19.6 samples at worst).
- Fix (commit c3e731d on `feat/input-format-from-extension`): `line_start_at_own_levels` - for a baseband profile, a line marked bad is tried again at its own levels (porch and sync tip read behind the detected start, midpoint crossing, levels read again behind the crossing); used only if the pulse depth is within 40% of the field's and the crossing within 1 us of the detected start. Accepted lines and FM profiles untouched. 2 unit tests.
- Results (`build_own_levels.sh`, `blockshift.py`, `regress_own_levels.sh`):
  - PM5544: row shift sd 0.522 -> 0.021 samples, worst +2.57 -> +0.04; syncConf 49.9 -> 100.
  - EBU: grey staircase rows 264-290 shift sd 1.273 -> 0.017 (first rows were 2.8 samples left); bars rows 90-220 0.035 both.
  - Byte-identical old/new: NES 240p capture (597 fields), synthetic interlaced NTSC (174), PAL (142), SECAM (142).
  - `cargo test --workspace`: 58 + 21 passed.
- PNGs in the `M:\` A-B folder: `pm5544_1_before`, `pm5544_2_clamp_agc`, `pm5544_3_clamp_agc_and_line_fix` (+ `_left_4x` crops), same three for `ebu`.
- Open: `--clamp-agc` is still opt-in; the 7 "Unable to determine start of field" warnings at the start of the PM5544 capture remain.

### 2026-12-31 (5)

> That is vastly better, make --clamp-agc logic stock

- Confirmation of the line fix + clamp pictures. Restore point: `AI Notebook\restore-points\tape-decode-rust-cvbs-line-fix-2026-12-31-0b53a6c.{zip,md}` (`git archive` of 0b53a6c, 35 MB).
- Read as: the per-line clamp on by default for CVBS profiles.
- Change (commit 8a20b7a): `spec.rs` builds the clamp for every baseband profile unless `--no-clamp-agc` (new) or `--no-auto-sync` (levels as recorded; unclamped as before). `--clamp-agc` still accepted. `--agc-gain-factor` / `--agc-set-gain` no longer require `--clamp-agc`. New request field `no_clamp_agc` (`#[serde(default)]`).
- Launcher: "Clamp + AGC" starts ticked; unticked passes `--no-clamp-agc`, or `--no-auto-sync` when Fixed levels is ticked. Fixed levels stays disabled while the clamp is ticked (as before).
- README: CLI help block, the CVBS form paragraph, the clamp paragraph.
- `verify_clamp_default.sh` on the PM5544 capture, new binary against the one before: default == old `--clamp-agc`; `--clamp-agc` == same; `--no-clamp-agc` == old default; `--no-auto-sync` == old `--no-auto-sync`; `--agc-gain-factor 1.15` (with or without `--clamp-agc`) == old `--clamp-agc --agc-gain-factor 1.15`; all byte-identical. Refused: `--no-clamp-agc` with `--clamp-agc` or a gain option, `--no-auto-sync` with either, and the clamp options on PAL_VHS.
- Default decode before -> after, back porch drift down the field: PM5544 sd 5.94 -> 0.32 IRE (p-p 27.9 -> 4.1); EBU 3.52 -> 0.33 (20.4 -> 2.0); NES 240p blanking behind the burst 0.60 -> 0.27, picture within 2.3 IRE; synthetic NTSC/PAL/SECAM and PAL 288p within 0.11 IRE.
- `cargo test --workspace` 58 + 21 passed. `scripts/dev/check_launcher_layout.py` (offscreen, `/usr/bin/python3`, binary on PATH): 31 OK, 0 FAIL, including the two new checks (ticked by default; unticked command).
- Not yet seen by the user: the launcher with the box ticked by default.

## Status

### 2026-12-31 (6)

> This is good commit and push

- Pushed, both fast-forward, every commit `[skip ci]`, no GitHub workflow run started (checked with `gh run list`):
  - tape-decode-rust-gui `master` 4f967ef -> d0112a9 (4de56ec input format, c3e731d line start at own levels, 8a20b7a clamp by default, three prompt-log commits).
  - tbc-tools `main` ffbec470 -> 5338460b (d745b3f luma roll-off, 2a523b2 own-luma guide, prompt log).
- Restore points in `AI Notebook\restore-points`: `tape-decode-rust-cvbs-clamp-default-2026-12-31-d0112a9.{zip,md}`, `tbc-tools-secam-composite-luma-2026-12-31-5338460b.{zip,md}` (changed parts only; full tree is 233 MB).
- Work branches left in place: `feat/input-format-from-extension` (Windows repo and Decode PC worktree `~/tape-decode-rust-inputfmt`), `fix/secam-composite-luma` (Windows repo and `~/tbc-tools-progressive`).
- Still for the user to look at: the launcher with "Clamp + AGC" ticked by default; an NES 240p export from a tbc-tools build; the launcher's 240p/288p Speed choices; tbc-analyse on progressive input.
- Not looked into: the 7 "Unable to determine start of field" warnings at the start of the PM5544 capture.
- No 288p or new SECAM hardware samples yet (user is making them).
### 2026-12-31 (7)

> make a build and open some tests on here

- Builds on the Decode PC from the pushed commits, trees clean: tape-decode d0112a9 (`~/tape-decode-rust-inputfmt`, `cargo build --release`), tbc-tools 5338460 (`~/tbc-tools-progressive`, `ninja -C build`).
- `stock_tests.sh`: decodes with stock options only (`cvbs-decode --profile <P> <file>`; format and rate taken from the file): PM5544 SECAM 497 fields, EBU SECAM 498, NES 240p NTSC 597. `tbc-video-export` defaults, 100 frames: SECAM 928x576 FFV1 4:2:2 10-bit 25 fps; NES native 760x244 and `--line-double` 760x488, progressive 59.94 fps, 200 pictures. All exit 0.
- Files (125 MB): `M:\Decode\240p-288p Samples\Stock build tests 2026-12-31 (tape-decode d0112a9, tbc-tools 5338460)\` - four MKVs, three stills, logs. Folder and three videos opened on the Windows PC (Explorer + MPC-HC).
- Windows launcher build not made: `build_windows_decode.yml` runs on `windows-2022` = the windows-pc runner on this workstation (L:\forgejo-runner), which needs the user's yes first (rule of 2026-12-15). The Forgejo mirror had not yet synced the new commits (master still 4f967ef).

### 2026-12-31 (8)

> Sea cam looks good and there's only a fair bit of comb filter artifacting on the green and the red and yellow to cyan transitions. 240p NES looks okay. But room for improvement, especially for framing for export. On PM5544 the only issue is the halo or ghosting artifacts on the lines.

#### What the two SECAM artifacts are (measured, `pattern.py`, `pattern2d.py`, `luma_h.py` in `/tmp/cvbs_progressive/secam_real/`)

- Both are in the luma (Y), not in the colour planes. U and V inside the bars have nothing above 3 MHz.
- Dots along the colour-bar edges: Y carries 0.8-1.5 % of black-white at 0.156-0.172 cycles per sample (2.8-3.0 MHz), alternating with the line sequence: the sidebands a colour edge throws below the 3.5 MHz stop edge of the luma low-pass. Inside the bars Y has only 0.09-0.13 %.
- Haloes beside the PM5544 grid lines: ringing of the 2.90-3.50 MHz roll-off itself (overshoot 1.73 % against carrier-free luma).

#### Fix: tbc-tools branch `feat/secam-luma-carrier-subtract` (Decode PC worktree `~/tbc-tools-progressive`, from main 5338460)

- `SecamDecoder::separateLuma` (new) replaces the per-row low-pass when the FM carrier is clean:
  - steady carrier: envelope and phase smoothed, the estimate sent back through the anti-bell and subtracted from the composite under a 4.6-5.8 MHz low-pass (edges no longer ring);
  - colour transition (frequency slew 3-9 kHz per sample, or the envelope broken), reaching 70 samples either side: low-pass 2.20-3.50 MHz instead of 2.90-3.50;
  - "clean" = bell-filtered envelope spread (p90 - p10) / median over the middle of the picture: 0.04 (PM5544), 0.08 (EBU) -> used in full; 0.53 on the etienne VHS composite -> not used, output as before. Full below 0.15, off above 0.35, and off when the median is under 3 % of black-white or the narrow-band fallback is active.
- Prototype first in Python (`luma_h.py`: low-pass sweeps, subtraction, hybrids; `luma_gate.py` for the gate), then C++; the decoder's output reproduces the prototype's figures.
- Error against carrier-free luma, % of black-white, main 5338460 -> branch (`luma_dec.py`, 16 fields):

  | region | within 7 samples of an edge | 8-45 samples | overshoot |
  |---|---|---|---|
  | PM5544 grid lines | 1.33 -> 0.88 | 1.10 -> 1.08 | 1.73 -> 0.81 |
  | PM5544 colour bars | 1.05 -> 0.57 | 0.26 -> 0.13 | 0.16 -> 0.24 |
  | PM5544 grey staircase | 0.18 -> 0.13 | 0.12 -> 0.12 | 0.27 -> 0.11 |
  | PM5544 gratings | 4.41 -> 4.41 | - | 0.45 -> 0.04 |
  | EBU bars | 1.99 -> 1.45 | 0.44 -> 0.24 | 1.25 -> 1.09 |
  | EBU grey staircase | 0.68 -> 0.66 | 0.16 -> 0.14 | 0.60 -> 0.59 |

- Costs: PM5544 colour-bar overshoot 0.16 -> 0.24 %; flat-area error EBU 0.049 -> 0.052 %. Decode time on the PM5544 capture: 1 thread 56 -> 82 ms per field, 8 threads 100 frames 2.2 -> 3.1 s wall (45 -> 32 fps), memory +5 to +20 %.
- Dead ends kept out: subtraction alone is worse at colour edges (EBU 1.99 -> 2.2-3.2); a plain narrower low-pass is better on bars but worse on the grid lines (1.33 -> 1.91) and loses the 2.8 MHz grating (4.42 -> 6.51).
- Slew thresholds lowered from 4/16 to 3/9 kHz per sample after the new test showed a slow colour step half subtracted (0.16 % -> 0.05 %); real captures unchanged by it.
- `scripts/test-secam-composite-luma` (ctest `chroma-secam-composite-luma`): new clean-carrier case, a synthetic composite (constant-amplitude FM through the exact anti-bell, rest carriers and a colour step, on thin white lines and steps). main 5338460: ringing beside luma edges 0.41 %, overshoot 1.55 % (fails the new limits 0.30 / 1.0); branch: 0.21 %, 0.58 %, colour step 0.05 %, flat 0.04 %.
- Timing mistake caught on the way: `nix develop . -c` on a modified tree adds about 5 s per call; timings taken with both binaries inside one shell.
- ctest must be run serially: the tests share `build/testout/`, `ctest -j` makes them overwrite each other (3 unrelated failures, then an ffmpeg waiting on an overwrite prompt). Not related to this change.
- A/B files (from the same TBCs, old = main 5338460, new = branch): `M:\Decode\240p-288p Samples\SECAM composite luma A-B 2026-12-31 (tbc-tools 5338460 vs carrier-subtract branch)\` - `*_old_above_new_4x.png` crops, full stills, `secam_pm5544_new_luma.mkv`, `secam_ebu_new_luma.mkv` (the old videos are in the stock-build folder).
- Left: a faint remainder of the dots on the yellow-cyan edge (EBU, hacktv source). Removing it fully needs the colour edge's sidebands re-synthesised from the decoded colour, not done.

#### NES 240p framing (measured, nothing changed yet)

- TBC 910x263, active 134-894. Picture = field rows 20-259 (240 lines), 683 samples wide (256 pixels), black borders about 40 left / 36 right inside the 760-wide frame.
- The export's 244 rows are rows 20-263: 4 rows below the picture. Row 261 holds the stray fragment (about 76 IRE over the last quarter of the line).
- The fragment is in the capture, not made by the decoder: `nes_raw_lines.py` on the raw FLAC samples shows it on the line four before vertical sync in every field. It is also in every earlier decode (builds cb3659e and 4f967ef).
- Levels: the NES has no setup; its black sits at blanking, which the NTSC TBC metadata puts 7.5 IRE below black (`black16bIre` 18048, `blanking16bIre` 15360). Not changed.
- Framing wanted by the user not yet known: asked.

#### State after (8)

- tbc-tools branch `feat/secam-luma-carrier-subtract` on the Decode PC = main 5338460 + 78a3eb9 (carrier subtraction, test) + a400353 (prompt log), both `[skip ci]`. ctest 51/51 run serially; etienne composite output bit-identical to main (md5), U and V bit-identical on both CVBS captures. Not pushed: waiting for the user's look at the A/B and a go-ahead.
- A/B folder and the two main comparison PNGs opened on the Windows PC.

### 2026-12-31 (9)

> Good direction continue

Read as: carry on with the same work. Not read as a go-ahead to push, a choice of NES framing, or a yes to the Windows build.

#### SECAM: the remaining dots at colour edges (tbc-tools commit 7bbf6dc on `feat/secam-luma-carrier-subtract`)

- Measured first (`pattern2d.py`, Y at the EBU bar edges, the part that varies by row): main 0.83-1.48 % -> 78a3eb9 0.45-0.98 %. Still there, so worth a second step.
- Line-pair cancellation: the subcarrier restarts each line at 0 or 180 degrees (two lines one way, the third the other), so lines two apart in the field with the same colour carry the same carrier, same or opposite sign; the mean of an opposite pair has no carrier or sidebands. Used only at the core of a colour transition (20 samples), only on the band of the narrow low-pass above 1-2 MHz, only where the two carriers correlate below -0.90 and the low-frequency luma agrees within 2-5 %.
- Prototype `luma_comb.py`, then C++ (`separateLuma` second pass); decoder output matches the prototype.
- Error against carrier-free luma, % of black-white, main -> 78a3eb9 -> 7bbf6dc:
  - EBU bars: within 7 samples 1.99 -> 1.45 -> 0.95; 8-45 samples 0.44 -> 0.24 -> 0.13; overshoot 1.25 -> 1.09 -> 0.76.
  - PM5544 colour bars: 1.05 -> 0.57 -> 0.18; 0.26 -> 0.13 -> 0.10.
  - PM5544 grid lines, gratings and both grey staircases: same as 78a3eb9.
  - Dots at the EBU bar edges: 0.83-1.48 -> 0.45-0.98 -> 0.12-0.28 %.
- U and V bit-identical; etienne composite bit-identical to main (md5). Stills checked at the top/bottom edges of the bars (where neighbouring lines differ): no ghosting seen.
- Cost on the PM5544 capture: one thread 56 -> 82 -> 94 ms per field; 100 frames on 8 threads 2.3 -> 3.2 -> 3.5 s.
- Test: the synthetic carrier follows the line phase sequence and has a sharp colour step; error there main 0.34 %, 78a3eb9 0.22 %, 7bbf6dc 0.05 % (limit 0.12). ctest 51/51 (serial).
- Not verified: natural pictures (no clean-carrier SECAM capture of one yet). The risk there is a half-strength copy of luma detail from the line two away, limited to 20 samples around strong colour edges whose neighbour line has the same colour and similar low-frequency luma.
- A/B files refreshed in `M:\Decode\240p-288p Samples\SECAM composite luma A-B 2026-12-31 (tbc-tools 5338460 vs carrier-subtract branch)\` (new = 7bbf6dc; two more crops at the bars' top/bottom edges).

#### NES 240p framing candidates (no code change; tbc-video-export options on the stock decode)

- The console sends a one-pixel pulse just before its left border; it lands on the first 2 samples of the exported frame (TBC x 133-135, active start 134) as a thin grey line down the left edge.
- `nes_framing.sh`, 100 frames each, all exit 0, in `M:\Decode\240p-288p Samples\NES 240p export framing candidates 2026-12-31 (tape-decode d0112a9)\`:
  - A `A_now_760x244`: as now.
  - B `B_240_lines` (`--ffrl 40 --lfrl 520`): 760x240, the 4 lines below the picture and the stray fragment gone (checked in the crop).
  - C `C_240_lines_nes_frame` (B + `--append-video-filter "crop=752:ih:3:0"`): without the pulse line.
  - D `D_picture_only` (B + `crop=684:ih:42:0`): the 256x240 picture alone, 584x480 at display aspect.
  - B and D line-doubled as well.
- Pixel aspect is kept by the crops (81:190 per half-height picture).

#### State after (9)

- tbc-tools branch `feat/secam-luma-carrier-subtract` (Decode PC `~/tbc-tools-progressive`) = main 5338460 + 78a3eb9 + a400353 + 7bbf6dc + 75f830c (prompt log), all `[skip ci]`, tree clean. Not pushed.
- Opened on the Windows PC: the EBU yellow-cyan-green crop (old above new), the NES candidates folder, stills B and D.
- Waiting on the user: look at the SECAM A/B (push or not), which NES framing should be the default, the Windows launcher build.

### 2026-12-31 (10)

> I would say this is now 90% the way there improvement wise

### 2026-12-31 (11)

> Make an A/B/C collection set after more improvement

### 2026-12-31 (12)

> G:\Shared drives\001 The RF Capture Archives\000 Public\0000 RF Media & CVBS Samples\000 Quadruplex Samples\MISRC V2.5 - use this real sample to test

Read (10) as: look for the remaining 10 %. (11): improve further, then deliver a three-way set. (12): test on the real Quadruplex SECAM captures in that folder.

#### What was left at colour edges (measured on the EBU bars, `chroma_edges.py`)

- Colour made part of a large step at once and crept to the new level over 20-40 samples (V yellow->cyan 10-90 % width 29.8 samples): the bluish band right of yellow->cyan.
- Colour edges 1-3 samples ahead of the luma edges: a thin light sliver at the edge.
- Cause of the first (`dev_profile.py`, decoder dumps via a temporary `SECAM_DUMP` patch): the encoder's LF pre-emphasis triples a colour step and its deviation limiter cuts the top off; the D'R deviation sits at the rail for ~25 samples after yellow->cyan.

#### Tried and dropped

- `--secam-luma-guide` (the existing guided filter) as a default: removes the sliver, leaves the band, puts false colour into the PM5544 gratings. rx 32/48 sharpen more but shrink the steps and undershoot.
- `--secam-auto`: worse on these clean captures (blue->black U overshoot 47 %).
- Putting the cut-off overshoot back on the deviation (`limiter2.py`): the backward extrapolation overshoots on steps that were hardly cut.
- Tail fit of the de-emphasised colour with the theoretical time constant (`limiter_proto.py`, `limiter3.py`): right on PM5544, overshoots 5-13 % on the hacktv EBU bars, whose decay is slower than BT.470's 11 samples.

#### What went in: tbc-tools ccb54a3 (branch `feat/secam-luma-carrier-subtract`, `[skip ci]`, not pushed)

- `restoreColourSteps` (reference `limiter5.py`; C++ equal to it to 3e-14): per large step of the deviation, fit level + overshoot * exp(-t/tau) to its decay (tau the best of 8-24 samples), raise the de-emphasised colour to that level from the end of the rise while it is short of it. Never past the level, never more than 3/4 of the step; weights for step size, sharpness, fit residual, overshoot.
- Colour delay 140 ns (cubic interpolation) on a composite input with a clean carrier.
- Both scale with the carrier trust of the luma separation. Options `--secam-step-restore <0..1>`, `--secam-colour-delay <ns>` (given by name, the delay applies to any input).
- Results, 7bbf6dc -> ccb54a3:
  - EBU bars, colour distance from the settled level 6-75 samples after a large step: mean 5.6 % -> 2.5 % of the step; yellow->cyan D'R 15.6 -> 4.0 %.
  - 10-90 % widths (samples): V yellow-cyan 29.8 -> 15.2, V green-magenta 19.9 -> 8.6, U white-yellow 21.9 -> 10.1.
  - Colour against luma at the 50 % points (samples): EBU U -1.25 -> +0.67, V -0.89 -> +0.51; PM5544 about -3.0 -> U -0.8, V -1.2.
  - Y bit-identical to 7bbf6dc; both options at 0: U/V bit-identical too. Etienne composite fixture: md5 identical to main.
  - Cost: one thread 20 frames 4.05 -> 4.4 s; 8 threads 100 frames 3.5 -> 3.75 s.
- Test: `scripts/test-secam-composite-luma` has rows with a pre-emphasised, limited colour step; colour 10-70 samples after it 14.1 % (7bbf6dc) -> 1.1 % of the step (limit 4). ctest 51/51 serial on the build before the last small edit (explicit delay applies to any input), 11/11 `secam|chroma` after it; defaults verified unchanged by that edit (cmp).

#### The real sample (12)

- Folder holds three Quadruplex SECAM RF captures (MISRC, 40 MHz 16-bit FLAC: 1972RM 3.09 GB, 1986F3 1.97 GB, colorbars 5.93 GB) and `..._1972RM-p1-..._SECAM_composite-reference.mkv` (454 MB). The colorbars capture was already on the Decode PC (`~/Desktop/SECAM/`).
- Disk: nothing saved on this PC. First 480 MB (15 s) of the 1972RM FLAC streamed `ffmpeg -c copy -fs 480000000 -f flac - | ssh ... cat >` to `/tmp/cvbs_progressive/quad/1972RM_head.flac`. Google Drive's cache on C: is the only local write; C: free 21.8 GB before, 22.4 GB after.
- Decode: `tape-decode decode --profile SECAM_QUADRUPLEX --input-format flac --frequency 40MHz --luma-out 1972RM.tbc --metadata-out 1972RM.tbc.json` -> 679 fields in 54 s, one composite TBC (without `--metadata-out` no JSON is written).
- Decoder on it: `SECAMINPUT combined=1`, `SECAMLUMA trust=0.05 envelopeSpread=0.340`. So none of the clean-carrier work switches on: ccb54a3 against main Y 0.037 %, U 0.063 %, V 0.066 % RMS.
- Forced on (temporary `SECAM_FORCE_TRUST=1` build): Y changes 0.5 % RMS and a fine mesh of carrier residue appears over the picture. Worse. The gate is right for this tape.
- Colour parts alone (temporary `SECAM_FORCE_CHROMA=1`): step restore changes almost nothing (U/V 0.02 % RMS); natural picture and tape noise rarely pass its checks.
- Colour timing on picture content (`chroma_lag.py`, cross-correlation of |dY/dx| with |dU/dx|, |dV/dx|; reads about 1-1.5 samples more negative than the 50 % method on the bars): Quad 1972 U -7.2, V -6.0 samples; with `--secam-colour-delay 300` U -1.9, V -0.7. By eye the yellow flag's colour sits better on the flag at 300 ns. Not made a default: one tape, one method.

#### A/B/C set

- `abc_set.sh` -> `M:\Decode\240p-288p Samples\SECAM A-B-C set 2026-12-31 (A main 5338460, B 7bbf6dc, C ccb54a3)\` (31 files, 572 MB, README.txt inside): EBU and PM5544 as A/B/C (videos, full stills, 9 three-way crops); the Quadruplex sample as A, C and C with a 300 ns colour delay (videos, stills, 3 crops).

#### State after (12)

- tbc-tools branch `feat/secam-luma-carrier-subtract` (Decode PC `~/tbc-tools-progressive`) = main 5338460 + 78a3eb9 + a400353 + 7bbf6dc + 75f830c + ccb54a3 (+ this log), all `[skip ci]`, not pushed.
- On the Decode PC for more tests: `/tmp/cvbs_progressive/quad/` (1972RM head FLAC, TBC, JSON), binaries `/tmp/cvbs_progressive/tbc-chroma-decoder.{old,new,c}`.
- Open: push or not; the full-length 1972RM / 1986F3 samples (2-3 GB each through the Drive cache on C:, needs a yes); a colour delay for tape; a carrier-trust measure that does not read picture detail as a bad carrier; NES framing default; Windows build.
- Repo copy of this log committed as 9693760 (`[skip ci]`, not pushed). Opened on the Windows PC: the set's folder, `ebu_yellow_cyan_green_A_B_C.png`, `pm5544_colour_bars_A_B_C.png`, `quad1972_right_flag_A_C_Cdelay300.png`. Waiting on the user's eyes.

### 2026-12-31 (13)

> bars look prefect but there is color shift issues with the real world sample

### 2026-12-31 (14)

> there is a ref capture

Read as: the test patterns are accepted (not yet "push it"); on the 1972 Quadruplex sample the colour is displaced, and `..._1972RM-p1-..._SECAM_composite-reference.mkv` in the sample folder is the target.

#### Reference capture

- ffprobe: h264 High, 720x576, yuv420p, 50p (bob-deinterlaced), SAR 59:54, chroma_location left, 152 s. 16 frames from 4 s extracted (10 MB y4m, temp folder), on the Decode PC resampled to our sample rate (946 wide, `in_h_chr_pos=0`) as `quad/ref_444.y4m`. Its chroma siting leaves about +-0.7 sample of doubt.
- Registration (`ref_shift.py`, `ref_compare.py`): ours = the reference moved 20 samples left, 1 line up, luma correlation 0.99.
- Levels (`ref_compare.py`, 16x16 blocks): ours Y = 0.83 x reference + 4 %, U = 1.10 x, V = 1.00 x, hue of the most saturated blocks +3.6 deg, neutral blocks within 0.8 %. The capture device's settings are unknown, so not treated as our fault. On the Quadruplex 75 % bars our U and V steps are within 1-3 % of nominal.

#### Colour position, measured four ways (they do not agree, which is the finding)

- Whole-plane cross-correlation (`ref_shift.py`) and a least-squares kernel (`ref_kernel.py`): our colour, undelayed, sits 0.7-1.3 samples later than the reference's against the luma.
- Centre of an object's colour against the centre of its brightness (`obj_centroid.py`): yellow flag ours -3.2, reference -2.0; red flag -3.0 / -2.6.
- 50 % crossing of the colour against the luma's at every luma edge of 12 % or more (`pic_edges.py`), medians, samples, - = early:

  | | U rising | U falling | V rising | V falling |
  |---|---|---|---|---|
  | reference capture | -1.9 | -0.7 | -3.1 | +0.6 |
  | ours, no delay | -6.5 | -0.8 | -3.6 | +2.0 |
  | ours, 140 ns | -5.0 | -0.3 | -2.1 | +2.6 |
  | ours, 300 ns | -2.5 | -0.2 | -0.7 | +2.9 |

- By eye (`quad1972_yellow_flag_REF_A_D_D300.png`): the reference is clean on both sides of the flag; ours has a green fringe left and a red one right; a delay moves one into the other.
- So it is not a shift. Our colour starts early at dark-to-bright edges and ends late at bright-to-dark ones.
- Decoder dump at the flag's left edge (`flag_dev.py`, temporary `SECAM_DUMP` build): the D'B lines' deviation steps about 6 samples before the luma edge, with the pre-emphasis overshoot peaking at the edge; D'R (a small step there) is on the edge.
- Ruled out: Tape Decode's video low-pass (profile files with 5.2 / 6.2 / 7.0 MHz: same medians); bell filter tuning (rest carriers 4257.5 / 4413.8 kHz, 7.5 kHz above nominal).
- Also seen, not followed up: row colour moves in time 3x more than in the reference (U 0.44 % against 0.13 %, `row_flicker.py`); our colour sits 1 frame line higher than the reference's (a hardware delay line shifts it down).

#### Quadruplex colour bars (decode-test-data `secam_quadruplex_etienne_colorbars_50f.flac`, SECAM_QUADRUPLEX)

- Carrier trust 0. Colour against luma at the bar edges (`auto_edges.py`): U -3.33, V -3.94 samples; with 140 ns -0.84 / -1.47. Same lead as the clean PM5544 capture.

#### What went in: tbc-tools a57eeaa (`[skip ci]`, not pushed)

- The 140 ns colour delay now applies to every composite input, not only clean carriers; separate luma/chroma TBCs only when the option is given. Clean captures bit-identical to ccb54a3; quad 1972 luma identical.
- `scripts/test-secam-composite-luma`: guide check runs both decodes with `--secam-colour-delay 0`.
- ctest 51/51 serial.

#### Set

- Added to `M:\Decode\240p-288p Samples\SECAM A-B-C set 2026-12-31 (...)\`: `quad1972_D.mkv`, `quad1972_D_full.png`, `quad1972_reference_capture_full.png`, four `*_REF_A_D_D300.png` crops (reference, A, D, D + 300 ns), README section. 38 files, 706 MB.

#### State after (14)

- Branch `feat/secam-luma-carrier-subtract` = ... + ccb54a3 + 9693760 + a57eeaa (+ this log), not pushed.
- Open: cause of the early/late colour edges on the 1972 tape. Next candidates: the RF stage of Tape Decode's Quadruplex profile (de-emphasis, RF equalisation: chroma delay that depends on the luma level), the decoder's handling of a noisy carrier (click concealment, row filters), a second tape (1986F3) to see whether it is this recording.
- Binaries on the Decode PC: `/tmp/cvbs_progressive/tbc-chroma-decoder.{old,new,ccb54a3,d}`; `quad/` has the dumps, profile variants and scripts.

### 2026-12-31 (15)

> C looks very accurate on the bars
>
> 1, the red fringing looks reduced
>
> 2 yes
>
> 3 lets tab that

Read as: C confirmed on the bars (restore point made); the red fringe looks smaller to the user in the delayed versions; yes to pulling the 1986 clip through the Drive cache; push / NES framing / Windows build are tabled, not to be asked again until the user brings them up.

#### Restore point

- `AI Notebook\restore-points\tbc-tools-secam-colour-steps-2026-12-31-ccb54a3-a57eeaa.zip` + `.md`: git bundle of the unpushed branch and the changed parts. Confirmed state = ccb54a3.

#### 1986F3 clip

- 1,969 MB streamed with `quad\send_1986.cmd` (ffmpeg `-c copy` piped over ssh) to `/tmp/cvbs_progressive/quad/1986F3.flac`. C: free 22.3 GB before, 21.0 GB after (Drive cache).
- Decode: SECAM_QUADRUPLEX, 2655 fields in 200 s. Content: bars with grey staircase (frames ~50-150), countdown on black (200-500), "Coups de Soleil" graphics (600-1100), FR3 idents (1200+).
- Carrier trust moves with the picture: 0.23-0.26 on the bars, 1.00 on the black countdown frames (spread 0.12-0.15), 0.2-0.5 on graphics. 1972 clip: 0.01 / 0.05 / 0.15 / 0.27 at frames 20 / 100 / 200 / 300. Clean captures: spread 0.084-0.089 (EBU), 0.036-0.040 (PM5544).
- Bars, colour against luma (`auto_edges.py`, rows 60-330): main U +0.61, V +0.90; a57eeaa (140 ns) +3.09 / +3.35. So a57eeaa made this tape worse.
- Graphics frame 1100 (`pic_edges.py`, FRAMES=1), main: U rising -3.3, falling +0.3; V rising -5.2, falling -0.5.
- Clean PM5544 the same way: U -3.2 / -3.4, V -3.5 / -3.0 (no gap between rising and falling). So the gap is a tape matter.

#### Tape Decode profile variants on the 1972 head (`--profile-file`, `pic_edges.py`)

- `video_lpf_freq` 5.2 -> 6.2 / 7.0 MHz: no change. `video_eq`: only used with `--sharpness`, not active. `video_bpf` low 1.5 -> 0.5 MHz: no change. RF band wider (18 MHz, `video_lpf_extra` 19 MHz): all four medians +0.2-0.3. Wider + `boost_bpf` 10.5-15 MHz x2: all four +0.6-0.9. Narrower (10.5 MHz order 3): -0.1 to -0.5. The rising/falling gap stays 4-5.7 samples in every variant.
- Chroma blurred to the reference's softness (`blur_chroma.py`: gaussian, box, one-sided RC): a causal RC of 6 samples plus 2 samples advance brings V to the reference (-3.2 / +0.6) and overshoots on U; the medians are too noisy to tune a filter with.

#### What went in: tbc-tools e6a24c9 (`[skip ci]`, not pushed)

- A TBC whose metadata names a tape format (any `tapeFormat` but CVBS / LaserDisc) gets trust 0: no clean-carrier luma, no step restoration, no default delay. The delay follows the trust again (as in ccb54a3); `--secam-colour-delay` given by name still applies to anything. Takes back a57eeaa's tape delay.
- Checked: EBU and PM5544 bit-identical to ccb54a3; 1972, 1986 (three segments) and the Quadruplex bars bit-identical to main 5338460; ctest 51/51 serial.

#### Set

- Added `quad1986_*` (full clip mkv 110 MB, three stills, three as-decoded / 140 ns crops) and a README correction about D.

#### State after (15)

- Branch `feat/secam-luma-carrier-subtract` = ... + a57eeaa + bb72e3b + e6a24c9 (+ this log), not pushed. Push, NES framing, Windows build: tabled by the user.
- Open: on tape the colour crosses 50 % some 4-5 samples earlier at dark-to-bright edges than at bright-to-dark ones, on both tapes, not on clean captures, less in the hardware capture. Not the video low-pass, RF band-pass or RF boost of the profile, not the bell tuning. Not yet looked at: the FM demodulator and de-emphasis of the Quadruplex path (limiter, differential gain), the chroma decoder on a carrier whose amplitude follows the luma, and whether Tape Decode's TBC itself shows the gap with an independent demodulator.
- On the Decode PC: `/tmp/cvbs_progressive/quad/` has both RF clips, TBCs, the reference frames, profile variants and all scripts; binaries `tbc-chroma-decoder.{old,new,ccb54a3,d,e}` (e = e6a24c9).

### 2026-12-31 (16)

> do a check pass

#### Checked

- Decode PC `~/tbc-tools-progressive`: branch `feat/secam-luma-carrier-subtract`, worktree clean, nothing on any remote (origin = GitHub, head not contained in a remote branch), no `SECAM_DUMP` / `SECAM_FORCE` hooks in committed source, `git diff --check` clean, build binary = the tested one.
- Set folder on M: 45 files, none empty; README read through (D marked as withdrawn).
- Restore-point zip: bundle + changed parts present.
- `tbc-video-export --dry-run`: the decoder gets `--input-json <tbc>.json`, so the tape rule sees the same `tapeFormat` in normal use. Tape Decode writes `tapeFormat` CVBS for `SECAM_CVBS`, QUADRUPLEX for `SECAM_QUADRUPLEX`.

#### Found and fixed (tbc-tools, next commit, `[skip ci]`, not pushed)

- The colour delay followed the per-field carrier trust: on a direct capture between clean and noisy it would have moved the colour by a varying part of 2.5 samples field to field. Now all or nothing: direct composite capture yes, tape and separate luma/chroma TBCs no, option given yes.
- No test covered the tape rule. `scripts/test-secam-composite-luma` now decodes its clean-carrier TBC a second time labelled QUADRUPLEX and requires the colour step to stay unrestored (14.11 %, limit 10).
- Verified after both: EBU / PM5544 bit-identical to ccb54a3; 1972, 1986 (three segments), Quadruplex bars and both Y/C fixtures bit-identical to main; ctest 51/51 serial.

#### Found, not changed

- In `.db` metadata `tapeFormat` is read from the capture-notes column. A direct capture whose notes hold other text would be taken for tape (existing `isTapeSource()` has the same convention).
- A CVBS capture from a decoder that writes no `tapeFormat` is measured as before; one that writes a tape name for a direct capture would be left alone. Only Tape Decode Rust's output was checked.
- Earlier statement to correct: the full ctest after ccb54a3's last edit was 11/11 `secam|chroma` only; full 51/51 runs since: a57eeaa, e6a24c9 and this commit.
- Left on the Decode PC in `/tmp/cvbs_progressive/quad/`: both RF clips (0.5 + 2.1 GB), TBCs (0.5 + 1.9 GB), reference frames, scripts.

### 2026-12-31 (17)

> commit push current work and continue

#### Push

- tbc-tools `feat/secam-luma-carrier-subtract` pushed to GitHub at 5ceac3f (bundle from the Decode PC fetched into `C:\Users\Harry\tbc-tools` as a branch ref, working tree there untouched, `git push origin`). All commits `[skip ci]`; `gh run list --branch` shows no run for it. Decode PC branch now tracks `origin/feat/secam-luma-carrier-subtract`.
- `origin/main` had moved to 748c62ab (PR #43, dropout correction on Y+C, files under `src/tbc-dropout-correct` and the export wrapper only). The branch is still based on 5338460b; not rebased (hashes are referenced in the set, logs and restore point). The latest `Tests` runs on main (PR #43 merge) show failure; not ours, not looked into.

#### Continue: the tape fringing has a cause

- `edge_avg.py` (edge-triggered average around luma edges): at grey edges, where no colour step belongs, tape decodes show a burst of colour. 1986 countdown digits: U -1.6, V -2.5 % at rising edges for a 35 % luma step; 1972: U -5.3 % (reference capture -2.2 %); clean PM5544: flat within 0.02 %.
- `grey_dev.py` (decoder dump + envelope of the 3.6-5.0 MHz band of the TBC), 1986 countdown: the carrier's envelope jumps to x1.46 (D'B lines) / x1.84 (D'R lines) at rising luma edges, drops to x0.73 / x0.66 at falling ones, and settles about 10-20 % higher on white than on black. The deviation moves 0.2-0.3 D units (50-90 kHz) for some 20 samples, in opposite directions on D'B and D'R lines. PM5544: envelope 1.000 throughout, deviation 0.00.
- `rf_psd.py` on the RF during black frames (1986): FM carrier 7.759 MHz; the colour's lower sidebands (3.352 / 3.503 MHz) at -31 / -32 dB, the upper ones (12.012 / 12.163 MHz) at -41 / -40 dB. The upper sideband is 9 dB down, and the response falls away above 12.5 MHz.
- So: the tape channel is lopsided around the FM carrier, the colour carrier comes out of the demodulator with a gain and phase that depend on the luma level, and every luma edge kicks the colour. Not a timing error.

#### RF high boost (Tape Decode `boost_bpf`, profile files; `--high-boost` sets the multiplier)

- The stock `SECAM_QUADRUPLEX` profile inherits a 9.5-10 MHz band with multiplier 0: no boost, and the band is below the upper sideband.
- 1986 countdown excerpt (4 s cut from the FLAC, `x86.flac`), grey-edge colour excursion (U rising, V rising, U falling, V falling, % of range): stock -3.7 -5.5 +3.3 +4.1; wide band only -3.1 -5.0 +3.3 +3.7; 10.5-15 MHz x2 -1.9 -3.0 +2.6 +3.0; x5 -2.1 -1.7 +2.3 +1.4; x10 -2.3 -1.2 +2.4 -1.7; 10-14 MHz x5 -1.6 -1.2 +1.5 +1.4 (best of ten bands tried); 12-15 x8 worse.
- 10-14 MHz with the stock band limits, x0 / x1 / x2 / x3 / x5:
  - 1986 excerpt, V rising: -5.5 / -4.4 / -3.6 / -3.0 / -1.9. Noise in time Y 0.428 / 0.441 / 0.456 / 0.469 / 0.492 %, U 0.83 -> 1.01 %. Streaks (share of 32-sample runs more than 4 % off the frame median) Y 0.005 / 0.009 / 0.021 / 0.036 / 0.077 %, U 0.15 -> 0.51 %.
  - 1972 head: grey rising U -6.2 / -5.4 / -4.5 / -3.9 / -3.4 (reference -2.9); edge medians U rising -6.5 -> -4.5 (reference -1.9), V falling +2.0 -> +0.6 (reference +0.6). Noise Y 0.980 -> 1.011, U 1.085 -> 1.186. Streaks hardly move (Y 0.74 -> 0.75, U 0.11 -> 0.18).
- A trade: less fringing for more noise and, on the 1986 tape, more streaks. To be judged by eye; comparison set being rendered (`rf_set.sh`).

#### RF boost comparison set

- `rf_set.sh`: 1972 head and the whole 1986 clip decoded with boost x0 / x3 / x5 (10-14 MHz, stock band limits; profile files `profile_n3.json`, `profile_g2n.json`), colour by tbc-tools 704de77.
- Whole-clip 1986 measures: countdown grey edges U/V rising -1.76 / -2.53 (x0), -0.57 / -1.36 (x3), -0.52 / -0.93 (x5); falling +1.57 / +1.86, +0.99 / +1.49, +0.82 / +1.21. Graphics edge medians U rising -3.3 / -2.4 / -2.2, V rising -5.2 / -4.5 / -4.2. Bars colour against luma U +0.61 / +0.22 / +0.19 (spread 1.09 / 0.56 / 0.50). Noise Y 0.433 / 0.476 / 0.500, U 0.824 / 0.947 / 1.004. Chroma streak runs U 0.17 / 0.47 / 0.51 %.
- By eye: 1972 flag, green fringe left and red right shrink with the boost, x5 close to the reference; 1986 countdown digit, the green/magenta edge fringes shrink, one new streak each at x3 and x5.
- Copied to `M:\Decode\240p-288p Samples\SECAM A-B-C set 2026-12-31 (...)\RF boost test (Tape Decode, Quadruplex)\` (19 files, 433 MB + README). Opened: `quad1972_yellow_flag_REF_x0_x3_x5.png`, `quad1986_countdown_digit_x0_x3_x5.png`, `quad1986_text_x0_x3_x5.png`.
- No default changed anywhere. Tape Decode worktree `~/tape-decode-rust-inputfmt` untouched (branch `feat/input-format-from-extension` = d0112a9). `--high-boost <n>` already sets the multiplier, but the stock SECAM_QUADRUPLEX band is 9.5-10 MHz, below the upper sideband; using it for this needs the band moved to 10-14 MHz in the profile.

#### State after (17)

- tbc-tools `feat/secam-luma-carrier-subtract` on GitHub (5ceac3f + this log). Tape decodes as main; clean captures as C.
- Waiting on the user's eyes: boost level for the SECAM_QUADRUPLEX profile (none / x3 / x5 / leave it to `--high-boost`).
- Not done: the same check on PAL/NTSC Quadruplex profiles (they share the base band); a boost shaped to the measured sideband loss instead of the one-pole band; the slow U offset after edges that the boost does not remove (peak 15 samples after the edge).

### 2026-12-31 (18)

> 1

(Option 1 of: move the boost band only / default x3 / leave it.)

- Tape Decode, new branch `feat/secam-quadruplex-boost-band` from d0112a9 in `~/tape-decode-rust-inputfmt` (the worktree now sits on it):
  - 9893b38 `SECAM_QUADRUPLEX: put the RF high-boost band on the upper colour sideband [skip ci]`: `profiles.json`, SECAM_QUADRUPLEX only, `boost_bpf` 10-14 MHz multiplier 0 (5 lines, CRLF kept; a first attempt through Python text mode had turned the whole file to LF and was redone byte-exact). README: paragraph on the fringes and `--high-boost 3`-`5` per tape, launcher Extra arguments.
  - 23c2524 prompt log `prompt_logs/SECAM_QUADRUPLEX_BOOST_BAND_20261231.md`.
- Checks (`td_check.sh`, 1986F3 excerpt): default decode vs d0112a9 binary `.tbc` and `.tbc.json` identical; `--high-boost 3` / `5` `.tbc` identical to the x3 / x5 test-profile decodes (JSON differs only in `tapeFormat`, "custom" for profile files); PAL_QUADRUPLEX identical; no NTSC Quadruplex profile exists. `cargo test --release -p tape-decode-cli` 21 passed.
- Pushed the branch to `harrypm/tape-decode-rust-gui` (not master; fork master stays d0112a9). Its workflows run only on `workflow_dispatch` and `v*` tags; `gh run list` shows no new run.
- Waiting on: the user's own try of `--high-boost 3` / `5` on a Quadruplex SECAM tape (CLI or launcher Extra arguments), and whether to merge the branch into master.

### 2027-01-01 (19)

> Merge current code into master

- Tape Decode: checked the fork's master was still d0112a9, added a merge note to `prompt_logs/SECAM_QUADRUPLEX_BOOST_BAND_20261231.md` (92b4bab, `[skip ci]`), and fast-forwarded `harrypm/tape-decode-rust-gui` master d0112a9 -> 92b4bab (no merge commit; 9893b38 profile + README, 23c2524 and 92b4bab prompt log). Branch pushed to the same commit. `gh run list`: no new run (workflows only on dispatch / `v*` tags).
- Local refs in the Decode PC repo (`~/tape-decode-rust-progressive` worktrees) left alone; `~/tape-decode-rust-inputfmt` stays on `feat/secam-quadruplex-boost-band` = 92b4bab.
- tbc-tools `feat/secam-luma-carrier-subtract` (b64e605) is not merged into tbc-tools main (main moved to 748c62ab); left for the user to decide.
- The user has not yet tried `--high-boost` on their own capture.

### 2027-01-01 (20)

> Fast forward and merge the SECAM bits

- tbc-tools: origin/main = 748c62a (PR #43: dropout correction on Y+C, files under `src/tbc-dropout-correct` and the export wrapper/test); no files shared with the branch. A pure fast-forward was not possible, so: merge commit 222c84d (parents 748c62a, b64e605; `main` first) `Merge branch 'feat/secam-luma-carrier-subtract': SECAM composite decoding [skip ci]`, made in the Decode PC worktree from a detached origin/main, then the branch moved to it.
- Checks on the merged tree: build clean; full serial ctest 51/51 (49 "Test Passed" + 2 help tests that pass by regex, rerun to confirm; `LastTestsFailed.log` naming `chroma-secam-composite-luma` was stale from 12-31 07:49, the test passed in this run); merged `tbc-chroma-decoder` vs the 704de77 binary bit-identical on EBU, PM5544, 1986F3 and 1972RM (6 frames each); `tbc-video-export --dry-run` passes `--input-json <tbc>.json` to the chroma decoder.
- Pushed from the Decode PC: `main` 748c62a -> (this log commit, `[skip ci]`), fast-forward; branch to the same commit. `tests.yml` runs on every push; the tip commit carries `[skip ci]`; other workflows run only on dispatch / tags.
- Windows clone `C:\Users\Harry\tbc-tools` left alone (its checked-out main has another session's uncommitted changes).
