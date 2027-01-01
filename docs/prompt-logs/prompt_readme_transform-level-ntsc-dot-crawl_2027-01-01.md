# Prompt log: BBC Transform 3D decoder tbc-tools

- Started: 2027-01-01 08:12
- Session: ses_d2fb19c7dffdqDlIsv3GdDKd5A (OpenCode, model claude-agent/fable)
- Folder: C:\Users\Harry
- Transcript (exported after every turn): [2027-01-01 BBC Transform 3D decoder tbc-tools - transcript.md](<Session transcripts/2027-01-01 BBC Transform 3D decoder tbc-tools - transcript.md>)
- Last turn finished: not yet

## Input

### 2027-01-01 08:12

> I want to make the BBC Transform 3D decoder we use with tbc-tools "full-spec" to the original as its missing weights, but also fix 2D aswell today and NTSC decoders to eliminate dot crawl this should be doable based off the SECAM CVBS decoder work.

### 2027-01-01 08:29

> use the HackDAC MISRC V2.5 samples for this task both local and on the shared drive if need be

<!-- ai-notebook-log: new prompts are added above this line -->

## Work log

<!-- The agent adds an entry at every major change and when the task finishes: what was done, commands run, results, verified or not. -->

### Reading of the request

- "missing weights" read as: the parts of the original Transform PAL filter that tbc-tools does not have. Not certain this is what is meant; both candidates are being done:
  - the patent's preferred rule (GB2365247 claim 2, pyctools-pal mode `limit`): of each mirror pair of FFT bins, the larger is scaled down to the smaller (a weight per bin, phase kept). tbc-tools only has the alternative rule (claim 5, `thresh`): both bins kept or both zeroed.
  - per-bin values: pyctools-pal has a `2Dthresh` mode with a table; tbc-tools has `--transform-thresholds <file>` but ships no file.
- "fix 2D as well": `transform2d`. "NTSC decoders to eliminate dot crawl": `ntsc1d/2d/3d`.
- Mid-task instruction: use the HackDAC / MISRC V2.5 CVBS samples (local `L:` and the shared drive).

### Sources read

- Jim Easterbrook's page (jim-easterbrook.me.uk/pal), patent GB2365247A (Google Patents), pyctools-pal `transform.py`, `transformcore.pyx`, `decoder.py`, `pal_fft_decoder.py` (GitHub raw). Not used: the ld-decode-tools upstream (project rule).
- What the original has and tbc-tools does not: `limit` mode; a shipped per-bin threshold table (`2Dthresh`, 0.6 for 32x16); Kaiser window with a matched inverse window in his 2D script (the patent also allows the raised cosine that tbc-tools uses); his 2D script's threshold 0.7 (tbc-tools default 0.4, the patent's example); patent variation: zero the bins 25 Hz from the carriers.

### Set-up

- tbc-tools origin/main = 4b20029e. Decode PC: new worktree `~/tbc-tools-transform`, branch `feat/transform-pal-full-spec` from origin/main, own `build/` (`nix develop -c cmake/ninja`, targets tbc-chroma-decoder + tbc-chroma-encoder built). The Windows clone (another session's uncommitted changes) and `~/tbc-tools-progressive` are not touched.
- Work folder on the Decode PC: `/tmp/transform_fullspec/`. Script copies: `C:\Users\Harry\AppData\Local\Temp\opencode\transform-fullspec\`.

### Ground-truth harness (`tfh.py`)

- Known Y/U/V frames -> `tbc-chroma-encoder` -> composite TBC -> `tbc-chroma-decoder` -> error against the frames that went in (RMS, % of the luma range).
- Sources, PAL 928x576 and NTSC 758x486, 24 frames, frames 6-17 measured: 75 % bars over colour patches, luma zone plate (still, moving), and three natural clips made interlaced from 50p (Xiph derf `720p50_mobcal_ter`, `parkrun`, `shields`; first 125 MB of each, on the Decode PC only).
- Each natural clip three ways: full; luma only (colour in the decode = cross-colour); colour only on grey (luma error = chroma left in the luma = dot crawl).

### Baseline, PAL, origin/main decoder (`base_pal.json`)

| decoder | bars: chroma left in luma | natural, colour only: chroma left in luma | natural, luma only: luma taken as chroma | natural, luma only: cross-colour U/V |
|---|---|---|---|---|
| pal2d | 1.62 | 0.66-0.84 | 1.72-3.58 | 0.80-2.13 |
| transform2d | 2.54 | 0.17-0.42 | 1.38-3.27 | 0.49-1.44 |
| transform3d | 0.21 | 0.11-0.35 | 0.87-2.37 | 0.18-0.99 |

- transform2d leaves more chroma in the luma of the bars/patches pattern than pal2d.
- Moving zone plate: transform3d takes 2.05 % of the luma as chroma; still zone plate 0.002 %.

### numpy model of the 3D filter (`tp.py`, `train.py`)

- Same tiles, window and mirror rule as `transformpal3d.cpp`; true chroma = full.tbc - luma.tbc. Model against the C++ decoder, threshold 0.4: mobcal 0.995 / 0.950, parkrun 2.485 / 2.508, shields 1.480 / 1.476 (different crop).
- First comparison (error in the extracted chroma, % of luma range): threshold 0.4 0.995 / 2.485 / 1.480; threshold 0.6 0.798 / 1.821 / 1.371; `limit` 0.982 / 2.387 / 1.327; plain band-pass 6.10 / 7.93 / 4.72.

### Real captures

- ffprobe (MediaInfo is not on PATH here): `pal-ref-hackdac.flac`, `ntsc-ref-hackdac.flac` (FLAC 16-bit, header 40 kHz = 40 MSPS, 0.42 s), four `*_direct_dc_couple_cvbs_12-bit.flac` (PAL Philips, PAL EBU, NTSC Philips, NTSC SMPTE; 12-bit, 40 MSPS, 5 s), `hellsing_pal_sync_stress_test..._20msps.flac` (12-bit, 20 MSPS, 60 s).
- Copied with scp to the Decode PC `/tmp/transform_fullspec/real/` (nothing saved on this PC; the four shared-drive files, 400 MB, pass through the Drive cache on C:, free 20.1 GB before).

- Decoded with Tape Decode (`cvbs-decode --profile PAL_CVBS|NTSC_CVBS`, `decode_real.sh`): `pal_ebu` 248 fields, `pal_philips` 248, `pal_ref` 16, `pal_hellsing` 996 (first 20 s), `ntsc_smpte` 298, `ntsc_philips` 298. `ntsc_ref` (0.42 s) gave no fields and is not used.

### Real-capture measure (`realeval.py`)

- For a still pattern the chroma turns a fixed angle each frame (NTSC 180, PAL 270 degrees) and the luma does not. So from the decoded luma frames alone: `crawl` = the part that turns with the subcarrier (chroma left in the luma), split into samples within 6 samples / 3 lines of a colour change (`edges`) and the rest. `lost` = mean decoded luma against the mean of the composite frames (chroma cancels): luma taken as chroma. Noise floor about 0.003 % on these captures (120 frames).

### PAL Transform: `--transform-mode level` (built, `dec.mode`)

- `patch_mode.py`: `TransformPal::TransformMode {thresholdMode, levelMode}`, through `updateConfiguration`, `PalColour::Configuration::transformMode`, `--transform-mode threshold|level`. Level = larger of each mirror pair scaled to the smaller, phases kept (patent claim 2, pyctools `limit`). Default output unchanged: md5 of transform2d and transform3d decodes equal to the origin/main binary.
- Ground truth (`mode_pal.json`, `pal2d_a.json`), Y error %, means over mobcal / parkrun / shields unless said:

| decoder | full picture Y | colour only: chroma left in luma | luma only: luma taken as chroma | bars: vertical bars / patches |
|---|---|---|---|---|
| transform3d thr 0.4 (default) | 0.95 / 2.51 / 1.48 | 0.11 / 0.12 / 0.35 | 0.87 / 2.37 / 1.03 | 0.20 / 0.22 |
| transform3d level | 0.94 / 2.42 / 1.32 | 0.13 / 0.14 / 0.40 | 0.89 / 2.34 / 1.02 | 0.21 / 0.38 |
| transform3d thr 0.6 | 0.77 / 1.83 / 1.37 | 0.16 / 0.19 / 0.58 | 0.63 / 1.65 / 0.74 | - |
| transform2d thr 0.4 (default) | 2.69 / 3.36 / 1.76 | 0.18 / 0.17 / 0.42 | 2.41 / 3.27 / 1.38 | 0.32 / 3.39 |
| transform2d level | 2.40 / 3.14 / 1.59 | 0.21 / 0.20 / 0.54 | 2.26 / 3.09 / 1.31 | 0.27 / 3.21 |
| transform2d thr 0.2 | 3.53 / 4.71 / 2.25 | 0.12 / 0.09 / 0.18 | 3.40 / 4.65 / 1.95 | 0.31 / 2.39 |
| pal2d | 2.90 / 3.59 / 1.82 | 0.76 / 0.66 / 0.84 | 2.85 / 3.58 / 1.72 | 1.42 / 1.77 |

- Level against threshold 0.4: 2D about 10 % less total error on natural pictures, 3D 1-10 % less; both leave 15-30 % more chroma in the luma. A trade, so the default stays threshold.
- transform2d's chroma left in luma on the bars pattern is all at colour changes from line to line (patches 3.39 %, vertical bars 0.32 %): the 16-field-line tile rejects chroma where U and V sidebands overlap, over the height of a tile. Inherent to the 2D rule (with U and V in one bin a mirror pair can always be explained as chroma, so symmetry cannot tell it from luma).

### PAL experiments that did not pay (nothing implemented)

- Per-bin trained thresholds / weights (`train.py`): held out, no better than one threshold (0.670 / 2.377 / 1.572 against 0.798 / 1.821 / 1.371 for 0.6).
- Phase test on the mirror pair (`exp_phase.py`: the product of a bin and its mirror has twice the subcarrier phase, found from the composite to 0.1 degree on mobcal) and phase-aligned projection (`exp_proj.py`): at the chroma loss of threshold 0.4 they take more luma than threshold 0.4 does (e.g. mobcal, chroma lost 0.235: total 1.22 against 0.995). They only win at the chroma loss of threshold 0.6 and above (projection `soft 0.7` 0.68 / 1.49 / 1.13 against 0.80 / 1.82 / 1.37). Not a way to less dot crawl.

### NTSC (`patch_ntsc.py`, temporary environment switches for tuning, binaries `dec.ntsc` .. `dec.ntsc6`)

- Causes measured, ground truth and HackDAC SMPTE / Philips captures:
  1. Chroma sidebands outside `split1D`'s band-pass stay in the luma on all three decoders (dots along vertical colour edges).
  2. 2D: a colour and a different colour a line away can look "in phase" to the chroma-band test, so half the chroma stays in the luma on the lines at a horizontal colour edge (hanging dots). Bars pattern: patches 2.67 %, vertical bars 0.67 %.
  3. Adaptive 3D picks badly on still pictures (still zone plate 8.3 % luma error, bars 3.06 % against `ntsc3dnoadapt` 0.65 %).
- Tried and dropped: wide band for everything (natural pictures: luma taken as chroma +18 % 2D, +30 % 3D); limiting the outer band by the chroma change along the line (did not limit anything on natural pictures); 1D fallback where the 2D comb extracts nothing (no effect); absolute luma-match term (dropped colour: natural +3-10 %).
- Kept:
  - Outer band (33-tap band-pass, flat fsc +-1.5 MHz) added to the 2D chroma only where, over +-3 samples, the two lines hold it in opposite phase (sum under 0.25-0.75 of the difference).
  - 2D weights: the line whose luma below the chroma band is further from this line's than the other line's is penalised by twice the excess over 5 IRE.
  - 3D: outer band from the 2D result; still-picture frame comb (frames either side compared as composite, this frame below the chroma band): wide band when the difference is under 2-5 IRE, whole band under 1-3 IRE (values being checked).

### NTSC: final code and results (`dec.new`, no tuning switches left)

- Constants (comb.cpp): wide band-pass W2 (33 taps, flat fsc +-1.5 MHz); outer band accepted 0.25-0.75 over +-3 samples; luma match 2 x the excess over 5 IRE; still 2-5 IRE (wide band), very still 1-3 IRE (whole band), all times `--adapt-threshold`.
- `ntsc1d` is unchanged (bit-identical). The wide band there cuts edge crawl on the SMPTE capture 0.86 -> 0.27 but takes 17-21 % more luma as chroma on natural pictures, with no second line to test against. Not done.
- `ntsc3dnoadapt`, the measured-burst / console paths (`split2DMeasured`) and the NN paths are not changed, apart from getting the still comb where both frame candidates are valid.

| measure (Y error %, RMS of luma range) | ntsc2d before | ntsc2d after | ntsc3d before | ntsc3d after |
|---|---|---|---|---|
| HackDAC SMPTE, crawl at colour edges | 0.956 | 0.423 | 0.867 | 0.166 |
| HackDAC Philips, crawl at colour edges | 1.075 | 0.887 | 1.041 | 0.352 |
| bars, vertical bars | 0.674 | 0.355 | 0.674 | 0.330 |
| bars, patches (colour change from line to line) | 2.670 | 0.330 | 1.685 | 0.307 |
| mobcal, full picture | 1.783 | 1.799 | 0.691 | 0.682 |
| parkrun, full picture | 2.475 | 2.548 | 3.006 | 3.024 |
| shields, full picture | 1.624 | 1.639 | 1.874 | 1.878 |
| still zone plate, luma taken as chroma | 13.09 | 14.27 | 8.29 | 0.003 |
| moving zone plate, luma taken as chroma | 13.09 | 14.27 | 11.62 | 13.61 |

- Cost: natural pictures +0.9 / +2.9 / +0.9 % in 2D, -1.3 / +0.6 / +0.2 % in 3D; the zone plate (luma at every angle in the chroma band) is 9 % worse in 2D and 17 % worse moving in 3D.
- Crops viewed (SMPTE, frame 20): the checkerboard dots at the grey/yellow, yellow/cyan edges and at the bar / castellation corners are gone in ntsc2d and ntsc3d.

### PAL on the real captures (`realeval.py pal`, crawl at colour edges, %)

| decoder | EBU bars | Philips |
|---|---|---|
| pal2d | 1.835 | 1.577 |
| transform2d threshold 0.4 | 0.227 | 1.190 |
| transform2d level | 0.436 | 1.392 |
| transform3d threshold 0.4 | 0.200 | 0.415 |
| transform3d level | 0.445 | 0.594 |
| transform3d threshold 0.6 | 0.255 | 0.574 |

- Level leaves about twice the chroma in the luma at edges that threshold 0.4 does. For dot crawl the existing default is the best of the three; level is for less cross-colour. Default not changed.
- The `lost` column is not usable for PAL here (0.557 on every Transform decode, flat areas included: a level/offset difference against the pal2d-aligned reference, not luma loss).

### Other changes

- tbc-video-export: `--transform-mode threshold|level` passed to the decoder and written to the export metadata (`tbc_export_transform_mode`). Its help text already said "in 'threshold' mode".
- tbc-analyse (GUI decoder dialog, export dialog, `palTransformThreshold` metadata) is NOT changed: no mode control there yet.
- New ctest `chroma-crawl` (`scripts/test-chroma-crawl`, stdlib only, 5 s): still bars + patches through encoder and decoder. New build: ntsc2d 0.355 / 0.330, ntsc3d 0.330 / 0.307, transform2d 0.321 (level 0.271), transform3d 0.200 / 0.288 (level 0.209 / 0.400). origin/main binary fails it (ntsc2d 0.674 / 2.670, ntsc3d 0.674 / 1.686).
- Docs: `src/tbc-chroma-decoder/README.md`, `docs/Tools/tbc-chroma-decoder.md`.
- Checks: full build exit 0; `ci/check_ci_contracts.py` passed; `ctest -j 1` 52/52 passed (200 s). Default `pal2d`, `transform2d`, `transform3d` and `ntsc1d` output md5-identical to origin/main.

### Commands (Decode PC, `/tmp/transform_fullspec/`)

- `python3 patch_mode.py ~/tbc-tools-transform` ; `python3 patch_ntsc.py ~/tbc-tools-transform [--knobs]` ; `python3 patch_misc.py ~/tbc-tools-transform` ; `./build.sh [all]`
- `python3 tfh.py eval --sys pal|ntsc --dir work --json X.json "label=/path/decoder:options"` ; `python3 show.py X.json`
- `python3 realeval.py ntsc|pal real/NAME.tbc 10 120 "label=/path/decoder:options"` ; `./ntsc_round.sh TAG DECODER "label=options" ...`
- `./run_tests.sh` (full build, contracts, serial ctest)

### Not done / open

- "Fix 2D": what is wrong with `transform2d` for the user was not stated. Measured: it is weak only at colour changes from line to line (inherent to a one-field Transform filter); level mode is the only measured gain (10 % on natural pictures). Nothing else changed.
- tbc-analyse control for the Transform mode; `ntsc1d`; PAL default threshold (0.6 is better overall on clean synthetic pictures, worse for chroma left in luma).
- `ntsc_ref` / `pal_ref` HackDAC clips (0.42 s) not used.
## Status

- Branch `feat/transform-pal-full-spec` in `~/tbc-tools-transform` (Decode PC): one commit `[skip ci]`, rebased onto origin/main 001ae0a (22 commits newer than the 4b20029 the work started from; no conflicts). After the rebase: full build exit 0, `ci/check_ci_contracts.py` passed, `ctest -j 1` 54/54 passed. Not pushed.
- A/B set: `M:\Decode\Bits of Development\2027-01-01 Transform level + NTSC dot crawl AB` (29 files, 6.3 MB, README.txt inside).
- Waiting for the user's look at the A/B set and a go-ahead before any push.
