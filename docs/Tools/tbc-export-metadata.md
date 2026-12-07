## tbc-export-metadata
This application reads ld-decode metadata (`.db` or `.json`) and exports information in standard formats that other tools can read. It can also write decode-export JSON (`.export.json`) directly from SQLite metadata. At present, it can export:

- Decode export metadata JSON (`--export-json` / `--output-json`)
- Per-frame signal quality information from the VITS test signals, as CSV
- Per-frame LaserDisc VBI control signals, as CSV
- LaserDisc navigation information, as Audacity labels
- LaserDisc navigation information, as FFMETADATA1 (which FFmpeg can use to add chapter navigation to a video file, including VITC `timecode` when available)
- FFmpeg readvitc filter style VITC text, as `lavfi.readvitc.*` key lines for every frame
- The per-frame timecode track rebuilt from VITC, as CSV
- Closed Captions, as SCC format (which tools like [ttconv](https://github.com/sandflow/ttconv) can read)

Syntax:

tbc-export-metadata \<options> \<input>

```
Options:
  -h, --help                Displays help on commandline options.
  --help-all                Displays help including Qt specific options.
  -v, --version             Displays version information.
  -d, --debug               Show debug
  -q, --quiet               Suppress info and warning messages
  -g, --gui                 Launch metadata export GUI
  --input <file>            Specify input metadata file
  --input-sqlite <file>     Alias for --input
  --export-json             Write decode export metadata JSON (<input>.export.json by default)
  --output-json <file>      Specify decode export metadata JSON output file (implies --export-json)
  --vits-csv <file>         Write VITS information as CSV
  --vbi-csv <file>          Write VBI information as CSV
  --audacity-labels <file>  Write navigation information as Audacity labels
  --ffmetadata <file>       Write navigation information as FFMETADATA1 (includes VITC timecode when available)
  --ffmpeg-vitc <file>      Write FFmpeg readvitc filter style VITC text (lavfi.readvitc.*)
  --timecode-csv <file>     Write the per-frame timecode track rebuilt from VITC as CSV
  --start <frame>           FFMETADATA and timecode CSV export start frame (1-based)
  --length <frames>         FFMETADATA and timecode CSV export frame length
  --closed-captions <file>  Write closed captions as Scenarist SCC V1.0 format

Arguments:
  input                     Specify input metadata file
```

### Timecode track

`--ffmpeg-vitc` writes the VITC exactly as each frame gave it. `--timecode-csv` and the FFMETADATA `timecode` line use the timecode track rebuilt from it instead:

- Both fields of every frame are read. A reading is trusted when the two fields agree, or when another frame within ten seconds continues the same count, so an isolated misread is dropped.
- Frames with no trusted reading are counted on from the frames before them, and the frames ahead of the first reading are counted back from it.
- A different count starts a new run (an edit on the tape) only when the running count does not come back within a second, so a repeated frame does not break the track.

The FFMETADATA `timecode` is the timecode of the first exported frame (`--start`), whether or not that frame itself carried readable VITC. If the timecode is not continuous over the export, the tool says up to which frame the start timecode holds.

The CSV has one row per frame:

```csv
frame,timecode,source,run,userBits
1,10:00:00:00,filled,1,
11,10:00:00:10,vitc,1,00000000
301,11:00:00:00,vitc,2,00000000
```

- `frame`: 1-based frame number in the TBC
- `timecode`: `HH:MM:SS:FF`, or `HH:MM:SS;FF` for drop-frame; empty when the capture has no usable VITC
- `source`: `vitc` (read from this frame), `filled` (counted on from other frames) or `none`
- `run`: number of the unbroken stretch of timecode the frame belongs to
- `userBits`: the eight VITC binary groups as hex, first group last; only for frames that were read
