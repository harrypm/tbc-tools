# Log note - CVBS file input validated (2027-01-02)

User-confirmed: after trying tbc-analyse on ld-decode 8.0 `.cvbs` files on the Decode PC (build of
`576b4f1`), the user's answer was "It works". They had been asked to check the picture, colour and
dropout view of an NTSC (`CVBS_U10_4FSC`) and a PAL file, Save Metadata (`<name>.cvbs.db` appears,
the decoder's `<name>.meta` stays as it is) and the Export tab's audio track (`<name>_audio_0.wav`).

## Commit

`576b4f1` - Read ld-decode 8.0 CVBS files (.cvbs + .meta) as TBCs, on `main` @ `dec4de06`.

Full detail: `docs/prompt-logs/prompt_readme_cvbs-input_2027-01-02.md`.

## Validation

- Linux x86_64 (Decode PC, nix dev shell): ctest without the e2e suites 52/52 (serially), including
  the new `testcvbsfile`; `scripts/test-export-e2e.py` contract + cli + gui at full level 322/322;
  tbc-video-export pytest 39/39 (with the build's tools on PATH); CI guardrails pass.
- Real decodes (ld-decode 8.0 with and without `--tbc`, same RF): NTSC chroma output equal to the
  TBC's apart from 10-bit rounding (57-65 dB), PAL 34-36 dB low-pass (ld-decode resamples the PAL
  CVBS separately), VBI identical on every field, NTSC dropouts identical, PAL within 1-2 samples.
- tbc-analyse in real use: the user, on Linux (above).
- Not built or tested: Windows, macOS.

## Restore point

`docs/restore-points/cvbs-input-validated_2027-01-02.zip` holds the 30 source, script and doc files
the commit changed, as at `576b4f1` (made with `git archive`, so byte for byte the commit's blobs).
The paths start at the repository root. The six test fixtures (`src/tbc-video-export/tests/files/
ntsc_composite_u10.*`, `pal_composite_u10.*`, 2.4 MB of signal data) are left out; get them with
`git checkout 576b4f1 -- src/tbc-video-export/tests/files`. To restore, unzip at the repository root,
or run `git checkout 576b4f1 -- <path>...`.

```
.gitattributes
CMakeLists.txt
README.md
docs/Tools/ld-discmap.md
docs/Tools/tbc-analyse.md
docs/Tools/tbc-process-vbi.md
docs/prompt-logs/prompt_readme_cvbs-input_2027-01-02.md
scripts/test-export-e2e.py
src/ld-disc-stacker/main.cpp
src/ld-discmap/discmap.cpp
src/ld-discmap/main.cpp
src/library/CMakeLists.txt
src/library/tbc/cvbsfile.cpp
src/library/tbc/cvbsfile.h
src/library/tbc/sourcevideo.cpp
src/library/tbc/sourcevideo.h
src/library/tbc/tbcmetadata.cpp
src/library/tbc/tbcmetadata.h
src/library/tbc/testcvbsfile/CMakeLists.txt
src/library/tbc/testcvbsfile/testcvbsfile.cpp
src/tbc-analyse/mainwindow.cpp
src/tbc-analyse/tbcsource.cpp
src/tbc-analyse/tbcsource.h
src/tbc-chroma-decoder/main.cpp
src/tbc-dropout-correct/main.cpp
src/tbc-metadata-converter/jsonconverter.cpp
src/tbc-process-vbi/main.cpp
src/tbc-video-export/src/tbc_video_export/common/file_helper.py
src/tbc-video-export/src/tbc_video_export/opts/opts_parser.py
src/tbc-video-export/tests/test_file_helper.py
```

## Not covered

PAL-M, SECAM and TPG21/S16 CVBS files (refused with a message), writing CVBS files, and ld-decode
8.0's `.efm` with efm-decoder.
