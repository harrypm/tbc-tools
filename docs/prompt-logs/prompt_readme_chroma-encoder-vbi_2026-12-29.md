# Prompt README - tbc-chroma-encoder: any video file in, VITC and captions in the VBI, GUI and CLI

- Date: 2026-12-29
- Base: `main` @ 2a9fd684
- Result: `tbc-chroma-encoder` reads any file the bundled ffmpeg can open, places 4:3 video by Rec. 601
  timing, and writes the source's timecode as VITC and its CTA-608 captions on line 21 (NTSC) / 22 (PAL).
  A drag-and-drop window in the same binary has every option, and runs the CLI for each file.
  Fixes #31.

## User input (prompts)

> Improve tbc-chroma-encoder, look at the current issue ticket.
>
> I want clean, drag drop any 4:3 video file especially ones with timecode and closed captions to be
> converted into embedded VBI streams.
>
> This should be fully selectable in a basic GUI, and fully CLI.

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
- Captions: `--cc-file` SCC, A/53 user data (lavfi `movie` + `subcc`), a QuickTime/MP4 c608 track, or
  `<input>.scc` beside the input; per-field FIFOs timed to the output. A caption packet without a
  timestamp follows the one before it.
- `vbigenerator.cpp/.h` (new): VITC per ITU-R BR.780-2 and CTA-608 Table 2 waveforms.
- `main.cpp`: new options `--gui`, `--aspect`, `--field-order`, `--vitc`, `--vitc-lines`,
  `--timecode-start`, `--cc`, `--cc-file`, `--frames`, `-t/--threads`, `--process-vbi`, `--dry-run`;
  `-f/--system auto|pal|ntsc`. Media input writes `<input>.tbc` by default.

## GUI (`encoderdialog.cpp/.h`)

- Opens with no arguments or `--gui`; on Windows, files dropped on the exe in Explorer open it with
  them queued.
- Drop video files anywhere on the window; a dropped `.scc` sets the SCC file. Every CLI option is in
  the window; the selected file shows the `--dry-run` report and the exact command line.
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

Not yet validated: a Windows build, and the window in real use.

## Commands

```bash
nix develop -c cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DLDCHROMA_ENABLE_CUDA=OFF -DBUILD_TESTING=ON
nix develop -c ninja -C build tbc-chroma-encoder testvbigenerator tbc-process-vbi tbc-export-metadata tbc-chroma-decoder
nix develop -c ctest --test-dir build -R "^(testvbigenerator|chroma-ntsc-rgb|chroma-ntsc-ycbcr|chroma-pal-rgb|chroma-pal-ycbcr|chroma-encoder-vbi)$" --output-on-failure
```
