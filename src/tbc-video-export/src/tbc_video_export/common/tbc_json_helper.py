from __future__ import annotations

import bisect
import json
from functools import cached_property
from pathlib import Path
from typing import Any

from tbc_video_export.common import exceptions
from tbc_video_export.common.enums import VideoSystem


class TBCJsonHelper:
    """Handles parsing the TBC json."""

    # Frames in 24 hours of drop-frame timecode (17982 every ten minutes)
    _DROP_FRAME_DAY = 17982 * 6 * 24

    def __init__(self, file_name: Path | None, json_data: Any = None) -> None:
        if file_name is not None:
            self.file_name = file_name

            try:
                with Path.open(file_name, mode="r", encoding="utf-8") as json_file:
                    self._json_data = json.load(json_file)
            except FileNotFoundError as e:
                raise exceptions.TBCError(f"TBC json not found ({file_name}).") from e
            except PermissionError as e:
                raise exceptions.TBCError(
                    f"Permission denied opening TBC json ({file_name})."
                ) from e
            except json.JSONDecodeError as e:
                raise exceptions.TBCError(
                    f"Unable to parse TBC json ({file_name})."
                ) from e
        else:
            self._json_data = json.loads(json_data)

        self._timecodes: dict[int, str] = {}

    @property
    def file_name(self) -> Path:
        """Return tbc json file name."""
        return self._file_name

    @file_name.setter
    def file_name(self, file_name: str | Path) -> None:
        self._file_name = Path(file_name)

    @cached_property
    def is_widescreen(self) -> bool:
        """Returns whether the json TBC flags widescreen."""
        return (
            "isWidescreen" in self._json_data["videoParameters"]
            and self._json_data["videoParameters"]["isWidescreen"]
        )

    def _get_video_parameter(self, key: str) -> str | None:
        """Return a string value from videoParameters when available."""
        video_parameters = self._json_data.get("videoParameters", {})
        if not isinstance(video_parameters, dict):
            return None
        value = video_parameters.get(key)
        if value is None:
            return None
        value_str = str(value).strip()
        return value_str if value_str else None

    def _get_video_parameter_int(self, key: str) -> int | None:
        """Return an int value from videoParameters when available."""
        value_str = self._get_video_parameter(key)
        if value_str is None:
            return None
        try:
            return int(value_str)
        except (TypeError, ValueError):
            return None

    @cached_property
    def first_active_field_line(self) -> int | None:
        """Return firstActiveFieldLine from videoParameters when available."""
        return self._get_video_parameter_int("firstActiveFieldLine")

    @cached_property
    def last_active_field_line(self) -> int | None:
        """Return lastActiveFieldLine from videoParameters when available."""
        return self._get_video_parameter_int("lastActiveFieldLine")

    @cached_property
    def field_width(self) -> int | None:
        """Return fieldWidth (samples per line) from videoParameters when available."""
        return self._get_video_parameter_int("fieldWidth")

    @cached_property
    def active_video_start(self) -> int | None:
        """Return activeVideoStart from videoParameters when available."""
        return self._get_video_parameter_int("activeVideoStart")

    @cached_property
    def active_video_end(self) -> int | None:
        """Return activeVideoEnd from videoParameters when available."""
        return self._get_video_parameter_int("activeVideoEnd")

    @cached_property
    def user_segments(self) -> list[dict[str, int]]:
        """Return the export segments set in tbc-analyse (UserSegmentsJson).

        Each is {start, end, offset_x, offset_y}: an inclusive frame range and
        the framing offsets (samples, frame lines) applied to the global active
        area for that range. Invalid entries are skipped.
        """
        raw = self._get_video_parameter("UserSegmentsJson") or self._get_video_parameter(
            "userSegmentsJson"
        )
        if not raw:
            return []
        try:
            entries = json.loads(raw)
        except json.JSONDecodeError:
            return []
        segments: list[dict[str, int]] = []
        for entry in entries if isinstance(entries, list) else []:
            try:
                start, end = int(entry["start"]), int(entry["end"])
                offset_x = int(entry.get("offsetX", 0))
                offset_y = int(entry.get("offsetY", 0))
            except (KeyError, TypeError, ValueError):
                continue
            if 1 <= start <= end:
                segments.append(
                    {"start": start, "end": end, "offset_x": offset_x, "offset_y": offset_y}
                )
        return segments

    @cached_property
    def is_tape_source(self) -> bool:
        """Return whether the capture is from tape.

        vhs-decode records the tape format (VHS, U-matic, ...); ld-decode leaves
        it empty for LaserDisc.
        """
        tape_format = (self._get_video_parameter("tapeFormat") or "").lower()
        return tape_format not in ("", "ld", "laserdisc", "laser disc")

    @cached_property
    def git_branch(self) -> str | None:
        """Return decode git branch from videoParameters when available."""
        return self._get_video_parameter("gitBranch")

    @cached_property
    def git_commit(self) -> str | None:
        """Return decode git commit from videoParameters when available."""
        return self._get_video_parameter("gitCommit")

    @cached_property
    def chroma_decoder(self) -> str | None:
        """Return source chroma decoder from videoParameters when available."""
        return self._get_video_parameter("chromaDecoder")

    @cached_property
    def black_16b_ire(self) -> str | None:
        """Return source black level from videoParameters when available."""
        return self._get_video_parameter("black16bIre")

    @cached_property
    def white_16b_ire(self) -> str | None:
        """Return source white level from videoParameters when available."""
        return self._get_video_parameter("white16bIre")

    @cached_property
    def blanking_16b_ire(self) -> str | None:
        """Return source blanking level from videoParameters when available."""
        return self._get_video_parameter("blanking16bIre")

    @cached_property
    def chroma_gain(self) -> str | None:
        """Return source chroma gain from videoParameters when available."""
        return self._get_video_parameter("chromaGain")

    @cached_property
    def chroma_phase(self) -> str | None:
        """Return source chroma phase from videoParameters when available."""
        return self._get_video_parameter("chromaPhase")

    @cached_property
    def luma_nr(self) -> str | None:
        """Return source luma NR from videoParameters when available."""
        return self._get_video_parameter("lumaNR")

    @cached_property
    def source_video_system(self) -> str | None:
        """Return source video-system string from videoParameters when available."""
        return self._get_video_parameter("system")

    @cached_property
    def first_active_frame_line(self) -> int | None:
        """Return firstActiveFrameLine from videoParameters when available.

        Used to derive the correct output field order (TFF/BFF), matching the
        logic in tbc-chroma-decoder's OutputWriter (outputwriter.cpp:174).
        """
        return self._get_video_parameter_int("firstActiveFrameLine")

    @cached_property
    def last_active_frame_line(self) -> int | None:
        """Return lastActiveFrameLine from videoParameters when available."""
        return self._get_video_parameter_int("lastActiveFrameLine")

    @cached_property
    def active_video_start(self) -> int | None:
        """Return activeVideoStart from videoParameters when available."""
        return self._get_video_parameter_int("activeVideoStart")

    @cached_property
    def active_video_end(self) -> int | None:
        """Return activeVideoEnd from videoParameters when available."""
        return self._get_video_parameter_int("activeVideoEnd")

    @cached_property
    def sample_rate(self) -> float | None:
        """Return the TBC sample rate in Hz from videoParameters when available."""
        try:
            sample_rate = float(self._get_video_parameter("sampleRate") or 0)
        except ValueError:
            return None
        return sample_rate if sample_rate > 0 else None

    @cached_property
    def source_video_system_normalized(self) -> str | None:
        """Return normalized source video-system string from metadata."""
        if (system := self.source_video_system) is None:
            return None
        return system.replace("-", "_").lower()

    @cached_property
    def is_secam_system(self) -> bool:
        """Return true when metadata declares SECAM/MESECAM."""
        return self.source_video_system_normalized in {"secam", "mesecam"}

    @cached_property
    def video_system(self) -> VideoSystem:
        """Return VideoSystem from TBC json."""
        if (system := self.source_video_system) is not None:
            normalized_system = self.source_video_system_normalized

            # SECAM/MESECAM are first-class VideoSystem members (not mapped to
            # PAL), so the wrapper can validate SECAM-only decoders against them.
            match normalized_system:
                case VideoSystem.PAL.value:
                    return VideoSystem.PAL

                case VideoSystem.PAL_M.value:
                    return VideoSystem.PAL_M

                case VideoSystem.NTSC.value:
                    return VideoSystem.NTSC

                case VideoSystem.SECAM.value | "mesecam":
                    return (
                        VideoSystem.SECAM
                        if normalized_system == VideoSystem.SECAM.value
                        else VideoSystem.MESECAM
                    )

                case _:
                    raise exceptions.TBCError(f"System unsupported ({system}).")

        raise exceptions.TBCError("Unable to read video system from TBC json.")

    @cached_property
    def field_count(self) -> int:
        """Get total # of fields in TBC."""
        return len(self._json_data["fields"])
    @cached_property
    def pcm_audio_sample_rate(self) -> float | None:
        """Return PCM audio sample rate from metadata when available."""
        pcm_audio_parameters = self._json_data.get("pcmAudioParameters")
        if not isinstance(pcm_audio_parameters, dict):
            return None

        sample_rate = pcm_audio_parameters.get("sampleRate")
        if sample_rate is None:
            return None

        try:
            parsed_sample_rate = float(sample_rate)
        except (TypeError, ValueError):
            return None

        return parsed_sample_rate if parsed_sample_rate > 0 else None

    @cached_property
    def audio_samples_per_field(self) -> list[int] | None:
        """Return per-field PCM audio sample counts when available."""
        fields = self._json_data.get("fields")
        if not isinstance(fields, list) or not fields:
            return None

        samples: list[int] = []
        has_non_zero_value = False
        for field in fields:
            if not isinstance(field, dict):
                return None
            audio_samples = field.get("audioSamples")
            if audio_samples is None:
                return None
            if not isinstance(audio_samples, int):
                return None
            if audio_samples < 0:
                return None
            if audio_samples > 0:
                has_non_zero_value = True
            samples.append(audio_samples)

        return samples if has_non_zero_value else None

    @cached_property
    def audio_samples_prefix_sums(self) -> list[int] | None:
        """Return prefix sums for per-field audio samples when available."""
        if (samples := self.audio_samples_per_field) is None:
            return None

        prefix_sums = [0]
        running_total = 0
        for value in samples:
            running_total += value
            prefix_sums.append(running_total)

        return prefix_sums

    @cached_property
    def frame_count(self) -> int:
        """Get total # of frames in TBC."""
        return int(self.field_count / 2)

    def get_audio_trim_seconds(
        self, start_frame_one_based: int, total_frames: int
    ) -> tuple[float, float] | None:
        """Return (start_seconds, duration_seconds) from per-field audio metadata."""
        if start_frame_one_based < 1 or total_frames < 1:
            return None

        sample_rate = self.pcm_audio_sample_rate
        prefix_sums = self.audio_samples_prefix_sums
        if sample_rate is None or prefix_sums is None:
            return None

        # Fields are zero-based in this calculation; each frame has 2 fields.
        start_field_index = (start_frame_one_based - 1) * 2
        end_field_index = start_field_index + (total_frames * 2)
        available_fields = len(prefix_sums) - 1
        if start_field_index >= available_fields:
            return None

        clamped_end_field_index = min(end_field_index, available_fields)
        start_samples = prefix_sums[start_field_index]
        duration_samples = (
            prefix_sums[clamped_end_field_index] - prefix_sums[start_field_index]
        )
        if duration_samples <= 0:
            return None

        return start_samples / sample_rate, duration_samples / sample_rate

    @cached_property
    def _vitc_keys(  # noqa: C901
        self,
    ) -> tuple[list[tuple[int | None, int | None]], dict[int, list[int]]]:
        """Return each frame's two VITC readings as keys, and the frames per key.

        A key is the frame count the reading implies for frame 0, with the
        drop-frame flag in bit 0: every reading of one unbroken stretch of
        timecode has the same key, whatever is missing in between.
        """
        fields = self._json_data.get("fields")
        if not isinstance(fields, list):
            return [], {}

        # 525-line systems (NTSC, PAL-M) count 30 frames; PAL, SECAM and
        # MESECAM count 25 and are never drop-frame.
        rate = 30 if self.video_system in {VideoSystem.NTSC, VideoSystem.PAL_M} else 25

        def field_key(field: Any, frame: int) -> int | None:
            vitc = field.get("vitc") if isinstance(field, dict) else None
            data = vitc.get("vitcData") if isinstance(vitc, dict) else None
            if not isinstance(data, list) or len(data) < 8:
                return None
            digits = [
                (data[7] & 0x03, data[6] & 0x0F),
                (data[5] & 0x07, data[4] & 0x0F),
                (data[3] & 0x07, data[2] & 0x0F),
                (data[1] & 0x03, data[0] & 0x0F),
            ]
            if any(tens > 9 or units > 9 for tens, units in digits):
                return None
            hour, minute, second, number = (tens * 10 + units for tens, units in digits)
            if hour > 23 or minute > 59 or second > 59 or number >= rate:
                return None
            drop = rate == 30 and (data[1] & 0x04) != 0
            total_minutes = hour * 60 + minute
            count = (total_minutes * 60 + second) * rate + number
            if drop:
                # Drop-frame skips numbers 00 and 01 except every tenth minute
                if second == 0 and number < 2 and minute % 10 != 0:
                    return None
                count -= 2 * (total_minutes - total_minutes // 10)
            day = self._DROP_FRAME_DAY if drop else rate * 86400
            return ((count - frame) % day) * 2 + (1 if drop else 0)

        keys: list[tuple[int | None, int | None]] = []
        holders: dict[int, list[int]] = {}
        for frame in range(len(fields) // 2):
            # As TbcMetaData does: a frame starts on a field flagged first
            first = frame * 2
            while (
                first < len(fields) - 1
                and isinstance(fields[first], dict)
                and fields[first].get("isFirstField") is False
            ):
                first += 1
            second = fields[first + 1] if first + 1 < len(fields) else None
            pair = (field_key(fields[first], frame), field_key(second, frame))
            keys.append(pair)
            for key in dict.fromkeys(pair):
                if key is not None:
                    holders.setdefault(key, []).append(frame)

        return keys, holders

    def get_timecode(self, start_frame_one_based: int = 1) -> str:  # noqa: C901, PLR0912
        """Return the timecode of a frame, for FFmpeg's -timecode.

        The VITC of both fields of each frame is joined into a running count
        by the rules of TimecodeStream (src/library/tbc/timecodestream.cpp),
        which tbc-export-metadata uses, so both give the same start timecode:

        - a reading is trusted when both fields of its frame agree, or another
          frame within ten seconds continues the same count;
        - unread frames are counted on from the readings before them, and the
          frames ahead of the first reading are counted back from it;
        - a different count only takes over when the running one is not seen
          again within a second.

        Returns 00:00:00:00 when the TBC has no usable VITC.
        """
        # FFmpeg commands are built several times over, and a long capture
        # takes a moment to walk.
        target = max(1, start_frame_one_based) - 1
        if target in self._timecodes:
            return self._timecodes[target]

        rate = 30 if self.video_system in {VideoSystem.NTSC, VideoSystem.PAL_M} else 25
        keys, holders = self._vitc_keys

        def held_nearby(key: int, frame: int, window: int, ahead_only: bool) -> bool:
            frames = holders.get(key, [])
            after = bisect.bisect_right(frames, frame)
            if after < len(frames) and frames[after] - frame <= window:
                return True
            if ahead_only:
                return False
            before = bisect.bisect_left(frames, frame)
            return before > 0 and frame - frames[before - 1] <= window

        running: int | None = None
        for frame, pair in enumerate(keys):
            agree = pair[0] is not None and pair[0] == pair[1]
            read: int | None = None
            for key in pair:
                if key is None:
                    continue
                if not (agree or held_nearby(key, frame, rate * 10, ahead_only=False)):
                    continue
                if key == running:
                    read = key
                    break
                if read is None:
                    read = key
            if (
                read is not None
                and running is not None
                and read != running
                and held_nearby(running, frame, rate, ahead_only=True)
            ):
                read = None
            if read is not None:
                running = read
            if running is not None and frame >= target:
                break

        timecode = "00:00:00:00"
        if running is not None and target < len(keys):
            drop = bool(running & 1)
            day = self._DROP_FRAME_DAY if drop else rate * 86400
            count = ((running >> 1) + target) % day
            if drop:
                ten_minutes, remainder = divmod(count, 17982)
                count += 18 * ten_minutes
                if remainder >= 2:
                    count += 2 * ((remainder - 2) // 1798)
            sep = ";" if drop else ":"
            timecode = (
                f"{count // (rate * 3600) % 24:02d}:{count // (rate * 60) % 60:02d}:"
                f"{count // rate % 60:02d}{sep}{count % rate:02d}"
            )

        self._timecodes[target] = timecode
        return timecode
