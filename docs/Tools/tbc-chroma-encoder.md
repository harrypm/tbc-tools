## tbc-chroma-encoder

This application does the opposite of tbc-chroma-**de**coder. It turns video into PAL or NTSC composite video and writes it as a TBC file, with VITC timecode and CTA-608 closed captions inserted into the vertical blanking interval (VBI) when the source has them. Text subtitles (SRT, ASS, WebVTT, MP4 timed text) can become pop-on captions.

The input can be:

- **Any video file the bundled ffmpeg can read** (DV, MPEG-2, H.264, ProRes, MXF, MOV, MKV, ...). The encoder converts it to the composite raster itself: no ffmpeg pipeline is needed. Timecode and captions carried by the file become VITC and line 21 (NTSC) or line 22 (PAL) data in the TBC, and so can its text subtitle tracks or a subtitle file beside it.
- **Raw RGB48 or YUV444P16 frames** of the active area (758x486 for NTSC, 928x576 for PAL), as before: from a file named `.rgb`/`.yuv`, from standard input (`-`), or with `-p`/`--input-format`.

Uses include turning tape transfers, broadcast captures or edited programmes back into TBCs for the tbc-tools pipeline, generating test material with known timecode and captions, and calibrating decoders: S-Video output (see below) gives the "ideal" output a chroma filter should produce.


## GUI

Run `tbc-chroma-encoder` with no arguments, or with `--gui`, to open the encoder window. On Windows you can also double-click `tbc-chroma-encoder.exe`, or drop video files onto it in Explorer: the window opens with them queued. On Linux, builds installed with `cmake --install` add a **tbc-chroma-encoder** entry to the application menu.

For a step-by-step guide, see [Encoding video files to TBC](../How-to-guides/Encoding-video-files-to-TBC.md).

![](assets/tbc-chroma-encoder_Main_Window.png)

- Drop video files anywhere on the window (or use **Add files...**). Each is encoded in turn to `<name>.tbc` beside it, or into the chosen output folder. A dropped caption or subtitle file (`.scc`, `.srt`, `.ass`, `.ssa`, `.vtt`) becomes the **Caption file** (`--cc-file`) instead of joining the queue; **Browse...** beside it also takes a video file, whose first subtitle track is used (for example the original of an upscaled copy that lost its subtitles).
- **Output mode**: **CVBS / Composite** writes one composite `<name>.tbc`; **S-Video (Y/C)** writes the luma, with the syncs and VBI, to `<name>.tbc` and the chroma to `<name>_chroma.tbc`, as vhs-decode does (`--output-mode`). **Metadata**: **JSON** (`<name>.tbc.json`, the default) or **SQLite** (`<name>.tbc.db`) (`--metadata-format`).
- **Subtitles** picks the subtitle track to caption (`--cc-subtitles`): auto, off, or a track number. Once a file is selected the numbers are named after its tracks (language, format, title).
- Every command-line option is in the window. Selecting a file shows what it holds and how it will be converted (the `--dry-run` report), and the exact command line the window will run.
- Progress and the encoder's log are shown for each file. Existing outputs are only overwritten, and files an earlier encode left (see [Metadata](#metadata)) only removed, after you confirm.
- **Read the VBI back with tbc-process-vbi** (on by default) fills the TBC's metadata with the VITC and captions decoded from the signal, as for a real capture.

The window runs the same binary's command-line mode for each file, so a GUI encode and a command-line encode with the same options produce the same TBC.


## Command line

```
tbc-chroma-encoder [options] <input> [<output TBC>] [<output chroma TBC>]
```

For a video file the output defaults to `<input name>.tbc` beside it. Raw input needs an output name. `--output-mode svideo` splits the output the way vhs-decode does: syncs, luma and VBI data go in the main TBC and chroma in `<output name>_chroma.tbc` (or in the chroma TBC named, which also selects S-Video). The metadata goes beside the TBC as JSON (`<output>.json`), or as SQLite (`<output>.db`) with `--metadata-format db`.

Examples:

```
# A DV or MPEG-2 capture with timecode and captions: NTSC or PAL is chosen
# from the frame rate, VITC and captions are inserted automatically
tbc-chroma-encoder --process-vbi tape01.dv

# S-Video: programme.tbc (luma, syncs and VBI) and programme_chroma.tbc
tbc-chroma-encoder --output-mode svideo programme.mxf

# SQLite metadata (programme.tbc.db) instead of JSON (programme.tbc.json)
tbc-chroma-encoder --metadata-format db programme.mxf

# 16:9 HD to a 4:3 NTSC picture, cropped to fill rather than letterboxed,
# with captions from an SCC file and timecode starting at 01:00:00;00
tbc-chroma-encoder --system ntsc --aspect crop --cc-file programme.scc --timecode-start "01:00:00;00" programme.mp4

# See what a file holds and how it would be converted (picture, frame rate,
# subtitle tracks, and where the VITC and captions would come from), without
# encoding
tbc-chroma-encoder --dry-run programme.mov

# An MKV with subtitle tracks: an English text track becomes captions by
# default; --cc-subtitles picks another (numbered as --dry-run lists them)
tbc-chroma-encoder --process-vbi --cc-subtitles 2 film.mkv

# Captions from a subtitle file
tbc-chroma-encoder --process-vbi --cc-file film.en.srt film.mp4

# An upscaled copy that lost its subtitles: captions from the original's
# first subtitle track
tbc-chroma-encoder --process-vbi --cc-file episode01.mkv episode01_upscaled.mov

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

1. `--cc-file`: a Scenarist SCC file, a text subtitle file (`.srt`, `.ass`, `.ssa`, `.vtt`) sent as pop-on captions, or a video file whose first subtitle track is sent as pop-on captions.
2. `--cc-subtitles <n>`: subtitle track *n* of the input, as `--dry-run` numbers them (1 is the first).
3. ATSC A/53 captions embedded in the video (MPEG-2 picture user data, H.264/HEVC SEI; ffmpeg also converts DVD line 21 user data).
4. A QuickTime/MP4 CEA-608 track (c608).
5. A Scenarist SCC file beside the input with the same name (`<input name>.scc`).
6. A text subtitle file beside the input with the same name (`<input name>.srt`, `.ass`, `.ssa` or `.vtt`).
7. With `--cc-subtitles auto` (the default), one of the input's text subtitle tracks: a complete one rather than one only for forced (foreign language) parts, then English, then one for the hard of hearing, then the default track, else the first. `--cc-subtitles off` leaves the tracks out.

SCC times are taken on the video's timecode when they start at or after it, otherwise from 00:00:00:00. Both fields' data is carried (CC1/CC2/T1/T2 in field 1, CC3/CC4/T3/T4/XDS in field 2). When the frame rate changes, null padding is dropped so captions stay in time, and gaps are filled with nulls.

#### Subtitles as captions

Text subtitles become pop-on captions on CC1 (field 1), as a caption file would carry them:

- Each subtitle is loaded into the decoder's hidden caption memory while the one before it is on screen, and shown on its first frame (End Of Caption). The screen is erased (Erase Displayed Memory) when a gap follows. Times of a subtitle track are on the video's clock; a subtitle file's count from the start of the video.
- Rows are 32 characters, broken between words, centred on the 4-column steps the caption standard allows. Up to four rows are shown at once; a longer subtitle is shown in parts that share its time. Captions sit at the bottom (last row 15); ASS top (`\an7`-`\an9`) and middle alignment, and left and right alignment, are kept.
- Italics are kept (`<i>` in SRT and WebVTT, `\i` and italic styles in ASS). Colours, fonts, sizes, positions, effects and drawings are not: drawing commands are left out rather than shown as text. Subtitles that overlap are shown together, the earlier first, without repeating a line.
- Characters come from the CTA-608 sets (ASCII and the Western European accents of the special and extended sets). Typographic quotes and dashes become plain ones, an accented letter the sets lack becomes its letter, and anything else shows as `?` (the encoder says how many).
- One byte pair goes out a frame, so a long subtitle takes up to a second to send. A subtitle that cannot be sent in time is shown late, or left out if it would be on screen for less than a third of a second (or half its time); the encoder reports both. Erase and End Of Caption codes follow an empty frame, so each starts a new line when the captions are exported as SCC, and readers that time a whole line by its first code (as ffmpeg does) time them right.
- With `--frames`, the encoder says how many captions are shown within the frames encoded, and when none are, the frame the first is shown on.
- Bitmap subtitles (DVD, Blu-ray, DVB) are pictures and cannot become captions; `--dry-run` lists them as such.

The waveform follows ANSI/CTA-608-E Table 2: a 7-cycle clock run-in starting 10.5 µs after the leading edge of sync, then the start bits and the two bytes as given (odd parity included) at 32 fH, 50 IRE for a one, with 240 ns edges, on line 21 of both fields (NTSC). PAL output carries the same waveform on line 22.

### Metadata

The encoder writes the TBC's metadata (the video parameters and field list) beside it: `<output>.json`, in the JSON format ld-decode and vhs-decode write (the default), or with `--metadata-format db` `<output>.db`, an SQLite database. tbc-tools reads both.

Tools that find the metadata themselves look for both files, not all in the same order, and take `<name>_chroma.tbc` beside `<name>.tbc` for its chroma. So the encoder removes what an earlier encode to the same TBC left that would be read with the new one: metadata in the other format, and a `<output name>_chroma.tbc` it did not write (beside a composite TBC it would be decoded as S-Video). It says what it removed; `--dry-run` names those files, and the window asks before encoding.

Add `--process-vbi` (on by default in the GUI) to run tbc-process-vbi on the result, given the metadata file, so the metadata also holds the VITC and captions decoded back from the signal; `tbc-export-metadata --timecode-csv` and `--closed-captions` then export them. Only tbc-process-vbi's warnings and its closing line are shown (all of its output if it fails).


## Raw input

Raw input is the active area only, as packed RGB48 (`rgb`, the default) or planar YUV444P16 (`yuv`) frames:

- NTSC: 758x486, bottom field first, starting on frame line 39 (counting from 0).
- PAL: 928x576, top field first, starting on frame line 44.

`--system` defaults to PAL for raw input. `--timecode-start`, `--vitc on`, `--cc on` and `--cc-file` (SCC or text subtitles) work with raw input as well.


## Help Commands

```
Usage: tbc-chroma-encoder [options] input [output] [chroma]
tbc-chroma-encoder - Composite video encoder

Encodes video to a PAL or NTSC composite TBC. The input can be any
video file the bundled ffmpeg reads (timecode and CTA-608 captions it
carries go into the VBI as VITC and line 21/22 data; text subtitles
can become pop-on captions), or raw RGB48 or YUV444P16 frames of the
active area (-p, or - for piped input).
Run with no arguments, or --gui, for the drag-and-drop window.

(c)2019-2022 Adam Sampson
(c)2022 Phillip Blucas
(c)2026 Harry Munday
GPLv3 Open-Source - github: https://github.com/harrypm/tbc-tools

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
  --output-mode <mode>               Output signal: cvbs (or composite), one
                                     composite TBC; svideo (or yc), luma with
                                     syncs and VBI in the TBC and chroma in
                                     <output>_chroma.tbc or the chroma file
                                     given (default cvbs, or svideo when a
                                     chroma file is given)
  --metadata-format <format>         Metadata written beside the TBC: json
                                     (<output>.json) or db (<output>.db,
                                     SQLite); default json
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
                                     (PAL) (auto: when the input has captions, a
                                     caption file beside it, or text subtitles;
                                     on; off; default auto)
  --cc-file <file>                   Caption file: Scenarist SCC, or text
                                     subtitles as pop-on captions (.srt, .ass,
                                     .ssa, .vtt, or a video file's first
                                     subtitle track) (default: <input>.scc, then
                                     <input>.srt/.ass/.ssa/.vtt beside the
                                     input, if the input has no captions of its
                                     own)
  --cc-subtitles <track>             Text subtitle track (SRT, ASS, WebVTT, MP4
                                     timed text) to send as pop-on captions:
                                     auto (when the input has no captions and no
                                     caption file is beside it, a text track:
                                     complete rather than forced-only, then
                                     English, SDH, the default), off, or a track
                                     number as --dry-run lists them (1 = the
                                     first); default auto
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
  chroma                             Specify chroma output TBC file (S-Video;
                                     default for --output-mode svideo:
                                     <output>_chroma.tbc)
```
