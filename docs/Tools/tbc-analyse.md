# Introduction

tbc-analyse is a graphical application originally designed to assist with the analysis of LaserDisc images decoded by ld-decode but now supports a wider range of uses including analysis of video tapes and decoded raw composite sources.

The primary file-type is TBC (time-base corrected) video files containing the raw NTSC or PAL fields.

TBC files are usually identified by the `.tbc` extension, with an optional chroma companion file named `_chroma.tbc` (suffix) or `chroma_*.tbc` (prefix, as used by vhs-decode). decode-orc Y/C captures use `.tbcy` (luma) and `.tbcc` (chroma); an alternate Y/C naming (`.ytbc`/`.ctbc`) is also accepted. Exports via the Export tab / `tbc-video-export` recognise all of these.

The application also presents source and tool-chain metadata (supplied by JSON or SQLite metadata files) that provide additional details about the TBC file's contents such as VBI data and TV System.


# Command line


Note: The input file name is optional (you can either specify it from the command line or use the GUI once the application is running).

## Theme

tbc-analyse follows the OS-level light/dark colour scheme by default (dark when the OS reports dark or unknown) and switches live when the OS setting changes.

The Themes menu provides:

* System - follow the OS light/dark setting (default)
* Dark / Light - pin one of the built-in Fusion palettes
* Keep theme choice - remember the selected theme between sessions, regardless of type: the selected preset (System/Dark/Light) or the selected Qt style override is restored on the next launch; when unchecked, tbc-analyse always starts following the OS setting with no style override
* Qt style overrides (Fusion, Windows, ...) - advanced widget-style overrides; they do not change the palette, and with Keep theme choice enabled they persist like any other selection

The pins are also available from the command line via --force-dark-theme and --light-theme, which take precedence over any persisted choice.

Syntax:

tbc-analyse \<options> \<input TBC file name>

```
Options:
  -h, --help          Displays help on commandline options.
  --help-all          Displays help, including generic Qt options.
  -v, --version       Displays version information.
  -d, --debug         Show application debug messages
  -q, --quiet         Suppress info and warning messages
  --force-dark-theme  Pin the dark Fusion theme instead of following the system
                      light/dark setting
  --light-theme       Pin the light Fusion theme instead of following the
                      system light/dark setting
  --metadata-only     Load metadata (.db or .json) without TBC data

Arguments:
  input               Specify input TBC file or metadata file
```

# Opening a Time-Base Corrected (TBC) video file

To open a TBC file for analysis, click on the File menu and select open

![](assets/tbc-analyse_Open_TBC_file.png)

This will display a list of available files filtered by the .tbc extension.  Simply double click on the required TBC file to open it.

If you decoded a videotape using vhs-decode, then you will have two TBC files, one for luma and one for chroma - you can select either of them and tbc-analyse will open both automatically.

ld-decode 8.0 writes a CVBS file by default (`<name>.cvbs` with its `<name>.meta`): open the `.cvbs` file. Its metadata is the decoder's `.meta` (with the dropouts of `<name>.dropouts.meta`), which tbc-analyse never writes: Save Metadata writes `<name>.cvbs.db`, which is opened in preference to the `.meta` from then on.

# The tbc-analyse main window

Once a TBC file is opened the main window provides a view of the currently selected video frame as well as information about the current frame.  There are two primary frame views selected by the 'Source' button which changes to 'Chroma' when clicked to indicate the currently selected viewing mode.

When 'Source' is selected the main window displays the raw frame data (which is grey-scale) including both visible and non-visible picture information:

![](assets/tbc-analyse_Main_Window_source.png)

When 'Chroma' is selected the main window displays the frame data after processing with the chroma-decoder (the chroma-decoder is responsible for processing the raw frame into a colour image):

![](assets/tbc-analyse_Main_Window_chroma.png)

The analyser also allows the source to be viewed in one of three aspect ratios.

'SAR 1:1' is the Source Aspect Ratio (the frame is displayed as represented by the source TBC file) and is shown in the chroma example above.

'DAR 4:3' shows the frame as if the Destination Aspect Ratio was 4:3:

![](assets/tbc-analyse_Main_Window_DAR43.png)

'DAR 16:9' shows the frame as if the Destination Aspect Ration was 16:9:

![](assets/tbc-analyse_Main_Window_DAR169.png)

The displayed frame (as source or chroma) is made up of two fields that form alternate 'lines' of the image.  These fields are referred to as 'first' and 'second' fields denoting the order in which they should be interlaced in order to form the desired image.

The main window shows information about the first and second field including the field numbers in the main window's status bar. The status bar will also show the time code from LaserDisc VBI and VITC if available.

The order of the field lines can be reversed if required.  Please see the section 'Normal/Reverse field order' below.

## Understanding the make-up of a frame

The decoded frame is made up of several distinct areas.  The following diagram shows the location of the main areas (please see the PAL and NTSC specification documents for more detailed descriptions of the frame contents):

![](assets/tbc-analyse_Annotated_video_areas.png)

* VBI - The Vertical Blanking Interval or VBI is the an area that is used to store general information about the frame/field including time-codes and picture numbers.
* VITS - Vertical Interval Test Signals are a set of signals designed to assist with testing
* VSYNC - The Vertical picture synchronization pulse
* HSYNC - THe Horizontal picture synchronization pulse
* Colour burst - a timing signal used to corrected decode colour from the field line
* Visible area - The area of the frame which is usually visible on the end-system device such as a TV set

## VITC - Timecode Readout

`tbc-process-vbi` can scan for common [SMPTE VITC Timecode](https://github.com/oyvindln/vhs-decode/wiki/VITC-SMPTE-Timecode) and add that to the .JSON files if the data is detected you will see the `HH:MM:SS:FF` readout automatically, this is the exact hour/min/sec/frame information the for current frame displayed at the bottem, typically this is runtime on commercial media or time of day information on prosumer/broadcast tapes.

![](assets/tbc-analyse_VITC_readout.png)

## Frame navigaion and analysis controls

The most common controls are present on the main window under the frame slider-bar:

![](assets/tbc-analyse_controls.png)

The button in left to right order are:

* Current frame number
* Previous chapter / start of source
* Back one frame
* Forwards one frame
* Next chapter / End of source
* Zoom in
* Zoom out
* Reset zoom
* Interactive oscilloscope

If the source TBC contains chapter numbers the start and end frame buttons will move back/forth one chapter at a time, otherwise the chapter buttons will advance to the beginning or the end of the source.

Note that clicking on the 'interactive oscilloscope' button opens the line oscilloscope.  When the interactive oscilloscope button is activated it is possible to click in the frame viewer to highlight the required line in the line scope.  It is also possible to click-drag the mouse to interactively display video lines (both in the oscilloscope window and the main window).

![](assets/tbc-analyse_Oscilloscope.png)

## Highlight dropouts

Dropouts are temporary losses of signal caused by dirt, damage, scratches or other defects on the originally sampled LaserDisc or other source media.  ld-decode detects areas of dropouts during the decoding process.  These detected areas are shown in the currently selected frame.  Red lines represent drop-outs in the first field of the frame and blue lines represent drop-outs in the second field.

Dropouts are highlighted by clicking on the 'Dropouts Off' button which will then change to 'Dropouts On' (clicking again reverses this action):

![](assets/tbc-analyse_Highlight_dropouts.png)

## Source selection

For TBC files produced by ld-decode, this button will say 'One Source' and be greyed out.

If you opened a TBC file produced by vhs-decode, where luma and chroma are stored in separate files, this button allows you to cycle between three different modes:

* 'Y+C Sources' - View the sum of the luma and chroma signals (i.e. the full composite signal; the usual mode)
* 'Y Source' - View only the luma signal
* 'C Source' - View only the chroma signal

## Normal/Reverse field order

Some sources are mastered with the expected field order reversed.  This causes tbc-analyse to combine the wrong fields and the resulting frame is a mix of two adjacent frames.  Clicking on the 'Normal Field-order' button reverses the displayed field order:

![](assets/tbc-analyse_Reverse_field_order.png)

Clicking again on the same button will revert back to normal field order.  Note that switching the field order will cause tbc-analyse to return to the first frame of the TBC file.

## Progressive (240p/288p) sources

Game consoles, home computers and some test generators send progressive video: every field is a complete picture, drawn on the same lines as the one before it. A decode marks this in its metadata with `"scanType": "progressive"` (tape-decode's cvbs-decode 240p and 288p profiles write it). For such a source:

* It opens in `Field 2:1` view. The position, the step buttons and playback go field by field, 59.94 or 50 pictures per second. The view button still cycles to Frame and Split view, which show two pictures woven together.
* The `Normal Field-order` button is greyed out: there is no pairing of fields into frames to reverse.
* The status bar shows the scan type after the video system, for example `NTSC 240p`. The metadata status window shows `NTSC (progressive 240p)`.

# The File menu

The file menu contains options for handling the loading and saving of various files.

## Open TBC file

This option opens a new TBC file as described above.

## Reload TBC

This option reloads the current TBC file (this is useful when checking a TBC file that is still being decoded in order to view any new frames that have decoded since the file was originally loaded).

## Save Metadata

This action saves any metadata changes for the current source (SQLite or JSON). The menu item is greyed out if no changes have been made.

The save operation uses an atomic replacement workflow:

1. Write to a temporary metadata file by appending `.new` to the current metadata filename.
2. Rename the previous metadata file to `.bup`.
3. Rename the `.new` file into the original metadata filename.

This preserves a rollback copy while avoiding partial writes.

### JSON temp/backup handling

JSON metadata remains JSON throughout this workflow, including temporary and backup file names such as `.json.new` and `.json.bup`.

## Edit tab (export segments)

The main window has three tabs: **Viewer**, **Edit** and **Export**. The Edit tab shows the same picture as the Viewer, with a segment timeline underneath and two rows of controls under that: **Segments**, to make and adjust them by hand, and **Detect**, to have them made from the picture. Each row ends with what it has to say: how many segments there are and how many frames are exported, and what the detection found. A message too long for the window ends in `…`; hover over it to read it whole.

* **Segment start** and **Segment end** mark a segment at the current frame. The timeline shows each segment as a numbered block across the whole source; the gaps between them are cut from the export. Clicking or dragging on the timeline moves the playhead.
* The timeline zooms. The mouse wheel over it zooms in and out about the pointer, and with Shift (or turned sideways) moves along it; the **−**, **+** and **All** buttons under it zoom about the current frame and go back to the whole source. Zoomed in, the scroll bar under the timeline shows and sets which part of the source is in view, the frames shown are named beside it, and the view goes with the current frame when that leaves it. The closest zoom is 20 frames across; from about 6 pixels a frame, each frame is drawn apart and the current one is filled.
* With the playhead inside a segment, the picture shows that segment's active area: the boundary, the Hybrid view's levelled window and the Active-only view's trim all follow it. Dragging the area's left, right or top edge moves it for that segment only (its X and Y offsets), and the Video Parameters dialog shows and edits that segment's area (other parameters still apply to the whole source). The **Start** and **End** fields fine-tune the segment under the playhead; **Remove** deletes it.
* Y offsets are even: an odd line shift would swap the field order. Every segment exports at the same size; where a moved area goes past the picture edge, the gap is black. An offset that moves the whole area off the picture is refused.
* When segments exist, the export renders them in timeline order and joins them into one file, keeping the parts' field order (MXF is re-flagged after the join), display aspect and metadata tags. With no segments the export uses the in/out range as before.
* With a D1 output size the offsets move the D1 raster itself, in the same samples and lines, so the size and the pixel aspect stay those of D1.
* With `Include FFmpeg metadata + CC`, a joined MOV or MKV carries the timecode of the frames kept: a cut is a break in the timecode track at that frame. Other containers have the start timecode of the first segment only, which is wrong after the first cut.
* Segments are saved in the metadata (`UserSegmentsJson`) and recorded in MKV exports (`tbc_segments` tag and the attached metadata JSON). `tbc-video-export --ignore-segments` exports the plain range instead.

### Detection: Auto segment, Find first frame, Find last frame

The **Detect** row works from the picture itself. A progress bar shows while it reads (**Cancel** stops it); what it measured is kept until another source is loaded, so the next button reads only what is still missing.

* **Find first frame** looks from the first frame of the source forward, and **Find last frame** from the last frame backward, and each stops where the content is: a tape that starts and ends with picture takes a few frames to read, and one with static at an end reads only as far as the static goes, then places the exact frame. **Content** says what counts: `Picture` leaves out the black and the static at the ends, `Picture and black` leaves out only the static.
* **Auto segment** reads the whole source (one frame in 25 at first, then the frames around each change) and makes the segments: from the first frame of the content to the last, with a new segment each time the picture moves left or right on the line (a recording from another machine or source, or a time base that flips between two positions). Each boundary is on the exact frame. Each segment's X offset puts the active area in the middle of its picture, so the black at the left and at the right of it is the same; how much black that is depends on how wide the picture is against the active area. Existing segments are replaced after a question (they keep the Y offset of the segment you are on). A source whose picture fills it, sits in the middle of the active area and never moves gets no segments.
* **Minimum shift** is how far the picture must move for a new segment, measured at the middle of its left and right edges (1 sample by default). A move of 1 sample takes a sample of black from one side and gives it to the other, so at 1 the black on the two sides of a segment stays within about 2 samples of equal. A higher number makes fewer segments and lets the black get more uneven before a new one.

What it looks at, and what it cannot see:

* A frame is static when its lines do not resemble their neighbours, black when nothing in it rises above black, and picture otherwise. A single frame of picture inside static is not taken as the start.
* The edges are where the picture rises out of the blanking on each side, and the position of the picture is the middle of the two. Both count because both show as black: on a real tape a move steps the left edge cleanly (each line of the TBC starts at its sync, a few microseconds before it), the right edge follows by anything from a tenth of that to all of it, and recordings also differ by a few samples in where their right edge is.
* A picture that gets narrower or wider about the same middle has not moved. Each edge is taken as it is up to 8 samples from where it was, which is as far as one recording differs from the next; a picture that moves further is followed when both edges go the same way. An edge far further in than that, without the other, is dark content hiding it: a dark scene, a pillarboxed film or colour bars ending in black do not make a segment and do not move the area. Where a recording starts like that (a fade in, a title on black), its segment is placed by the frames that show its whole picture. A scene that is a little dark at one edge for a while, within those 8 samples, cannot be told from a narrower picture and gets a segment moved a few samples towards the other side.
* A position that is held for less than 12 frames is a dropout or a glitch and is ignored: the frames either side of it are read to tell. A position that comes back (the picture flips between two places) is a segment each time.
* The offset of a segment is the middle of its picture (the median over the segment) less the middle of the active area, rounded to a whole sample, so the black on the two sides of it differs by up to a sample from the rounding, and by more on frames where an edge wanders within the segment. Where the picture slides over a few frames instead of stepping, the boundary is in the middle of the slide.
* PAL black is at blanking level, so black frames have no edges; NTSC black stands on its setup and does.
* A move of about the minimum is on the edge of what is told from noise: the edges of a capture wander by a fraction of a sample (the right one by more), so a move of 1 sample is found some of the time and one of 2 or more always.
* More segments make the export longer: each one is rendered on its own and costs a few seconds over its frames. If that matters more than the last sample of black, raise the minimum shift.
* A position held for a few dozen frames is found; one held for less than the 25 frames between the first readings only if a reading falls in it.
* Only the left and right position is followed, not a vertical one.

### Checking and adjusting the segments

The timeline carries what is needed to check the result by eye:

* Each block shows its number and, where it has room, its offsets (`2  X+12`).
* The ruler under the blocks gives the frame numbers, at round steps (1, 2, 5, 10, 20, 50 and so on) as close together as they fit, with shorter marks between them. It follows the zoom: over a whole tape the numbers are hundreds or thousands apart, and zoomed all the way in every frame has its number.
* The lane above the blocks holds the detection marks: a bracket at the first and at the last frame of the content, and a yellow triangle at each frame where the picture was found to move. They stay where the detection put them when a segment is changed afterwards, so the two can be compared.
* The strip along the bottom shows what the measured frames hold: grey is picture, black is black, orange is static.
* Hovering gives the frame, its segment (range, length, offsets), what the frame holds and, on a mark, what was detected there (how far the middle of the picture moved, and its edges before and after).
* Zoom in on a cut to see its frames one by one (see the timeline zoom above).

To adjust:

* **< Boundary** and **Boundary >** jump to the segment start or end before and after the current frame: the last frame of one segment, then the first of the next.
* **Start** and **End** change the segment under the current frame. A segment that touches its neighbour keeps touching it (the boundary between them moves, no frame is dropped or doubled), and a segment cannot run into the next one.
* **X offset** and **Y offset** set how far the active area is moved for that segment, the same values as dragging the area sets. Y is even.

To jump from segment to segment:

* **Markers from segments** puts a marker on the first frame of each segment, named `Segment 1`, `Segment 2` and so on. They are ordinary markers: blue lines on the position slider, listed in the Marker Viewer, and the skip buttons beside Play go to the previous and the next one (on a source without LaserDisc chapters). Press it again after changing the segments: the markers it made before are replaced, and markers you added or renamed yourself stay. Save the metadata to keep them.
* An export with metadata writes every marker as a chapter of the file, so a player can jump the same way. A chapter runs from its marker to the next one, and the frames before the first marker are a chapter called `Start`. In a segmented export the chapters are at the places their frames have in the joined file, and a marker on a frame that is cut has none.

## Export tab and unsaved metadata changes

When exporting from inside tbc-analyse, the current in-memory settings are used even if you have not run Save Metadata.

tbc-analyse creates a temporary metadata snapshot and passes it to `tbc-video-export`, so export reflects current adjusted values without modifying the on-disk metadata first.
### Export tab metadata controls

The Export tab exposes two metadata controls that map directly to supported `tbc-video-export` behavior:

* `Include FFmpeg metadata + CC` (enabled by default)
  * Adds `--export-metadata`.
  * Generates FFmpeg-compatible metadata and closed captions (SCC) via `tbc-export-metadata` and feeds those into the muxing step when supported by the chosen container/profile.
  * When the capture has VITC, the timecode of every exported frame goes into the file, breaks included: a timecode track in MOV, and a subtitle track named `Timecode` (one cue per frame, off unless selected) in MKV. See [tbc-export-metadata](tbc-export-metadata.md#timecode-track-files-for-muxing).
* `Disable decode JSON attachment`
  * Adds `--no-attach-json`.
  * Only disables embedding the decode `.tbc.json` as an attachment in containers that support attachments (for example MKV).

These controls are independent. Disabling decode JSON attachment does not disable FFmpeg metadata/CC export, and disabling FFmpeg metadata/CC export does not disable normal video/audio export.

### Export tab output size

With `Active Area` framing the output size list offers:

* `D1 720x576` (625-line) / `D1 720x486` (525-line): the D1 raster, exported with `--d1`.
  * Across: the active area as selected (the export boundary's sides), resampled to 720. Nothing is added at the sides. The active area is about 52 µs of the line where D1's 720 pixels are 53.33 µs, so a PAL picture comes out about 2.6 % wider than strict Rec.601 geometry.
  * Down: all 576 or 486 lines. Nothing is resampled vertically. 525-line output is bottom field first, as D1 is.
* `SD 720x480` (525-line): the D1 raster with four lines cropped from the top and two from the bottom.
* `Native`: the decoder's own active area, unscaled.
* `BT.601 702` and `Square 768`: the decoder's active area scaled to that width.

If the active lines have been adjusted (reframed), the D1 and SD choices keep your top and bottom framing: the framed lines stay where they are in the raster:

* Lines left out by the reframe are black.
* A reframe that starts above the D1 raster moves the raster up to start with it; the field order follows the first line.
* The picture is never resampled vertically. D1 holds 576 or 486 lines: a taller reframe loses its bottom lines, and the export log says which.

### Export tab and progressive sources

A progressive (240p/288p) source exports one picture per field, progressive, at the field rate. Each frame of the In/Out range gives two pictures, in the order they were captured:

* The output size choices give a field of the frame they describe, with the same shape. Each option gives half the frame's lines, each line twice as tall:
  * D1 is 720x243 (525-line; 720x244 with a black line added for 4:2:2 and 4:2:0 profiles) or 720x288 (625-line).
  * SD 720x480 is 720x240.
  * Native is the decoder's active area at half height.
  * BT.601 702 and Square 768 are scaled to that width at half height.
* `Advanced options...` → `Line double progressive video` repeats every line instead, giving the height of a frame: 486 or 576 for D1, 480 for SD. The setting is saved with the other advanced options and only applies to progressive sources.
* `Reverse field order` is greyed out in the advanced options and not used: each field is a picture of its own. It stays saved for interlaced sources.
* The D10 (IMX) profile is refused: it is an interlaced format.

The Export log says when a source is exported this way.

### Ignore lossy codec warnings

Starting an export with ProRes 422, 422 LT or 422 Proxy asks for confirmation because those profiles are lossy. `Advanced options...` → `Ignore lossy codec warnings` turns the question off. The warning is still written to the Export log. The setting is saved with the other advanced options.

### Export decoder defaults and mono behavior

Export decoder selection follows metadata and profile settings, with the following behavior:

* NTSC export accepts `nntransform3d` and `nntsc3d` decoder names, and `ntsc3dnoadapt` round-trips (3D with Adaptive unchecked in the decoder configuration window; the adaptive state is carried by the decoder name).
* The chroma decoder selection in the Video decoder configuration window is user configuration: a selection stored in the metadata (explicitly set or saved) is preserved when reloading or re-opening the source, instead of reverting to the default (Transform 2D/3D).
* If metadata video system is `SECAM` or `MESECAM` and no decoder override is set, export defaults to the `secam` FM decoder (SECAM-family sources carry an FM chroma block that the PAL/NTSC QAM decoders cannot read; `mono` would render them black-and-white).
* SECAM/MESECAM export accepts the `secam` and `secam-predemod` decoder names; chroma gain/phase are passed for them.
* When export resolves to `mono`, chroma controls are omitted (`--chroma-gain` and `--chroma-phase` are not passed).

### Export tab dropout and field selection

The Export tab includes two selectors for dropout-correction behavior:

* `Dropout`: `Basic`, `Heavy`, or `Disabled`
  * `Basic` uses normal dropout correction.
  * `Heavy` requests stronger correction (`--overcorrect`) when supported by the detected toolchain.
  * Tape sources (metadata `tapeFormat` set) default to `Heavy`, LaserDisc sources to `Basic`. `tbc-video-export` applies the same default itself; `--overcorrect` / `--no-overcorrect` override it.
  * `Disabled` uses `--no-dropout-correct`.
* `Field`: `Intra` or `Innerfield` (`Intra` is the default)

If the selected mode is not supported by the detected `tbc-video-export`/tool versions, tbc-analyse falls back to tool defaults and reports this in the Export log.

## Save frame as PNG

This option saves the currently selected frame as a PNG image.  The image saved contains both the visible and non-visible frame image.  The option saves the currently displayed image (however, drop-out highlighting is not included).

## Exit

This option quits tbc-analyse and closes all windows.

# The View Menu

The view menu contains a number of options used to control the main window's frame view.

## Zoom in

This option zooms into the frame image.  Note: if dropout highlighting is selected, highlighting will also zoom to make it easier to see DO areas.

![](assets/tbc-analyse_Zoom.png)

## Zoom out

This option zooms out of the frame image.

## Zoom to original size

The zoom to original size option causes the main window to resize the frame viewer to the actual size of the captured frame (i.e. a 1:1 pixel representation).

## Zoom to 2x size

This option zooms the frame viewer to 2 times the original size.

## Zoom to 3x size

This option zooms the frame viewer to 3 times the original size.

# The Window Menu

The Window menu contains a number of options that open additional windows to assist with analysis.

## Windows and tool modes overview

tbc-analyse has the following windows and tool modes (matching the menus):

**Window menu - analysis and data windows:**

* Dropout analysis... - dropout graph for the whole TBC file
* Visible Dropout analysis... - dropout graph limited to the visible picture area
* Black SNR analysis... - black-level signal-to-noise graph
* White SNR analysis... - white-level signal-to-noise graph
* VBI... - decoded VBI data (timecode, disc type, chapter, picture stop, ...)
* Teletext Viewer... - decoded teletext pages
* Closed Captions... - decoded CEA-608 closed captions
* Marker Viewer... - timeline markers and notes for the loaded TBC
* Video parameters... - framing (active video area, aspect ratio) and export boundary
* Video decoder configuration... - chroma decoder settings and video levels

**Scopes menu - measurement scopes:**

* Vectorscope... - colour analysis
* Waveform monitor... - luminance histogram of the current frame
* Line scope... - oscilloscope view of the selected video line
* RGB scope... - RGB component view
* YUV range... - YUV range overlay and settings
* Field timing scope... - field timing analysis

**Tools menu - tool modes (standalone windows and launchers):**

* Process VBI... - the `tbc-process-vbi` VBI/VITS processing window
* Export VBI... - writes the VBI lines of the TBC as raw 16-bit luma (`.y16`), without the picture: choose the output file, the field lines (default 6-22 on 625-line, 6-21 on 525-line sources) and the frames. The Export tab's `Export VBI` tick box, beside `Generate Proxy`, writes the same file along with a video export, for the frames the video covers
* Fix JSON SNR... - repair SNR values in JSON metadata
* Auto Audio Align... - auto audio alignment (AAA) workflow
* EFM Handler... - the `tbc-efm-handler` EFM/AC3 workflow GUI
* LDS Converter... - launcher for `ld-lds-converter`
* Metadata Status... / Metadata Editor... / Metadata Conversion... / Metadata Export - metadata workflow windows

**Plugins menu:**

* Plugin Manager... - CUDA/ONNX plugin management

## Dropout analysis

The dropout analysis window shows a graph of dropouts detected in the whole TBC file.  The dropouts are averaged over multiple fields to simplify the view (the number of fields used per average increases as the total number of fields increases).  The graph shows the dropouts on the X axis (represented by the total length in picture 'dots' of all detected dropouts in the field) and the field number on the Y axis:

![](assets/tbc-analyse_Dropout_loss_analysis.png)

## Visible dropout analysis

The visible dropout analysis shows a similar view to the overall dropout analysis however, on the dropouts in the visible area of a frame are counted:

![](assets/tbc-analyse_Visible_dropout_loss_analysis.png)

This view is useful as only dropouts in the visible area will be noticeable to the end-viewer; therefore sources that have less visible dropouts are more desirable that sources with more visible dropouts.

## Black SNR analysis

The Black SNR analysis window shows the reported black peak SNR across the whole TBC video file (the black lines) and the average (the red line).  Black SNR (Signal to Noise Ratio) gives a view of the quality of the original source (and the capture set-up).

Higher values represent a better source signal and can be gained by the use of clean, undamaged source material as well as carefully calibrated and tested capture environments.

A rule of thumb scale is as follows:

* 44-50 - Excellent Signal
* 35-40 - Good signal
* 30-35 - Ok signal
* 25-30 - Poor signal
* 10-20 - Severe Signal loss (rotten or badly damaged media)

### Video Tape

Generally the signal will be quite "flat" profile of SNR per recording segment, excluding areas of high mould or damage or multible years diffrance between recordings on a particular tape, however of course any thermal shift, magnetic or moisture exposure can be a verying factor in terms of cause of dropout and loss of signal, alongside the inital level of clean amplifcation the VCR provides for capture.

### LaserDisc


Generally the signal will be worst at the beginning of a LaserDisc disc (due to the MTF effect on the optics) and then reach a peak quality around frame 15,000.  Some discs exhibit quality loss towards the end of the disc (as this area is most likely damaged by both handling and edge-rot issues).

![](assets/tbc-analyse_BlackSNR.png)

## White SNR analysis

White SNR signal analysis is similar to black SNR however, the measurement is taken at the white IRE video point rather than the black.  White SNR is a measure of signal quality but is less important (in general) than the black SNR result (since noise at the white level has generally less visible effect on the overall image):

![](assets/tbc-analyse_WhiteSNR.png)

## VBI

The VBI (Vertical Banking Interval) contains a number of metadata fields providing information about the current frame and LaserDisc such as frame number, audio type and disc type.

* SMPTE VITC TimeCode - Runtime & segment runtime timecode
* Disc type - CAV or CLV
* Picture number - The current frame number (only for CAV discs)
* CLV time code - The current time code (only for CLV discs)
* Chapter number - The current chapter number
* Lead in - a special flag found at the start of LaserDiscs
* Lead out - a special flag found at the end of LaserDiscs
* User code - a code included by the mastering process
* Picture stop code - a flag indicating the player should pause on the current frame

### Original specification VBI

The original specification VBI tab shows the interpretation of the raw VBI data according to the original LaserDisc specification.  This generally applies to very early LaserDiscs (pre-1986).

* CX - CX audio mode is on/off
* Disc size - 12 or 8 inches
* Disc side - 1 or 2
* Teletext - True if teletext is present anywhere on the disc
* Programme dump - Not defined
* FM/FM Multiplex - Not defined
* Digital - Not defined
* Sound mode - Mainly mono, stereo or bilingual (dual-mono)
* Parity correct - a parity flag for the VBI (programme status part only)

![](assets/tbc-analyse_VBI_Original.png)

## Amendment 2 specification VBI

The amendment 2 tab shows the VBI according to the amendment 2 version of the LaserDisc specifications (and generally covers most LaserDiscs).

* CX - CX audio mode is on/off
* Disc size - 12 or 8 inches
* Disc side - 1 or 2
* Teletext - True if teletext is present anywhere on the disc
* Copy allowed - True if copying is allowed
* Standard video - True if main content is standard video
* Sound mode - Mainly mono, stereo or bilingual (dual-mono)

![](assets/tbc-analyse_VBI_Ammend2.png)

## Line scope

The line scope provides an oscilloscope style view of a video line.  The current video line can be selected by clicking on the current frame (this will also open the line scope window if required).

The view is divided into sections by several vertical lines.  The sections are as follows:

* Pilot/Vertical Sync
* Colour burst
* Front-porch
* Visible line
* Back porch

The top horizontal line represents the expected white-level IRE and the bottom horizontal line represents the expected black level IRE.

The two spinboxes on the right show the selected position within the frame using 0-based coordinates within the uncropped output image. The 'Previous' and 'Next' buttons move up or down a line; you can also use the mouse scrollwheel over the spinboxes. When in interactive mode, a green crosshair shows the selected position in the main frame view window.

Left-clicking on the scope view will select the corresponding X position in the main window. Shift-left-clicking will set the black or white level (see 'Video Properties' below).

The number of the selected line is shown using the standard line numbering convention for the current video standard, and as a 1-based line number within the field as used in the ld-decode metadata.

The YC tick-box shows the combined Y (Luminance) and C (Chrominance) values (the combined YC signal is the actual signal present in the original TBC video):

![](assets/tbc-analyse_osc-yc.png)

The 'dropouts' tick-box will highlight any drop-outs detected on the line in red (in the YC view).  Unticking this box removes the highlighting:

![](assets/tbc-analyse_osc-yc-no-do.png)

The Y tick-box filters the original signal to present just the Luminance signal:

![](assets/tbc-analyse_osc_y.png)

The C tick-box filters the original signal to present just the Chrominance signal:

![](assets/tbc-analyse_osc-c.png)

If you select YC and Y or C, the YC line will dim to allow easier viewing of the sub-signals:

![](assets/tbc-analyse_osc-all.png)

## Waveform monitor

The waveform monitor (Scopes menu, or `Ctrl+M`) shows a multi-line luminance histogram of the current frame: every active line is accumulated into a single intensity display, just like the parade/Y-all mode of a broadcast waveform monitor. Brighter areas show where more samples sit at a given amplitude, so a stable picture renders as bright horizontal bands at the signal's black, white and mid-grey levels.

The monitor reads the raw TBC samples and converts them into the 10-bit CVBS domain before display (see 'Scope measurement domain' below), so the vertical axis is labelled in real video units. The Y-axis can be shown in IRE, millivolts, or raw 10-bit samples, and three dashed level markers are drawn from the source metadata:

* **Blanking** - the 0 IRE / 0 mV reference
* **Black** - picture black (for NTSC/PAL_M this sits at the 7.5 IRE setup level, derived from the black/white levels when the source metadata does not record a separate blanking value)
* **White** - 100 IRE / full active amplitude

ld-decode metadata does not carry sync-tip or peak 16-bit levels, so those are not marked.

The controls along the bottom of the window are:

* **Channel** - `Y+C (Composite)` shows the full composite signal (or the sum of the separate luma and chroma channels for a Y/C source); `Y (Luma only)` shows just the luma. When the source is composite-only, luma is recovered with a 4-tap averaging notch filter centred on the colour subcarrier (fs/4 at 4FSC sampling), which cleanly removes the chroma carrier.
* **Range** - `Active video` accumulates only the active portion of each line (blanking and sync excluded); `Whole frame` accumulates every sample including sync and blanking, useful for checking the full composite excursion.
* **Phosphor** - switches to a green-on-black trace emulating a classic analogue scope phosphor.
* **Intensity** - gain for the brightness knee. Higher values brighten sparse signals and reach saturation sooner; lower values reduce saturation in uniform scenes.

The window position and phosphor setting are restored between sessions.

## Vectorscope

The vectorscope shows the colour information within the current frame.

Colour information within composite video is represented using two coordinates, U and V, for each point in the image. The vectorscope is a scatterplot of the U and V colour coordinates for all the samples in the frame. An image consisting of a single solid colour will show a single blob on the vectorscope, and an image consisting of patches of several different colours will show a blob for each colour (with faint lines between them for the transitions between colours).

The angle around the chart represents the hue -- red is top left, blue is to the right, green is bottom left -- and the distance from the centre of the chart represents the saturation.

The vectorscope is normally used along with [colour bars](http://web.archive.org/web/20190506044324/http://www.radios-tv.co.uk/Pembers/Test-Cards/Test-Card-Technical.html#Bars) to check that colours are being decoded with the correct hue and saturation, and two graticules are provided that show the correct positions of the colour bar colours for 75% and 100% bars. For NTSC, the graticule also shows lines for the I/Q axes which should line up with elements of SMPTE colour bars.

If your video includes colour bars (or a different test signal with patches of the same colours), you can use the vectorscope to adjust the 'Chroma Gain' and 'Chroma Phase' chroma decoder settings. The gain control zooms the vectorscope in and out, and the phase control rotates it. Some LaserDiscs and videotapes include colour bars as part of the programme; many discs also have colour bars in the lead-in or lead-out, if your player can reach them in service mode.

The screenshot below shows 75% PAL colour bars on the vectorscope. These are correctly adjusted -- the blobs for the colours land in the centre of the graticule targets:

![](assets/tbc-analyse_Vectorscope.png)

The 'Defocus' checkbox blurs the dots on the display a little; this can be useful if you have a very good-quality source video and the colour blobs are hard to see.

The 'Multi-colour' checkbox colours each plotted point by its position on the U/V chart, using the ITU-R BT.601 inverse matrix to recover the hue that would produce a signal at that chroma position. With a colour-bar source each blob then renders in the actual colour of its graticule target box (blue, green, cyan, red, magenta, yellow), making it easy to see at a glance which colour a given blob represents; achromatic samples near the centre render as white. This is independent of the field-colour 'Blend' option (where present), and the two can be enabled together.

## Scope measurement domain

The waveform monitor and vectorscope read the raw TBC samples and convert them into the 10-bit CVBS_U10_4FSC domain before display, using the same normative per-system signal levels as decode-orc:

* PAL (EBU Tech. 3280-E): blanking/black 256, white 844, peak 1019; active amplitude 700 mV
* NTSC (SMPTE 244M/170M): blanking 240, black 282 (7.5 IRE setup), white 800, peak 1019; active amplitude 714.3 mV
* PAL_M (ITU-R BT.1700-1): shares the NTSC levels and amplitude

This replaces the older fixed 'PAL 7 mV/IRE, NTSC 7.143 mV/IRE' assumption with per-source measured levels combined with the per-system active amplitude, so the scope readings track the actual source metadata. For NTSC and PAL_M sources whose metadata does not record a separate blanking level, the 0 IRE blanking reference is derived from the 7.5 IRE setup black level so the black and blanking markers are placed correctly.

## Closed Captions

On some NTSC sources closed caption subtitle information is included.  When the closed caption window is open it is possible to scroll through a contiguous sequence of frames (using the next frame button) - if CC information is present it will be typed out into the closed caption window.  Text in the CC window can be cut and pasted into another application if required.  For export of closed-captions from the entire source please see the tbc-export-metadata tool.  Note that skipping over more than a single frame will automatically clear the CC output window.

The closed captions viewer is as follows:

![](assets/tbc-analyse_ClosedCaptions.png)

## Video parameters

The Video Parameters window allows you to adjust some of the metadata for the current TBC file. You can save these parameters back to the TBC's JSON file using 'File > Save JSON'.

![](assets/tbc-analyse_Video_parameters_NTSC.png)

### Black/white level

The 'Black level' and 'White level' adjust the signal levels in the input file that correspond to black and white. The 'Black level' control is like the Brightness control on a monitor, and the difference between the two is equivalent to the Contrast control.

By default, these are set by ld-decode or vhs-decode to the standard values for the current video system. They are shown here as 16-bit hexadecimal numbers, corresponding to the sample values in the TBC file -- digital video standards usually refer to 8-bit values, which correspond to the first two digits here.

You can also set the black and white level in the Line Scope window, by holding down Shift and left-clicking on the scope view. Clicking in the top half of the scope will set the white level, and in the bottom half will set the black level.

The 'Reset' buttons return the black or white level to their standard values. For NTSC video, there are two black level reset buttons, one for standard NTSC and one for the Japanese NTSC-J standard; if you selected the wrong NTSC variant when decoding the video, you can use this to switch between NTSC and NTSC-J.

Note that the difference between the white and black levels is used to adjust the scaling of colour information, so you should set the black/white levels correctly before adjusting the chroma gain.

### Display aspect ratio

'Display aspect ratio' allows you to choose the aspect ratio at which the video is intended to be displayed.

For most video, this should be set to 4:3. You should only change it to 16:9 if your video consists of anamorphic widescreen material, filling the whole screen and compressed horizontally (e.g. "Squeeze LD" LaserDiscs).

### Show export boundary

The 'Show export boundary' checkbox overlays a red 4‑pixel outline around the active video/export area in the viewer. This makes it easier to see exactly what region will be exported.

## Chroma decoder configuration

This window lets you adjust the chroma decoder's settings. Most of the options here correspond to command-line arguments to the `tbc-chroma-decoder` tool, so you can use it prior to decoding to find the best settings.

### Chroma gain

The 'Chroma gain' slider adjusts the saturation of the colour information in the image; it's like the Colour control on a monitor.

In an ideal world, this should be set to 1.0. Because colour information is stored in high frequencies in composite video, and high frequencies are usually the first to be lost in low-quality video, in practice you will often need to set this to a higher value in order to get correct colour reproduction. Make sure that you've set the black and white levels correctly first, though (see Video Parameters above).

### Chroma phase

The 'Chroma phase' slider adjusts the phase of the chroma signal before it is decoded into colour information. For NTSC, this behaves like the Hue control on a monitor. PAL monitors don't have a Hue control because they cancel phase errors automatically at the cost of reduced saturation; you can adjust this to maximise saturation with a standard PAL decoder, or to minimise Hanover bars with a Simple PAL decoder.

The best way to adjust chroma gain and phase is to use the vectorscope display with colour bars; see above.

### Luma noise reduction

Luma noise reduction applies a simple noise reduction algorithm to the luma signal.  High-frequency signals will be discarded unless they're larger than the value set here.

Many LaserDisc players use this kind of noise reduction. For command-line decoding, you usually want to disable this and use a better-quality external noise reduction algorithm (ffmpeg provides several).

### PAL and NTSC tabs

There are separate tabs for PAL- and NTSC-specific options. In both cases, there are some options that control how chroma (colour) and luma (brightness) information are separated - the chroma filter - and then some that control how chroma information is turned into actual colours.

### PAL

![](assets/tbc-analyse_ChromaPAL.png)

The 'Chroma filter' radio buttons let you select between three different chroma filters, corresponding to `pal2d`, `transform2d` and `transform3d` at the command line. PalColour is a simple PAL-D decoder, like most monitors, that will give reasonably good results on very poor quality or nonstandard video. The others use the BBC's high-quality Transform PAL algorithm: Transform PAL 2D uses a single field, and Transform PAL 3D uses multiple fields for better quality (but is slower).

The 'Transform threshold' slider controls how Transform PAL identifies chroma information. The default value of 0.4 is usually appropriate, but you can adjust the threshold to make it treat more or less information as chroma, which may be useful on extremely noisy video. (The command-line tool has an additional mode that lets you specify per-frequency thresholds; this isn't supported in tbc-analyse yet.)

'Overlay FFT visualisation' draws a visualisation of the Transform PAL frequency bins on top of the video. If you know a bit about how the Transform PAL algorithm works, you can use this to see how much chroma information it's detecting (brighter colours mean more chroma) and where the symmetries are.

Normally the output of Transform PAL is fed through PalColour's PAL-D decoder to produce colour output. 'Use Simple PAL decoder' uses a PAL-S decoder instead - it produces better vertical colour resolution, but it's sensitive to phase errors in the input (producing "Hanover bars", where adjacent pairs of lines have different hue).

### NTSC

![](assets/tbc-analyse_ChromaNTSC.png)

The 'Chroma filter' radio betters let you choose between three different chroma filters, corresponding to `ntsc1d`, `ntsc2d` and `ntsc3d` at the command line. The 1D decoder is a simple notch filter, producing very poor quality output. The 2D decoder is an adaptive 3-line decoder that uses a heuristic to combine information from adjacent lines within a single field. The 3D decoder uses a heuristic that combines information from lines across five fields. 3D will give the best results, particularly for material like animation that often has repeated content between fields, but it's much slower than 2D.

The 3D filter uses the output from the 2D filter, which in turn uses the output of the 1D filter. So if you're seeing an artefact in the 3D output, you can often check the 2D output and the 1D output to see where it came from.

'Phase compensating decoder' adjusts automatically for small chroma phase errors by measuring the colourburst on each line. ld-decode and vhs-decode already do a first pass at this during decoding, but enabling this option will usually improve things further, especially for noisy sources. It is turned on by default for tape-sourced video.

Unticking 'Enable adaptive filter' disables the 3D filter's heuristic, making it always compute chroma based on the difference from the previous frame. This will produce horrible results for moving images, but essentially perfect output for a still image, so you can use it to get the best quality output if there is absolutely no motion between this frame and the previous one.

'Overlay adaptive filter visualisation' shows you what source the 3D heuristic is using for each sample in the image. Red means the same line, yellow the same field, green field -1 or +1, blue field -2 and purple field +2.

'Chroma noise reduction' applies a simple noise reduction algorithm to the chroma signals.  High-frequency signals will be discarded unless they're larger than the value set here. Many LaserDisc players use this kind of noise reduction. For command-line decoding, you usually want to disable both of these and use a better-quality external noise reduction algorithm (ffmpeg provides several).

# The Help menu

The help menu contains an about option that displays information about the application.
