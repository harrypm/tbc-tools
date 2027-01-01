from __future__ import annotations

import json
from pathlib import Path

import pytest

from tbc_video_export.common import exceptions
from tbc_video_export.common.enums import VideoSystem
from tbc_video_export.common.tbc_json_helper import TBCJsonHelper


class TestTBCJson:
    """Tests for tbc json helper."""

    def test_open_json(self) -> None:  # noqa: D102
        with pytest.raises(exceptions.TBCError) as e:
            TBCJsonHelper(Path("tests/files/non_existent_file"))

            assert e.value == "TBC json not found (tests/files/non_existent_file)."

        with pytest.raises(json.JSONDecodeError) as e:
            TBCJsonHelper(None, "blah")

            assert e.value == "Unable to parse TBC json (tests/files/invalid.json)."

        tbc_json = TBCJsonHelper(Path("tests/files/pal_svideo.tbc.json"))
        assert str(tbc_json.file_name) == "tests/files/pal_svideo.tbc.json"

    def test_is_tape_source(self) -> None:  # noqa: D102
        # vhs-decode records the tape format; ld-decode leaves it empty
        assert TBCJsonHelper(None, '{"videoParameters":{"tapeFormat":"VHS"}}').is_tape_source
        assert TBCJsonHelper(None, '{"videoParameters":{"tapeFormat":"U-matic"}}').is_tape_source
        assert not TBCJsonHelper(None, '{"videoParameters":{}}').is_tape_source
        assert not TBCJsonHelper(None, '{"videoParameters":{"tapeFormat":""}}').is_tape_source
        assert not TBCJsonHelper(None, '{"videoParameters":{"tapeFormat":"LaserDisc"}}').is_tape_source
        assert TBCJsonHelper(Path("tests/files/pal_svideo_5.tbc.json")).is_tape_source

    def test_is_progressive(self) -> None:  # noqa: D102
        # scanType "progressive" (tape-decode's 240p/288p profiles); none is interlaced
        assert TBCJsonHelper(None, '{"videoParameters":{"scanType":"progressive"}}').is_progressive
        assert not TBCJsonHelper(None, '{"videoParameters":{"scanType":"interlaced"}}').is_progressive
        assert not TBCJsonHelper(None, '{"videoParameters":{}}').is_progressive
        assert TBCJsonHelper(Path("tests/files/ntsc_composite_progressive.tbc.json")).is_progressive
        assert not TBCJsonHelper(Path("tests/files/ntsc_composite.tbc.json")).is_progressive

    def test_user_segments(self) -> None:  # noqa: D102
        segments = json.dumps(
            [
                {"start": 10, "end": 20},
                {"start": 30, "end": 40, "offsetX": 8, "offsetY": -4},
                {"start": 50},
                {"start": 70, "end": 60},
            ]
        )
        data = json.dumps({"videoParameters": {"UserSegmentsJson": segments}})
        assert TBCJsonHelper(None, data).user_segments == [
            {"start": 10, "end": 20, "offset_x": 0, "offset_y": 0},
            {"start": 30, "end": 40, "offset_x": 8, "offset_y": -4},
        ]
        assert TBCJsonHelper(None, '{"videoParameters":{}}').user_segments == []
        bad = json.dumps({"videoParameters": {"UserSegmentsJson": "not json"}})
        assert TBCJsonHelper(None, bad).user_segments == []

    def test_segment_shift_filter(self) -> None:  # noqa: D102
        from tbc_video_export.process.segments import _shift_filter

        assert _shift_filter(8, "x") == "crop=iw-8:ih:8:0,pad=iw+8:ih:0:0"
        assert _shift_filter(-6, "x") == "crop=iw-6:ih:0:0,pad=iw+6:ih:6:0"
        assert _shift_filter(4, "y") == "crop=iw:ih-4:0:4,pad=iw:ih+4:0:0"
        assert _shift_filter(-2, "y") == "crop=iw:ih-2:0:0,pad=iw:ih+2:0:2"

    def test_segment_offset_off_picture(self) -> None:
        """An offset moving the whole active area off the picture is refused.

        The ffmpeg shift would otherwise crop a negative width.
        """
        from types import SimpleNamespace

        from tbc_video_export.common import VideoSystemData
        from tbc_video_export.process.segments import _segment_opts

        tbc_json = TBCJsonHelper(
            None,
            '{"videoParameters":{"system":"PAL","activeVideoStart":185,'
            '"activeVideoEnd":1107,"fieldWidth":1135}}',
        )
        system_data = VideoSystemData.get(VideoSystem.PAL)
        state = SimpleNamespace(
            opts=SimpleNamespace(
                active_video_start=None,
                active_video_end=None,
                contains_active_line_opts=lambda: False,
            ),
            tbc_json=tbc_json,
            d1_raster=None,
            video_system_data=system_data,
            decoder_line_preset=system_data.active_lines["default"],
        )
        for offset_x, offset_y in ((-2000, 0), (0, 1000)):
            segment = {"start": 1, "end": 2, "offset_x": offset_x, "offset_y": offset_y}
            with pytest.raises(exceptions.InvalidOptsError, match="off the picture"):
                _segment_opts(state, segment, Path("part"))  # type: ignore[arg-type]

    def test_video_system(self) -> None:  # noqa: D102
        json_data = '{"videoParameters":{"system":"PAL"}}'
        tbc_json = TBCJsonHelper(None, json_data)
        assert tbc_json.video_system == VideoSystem.PAL

        json_data = '{"videoParameters":{"system":"PAL-M"}}'
        tbc_json = TBCJsonHelper(None, json_data)
        assert tbc_json.video_system == VideoSystem.PAL_M

        json_data = '{"videoParameters":{"system":"NTSC"}}'
        tbc_json = TBCJsonHelper(None, json_data)
        assert tbc_json.video_system == VideoSystem.NTSC
        json_data = '{"videoParameters":{"system":"SECAM"}}'
        tbc_json = TBCJsonHelper(None, json_data)
        assert tbc_json.video_system == VideoSystem.SECAM
        assert tbc_json.is_secam_system

        json_data = '{"videoParameters":{"system":"MESECAM"}}'
        tbc_json = TBCJsonHelper(None, json_data)
        assert tbc_json.video_system == VideoSystem.MESECAM
        assert tbc_json.is_secam_system

        with pytest.raises(exceptions.TBCError) as e:
            json_data = '{"videoParameters":{"system":"INVALID"}}'
            tbc_json = TBCJsonHelper(None, json_data)
            _ = tbc_json.video_system
            assert e.value == "Unable to read video system from TBC json."

        with pytest.raises(exceptions.TBCError) as e:
            json_data = '{"videoParameters":{}}'
            tbc_json = TBCJsonHelper(None, json_data)
            _ = tbc_json.video_system
            assert e.value == "System unsupported (INVALID)."

    def test_field_count(self) -> None:  # noqa: D102
        tbc_json = TBCJsonHelper(Path("tests/files/pal_svideo.tbc.json"))
        assert tbc_json.field_count == 2
        assert tbc_json.frame_count == 1

    def test_check_widescreen(self) -> None:  # noqa: D102
        json_data = '{"videoParameters":{}}'
        tbc_json = TBCJsonHelper(None, json_data)
        assert not tbc_json.is_widescreen

        json_data = '{"videoParameters":{"isWidescreen":false}}'
        tbc_json = TBCJsonHelper(None, json_data)
        assert not tbc_json.is_widescreen

        json_data = '{"videoParameters":{"isWidescreen":true}}'
        tbc_json = TBCJsonHelper(None, json_data)
        assert tbc_json.is_widescreen

    def test_optional_decode_metadata(self) -> None:  # noqa: D102
        json_data = (
            '{"videoParameters":{"gitBranch":"dev","gitCommit":"abc123",'
            '"chromaDecoder":"pal2d","black16bIre":15041,"white16bIre":54016,'
            '"blanking16bIre":16000,"chromaGain":1.25,"chromaPhase":2.5,'
            '"lumaNR":3.5}}'
        )
        tbc_json = TBCJsonHelper(None, json_data)
        assert tbc_json.git_branch == "dev"
        assert tbc_json.git_commit == "abc123"
        assert tbc_json.chroma_decoder == "pal2d"
        assert tbc_json.black_16b_ire == "15041"
        assert tbc_json.white_16b_ire == "54016"
        assert tbc_json.blanking_16b_ire == "16000"
        assert tbc_json.chroma_gain == "1.25"
        assert tbc_json.chroma_phase == "2.5"
        assert tbc_json.luma_nr == "3.5"

        json_data = '{"videoParameters":{}}'
        tbc_json = TBCJsonHelper(None, json_data)
        assert tbc_json.git_branch is None
        assert tbc_json.git_commit is None
        assert tbc_json.chroma_decoder is None
        assert tbc_json.black_16b_ire is None
        assert tbc_json.white_16b_ire is None
        assert tbc_json.blanking_16b_ire is None
        assert tbc_json.chroma_gain is None
        assert tbc_json.chroma_phase is None
        assert tbc_json.luma_nr is None

    vitc_data = [
        ("[1,8,7,8,1,0,1,0]", "NTSC", "01:01:07:01"),
        ("[0,0,0,0,0,0,0,0]", "PAL", "00:00:00:00"),
        ("[10,0,0,0,0,0,0,0]", "PAL", "00:00:00:00"),
        ("[1,2,3,4,6,5,3,2]", "PAL", "23:56:43:21"),
        ("[1,4,0,0,0,0,0,0]", "NTSC", "00:00:00;01"),
        # PAL-M is 525-line: 30 frames, with the drop-frame flag
        ("[9,6,0,0,0,0,0,0]", "PAL-M", "00:00:00;29"),
        # Frame 29 does not exist at 25 frames
        ("[9,2,0,0,0,0,0,0]", "PAL", "00:00:00:00"),
        # 00:01:00;00 is one of the numbers drop-frame skips
        ("[0,4,0,0,1,0,0,0]", "NTSC", "00:00:00:00"),
    ]

    @pytest.mark.parametrize("vitc_data,system,expected", vitc_data)
    def test_vitc(self, vitc_data: str, system: str, expected: str) -> None:  # noqa: D102
        # The same value in both fields of the frame is a trusted reading
        field = '{"vitc":{"vitcData":' + vitc_data + "}}"
        json_data = (
            '{"videoParameters":{"system":"'
            + system
            + '"},"fields":['
            + field
            + ","
            + field
            + "]}"
        )
        tbc_json = TBCJsonHelper(None, json_data)
        assert tbc_json.get_timecode() == expected

    @staticmethod
    def _vitc_field(count: int | None, rate: int, drop: bool = False) -> dict:
        """Return a field carrying the VITC for a frame count, or none."""
        if count is None:
            return {}
        if drop:
            ten_minutes, remainder = divmod(count, 17982)
            count += 18 * ten_minutes
            if remainder >= 2:
                count += 2 * ((remainder - 2) // 1798)
        number = count % rate
        second = count // rate % 60
        minute = count // (rate * 60) % 60
        hour = count // (rate * 3600) % 24
        return {
            "vitc": {
                "vitcData": [
                    number % 10,
                    number // 10 | (4 if drop else 0),
                    second % 10,
                    second // 10,
                    minute % 10,
                    minute // 10,
                    hour % 10,
                    hour // 10,
                ]
            }
        }

    def _tbc_with_counts(
        self,
        system: str,
        counts: list[tuple[int | None, int | None]],
        drop: bool = False,
    ) -> TBCJsonHelper:
        """Return a TBC whose frames carry the given per-field frame counts."""
        rate = 30 if system in ("NTSC", "PAL-M") else 25
        fields = [
            self._vitc_field(count, rate, drop) for pair in counts for count in pair
        ]
        return TBCJsonHelper(
            None, json.dumps({"videoParameters": {"system": system}, "fields": fields})
        )

    def test_timecode_follows_the_start_frame(self) -> None:  # noqa: D102
        base = 10 * 3600 * 25
        tbc_json = self._tbc_with_counts(
            "PAL", [(base + i, base + i) for i in range(100)]
        )
        assert tbc_json.get_timecode() == "10:00:00:00"
        assert tbc_json.get_timecode(1) == "10:00:00:00"
        assert tbc_json.get_timecode(51) == "10:00:02:00"
        assert tbc_json.get_timecode(100) == "10:00:03:24"
        # past the end of the TBC
        assert tbc_json.get_timecode(101) == "00:00:00:00"

    def test_timecode_counts_over_unread_frames(self) -> None:  # noqa: D102
        base = 10 * 3600 * 25
        counts: list[tuple[int | None, int | None]] = [
            (base + i, base + i) for i in range(100)
        ]
        for i in list(range(10)) + list(range(40, 60)):
            counts[i] = (None, None)
        tbc_json = self._tbc_with_counts("PAL", counts)
        # counted back from the first reading, and on through the hole
        assert tbc_json.get_timecode(1) == "10:00:00:00"
        assert tbc_json.get_timecode(5) == "10:00:00:04"
        assert tbc_json.get_timecode(51) == "10:00:02:00"

    def test_timecode_ignores_misreads(self) -> None:  # noqa: D102
        base = 10 * 3600 * 25
        counts: list[tuple[int | None, int | None]] = [
            (base + i, base + i) for i in range(100)
        ]
        counts[0] = (12345, None)  # a lone misread on the very first field
        counts[30] = (None, 54321)  # and one in the middle
        counts[31] = counts[29]  # a repeated frame
        tbc_json = self._tbc_with_counts("PAL", counts)
        assert tbc_json.get_timecode(1) == "10:00:00:00"
        assert tbc_json.get_timecode(31) == "10:00:01:05"
        assert tbc_json.get_timecode(32) == "10:00:01:06"

        # a single reading from one field of the whole TBC proves nothing
        lone: list[tuple[int | None, int | None]] = [(None, None)] * 20
        lone[5] = (base, None)
        assert self._tbc_with_counts("PAL", lone).get_timecode() == "00:00:00:00"

    def test_timecode_follows_a_cut(self) -> None:  # noqa: D102
        first = 3600 * 25
        second = 2 * 3600 * 25
        counts: list[tuple[int | None, int | None]] = [
            (first + i, first + i) for i in range(50)
        ] + [(second + i, second + i) for i in range(50)]
        tbc_json = self._tbc_with_counts("PAL", counts)
        assert tbc_json.get_timecode(50) == "01:00:01:24"
        assert tbc_json.get_timecode(51) == "02:00:00:00"

        # nothing readable around the cut: the earlier count carries on until
        # the later one is actually seen
        for i in range(40, 60):
            counts[i] = (None, None)
        tbc_json = self._tbc_with_counts("PAL", counts)
        assert tbc_json.get_timecode(60) == "01:00:02:09"
        assert tbc_json.get_timecode(61) == "02:00:00:10"

    def test_timecode_drop_frame(self) -> None:  # noqa: D102
        # 00:00:59;20 onwards: 00:01:00;00 and ;01 are skipped
        counts: list[tuple[int | None, int | None]] = [
            (1790 + i, 1790 + i) for i in range(30)
        ]
        for i in range(8, 14):
            counts[i] = (None, None)
        tbc_json = self._tbc_with_counts("NTSC", counts, drop=True)
        assert tbc_json.get_timecode(1) == "00:00:59;20"
        assert tbc_json.get_timecode(10) == "00:00:59;29"
        assert tbc_json.get_timecode(11) == "00:01:00;02"

    def test_timecode_starts_frames_on_a_first_field(self) -> None:  # noqa: D102
        # A TBC that opens on a second field: frame 1 is fields 2 and 3
        base = 10 * 3600 * 25
        fields = [{"isFirstField": False}]
        for i in range(20):
            fields.append({"isFirstField": True, **self._vitc_field(base + i, 25)})
            fields.append({"isFirstField": False, **self._vitc_field(base + i, 25)})
        tbc_json = TBCJsonHelper(
            None, json.dumps({"videoParameters": {"system": "PAL"}, "fields": fields})
        )
        assert tbc_json.get_timecode(1) == "10:00:00:00"
        assert tbc_json.get_timecode(11) == "10:00:00:10"
