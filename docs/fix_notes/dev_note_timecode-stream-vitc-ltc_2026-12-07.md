# DEV NOTE — timecode stream: VITC done, LTC converter to do (2026-12-07)

This note records where the timecode work stands and what an LTC-to-stream converter needs. It is written for whoever picks that work up.

## What exists now

Timecode on a tape can sit in two places: in the vertical interval of the picture (VITC) and on a longitudinal audio or address track (LTC). Only VITC is decoded today.

1. `tbc-process-vbi` reads VITC from each field and stores the raw eight groups per field in the metadata (`vitc.vitcData`). `src/tbc-process-vbi/vitccode.cpp`.
2. `TimecodeStream` (`src/library/tbc/timecodestream.{h,cpp}`) turns those per-field readings into one timecode per frame:
   - A reading is trusted when both fields of its frame agree, or when another frame within ten seconds continues the same count. A lone misread is dropped.
   - Frames with no trusted reading are counted on from the frames before them. Frames ahead of the first reading are counted back from it.
   - An unbroken stretch of timecode is a *run*. A different count starts a new run only when the running count does not come back within one second, so a repeated frame does not split a run.
   - It handles 25-frame, 30-frame and drop-frame counts, wraps at 24 hours, and carries the user bits of frames that were read.
3. `tbc-export-metadata --timecode-csv <file>` writes the whole track, one row per frame: `frame,timecode,source,run,userBits`. `--start`/`--length` apply.
4. The start timecode of an export is the timecode of its first frame in that track:
   - `tbc-export-metadata --ffmetadata` writes it as `timecode=`.
   - `tbc-video-export` passes it as `-timecode` when `--export-metadata` is off. `TBCJsonHelper.get_timecode()` in `tbc_json_helper.py` is a Python port of the same rules.
5. What FFmpeg does with the start timecode (checked with the dev-shell FFmpeg 7.1): MOV gets a `tmcd` track with a single sample; MKV gets a `TIMECODE` tag and no track.
6. The whole track goes into the export when `tbc-video-export --export-metadata` is used (see "Carrying the whole track" below):
   - MOV: `tbc-export-metadata --timecode-mov` writes a QuickTime file holding only a `tmcd` track with one sample per run. FFmpeg copies it in (`-map N:d -c:d copy`). `common/mov_timecode.py` then puts back the flags FFmpeg clears.
   - MKV: `tbc-export-metadata --timecode-srt` writes one cue per frame; it is muxed as a subtitle track named `Timecode`, flagged not default.

## LTC-to-stream converter (to do)

### What LTC is

- 80 bits per frame, biphase-mark coded: a transition at every bit boundary, and a second one mid-bit for a 1. Bit rate is 80 × frame rate (2000 bit/s at 25, about 2398 at 29.97).
- Bits 0–63 carry the same time digits, flags and user bits, in the same positions, as VITC's eight groups. An LTC decoder can therefore produce the same eight raw groups and reuse `VitcDecoder::decode()` unchanged. The one difference: the bit VITC uses as its field mark (bit 27 at 30 frames, bit 59 at 25) is LTC's biphase polarity-correction bit.
- Bits 64–79 are the sync word `0011 1111 1111 1101`. It reads differently backwards, which is how direction is detected.
- LTC has **no CRC**. Validation is the sync word, the digits being a real time, and continuity from word to word.

### Where the LTC comes from

An audio file captured with the tape: a linear audio channel, a HiFi channel, or the deck's timecode output recorded as audio. It needs to be time-aligned with the TBC first (`audio-align`), or the offset has to be estimated.

### Proposed shape

1. **Demodulate.** High-pass the audio (hum and DC), find zero crossings with hysteresis, and classify the gaps between them as half or whole bit periods against a tracked period. Tape LTC has rounded edges and level changes, so do not slice at a fixed level.
2. **Frame.** Find the sync word, then take 80 bits at a time. Ignore words whose sync word is reversed.
3. **Decode.** Bits 0–63 into the eight groups, then `VitcDecoder::decode()`.
4. **Place in time.** Each word has an audio sample position. Map it to a TBC frame through the per-field `audioSamples` in the metadata (the exporter's `get_audio_trim_seconds` already does this sum) or the nominal rate for an aligned file. Note that a word labels the frame during which it was recorded; a reader only knows the value once the word has ended.
5. **Build the stream.** Feed `TimecodeStream::fromReadings()` with one reading per frame. Its trust rule (a neighbour within ten seconds on the same count) is what stands in for the missing CRC.
6. **Emit** the same CSV as `--timecode-csv`, with `ltc` in the `source` column.

### Decisions to make first

- **Where the result lives.** Either a new `ltc` block per field in the TBC metadata (JSON and SQLite schema, plus the metadata converter), or a sidecar: the timecode CSV becomes the interchange file and the export tools gain a "use this timecode file" input. The sidecar is far less invasive and is the suggested first step.
- **VITC and LTC together.** They can legitimately differ on one tape (time of day in one, record run in the other). Build one stream per source and let the user choose which feeds the export; do not merge them. `TimecodeStream::FrameReadings` holds exactly two readings per frame, which suits either source alone.
- **Own decoder or libltc.** libltc (LGPL-3) has a mature decoder and encoder. Using it means packaging it for the Linux, macOS and Windows builds. Its availability in this project's pinned nixpkgs has not been checked. A decoder for play-speed captures is a few hundred lines.

## Carrying the whole track in the exported file

A single start timecode is wrong from the first break onwards. What is implemented, and what was found on the way:

| Carrier | State | Reads as timecode in an editor | Survives breaks |
| --- | --- | --- | --- |
| MOV `tmcd` track, one sample per run | done | the start does; whether an editor follows later samples is untested | yes |
| MKV subtitle track, one cue per frame | done | no (players list it with the subtitles) | yes |
| LTC audio track generated from the stream | not done | yes, in editors that read LTC from audio | yes |
| One export per run, each with its own start timecode | not done | yes | yes (no break inside a file) |
| Sidecar CSV (`--timecode-csv`) | done | no | yes |

Findings:

- FFmpeg's MOV muxer copies a `tmcd` track from another MOV with all its samples and durations, and links it to the video track (`tref`). It ignores the `timecode` metadata tag when it does (it says so at warning level).
- It writes the track's sample description again with the flags field zero, so drop-frame is lost: 01:00:00;00 comes out as 00:59:56:12. `-metadata:s:d:0 timecode=...` and `-metadata timecode=...` do not bring it back. The exporter copies the four flag bytes over after the mux (`_finish_mov_timecode_track`).
- Matroska has no timecode track type, and FFmpeg's Matroska muxer takes only video, audio, subtitles and attachments. Matroska does define a per-block SMPTE ST 12-1 timecode (BlockAdditional mapping type 121), but nothing in this toolchain can attach one to the frames an encoder produces. That is why MKV gets a text track.
- A track with both drop-frame and non-drop runs cannot be flagged correctly: one sample description, one flag. The flag of the first exported frame is used.
- An MKV export is remuxed by mkvmerge when the picture is anamorphic (`_normalize_mkv_display_aspect`); the Timecode track and its not-default flag survive that.

Still open:

- **LTC audio track.** This is the one carrier editors read as timecode from an MKV. It needs a biphase encoder (the inverse of the decoder described above) and should be opt-in, since a player would otherwise play the LTC as sound.
- **MP4 and MXF** still get the start timecode only. FFmpeg can write a `tmcd` track into MP4 (`-write_tmcd`); MXF timecode components with breaks have not been looked at.
- The track is only muxed with `--export-metadata`. Without it the export has the start timecode (`-timecode`).

Export segments (the `tbc-seg-edit` branch): each part is exported with its own track, but a `tmcd` track does not survive FFmpeg's concat demuxer (the joined file got one sample, the first part's start). The join therefore asks `tbc-export-metadata --timecode-mov --timecode-ranges <first-last,...>` for one track covering the frames kept and copies that in. An MKV needs nothing extra: the parts' `Timecode` subtitle tracks concatenate correctly.

## Loose ends from the VITC work

- `--timecode-csv` is CLI only; the `tbc-export-metadata` dialog has no checkbox for it.
- tbc-analyse still shows the raw VITC of the current frame. It could show the track's timecode, mark filled frames, and list the runs.
- The start-timecode rules exist twice: `TimecodeStream` in C++ and `get_timecode()` in Python. The `timecode-parity` test (`scripts/test-timecode-parity.py`) compares them frame by frame on 40 randomised damaged-VITC captures, so a change to one that is not made to the other fails the build. The duplication goes away if the exporter always takes the value from `tbc-export-metadata`.
- The second VITC reading (`VitcCode::decodeDegradedLine`) assumes the nominal 115 bits per line across the whole code, and its thresholds (20 IRE minimum swing, eye opening 2.5) were set on synthetic lines with white noise. No capture with real VITC was available when it was written. It needs checking against real tapes.
- User bits are carried but not interpreted (date, reel number).
