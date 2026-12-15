# Development Notes - tbc-tools

## GitHub Actions Workflow Critical Rules

### Workflow Name Format (REQUIRED)
The Linux workflow **MUST** use this exact format:
```yaml
name: "Build Linux tools"
```

**Key points:**
- Must use **double quotes** around the name
- No single quotes
- No unquoted names
- The exact string must appear on line 1

This is the ONLY format that GitHub Actions recognizes for displaying the workflow name. Any deviation breaks the workflow visibility.

**Verified working commit:** `36973ee`

### Why This Matters
GitHub Actions parses the workflow YAML at a very low level. If the format is even slightly different:
- The workflow name field appears as the filename (e.g., `.github/workflows/build_linux_tools.yml`)
- The workflow doesn't appear in the GitHub Actions UI properly
- It may not trigger on release events

### Testing Changes
Before committing any workflow changes:
1. Make the change
2. Commit and push
3. Check API response: `curl -s "https://api.github.com/repos/owner/repo/actions/workflows" | python3 -m json.tool`
4. Verify the `"name"` field shows the display name, NOT the filepath
5. Only if correct, continue; otherwise revert

## AppImage Build Process

The Linux workflow uses:
1. **linuxdeploy** - AppImage creation tool
2. **Nix** - Build environment and dependency management
3. **Oracle Linux 8 container** - Build environment

### Current Build Flow
1. Checkout code
2. Set up Nix development environment
3. Build binaries with CMake via Nix
4. Download linuxdeploy tools
5. Bundle Qt plugins and dependencies
6. Create AppImage with custom AppRun script
7. Upload as artifact

### AppRun Script
The AppRun script enables:
- Default GUI execution: `./appimage.AppImage` → runs tbc-analyse
- CLI tool passthrough: `./appimage.AppImage tool-name args` → runs any bundled tool

## Recovery Procedure

If workflow breaks:
```bash
# Get back to verified working state
git checkout 36973ee -- .github/workflows/build_linux_tools.yml
git commit -m "Restore working Linux workflow"
git push origin main

# Verify it works
curl -s "https://api.github.com/repos/harrypm/tbc-tools/actions/workflows" | grep "Build Linux tools"
```

## Workflow Format Lock

**CRITICAL FINDING:** The workflow file structure is completely locked. Any changes to:
- The build steps
- The environment variables
- The container configuration
- The job structure

...cause GitHub Actions to fail parsing the workflow name field.

Attempted: Replacing linuxdeploy with appimagetool
- Changed only env variables and build steps
- Kept name/on/jobs structure identical
- **Result:** GitHub Actions stopped recognizing the workflow (showed filename instead of display name)

### Why This Happens
GitHub's workflow parser has a very strict parser that appears to be tightly coupled to the specific YAML structure. Even minor changes to the implementation (steps, environment) seem to affect name field parsing.

### Current Working Version
Commit 36973ee contains the ONLY known working configuration:
- linuxdeploy + Qt6 plugins
- Oracle Linux 8 container
- DNF-based setup
- This exact structure must be preserved

### For Future Work
If AppImage improvements are needed, they must be made by:
1. Searching for other projects' working GitHub Actions workflows for AppImage
2. Starting from a completely different workflow file structure
3. Testing incrementally at each change
4. **Never** modifying the working 36973ee file

## HARD DEV NOTE - RELEASE WORKFLOW/UI CONTRACT (2026-06-23)

This repository now depends on a strict single-workflow release contract. Do not change this behavior without explicit confirmation.

### Required workflow files and entry points
- `.github/workflows/release.yml` is the only release entry point.

### Required `Release` manual UI fields
`release.yml` must keep `workflow_dispatch` with these inputs:
- `create_release` (boolean)
  - Description: `Bump version, create tag, and upload built assets`
- `version` (string)
  - Description: `Version to release when enabled (example: 0.6.0 or v0.6.0)`

Removing or renaming these inputs breaks the expected Actions modal and causes operator error.

### Required behavior
- If `create_release=false`: manual run is a build/sanity run only (no release upload).
- If `create_release=true`: `version` is required and must normalize to `vMAJOR.MINOR.PATCH`; workflow must update version files, commit, create/push tag, then build/upload release assets.
- Tag push matching `v*` must continue to run the release publish path automatically.

### Required release sequence (full release)
1. Run `Release` with `create_release=true` and `version` (`3.0.0` or `v3.0.0`).
2. Workflow updates version files, commits changes, creates/pushes release tag.
3. Workflow builds artifacts and uploads them to a published GitHub release for that tag.

### Verification checklist after any release-workflow edit
1. In Actions → `Release` → `Run workflow`, verify checkbox and version input appear exactly as above.
2. Run manual `Release` with checkbox off and confirm build-only path.
3. Run manual `Release` with checkbox on + version and confirm:
   - `flake.nix` and `vcpkg.json` are version-bumped
   - release tag is pushed
   - release assets upload to the versioned release

## HARD DEV NOTE - LD-ANALYSE METADATA EXPORT WINDOWING FIX (2026-04-04)

The `Tools -> Export Decode Metadata` action in `tbc-analyse` must behave as an integrated sub-window (same app/session behavior as Auto Audio Align), not as a separate detached application window.

### Root cause
- `tbc-analyse` launched `tbc-export-metadata` GUI with `QProcess::startDetached()`, which creates a separate app window/process lifecycle.

### Required behavior
- Metadata export UI is opened in-process from `tbc-analyse` and reused as a non-modal child window.
- It must show/raise/activate consistently and stay tied to the main app window behavior.

### Implementation now in place
- `src/tbc-analyse/mainwindow.cpp`:
  - Replaced detached process GUI launch with an owned/reused `MetadataExportDialog` instance.
  - Configures non-modal window flags consistent with other tool sub-windows.
  - Applies source directory/default metadata input before showing.
- `src/tbc-analyse/mainwindow.h`:
  - Added `MetadataExportDialog` forward declaration and member pointer.
- `src/tbc-analyse/CMakeLists.txt`:
  - Added `../tbc-export-metadata/metadataexportdialog.cpp/.h/.ui` to `tbc-analyse` target.
- `src/tbc-export-metadata/metadataexportdialog.cpp/.h`:
  - Added setters used by `tbc-analyse` integration:
    - `setDefaultInputFile(...)`
    - `setExportExecutablePath(...)`

### Validation
- Build verification passed for `tbc-analyse` and `tbc-export-metadata`.
- User confirmed real-world GUI behavior is fixed.

## HARD DEV NOTE - TBC-VIDEO-EXPORT PIXEL FORMAT + PADDING COMPATIBILITY (2026-05-04)

This section records the verified behavior for FFmpeg format selection, scaling, and codec-compatibility padding in `tbc-video-export`.

### Verified source of truth
- `src/tbc-video-export/src/tbc_video_export/process/wrapper/wrapper_ffmpeg.py`
- `src/tbc-video-export/src/tbc_video_export/opts/opt_validators.py`
- `src/tbc-video-export/src/tbc_video_export/common/enums.py`
- `src/tbc-video-export/tests/test_wrappers_ffmpeg.py`

### Pixel format resolution (`_get_profile_video_format`)
Resolution happens in this order:
1. Start from selected profile `video_format`.
2. If export is luma-focused (`LUMA`, `LUMA_4FSC`, `LUMA_EXTRACTED`) or two-step luma pass, force a GRAY format (`gray8` or `gray16le`) based on effective bitdepth.
3. If `--8bit/--10bit/--16bit` is provided, attempt format-family-preserving bitdepth remap via `VideoFormatType.get_new_format(...)`.
4. If explicit format alias is provided (`--yuv420/--yuv422/--yuv444/--gray`) and bitdepth is set, use that explicit family+bitdepth combination (except in two-step luma mode).

Validation rule:
- Setting a format alias without bitdepth is rejected (`--yuv420` etc. requires `--8bit/--10bit/--16bit`).

### Standard (D1) output
`--standard/--d1` outputs the D1 raster: 720 across, 576 / 486 lines down.

- Across it is the selected active area: `ProgramState.d1_raster` takes the TBC JSON's `activeVideoStart/activeVideoEnd` (where tbc-analyse saves a horizontal reframe), so nothing is added at the sides and the export matches tbc-analyse's boundary. The active area is about 52 µs where D1's 720 pixels are 53.33 µs, so PAL comes out about 2.6 % wide of strict Rec.601 geometry; that is the chosen trade (2026-12-09) against the black side bars of decoding the full 53.33 µs. Without an active area in the JSON the Rec.601 stretch is used: 132 / 122 sample periods after the sync edge, i.e. 173–1119 (946 samples) for PAL and 131–895 (764) for NTSC.
- `tbc-chroma-decoder` is given the samples with `--active_video_start/--active_video_end`, the picture lines with `--ffrl/--lfrl`, and `--pad 1`. Without a reframe the picture lines are the D1 lines, so it emits exactly the raster.
- A reframed range (`--ffrl/--lfrl`, else the TBC JSON's when it differs from the system default) is the picture. It keeps its place in the raster: the decoder adds the black lines around it with `--pad_top/--pad_bottom` (exact video black and neutral chroma; FFmpeg's `pad` writes 16-bit chroma as 0x8080, a slight tint). A range starting above the raster moves the raster up (frame lines first..first+576/486), which can flip the field order; `_effective_active_frame_lines` returns the raster, so `setfield` and the MXF line map follow. The decoder cannot go below the raster (its last frame line is capped at 620 / 525); lines past first+576/486 are dropped with a warning. `--ffll/--lfll` pass through unchanged.
- FFmpeg then only resamples the line to 720:
  - PAL/SECAM/MESECAM: `scale=720:576:flags=lanczos:interl=1,setsar=128/117`
  - NTSC/PAL-M: `scale=720:486:flags=lanczos:interl=1,setsar=10/11`
  - Web (deinterlaced) profiles get the same filter without `interl=1`: the filter also converts to the output pixel format, and after the deinterlacer the chroma is no longer interlaced.
- 525-line D1 is lines 21–263 and 283–525. The decoder default stops one line short (485 lines), so D1 starts at frame line 39 instead of 40. That line is in the second field, so the output is bottom field first.
- For the Rec.601 fallback the sync edge is taken as TBC sample 0 (625-line) or 2 (525-line), measured on ld-decode and vhs-decode captures (spread about ±2 samples).
- Validator rejects `--standard` with `--vbi`, `--full-vertical`, `--letterbox`, `--full-frame` and `--luma-4fsc`. `--output-padding` is ignored. A D10 profile keeps its own raster.
- tbc-analyse passes `--d1` for "D1 720x576/486" with Active Area framing, reframed or not (the line options go with it), and `--d1` plus `crop=720:480:0:4` for "SD 720x480".

### Codec-specific compatibility padding (`_get_chroma_alignment_filter`)
Compatibility padding is only auto-added for:
- H.264 family: `libx264`, `h264_*`
- H.265/HEVC family: `libx265`, `hevc_*`
- AV1 software encoders: `libsvtav1`, `libaom-av1`

Padding behavior is centered:
- Horizontal: `(ow-iw)/2`
- Vertical: `(oh-ih)/2`

Rules by pixel format:
- For `yuv420*`:
  - H.264 family: `pad=ceil(iw/2)*2:ceil(ih/4)*4:...` (height multiple-of-4 path)
  - others above: `pad=ceil(iw/2)*2:ceil(ih/2)*2:...`
- For `yuv422*`:
  - implementation currently pads to even width and even height:
    `pad=ceil(iw/2)*2:ceil(ih/2)*2:...`

Note:
- The `yuv422` comment says “needs even width”, but implementation also enforces even height. Treat implementation as authoritative unless intentionally changed.

### Filter ordering guarantees
Video filter order is:
1. `setfield=...`
2. profile filters
3. optional black-level override
4. optional standard scale/SAR
5. optional appended video filter
6. codec-compat pad (if any)
7. DAR adjustment (`setdar=16/9`) when required
8. `format=...`
9. `setparams=...`
10. optional `hwupload` for VAAPI

This ordering keeps DAR near the end so earlier scale/pad filters do not overwrite it.

### Verification run (2026-05-04)
Focused test cases were executed and passed for:
- standard scaling (`pal`, `ntsc`, `pal-m` alias)
- anamorphic+standard behavior
- full-frame codec auto-pad (`h264 420`, `h264_lossless 422`) and ffv1 no-auto-pad case
- bitdepth + format alias mappings (`yuv420/422/444`, `gray`, luma-only gray paths)

---

## DEV NOTE - EDIT TAB DETECTION: AUTO SEGMENT, FIRST/LAST FRAME (2026-12-11, branch tbc-seg-edit)

The Edit tab can make its segments from the picture: `src/tbc-analyse/pictureanalysis.*` (pure, tested by `testpictureanalysis`), `picturescan.*` (the reading thread) and the second row of controls in `editsegmentswidget.*`.

### What is measured (`PictureAnalysis::measureField`, one field of a frame)

- Lines: the active field lines less 3 at the top and 12 at the bottom (the head switch of a tape field).
- Column level: the lines are split into 8 bands; a column's level is the mean of the third brightest band. The band mean cancels the colour subcarrier, and dropping the two brightest bands keeps a dropout streak or tear from passing for picture in the porch.
- Edges: the first place, from the colour burst end and from the line end, where the level rises 3 IRE between the 6 samples before and the 6 samples after a 4-sample gap, and is still up 16 samples on. Neighbours are compared, not a fixed level, because the porch of a tape drifts by several IRE (a fixed blanking level gave edges that wandered by 10 samples on real VHS). The position is the half-height point, which does not depend on brightness. Real captures hold their edges within 3 samples for a whole recording, and differ by up to 13 samples between recordings.
- On the tape these were tuned on (a 1 h 19 min PAL VHS decode, a recording of off-air programmes), the left edge of the picture steps by about 3.5 samples (sometimes 2.6 or 6.5) at scene cuts, back and forth, in stretches of 30 to 45,000 frames. The right edge goes the same way by 0.4 to 4.5 samples at the same cuts, and also sits about 3 samples further in or out from one stretch to the next by itself (a wider or narrower picture: 911 to 922 samples against an active area of 922).
- History of the rule. A first version wanted both edges to move by the same amount: it missed half of the steps and put boundaries up to 20 frames late (or 300, where the step back read as a width change). The second (2026-12-14, `28c33a3`) took the left edge alone as the position: the boundaries were right, but each segment then had about 2 samples of black on the left and anything from 1 to 9 on the right, and flips whose right edge followed by under half a sample were dropped. The third (same day) is the one described below: the position is the middle of the two edges, and the offset centres the active area on it.
- Class, from 8-sample block means over the middle of the active area: static when adjacent lines correlate below 0.3 and the detail is over 8 IRE; black when the mean is under 5 IRE above black and under 0.5 % of blocks pass 15 IRE; picture otherwise. Static frames give no edges.
- The static test is checked on synthetic noise only: no capture of an unrecorded tape was at hand. If real static is missed, the correlation and detail thresholds are the place to look.

### How runs are found (`PictureAnalysis::analyse`)

- Content: from the first content frame that is followed by another to the last one that is preceded by another.
- Only samples with both edges count. A run keeps a reference (median of its latest 7 agreeing samples, so it follows a slow drift). A sample is compared with it (`compareEdges`) by how far each edge moved:
  - both edges within `kWidthChange` (8 samples) of the reference, or both moved the same way and differ by no more than the larger of the minimum shift and a quarter of the move, plus `kRightEdgeLag` (4 samples): the same position when the middle of the two moved by less than the minimum shift, else a shift. A picture narrower or wider about the same middle is the same position.
  - otherwise one edge is far from where it was without the other. Neither edge further in (so one is far further out): "wider", the reference itself was inside the picture. Else "other": dark content at an edge, which stays in the run and does not move its reference, unless it is in the position of a pending candidate, which it joins.
- A "wider" candidate that holds (as below) does not start a run: it replaces the run's reference and edges. Without it, a recording that starts on dark content (a fade in, a title on black) gave a reference inside the picture, everything after it read as "other", and nothing more was found; with a centred offset that run would also have been placed tens of samples off.
- A shifted sample is a candidate. A second sample in that position at least 12 frames later (or the first 12-frame span) makes it a run. A candidate seen once is checked, not believed: the frames 7 before and after it are asked for (`wantedRuns`), unless the samples around it leave under 12 frames for it. If they are not in that position too it was a dropout or a glitch and goes. Dropout frames and static do not make runs: static has no edges, and a dropout on the edges is a lone sample.
- Where a run ends is then put right (both by the distance to each run's reference, left and right edge added): its last samples that are nearer the next run's edges go to the next run (frames that did not differ enough to tell on their own), and the samples after it that are nearer its own stay with it (a cut where the picture takes a few frames to arrive: on the tape, 109440 to 109444 sit between the two positions and the cut is at 109445).
- Boundaries are bisected: between a run's last sample and the next sample (of any kind) the middle frame is asked for, which halves the gap each pass until the boundary is on its exact frame. The first and last frame of the content are bisected the same way (`wantedFirst`, `wantedLast`).
- When nothing more is wanted (the answer is final): a run shorter than the minimum goes to its neighbour, neighbouring runs that turn out to be one position are joined, and each run's `position` is the middle of its edges (the median over the run), in samples along the line. A run without edges takes the position of the run before it, or of the first run that has one. Positions were snapped to an earlier run's when close, to give flips the same two offsets; that cost up to a sample of black on one side and is gone.
- The Edit tab's offset for a run is `round(position - (activeVideoStart + activeVideoEnd - 1) / 2)`: an edge is the half-height point and sample n reaches from n - 0.5 to n + 0.5, so the area reaches from start - 0.5 to end - 0.5, and this makes the black on its two sides equal. It is absolute (against the global active area, which `MainWindow` hands to the widget with each frame shown), not relative to the frame the playhead is on as before. Checked on frame 71039 of the tape: 2 dark columns at the left and 5 at the right of the area by eye, 2.4 and 5.4 by the formula.
- The default minimum shift is 1 sample (it was 2 on the left edge): a move of 1 takes a sample of black from one side and gives it to the other. On the tape that gives 158 segments against 39, and the black on the two sides within 2 samples of equal on 92 % of the measured frames (median difference 0.5); at 2 it gives 18 segments and misses the flips the right edge hardly follows. The rest is the right edge moving within a segment and dark content.
- An export of 12 frames from every fourth of those segments has, column for column, the samples of the TBC from 3 before the moved area to 3 after it (928 wide for an area of 922). Measuring edges in the export itself is not a check: with 3 samples of porch the level to halve against is taken on the edge's own tail.
- `scanSource` is the loop (measure, analyse, measure what is wanted) for three scopes: `Whole` (a frame in `stride()` first, `frames / 400` capped at 25, then what is wanted), and `FirstFrame` / `LastFrame` (two frames at a time from the start going forward, or the end going backward, until the content and then its exact edge). `PictureScan` runs it on a thread with its own file handle and keeps the measures, so each scope reads only what an earlier one did not.
- `TBC_ANALYSE_DETECT_STRIDE` forces the stride; `TBC_ANALYSE_DETECT_DUMP=<file>` writes every measured frame (`frame,class,left,right`; class 0 picture, 1 black, 2 static) for looking at what the detection saw.
- On that tape a cold read of a field from the external drive takes about 12 ms, so reading cost dominates: the first and last frame take 2 and 23 frames (the end holds 386 frames of static), the whole tape about 5,600 frames (about 20 s cold, 7 s when cached).

### Timeline zoom (`SegmentTimeline`, 2026-12-14)

- The timeline shows `viewCount` frames from `viewFirst` (all of them until zoomed). `xAtFrame` is the left side of a frame and a frame takes the pixels up to the next one's, so blocks end at `xAtFrame(end + 1) - 1` and the playhead is drawn in the middle of its frame.
- Wheel: zoom by 1.5 a notch about the pointer; with Shift or sideways, move by an eighth of the view. Buttons under the timeline (`timelineZoomOutButton`, `timelineZoomInButton`, `timelineZoomAllButton`) zoom by 2 about the current frame; the scroll bar beside them (`timelineScrollBar`) is the view's first frame. The closest view is 20 frames. `setState` puts the current frame in the middle of the view when it leaves it. A new source is shown whole.
- The scroll bar is always there (disabled when everything is shown), so that zooming does not resize the picture above it.

### Tests

- `testpictureanalysis`: synthetic fields (shifted, dark edge, dropout streak, black with and without setup, static) and simulated tapes read through `scanSource` (content range from both ends and how few frames that reads, recordings, a picture flipping between two places with dropouts, each edge moving on its own, and what is not a shift: dark edges, a tape that starts on dark content, a picture narrower about the same middle, drift, bursts, static, lone odd frames).
- `scripts/test-export-e2e.py` case `gui-segments-auto`, fixture `pal_autoseg` (built at test time by `build_shifted_recordings`): presses Auto segment in the real app, checks the segments and their offsets (`AUTOSEG_CENTRE` for the capture as it is, which sits 2 samples left of the middle of its active area, and that plus the shift for the moved copy), and exports them.
- Checked by hand on real VHS captures joined into one file with a recording rolled 12 samples: the shifted recording exported pixel-identical to the unshifted one, and four unmodified captures gave no segments.

## DEV NOTE - MARKERS FROM SEGMENTS, MARKERS AS CHAPTERS (2026-12-15, branch tbc-seg-edit)

- Edit tab, second row: **Markers from segments** (`segmentMarkersButton`) emits `EditSegmentsWidget::markersRequested` with the segment starts. The main window writes them into the existing marker list (`UserMarkersJson`) as `Segment N`. A marker whose comment matches `^Segment \d+$` counts as made by the button and is replaced on the next press; any other marker stays, and one already on a segment start is kept in place of the new one.
- Nothing new for the jump itself: the skip buttons beside Play already go from marker to marker on a source without LaserDisc chapters (`on_endPushButton_clicked`, `on_startPushButton_clicked`). They stop playback when they jump.
- `tbc-export-metadata --ffmetadata` used to write only the first marker, as a chapter one frame long. It now writes every marker (`userMarkersFromVideoParameters`, shared with the CSV writer through `csv.h`), each running to the next chapter, with a `Start` chapter for what comes before the first one: a MOV chapter track has no gaps, so without it the first chapter read back as starting at 0.
- `--timecode-ranges` now applies to `--ffmetadata` (`writeFfmetadata` takes the ranges; `--start`/`--length` become one range). Chapters are clipped to each range and moved to the range's place in the output; pieces of one chapter that meet at a join are merged.
- Segmented export (`process/segments.py`): the concat demuxer drops chapters and the join took its metadata from part 1, so the joined file had part 1's chapters only. With `--export-metadata` the join now writes `chapters.ffmetadata` for the segments' ranges and maps it with `-map_chapters` (input 2, or 3 when a MOV timecode track is input 2). Global tags still come from part 1.
- The confirmation text is in the Edit tab's status label, not the status bar: `cursorStatus` is a permanent status bar widget with stretch 1, which leaves `statusBar()->showMessage()` no room, so the temporary messages elsewhere in the main window do not show either. Left as it is here.
- Tests: `scripts/test-export-e2e.py` `gui-segments-auto` presses the button and checks the slider's markers and the exported file's chapters; cli cases `chapters-markers`, `chapters-markers-mov`, `segments-chapters-mkv`, `segments-chapters-mov` (fixtures `pal_markers`, `pal_segments_markers`) check chapter titles and times with ffprobe.
- Checked by hand on a real VHS capture with 39 saved segments: the button gave 39 slider markers and the skip buttons stepped through them; four of its segments exported to MKV gave four chapters at 0, 2.4, 4.8 and 7.2 s.
