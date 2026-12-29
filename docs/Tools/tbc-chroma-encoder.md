## tbc-chroma-encoder

This application does the opposite of tbc-chroma-**de**coder. It turns video into PAL or NTSC composite video and writes it as a TBC file, with VITC timecode and CTA-608 closed captions inserted into the vertical blanking interval (VBI) when the source has them.

The input can be:

- **Any video file the bundled ffmpeg can read** (DV, MPEG-2, H.264, ProRes, MXF, MOV, MKV, ...). The encoder converts it to the composite raster itself: no ffmpeg pipeline is needed. Timecode and captions carried by the file become VITC and line 21 (NTSC) or line 22 (PAL) data in the TBC.
- **Raw RGB48 or YUV444P16 frames** of the active area (758x486 for NTSC, 928x576 for PAL), as before: from a file named `.rgb`/`.yuv`, from standard input (`-`), or with `-p`/`--input-format`.

Uses include turning tape transfers, broadcast captures or edited programmes back into TBCs for the tbc-tools pipeline, generating test material with known timecode and captions, and calibrating decoders: with a separate chroma TBC (see below) you get the "ideal" output a chroma filter should produce.


## GUI

Run `tbc-chroma-encoder` with no arguments, or with `--gui`, to open the encoder window. On Windows you can also drop video files onto `tbc-chroma-encoder.exe` in Explorer: the window opens with them queued.

- Drop video files anywhere on the window (or use **Add files...**). Each is encoded in turn to `<name>.tbc` beside it, or into the chosen output folder. A dropped `.scc` file becomes the **SCC file** (`--cc-file`) instead of joining the queue.
- Every command-line option is in the window. Selecting a file shows what it holds and how it will be converted (the `--dry-run` report), and the exact command line the window will run.
- Progress and the encoder's log are shown for each file. Existing outputs are only overwritten after you confirm.
- **Read the VBI back with tbc-process-vbi** (on by default) fills the TBC's metadata with the VITC and captions decoded from the signal, as for a real capture.

The window runs the same binary's command-line mode for each file, so a GUI encode and a command-line encode with the same options produce the same TBC.


## Command line

```
tbc-chroma-encoder [options] <input> [<output TBC>] [<output chroma TBC>]
```

For a video file the output defaults to `<input name>.tbc` beside it. Raw input needs an output name. If you give a chroma TBC name, the output is split the way vhs-decode does: syncs, luma and VBI data go in the main TBC and chroma in the chroma TBC.

Examples:

```
# A DV or MPEG-2 capture with timecode and captions: NTSC or PAL is chosen
# from the frame rate, VITC and captions are inserted automatically
tbc-chroma-encoder --process-vbi tape01.dv

# S-Video (separate luma and chroma TBCs)
tbc-chroma-encoder programme.mxf programme.tbc programme_chroma.tbc

# 16:9 HD to a 4:3 NTSC picture, cropped to fill rather than letterboxed,
# with captions from an SCC file and timecode starting at 01:00:00;00
tbc-chroma-encoder --system ntsc --aspect crop --cc-file programme.scc --timecode-start "01:00:00;00" programme.mp4

# See what a file holds and how it would be converted (picture, frame rate,
# and where the VITC and captions would come from), without encoding
tbc-chroma-encoder --dry-run programme.mov

# Raw frames, as earlier versions required
ffmpeg -i INPUT.mkv -an -vf "scale=758:480,pad=758:486:0:3" -pix_fmt yuv444p16 -f rawvideo - | tbc-chroma-encoder -p yuv -f ntsc - OUTPUT.tbc
ffmpeg -i INPUT.mkv -an -vf "scale=928:576" -pix_fmt yuv444p16 -f rawvideo - | tbc-chroma-encoder -p yuv -f pal - OUTPUT.tbc
```


## How a video file is converted

### Video system and frame rate

With `--system auto` (the default) 25 and 50 Hz video becomes PAL, and 29.97/59.94 Hz video and the film rates become NTSC; anything else goes to whichever field rate is closer.

| Source | NTSC output | PAL output |
| --- | --- | --- |
| 29.97 Hz | frame for frame | fields resampled |
| 30 Hz | frame for frame, played 0.1% slow | fields resampled |
| 59.94 / 60 Hz progressive | each frame becomes a field | fields resampled |
| 23.976 / 24 Hz | 2:3 pulldown | played at 25 Hz (4% fast) |
| 25 Hz | fields resampled | frame for frame |
| 50 Hz progressive | fields resampled | each frame becomes a field |
| other | fields resampled to 59.94 Hz | fields resampled to 50 Hz |

Where the rate is unchanged, interlaced sources keep their fields: the source field order (`--field-order`; by default as the file is flagged, otherwise BFF for DV and 480/486-line SD, TFF for 576-line SD, and progressive for anything else) decides which field lands in the TBC's first field. Resampled fields are made by deinterlacing (bwdif) and re-interlacing. Timecode and captions are carried frame for frame wherever the conversion is frame for frame.

### Picture placement

- **Standard-definition video of the output system** (720 or 704 wide; 480 or 486 lines for NTSC, 576 for PAL; D10/IMX 512/608-line frames have their VBI rows dropped) is placed sample-exact by Rec. ITU-R BT.601 timing: the 720-sample digital line starts 122 (525-line) or 132 (625-line) 13.5 MHz samples after the leading edge of sync.
- **Anything else** fills the 4:3 picture (704 Rec. 601 samples by 480 or 576 lines) according to its display aspect ratio and `--aspect`:
  - `auto` (default): 4:3 sources fill the picture; others are fitted inside it. Anamorphic 16:9 SD stays anamorphic, and the TBC is flagged widescreen.
  - `fit`: letterbox or pillarbox.
  - `crop`: fill the picture, cropping the excess.
  - `stretch`: fill the picture, distorting it (anamorphic; flagged widescreen when the source is wider than 3:2).

Scaling uses Lanczos at full chroma resolution, field by field for interlaced material, to limited-range Rec. 601 Y'CbCr (HD with no colour information is taken as Rec. 709).

### Timecode (VITC)

With `--vitc auto` (the default) VITC is inserted when the source has timecode; `--vitc on` always inserts it (counting from 00:00:00:00 if there is no timecode), `--vitc off` never. Sources, best first:

1. `--timecode-start HH:MM:SS:FF` (`;` before the frames for drop frame): counts on from that time.
2. DV subcode timecode, read for every frame (breaks between recordings are kept).
3. Per-frame timecode the decoder reports: SMPTE 12M (for example H.264 SEI), or MPEG-2 GOP timecode, counted on through each GOP.
4. A timecode tag: on the video stream, a QuickTime/MP4 timecode track, or the container; counted on from the first frame.

Per-frame timecode (2 and 3) is only used when the conversion is frame for frame; otherwise the first frame's time is counted on. Timecode from a source at another nominal rate keeps its hours, minutes and seconds, with the frame number scaled. Drop-frame counting applies only to NTSC output.

VITC follows Rec. ITU-R BR.780-2: 90 bits of 1/(115 fH) with 200 ns edges, starting 10.0 µs (525-line) or 11.2 µs (625-line) after the leading edge of sync, a one at 80 IRE (525-line) or 550 mV (625-line), the field mark set in the second field, and the CRC. It goes on field lines 14 and 16 (NTSC) or 19 and 21 (PAL), or the lines given with `--vitc-lines`.

### Closed captions (CTA-608)

With `--cc auto` (the default) captions are inserted when the source has them; `--cc on` always inserts the caption line (null characters if there are no captions), `--cc off` never. Sources, best first:

1. `--cc-file` with a Scenarist SCC file.
2. ATSC A/53 captions embedded in the video (MPEG-2 picture user data, H.264/HEVC SEI; ffmpeg also converts DVD line 21 user data).
3. A QuickTime/MP4 CEA-608 track (c608).
4. A Scenarist SCC file beside the input with the same name (`<input name>.scc`).

SCC times are taken on the video's timecode when they start at or after it, otherwise from 00:00:00:00. Both fields' data is carried (CC1/CC2/T1/T2 in field 1, CC3/CC4/T3/T4/XDS in field 2). When the frame rate changes, null padding is dropped so captions stay in time, and gaps are filled with nulls.

The waveform follows ANSI/CTA-608-E Table 2: a 7-cycle clock run-in starting 10.5 µs after the leading edge of sync, then the start bits and the two bytes as given (odd parity included) at 32 fH, 50 IRE for a one, with 240 ns edges, on line 21 of both fields (NTSC). PAL output carries the same waveform on line 22.

### Metadata

The encoder writes the TBC's `.tbc.db` with the video parameters and field list. Add `--process-vbi` (on by default in the GUI) to run tbc-process-vbi on the result, so the metadata also holds the VITC and captions decoded back from the signal; `tbc-export-metadata --timecode-csv` and `--closed-captions` then export them. Only tbc-process-vbi's warnings and its closing line are shown (all of its output if it fails).


## Raw input

Raw input is the active area only, as packed RGB48 (`rgb`, the default) or planar YUV444P16 (`yuv`) frames:

- NTSC: 758x486, bottom field first, starting on frame line 39 (counting from 0).
- PAL: 928x576, top field first, starting on frame line 44.

`--system` defaults to PAL for raw input. `--timecode-start`, `--vitc on`, `--cc on` and `--cc-file` work with raw input as well.


## Help Commands

```
Usage: tbc-chroma-encoder [options] input [output] [chroma]

Options:
  -h, --help                         Displays help on commandline options.
  --help-all                         Displays help, including generic Qt
                                     options.
  -v, --version                      Displays version information.
  -d, --debug                        Show application debug messages
  -q, --quiet                        Suppress info and warning messages
  --gui                              Open the encoder window (input files given
                                     are queued; other options are set in the
                                     window)
  --force-dark-theme                 GUI: pin the dark theme instead of
                                     following the system setting
  --light-theme                      GUI: pin the light theme instead of
                                     following the system setting
  -f, --system <system>              Video system (auto, PAL, NTSC; default
                                     auto: from the frame rate of a video file,
                                     PAL for raw input)
  -p, --input-format <input-format>  Raw input format (rgb, yuv): RGB48 or
                                     YUV444P16 frames of the active area.
                                     Without it, any video file ffmpeg reads is
                                     converted; .rgb/.yuv files and - are raw
                                     RGB48/YUV444P16
  --field-offset <offset>            Offset of the first output field within
                                     the field sequence (0, 2 for NTSC; 0, 2, 4,
                                     6 for PAL; default: 0)
  -t, --threads <number>             Number of encoding threads (default: one
                                     per logical CPU)
  --frames <number>                  Encode at most this many frames (default:
                                     all)
  --aspect <mode>                    Non-4:3 video: auto (fit, or keep
                                     anamorphic 16:9 SD as it is), fit
                                     (letterbox/pillarbox), crop (fill), stretch
                                     (anamorphic); default auto
  --field-order <order>              Field order of the input video (auto, tff,
                                     bff, progressive; default auto: as flagged)
  --vitc <mode>                      VITC timecode (auto: when the input has
                                     timecode or --timecode-start is given; on;
                                     off; default auto)
  --vitc-lines <lines>               Field lines to carry VITC, comma-separated
                                     (default 14,16 for NTSC; 19,21 for PAL)
  --timecode-start <timecode>        Timecode of the first frame, HH:MM:SS:FF
                                     (HH:MM:SS;FF for drop frame), counting on
                                     from there instead of using the input's
                                     timecode
  --cc <mode>                        CTA-608 captions on line 21 (NTSC) or 22
                                     (PAL) (auto: when the input has them; on;
                                     off; default auto)
  --cc-file <file>                   Scenarist SCC caption file (default:
                                     <input>.scc beside the input, if the input
                                     has no captions of its own)
  --process-vbi                      Run tbc-process-vbi on the TBC afterwards,
                                     so its metadata holds the VITC and captions
                                     read back from the signal
  --dry-run                          Describe the input and how it would be
                                     converted, without encoding
  --chroma-mode <chroma-mode>        NTSC: Chroma encoder mode to use
                                     (wideband-yuv, wideband-yiq, narrowband-q;
                                     default: wideband-yuv)
  --no-setup                         NTSC: Output NTSC-J, without 7.5 IRE setup
  -c, --sc-locked                    PAL: Output samples are subcarrier-locked
                                     (default: line-locked)

Arguments:
  input                              Specify input video file, or raw RGB/YCbCr
                                     file (- for piped input)
  output                             Specify output TBC file (default for a
                                     video file: <input>.tbc)
  chroma                             Specify chroma output TBC file (optional)
```
