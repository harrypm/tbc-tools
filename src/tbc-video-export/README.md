# TBC-Video-Export

<img alt="tbc-video-export icon" src="assets/icon.ico" width=100>

---

Tool for exporting S-Video and CVBS-type TBCs to video files. ([VHS-Decode & CVBS-Decode](https://github.com/oyvindln/vhs-decode) / [LaserDisc-Decode](https://github.com/happycube/ld-decode))  

This is just a fancy wrapper for `tbc-tools` and `FFmpeg`.

# Installation

### Windows, Linux and macOS

You can find the latest binaries on the [releases](https://github.com/JuniorIsAJitterbug/tbc-video-export/releases) page.

### PyPI
```
pipx install tbc-video-export
```

# Input Files

The input is the TBC file (with or without extension); the remaining files are auto-detected from the same directory and stem:

| Type | Recognised luma/combined file | Recognised chroma file |
|------|-------------------------------|------------------------|
| CVBS (combined) | `input.tbc` | - |
| S-Video (Y/C) | `input.tbc` + | `input_chroma.tbc` |
| S-Video (Y/C, decode-orc) | `input.tbcy` | `input.tbcc` |
| S-Video (Y/C, alternate) | `input.ytbc` | `input.ctbc` |

Metadata is auto-detected as `<stem>.tbc.json`. When only a SQLite `<stem>.tbc.db` exists (as written by decode-orc), it is auto-converted to JSON on load using `tbc-metadata-converter`, and the converted `.tbc.json` is saved next to the source for reuse (a read-only source directory falls back to a temporary copy). An explicit `--input-tbc-json` may also point directly at a `.db`. A plain `.tbc` without a separate chroma file is exported as combined; `.tbcy`/`.ytbc` luma files are always exported as S-Video, with or without their chroma companion.

# Progressive (240p/288p) Sources

Game consoles, home computers and some test generators send progressive video. Every field is then a complete picture, drawn on the same lines as the one before it. A decode marks this in its metadata with `"scanType": "progressive"` in `videoParameters`; tape-decode's cvbs-decode 240p and 288p profiles write it. Without the key the source is interlaced.

For a progressive source the exporter outputs each field as a progressive picture of its own:

- The rate is the field rate: 59.94 pictures per second for 525-line systems, 50 for 625-line.
- Each frame of the `--start`/`--length` range gives two pictures, in the order they were captured.
- The height is the field's: 240-244 lines for 525-line, 288 for 625-line (`--d1`: 720x243, 720x288). A 4:2:2 or 4:2:0 profile adds a black line under an odd height (720x244). The pixel aspect ratio is halved, so the picture keeps its shape.
- `--line-double` repeats every line, giving the height of a frame (480-488, 576; `--d1`: 720x486, 720x576) at the frame's pixel aspect ratio.
- No interlaced coding is used, and web profiles skip their deinterlacer.

Options that don't fit progressive video are refused: `--reverse` (each field is its own picture, so there is no field order to reverse), the D10 (IMX) profile (an interlaced format), and `--line-double` on an interlaced source.

`--field-order tff` or `bff` exports a progressive source as interlaced frames, two fields woven into each frame, as before.

# Basic Usage

### Windows
```
tbc-video-export.exe input.tbc
```

### Linux
```
tbc-video-export.AppImage input.tbc
```

### macOS
> [!TIP]
> You can add the application to your `PATH` by creating a symlink:  
> `ln -s /Applications/tbc-video-export.app/Contents/MacOS/tbc-video-export /usr/local/bin/tbc-video-export`.
```
tbc-video-export input.tbc
```
or (*without symlink*)
```
/Applications/tbc-video-export.app/Contents/MacOS/tbc-video-export input.tbc
```

### PyPI
> [!IMPORTANT]
> Use `pipx ensurepath` to add the application to your `PATH`. If you install via `pip` you need to do this manually.
```
tbc-video-export input.tbc
```

# Help 

- `--help` - List all available arguments.  
- `--list-profiles` - List all FFmpeg profiles.  
- `--profile` - Select FFmpeg profile.
- `--dump-default-config` - Dump the FFmpeg profiles config to `tbc-video-export.json`, allowing the creation and editing of profiles.

## Readout Terminal

### CVBS (Combined)

![tbc-video-export-readout-cvbs](https://github.com/JuniorIsAJitterbug/tbc-video-export/wiki/assets/gifs/Windows_Terminal_tbc-video-export_v0.1.0b2_Composite.gif)

### S-Video (Y + C)

![tbc-video-export-readout-s-video](https://github.com/JuniorIsAJitterbug/tbc-video-export/wiki/assets/gifs/Windows_Terminal_tbc-video-export_v0.1.0b2_S-Video.gif)

# Credits 

- [JuniorIsAJitterbug](https://github.com/JuniorIsAJitterbug/) - Development
- [Harry Munday](https://github.com/harrypm/) - Documentation, testing, ideas and images

# Disclaimer

This is my first major Python project. If you have any comments, suggestions, or improvements, feel free to create an issue, do a pull request, or ask on the [Domesday86](https://discord.gg/pVVrrxd) discord.
