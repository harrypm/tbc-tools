## tbc-chroma-decoder


This application takes the output of ld-decode (a PAL or NTSC TBC file) and performs chroma decoding (i.e. colourises it).

The output is a sequence of RGB48, YUV444P16, or GRAY16 video frames suitable for piping to an external application such as FFmpeg.

Syntax:

`tbc-chroma-decoder [options] <input TBC file name> [output file name]`

> [!NOTE]
> This is mostly automated with FFmpeg profiles today with [tbc-video-export](https://github.com/JuniorIsAJitterbug/tbc-video-export#readme).


## Direct Command Example:


`.tbc` --> Chroma-Decoder y4m --> Pipe | --> FFmpeg --> V210 4:2:2 Uncompressed in the QuickTime MOV container.

--------------

NTSC

    tbc-chroma-decoder --decoder ntsc3d -p y4m -q INPUT.tbc| ffmpeg -i - -c:v v210 -f mov -top 1 -vf setfield=tff -flags +ilme+ildct -pix_fmt yuv422p10le -color_primaries smpte170m -color_trc bt709 -colorspace smpte170m -color_range tv -vf setdar=4/3,setfield=tff OUTPUT.mov

PAL

    tbc-chroma-decoder --decoder transform3d -p y4m -q INPUT.tbc| ffmpeg -i - -c:v v210 -f mov -top 1 -vf setfield=tff -flags +ilme+ildct -pix_fmt yuv422p10le -color_primaries bt470bg -color_trc bt709 -colorspace bt470bg -color_range tv -vf setdar=4/3,setfield=tff OUTPUT.mov


## Example with full vertical VBI data:


--------------------

Y4M Only.

NTSC

    tbc-chroma-decoder --ffll 1 --lfll 259 --ffrl 2 --lfrl 525 --decoder ntsc3d -p y4m -q INPUT.tbc OUTPUT.mov

PAL

    tbc-chroma-decoder --ffll 2 --lfll 308 --ffrl 2 --lfrl 620 --decoder transform3d -p y4m -q INPUT.tbc OUTPUT.mov


## Notes & Command Argument List


Most options have a corresponding setting in tbc-analyse's 'Chroma decoder configuration' window so you can experiment with them interactively there. For more information, see the [tbc-analyse manual](https://github.com/happycube/ld-decode/wiki/tbc-analyse#chroma-decoder-configuration).

The `mono` filter treats the whole signal as luma, so it's the best choice when you know that the input video doesn't contain any colour information (e.g. black-and-white films).


# Output Framing Control


### First Active Field Line


`--first-active-field-line int`, `--ffll int`

The first visible line of a field.

Ranges:

| Format | Range   | Default |
| ------ | ------- | ------- |
| NTSC   | 1 - 259 | 20      |
| PAL    | 2 - 308 | 22      |


### Last Active Field Line


`--last-active-field-line int`, `--lfll int`

The last visible line of a field.

Ranges:

| Format | Range   | Default |
| ------ | ------- | ------- |
| NTSC   | 1 - 259 | 259     |
| PAL    | 2 - 308 | 308     |


### First Active Frame Line


`--first-active-frame-line int`, `--ffrl int`

The first visible line of a field.

Ranges:

| Format | Range   | Default |
| ------ | ------- | ------- |
| NTSC   | 1 - 525 | 40      |
| PAL    | 2 - 620 | 44      |


### Last Active Frame Line


`--last-active-frame-line int`, `--lfrl int`

The last visible line of a field.


Ranges:

| Format | Range   | Default |
| ------ | ------- | ------- |
| NTSC   | 1 - 525 | 525     |
| PAL    | 2 - 620 | 620     |


### Active Video Start and End


`--active_video_start int`, `--active_video_end int`

The first sample of a line to output, and the sample after the last one. They replace `activeVideoStart` and `activeVideoEnd` from the metadata, so the picture can be made wider or narrower without editing the metadata file. The range must lie inside the line (0 to `fieldWidth`).

With `--pad` greater than 1 the range is still widened until its width is a multiple of the padding.

`tbc-video-export --d1` uses these to decode the 53.33 µs line that Rec.601 samples as 720 pixels.


### Black Lines Above and Below


`--pad_top int`, `--pad_bottom int`

Black lines (video black, no chroma) to output above and below the active lines. `--pad` padding, if any, is added after them.

`tbc-video-export --d1` uses these to keep a reframed picture in its place in the D1 raster: the lines the active range leaves out come out black.


# Chroma Decoding Control


### Luma Decoder


`--chroma-decoder-luma decoder`

Chroma decoder to use for the luma instance.


>[!CAUTION]
> It is unlikely you need to adjust this.

Available decoders:

| Format | Decoder         | Default |
| ------ | --------------- | ------- |
| B/W    | `MONO`          | LUMA    |
| PAL    | `PAL2D`         |         |
| PAL    | `TRANSFORM2D`   |         |
| PAL    | `TRANSFORM3D`   |         |
| NTSC   | `NTSC1D`        |         |
| NTSC   | `NTSC2D`        |         |
| NTSC   | `NTSC3D`        |         |
| NTSC   | `NNTRANSFORM3D` |         |
| NTSC   | `NNTSC3D`       |         |
| NTSC   | `NTSC3DNOADAPT` |         |


### Chroma Decoder


`--chroma-decoder decoder`

Chroma decoder to use.

Available decoders:

| Format | Decoder         | Default     |
| ------ | --------------- | ----------- |
| B/W    | `MONO`          | LUMA        |
| PAL    | `PAL2D`         | PAL/PAL-M   |
| PAL    | `TRANSFORM2D`   |             |
| PAL    | `TRANSFORM3D`   | PAL CVBS/LD |
| NTSC   | `NTSC1D`        |             |
| NTSC   | `NTSC2D`        | NTSC        |
| NTSC   | `NTSC3D`        | NTSC CVBS   |
| NTSC   | `NNTRANSFORM3D` |             |
| NTSC   | `NNTSC3D`       |             |
| NTSC   | `NTSC3DNOADAPT` |             |

#### Game consoles and home computers (NTSC)

Broadcast NTSC has 227.5 colour subcarrier cycles a line, so the subcarrier
turns 180 degrees from one line to the next. The NTSC decoders measure the
colour burst on every line, and when a source differs they separate and
demodulate it from those measurements:

- An NES or SNES line is 227 1/3 cycles (the subcarrier turns 120 degrees a
  line). `NTSC2D` combs with that step, and `NTSC3D` gives the same result:
  the picture repeats its subcarrier phase every two pictures, so there is no
  other picture to comb against.
- A Mega Drive, Master System or TMS9918 line is 228 cycles (0 degrees a
  line). Adjacent lines cannot separate chroma, so `NTSC2D` and `NTSC3D` give
  the `NTSC1D` result.
- The TBC stretches such a line to 910 samples, which turns the hue along the
  line (about 50 degrees from left to right for an NES); the demodulator
  follows the measured drift.
- Progressive (240p) sources check `NTSC3D`'s candidates against the measured
  phase rather than the field phase IDs.

This happens with or without `--ntsc-phase-comp`, and the decoder reports the
measured step once (not with `--quiet`). Broadcast sources decode exactly as
before.


### Chroma Gain


`--chroma-gain 0`

Gain factor applied to chroma components normally you will not adjust this over `1~3` in value.

### Chroma Phase


`--chroma-phase float`

Phase rotation applied to chroma components (degrees `0~360`).


### Luma NR


`--luma-nr float`

Luma noise reduction level in dB.

>[!CAUTION]
> It is unlikely you need to adjust this.
> We recommend applying noise reduction in post via avisynth. vapoursynth or tools like Resolve.


# Help Page


```
Options:
  -h, --help                                  Displays help on commandline
                                              options.
  --help-all                                  Displays help including Qt
                                              specific options.
  -v, --version                               Displays version information.
  -d, --debug                                 Show debug
  -q, --quiet                                 Suppress info and warning
                                              messages
  --input-json <filename>                     Specify the input JSON file
                                              (default input.json)
  -s, --start <number>                        Specify the start frame number
  -l, --length <number>                       Specify the length (number of
                                              frames to process)
  --input-start-frame <frame>                 The piped input begins at this
                                              frame (output of
                                              tbc-dropout-correct --start)
  -r, --reverse                               Reverse the field order to
                                              second/first (default
                                              first/second)
  --chroma-gain <number>                      Gain factor applied to chroma
                                              components (default 1.0)
  --chroma-phase <number>                     Phase rotation applied to chroma
                                              components (degrees; default 0.0)

  -p, --output-format <output-format>         Output format (rgb, yuv, y4m;
                                              default rgb); RGB48, YUV444P16,
                                              GRAY16 pixel formats are supported
  -b, --blackandwhite                         Output in black and white

  --pad, --output-padding <number>            Pad the output frame to a
                                              multiple of this many pixels on
                                              both axes (1 means no padding,
                                              maximum is 32)
  -f, --decoder <decoder>                     Decoder to use (pal2d,
                                              transform2d, transform3d, ntsc1d,
                                              ntsc2d, ntsc3d, nntransform3d,
                                              nntsc3d, ntsc3dnoadapt, mono;
                                              default automatic)
  -t, --threads <number>                      Specify the number of concurrent
                                              threads (default number of logical
                                              CPUs)
  --ffll, --first_active_field_line <number>  The first visible line of a
                                              field. Range 1-259 for NTSC
                                              (default: 20), 2-308 for PAL
                                              (default: 22)
  --lfll, --last_active_field_line <number>   The last visible line of a field.
                                              Range 1-259 for NTSC (default:
                                              259), 2-308 for PAL (default: 308)
  --ffrl, --first_active_frame_line <number>  The first visible line of a
                                              frame. Range 1-525 for NTSC
                                              (default: 40), 1-620 for PAL
                                              (default: 44)
  --lfrl, --last_active_frame_line <number>   The last visible line of a frame.
                                              Range 1-525 for NTSC (default:
                                              525), 1-620 for PAL (default: 620)
  --active_video_start <number>               The first sample of a line to
                                              output (default: activeVideoStart
                                              from the metadata)
  --active_video_end <number>                 The sample after the last sample
                                              of a line to output (default:
                                              activeVideoEnd from the metadata)
  -o, --oftest                                NTSC: Overlay the adaptive filter
                                              map (only used for testing)
  --chroma-nr <number>                        NTSC: Chroma noise reduction
                                              level in dB (default 0.0)
  --luma-nr <number>                          Luma noise reduction level in dB
                                              (default 1.0)
  --ntsc-phase-comp                           NTSC: Adjust phase per-line using
                                              burst phase
  --simple-pal                                Transform: Use 1D UV filter
                                              (default 2D)
  --transform-mode <mode>                     Transform: What is done with a
                                              bin and its mirror image:
                                              threshold (keep or drop both) or
                                              level (scale the larger down to
                                              the smaller) (default threshold)
  --transform-threshold <number>              Transform: Uniform similarity
                                              threshold (default 0.4)
  --transform-thresholds <file>               Transform: File containing
                                              per-bin similarity thresholds
  --show-ffts                                 Transform: Overlay the input and
                                              output FFTs

Arguments:
  input                                       Specify input TBC file (- for piped input)
  output                                      Specify output file (omit or - for piped output)

```
