from __future__ import annotations

import logging
from dataclasses import dataclass
from functools import cached_property
from typing import TYPE_CHECKING

from tbc_video_export.common import VideoSystemData, consts, exceptions
from tbc_video_export.common.enums import (
    ChromaDecoder,
    ExportMode,
    FieldOrder,
    FlagHelper,
    TBCType,
    VideoSystem,
)
from tbc_video_export.common.field_order import (
    DEFAULT_PADDING,
    compute_is_tff,
    compute_top_pad_lines,
)
from tbc_video_export.common.utils import ansi
from tbc_video_export.config.config import GetProfileFilter
from tbc_video_export.process.parser.export_state import ExportState

if TYPE_CHECKING:
    from tbc_video_export.common.file_helper import FileHelper
    from tbc_video_export.common.tbc_json_helper import TBCJsonHelper
    from tbc_video_export.config.config import Config
    from tbc_video_export.config.profile import Profile
    from tbc_video_export.opts import Opts


@dataclass
class ProgramState:
    """Stores the program state."""

    opts: Opts
    config: Config
    file_helper: FileHelper
    export = ExportState()

    @property
    def current_export_mode(self) -> ExportMode:
        """Return the current export mode.

        This will return export_mode unless it has been set manually.
        """
        if not getattr(self, "_current_export_mode", False):
            return self.export_mode

        return self._current_export_mode

    @current_export_mode.setter
    def current_export_mode(self, export_mode: ExportMode) -> None:
        """Set the current export mode."""
        logging.getLogger("console").debug(
            f"Current export mode changed from {self.current_export_mode.name} "
            f"to {export_mode.name}."
        )
        self._current_export_mode = export_mode

    @property
    def tbc_json(self) -> TBCJsonHelper:
        """Return TBC JSON helper."""
        return self.file_helper.tbc_json

    @cached_property
    def export_mode(self) -> ExportMode:
        """The export mode of the program.

        This determines the processes that will run and their configuration.
        """
        tbc_types = self.tbc_types

        # overwrite export mode if opts set
        if self.opts.luma_4fsc:
            return ExportMode.LUMA_4FSC

        # set export mode
        match tbc_types:
            case TBCType.LUMA:
                return ExportMode.LUMA

            case _ as tbc_types if TBCType.CHROMA in tbc_types:
                # MONO on a Y/C source means "luma only": process the Y TBC
                # and leave the C TBC alone (MONO cannot decode a chroma pass).
                return (
                    ExportMode.LUMA
                    if self.opts.luma_only or self.opts.chroma_decoder is ChromaDecoder.MONO
                    else ExportMode.CHROMA_MERGE
                )

            case TBCType.COMBINED:
                return (
                    ExportMode.LUMA_EXTRACTED
                    if self.opts.luma_only
                    else ExportMode.CHROMA_COMBINED_LD
                    if self.file_helper.is_combined_ld
                    else ExportMode.CHROMA_COMBINED
                )

            case _:
                raise exceptions.TBCTypeError(
                    f"No export mode found for tbc type {tbc_types}."
                )

    @cached_property
    def tbc_types(self) -> TBCType:
        """List of TBC types detected."""
        return self.file_helper.tbc_types

    @cached_property
    def video_system(self) -> VideoSystem:
        """Video system detected."""
        return (
            self.tbc_json.video_system
            if self.opts.video_system is None
            else self.opts.video_system
        )

    @cached_property
    def video_system_data(self) -> VideoSystemData:
        """Video system data."""
        return VideoSystemData.get(self.video_system)

    @cached_property
    def decoder_luma(self) -> ChromaDecoder:
        """Chroma decoder for Luma TBCs."""
        if self.opts.chroma_decoder_luma is not None:
            return self.opts.chroma_decoder_luma

        return ChromaDecoder.MONO

    @cached_property
    def decoder_chroma(self) -> ChromaDecoder:
        """Chroma decoder for Chroma/Combined TBCs."""
        if self.opts.chroma_decoder is None:
            return self.video_system_data.chroma_decoder[self.export_mode]

        return self.opts.chroma_decoder

    @cached_property
    def is_widescreen(self) -> bool:
        """Return true if widescreen is set in json or manually."""
        if self.tbc_json.is_widescreen and self.opts.letterbox:
            raise exceptions.InvalidOptsError(
                "--letterbox should not be used when isWidescreen is set."
            )

        return self.opts.force_anamorphic or self.tbc_json.is_widescreen

    @cached_property
    def decoder_line_preset(self) -> VideoSystemData.ActiveLines:
        """Return decoder line preset from opts/config."""
        video_system = self.video_system_data

        # add full vertical -> vbi crop
        if self.opts.vbi or self.profile.include_vbi:
            return video_system.active_lines["vbi"]

        if self.opts.full_vertical or self.opts.vbi or self.profile.include_vbi:
            return video_system.active_lines["full_vertical"]

        if self.opts.letterbox:
            if self.video_system is VideoSystem.PAL_M:
                raise exceptions.SampleRequiredError(
                    f"{str(self.video_system).upper()} letterbox"
                )

            return video_system.active_lines["letterbox"]

        return video_system.active_lines["default"]

    @cached_property
    def d1_raster(self) -> tuple[int, int, int, int, int, int] | None:
        """Return the D1 raster for --standard/--d1, or None when it is off.

        The result is (first sample, end sample, first frame line, end frame
        line, first picture line, end picture line) in TBC terms, ends
        exclusive. The frame lines are the D1 output; the picture lines are
        the part of it that tbc-chroma-decoder decodes. It outputs the rest
        as black lines (--pad_top/--pad_bottom).

        Across, the raster is the active area as selected (the TBC JSON's
        activeVideoStart/activeVideoEnd, where tbc-analyse saves a reframe),
        resized to 720, so nothing is added at the sides. The active area is
        narrower than the 53.33 us Rec.601 puts in 720 pixels (about 52 us in
        625-line systems), so the picture is that much wider than D1's
        geometry (about 2.6 % in PAL). Without an active area in the JSON the
        Rec.601 stretch of the line is used: 132 sample periods after the
        sync edge in 625-line systems and 122 in 525-line ones, the sync edge
        being at TBC sample 0 (625) or 2 (525) as measured on ld-decode and
        vhs-decode captures.

        Vertically D1 is lines 23-310 and 336-623 (576 lines, the TBC default)
        or lines 21-263 and 283-525 (486 lines). The 525-line TBC default
        stops one line short of that, so it starts one frame line earlier
        here; that line belongs to the second field, which makes the frame
        bottom field first as D1 525 is.

        A reframed active range (--ffrl/--lfrl, or the TBC JSON's own when it
        is not the system default, as tbc-analyse saves it) is the picture.
        Its lines keep their place in the raster and the lines it leaves out
        are black, so the output is still D1 and nothing is resampled
        vertically. A range that starts above the raster moves the raster up
        to start with it (the field order follows); lines past the end of the
        raster cannot be held and are left out.
        """
        if (
            not self.opts.standard
            or self.opts.vbi
            or self.opts.full_vertical
            or self.opts.letterbox
            or self.opts.full_frame
            or self.opts.luma_4fsc
            or self.profile.include_vbi
            # D10 has its own fixed raster (720x608 / 720x512, see the
            # resize_*_d10 filter profiles).
            or self.profile.video_profile.output_format == "mxf_d10"
        ):
            return None

        is_525 = self.video_system in (VideoSystem.NTSC, VideoSystem.PAL_M)
        video_system = self.video_system_data
        sample_rate = self.tbc_json.sample_rate or float(
            video_system.size["4fsc"].width
            * (525 if is_525 else 625)
            * video_system.fps_fraction
        )
        # Across: the selected active area. Without one, the Rec.601 stretch of
        # the line (from 122/132 sample periods after the sync edge, which sits
        # at TBC sample 2 in 525-line systems and 0 in 625-line ones).
        first_sample, end_sample = self.tbc_json.active_video_start, self.tbc_json.active_video_end
        if first_sample is None or end_sample is None or end_sample <= first_sample:
            samples_per_pixel = sample_rate / 13_500_000
            first_sample = round((2 if is_525 else 0) + (122 if is_525 else 132) * samples_per_pixel)
            end_sample = first_sample + round(720 * samples_per_pixel)
        raster_first, raster_end = (39, 525) if is_525 else (44, 620)
        height = raster_end - raster_first

        # The reframed range, where there is one. The system default range is
        # not a reframe: it is one line short of the 525-line raster.
        default_lines = video_system.active_lines["default"]
        first = self.opts.first_active_frame_line or self.tbc_json.first_active_frame_line
        end = self.opts.last_active_frame_line or self.tbc_json.last_active_frame_line
        first = raster_first if first in (None, default_lines.first_frame) else max(first, 1 if is_525 else 2)
        end = raster_end if end in (None, default_lines.last_frame) else min(end, raster_end)
        if first >= end:
            first, end = raster_first, raster_end

        frame_first = min(first, raster_first)
        if end > frame_first + height:
            logging.getLogger("console").warning(
                "D1 holds %d lines: frame lines %d-%d of the active range are left out.",
                height,
                frame_first + height,
                end - 1,
            )
            end = frame_first + height

        # an export segment's framing moves the raster (see segments.py)
        offset_x, offset_y = getattr(self.opts, "segment_d1_offset", (0, 0))
        return (
            first_sample + offset_x,
            end_sample + offset_x,
            frame_first + offset_y,
            frame_first + height + offset_y,
            first + offset_y,
            end + offset_y,
        )

    @cached_property
    def _effective_active_frame_lines(self) -> tuple[int, int]:
        """Return the (first, last) active frame lines the chroma decoder will use.

        Resolution mirrors WrapperTBCChromaDecoder._get_active_line_opts:
        user opts take priority, then a non-default active-line preset, then the
        TBC JSON, then the video-system default preset.
        """
        default_preset = self.video_system_data.active_lines["default"]

        if self.d1_raster is not None:
            return self.d1_raster[2], self.d1_raster[3]

        if self.opts.contains_active_line_opts():
            first = self.opts.first_active_frame_line
            last = self.opts.last_active_frame_line
            if first is not None and last is not None:
                return first, last

        if self.decoder_line_preset != default_preset:
            preset = self.decoder_line_preset
            return preset.first_frame, preset.last_frame

        json_first = self.tbc_json.first_active_frame_line
        json_last = self.tbc_json.last_active_frame_line
        if json_first is not None and json_last is not None:
            return json_first, json_last

        return default_preset.first_frame, default_preset.last_frame

    @cached_property
    def _effective_output_padding(self) -> int:
        """Return the padding amount the chroma decoder will use."""
        if self.d1_raster is not None:
            return 1
        if self.opts.output_padding is not None:
            return self.opts.output_padding
        if (padding := self.decoder_line_preset.padding) is not None:
            return padding
        return DEFAULT_PADDING

    @cached_property
    def woven_field_order(self) -> FieldOrder:
        """Derive the field order (TFF/BFF) of the decoder's weaved frames.

        Replicates tbc-chroma-decoder's OutputWriter field-order logic
        (outputwriter.cpp:174): the weaved frame is TFF when
        ``firstActiveFrameLine % 2 == topPadLines % 2``, else BFF. Computing
        this here lets the ``--field-order auto`` default feed ``setfield`` the
        correct parity so ``bwdif`` deinterlacing does not jitter on BFF
        sources. Falls back to TFF if the active lines cannot be determined.
        """
        trim_to_active = not (self.opts.full_frame or self.opts.luma_4fsc)
        first, last = self._effective_active_frame_lines
        top_pad_lines = compute_top_pad_lines(
            first, last, self._effective_output_padding, trim_to_active
        )
        is_tff = compute_is_tff(first, top_pad_lines)
        return FieldOrder.TFF if is_tff else FieldOrder.BFF

    @cached_property
    def source_field_order(self) -> FieldOrder:
        """Return the field order ``--field-order auto`` resolves to.

        Progressive video (videoParameters.scanType "progressive") is PROG:
        each field is a picture of its own. Interlaced video takes the weaved
        frames' TFF/BFF.
        """
        if self.tbc_json.is_progressive:
            return FieldOrder.PROG
        return self.woven_field_order

    @cached_property
    def separates_fields(self) -> bool:
        """Return whether the export splits the weaved frames into their fields.

        Progressive video exports each field as a frame, at the field rate,
        unless --field-order tff/bff asks for the weaved frames.
        """
        field_order = self.opts.field_order
        if field_order is FieldOrder.AUTO:
            field_order = self.source_field_order
        return self.tbc_json.is_progressive and field_order is FieldOrder.PROG

    @cached_property
    def output_line_map(self) -> tuple[int, int]:
        """Return the output's (field 1, field 2) first broadcast line numbers.

        The MXF VideoLineMap of the exported frame: TBC frame line n is field
        line n // 2 of field n % 2 (broadcast line = field line + 1), and the
        output starts top_pad_lines above the first active frame line (0 when
        the whole frame is exported). Field 2 lines are numbered 313 (625-line)
        or 263 (525-line) after field 1, matching FFmpeg's MXF tables (PAL
        active area -> 23/336).
        """
        trim_to_active = not (self.opts.full_frame or self.opts.luma_4fsc)
        first, last = self._effective_active_frame_lines
        top_pad_lines = compute_top_pad_lines(
            first, last, self._effective_output_padding, trim_to_active
        )
        first_out = max(0, first - top_pad_lines) if trim_to_active else 0
        field2_offset = 263 if self.video_system in (VideoSystem.NTSC, VideoSystem.PAL_M) else 313
        return (first_out + 1) // 2 + 1, first_out // 2 + 1 + field2_offset

    @cached_property
    def dry_run(self) -> bool:
        """Whether the program will execute the procs or just print them."""
        return self.opts.dry_run

    @property
    def profile(self) -> Profile:
        """Return selected profile."""
        return self.config.get_profile(
            GetProfileFilter(
                self.opts.profile,
                self.opts.hwaccel_type,
                self.video_system,
            )
        )

    @cached_property
    def dropout_correct_range(self) -> tuple[int, int | None] | None:
        """Frames tbc-dropout-correct processes for a ranged export.

        Returns (start, length) - length None meaning to the end - or None when
        the whole TBC is processed. The range reaches 8 frames either side of
        the export so the decoders' look-behind and look-ahead are covered.
        """
        margin = 8
        export_start = 1 if self.opts.start is None else max(1, self.opts.start)
        if export_start == 1 and self.opts.length is None:
            return None
        start = max(1, export_start - margin)
        length = (
            None
            if self.opts.length is None
            else (export_start - start) + self.opts.length + margin
        )
        return start, length

    @cached_property
    def total_frames(self) -> int:
        """Total frames detected from the TBC json."""
        tbc_frame_count = self.tbc_json.frame_count
        start_frame = 1 if self.opts.start is None else max(1, self.opts.start)
        remaining_frames = max(0, tbc_frame_count - (start_frame - 1))
        length = (
            self.opts.length
            if self.opts.length is not None
            else remaining_frames
        )

        return min(remaining_frames, max(0, length))

    def __str__(self) -> str:
        """Return formatted string of program state."""
        log_files: list[str] = []

        if self.opts.log_process_output:
            log_files.append(f"{consts.CURRENT_TIMESTAMP}_*.log")

        if self.opts.debug:
            log_files.append(f"{consts.CURRENT_TIMESTAMP}_debug.log")

        log_files_str = "Disabled" if not log_files else ", ".join(log_files)

        match self.current_export_mode:
            case ExportMode.CHROMA_MERGE:
                decoders = f"{self.decoder_luma} + {self.decoder_chroma}"
                export_mode = "Luma + Chroma (merged)"

            case ExportMode.CHROMA_COMBINED | ExportMode.CHROMA_COMBINED_LD:
                decoders = f"{self.decoder_chroma}"
                export_mode = "Luma + Chroma (combined)"

            case ExportMode.LUMA_4FSC:
                decoders = f"{TBCType.NONE}"
                export_mode = "Luma (4FSC)"

            case ExportMode.LUMA_EXTRACTED:
                decoders = f"{self.decoder_luma}"
                export_mode = "Luma (extracted)"

            case ExportMode.LUMA:
                decoders = f"{self.decoder_luma}"
                export_mode = "Luma"

        if all(
            t in FlagHelper.get_flags(self.tbc_types)
            for t in (TBCType.LUMA, TBCType.CHROMA)
        ):
            tbc_type = "S-Video (Y+C)"
        else:
            tbc_type = "Composite (CVBS)"

        two_step_mode_str = "(two-step)" if self.opts.two_step else ""

        output_file: list[str] = []
        profile: list[str] = []

        if self.opts.two_step:
            output_file.append(str(self.file_helper.output_video_file_luma))

        output_file.append(str(self.file_helper.output_video_file))

        profile.append(
            self.profile.name
            + (ansi.error_color(" **DEPRECATED**") if self.profile.deprecated else "")
        )

        output_files = ", ".join(output_file)
        profiles = (
            f"{', '.join(profile)} "
            f"{'[external]' if self.config.get_config_file() is not None else ''}"
        )

        col_w: dict[str, int] = {
            "k1": 32,
            "v1": 7,
            "k2": 31,
            "v2": 17,
            "k3": 33,
            "v3": 50,
        }

        resolved_field_order = (
            f" -> {self.source_field_order.name.lower()}"
            if self.opts.field_order is FieldOrder.AUTO
            else ""
        )

        return (
            f"{ansi.dim('Input TBC:'):<{col_w['k1']}s} "
            f"{self.file_helper.tbc_luma}\n"
            f"{ansi.dim('Output Files:'):<{col_w['k1']}s} "
            f"{output_files}\n"
            f"{ansi.dim('Log Files:'):<{col_w['k1']}s} "
            f"{log_files_str}\n\n"
            f"{ansi.dim('Video System:'):<{col_w['k1']}s} "
            f"{str(self.video_system).upper():<{col_w['v1']}s}"
            f"{ansi.dim('TBC Type:'):<{col_w['k2']}s} "
            f"{tbc_type:<{col_w['v2']}s}"
            f"{ansi.dim('Chroma Decoder:'):<{col_w['k3']}s} "
            f"{decoders:<{col_w['v3']}s}\n"
            f"{ansi.dim('Total Fields:'):<{col_w['k1']}s} "
            f"{self.tbc_json.field_count:<{col_w['v1']}d}"
            f"{ansi.dim('Total Frames:'):<{col_w['k2']}s} "
            f"{self.total_frames:<{col_w['v2']}d}"
            f"{ansi.dim('Export Mode:'):<{col_w['k3']}s} "
            f"{export_mode} {two_step_mode_str:<{col_w['v3']}s}\n\n"
            f"{ansi.dim('Profile:'):<{col_w['k1']}s} "
            f"{profiles}\n"
            f"{ansi.dim('Frame Type:'):<{col_w['k1']}s} "
            f"{self.opts.field_order}{resolved_field_order}\n\n"
        )
