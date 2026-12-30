# Encoding video files to TBC

tbc-chroma-encoder turns a video file into a PAL or NTSC TBC, the format ld-decode and vhs-decode write, so it can go through the same tools as a capture: tbc-analyse, tbc-process-vbi, tbc-chroma-decoder and tbc-video-export. The video's timecode is written into the vertical blanking interval (VBI) as VITC, and its closed captions or subtitles as CTA-608 captions, where tbc-process-vbi reads them back as it would from a tape.

Uses include test material with known timecode and captions, edited or restored programmes brought back into a TBC workflow, and reference signals for decoder work.

This guide uses the encoder's window. Every setting in it is also a command-line option: see [tbc-chroma-encoder](../Tools/tbc-chroma-encoder.md) for all of them and for how each kind of video is converted.


## 1. Open the window

- **Windows**: double-click `tbc-chroma-encoder.exe`, or drop video files onto it in Explorer: the window opens with them queued.
- **Linux**: the **tbc-chroma-encoder** entry in the application menu (builds installed with `cmake --install`), or run `tbc-chroma-encoder` in a terminal.
- **macOS**: run `tbc-chroma-encoder` from the tbc-tools app's `Contents/MacOS` folder, where the other tools are.
- **Any system**: `tbc-chroma-encoder --gui [video files...]`.


## 2. Add the video files

Drop video files anywhere on the window, or use **Add files...**. They are encoded in turn, top to bottom. Each TBC goes beside its video, named after it (`holiday-1994.mov` becomes `holiday-1994.tbc`), unless you choose an **Output folder**.

TBCs are large: a PAL TBC takes about 2.1 GB per minute, an NTSC one about 1.7 GB per minute, and S-Video output writes a second file of the same size. Choose an output folder with room for them.

![](../Tools/assets/tbc-chroma-encoder_Main_Window.png)


## 3. Check the Selected file pane

Click a file in the list. The **Selected file** pane shows what the encoder found in it and what it will do (the same report as `--dry-run` on the command line):

- **Output files**: the TBC, the chroma TBC for S-Video, the metadata file, and any files an earlier encode to the same name left that this encode removes (see step 5).
- **Source** and **Output**: the picture size and frame rate, and PAL or NTSC, chosen from the frame rate. Set **System** to choose.
- **Picture** and **Rate conversion**: how the picture is placed in the 4:3 frame, and how the frame rate is converted. For example, 23.976 Hz film becomes PAL by playing 4% fast, and NTSC by 2:3 pulldown.
- **Subtitle tracks**, **Caption sources**, **Captions** and **VITC**: where the captions and the timecode come from. "Captions: none" means nothing in the file or beside it can become captions (step 4).

The **Command** box shows the exact command line the window runs for that file.


## 4. Captions and subtitles

The encoder takes its captions from the first of these that it finds:

1. The **Caption file**: a Scenarist SCC file, a subtitle file (`.srt`, `.ass`, `.ssa`, `.vtt`), or another video file, whose first subtitle track is used. Dropping a caption or subtitle file onto the window sets it.
2. The subtitle track chosen in **Subtitles**, when a track number is chosen there.
3. Captions carried in the video itself: ATSC A/53 captions (MPEG-2, H.264, HEVC; DVD line 21 data in MPEG-2), or a QuickTime/MP4 caption track.
4. An `.scc` file, then a subtitle file, beside the video with the same name (`holiday-1994.srt` beside `holiday-1994.mov`).
5. With **Subtitles** on auto: one of the video's text subtitle tracks, a complete English one first.

Subtitles become pop-on captions on CC1: up to four rows of 32 characters, with italics kept.

Upscaled or re-encoded copies often lose their subtitle tracks: an upscale exported to ProRes, for example, keeps only the picture. Set **Caption file** to the original video and its subtitles are used. They are timed from the start of the copy, so they line up when the copy starts where the original does.

Bitmap subtitles (DVD, Blu-ray, DVB) are pictures, and cannot become captions.


## 5. Output mode and metadata

- **CVBS / Composite**: one TBC holding the composite signal, as from a composite capture.
- **S-Video (Y/C)**: `<name>.tbc` holds the luma with the syncs and the VBI, and `<name>_chroma.tbc` the chroma, as vhs-decode writes an S-Video capture.
- **Metadata**: **JSON** (`<name>.tbc.json`, the default, as ld-decode and vhs-decode write it) or **SQLite** (`<name>.tbc.db`). tbc-tools reads both.

Encoding again to the same name replaces the TBC. Other tools would read an older metadata file in the other format, or an older `_chroma.tbc`, together with the new TBC, so the encoder removes them. The window lists them and asks first.


## 6. Try a short encode first

To check a file before encoding all of it, set **Frames** to, for example, 250 (10 seconds of PAL). The log then says how many captions fall inside those frames, or on which frame the first one appears.


## 7. Encode

Click **Encode**. The progress bar and the log follow each file. Where a TBC of the same name exists, the window asks before overwriting it.

With **Read the VBI back with tbc-process-vbi** ticked (the default), the metadata also gets the VITC and captions decoded back from the signal, as for a real capture.

![](../Tools/assets/tbc-chroma-encoder_Encode_finished.png)


## 8. Check the result

- Open the TBC in **tbc-analyse**. The VITC readout shows the timecode, and **Closed Captions...** the decoded captions.
- tbc-analyse's export (tbc-video-export) carries the captions and the timecode into the video file it makes.
- To export the captions as an SCC file: `tbc-export-metadata --closed-captions holiday-1994_captions.scc holiday-1994.tbc.json`. See [Working with subtitles](Working-with-subtitles.md). Do not name it `holiday-1994.scc` beside the video: an `.scc` with the video's name is a caption source (step 4), and would be used instead of the subtitles the next time the video is encoded.
- To export the timecode of every frame as CSV: `tbc-export-metadata --timecode-csv holiday-1994.csv holiday-1994.tbc.json`.


## The same from the command line

```
# The window's defaults: composite, JSON metadata, VBI read back
tbc-chroma-encoder --process-vbi holiday-1994.mov

# S-Video, SQLite metadata, captions from the original video, first 250 frames
tbc-chroma-encoder --process-vbi --output-mode svideo --metadata-format db --cc-file episode01.mkv --frames 250 episode01_upscaled.mov

# What a file holds and how it would be converted, without encoding
tbc-chroma-encoder --dry-run episode01_upscaled.mov
```
