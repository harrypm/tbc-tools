# Log note - tbc-chroma-encoder window validated (2026-12-30)

User-confirmed: after using the Windows build of `bfa5cab6` (local runner, run #7) on their own files,
the user's answer was "looks good". They had been asked to try: dropping their upscaled `.mov`, the
Caption file set to the original MKV with a Frames limit, and the new Output mode and Metadata boxes.

## Branch state

Branch `chroma-encoder-vbi`, from `main` @ `2a9fd684`:

1. `f9ec490c` - any video file in, VITC and CTA-608 captions in the VBI, GUI and CLI (fixes #31)
2. `c6bdb548` - dry run states the VITC and caption sources, quieter `--process-vbi`
3. `de7d1456` - text subtitles as CTA-608 pop-on captions
4. `bfa5cab6` - S-Video or composite output, JSON or SQLite metadata

Full detail: `docs/prompt-logs/prompt_readme_chroma-encoder-vbi_2026-12-29.md`.

## Validation

- Linux (decode-station, nix dev shell, ffmpeg 7.1.1): ctest 6/6 (`testvbigenerator`, the chroma
  round trips decoding through the JSON metadata), `scripts/test-encoder-vbi` 98 checks, 0 failures.
- Windows x86_64 (local Forgejo runner, run #7): `scripts/test-encoder-vbi` against the packaged
  release folder with its bundled ffmpeg 8.0.1, 98/98; the window opens and closes cleanly.
- The window in real use: the user, on Windows (above).
- Not built or tested: macOS.

## The frame-limited encode that had no captions (not a bug)

The upscaled ProRes `.mov` has one video stream and no subtitle, caption or timecode track (ffprobe
and MediaInfo), so its TBC had no captions and no VITC; `--dry-run` reports "Caption sources: none
found". With the original MKV (or a subtitle file) as the Caption file and `--frames`, every caption
inside the range is embedded on its frame. The encoder now says so: the Selected file pane names what
the Caption file can be, and a frame-limited encode reports how many captions fall inside the range.

## Restore point

`docs/restore-points/chroma-encoder-vbi-gui-validated_2026-12-30.zip` holds the 21 files the branch
changed, as at `bfa5cab6`. The paths start at the repository root and the files have LF line endings;
each was checked against the commit's blobs. To restore, unzip it at the repository root, or run
`git checkout bfa5cab6 -- <path>...`.

```
docs/Tools/tbc-chroma-encoder.md
docs/prompt-logs/prompt_readme_chroma-encoder-vbi_2026-12-29.md
scripts/test-chroma
scripts/test-encoder-vbi
src/tbc-analyse/tbcsource.cpp
src/tbc-chroma-decoder/decoderpool.cpp
src/tbc-chroma-decoder/encoder/CMakeLists.txt
src/tbc-chroma-decoder/encoder/encoder.cpp
src/tbc-chroma-decoder/encoder/encoder.h
src/tbc-chroma-decoder/encoder/encoderdialog.cpp
src/tbc-chroma-decoder/encoder/encoderdialog.h
src/tbc-chroma-decoder/encoder/main.cpp
src/tbc-chroma-decoder/encoder/mediainput.cpp
src/tbc-chroma-decoder/encoder/mediainput.h
src/tbc-chroma-decoder/encoder/ntscencoder.cpp
src/tbc-chroma-decoder/encoder/ntscencoder.h
src/tbc-chroma-decoder/encoder/palencoder.cpp
src/tbc-chroma-decoder/encoder/palencoder.h
src/tbc-chroma-decoder/encoder/testvbigenerator/testvbigenerator.cpp
src/tbc-chroma-decoder/encoder/vbigenerator.cpp
src/tbc-chroma-decoder/encoder/vbigenerator.h
```

## After this point

The application icon, the Linux desktop entry and the encoder's user docs came next, in the commit
after this note. They are not part of the validated state.
