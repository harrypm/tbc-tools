# tbc-process-vbi

**VBI Data Extraction and Decoding**

## Overview

tbc-process-vbi extracts and decodes Vertical Blanking Interval (VBI) data from TBC files. It reads embedded metadata such as frame numbers, time codes, chapter marks, user codes, and closed captions, updating the TBC metadata for use by other tools.

## Features

### VBI Data Types

#### Frame Numbering
- **CAV Frame Numbers**: Picture numbers from CLV/CAV discs
- **Frame Identification**: Unique frame identifiers
- **Frame Mapping**: Correlates disc frames to capture fields

#### Chapter Information
- **Chapter Marks**: Chapter stop codes
- **Chapter Numbers**: Sequential chapter identification
- **Program Markers**: Program/title boundaries

#### Time Codes
- **IEC Time Code**: Standard time code format (HH:MM:SS:FF)
- **Vertical Interval Time Code (VITC)**: Where available. Every line VITC may be on is tried. A line the plain slicer (fixed 40 IRE level, one sample per bit) cannot decode gets a second reading that finds the code by its synchronisation bits, slices at the line's own levels and averages each bit, which recovers weak, lifted and noisy codes and codes with a glitch ahead of them. The per-field result is raw; `tbc-export-metadata --timecode-csv` joins it into a per-frame timecode track.

#### User Data
- **User Codes**: Custom data embedded by disc manufacturer
- **Program Status**: Lead-in, lead-out, disc side
- **Picture Stop**: Still frame markers

#### NTSC Specific
- **Closed Captions**: Line 21 CC data (CEA-608), sliced by the shared `tbc::vbi` CTA-608 slicer (`src/library/tbc/vbi/cc608_slicer.*`): run-in I/Q clock lock, centre-integrated soft bits, single-bit parity repair
- **Video ID**: White flag, chapter/frame codes
- **AmigaVision**: Amiga metadata (if present)

### Processing Options
- **Line Selection**: Process specific VBI lines
- **Format Override**: Force specific VBI format
- **Range Processing**: Process specific frame ranges
- **Validation**: Verify VBI data integrity

## Usage

### Basic Syntax
```bash
tbc-process-vbi [options] <input.tbc>
```

## Options

#### Common Options
- `-h, --help`: Display help on command-line options
- `-v, --version`: Display version information
- `-d, --debug`: Show debug information
- `-q, --quiet`: Suppress info and warning messages

#### Processing Control
- `--input-metadata <filename>`: Specify the input metadata file (default input.db)
- `--output-metadata <filename>`: Specify the output metadata file (default same as input)
- `-n, --nobackup`: Do not create a backup of the input metadata
- `-t, --threads <number>`: Specify the number of concurrent threads (default is the number of logical CPUs)

#### Processing Options (select which data types to decode)
By default the four in-process VBI decoders run (biphase VBI, NTSC-specific, VITC, closed captions). Teletext HTML export and VITS metrics processing are **off by default** (most tapes have no teletext; VITS is only needed when the video has been modified and SNR must be recomputed). Each type can be toggled:

- `--no-vbi-core`: Disable biphase VBI decoding (frame number/timecode/chapter/user code on lines 16-18)
- `--no-ntsc`: Disable NTSC-specific decoding (FM code/white flag/video ID)
- `--no-vitc`: Disable VITC (vertical interval timecode) decoding
- `--no-closed-captions`: Disable closed caption (CEA-608) decoding
- `--teletext`: Enable integrated teletext HTML export (off by default; failure is non-fatal — VBI metadata is preserved and the run still exits 0)
- `--vits`: Enable VITS metrics processing (off by default; runs the VITS analyser in-process as a mode of this tool; failure is non-fatal)
- `--no-teletext-html`: Legacy alias — forces teletext off (kept for backward compatibility with older scripts)

Teletext options (only used with `--teletext`): `--teletext-html-dir <directory>`, `--teletext-tape-format <name>` (default `vhs`), `--teletext-min-duplicates <number>` (default `1`).

#### Arguments
- `input`: Input TBC file (required)

### Examples

#### Basic VBI Processing
```bash
tbc-process-vbi input.tbc
```

#### Process with Multiple Threads
```bash
tbc-process-vbi -t 8 input.tbc
```

#### Don't Create Backup
```bash
tbc-process-vbi -n input.tbc
```

#### Debug Mode
```bash
tbc-process-vbi -d input.tbc
```

## VBI Line Locations

### PAL
- **Line 16**: Frame number (most common)
- **Line 17**: IEC time code, chapter marks
- **Line 18**: User code, program status
- **Line 19**: Additional metadata (some discs)

### NTSC
- **Line 10-11**: Frame number (field 1)
- **Line 12-13**: IEC time code (field 1)
- **Line 14**: Chapter, user codes (field 1)
- **Line 21**: Closed captions (both fields)
- **Line 273-274**: Frame number (field 2)

## Output Information

After processing, metadata is updated with:

### VBI Data Structure

### Closed Caption Data

## Data Validation

tbc-process-vbi validates:
- **Checksum**: Hamming codes, parity bits
- **Continuity**: Frame number sequences
- **Format**: Proper VBI format structure
- **Range**: Values within expected bounds

Invalid data is:
- Flagged in debug output
- Not written to metadata (preserved as null)
- Reported in statistics (if enabled)

## Technical Details

### Input Format
- TBC files with VBI lines intact
- Associated SQLite metadata
- Supports PAL, NTSC, PAL-M standards

### Processing Algorithm
1. Load TBC metadata
2. For each field:
   - Extract VBI lines from TBC data
   - Decode according to standard (PAL/NTSC)
   - Validate checksums and format
   - Update metadata with decoded information
3. Write updated metadata

### Performance
- **Speed**: 200-500 fps (I/O bound)
- **Memory**: Approximately 50MB + field cache
- **Threading**: Single-threaded

### VBI Decoding Standards
- **IEC 60857**: PAL VBI standard (White Book)
- **EIA-J**: NTSC LaserDisc standard
- **CEA-608**: Closed captioning standard
- **SMPTE RP-157**: AmigaVision metadata

## Quality Considerations

### Best Practices
1. **Run Early**: Process VBI before dropout correction
2. **Check Statistics**: Use --statistics to verify decode success
3. **Validate**: Inspect results with tbc-analyse VBI dialog
4. **Line Selection**: Use correct lines for your disc type

### Common Issues
- **Poor RF Quality**: Results in failed VBI decodes
- **Non-Standard Discs**: May use different line locations
- **Worn Discs**: VBI may be damaged/inconsistent

## Pipeline Usage

Typical position in processing pipeline:

```bash
# Standard LaserDisc workflow
ld-decode input.ldf capture.tbc
tbc-process-vbi capture.tbc              # Run before dropout correction
tbc-dropout-correct capture.tbc corrected.tbc
tbc-chroma-decoder corrected.tbc output.rgb
```

## Troubleshooting

### Issues

**No VBI data extracted:**
- Verify disc contains VBI data (not all discs do)
- Try different --vbi-lines range
- Check --statistics for decode errors
- Inspect with tbc-analyse to verify VBI lines are visible

**Incorrect frame numbers:**
- May be non-standard disc (use --force-standard)
- Check for multi-format discs (PAL/NTSC hybrid)
- Verify proper field order in metadata

**Closed captions not extracted:**
- NTSC only feature (not available on PAL)
- Use --closed-captions option explicitly
- Check line 21 quality in tbc-analyse

**Inconsistent chapter marks:**
- Normal for some discs (chapters may be sparse)
- Validate with physical disc documentation


## Input/Output