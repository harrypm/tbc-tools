# Prompt log: CVBS file input (ld-decode 8.0, CVBS_U10_4FSC / CVBS_U16_4FSC)

- Started: 2027-01-02 10:00
- Session: ses_d2a281858ffdA3GFliWe36UegV (OpenCode, model claude-agent/opus)
- Transcript: kept in the AI Notebook (Session transcripts), not in the repository
- Branch: feat/cvbs-input (from main dec4de06)

## Input

### 2027-01-02

> Add . cvbs support to tbc-tools from new rev8 ld-decode the 10-bit format version

> I thought It was already added but aprrently not

> It works, commit and push

## Work log

### Starting point

- No tool read `.cvbs`/`.meta`: `CVBS_U10_4FSC` existed only as tbc-analyse's internal scope domain (`src/tbc-analyse/tbc_cvbs_conversion.h`); tbc-analyse reported "Could not locate any metadata file" for a `.cvbs`.
- ld-decode 8.0 (ld-decode-rust) writes by default `<name>.cvbs` (whole 4fSC frames, 16-bit LE words, no headers) with `<name>.meta` (SQLite, user_version 11, one `cvbs_file` row), `<name>.dropouts.meta` (`dropout_run` per frame), `<name>_audio_0.wav` (48 kHz 24-bit stereo), `.efm`. PAL default `CVBS_U10_4FSC`, NTSC default `CVBS_U16_4FSC` (= U10 << 6). NTSC frame 910 x 525 = 477,750 samples; PAL frame 709,379 samples (1135.0064 per line).

### Reading a CVBS file as a TBC (library)

- `src/library/tbc/cvbsfile.{h,cpp}`: `.meta` checks (user_version 11-12, PAL/NTSC, U10/U16, STANDARD_STABLE_LOCKED/UNLOCKED, composite, file at least as long as the declared frames), field layout, levels, `.dropouts.meta` -> field dropouts. Everything else (TPG21/S16, PAL-M, SECAM) is refused with a message: no real files to validate against.
- Field layout, no resampling:
  - PAL: field A line r = frame sample r*1135, field B line r = (313+r)*1135 + 2 (decode-orc's layout). The reader lines the second field up itself, so `isSubcarrierLocked` is false (tbc-chroma-decoder would otherwise shift field B again).
  - NTSC: field A line r = frame sample r*910 - 2, field B line r = (263+r)*910 - 2. CVBS lines start at 0H, an ld-decode TBC's two samples earlier, and the NTSC comb filter takes the subcarrier phase from field phase ID + sample position (`comb.cpp` getLinePhase): without the -2 every colour came out inverted (first test: magenta <-> green). With it the fields are the TBC's sample for sample; burst/active area are the TBC's (74-110 / 134-894).
  - Samples outside the file (frame 0's first two NTSC samples, the last field's line past the end) read as blanking.
- `SourceVideo`: `.cvbs` branch (field cache, line ranges, U10 x64 clamped to 0-65535 - U10 with nonstandard values may hold codes above 1023, e.g. a PAL pilot burst).
- `TbcMetaData::read()` of a `.meta`: video parameters of the standard, one field record per field (phase IDs by position: the file starts on PAL sequence frame 1 / NTSC colour frame A), dropouts. `write()` refuses a `.meta`.
- `TbcMetaData::hasPcmAudioParameters()`: CVBS metadata has no PCM audio and `getPcmAudioParameters()` throws; ld-discmap, tbc-metadata-converter and tbc-analyse's metadata editor now check first (the editor also no longer stores an invalid set it sends back).

### Tools

- Metadata lookup for `<name>.cvbs`: `<name>.cvbs.db`, `<name>.cvbs.json`, then `<name>.meta` (tbc-chroma-decoder, tbc-dropout-correct, tbc-process-vbi, ld-discmap, ld-disc-stacker, tbc-analyse).
- tbc-process-vbi with a `.meta` and no `--output-metadata`/`--output-json` writes `<name>.cvbs.db`.
- ld-discmap: a `.cvbs` input implies `--no-audio` (its audio is a WAV, not field-synced PCM).
- tbc-analyse: opens `.cvbs` (filters, drag and drop, metadata <-> source resolution); Save Metadata of a `.meta` source writes `<name>.cvbs.db` (it would otherwise have renamed the decoder's `.meta` to `.bup` and replaced it); a loaded `.cvbs`'s `<name>_audio_N.wav` become the Export tab's audio tracks when none are set.
- tbc-video-export: `<name>.cvbs` is a combined input; metadata `<name>.cvbs.json` -> `.cvbs.db` -> `.meta` (SQLite converted to JSON as for `.db`); `--input-tbc-json` may name a `.meta`.

### Validation (Decode PC, ld-decode 8.0.0 run-744 decodes of the same RF with `--tbc` and without)

- tbc-chroma-decoder RGB, `.cvbs` vs `.tbc`: NTSC (S&W U16 and U10, Dragon's Lair U10) 57-65 dB raw PSNR at the same frame and pixel, i.e. identical apart from 10-bit rounding; ntsc3d 55.7 dB. PAL (the CVBS is resampled by ld-decode independently of the TBC) 34-36 dB low-pass, field A/B match inside the CVBS output equal to the TBC's, colour bars correct.
- tbc-process-vbi: VBI identical on every field (NTSC and PAL); NTSC dropouts identical run for run, PAL within 1-2 samples. The decoder's `.meta` files unchanged (md5).
- tbc-dropout-correct, ld-discmap, ld-disc-stacker, tbc-metadata-converter, tbc-export-metadata: run on CVBS input; ld-disc-stacker gives the same pattern as stacking the TBC.
- Tests: `testcvbsfile` (library, synthetic files), tbc-video-export pytest `TestCvbsInput`, e2e CLI/GUI cases on two one-frame ld-decode 8.0 fixtures with colour-bar checks (shown to catch a 180 degree hue error).
- ctest (without e2e) 52/52 serially. With `-j 8`, `chroma-ntsc-rgb` and `decode-pretbc-*` failed; each passes alone (parallel interference between those tests; main not checked under `-j 8`).
- Full e2e (contract + cli + gui, level full): 322/322, before and after the audio auto-load change; the CVBS cases alone (filter "cvbs") 67/67 on the final build.
- CI guardrails (`ci.tests.test_check_ci_contracts`, `ci/run_local_ci_parity.sh --guardrails-only`): pass.
- The user tried tbc-analyse with `.cvbs` files on the Decode PC: "It works".
- Built and tested on Linux x86_64 only (Decode PC); Windows and macOS not built.

### Commit and restore point

- `576b4f1` Read ld-decode 8.0 CVBS files (.cvbs + .meta) as TBCs, then the restore point (`docs/fix_notes/log_note_cvbs-input-validated_2027-01-02.md`, `docs/restore-points/cvbs-input-validated_2027-01-02.zip`), pushed to `main` with `[skip ci]`.

### Not done

- PAL-M, SECAM, TPG21/S16 CVBS files (refused).
- Writing CVBS files.
- ld-decode 8.0's `.efm` (doubt bits in the high nibble of each byte) with efm-decoder: not checked in this change.
