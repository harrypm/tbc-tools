# tbc-chroma-decoder

**Color Decoder for Time Base Corrected LaserDisc Video**

## Overview

tbc-chroma-decoder decodes color (chroma) information from Time Base Corrected (TBC) LaserDisc video files, converting them into standard RGB video suitable for playback and editing. It supports multiple decoding algorithms optimized for PAL, NTSC and SECAM-family (SECAM/MESECAM) video systems.

## Usage

### Basic Syntax
```bash
tbc-chroma-decoder [options] <input.tbc> <output.rgb>
```

## Options

#### Common Options
- `-h, --help`: Display help on command-line options
- `-v, --version`: Display version information
- `-d, --debug`: Show debug information
- `-q, --quiet`: Suppress info and warning messages

#### Input/Output
- `--input-metadata <filename>`: Specify the input metadata file (default input.db)
- `-s, --start <number>`: Specify the start frame number
- `-l, --length <number>`: Specify the length (number of frames to process)
- `-t, --threads <number>`: Specify the number of concurrent threads (default number of logical CPUs)

#### Decoder Selection
- `-f, --decoder <decoder>`: Decoder to use (pal2d, transform2d, transform3d, secam, secam-predemod, ntsc1d, ntsc2d, ntsc3d, nntransform3d, nntsc3d, nnTransform3D, ntsc3dnoadapt, mono; default automatic)

The `secam` decoder FM-demodulates the restored studio SECAM chroma block (FM rest carriers 4.25/4.40625 MHz) that vhs-decode writes for SECAM/MESECAM sources; `secam-predemod` is for chroma TBCs that already carry pre-demodulated Dr/Db.

A composite (CVBS) SECAM TBC carries the luma and the FM block in one signal. The `secam` decoder recognises it by its sync tips and also outputs the luma, low-passed below the block: flat to 2.9 MHz, half amplitude at 3.2 MHz, nothing from 3.5 MHz up. Luma inside the block's band cannot be told from colour and is not recovered.

#### Output Control
- `-p, --output-format <format>`: Output format (rgb, yuv, y4m; default rgb); RGB48, YUV444P16, GRAY16 pixel formats are supported
- `-r, --reverse`: Reverse the field order to second/first (default first/second)
- `-b, --blackandwhite`: Output in black and white
- `--pad, --output-padding <number>`: Pad the output frame to a multiple of this many pixels on both axes (1 means no padding, maximum is 32)

#### Color Adjustment
- `--chroma-gain <number>`: Gain factor applied to chroma components (default 1.0)
- `--chroma-phase <number>`: Phase rotation applied to chroma components (degrees; default 0.0)

#### Video Area Control
- `--ffll, --first_active_field_line <number>`: The first visible line of a field. Range 1-259 for NTSC (default: 20), 2-308 for PAL (default: 22)
- `--lfll, --last_active_field_line <number>`: The last visible line of a field. Range 1-259 for NTSC (default: 259), 2-308 for PAL (default: 308)
- `--ffrl, --first_active_frame_line <number>`: The first visible line of a frame. Range 1-525 for NTSC (default: 40), 1-620 for PAL (default: 44)
- `--lfrl, --last_active_frame_line <number>`: The last visible line of a frame. Range 1-525 for NTSC (default: 525), 1-620 for PAL (default: 620)
- `--active_video_start <number>`: The first sample of a line to output (default: activeVideoStart from the metadata)
- `--active_video_end <number>`: The sample after the last sample of a line to output (default: activeVideoEnd from the metadata)

#### NTSC-Specific Options
- `-o, --oftest`: NTSC: Overlay the adaptive filter map (only used for testing)
- `--chroma-nr <number>`: NTSC: Chroma noise reduction level in dB (default 0.0)
- `--luma-nr <number>`: Luma noise reduction level in dB (default 0.0)
- `--ntsc-phase-comp`: NTSC: Adjust phase per-line using burst phase

#### NTSC-Specific 3D Options for Adaptive Threshold:
- `-f ntsc3d`:  Default behavior (threshold = 1.0)
- Where the frames either side of the current one match it (under 2 IRE of difference at threshold 1.0, fading out by 5 IRE), `ntsc3d` takes the chroma from those frames, so a still picture has no dot crawl and no cross-colour. The threshold scales those marks too
- `-f ntsc3d --adapt-threshold 1.5`: More aggressive 3D filtering (less fallback to 2D/1D)
- `-f ntsc3d --adapt-threshold 0.1`: More conservative (more likely to use 2D/1D on motion)

#### SECAM-Specific Options
- `--secam-click-nr <number>`: SECAM: FM click ("SECAM fire") concealment level (0 bypasses; default 1.0, higher = more aggressive)
- `--secam-step-restore <number>`: SECAM: on a composite input with a clean carrier, restore the colour steps the encoder's deviation limiter left short (after a large colour step the colour is raised to the level its deviation settles at, instead of creeping there over tens of samples). 0 disables; default 1.0. Tape (any `tapeFormat` in the metadata other than CVBS) and noisy carriers are not touched; the same goes for the composite luma separation.
- `--secam-colour-delay <ns>`: SECAM: delay of the colour against the luma. By default 140 ns on a direct composite capture (colour edges otherwise land 2-3 samples ahead of the luma edges there) and none on tape, where recordings differ, or with separate luma and chroma TBCs; when the option is given the delay applies to any input. 0 disables.
- `--secam-auto`: SECAM: measure the tape before decoding and set the corrections from it, without any reference picture (needs `--secam-luma-guide`, whose guided filter it keeps). Up to 600 frames spread over the requested range are decoded twice with the output discarded: first plainly, to read the colour step at clean luma edges (sets the extra LF shelf ratio of each component) and the lines and samples that stand out at the picture borders (sets `--secam-top-fix`, `--secam-repair-lines` and `--secam-right-edge-fix`, unless given), then with the shelf and the guide, to measure the colour-bleed responses. The values found are logged. A correction is left off when too few clean colour edges are found. Any of these options given on the command line wins over the measured value (the shelf with `--secam-lf-extra-*`, the bleed with `--secam-bleed-db`/`-dr`)
- `--secam-lf-extra-break <Hz>`, `--secam-lf-extra-ratio <number>`: SECAM: extra LF shelf de-emphasis on top of the standard one, `H(f) = (1 + jf/(ratio*break)) / (1 + jf/break)` (default off; ratio default 3). For tapes whose colour overshoots after colour edges and settles slowly (halo); 50000 / 3 removes the overshoot on two SECAM VHS film releases. Tape-dependent: check the colour step response before using it
- `--secam-lf-extra-ratio-db <number>`, `--secam-lf-extra-ratio-dr <number>`: SECAM: the extra LF shelf ratio for D'B or D'R lines only (default: `--secam-lf-extra-ratio`); `--secam-auto` sets both
- `--secam-top-fix <lines>`: SECAM: the first `<lines>` frame lines of the active picture take the chroma of the first good line of the same field (the first lines of a field have no previous line of the other component; default 0 = off; 8 on VHS)
- `--secam-repair-lines <from:count>`: SECAM: head-switching lines -- `count` frame lines starting `from` lines above the end of the active picture get their chroma interpolated within each field from the good lines around them (default off; `14:8` on VHS PAL-geometry TBCs)
- `--secam-right-edge-fix <samples>`: SECAM: fade the colour over the last `<samples>` samples of each line toward the line's own colour just before them (end-of-line transient; default 0 = off; 64 on VHS)
- `--secam-luma-guide <file>`: SECAM: luma TBC of the same capture (for a split vhs-decode / tape-decode output, the `.tbc` next to the `_chroma.tbc`), used as the guide of a guided filter that snaps the soft colour-difference edges onto the luma edges (luma-guided CTI). Enables the stage. For a composite (CVBS) TBC give the TBC itself: the decoder then guides with its own low-passed luma, not with the file's samples, whose FM carrier would pass for luma detail. The same holds for `--secam-auto` and the colour-bleed options
- `--secam-guide-rx <samples>`, `--secam-guide-ry <lines>`, `--secam-guide-eps <number>`: SECAM: guided-filter window radii (default 16 samples / 3 frame lines) and regularisation on the 0..1 luma scale (default 1e-4)
- `--secam-bleed-measure <prefix>`: SECAM: measure the tape's colour-bleed responses (one per colour-difference component) from the colour steps at clean luma edges, one frame in five, and write `<prefix>_db.txt` / `<prefix>_dr.txt` (needs `--secam-luma-guide`; decode a few minutes of picture with the same other options)
- `--secam-bleed-db <file>`, `--secam-bleed-dr <file>`: SECAM: colour-bleed reconstruction from the measured responses: per line, the colour is deconvolved by the response under a luma-edge-aware smoothness prior, then each point takes the colour of its own luma region (edge-aware 2D recolouring). Needs `--secam-luma-guide`; ~110 ms per frame and per thread
- `--secam-first-line-is-red <auto|true|false>`: SECAM pre-demod: force first active line identity (auto uses per-field `secamFirstLineIsRed` metadata; true/red = D'R first; false/blue = D'B first; default auto)

#### Transform Decoder Options
- `--simple-pal`: Transform: Use 1D UV filter (default 2D)
- `--transform-mode <mode>`: Transform: what is done with each FFT bin and its mirror image about the subcarrier. `threshold` (default): both are kept when the smaller is at least the threshold times the larger, and dropped otherwise. `level`: the larger is scaled down to the size of the smaller (the rule the Transform PAL patent prefers; pyctools-pal `limit`). Level takes less luma for chroma (less cross-colour, about 10 % less error on natural pictures with `transform2d`) and leaves slightly more chroma in the luma. The thresholds are not used in level mode
- `--transform-threshold <number>`: Transform: Uniform similarity threshold in threshold mode (default 0.4)
- `--transform-thresholds <file>`: Transform: File containing per-bin similarity thresholds
- `--show-ffts`: Transform: Overlay the input and output FFTs

## Examples

```bash
# PAL (Transform 2D decoder)
tbc-chroma-decoder --decoder transform2d input.tbc output.rgb

# NTSC (3D decoder)
tbc-chroma-decoder --decoder ntsc3d input.tbc output.rgb

# SECAM/MESECAM (FM chroma decoder on the restored chroma block)
tbc-chroma-decoder --decoder secam --input-metadata input.tbc.db input.tbc output.rgb

# Grayscale output
tbc-chroma-decoder --decoder mono input.tbc output.rgb

# Process a specific range
tbc-chroma-decoder --decoder transform2d -s 1000 -l 500 input.tbc output.rgb

# With chroma adjustments
tbc-chroma-decoder --decoder transform2d --chroma-gain 1.2 --chroma-phase -2.0 input.tbc output.rgb
```

## Input/Output

### Input Format
- TBC files: 16-bit unsigned composite video
- Metadata: SQLite format
- Standards: PAL (625-line), NTSC (525-line), PAL-M (525-line PAL), SECAM/MESECAM (625-line FM chroma)

### Output Format
- RGB: 16-bit per channel, interlaced or progressive
- Dimensions: Automatically determined from TBC metadata
- Frame rate: Original field rate (50/60 Hz) or frame rate (25/30 Hz)

## Troubleshooting

### Color Issues
- **Wrong colors**: Check chroma phase setting
- **Weak saturation**: Increase chroma gain
- **Color noise**: Try different decoder (Transform recommended for PAL)
- **Vertical color smearing**: Use 3D or Transform decoder

### Performance Issues
- **Slow processing**: Reduce thread count or use simpler decoder
- **High memory usage**: Process in smaller batches with -l option
