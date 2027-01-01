# tbc-analyse

**TBC File Analysis and Visualization GUI**

## Overview

tbc-analyse is a graphical user interface (GUI) tool for analyzing and visualizing Time Base Corrected (TBC) LaserDisc video files produced by ld-decode. It provides comprehensive analysis tools for signal quality assessment, dropout detection, VBI metadata viewing, and real-time video preview.
It can also open metadata directly (SQLite `.db` or JSON `.json`) and export using current in-memory parameter adjustments without requiring a metadata save first.

## Usage

### Command Line
```bash
tbc-analyse [options] <input.tbc>
```

### GUI Operation

1. **Open File**: File → Open TBC file, or specify on command line
2. **Navigate**: Use media controls to move between frames/fields
   - Previous/Next buttons
   - Slider for quick navigation
   - Frame number entry
   - Start/End buttons for chapter-style navigation:
     - Uses LaserDisc VBI chapter map when available
     - Falls back to user-defined timeline markers when no VBI chapters exist
     - If neither chapter type exists, moves by 10 frames backward/forward
     - Press-and-hold repeats 10-frame backward/forward skips continuously
3. **View Options**: Click buttons to toggle
   - Video: Enable/disable video display
   - Aspect: Toggle aspect ratio correction
   - Dropouts: Highlight dropout regions
   - Sources: Compare multiple sources (when available)
   - View: Switch between frame/field/split modes
   - Field Order: Toggle first/second field first
4. **Windows and tool modes** (menus):
   - Window menu: Dropout analysis, Visible Dropout analysis, Black/White SNR analysis, VBI, Teletext Viewer, Closed Captions, Marker Viewer, Video parameters, Video decoder configuration
   - Scopes menu: Vectorscope, Waveform monitor, Line scope, RGB scope, YUV range, Field timing scope
   - Tools menu: Process VBI, Fix JSON SNR, Auto Audio Align, EFM Handler, LDS Converter, Metadata Status/Editor/Conversion/Export
5. **Save/Export**:
   - File → Save Metadata
   - File → Save frame as PNG
   - Export tab for `tbc-video-export`

## Options

#### Common Options
- `-h, --help`: Display help on command-line options
- `-v, --version`: Display version information
- `-d, --debug`: Show debug information
- `-q, --quiet`: Suppress info and warning messages

#### Display Options
- Theme: tbc-analyse follows the OS light/dark colour scheme by default (dark when the OS reports dark or unknown) and switches live when the OS setting changes. The Themes menu offers System / Dark / Light presets plus `Keep theme choice` to persist the selection between sessions regardless of type (preset or Qt style override); without it, tbc-analyse always starts following the OS setting with no style override
- `--force-dark-theme`: Pin the dark Fusion theme instead of following the system light/dark setting (takes precedence over a persisted choice)
- `--light-theme`: Pin the light Fusion theme instead of following the system light/dark setting (takes precedence over a persisted choice)
- `--metadata-only`: Load metadata (`.db` or `.json`) without TBC image data

#### Arguments
- `input`: Input TBC file or metadata file (`.tbc`, `.db`, `.json`)

## Examples

```bash
# Open TBC file for analysis
tbc-analyse capture.tbc
```

## Input/Output

### Input
- `.tbc` files with associated `.tbc.db` metadata
- Metadata-only input: `.db` (SQLite) or `.json`
- Supports PAL (625-line, 50 Hz), NTSC (525-line, 60 Hz), and PAL-M (525-line PAL variant)

### Output
- PNG images (frame export)
- Analysis reports and statistics

## Metadata Workflow

### Saving metadata
- `File → Save Metadata` writes through a temporary file named by appending `.new` to the metadata filename.
- If an existing metadata file is present, it is renamed to `.bup`, then `.new` is renamed into place.
- This preserves the established backup workflow while keeping writes atomic.

### JSON and SQLite handling
- tbc-analyse supports both SQLite (`.db`) and JSON (`.json`) metadata sources.
- JSON format detection includes temporary/backup naming patterns such as `.json.new` and `.json.bup`, so save/backup operations retain correct JSON handling.

### Export without saving first
- Export from the in-app Export tab uses current in-memory parameter values, including unsaved adjustments.
- tbc-analyse creates a temporary metadata snapshot and passes it to `tbc-video-export`, so exporting does not require running `Save Metadata` first.

### Export tab dropout controls
- The Export tab includes a `Dropout` selector with `Basic`, `Heavy`, and `Disabled`.
  - `Basic` uses normal dropout correction.
  - `Heavy` requests stronger correction mode (`--overcorrect`) when supported by the detected export toolchain.
  - Tape sources (metadata `tapeFormat` set) default to `Heavy`; LaserDisc sources default to `Basic`.
    `tbc-video-export` applies the same default on its own (`--overcorrect` / `--no-overcorrect` override it).
  - `Disabled` exports with dropout correction disabled.
- The Export tab also includes a `Field` selector with `Intra` and `Innerfield` (default is `Intra`).
  - If an explicit selected mode is not supported by the detected `tbc-video-export`/toolchain version, export falls back to tool defaults and logs a notice in the Export log.

### VBI export
VBI export writes the Vertical Blanking Interval field lines of the luma TBC as raw 16-bit little-endian samples (`.y16`), one `fieldWidth x lines` strip per field, without the picture. It is done in tbc-analyse itself, not by `tbc-video-export`, and is a port of the `tbc2vbi.py` crop for sharing datacasting data (NABTS, AMOL, EPG, teletext, closed captions).

- `Tools` → `Export VBI...` opens its own window, apart from the video export:
  - `Output file`: the raw file (`.y16` is added when missing); defaults to the TBC's name beside the TBC.
  - `Field lines`: first and last line of each field, counted from 1. Defaults follow the line standard: 6-21 on 525-line sources (through the closed-caption line), 6-22 on 625-line sources (through the teletext/CC line).
  - `Frames`: first and last frame; `Whole source` resets them. The window shows how large the file will be.
  - The log ends with an `ffplay` command for the file, which has no header, e.g.
    `ffplay -f rawvideo -pixel_format gray16le -framerate 59.94 -video_size 910x16 -i output.y16`.
  - `Cancel` stops after the current field and keeps the part that was written. `Close` only closes the window.
- The Export tab has an `Export VBI` tick box beside `Generate Proxy`. When ticked, a video export also writes `<output base>.y16` with the default field lines, for the same frames as the video: the In/Out range, or the export segments when the source has them. It is written while `tbc-video-export` runs and has a row of its own in the process stats.

### Edit tab (export segments)
The `Edit` tab, between `Viewer` and `Export`, cuts a source into segments that an export renders in order and joins into one file; the frames between them are left out. Full description: `docs/Tools/tbc-analyse.md`, "Edit tab (export segments)".

- `Segments` row: `Segment start` / `Segment end` / `Remove`, `< Boundary` / `Boundary >`, and `Start`, `End`, `X offset`, `Y offset` for the segment under the current frame. A segment's offsets move the active area for its frames only (Y is even, so the field order is kept).
- `Detect` row: `Auto segment` makes the segments from the picture (first to last frame of content, a new one each time the picture moves sideways, each centred on its picture); `Find first frame` / `Find last frame`; `Content` and `Minimum shift` set what it looks for; `Markers from segments` puts a marker on each segment's first frame.
- The timeline shows the segments as numbered blocks over a ruler of frame numbers, with the detection marks above them; the mouse wheel zooms it.
- Segments are saved in the metadata as `UserSegmentsJson` (SQLite column `user_segments_json`). `tbc-video-export` honours them by itself; `--ignore-segments` exports the plain range.
- Code: `editsegmentswidget.cpp` (tab and timeline), `picturescan.cpp` / `pictureanalysis.cpp` (detection), `src/tbc-video-export/src/tbc_video_export/process/segments.py` (export). Tests: `testpictureanalysis`, the `segments-*` / `gui-segments*` cases of `scripts/test-export-e2e.py`.

### Windows and file dialogs
- Sub-windows open centred over the main window, on the monitor it is on (`tbc::ui::centerDialogOverParent`, applied by the main window's show filter; `testsubwindowplacement` runs it on two screens).
- On Linux, file dialogs come from the desktop's portal service (`QT_QPA_PLATFORMTHEME=xdgdesktopportal`, set in `tbc::ui::prepareStockThemeEnvironment`), so they are the desktop's own picker. Without a portal, Qt's dialog shows.
- The Teletext Viewer's file pickers start in the folder of the loaded source, and opening it finds teletext pages in any sub-folder of that folder named for teletext.

## Troubleshooting

### Performance Issues
- Toggle chroma decoder off during seeking for faster navigation
- Reduce zoom level if display is slow
- Check that Qt6 GPU acceleration is available

### Analysis Issues
- Use the oscilloscope to verify signal levels and timing
- Check the vectorscope to ensure correct color burst phase
- Monitor dropout analysis to identify disc damage patterns
- Compare SNR across the disc to find optimal playback regions
- Use VBI data to verify frame numbers and chapter markers
