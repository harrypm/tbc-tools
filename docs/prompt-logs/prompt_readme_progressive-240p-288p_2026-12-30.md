# Prompt log: Add 288p and 240p modes

- Started: 2026-12-30 11:03
- Session: ses_d3961ac01ffdrbG3Fl7RCDzmQB (OpenCode, model claude-agent/opus)
- Folder: C:\Users\Harry
- Transcript: kept in the AI Notebook (Session transcripts), not in the repository
- Last turn finished: 2026-12-30 23:00

## Input

### 2026-12-30 11:03

> add 288p and 240p modes to cvbs-decode rust

### 2026-12-30 12:02

> ..

### 2026-12-30 12:26

> Once this is confirmed validated and working properly, there will also need to be updated provisions in the metadata, and TBC Tools viewer / export pipeline.

### 2026-12-30 17:50

> 2 yes, ill make some sample data captures today, I thought there was some on the community Google Drive.

### 2026-12-30 22:39

> 1 kill, 2 sanity check and merge, 3 I need some decoced smaple data in folders, 4 did you pull anything from my google drive shares drives?

## Work log

### 2026-12-30 12:35 - setup, baseline, first implementation

- Repo: `C:\Users\Harry\000 Local Projects\tape-decode-rust-gui`, base = `feat/log-tab` cb3659e (has the `cvbs-decode` command; local, not pushed). Work branch `feat/cvbs-progressive` in a worktree `C:\Users\Harry\AppData\Local\Temp\opencode\cvbs-progressive` (37 MB, source only). The Windows checkout (`feat/log-tab`) is left alone.
- Build/test on the Decode PC (over ssh), own clone `~/tape-decode-rust-progressive` (`git clone --local` of `~/tape-decode-rust-hifi`), `RUSTFLAGS="-C target-cpu=x86-64-v3" CARGO_TARGET_DIR=target-v3 nice -n 19 cargo build --release -j 8`, oom_score_adj 1000. The PC was under load 31-37 (two tds PAL_VHS decodes from `~/tape-decode-rust`, not touched).
- Real 240p sample: `G:\...\000 CVBS Samples\zaroff - CVBS samples\NES 240p Test Suite\zaroff_SMPTEbars_NES_240pee-test-suite_NTSC_CX-White-stock_28msps_u8_8-bit.flac` (ffprobe/mediainfo: FLAC 8-bit mono, header 28636 Hz = 28.636 MHz, 9.96 s). Sync survey (`sync_survey.py`): line 63.52 us, 261.96 lines per field (60.097 Hz), no half line, **no equalizing pulses**, vertical sync = three 59.2 us broad pulses at line spacing.
- No real 288p CVBS capture found (only VHS RF tapes of a PAL SNES in `000 VHS & SVHS Samples\007 240p & 288p Samples`).
- Baseline (cb3659e) on the NES capture: `NTSC_CVBS` -> **0 fields** (every field "Unable to determine start of field"); `NTSC_CVBS --fallback-vsync` -> 596 fields, syncConf 100, no faults, but the picture **rolls** one output row every two fields (`tbc_vpos.py`).
- Implemented (uncommitted): sys param `progressive`; profiles `NTSC_CVBS_240P`, `MPAL_CVBS_240P`, `PAL_CVBS_288P`, `SECAM_CVBS_288P`; progressive sync path in `sync.rs` (vertical sync = first pulse from the shortest broad pulse up to a whole interval long after >= 4 hsyncs at line spacing; line 0 where a first field's is, on the hsync grid; line count measured to the next vertical sync, 262/263/312/313 accepted); order from output position in `WriteableField::set_sequence_position` (NTSC burst-lock fieldPhaseID kept for the written order); MT stitch ignores order for progressive.
- First result, NES with `NTSC_CVBS_240P`: 597 fields, vsync at output rows 3-5 in all 597, first picture row 20 in all, fileLoc steps 476,498-476,505 (= measured field), order 1010..., syncConf 100, no faults. Frame render (tbc-chroma-decoder ntsc2d --ntsc-phase-comp): stable SMPTE bars; baseline fallback render cut/rolled.
- `cargo test --release`: 56 + 15 passed (one test expectation of mine was wrong and was corrected, not the code).
- User note (12:31): after validation, the metadata and the TBC Tools viewer / export pipeline need provisions for this too.

### 2026-12-30 13:20 - synthetic validation, interlaced unchanged, launcher

- Baseline binary for A/B: worktree `~/tape-decode-rust-progressive-base` (detached cb3659e), built into `~/tape-decode-rust-progressive/target-base` (5 min 6 s).
- Synthetic sources: `ffmpeg testsrc2` (moving, 60000/1001 or 50 fps, x264 lossless) -> `hacktv -m ntsc|pal|secam -t int16 -i` (28636363 / 28375000 Hz; `525pal` hung 8 min at 28.6 MHz and wrote nothing, works at 40.5 MHz in 3.4 s). Files in `/tmp/cvbs_progressive/syn/`.
- Scripts (in `C:\Users\Harry\AppData\Local\Temp\opencode\cvbs-progressive-scripts\`, copied to `/tmp/cvbs_progressive/`): `prog_surgery.py` (N lines from each first or second field's line 0 laid end to end; interval kept, or rebuilt NES-style = 3 broad pulses of a line less 4.3 us, or one pulse of 3 lines less an hsync), `prog_compare.py` (match each progressive field to its interlaced source field through fileLoc, best row shift -3..3, MAE over the active picture, MAE against the next source field), `run_syn.sh`, `run_mt.sh`.
- **Interlaced output unchanged**: `NTSC_CVBS`, `PAL_CVBS`, `SECAM_CVBS` on the hacktv sources, new vs baseline binary: tbc byte-identical (174/142/142 fields); JSON differs only in `gitBranch` (worktree is detached HEAD).
- **Progressive results** (all syncConf 100, 0 faults, 0 dropped, isFirstField 1010..., fileLoc step = N lines exactly):

| Variant | Fields | Row shift vs interlaced source field | MAE (16-bit) own / next source field |
|---|---|---|---|
| NTSC standard 262 | 86 | 0 in all | 0.1 / 23276 |
| NTSC standard 263 | 86 | 0 in all | 0.1 / 23276 |
| NTSC broad (NES-style) 262 | 86 | 0 in all | 0.1 / 23276 |
| NTSC one long pulse 262 | 86 | 0 in all | 0.1 / 23276 |
| NTSC second-field interval 262 | 87 | +1 in all (line 0 the earlier of two half a line apart, by design) | 0.1 / 23282 |
| NTSC second-field interval 263 | 87 | +1 in all | 0.0 / 23282 |
| PAL standard 312 | 71 | 0 in all | 0.2 / 16740 |
| PAL standard 313 | 71 | 0 in all | 0.2 / 16740 |
| PAL broad 312 | 71 | 0 in all | 0.4 / 16740 |
| PAL long 312 | 71 | 0 in all | 0.4 / 16740 |

- fieldPhaseID: NTSC 3434... (burst lock: raw 3/1 alternate because each source first field comes from the next frame; second-written fields remapped 1->4, 3->2); PAL 1234... (sequence-derived; tbc-chroma-decoder reads fieldPhaseID only in the NTSC comb decoder; interlaced MPAL already writes sequence IDs).
- Surgery-script bug found and fixed on the way: PAL second-field broad pulses start 3.5 lines after the last hsync (half a line later than a first field's), NTSC 3.5 (half a line earlier).
- Added after the runs (needs rebuild): spec refuses `--fallback-vsync`, `--relaxed-line0`, `--field-order-confidence`, `--field-order-action` on a progressive profile (no dead options).
- Launcher: `_VARIANTS` + `SPEED_LABELS` gain 240P/288P (Speed shows Baseband / 240p or 288p); `EQUIVALENT_SPEEDS` keeps 240p<->288p when the system changes; `check_launcher_layout.py` 240p/288p check (and the `_CVBS` suffix check now checks the format part); `decode_selftest.py` checks baseband flattening of NTSC_CVBS_240P / PAL_CVBS_288P and file-name detection of `console_cvbs_ntsc_240p_28.6msps.flac`. README (CVBS section, launcher bullet) and DEV_NOTE_decode_launcher.md updated. Not run yet.
- tbc-tools has no progressive flag in its metadata; tbc-video-export only has a `prog` field-order override (still weaves fields). Input for the follow-up the user asked for.

### 2026-12-30 14:40 - remaining validation, commits

- More progressive results (same checks): PAL second-field interval 312 -> +1 row in all 70 (interlaced PAL second field has lineoffset 3); SECAM standard 312 and broad 313 -> 0 in all 71 (MAE 0.8 / 0.2, max 2.3); PAL-M (hacktv `525pal` at 40.5 MHz) interlaced byte-identical to baseline; PAL-M 240p standard 262 and broad 263 -> 0 in all 86, second-field 262 -> +1 in all 86. 16 variants in total, all syncConf 100, no faults or drops.
- Refusal: `--fallback-vsync`, `--relaxed-line0`, `--field-order-confidence 80`, `--field-order-action none` with NTSC_CVBS_240P -> exit 1 with the message, no output file.
- Interlaced `NTSC_CVBS --fallback-vsync` on the NES capture: tbc byte-identical to baseline, JSON equal apart from git fields.
- MT (`run_mt.sh`): serial vs `--mt-threads 4` at distance 20 and 7 -> tbc and JSON identical for NES (597 fields), NTSC broad, PAL 313, NTSC second-field; 0 discarded threads.
- Launcher on the Decode PC (offscreen, new binary first on PATH): `check_launcher_layout.py` all OK incl. "OK: cvbs-decode 240p/288p", exit 0; `decode_selftest.py` only fails "tape-decode cpu-level gave no x86-64 level" - the baseline worktree fails the same way (its probe looks for bundle builds; the binary answers x86-64-v4). 62 profiles split/rejoin.
- Final code (rustfmt layout of the new code, cvbs-decode refusal message names `*_CVBS_240P` / `*_CVBS_288P`): rebuilt (4 min 19 s, no warnings), `cargo test --release` 56 + 15 passed, NES and PAL 313 outputs byte-identical to the tested ones. Pre-existing rustfmt drift elsewhere in the repo left alone.
- Commits on `feat/cvbs-progressive` (worktree `C:\Users\Harry\AppData\Local\Temp\opencode\cvbs-progressive`), on top of `feat/log-tab` cb3659e, **not pushed**:
  - `0d5f5b3` cvbs-decode: 240p and 288p profiles for progressive video [skip ci]
  - `808198c` Launcher: 240p and 288p beside Baseband for CVBS [skip ci]
  - `git diff cb3659e 808198c` is byte-identical to the patch built and tested on the Decode PC (sha256 AD7A4A0A...46FF6E59).
- Not done yet: GUI check by the user on a real desktop; screenshots not re-rendered (the form's layout does not change, only the Speed entries); the metadata and TBC Tools viewer/export follow-up; no 288p hardware capture tested.

### 2026-12-30 15:10 - metadata / tbc-tools follow-up: design draft

- User: yes to drafting the metadata + TBC Tools provisions; they will make 240p/288p sample captures today.
- Drive search (`G:\Shared drives`, names matching 240p/288p/console names): nothing new beyond the NES CVBS capture already used; the other 240p/288p items are VHS RF (`007 240p & 288p Samples`: `1997-09_SNES-RotJ_..._grabber1_-cvbs.EP.ldf` = FLAC 40 MHz 16-bit VHS RF per ffprobe and its .txt; `Harry - 240p Test Suite SVHS PAL ...lds`) and a Wii 480i capture. MediaInfo is not on this PC's PATH (ffprobe only for that check).
- tbc-tools checkout `C:\Users\Harry\tbc-tools`: `main` 2c2193d2, 6 ahead of origin, uncommitted tbc-analyse work by another session - read only, not touched. **Mistake:** ran `git fetch --all` before reading tbc-tools AGENTS.md, which fetched the `upstream` remote (simoninns/ld-decode-tools) that its hard rule forbids touching; only `refs/remotes/upstream/*` changed. Reported to the user; nothing uses those refs.
- Findings: tbc JSON reader discards unknown members; SQLite schema `user_version` 7 with ALTER TABLE migrations; tbc-analyse already has Field view 1:1 / 2:1 stepping by field; tbc-video-export always `setfield` tff/bff, `interl=1` scaling, `bwdif` on web profiles.
- Design draft: `2026-12-30 Progressive 240p-288p metadata and tbc-tools - design draft.md` (this folder). Decisions asked: flag name, default export height, validation runner (tbc-tools AGENTS.md "must pass GitHub Actions" vs global "GitHub runs only for releases").

### 2026-12-30 - decisions, tape-decode scanType, tbc-tools metadata + export

- User's decisions: JSON key `scanType` (string, `"progressive"`; absent = interlaced); export default native 240/288 lines, line doubling as an option; validate on local runners (tbc-tools AGENTS.md was already updated today, uncommitted in the local checkout, to accept "equivalent Actions runners (the local Forgejo Actions runners)" with binaries as artifacts; GitHub-hosted runners for full releases only).
- tape-decode (`feat/cvbs-progressive`): `09df8af` Metadata: scanType "progressive" for 240p and 288p [skip ci]. 240P/288P no longer part of `tapeFormat` (NTSC_CVBS_240P -> NTSC / CVBS). `--compare` checks scanType. Decode PC: cargo test 56 + 17 pass; NES + hacktv 288p: .tbc identical to the previous build, JSON only scanType added + tapeFormat; interlaced NTSC/PAL/SECAM/PAL-M: .tbc identical to baseline, no scanType key, videoParameters/fields identical apart from git (script `run_scantype.sh`).
- tbc-tools: worktree on the Decode PC `~/tbc-tools-progressive`, branch `feat/progressive-scan` from local main 2c2193d2 (sent as a git bundle `origin/main..main`; `git fetch origin main` from harrypm only). Edited files are kept in `C:\Users\Harry\AppData\Local\Temp\opencode\tbc-prog\` (copies from `git show 2c2193d2:<path>`, source only, no build here) and scp'd over. Local checkout `C:\Users\Harry\tbc-tools` not touched.
  - Library: `VideoParameters::isProgressive`; JSON `scanType` read (unknown value -> warning, interlaced) / written only when progressive; SQLite `capture.scan_type TEXT CHECK (interlaced, progressive)`, NULL = interlaced, schema user_version 8, ALTER migration in ensureCaptureColumns (now also run by createSchema's fallback; field_record migration runs first so the version ends at 8). tbc-metadata-converter (own schema + insert + report) and tbc-export-metadata carry it.
  - testmetadata unit test: JSON -> SQLite -> JSON, interlaced (with/without key) writes no scanType, unknown value, and a database with scan_type dropped (schema 7) migrating on write. Build 201 s (CUDA off), testmetadata passes.
  - tbc-video-export: `is_progressive` (TBC JSON); `woven_field_order` (the old TFF/BFF logic) + `source_field_order` = PROG for progressive; `separates_fields`. Filters: `pad=iw:ceil(ih/2)*2,setfield=<woven>,separatefields,setsar=sar/2[,scale=iw:ih*2:flags=neighbor],setfield=prog`; web profiles drop bwdif; D1 = a field of the D1 frame (720x288/243, SAR halved; doubled 576/486); no interlaced coding (-flags ildct/ilme, x265 interlace=1 removed); timecode frames doubled; progress estimate counts output frames. New `--line-double`. Refused: --line-double without split fields, D10, --reverse. tff/bff still weave.
  - pytest (ci/run_local_ci_parity.sh --python-tests-only): 404 passed (15 new wrapper cases + scanType helper test).
  - e2e cli: `option-progressive-*` (PAL/NTSC, composite + Y/C, native/line double/D1, FFV1/ProRes MOV+MXF/H.265/web, two-step, weaved). First run: 3 failures were my expectations (option cases default to `--length 1`; MKV's ms timestamps probe 59.94 as 19001/317, so `rate` compares numerically within 0.1%). Field-ramp fixtures (`build_field_ramp`: each field one flat level rising 25%->85%, mono decoded) + `field_ramp` check (every picture one level = one whole field, levels rising = capture order) across active area / D1 / VBI / full frame / line double / two-step / web, with negative controls (weaved must "mix fields", `--append-video-filter reverse` must be "out of capture order"). Full-frame field = 313/263 + codec even-height pad = 314/264. 27/27 progressive, then the full cli suite 160/160.
  - tbc-analyse (worked on committed copies in `tbc-prog\`, local checkout untouched): viewer opens progressive sources in Field 2:1 (field stepping/playback already existed), field-order button disabled, status bar `NTSC 240p`, metadata status `(progressive 240p)`. Export tab: `ExportAdvancedOptions.lineDouble` (saved; Advanced dialog checkbox enabled only for progressive; reverse greyed out + ignored for progressive), `--line-double`, output resize plans halved for field pictures (`fieldPictureResamplePlan`: height/2, SAR/2, non-interlaced scaling; SD 480 crop `crop=720:240:0:2`), D10 refused with a message, export log notes. e2e driver reads `lineDouble`; new `expect_refused` case kind.
  - Found a pre-existing bug through the new GUI cases: the Export tab passed `--luma-nr` with the MONO decoder on composite sources (tbc-analyse fills in lumaNR 0), tbc-video-export refuses it -> every composite+MONO GUI export failed. Fixed (`!monoDecoderSelected`), regression case `gui-cvbs-mono` (expects no `--luma-nr` in the log; mono composite output is YUV with neutral chroma, not gray).
  - GUI e2e: 8 progressive cases + mono pass (2 more expectation fixes: D1 625-line DAR is 1.3675 = 128:117 pixels, not 4:3).
  - Real capture (NES 240p SMPTE, `/tmp/cvbs_progressive/st/nes.tbc`, 10 frames): native 760x244 SAR 81:190 DAR 81:61, 20 pictures, progressive, 59.94; line double 760x488 SAR 81:95 DAR 81:61; D1 720x244 (243 + even pad) DAR 327:244 (MKV display-size rounding of 5:11); `--field-order bff` 760x488 bt 10 frames 29.97 as before. Pictures look whole (no combing) and match the weaved frame's layout. Chroma: NTSC3D and NTSC2D show heavy hatching on the NES, NTSC1D is clean (NES subcarrier phase not broadcast-like) -> decoder default for 240p is a follow-up decision.
  - First NES run raced a rebuild (scp -r touched every source mtime, ninja relinked tbc-dropout-correct during the export): PermissionError spawning it, and tbc-video-export then hung instead of exiting (noted, not fixed).
  - Decode PC: an orphaned `ffmpeg ... testsrc2 ... -t 3 -i es.srt ... film.mkv` (PID 1046694, cwd /tmp/enc deleted, 10.5 h, ~7 cores, 71.5 GB written to a deleted file) from another session; not killed, user asked.
  - Docs: tbc-video-export README "Progressive (240p/288p) Sources"; tbc-analyse guide (viewer + Export tab sections).
  - Commit plan (script `tbc_commit.sh`): 1 metadata, 2 exporter (+cli e2e, README), 3 luma-nr fix (+gui-cvbs-mono), 4 tbc-analyse progressive (+gui e2e, docs); intermediate states built and tested, mono case shown failing without the fix; final HEAD tree must equal the ctest-validated tree.

  - Full ctest (-j 4) on the final tree: 45/49; the 4 failures (chroma-ntsc-rgb, decode-pretbc-ntsc-cav/clv, pal-cav: "Unable to back-up input metadata file") were parallel runs sharing build/testout; serially all 15 chroma/decode-pretbc tests pass (incl. old-schema .tbc.db reads). export-e2e contract/cli/gui (full) and testmetadata pass.
  - Commits on `feat/progressive-scan` (Decode PC `~/tbc-tools-progressive`, on 2c2193d2), not pushed: `e671612` Metadata: scanType; `d615e0e` tbc-video-export progressive; `9643846` tbc-analyse no --luma-nr with mono; `b213e3a` tbc-analyse progressive viewer + Export tab. At commit 2: contract + 27/27 cli progressive pass, gui-cvbs-mono fails without the fix (InvalidOptsError --luma-nr), passes at commit 3. HEAD tree = the ctest-validated tree (ca856a82).

### 2026-12-30 22:40 - kill, sanity check, samples, drive question

- User: "1 kill, 2 sanity check and merge, 3 I need some decoded sample data in folders, 4 did you pull anything from my google drive shared drives?"
- Killed the orphaned ffmpeg (PID 1046694, 12 h 16 min); / free 612 -> 681 GB.
- Shared drives: one file was copied, the NES 240p CVBS capture (`000 CVBS Samples\zaroff - CVBS samples\NES 240p Test Suite\zaroff_SMPTEbars_NES_240pee-test-suite_NTSC_CX-White-stock_28msps_u8_8-bit.flac`, 114 MB) to the Decode PC `/tmp/cvbs_progressive/nes_240p_smpte.flac`. Headers only (ffprobe) of the `007 240p & 288p Samples` VHS RF files and a Wii 480i capture. Nothing copied to this PC, nothing uploaded.
- Sanity check: tape-decode `cb3659e..09df8af` keeps each file's line endings (CRLF files stay all-CRLF, sync.rs all-LF; `git diff --check` flags only the CR of CRLF files), master not behind origin. tbc-tools `2c2193d..b213e3a`: `git diff --check` clean, no CR, only intended files, author harrypm, `ci/check_ci_contracts.py` passes.
- Merge situation: tape-decode `feat/cvbs-progressive` sits on `feat/log-tab` (23 commits not on master; master itself 15 ahead of origin). tbc-tools local main is 6 ahead of origin and its checkout holds another session's uncommitted work (incl. mainwindow.cpp), so it is not touched.
- The repo prompt-log copies are written without the Decode PC's address and key name (the published tape-decode history has none); the unpushed tape-decode prompt-log commit db38081 is replaced by one at the end of the branch.
- Samples: `make_samples.sh` -> `M:\Decode\240p-288p Samples` (858 MB, 27 files, copied in 22 s straight from the Decode PC; all 27 SHA-256 sums verified on the share): NES real capture (597 fields) + hacktv NTSC 240p (86), NTSC 240p NES-style vsync (86), PAL 288p (71), SECAM 288p (71), PAL-M 240p (86), all `scanType=progressive`; interlaced references NTSC (174) / PAL (142) without scanType; NES exports in NTSC 1D (native 760x244 and line doubled 760x488, 596 pictures each); README.txt, SHA256SUMS.txt.
- Repo copies of this log: tape-decode `prompt_logs/CVBS_PROGRESSIVE_20261230.md`, tbc-tools `docs/prompt-logs/prompt_readme_progressive-240p-288p_2026-12-30.md`.

## Status

Decoder, launcher and scanType committed locally (tape-decode), validated on the Decode PC. tbc-tools metadata, exporter and tbc-analyse committed (4 commits) on the Decode PC worktree, validated. Nothing pushed. Awaiting: the user's GUI confirmation (launcher, tbc-analyse progressive view/Export tab), push decision, 240p/288p captures, decision on the orphaned ffmpeg, NTSC 1D default for 240p.
