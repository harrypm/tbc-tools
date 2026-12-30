from __future__ import annotations

import asyncio
import logging
import os
import re
import time
import unicodedata
from collections import deque
from datetime import datetime, timedelta
from typing import TYPE_CHECKING

from tbc_video_export.common import consts
from tbc_video_export.common.enums import ProcessName
from tbc_video_export.common.utils import ansi, log, strings

if TYPE_CHECKING:
    from tbc_video_export.process.parser.parser import Parser
    from tbc_video_export.process.process import Process
    from tbc_video_export.process.process_state import ProcessState
    from tbc_video_export.program_state import ProgramState as ProgramState


def _expand_line(line: str, columns: int) -> tuple[str, int, bool]:
    """Expand tabs into overwriting spaces and measure the visible line."""
    rows = 1
    column = 0
    parts: list[str] = []
    # Keep ANSI styling intact without counting it as visible text.
    for match in re.finditer(r"\x1b\[[0-?]*[ -/]*[@-~]|.", line):
        char = match.group()
        if char.startswith("\x1b["):
            parts.append(char)
            continue
        if char == "\t":
            # At the right margin there are no cells left to skip, and a real
            # tab there would leave the cursor on the last character, where
            # the erase that follows the line would remove it.
            if column < columns:
                target = min((column // 8 + 1) * 8, columns - 1)
                parts.append(" " * (target - column))
                column = target
            continue
        parts.append(char)
        if unicodedata.category(char) in ("Mn", "Me", "Cf"):
            continue
        width = min(
            2 if unicodedata.east_asian_width(char) in ("W", "F") else 1,
            columns,
        )
        if column + width > columns:
            rows += 1
            column = 0
        column += width
    return "".join(parts), rows, column == columns


def _render_progress_frame(
    content: str, size: os.terminal_size, clear_screen: bool
) -> str:
    """Overwrite the previous frame, erasing only unused cells after writing."""
    columns = max(1, size.columns)
    parts = [ansi.move_to_home()]
    if clear_screen:
        parts.append(ansi.erase_screen())

    occupied_rows = 0
    lines = content.split("\n")
    for index, line in enumerate(lines):
        expanded, rows, full_width = _expand_line(line, columns)
        occupied_rows += rows
        parts.append(expanded)
        if index < len(lines) - 1:
            # At the right margin EL would erase the last printed character.
            if not full_width:
                parts.append(ansi.erase_line())
            parts.append("\n")
        elif not full_width:
            # Clear stale characters on this line and any old lines below it.
            parts.append(ansi.erase_from_cursor())
        elif occupied_rows < size.lines:
            parts.extend(("\n", ansi.erase_from_cursor()))

    return "".join(parts)


class ProgressHandler:
    """Handle the progress output.

    This requires ANSI escape code support in the terminal.
    """

    def __init__(
        self,
        state: ProgramState,
        procs: list[Process],
        stop_event: asyncio.Event,
    ) -> None:
        self._state = state
        self._procs = procs
        self._state_str = str(self._state)
        self._stop_event = stop_event
        self._terminal_size: os.terminal_size | None = None

        # (time, frames done) over the last couple of minutes, for the estimate
        self._rate_samples: deque[tuple[float, int]] = deque()

        self._col_w: dict[str, int] = {
            "sender": 22,
            "status": 2,
            "proc_name": 19,
            "tbc_type": 11,
            "errors": 3,
            "fps": 4,
            "tracked_name": 6,
            "tracked_value": 7,
            "size": 7,
            "duration": 12,
            "bitrate": 16,
        }

        log.setup_logger("progress", terminator="")

    async def print_progress_coroutine(self, interval: float = 0.5) -> None:
        """Print current progress.

        This loops through the process handles at the set interval.
        """
        with ansi.create_terminal_buffer():
            while (
                not all(proc.state.ended for proc in self._procs)
            ) and not self._stop_event.is_set():
                self._print_progress()
                await asyncio.sleep(interval)

        # final print without headers
        self._print_progress(True)

    def _print_progress(self, final_print: bool = False) -> None:
        """Print progress lines.

        This will include the program header and state information unless final_print
        is set.
        """
        # number of procs that are running
        minimum_size = os.terminal_size(
            (consts.MINIMUM_TERMINAL_WIDTH, consts.MINIMUM_TERMINAL_HEIGHT)
        )
        try:
            terminal_size = os.get_terminal_size()
        except OSError:
            # stdout is not a terminal (piped/redirected); use the minimum
            # terminal width rather than crashing with ENOTTY.
            terminal_size = minimum_size
        if terminal_size.columns < 1 or terminal_size.lines < 1:
            # A pseudo-terminal nobody gave a size reports 0x0: tbc-analyse
            # runs the export in one and reads the lines from it. Laid out
            # for no width at all, the tabs between fields would vanish.
            terminal_size = minimum_size
        max_line_length = terminal_size.columns
        output_line = ""

        if not final_print:
            # add header + state
            output_line += f"{strings.application_header()}\n\n{self._state_str}\n\n"

        # get new progress lines
        output_line += "".join(f"{self._progress(proc)}\n" for proc in self._procs)

        # add log and file data
        output_line += (
            f"{self._get_last_messages_line(max_line_length)}"
            f"{self._get_output_file_line()}"
        )

        if not final_print:
            output_line += f"\n{self._get_exit_help_line()}"
            # A resize can reflow old text, so clear only on the first frame
            # and when the terminal dimensions actually change.
            output_line = _render_progress_frame(
                output_line, terminal_size, terminal_size != self._terminal_size
            )
            self._terminal_size = terminal_size

        logging.getLogger("progress").info(output_line)

    def _get_completion_estimate(self) -> str:
        """Return time remaining and finish time from the final stage's progress.

        The rate is measured over the last two minutes, so the estimate follows
        a long export whose speed changes.
        """
        procs = [p for p in self._procs if p.wrapper.process_name is ProcessName.FFMPEG]
        parser = procs[0].output_parser if procs else None
        # FFmpeg counts its output frames: two to each frame when it splits
        # progressive fields.
        total = self._state.total_frames * (2 if self._state.separates_fields else 1)
        if parser is None or total <= 0 or parser.tracked_value <= 0:
            return ""

        now = time.monotonic()
        done = parser.tracked_value
        self._rate_samples.append((now, done))
        while len(self._rate_samples) > 2 and now - self._rate_samples[0][0] > 120:
            self._rate_samples.popleft()

        first_time, first_done = self._rate_samples[0]
        if now - first_time < 5 or done <= first_done:
            return f"\t{ansi.dim('Remaining:')} estimating..."

        rate = (done - first_done) / (now - first_time)
        remaining = timedelta(seconds=int(max(0, total - done) / rate))
        finish = datetime.now() + remaining
        finish_fmt = "%H:%M" if remaining < timedelta(hours=20) else "%a %H:%M"
        return (
            f"\t{ansi.dim('Remaining:')} {remaining}"
            f"\t{ansi.dim('Finishes:')} {finish.strftime(finish_fmt)}"
        )

    def _get_output_file_line(self) -> str:
        """Return a string containing stats on the finale output file."""
        return (
            f"\n"
            f"{ansi.dim('Size:')} "
            f"{self._state.export.size:>{self._col_w['size']}.2f} GB\t"
            f"{ansi.dim('Duration:')} "
            f"{self._state.export.duration[:-3]:>{self._col_w['duration']}s}\t"
            f"{ansi.dim('Bitrate:')} "
            f"{self._state.export.bitrate:>{self._col_w['bitrate']}s}"
            f"{self._get_completion_estimate()}"
            f"\n"
        )

    def _get_last_messages_line(self, max_line_length: int) -> str:
        """Get the last N lines sent from the procs.

        The amount of lines returned is based on the terminal height. We assume a
        minimum height of at least 30 and increase/decrease the number of log lines
        based on that.
        """
        try:
            terminal_height = os.get_terminal_size().lines
        except OSError:
            # stdout is not a terminal (piped/redirected); assume the minimum
            # terminal height rather than crashing with ENOTTY.
            terminal_height = consts.MINIMUM_TERMINAL_HEIGHT
        extra_lines = terminal_height - consts.MINIMUM_TERMINAL_HEIGHT
        max_message_lines = 5 + extra_lines

        if max_message_lines > 0:
            messages = self._state.export.messages[-max_message_lines:]

            fixed_log_lines: list[str] = []

            # get the last N log lines, padding out the list if they do not exist
            for message in messages + [None] * (max_message_lines - len(messages)):
                if message is not None:
                    sender = (
                        f"[{message.process}]"
                        if message.process is not ProcessName.NONE
                        else f"[{consts.APPLICATION_NAME}]"
                    )

                    formatted_line = (
                        f"[{strings.formatted_timestamp(message.timestamp)}] "
                        f"{sender:<{self._col_w['sender']}s}{message.message}"
                    )

                    fixed_log_lines.append(
                        f"{formatted_line[:max_line_length - 3]}...\n"
                        if len(formatted_line) > max_line_length
                        else f"{formatted_line}\n"
                    )

            return "\n" + "".join(fixed_log_lines) + "\n"
        return ""

    def _progress(self, process: Process) -> str:
        """Get formatted progress string."""
        return (
            (
                self._status_icon(process.state)
                + self._formatted_process(process)
                + self._formatted_current(process.output_parser)
                + self._formatted_errors(process.output_parser)
                + self._formatted_fps(process.output_parser)
            )
            if process.state.running
            or any((process.state.success, process.state.errored))
            else self._status_icon(process.state)
            + ansi.dim(self._formatted_process(process))
        )

    def _status_icon(self, process_state: ProcessState) -> str:
        """Get the status icon for the process.

        If the process is not in a success or error state, this will cycle through the
        list of running symbols to create an animation.
        """
        process_state.status_index = (
            process_state.status_index + 1
            if process_state.status_index < len(consts.RUNNING_SYMBOLS) - 1
            else 0
        )

        match process_state:
            case _ as state if state.success:
                return ansi.success_color(
                    f"{consts.SUCCESS_SYMBOL:<{self._col_w['status']}s}"
                )

            case _ as state if state.errored:
                return ansi.error_color(
                    f"{consts.ERROR_SYMBOL:<{self._col_w['status']}s}"
                )

            case _ as state if state.running:
                return ansi.progress_color(
                    f"{consts.RUNNING_SYMBOLS[process_state.status_index]:<{self._col_w['status']}s}"
                )

            case _:
                return f"{' ' * self._col_w['status']}"

    def _formatted_process(self, process: Process) -> str:
        """Get formatted processs string."""
        value = f"{process.wrapper.process_name:<{self._col_w['proc_name']}s}"

        value += (
            f"{f'({process.wrapper.tbc_type})':<{self._col_w['tbc_type']}s}"
            if not process.output_parser.hide_tbc_type
            else (" " * self._col_w["tbc_type"])
        ) + " "

        return value

    def _formatted_errors(self, output: Parser) -> str:
        """Get formatted error string."""
        return f"{ansi.dim('errors:')} {output.error_count:>{self._col_w['errors']}d}  "

    def _formatted_fps(self, output: Parser) -> str:
        """Get formatted fps string."""
        return (
            f"{ansi.dim('fps:')} {output.current_fps:>{self._col_w['fps']}.0f}  "
            if output.current_fps > 0.0
            else ""
        )

    def _formatted_current(self, output: Parser) -> str:
        """Get formatted current string."""
        if output.tracked_value_name:
            value = ansi.dim(
                f"{output.tracked_value_name:>{self._col_w['tracked_name']}s}:"
            )

            value += f"{output.tracked_value:>{self._col_w['tracked_value']}d}"

            value += (
                f"/{output.tracked_value_total:<{self._col_w['tracked_value']}d}"
                if output.tracked_value_total > 0
                else (" " * (self._col_w["tracked_value"] + 1))
            ) + "  "
        else:
            value = " " * (
                self._col_w["tracked_name"] + (self._col_w["tracked_value"] * 2) + 4
            )

        return value

    @staticmethod
    def _get_exit_help_line() -> str:
        """Return line explaining how to exit the encode."""
        return ansi.dim("Press Ctrl+C to cancel the export.")
