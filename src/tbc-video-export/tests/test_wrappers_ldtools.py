from __future__ import annotations

from pathlib import Path
from typing import TYPE_CHECKING

import pytest

from tbc_video_export.common import exceptions
from tbc_video_export.common.enums import TBCType
from tests.conftest import WrapperTestCase, get_path

if TYPE_CHECKING:
    from collections.abc import Callable

    from tbc_video_export.process.wrapper.wrapper_tbc_chroma_decoder import (
        WrapperTBCChromaDecoder,
    )
    from tbc_video_export.process.wrapper.wrapper_tbc_dropout_correct import (
        WrapperTBCDropoutCorrect,
    )
    from tbc_video_export.process.wrapper.wrapper_tbc_process_vbi import (
        WrapperTBCProcessVBI,
    )
    from tbc_video_export.program_state import ProgramState


class TestWrappersProcessVBI:
    """Tests for tbc-process-vbi wrapper."""

    test_cases = [
        WrapperTestCase(
            id="default tbc-process-vbi opts",
            input_tbc=f"{get_path('pal_svideo')}.tbc",
            input_opts=["--process-vbi"],
            expected_opts=[
                {"--input-json", f"{get_path('pal_svideo')}.tbc.json"},
                {"--output-json", f"{get_path('pal_svideo')}.vbi.json"},
                {f"{get_path('pal_svideo')}.tbc"},
            ],
        ),
        WrapperTestCase(
            id="set input json",
            input_tbc=f"{get_path('pal_svideo')}.tbc",
            input_opts=[
                "--process-vbi",
                "--input-tbc-json",
                str(get_path("ntsc_svideo.tbc.json")),
            ],
            expected_opts=[
                {"--input-json", f"{get_path('ntsc_svideo')}.tbc.json"},
                {"--output-json", f"{get_path('pal_svideo')}.vbi.json"},
                {f"{get_path('pal_svideo')}.tbc"},
            ],
        ),
        WrapperTestCase(
            id="set threads (global)",
            input_tbc=f"{get_path('pal_svideo')}.tbc",
            input_opts=[
                "--process-vbi",
                "--threads",
                "100",
            ],
            expected_opts=[{"-t", "100"}],
        ),
        WrapperTestCase(
            id="set threads (specific)",
            input_tbc=f"{get_path('pal_svideo')}.tbc",
            input_opts=[
                "--process-vbi",
                "--process-vbi-threads",
                "100",
            ],
            expected_opts=[{"-t", "100"}],
        ),
        WrapperTestCase(
            id="set threads (override)",
            input_tbc=f"{get_path('pal_svideo')}.tbc",
            input_opts=[
                "--process-vbi",
                "--threads",
                "200",
                "--process-vbi-threads",
                "100",
            ],
            expected_opts=[{"-t", "100"}],
        ),
        WrapperTestCase(
            id="set threads (global disable)",
            input_tbc=f"{get_path('pal_svideo')}.tbc",
            input_opts=[
                "--process-vbi",
                "--threads",
                "0",
            ],
            unexpected_opts=[{"-t"}],
        ),
        WrapperTestCase(
            id="set threads (local disable)",
            input_tbc=f"{get_path('pal_svideo')}.tbc",
            input_opts=[
                "--process-vbi",
                "--process-vbi-threads",
                "0",
            ],
            unexpected_opts=[{"-t"}],
        ),
        WrapperTestCase(
            id="set threads (global set, local disable)",
            input_tbc=f"{get_path('pal_svideo')}.tbc",
            input_opts=[
                "--process-vbi",
                "--threads",
                "100",
                "--process-vbi-threads",
                "0",
            ],
            unexpected_opts=[{"-t"}],
        ),
        WrapperTestCase(
            id="set threads (global disable, local set)",
            input_tbc=f"{get_path('pal_svideo')}.tbc",
            input_opts=[
                "--process-vbi",
                "--threads",
                "0",
                "--process-vbi-threads",
                "100",
            ],
            expected_opts=[{"-t", "100"}],
        ),
    ]

    @pytest.mark.parametrize(
        "test_case",
        (pytest.param(test_case, id=test_case.id) for test_case in test_cases),
    )
    def test_process_vbi_opts(  # noqa: D102
        self,
        program_state: Callable[[list[str], str], ProgramState],
        ldtools_process_vbi_wrapper: Callable[
            [ProgramState, TBCType], WrapperTBCProcessVBI
        ],
        test_case: WrapperTestCase,
    ) -> None:
        with test_case.expected_exc:
            state = program_state(test_case.input_opts, test_case.input_tbc)
            process_vbi_wrapper = ldtools_process_vbi_wrapper(state, test_case.tbc_type)
            cmds = process_vbi_wrapper.command.data

            for e in test_case.expected_opts:
                assert e.issubset(cmds)

            for e in test_case.expected_str:
                assert any(e in cmd for cmd in cmds)

            for e in test_case.unexpected_opts:
                assert not e.issubset(cmds)

            for e in test_case.unexpected_str:
                assert not any(e in cmd for cmd in cmds)

    def test_process_vbi_json(  # noqa: D102
        self,
        program_state: Callable[[list[str], str], ProgramState],
        ldtools_process_vbi_wrapper: Callable[
            [ProgramState, TBCType], WrapperTBCProcessVBI
        ],
    ) -> None:
        state = program_state(["--process-vbi"], f"{get_path('pal_svideo')}.tbc")
        process_vbi_wrapper = ldtools_process_vbi_wrapper(state, TBCType.LUMA)

        assert state.file_helper.tbc_json.file_name == Path(
            f"{get_path('pal_svideo')}.tbc.json"
        )

        process_vbi_wrapper.post_fn()
        assert state.file_helper.tbc_json.file_name == Path(
            f"{get_path('pal_svideo')}.vbi.json"
        )

        state = program_state(
            [
                "--process-vbi",
                "--dry-run",
            ],
            f"{get_path('pal_svideo')}.tbc",
        )
        process_vbi_wrapper = ldtools_process_vbi_wrapper(state, TBCType.LUMA)

        assert state.file_helper.tbc_json.file_name == Path(
            f"{get_path('pal_svideo')}.tbc.json"
        )

        process_vbi_wrapper.post_fn()
        assert state.file_helper.tbc_json.file_name == Path(
            f"{get_path('pal_svideo')}.vbi.json"
        )


class TestWrappersDropoutCorrect:
    """Tests for tbc-dropout-correct wrapper."""

    test_cases = [
        WrapperTestCase(
            id="default tbc-dropout-correct luma opts",
            input_tbc=f"{get_path('pal_svideo')}.tbc",
            input_opts=[],
            expected_opts=[
                {"-i", f"{get_path('pal_svideo')}.tbc"},
                {"--input-json", f"{get_path('pal_svideo')}.tbc.json"},
                {"--output-json"},
                {"PIPE_OUT"},
            ],
            expected_str=[".dropout.db"],
            unexpected_opts=[{"--chroma-only"}],
            tbc_type=TBCType.LUMA,
        ),
        WrapperTestCase(
            id="default tbc-dropout-correct chroma opts",
            input_tbc=f"{get_path('pal_svideo')}.tbc",
            input_opts=[],
            expected_opts=[
                {"-i", "--chroma-only", f"{get_path('pal_svideo')}_chroma.tbc"},
                {"--input-json", f"{get_path('pal_svideo')}.tbc.json"},
                {"--output-json"},
                {"PIPE_OUT"},
            ],
            expected_str=[".dropout.db"],
            tbc_type=TBCType.CHROMA,
        ),
        WrapperTestCase(
            id="composite uses normal dropout correction",
            input_tbc=f"{get_path('pal_composite')}.tbc",
            input_opts=[],
            unexpected_opts=[{"--chroma-only"}],
            tbc_type=TBCType.COMBINED,
        ),
        WrapperTestCase(
            id="set threads (global)",
            input_tbc=f"{get_path('pal_svideo')}.tbc",
            input_opts=["--threads", "100"],
            expected_opts=[{"-t", "100"}],
            tbc_type=TBCType.LUMA,
        ),
        WrapperTestCase(
            id="set threads (specific)",
            input_tbc=f"{get_path('pal_svideo')}.tbc",
            input_opts=["--dropout-correct-threads", "100"],
            expected_opts=[{"-t", "100"}],
            tbc_type=TBCType.LUMA,
        ),
        WrapperTestCase(
            id="set threads (override)",
            input_tbc=f"{get_path('pal_svideo')}.tbc",
            input_opts=["--threads", "200", "--dropout-correct-threads", "100"],
            expected_opts=[{"-t", "100"}],
            tbc_type=TBCType.LUMA,
        ),
        WrapperTestCase(
            id="set threads (global disable)",
            input_tbc=f"{get_path('pal_svideo')}.tbc",
            input_opts=["--threads", "0"],
            unexpected_opts=[{"-t"}],
            tbc_type=TBCType.LUMA,
        ),
        WrapperTestCase(
            id="set threads (local disable)",
            input_tbc=f"{get_path('pal_svideo')}.tbc",
            input_opts=["--dropout-correct-threads", "0"],
            unexpected_opts=[{"-t"}],
            tbc_type=TBCType.LUMA,
        ),
        WrapperTestCase(
            id="set threads (global set, local disable)",
            input_tbc=f"{get_path('pal_svideo')}.tbc",
            input_opts=["--threads", "100", "--dropout-correct-threads", "0"],
            unexpected_opts=[{"-t"}],
            tbc_type=TBCType.LUMA,
        ),
        WrapperTestCase(
            id="set threads (global disable, local set)",
            input_tbc=f"{get_path('pal_svideo')}.tbc",
            input_opts=["--threads", "0", "--dropout-correct-threads", "100"],
            expected_opts=[{"-t", "100"}],
            tbc_type=TBCType.LUMA,
        ),
    ]

    @pytest.mark.parametrize(
        "test_case",
        (pytest.param(test_case, id=test_case.id) for test_case in test_cases),
    )
    def test_dropout_correct_opts(  # noqa: D102
        self,
        program_state: Callable[[list[str], str], ProgramState],
        ldtools_dropout_correct_wrapper: Callable[
            [ProgramState, TBCType], WrapperTBCDropoutCorrect
        ],
        test_case: WrapperTestCase,
    ) -> None:
        with test_case.expected_exc:
            state = program_state(test_case.input_opts, test_case.input_tbc)
            dropout_correct_wrapper = ldtools_dropout_correct_wrapper(
                state, test_case.tbc_type
            )
            cmds = dropout_correct_wrapper.command.data

            for e in test_case.expected_opts:
                assert e.issubset(cmds)

            for e in test_case.expected_str:
                assert any(e in cmd for cmd in cmds)

            for e in test_case.unexpected_opts:
                assert not e.issubset(cmds)

            for e in test_case.unexpected_str:
                assert not any(e in cmd for cmd in cmds)


class TestWrappersChromaDecoder:
    """Tests for tbc-chroma-decoder wrapper."""

    test_cases = [
        # PAL
        WrapperTestCase(
            id="pal svideo luma opts",
            input_tbc=f"{get_path('pal_svideo')}.tbc",
            input_opts=[],
            expected_opts=[
                {"--chroma-gain", "0"},
                {"-f", "mono"},
                {"--input-json", f"{get_path('pal_svideo')}.tbc.json"},
                {"PIPE_IN", "PIPE_OUT"},
            ],
            tbc_type=TBCType.LUMA,
        ),
        WrapperTestCase(
            id="pal svideo chroma opts",
            input_tbc=f"{get_path('pal_svideo')}.tbc",
            input_opts=[],
            expected_opts=[
                {"--luma-nr", "0"},
                {"-f", "pal2d"},
                {"--input-json", f"{get_path('pal_svideo')}.tbc.json"},
                {"PIPE_IN", "PIPE_OUT"},
            ],
            tbc_type=TBCType.CHROMA,
        ),
        WrapperTestCase(
            id="pal composite opts",
            input_tbc=f"{get_path('pal_composite')}.tbc",
            input_opts=[],
            expected_opts=[
                {"-f", "transform3d"},
                {"--input-json", f"{get_path('pal_composite')}.tbc.json"},
                {"PIPE_IN", "PIPE_OUT"},
            ],
            tbc_type=TBCType.COMBINED,
        ),
        WrapperTestCase(
            id="secam composite defaults to secam opts",
            input_tbc=f"{get_path('pal_composite')}.tbc",
            input_opts=[
                "--input-tbc-json",
                str(get_path("secam_composite.tbc.json")),
            ],
            expected_opts=[
                # MONO cannot decode the chroma pass (no U/V planes); the
                # SECAM default is the secam decoder, not mono.
                {"-f", "secam"},
                {"--input-json", str(get_path("secam_composite.tbc.json"))},
                {"PIPE_IN", "PIPE_OUT"},
            ],
            tbc_type=TBCType.COMBINED,
        ),
        WrapperTestCase(
            id="mesecam composite defaults to secam opts",
            input_tbc=f"{get_path('pal_composite')}.tbc",
            input_opts=[
                "--input-tbc-json",
                str(get_path("mesecam_composite.tbc.json")),
            ],
            expected_opts=[
                {"-f", "secam"},
                {"--input-json", str(get_path("mesecam_composite.tbc.json"))},
                {"PIPE_IN", "PIPE_OUT"},
            ],
            tbc_type=TBCType.COMBINED,
        ),
        WrapperTestCase(
            id="secam composite explicit secam decoder opts",
            input_tbc=f"{get_path('pal_composite')}.tbc",
            input_opts=[
                "--input-tbc-json",
                str(get_path("secam_composite.tbc.json")),
                "--chroma-decoder",
                "secam",
            ],
            expected_opts=[
                {"-f", "secam"},
                {"--input-json", str(get_path("secam_composite.tbc.json"))},
                {"PIPE_IN", "PIPE_OUT"},
            ],
            tbc_type=TBCType.COMBINED,
        ),
        WrapperTestCase(
            id="mesecam composite explicit secam decoder opts",
            input_tbc=f"{get_path('pal_composite')}.tbc",
            input_opts=[
                "--input-tbc-json",
                str(get_path("mesecam_composite.tbc.json")),
                "--chroma-decoder",
                "secam",
            ],
            expected_opts=[
                {"-f", "secam"},
                {"--input-json", str(get_path("mesecam_composite.tbc.json"))},
                {"PIPE_IN", "PIPE_OUT"},
            ],
            tbc_type=TBCType.COMBINED,
        ),
        WrapperTestCase(
            id="pal secam decoder (exception - separation)",
            input_tbc=f"{get_path('pal_svideo')}.tbc",
            input_opts=["--chroma-decoder", "secam"],
            expected_opts=[],
            expected_exc=pytest.raises(exceptions.InvalidChromaDecoderError),
        ),
        WrapperTestCase(
            id="pal secam-predemod decoder (exception - separation)",
            input_tbc=f"{get_path('pal_svideo')}.tbc",
            input_opts=["--chroma-decoder", "secam-predemod"],
            expected_opts=[],
            expected_exc=pytest.raises(exceptions.InvalidChromaDecoderError),
        ),
        WrapperTestCase(
            id="pal invalid decoder (exception)",
            input_tbc=f"{get_path('pal_svideo')}.tbc",
            input_opts=["--chroma-decoder", "ntsc2d"],
            expected_opts=[],
            expected_exc=pytest.raises(exceptions.InvalidChromaDecoderError),
        ),
        WrapperTestCase(
            id="pal letterbox",
            input_tbc=f"{get_path('pal_svideo')}.tbc",
            input_opts=["--letterbox"],
            expected_opts=[
                {"--ffll", "2"},
                {"--lfll", "308"},
                {"--ffrl", "118"},
                {"--lfrl", "548"},
            ],
        ),
        WrapperTestCase(
            id="pal vbi",
            input_tbc=f"{get_path('pal_svideo')}.tbc",
            input_opts=["--vbi"],
            expected_opts=[
                {"--ffll", "12"},
                {"--lfll", "308"},
                {"--ffrl", "12"},
                {"--lfrl", "620"},
            ],
        ),
        WrapperTestCase(
            id="pal full-frame",
            input_tbc=f"{get_path('pal_svideo')}.tbc",
            input_opts=["--full-frame"],
            expected_opts=[
                {"--full-frame"},
            ],
            unexpected_opts=[
                {"--ffll"},
                {"--lfll"},
                {"--ffrl"},
                {"--lfrl"},
            ],
        ),
        WrapperTestCase(
            id="full-frame with vbi (exception)",
            input_tbc=f"{get_path('pal_svideo')}.tbc",
            input_opts=["--full-frame", "--vbi"],
            expected_exc=pytest.raises(SystemExit),
        ),
        WrapperTestCase(
            id="full-frame with active lines (exception)",
            input_tbc=f"{get_path('pal_svideo')}.tbc",
            input_opts=["--full-frame", "--ffll", "20"],
            expected_exc=pytest.raises(SystemExit),
        ),
        # PAL-M
        WrapperTestCase(
            id="pal-m svideo luma opts",
            input_tbc=f"{get_path('palm_svideo')}.tbc",
            input_opts=[],
            expected_opts=[
                {"--chroma-gain", "0"},
                {"-f", "mono"},
                {"--input-json", f"{get_path('palm_svideo')}.tbc.json"},
                {"PIPE_IN", "PIPE_OUT"},
            ],
            tbc_type=TBCType.LUMA,
        ),
        WrapperTestCase(
            id="pal-m svideo chroma opts",
            input_tbc=f"{get_path('palm_svideo')}.tbc",
            input_opts=[],
            expected_opts=[
                {"--luma-nr", "0"},
                {"-f", "pal2d"},
                {"--input-json", f"{get_path('palm_svideo')}.tbc.json"},
                {"PIPE_IN", "PIPE_OUT"},
            ],
            tbc_type=TBCType.CHROMA,
        ),
        WrapperTestCase(
            id="pal-m invalid decoder (exception)",
            input_tbc=f"{get_path('palm_svideo')}.tbc",
            input_opts=["--chroma-decoder", "ntsc2d"],
            expected_opts=[],
            expected_exc=pytest.raises(exceptions.InvalidChromaDecoderError),
        ),
        WrapperTestCase(
            id="pal-m letterbox (exception)",
            input_tbc=f"{get_path('palm_svideo')}.tbc",
            input_opts=["--letterbox"],
            expected_opts=[],
            expected_exc=pytest.raises(exceptions.SampleRequiredError),
        ),
        WrapperTestCase(
            id="pal-m vbi",
            input_tbc=f"{get_path('palm_svideo')}.tbc",
            input_opts=["--vbi"],
            expected_opts=[
                {"--ffll", "16"},
                {"--lfll", "259"},
                {"--ffrl", "17"},
                {"--lfrl", "525"},
                {"--pad", "2"},
            ],
        ),
        # NTSC
        WrapperTestCase(
            id="ntsc svideo luma opts",
            input_tbc=f"{get_path('ntsc_svideo')}.tbc",
            input_opts=[],
            expected_opts=[
                {"--chroma-gain", "0"},
                {"-f", "mono"},
                {"--input-json", f"{get_path('ntsc_svideo')}.tbc.json"},
                {"PIPE_IN", "PIPE_OUT"},
            ],
            tbc_type=TBCType.LUMA,
        ),
        WrapperTestCase(
            id="ntsc svideo chroma opts",
            input_tbc=f"{get_path('ntsc_svideo')}.tbc",
            input_opts=[],
            expected_opts=[
                {"--luma-nr", "0"},
                {"-f", "ntsc2d"},
                {"--input-json", f"{get_path('ntsc_svideo')}.tbc.json"},
                {"PIPE_IN", "PIPE_OUT"},
            ],
            tbc_type=TBCType.CHROMA,
        ),
        WrapperTestCase(
            id="ntsc composite opts",
            input_tbc=f"{get_path('ntsc_composite')}.tbc",
            input_opts=[],
            expected_opts=[
                {"-f", "ntsc3d"},
                {"--input-json", f"{get_path('ntsc_composite')}.tbc.json"},
                {"PIPE_IN", "PIPE_OUT"},
            ],
            tbc_type=TBCType.COMBINED,
        ),
        WrapperTestCase(
            id="ntsc composite nntransform3d opts",
            input_tbc=f"{get_path('ntsc_composite')}.tbc",
            input_opts=["--chroma-decoder", "nntransform3d"],
            expected_opts=[
                {"-f", "nntransform3d"},
                {"--input-json", f"{get_path('ntsc_composite')}.tbc.json"},
                {"PIPE_IN", "PIPE_OUT"},
            ],
            tbc_type=TBCType.COMBINED,
        ),
        WrapperTestCase(
            id="ntsc composite (ld) opts",
            input_tbc=f"{get_path('ntsc_composite_ld')}.tbc",
            input_opts=[],
            expected_opts=[
                {"-f", "ntsc2d"},
                {"--input-json", f"{get_path('ntsc_composite_ld')}.tbc.json"},
                {"PIPE_IN", "PIPE_OUT"},
            ],
            tbc_type=TBCType.COMBINED,
        ),
        WrapperTestCase(
            id="secam composite secam-predemod decoder opts",
            input_tbc=f"{get_path('pal_composite')}.tbc",
            input_opts=[
                "--input-tbc-json",
                str(get_path("secam_composite.tbc.json")),
                "--chroma-decoder",
                "secam-predemod",
            ],
            expected_opts=[
                {"-f", "secam-predemod"},
                {"--input-json", str(get_path("secam_composite.tbc.json"))},
                {"PIPE_IN", "PIPE_OUT"},
            ],
            tbc_type=TBCType.COMBINED,
        ),
        WrapperTestCase(
            id="secam composite secam-predemod with first-line-is-red override",
            input_tbc=f"{get_path('pal_composite')}.tbc",
            input_opts=[
                "--input-tbc-json",
                str(get_path("secam_composite.tbc.json")),
                "--chroma-decoder",
                "secam-predemod",
                "--secam-first-line-is-red",
                "true",
            ],
            expected_opts=[
                {"-f", "secam-predemod"},
                {"--secam-first-line-is-red", "true"},
                {"--input-json", str(get_path("secam_composite.tbc.json"))},
                {"PIPE_IN", "PIPE_OUT"},
            ],
            tbc_type=TBCType.COMBINED,
        ),
        WrapperTestCase(
            id="secam composite pal decoder (exception - separation)",
            input_tbc=f"{get_path('pal_composite')}.tbc",
            input_opts=[
                "--input-tbc-json",
                str(get_path("secam_composite.tbc.json")),
                "--chroma-decoder",
                "transform2d",
            ],
            expected_opts=[],
            expected_exc=pytest.raises(exceptions.InvalidChromaDecoderError),
        ),
        WrapperTestCase(
            id="ntsc secam decoder (exception)",
            input_tbc=f"{get_path('ntsc_svideo')}.tbc",
            input_opts=["--chroma-decoder", "secam"],
            expected_opts=[],
            expected_exc=pytest.raises(exceptions.InvalidChromaDecoderError),
        ),
        WrapperTestCase(
            id="ntsc invalid decoder (exception)",
            input_tbc=f"{get_path('ntsc_svideo')}.tbc",
            input_opts=["--chroma-decoder", "transform2d"],
            expected_opts=[],
            expected_exc=pytest.raises(exceptions.InvalidChromaDecoderError),
        ),
        WrapperTestCase(
            id="ntsc letterbox",
            input_tbc=f"{get_path('ntsc_svideo')}.tbc",
            input_opts=["--letterbox"],
            expected_opts=[
                {"--ffll", "61"},
                {"--lfll", "224"},
                {"--ffrl", "122"},
                {"--lfrl", "448"},
            ],
        ),
        WrapperTestCase(
            id="ntsc vbi",
            input_tbc=f"{get_path('ntsc_svideo')}.tbc",
            input_opts=["--vbi"],
            expected_opts=[
                {"--ffll", "16"},
                {"--lfll", "259"},
                {"--ffrl", "17"},
                {"--lfrl", "525"},
                {"--pad", "2"},
            ],
        ),
        # general
        WrapperTestCase(
            id="luma nr with transform2d (luma)",
            input_tbc=f"{get_path('pal_svideo')}.tbc",
            tbc_type=TBCType.LUMA,
            input_opts=[
                "--luma-nr",
                "5",
                "--chroma-decoder-luma",
                "transform2d",
            ],
            expected_opts=[{"--luma-nr", "5.0"}],
        ),
        WrapperTestCase(
            id="luma nr with mono (chroma)",
            input_tbc=f"{get_path('pal_svideo')}.tbc",
            tbc_type=TBCType.CHROMA,
            input_opts=[
                "--luma-nr",
                "5",
                "--chroma-decoder-luma",
                "transform2d",
            ],
            expected_opts=[{"--luma-nr", "0"}],
        ),
        WrapperTestCase(
            id="luma nr with mono (luma)",
            input_tbc=f"{get_path('pal_svideo')}.tbc",
            tbc_type=TBCType.LUMA,
            input_opts=[
                "--luma-nr",
                "5",
            ],
            expected_exc=pytest.raises(exceptions.InvalidOptsError),
            expected_opts=[{"--luma-nr", "5.0"}],
        ),
        WrapperTestCase(
            id="luma nr with mono (chroma)",
            input_tbc=f"{get_path('pal_svideo')}.tbc",
            tbc_type=TBCType.CHROMA,
            input_opts=[
                "--luma-nr",
                "5",
            ],
            expected_exc=pytest.raises(exceptions.InvalidOptsError),
            expected_opts=[{"--luma-nr", "0"}],
        ),
        WrapperTestCase(
            id="luma nr (composite)",
            input_tbc=f"{get_path('pal_composite')}.tbc",
            tbc_type=TBCType.COMBINED,
            input_opts=[
                "--luma-nr",
                "5",
            ],
            expected_opts=[{"--luma-nr", "5.0"}],
        ),
        WrapperTestCase(
            id="chroma nr (luma)",
            input_tbc=f"{get_path('ntsc_svideo')}.tbc",
            tbc_type=TBCType.LUMA,
            input_opts=[
                "--chroma-nr",
                "5",
            ],
            unexpected_opts=[{"--chroma-nr"}],
        ),
        WrapperTestCase(
            id="chroma nr (chroma)",
            input_tbc=f"{get_path('ntsc_svideo')}.tbc",
            tbc_type=TBCType.CHROMA,
            input_opts=[
                "--chroma-nr",
                "5",
            ],
            expected_opts=[{"--chroma-nr", "5.0"}],
        ),
        WrapperTestCase(
            id="chroma nr (composite)",
            input_tbc=f"{get_path('ntsc_composite')}.tbc",
            tbc_type=TBCType.COMBINED,
            input_opts=[
                "--chroma-nr",
                "5",
            ],
            expected_opts=[{"--chroma-nr", "5.0"}],
        ),
        WrapperTestCase(
            id="chroma nr non-pal (exception)",
            input_tbc=f"{get_path('pal_svideo')}.tbc",
            tbc_type=TBCType.COMBINED,
            input_opts=[
                "--chroma-nr",
                "5",
            ],
            expected_exc=pytest.raises(SystemExit),
        ),
        WrapperTestCase(
            id="chroma gain (luma)",
            input_tbc=f"{get_path('pal_svideo')}.tbc",
            tbc_type=TBCType.LUMA,
            input_opts=[
                "--chroma-gain",
                "5",
            ],
            expected_opts=[{"--chroma-gain", "0"}],
        ),
        WrapperTestCase(
            id="chroma gain (chroma)",
            input_tbc=f"{get_path('pal_svideo')}.tbc",
            tbc_type=TBCType.CHROMA,
            input_opts=[
                "--chroma-gain",
                "5",
            ],
            expected_opts=[{"--chroma-gain", "5.0"}],
        ),
        WrapperTestCase(
            id="chroma gain (composite)",
            input_tbc=f"{get_path('pal_composite')}.tbc",
            tbc_type=TBCType.COMBINED,
            input_opts=[
                "--chroma-gain",
                "5",
            ],
            expected_opts=[{"--chroma-gain", "5.0"}],
        ),
        WrapperTestCase(
            id="chroma phase (luma)",
            input_tbc=f"{get_path('pal_svideo')}.tbc",
            tbc_type=TBCType.LUMA,
            input_opts=[
                "--chroma-phase",
                "5",
            ],
            unexpected_opts=[{"--chroma-phase"}],
        ),
        WrapperTestCase(
            id="chroma phase (chroma)",
            input_tbc=f"{get_path('pal_svideo')}.tbc",
            tbc_type=TBCType.CHROMA,
            input_opts=[
                "--chroma-phase",
                "5",
            ],
            expected_opts=[{"--chroma-phase", "5.0"}],
        ),
        WrapperTestCase(
            id="chroma phase (composite)",
            input_tbc=f"{get_path('pal_composite')}.tbc",
            tbc_type=TBCType.COMBINED,
            input_opts=[
                "--chroma-phase",
                "5",
            ],
            expected_opts=[{"--chroma-phase", "5.0"}],
        ),
        WrapperTestCase(
            id="set threads (global)",
            input_tbc=f"{get_path('pal_svideo')}.tbc",
            input_opts=["--threads", "100"],
            expected_opts=[{"-t", "100"}],
            tbc_type=TBCType.LUMA,
        ),
        WrapperTestCase(
            id="set threads (specific)",
            input_tbc=f"{get_path('pal_svideo')}.tbc",
            input_opts=["--decoder-threads", "100"],
            expected_opts=[{"-t", "100"}],
            tbc_type=TBCType.LUMA,
        ),
        WrapperTestCase(
            id="set threads (override)",
            input_tbc=f"{get_path('pal_svideo')}.tbc",
            input_opts=["--threads", "200", "--decoder-threads", "100"],
            expected_opts=[{"-t", "100"}],
            tbc_type=TBCType.LUMA,
        ),
        WrapperTestCase(
            id="set threads (global disable)",
            input_tbc=f"{get_path('pal_svideo')}.tbc",
            input_opts=["--threads", "0"],
            unexpected_opts=[{"-t"}],
            tbc_type=TBCType.LUMA,
        ),
        WrapperTestCase(
            id="set threads (local disable)",
            input_tbc=f"{get_path('pal_svideo')}.tbc",
            input_opts=["--decoder-threads", "0"],
            unexpected_opts=[{"-t"}],
            tbc_type=TBCType.LUMA,
        ),
        WrapperTestCase(
            id="set threads (global set, local disable)",
            input_tbc=f"{get_path('pal_svideo')}.tbc",
            input_opts=["--threads", "100", "--decoder-threads", "0"],
            unexpected_opts=[{"-t"}],
            tbc_type=TBCType.LUMA,
        ),
        WrapperTestCase(
            id="set threads (global disable, local set)",
            input_tbc=f"{get_path('pal_svideo')}.tbc",
            input_opts=["--threads", "0", "--decoder-threads", "100"],
            expected_opts=[{"-t", "100"}],
            tbc_type=TBCType.LUMA,
        ),
    ]

    @pytest.mark.parametrize(
        "test_case",
        (pytest.param(test_case, id=test_case.id) for test_case in test_cases),
    )
    def test_chroma_decoder_opts(  # noqa: D102
        self,
        program_state: Callable[[list[str], str], ProgramState],
        ldtools_chroma_decoder_wrapper: Callable[
            [ProgramState, TBCType], WrapperTBCChromaDecoder
        ],
        test_case: WrapperTestCase,
    ) -> None:
        with test_case.expected_exc:
            state = program_state(test_case.input_opts, test_case.input_tbc)
            chroma_decoder_wrapper = ldtools_chroma_decoder_wrapper(
                state, test_case.tbc_type
            )
            cmds = chroma_decoder_wrapper.command.data

            for e in test_case.expected_opts:
                assert e.issubset(cmds)

            for e in test_case.expected_str:
                assert any(e in cmd for cmd in cmds)

            for e in test_case.unexpected_opts:
                assert not e.issubset(cmds)

            for e in test_case.unexpected_str:
                assert not any(e in cmd for cmd in cmds)


@pytest.mark.parametrize(
    ("first", "last", "expected_order"),
    [(43, 620, "BFF"), (44, 620, "TFF")],
)
def test_chroma_decoder_gets_json_active_range(  # noqa: D103
    program_state: Callable[[list[str], str, str | None], ProgramState],
    ldtools_chroma_decoder_wrapper: Callable[[ProgramState, TBCType], WrapperTBCChromaDecoder],
    tmp_path: Path,
    first: int,
    last: int,
    expected_order: str,
) -> None:
    # The decoder ignores the JSON's active range unless it is passed (unset
    # --ffrl/--lfrl reset to defaults), while source_field_order resolves
    # from it: pass it so the flagged field order matches the decoded frames.
    import json

    data = json.loads(Path(f"{get_path('pal_composite')}.tbc.json").read_text())
    data["videoParameters"].update(firstActiveFrameLine=first, lastActiveFrameLine=last)
    tbc_json = tmp_path / "custom_range.tbc.json"
    tbc_json.write_text(json.dumps(data))

    state = program_state(["--input-tbc-json", str(tbc_json)], f"{get_path('pal_composite')}.tbc", "out_file")
    cmds = ldtools_chroma_decoder_wrapper(state, TBCType.COMBINED).command.data

    assert {"--ffrl", str(first), "--lfrl", str(last)}.issubset(cmds)
    assert state.source_field_order.name == expected_order


def test_chroma_decoder_omits_range_without_json_values(  # noqa: D103
    program_state: Callable[[list[str], str, str | None], ProgramState],
    ldtools_chroma_decoder_wrapper: Callable[[ProgramState, TBCType], WrapperTBCChromaDecoder],
) -> None:
    state = program_state([], f"{get_path('pal_composite')}.tbc", "out_file")
    cmds = ldtools_chroma_decoder_wrapper(state, TBCType.COMBINED).command.data
    assert "--ffrl" not in cmds and "--lfrl" not in cmds


@pytest.mark.parametrize(
    ("tbc", "tbc_type", "samples", "lines", "expected_order"),
    [
        # across, the active area of the TBC JSON
        ("pal_composite", TBCType.COMBINED, (185, 1107), (44, 620), "TFF"),
        ("ntsc_composite", TBCType.COMBINED, (134, 894), (39, 525), "BFF"),
        ("palm_svideo", TBCType.CHROMA, (134, 893), (39, 525), "BFF"),
    ],
)
def test_chroma_decoder_d1_raster(  # noqa: D103
    program_state: Callable[[list[str], str, str | None], ProgramState],
    ldtools_chroma_decoder_wrapper: Callable[[ProgramState, TBCType], WrapperTBCChromaDecoder],
    tbc: str,
    tbc_type: TBCType,
    samples: tuple[int, int],
    lines: tuple[int, int],
    expected_order: str,
) -> None:
    # --d1 decodes the selected active area across and the D1 lines, with
    # nothing padded around them. 525-line D1 starts on a second-field line,
    # so it is bottom field first.
    state = program_state(["--d1", "--output-padding", "8"], f"{get_path(tbc)}.tbc", "out_file")
    cmds = ldtools_chroma_decoder_wrapper(state, tbc_type).command.data

    assert {
        "--active_video_start",
        str(samples[0]),
        "--active_video_end",
        str(samples[1]),
        "--ffrl",
        str(lines[0]),
        "--lfrl",
        str(lines[1]),
    }.issubset(cmds)
    assert cmds[cmds.index("--pad") + 1] == "1"
    assert state.source_field_order.name == expected_order


@pytest.mark.parametrize(
    ("tbc", "args", "picture", "pads", "expected_order"),
    [
        # lines left out of the reframe are black, the rest keep their place
        ("pal_composite", ["--ffrl", "50", "--lfrl", "600"], (50, 600), (6, 20), "TFF"),
        ("ntsc_composite", ["--lfrl", "500"], (39, 500), (0, 25), "BFF"),
        # a reframe starting above the raster moves it up; what does not fit
        # in 576 lines is left out
        ("pal_composite", ["--ffrl", "41"], (41, 617), (0, 0), "BFF"),
        # the system default range is not a reframe
        ("ntsc_composite", ["--ffrl", "40", "--lfrl", "525"], (39, 525), (0, 0), "BFF"),
    ],
)
def test_chroma_decoder_d1_reframed(  # noqa: D103, PLR0913
    program_state: Callable[[list[str], str, str | None], ProgramState],
    ldtools_chroma_decoder_wrapper: Callable[[ProgramState, TBCType], WrapperTBCChromaDecoder],
    tbc: str,
    args: list[str],
    picture: tuple[int, int],
    pads: tuple[int, int],
    expected_order: str,
) -> None:
    state = program_state(["--d1", "--ffll", "23", *args], f"{get_path(tbc)}.tbc", "out_file")
    cmds = ldtools_chroma_decoder_wrapper(state, TBCType.COMBINED).command.data

    assert cmds[cmds.index("--ffrl") + 1] == str(picture[0])
    assert cmds[cmds.index("--lfrl") + 1] == str(picture[1])
    assert cmds[cmds.index("--ffll") + 1] == "23"
    for option, lines in zip(("--pad_top", "--pad_bottom"), pads, strict=True):
        if lines:
            assert cmds[cmds.index(option) + 1] == str(lines)
        else:
            assert option not in cmds
    assert state.source_field_order.name == expected_order


def test_chroma_decoder_d1_without_json_active_area(  # noqa: D103
    program_state: Callable[[list[str], str, str | None], ProgramState],
    ldtools_chroma_decoder_wrapper: Callable[[ProgramState, TBCType], WrapperTBCChromaDecoder],
    tmp_path: Path,
) -> None:
    # Without an active area in the JSON, D1 takes the 53.33 us Rec.601
    # samples as 720 pixels (946 PAL samples).
    import json

    data = json.loads(Path(f"{get_path('pal_composite')}.tbc.json").read_text())
    del data["videoParameters"]["activeVideoStart"], data["videoParameters"]["activeVideoEnd"]
    tbc_json = tmp_path / "no-area.tbc.json"
    tbc_json.write_text(json.dumps(data))

    state = program_state(
        ["--d1", "--input-tbc-json", str(tbc_json)],
        f"{get_path('pal_composite')}.tbc",
        "out_file",
    )
    cmds = ldtools_chroma_decoder_wrapper(state, TBCType.COMBINED).command.data

    assert cmds[cmds.index("--active_video_start") + 1] == "173"
    assert cmds[cmds.index("--active_video_end") + 1] == "1119"


def test_chroma_decoder_d1_reframed_in_json(  # noqa: D103
    program_state: Callable[[list[str], str, str | None], ProgramState],
    ldtools_chroma_decoder_wrapper: Callable[[ProgramState, TBCType], WrapperTBCChromaDecoder],
    tmp_path: Path,
) -> None:
    # as tbc-analyse saves a reframe
    import json

    data = json.loads(Path(f"{get_path('pal_composite')}.tbc.json").read_text())
    data["videoParameters"].update(
        firstActiveFrameLine=46, lastActiveFrameLine=620, activeVideoStart=200, activeVideoEnd=1100
    )
    tbc_json = tmp_path / "reframed.tbc.json"
    tbc_json.write_text(json.dumps(data))

    state = program_state(
        ["--d1", "--input-tbc-json", str(tbc_json)],
        f"{get_path('pal_composite')}.tbc",
        "out_file",
    )
    cmds = ldtools_chroma_decoder_wrapper(state, TBCType.COMBINED).command.data

    assert {"--ffrl", "46", "--lfrl", "620", "--pad_top", "2"}.issubset(cmds)
    assert cmds[cmds.index("--active_video_start") + 1] == "200"
    assert cmds[cmds.index("--active_video_end") + 1] == "1100"
    assert "--pad_bottom" not in cmds
    assert state.source_field_order.name == "TFF"


def test_chroma_decoder_d1_raster_moves_with_a_segment(  # noqa: D103
    program_state: Callable[[list[str], str, str | None], ProgramState],
    ldtools_chroma_decoder_wrapper: Callable[[ProgramState, TBCType], WrapperTBCChromaDecoder],
) -> None:
    # An export segment's framing moves the D1 raster; it stays one window.
    from tbc_video_export.process.segments import _segment_opts

    state = program_state(["--d1"], f"{get_path('pal_composite')}.tbc", "out_file")
    segment = {"start": 1, "end": 2, "offset_x": 8, "offset_y": -4}
    opts = _segment_opts(state, segment, Path("part"))
    assert opts.segment_d1_offset == (8, -4)
    assert opts.segment_shift_filter is None
    assert opts.active_video_start is None
    assert not opts.contains_active_line_opts()

    # the segment is exported with a state of its own
    moved = program_state(["--d1"], f"{get_path('pal_composite')}.tbc", "out_file")
    moved.opts.segment_d1_offset = opts.segment_d1_offset
    # (as the export does: a state made from the segment's opts, so that
    # nothing worked out for the whole source is kept)
    moved = type(moved)(moved.opts, moved.config, moved.file_helper)
    cmds = ldtools_chroma_decoder_wrapper(moved, TBCType.COMBINED).command.data
    assert cmds.count("--active_video_start") == 1
    for name, value in (
        ("--active_video_start", 193),
        ("--active_video_end", 1115),
        ("--ffrl", 40),
        ("--lfrl", 616),
    ):
        assert cmds[cmds.index(name) + 1] == str(value)


def test_segment_past_the_d1_raster_is_shifted_in_ffmpeg(  # noqa: D103
    program_state: Callable[[list[str], str, str | None], ProgramState],
) -> None:
    # Past the line or the last picture line the raster stays and FFmpeg
    # moves the picture, as it does without --d1.
    from tbc_video_export.process.segments import _segment_opts

    state = program_state(["--d1"], f"{get_path('pal_composite')}.tbc", "out_file")
    segment = {"start": 1, "end": 2, "offset_x": -200, "offset_y": 4}
    opts = _segment_opts(state, segment, Path("part"))
    assert opts.segment_d1_offset == (0, 0)
    assert opts.segment_shift_filter == (
        "crop=iw-200:ih:0:0,pad=iw+200:ih:200:0,crop=iw:ih-4:0:4,pad=iw:ih+4:0:0"
    )


def test_reframed_d1_raster_moves_with_a_segment(  # noqa: D103
    program_state: Callable[[list[str], str, str | None], ProgramState],
    ldtools_chroma_decoder_wrapper: Callable[[ProgramState, TBCType], WrapperTBCChromaDecoder],
) -> None:
    # A reframe and a segment offset together: the segment moves the frame
    # window and the reframed picture alike, so the black lines stay.
    from tbc_video_export.process.segments import _segment_opts

    args = ["--d1", "--ffrl", "50", "--lfrl", "600"]
    state = program_state(args, f"{get_path('pal_composite')}.tbc", "out_file")
    segment = {"start": 1, "end": 2, "offset_x": 0, "offset_y": -4}
    opts = _segment_opts(state, segment, Path("part"))
    assert opts.segment_d1_offset == (0, -4)
    assert opts.segment_shift_filter is None

    moved = program_state(args, f"{get_path('pal_composite')}.tbc", "out_file")
    moved.opts.segment_d1_offset = opts.segment_d1_offset
    # (as the export does: a state made from the segment's opts, so that
    # nothing worked out for the whole source is kept)
    moved = type(moved)(moved.opts, moved.config, moved.file_helper)
    assert moved.d1_raster[2:] == (40, 616, 46, 596)
    cmds = ldtools_chroma_decoder_wrapper(moved, TBCType.COMBINED).command.data
    for name, value in (
        ("--ffrl", 46),
        ("--lfrl", 596),
        ("--pad_top", 6),
        ("--pad_bottom", 20),
    ):
        assert cmds[cmds.index(name) + 1] == str(value)


def test_chroma_decoder_d1_leaves_d10_raster_alone(  # noqa: D103
    program_state: Callable[[list[str], str, str | None], ProgramState],
    ldtools_chroma_decoder_wrapper: Callable[[ProgramState, TBCType], WrapperTBCChromaDecoder],
) -> None:
    state = program_state(["--d1", "--profile", "d10"], f"{get_path('pal_composite')}.tbc", "out_file")
    cmds = ldtools_chroma_decoder_wrapper(state, TBCType.COMBINED).command.data
    assert "--active_video_start" not in cmds
