## Highlights

### True D1 (Rec.601) 720-wide output

The `D1 720x576` / `D1 720x486` output sizes in tbc-analyse, and `tbc-video-export --d1`, now decode exactly what Rec.601 samples: the 53.33 µs of each line that become 720 pixels (946 samples of a PAL capture, 764 of an NTSC one) and every line of the standard. Only the line is resampled to 720.

Before, the narrower padded active area was stretched to 720, which made a PAL picture about 2 % too wide and cut it short at both edges, and 525-line output was resampled vertically.

| v3.3.2 | v3.3.3 |
| --- | --- |
| ![The test pattern in a v3.3.2 D1 export: the circle is wider than it is high and the outer squares are cut off](d1-before.jpg) | ![The same frame in a v3.3.3 D1 export: the circle is round and the outer squares are whole](d1-after.jpg) |

* 525-line D1 is now bottom field first with a pixel aspect ratio of 10/11 (it was 12/13), as the standard has it.
* `SD 720x480` is the D1 raster with four lines cropped from the top and two from the bottom.
* Reframing still works with D1, in tbc-analyse and with `--ffll`/`--lfll`/`--ffrl`/`--lfrl`. The reframed lines keep their place in the 576 or 486 lines, and the lines a reframe leaves out are black. The picture is never resampled vertically.

### The timecode of every frame in MOV and MKV

When a capture has VITC, an export made with `Include FFmpeg metadata + CC` (on by default; `--export-metadata` on the command line) now carries the timecode of every exported frame, not only where the file starts. A break in the timecode on the tape is a break at the same frame in the file.

* MOV: a timecode track.
* MKV: a subtitle track named `Timecode` with one cue per frame, not shown unless selected. Matroska has no timecode track type, so editors do not read it as timecode.
* MP4 and MXF: the start timecode, as before.

VITC reading also recovers more lines, and PAL-M is counted at 30 frames.

### tbc-analyse

* Lower CPU and memory use while idle, and no skipped frames when playback starts.
* A failed export start now says which step failed and why.
* `Advanced options...` has a new `Ignore lossy codec warnings` box that turns off the question asked before a lossy ProRes export. The warning is still written to the export log.

| The new option | The question it turns off |
| --- | --- |
| ![The Advanced export options dialog in the dark theme, with Ignore lossy codec warnings ticked](advanced-options.png) | ![The lossy ProRes question in the dark theme, which now says that Advanced options can turn it off](lossy-prompt.png) |

### tbc-video-export

* The terminal progress display is redrawn in place and no longer flickers (#41).
