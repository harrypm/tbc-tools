from __future__ import annotations

import asyncio
import os
from unittest.mock import Mock, patch

import pytest

from tbc_video_export.common.utils import ansi
from tbc_video_export.process.progress_handler import (
    ProgressHandler,
    _render_progress_frame,
)


def test_progress_overwrites_without_clearing_screen() -> None:  # noqa: D103
    size = os.terminal_size((120, 30))
    frame = _render_progress_frame("Header\nFPS: 9\nDone", size, False)
    assert frame == (
        ansi.move_to_home()
        + "Header"
        + ansi.erase_line()
        + "\nFPS: 9"
        + ansi.erase_line()
        + "\nDone"
        + ansi.erase_from_cursor()
    )
    assert ansi.erase_screen() not in frame


def test_progress_clears_initial_frame() -> None:  # noqa: D103
    frame = _render_progress_frame("Header", os.terminal_size((120, 30)), True)
    assert frame.startswith(ansi.move_to_home() + ansi.erase_screen())


@pytest.mark.parametrize(
    "line",
    [
        "12345678",
        "1234567812345678",
        "\x1b[1m12345678\x1b[22m",
        "123456界",
        "1234567e\u0301",
    ],
)
def test_full_width_lines_keep_last_character(line: str) -> None:  # noqa: D103
    frame = _render_progress_frame(line + "\nNext", os.terminal_size((8, 10)), False)
    assert frame == ansi.move_to_home() + line + "\nNext" + ansi.erase_from_cursor()


def test_tabs_and_shorter_lines_clear_tail() -> None:  # noqa: D103
    frame = _render_progress_frame("A\tB\nNext", os.terminal_size((12, 10)), False)
    assert frame == (
        ansi.move_to_home() + "A       B" + ansi.erase_line() + "\nNext"
        + ansi.erase_from_cursor()
    )


def test_full_width_last_line_clears_only_rows_below() -> None:  # noqa: D103
    frame = _render_progress_frame("12345678", os.terminal_size((8, 2)), False)
    assert frame == ansi.move_to_home() + "12345678\n" + ansi.erase_from_cursor()
    bottom_frame = _render_progress_frame("12345678", os.terminal_size((8, 1)), False)
    assert bottom_frame == ansi.move_to_home() + "12345678"


def test_only_first_frame_and_resize_clear_screen() -> None:  # noqa: D103
    first_size = os.terminal_size((120, 30))
    new_size = os.terminal_size((140, 35))
    state = Mock()
    state.export.messages = []
    with patch("tbc_video_export.process.progress_handler.log.setup_logger"):
        handler = ProgressHandler(state, [], asyncio.Event())

    with (
        patch("tbc_video_export.process.progress_handler.os.get_terminal_size",
              side_effect=[first_size, first_size, new_size, new_size, new_size]),
        patch.object(handler, "_get_last_messages_line", return_value=""),
        patch.object(handler, "_get_output_file_line", return_value="\nStats\n"),
        patch("tbc_video_export.process.progress_handler.logging.getLogger") as logger,
    ):
        for _ in range(4):
            handler._print_progress()  # noqa: SLF001
        handler._print_progress(True)  # noqa: SLF001

    frames = [call.args[0] for call in logger.return_value.info.call_args_list]
    assert [ansi.erase_screen() in frame for frame in frames] == [
        True, False, True, False, False
    ]
    assert not frames[-1].startswith(ansi.move_to_home())


def test_estimated_time_overwrites_previous_placeholder() -> None:  # noqa: D103
    size = os.terminal_size((120, 30))
    previous = "Remaining: estimating..."
    updated = "Remaining: 0:09:39\tFinishes: 19:26"
    frame = _render_progress_frame(updated, size, False)

    # The tab stop must be filled with actual spaces, not a cursor jump.
    # Otherwise the "ing..." suffix of the previous frame survives.
    expected = "Remaining: 0:09:39      Finishes: 19:26"
    assert frame == ansi.move_to_home() + expected + ansi.erase_from_cursor()
    assert "\t" not in frame

    # Simulate the in-place overwrite of the previous terminal row.
    cells = list(previous.ljust(size.columns))
    payload = frame.removeprefix(ansi.move_to_home()).removesuffix(
        ansi.erase_from_cursor()
    )
    cells[:len(payload)] = payload
    assert "".join(cells).rstrip() == expected


def test_tab_expansion_ignores_ansi_and_counts_wide_characters() -> None:  # noqa: D103
    size = os.terminal_size((32, 10))
    frame = _render_progress_frame("\x1b[1m界A\x1b[22m\tB", size, False)
    assert frame == (
        ansi.move_to_home()
        + "\x1b[1m界A\x1b[22m     B"
        + ansi.erase_from_cursor()
    )


def test_tab_expansion_respects_right_margin() -> None:  # noqa: D103
    size = os.terminal_size((8, 10))
    assert _render_progress_frame("123456\tX", size, False) == (
        ansi.move_to_home() + "123456 X\n" + ansi.erase_from_cursor()
    )


def test_tab_at_right_margin_keeps_last_character() -> None:  # noqa: D103
    # A real tab here would put the cursor back on the "8", and the erase
    # after the line would remove it.
    size = os.terminal_size((8, 10))
    assert _render_progress_frame("12345678\t\nNext", size, False) == (
        ansi.move_to_home() + "12345678\nNext" + ansi.erase_from_cursor()
    )
    assert "\t" not in _render_progress_frame("1234567\tX\t", size, False)


def test_unsized_terminal_keeps_fields_apart() -> None:  # noqa: D103
    # tbc-analyse runs the export in a pseudo-terminal that reports 0x0 and
    # shows the status line it reads from it.
    state = Mock()
    state.export.messages = []
    with patch("tbc_video_export.process.progress_handler.log.setup_logger"):
        handler = ProgressHandler(state, [], asyncio.Event())

    with (
        patch("tbc_video_export.process.progress_handler.os.get_terminal_size",
              return_value=os.terminal_size((0, 0))),
        patch.object(handler, "_get_last_messages_line", return_value=""),
        patch.object(handler, "_get_output_file_line",
                     return_value="\nSize: 0.01 GB\tDuration: n/a\n"),
        patch("tbc_video_export.process.progress_handler.logging.getLogger") as logger,
    ):
        handler._print_progress()  # noqa: SLF001

    frame = logger.return_value.info.call_args.args[0]
    assert "Size: 0.01 GB   Duration: n/a" in frame
