# Prompt log: NTSC 2D/3D chroma for 240p consoles, tbc-video-export hang

- Started: 2026-12-30 23:15
- Session: ses_d3961ac01ffdrbG3Fl7RCDzmQB (OpenCode, model claude-opus-5-5)
- Follows: the 240p/288p task (docs/prompt-logs/prompt_readme_progressive-240p-288p_2026-12-30.md)
- Last turn finished: 2026-12-30 23:45

## Input

### 2026-12-30 23:15

> Lets fix the 2D and 3D decoders now and fix tbc-video-export

Context from the previous task:
- NES 240p capture (`M:\Decode\240p-288p Samples\NTSC 240p - NES 240p Test Suite SMPTE bars (real capture)`): NTSC 1D chroma is clean, NTSC 2D and 3D show heavy hatching.
- tbc-video-export hangs when it cannot start a child tool (`PermissionError ... tbc-dropout-correct`).

### 2026-12-30 23:00 (mid-task)

> also take a moment to merge and cleanup this https://github.com/harrypm/tape-decode-rust-gui/pull/6

## Work log

- Repo: tbc-tools origin/main 7006c984. Decode PC worktree `~/tbc-tools-progressive`, branch `fix/ntsc-console-subcarrier` from origin/main. Baseline binary saved as `/tmp/cvbs_progressive/chroma/base-tbc-chroma-decoder`.

### Measurements (before any change)

- `burst_phase.py` (per-line burst phase from the .tbc): NES capture steps +120 deg a line (+-7 deg noise), field to field -120/+120 alternating, frame 0 deg; fieldPhaseID 1,2,3,4 cycling (wrong for this source). hacktv 240p: 180 deg a line, 180 field, 0 frame. hacktv 480i: 180 line, 180 frame.
- NES line = 1364 master clocks / 6 = 227 1/3 subcarrier cycles. TBC stretches 909.33 samples to 910.
- `chroma_drift.py`: NES chroma drifts -6.6 deg/100 samples against the burst (-48 deg across the active line), exactly the stretch prediction; hacktv control ~0. So 1D was not clean either: hue rotated left to right.
- Root causes in `comb.cpp`: split2D assumes 180 deg a line; split3D candidates validated by fieldPhaseID (frame candidates wrongly accepted on the NES, whose frame step is 0); splitIQ/locked demodulate against the exact 4fsc grid.

### Chroma fix (comb.cpp/.h)

- `measureBurst()` in loadFields: per-line burst product detection (two halves), per-field step (summed conj products), whole cycles a line from the half-burst drift, smoothed per-line phase (+-4 field lines, step-compensated) and gain. Frame flags: nonStandardStep (|step-180| > 3 deg), measured = nonStandardStep || isProgressive. Standard interlaced frames take the old code unchanged.
- `split2DMeasured()`: C = d/2 - cot(D/2) q(d)/2 per neighbour, split2D's adaptive blend with a phase-aware match test; step < 60 deg -> 1D.
- 3D: measured-phase candidate check (10 deg tolerance); progressive field candidates = same line of the neighbouring pictures.
- `demodulate()`/`splitIQmeasured()`: smoothed burst phase plus drift ramp; forced for measured frames with or without --ntsc-phase-comp. Info message once when the step is non-standard.
- Build: ninja tbc-chroma-decoder, no warnings.

### Chroma results

- NES real capture (`run_ab.sh`, `chroma_quality.py`, 4 frames, 6 bars): ntsc2d luma sd 8722 -> 461, chroma sd 10415 -> 734, hue slope -6.49 -> -0.02 deg/100px; ntsc3d 12670 -> 461 (= 2D); ntsc1d hue slope -6.65 -> -0.02, chroma sd 1285 -> 1031. No --ntsc-phase-comp: identical output.
- Interlaced hacktv 480i, base vs new, ntsc1d/2d/3d/3dnoadapt x with/without phase comp: all 8 byte-identical (193.6 MB y4m each).
- New `scripts/test-chroma-console` (stdlib only; synthetic 75% bars at 227.5 interlaced reference, 227 1/3 / 228 / 227.5 progressive; ntsc1d/2d/3d): new decoder 12/12 ok (worst hue 0.17 deg, sat 0.14%, slope 0.03, luma 0.08%); baseline fails (NES 1D hue 53 deg off, 2D no colour, MD 1D 148 deg off). Registered as ctest `chroma-ntsc-console`.
- Docs: `docs/Tools/tbc-chroma-decoder.md` section "Game consoles and home computers (NTSC)".

### tbc-video-export hang

- Repro: copy of build/bin with a non-executable `tbc-dropout-correct` (the exporter searches its own dir first): Python 3.11 launcher hung (timeout 60 s, exit 124) after printing the PermissionError.
- Diagnosis (faulthandler + task dump on SIGUSR1): asyncio.run's `_cancel_all_tasks` waits on the chroma decoder's and ffmpeg's `create_subprocess_exec`, cancelled mid-start; their transports show returncode -9 with an exit waiter that Python 3.11 only wakes once all pipes have disconnected, which never happens for a spawn cancelled before its pipes connected.
- Fix: `Process.run` catches OSError from the spawn (message "Unable to start <tool>: <error>", state errored+ended), `wait_started()`; handler waits for the group's spawns to finish before `_exit_all`, then for all proc tasks; any exception from a proc task counts as failure; `stop()` skips an empty task set.
- Tests: `tests/test_process_start_failure.py` (2 tests) fail on the old code (PermissionError), pass on the new; full suite 406 passed. Real repro after rebuild: exit 1 in 9 s with the message, no children left.

### PR #6 (tape-decode-rust-gui)

- Samuelzin-jgs, "N-Linha: take the chroma track phase from the field parity", 1 commit 10b3b30 on b2d1983; conflicted because master turned the three files CRLF (Dec 25-26).
- Merged in a temp worktree with `-X ignore-space-at-eol`, the PR's 30 lines converted to CRLF; diff vs master = exactly the PR's 30 lines. Flag applies to NLINHA_VHS/_EP/_LP only on today's profiles.
- Decode PC: cargo test --workspace 73 passed; clippy no warnings on the PR lines. No N-Linha capture available to decode.
- Pushed merge 4f967ef to master (`[skip ci]`); GitHub shows PR #6 MERGED, no workflow run. Local branches pr-6 / merge/pr-6 and both worktrees removed (Decode PC 440 MB target dir).

### Validation

- hacktv NTSC 240p (180 deg a line, now on the measured path because progressive): 1D/2D/3D metrics unchanged vs baseline.
- ctest chroma + decode-pretbc (serial): 16/16 passed.
- Info message without --quiet: "NTSC colour subcarrier turns 120.1 degrees a line (227.334 cycles), not 180: ...".
- Rebuild (CMake re-run for the new test), `ci/check_ci_contracts.py` passed, full ctest `-j 1`: 50/50 passed in 215 s (chroma-ntsc-console, export-e2e-contract/cli/gui included).
- Before/after PNGs (one picture each, ntsc1d/2d/3d): `M:\Decode\240p-288p Samples\NTSC 240p - NES 240p Test Suite SMPTE bars (real capture)\chroma decoder fix - before and after\`. Looked at 2D: hatching and wrong hues before, clean bars after.

## Status

tbc-tools: chroma fix and exporter fix committed on `fix/ntsc-console-subcarrier` (Decode PC), fetched into the Windows repo; not pushed. tape-decode PR #6 merged and pushed. Waiting on the user for the tbc-tools push and for a look in tbc-analyse.
