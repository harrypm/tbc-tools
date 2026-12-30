# Prompt README - tbc-chroma-encoder: any video file in, VITC and captions in the VBI, GUI and CLI

- Date: 2026-12-29
- Base: `main` @ 2a9fd684
- Result: `tbc-chroma-encoder` reads any file the bundled ffmpeg can open, places 4:3 video by Rec. 601
  timing, and writes the source's timecode as VITC and its CTA-608 captions on line 21 (NTSC) / 22 (PAL).
  A drag-and-drop window in the same binary has every option, and runs the CLI for each file.
  Text subtitles (a track of the file, or a subtitle file) become CTA-608 pop-on captions.
  Output is a composite or an S-Video (luma + `_chroma.tbc`) TBC, with JSON (default) or SQLite
  metadata. The window has its own icon, and a how-to guide.
  Fixes #31.

## User input (prompts)

> Improve tbc-chroma-encoder, look at the current issue ticket.
>
> I want clean, drag drop any 4:3 video file especially ones with timecode and closed captions to be
> converted into embedded VBI streams.
>
> This should be fully selectable in a basic GUI, and fully CLI.

Later, asked whether text subtitle tracks (SRT, ASS, MP4 timed text, WebVTT) should become CTA-608
pop-on captions, with a GUI/CLI option to pick the track: "Yes, add it".

2026-12-30, after trying the Windows build:

> also make metadata export mode JSON by stock and also have a .DB option and have S-Video and
> CVBS/Composite output modes in defined boxes
>
> also my closed captions conversion for a range limited export is not embedding

2026-12-30, after trying the next Windows build (the window confirmed in real use):

> looks good, it needs an icon though then commit and push and add docs for it

and, while the icon was being drawn: "keep the monitor frame design". Shown a first icon that drew
a monitor of its own: "Icon is not finished I said keep original frame you made a new one??" (the
original frame: tbc-analyse's).

## Issue #31 (undecoded colour at the right edge of encoder TBCs)

Two halves:

- Decoder: `applyFullFrameDecodeBounds` (`tbc-chroma-decoder/decoderpool.cpp`,
  `tbc-analyse/tbcsource.cpp`) cut the decode window short of the active area the TBC declares. It
  now never ends before `activeVideoEnd` or starts after `activeVideoStart`, so TBCs already made by
  the old encoder (active video to sample 905 of 910) decode to the edge.
- Encoder: the NTSC line origin moved 16 samples earlier (0H at sample 0.367, burst 76-112, active
  131-889), as in ld-decode TBCs. Levels are relative to blanking; 7.5 IRE setup only on picture lines
  that carry no VBI data; `blanking16bIre` is written (NTSC 0x3C00, PAL 0x4000).

## Encoder

- `mediainput.cpp/.h` (new): ffprobe + an ffmpeg rawvideo pipe, always the ffmpeg/ffprobe shipped
  beside the tools (`TBC_TOOLS_APP_BIN_DIR`, the app dir, `../bin`, `../MacOS`, `../Resources/bin`;
  PATH only in a dev shell). SD video of the output system is placed sample-exact by Rec. 601 timing;
  other sizes go into the 4:3 area (`--aspect auto|fit|crop|stretch`). Field order from the file
  (overridable). Rate plan: frame for frame, 0.1% slow, 2:3 pulldown, 25 Hz film, or field resampling.
- Timecode, best first: `--timecode-start`; DV subcode per frame; per-frame SMPTE 12M or MPEG-2 GOP
  timecode; then video stream / tmcd track / container tags.
- MPEG-2 GOP timecode: ffmpeg's decoder gives a GOP's timecode to the frame it outputs while reading
  the GOP header, which is the previous frame unless the stream is low delay. GOP timecodes are moved
  `has_b_frames` frames later, except the first when it was kept. The next GOP timecode decides
  that: it is j + delay frames on if the first was kept, j if the next frame's GOP header replaced it
  (intra-only video).
- Captions, best first: `--cc-file` (SCC, or text subtitles), `--cc-subtitles <n>`, A/53 user data
  (lavfi `movie` + `subcc`), a QuickTime/MP4 c608 track, `<input>.scc` beside the input, then
  `<input>.srt/.ass/.ssa/.vtt` beside it, then the input's best text subtitle track (`--cc-subtitles
  auto`); per-field FIFOs timed to the output. A caption packet without a timestamp follows the one
  before it.
- `vbigenerator.cpp/.h` (new): VITC per ITU-R BR.780-2 and CTA-608 Table 2 waveforms.
- `main.cpp`: new options `--gui`, `--aspect`, `--field-order`, `--vitc`, `--vitc-lines`,
  `--timecode-start`, `--cc`, `--cc-file`, `--cc-subtitles`, `--frames`, `-t/--threads`,
  `--process-vbi`, `--dry-run`; `-f/--system auto|pal|ntsc`. Media input writes `<input>.tbc` by
  default.

## GUI (`encoderdialog.cpp/.h`)

- Opens with no arguments or `--gui`; on Windows, files dropped on the exe in Explorer open it with
  them queued.
- Drop video files anywhere on the window; a dropped caption or subtitle file (`.scc`, `.srt`, `.ass`,
  `.ssa`, `.vtt`) sets the caption file. Every CLI option is in the window; the selected file shows
  the `--dry-run` report and the exact command line. The Subtitles list (`--cc-subtitles`) names its
  numbers after the selected file's tracks.
- Runs the same binary's CLI for each file. In the Linux AppImage and arm64 folder packages, tools
  start through a loader wrapper, so the window runs `$TBC_TOOLS_APP_BIN_DIR/tbc-chroma-encoder`
  there instead of the running file (which is the loader).
- Files, options and the selected-file pane scroll on small screens; progress, log and buttons stay
  in view.
- Theme via `ThemedApplication`, then `tbc::ui::enforceInputWidgetContrast`.

## Tests

- `testvbigenerator` (unit): the real encoder's VBI lines read back by `VitcDecoder` and the cc608
  slicer: NTSC, NTSC-J, PAL line-locked, PAL subcarrier-locked.
- `chroma-encoder-vbi` (ctest, `scripts/test-encoder-vbi`): encode -> `tbc-process-vbi` ->
  `tbc-export-metadata` (timecode CSV, SCC), compared with the source:
  - DV with subcode timecode across a drop-frame minute; `--frames` and `--timecode-start`.
  - MPEG-2 with GOP timecode and injected A/53 captions.
  - Intra-only MPEG-2, with a GOP header on every frame and on every 12th frame.
  - MOV with a tmcd track at 25 Hz across midnight.
  - 720p59.94 letterboxed with an SCC sidecar and `--vitc on`.
  - Subtitle tracks and files as pop-on captions (see below).

Results on a local Linux build host (`nix develop`, ffmpeg 7.1.1, `-DLDCHROMA_ENABLE_CUDA=OFF`):
ctest 6/6 passed (chroma-ntsc-rgb, chroma-ntsc-ycbcr, chroma-pal-rgb, chroma-pal-ycbcr,
testvbigenerator, chroma-encoder-vbi), 35 end-to-end checks, 0 failures. Window checked in screenshots
on Xvfb (1920x1080 dark theme, 1366x768 light theme).

Real file: an NTSC DVD-sourced anime episode in MKV (ffprobe and MediaInfo: H.264 High 10, 4:2:0
10-bit, 704x480, 10:11 pixel aspect, progressive 23.976 Hz, no timecode, text subtitles only). A
28.65 s cut became 855 frames by 2:3 pulldown, placed by Rec. 601 timing; with `--vitc on`, VITC read
back from the signal on all 855 frames (00:00:00:00 to 00:00:28:14). Frames decoded back with
`tbc-chroma-decoder -f ntsc3d` match the source pictures and colours, and output frame 450 shows
source frame 360 (both 15.015 s).

Follow-ups from that run: `--dry-run` (and so the window's file pane) now says where the VITC and
captions will come from, and `--process-vbi` shows only tbc-process-vbi's warnings and closing line
(its progress lines ran to hundreds per file).

## Text subtitles as pop-on captions (`readSubtitleCaptions` in `mediainput.cpp`)

- ffmpeg turns any text subtitle format into ASS (`-copyts -map 0:<stream> -c:s ass -f ass pipe:1`),
  read for styles (italic, alignment) and events. Tags: `\i`, `\r`, `\an`/`\a` alignment, `\p`
  drawings (left out); `\N` breaks, `\h` spaces. A track's times are on the video's clock (first frame
  = 0); a file's from the start of the video.
- Overlapping subtitles are shown together, the earlier first, without repeated lines. Rows of 32
  columns broken between words; at most 4 rows on screen (longer ones are shown in parts sharing the
  time); bottom rows end at row 15, top from row 1, middle around row 8; centred (or left/right) on
  the 4-column PAC indents.
- Italics by word: mid-row codes (0x11 0x2E on, 0x11 0x20 off) take the place of a space where
  possible; a word's punctuation follows its letters, and a space between two italic or two upright
  characters takes theirs, so italics cost no extra columns.
- Characters: the standard set, special (0x11 0x3x) and extended (0x12/0x13, after a fallback
  character) sets; typographic quotes/dashes become plain; accented letters the sets lack become
  their letter, anything else `?` (counted in a warning).
- Sending: RCL, ENM, PACs and characters into hidden memory while the caption before is shown,
  starting just before the subtitle so End Of Caption lands on its first frame; EDM when a gap of 3
  frames or more follows. Control codes are sent twice, with a null pair between identical codes in a
  row. A caption that cannot be loaded in time is shown late, or left out if it would show for less
  than min(1/3 s, half its time); both are reported.
- Erase and End Of Caption codes follow an empty frame. tbc-export-metadata starts a new SCC line
  after any frame without data, and ffmpeg's SCC reader times every code on a line by the line's
  timecode: an EDM inside a loading run was read by ffmpeg at the start of the run, ending the caption
  before early (found by decoding the test output with ffmpeg; a real decoder was not affected).
- `--cc-subtitles auto|off|<n>` (tracks numbered from 1, as `--dry-run` lists them); auto prefers a
  complete track over a forced-only one, then English, then SDH, then the default. Bitmap subtitles are
  listed as pictures that cannot become captions. `--dry-run` lists the tracks and the caption plan.

Tests added to `chroma-encoder-vbi`, read back by a CTA-608 pop-on decoder in the test (`decode_608`:
text, rows, italics, the frames each caption is shown and cleared on, centring, an empty frame before
each EDM/EOC):

- `mkv-subtitles`: an MKV with a Spanish ASS track (italic style, accents, inverted marks, the default)
  and an English SRT track: auto picks English; `--cc-subtitles 1` Spanish; `off`; `3` is refused by
  `--dry-run` and the encode; `--cc-file styled.ass` beats the tracks (top rows, `\N`, wrapping, a
  drawing, an overlap shown together).
- `mp4-text`: an MP4 timed text track and a WebVTT file beside the MP4 (the file wins under auto;
  `--cc-subtitles 1` takes the track).

Results on the same build host: ctest 6/6 passed, 65 end-to-end checks, 0 failures. ffmpeg's own
CTA-608 decoder, run on the test output, gives the same text, italics, rows and times. Real file (the
same episode, first 100 s): 12 subtitles became 12 captions from each track, every caption's words
exactly as the subtitles on screen, every one on its first frame; the Spanish track's italics and
accents carried. Whole tracks: English 233 subtitles, 233 captions (1 shown 7 frames late); Spanish
213 subtitles, 214 captions.

Windows x86_64 build (the repo's Windows workflow on a local runner): the end-to-end suite run
against the packaged release folder, with its bundled ffmpeg 8.0.1, passed 65/65 checks; the window
opens.

Not yet validated: the window in real use.

## Output mode, metadata format, and a frame-limited encode without captions (2026-12-30)

The frame-limited encode with no captions: an upscaled 23.976 Hz ProRes .mov (one video stream, per
ffprobe and MediaInfo: no subtitle, caption or timecode track) encoded to PAL with 1000 frames. Its
TBC had no captions and no VITC in any of its 2000 fields (tbc-process-vbi run on it again into a
scratch copy of its metadata), as `--dry-run` predicts for that file: "Caption sources: none found".
The subtitles were in the original MKV, not the upscale. The same file with a caption file and
`--frames` captions correctly: every caption inside the range on its frame, the 4% PAL speed-up
applied, italics kept, the caption after the range left out. That holds whether the caption file is an
SRT or an MKV whose first subtitle track is used. Changes from it:

- `--dry-run` (the window's Selected file pane) says, when nothing can be captioned, that `--cc-file`
  takes an SCC or subtitle file, or a video file with text subtitles. The window's caption file dialog
  offers video files.
- With `--frames`, the subtitle caption report says how many captions are shown within the frames
  encoded, or the frame the first is shown on when none are.

Output mode and metadata format:

- `--output-mode cvbs|svideo` (also `composite`, `yc`): S-Video writes luma with syncs and VBI to the
  TBC and chroma to `<output>_chroma.tbc` (as vhs-decode names it); naming a chroma file still
  selects it, and naming one with `cvbs` is an error. The window has an **Output mode** box (CVBS /
  Composite, S-Video (Y/C)) in place of the separate-chroma checkbox.
- `--metadata-format json|db`, JSON by default: `<output>.json` or `<output>.db` (both through
  `TbcMetaData::write`, which picks by extension). The window has a **Metadata** box. tbc-process-vbi
  is given the metadata file (`--input-metadata`) rather than finding it.
- Tools that find metadata themselves try both `.db` and `.json`, in different orders, and take a
  `<name>_chroma.tbc` beside `<name>.tbc` as its chroma. The encoder therefore removes, after writing
  the new metadata, what an earlier encode to the same TBC left: the other format's metadata, and a
  `<stem>_chroma.tbc` it did not write. It reports each; `--dry-run` names them ("Output files: ...;
  removes ..."), first in its report; the window asks before encoding.
- `scripts/test-chroma` also cleans `.tbc.json`.

Tests: new `output-files` case (PAL, an SRT beside the video, so also the first PAL caption test, on
line 22): the defaults (one composite TBC, JSON metadata with numberOfSequentialFields = 100 fields),
S-Video (VITC and captions read back from the luma TBC; luma + chroma - 0x7FFF equal to the
composite TBC, or 1 below from each being truncated, on all 643048 compared samples of the first frame
(the rest sit at the 0x0100 floor: syncs); the chroma TBC carries the colour), a composite encode
removing the chroma TBC left over, SQLite metadata removing the JSON left over, `--frames 20` before
the first caption, and the `cvbs` + chroma file error. The other cases now read JSON metadata.
Results: ctest 6/6 (the chroma round-trips decode through the JSON metadata), 98 end-to-end checks,
0 failures. Window checked on screenshots (dark 1920x1080, light 1366x768). Windows x86_64 build of
this commit (local runner): the end-to-end suite against the packaged release folder, with its bundled
ffmpeg 8.0.1, passed 98/98; the window opens and closes cleanly.

## Icon, docs and restore point (2026-12-30)

The user confirmed the window in real use ("looks good") on the Windows build of `bfa5cab6`. Restore
point for that state: `docs/fix_notes/log_note_chroma-encoder-vbi-gui-validated_2026-12-30.md` and
`docs/restore-points/chroma-encoder-vbi-gui-validated_2026-12-30.zip` (the 21 files the branch
changed, as at `bfa5cab6`, each checked against the commit's blobs).

Icon (`src/tbc-chroma-decoder/encoder/Graphics/`):

- `make_icon.py` (Python standard library) makes it from tbc-analyse's icon: tbc-analyse's monitor,
  pixel for pixel, at each of its sizes (16, 32, 64, 128, 256), with a new picture on the screen:
  colour bars above the composite waveform of one line of them (sync, burst, and each 75% bar's luma
  step with its chroma envelope, under its bar), in the colours of tbc-analyse's screen (background,
  graticule, trace, envelope). It finds the screen in each image (16: x 2-13, y 2-9; 64: x 8-55,
  y 8-41; 256: x 30-225, y 30-171) and draws the picture for that size. tbc-analyse's 128 and 256
  images are drawn separately, not enlarged from the 64, with 1 px lines at 128 and 2 px at 256, so
  the 256 picture is drawn at 128 and doubled; their rounded screen corners are kept. It writes
  `<size>-encoder.png` and `appicon.ico` (the five sizes as PNG images).
- The window: `tbc-chroma-encoder.qrc` (`qt_add_resources`; the root CMakeLists has no AUTORCC) and
  `QGuiApplication::setWindowIcon`, the desktop theme's `tbc-chroma-encoder` icon first, as
  tbc-analyse does. `setDesktopFileName` so Wayland desktops match the window to the desktop entry.
- Windows: `appicon.rc` (`IDI_ICON1`), the executable's icon in Explorer, which Qt also uses for its
  windows.
- Linux (`UNIX AND NOT APPLE`): the icons installed under `share/icons/hicolor/<size>/apps` and
  `install/tbc-chroma-encoder.desktop` under `share/applications` (`Exec=tbc-chroma-encoder --gui
  %F`). It has no `MimeType=` line, so installing it cannot make the encoder a default handler for
  video files. The Linux bundles copy the install's `share/` folder.
- The macOS app bundle keeps tbc-analyse's icon for the bundle; the encoder's window and Dock icon
  come from `setWindowIcon`.

Docs: `docs/How-to-guides/Encoding-video-files-to-TBC.md` (new; in `.pages`), a step-by-step guide to
the window with two screenshots (`docs/Tools/assets/tbc-chroma-encoder_Main_Window.png`,
`..._Encode_finished.png`: the window under Xvfb on two demo files at neutral paths, then after a real
encode of both); the tool docs' GUI section (the screenshot, double-clicking on Windows, the Linux
menu entry, the guide); and a tbc-chroma-encoder entry in the README's tool list.

Results: decode-station build, ctest 6/6, 98 end-to-end checks, 0 failures. Installing the encoder's
directory into a scratch prefix gives the binary, the five icons (identical to the sources) and the
desktop entry, which `desktop-file-validate` passes. Under Xvfb the window's `_NET_WM_ICON` holds the
icon at 16 to 128 px, read back and viewed (xprop does not print the 256 px one, which is too large
for its output). Windows x86_64 build of this commit (local runner): the executable's `IDI_ICON1`
holds the five images byte for byte as `appicon.ico` has them; the open window's icons (`WM_GETICON`
small and big, the window class icon) are the new icon, shown in its title bar; the end-to-end suite
against the packaged release folder passed 98/98.

## Commands

```bash
python3 src/tbc-chroma-decoder/encoder/Graphics/make_icon.py
nix develop -c cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DLDCHROMA_ENABLE_CUDA=OFF -DBUILD_TESTING=ON
nix develop -c ninja -C build tbc-chroma-encoder testvbigenerator tbc-process-vbi tbc-export-metadata tbc-chroma-decoder
nix develop -c ctest --test-dir build -R "^(testvbigenerator|chroma-ntsc-rgb|chroma-ntsc-ycbcr|chroma-pal-rgb|chroma-pal-ycbcr|chroma-encoder-vbi)$" --output-on-failure
```
