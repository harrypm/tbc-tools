from __future__ import annotations

import asyncio
import json
import logging
import os
import shutil
import subprocess
from contextlib import AsyncExitStack
from datetime import datetime
from fractions import Fraction
from functools import partial
from pathlib import Path
from typing import TYPE_CHECKING, Any

from tbc_video_export.common.enums import (
    ExportMode,
    FieldOrder,
    FlagHelper,
    ProcessName,
    TBCType,
)
from tbc_video_export.common.mov_timecode import copy_timecode_flags
from tbc_video_export.common.mxf_interlace import fix_mxf_interlace
from tbc_video_export.common.utils import ansi, strings
from tbc_video_export.process.process import Process
from tbc_video_export.process.progress_handler import ProgressHandler
from tbc_video_export.process.wrapper import WrapperGroup

if TYPE_CHECKING:
    from tbc_video_export.process.process_state import ProcessState
    from tbc_video_export.program_state import ProgramState


class ProcessHandler:
    """Handles the creation and running of processes."""

    def __init__(self, state: ProgramState) -> None:
        self._state = state

        self._tasks: set[asyncio.Task[None]] = set()
        self._proc_tasks: set[asyncio.Task[ProcessState]] = set()
        self._procs: dict[WrapperGroup, list[Process]] = {}

        self._progress_handler: ProgressHandler | None = None

        self._start_time = datetime.now()
        self._has_run = False

        self._stop_event = asyncio.Event()
        self._user_cancellation_event = asyncio.Event()
        self._proc_error_event = asyncio.Event()

    @property
    def completed_successfully(self) -> bool:
        """Return True if the handler ran and all processes finished without error."""
        return (
            self._has_run
            and not self._proc_error_event.is_set()
            and not self._user_cancellation_event.is_set()
        )

    async def run(self) -> None:
        """Start the procs."""
        self._create_wrapper_groups()

        if self._state.dry_run:
            self._print_wrappers()
            return

        await self._task_dispatcher()
        self._stop_event.set()

        await asyncio.gather(*self._tasks)

        while pending := [task for task in self._tasks if not task.done()]:
            await asyncio.wait(pending)

        if self._has_run:
            self.normalize_output()
            self._finish_mov_timecode_track()
            self._print_completion_message()

    async def stop(self, cancelled_by_user: bool = False) -> None:
        """Stop process handler.

        This will wait for tasks to finish.
        """
        logging.getLogger("console").debug("Stop called on Handler")

        await asyncio.wait(self._tasks)

        if cancelled_by_user:
            self._user_cancellation_event.set()

        self._stop_event.set()

    def normalize_output(self) -> None:
        """Fix the container metadata FFmpeg writes wrongly into the output.

        Also run on a joined segmented export, whose stream-copy join is muxed
        afresh by FFmpeg.
        """
        self._normalize_mkv_display_aspect()
        self._normalize_mxf_interlace()

    def _normalize_mkv_display_aspect(self) -> None:
        """Normalize anamorphic MKV display dimensions to whole-pixel units.

        FFmpeg's Matroska muxer always stores anamorphic content with
        DisplayUnit=aspect-ratio and quantized ratio values, which VLC's
        demuxer misreads as a vertical picture. Rewriting the track header
        with pixel-unit display dimensions (and no DisplayUnit element)
        matches a reference remux that every player reads correctly. The
        stream-copy remux with mkvmerge is lossless, and nanosecond
        timestamp scaling removes FFmpeg's 1ms timestamp quantization.
        """
        output_file = self._state.file_helper.output_video_file

        if output_file.suffix.lower() != ".mkv" or not output_file.is_file():
            return

        if (video_stream := self._probe_video_stream(output_file)) is None:
            return

        sar = video_stream.get("sample_aspect_ratio")

        # square pixels need no normalization
        if sar in (None, "N/A", "0:1", "1:1"):
            return

        try:
            num, den = (int(value) for value in sar.split(":"))
            display_width = round(video_stream["width"] * Fraction(num, den))
        except (ValueError, ZeroDivisionError, KeyError, TypeError, AttributeError):
            return

        if display_width <= 0:
            return

        if (mkvmerge := shutil.which("mkvmerge")) is None:
            self._state.export.append_message(
                ansi.error_color(
                    "mkvmerge not found, unable to normalize MKV display "
                    "dimensions (VLC may show the wrong aspect ratio)."
                )
            )
            return

        temp_file = output_file.with_name(f"{output_file.stem}.remux-{os.getpid()}.mkv")

        # mkvmerge does not carry FFmpeg's FlagInterlaced/FieldOrder over a
        # remux, which would leave interlaced exports with no field order for
        # players/NLEs. They are restored on the remux with mkvpropedit
        # (Matroska FieldOrder codes; FlagInterlaced 1=interlaced,
        # 2=progressive). Without mkvpropedit, keep FFmpeg's correctly
        # flagged file rather than lose the field order.
        field_order_codes = {"tt": 1, "bb": 6, "tb": 9, "bt": 14}
        field_order = video_stream.get("field_order")
        mkvpropedit = shutil.which("mkvpropedit", path=str(Path(mkvmerge).parent)) or shutil.which(
            "mkvpropedit"
        )
        if field_order in (*field_order_codes, "progressive") and mkvpropedit is None:
            self._state.export.append_message(
                ansi.error_color(
                    "mkvpropedit not found, skipping MKV display dimension "
                    "normalization to preserve the field order."
                )
            )
            return

        # mkvmerge exit code 1 means warnings, 2 means error
        result = subprocess.run(  # noqa: S603
            [
                mkvmerge,
                "--quiet",
                "--timestamp-scale",
                "1",
                "--output",
                str(temp_file),
                "--display-dimensions",
                f"{video_stream['index']}:{display_width}x{video_stream['height']}",
                str(output_file),
            ],
            check=False,
            capture_output=True,
            text=True,
        )

        if result.returncode in (0, 1) and temp_file.is_file() and mkvpropedit:
            if field_order in field_order_codes:
                props = ["--set", "interlaced=1", "--set", f"field-order={field_order_codes[field_order]}"]
            elif field_order == "progressive":
                props = ["--set", "interlaced=2"]
            else:
                props = []
            if props and subprocess.run(  # noqa: S603
                [mkvpropedit, "--quiet", str(temp_file), "--edit", "track:v1", *props],
                check=False,
                capture_output=True,
            ).returncode not in (0, 1):
                result = subprocess.CompletedProcess(result.args, 2)

        if result.returncode in (0, 1) and temp_file.is_file():
            temp_file.replace(output_file)
            self._state.export.append_message(
                ansi.success_color(
                    "Normalized MKV display dimensions to "
                    f"{display_width}x{video_stream['height']} (pixel units)."
                )
            )
        else:
            temp_file.unlink(missing_ok=True)
            self._state.export.append_message(
                ansi.error_color(
                    "mkvmerge failed to normalize MKV display dimensions "
                    f"(exit {result.returncode})."
                )
            )

    def _normalize_mxf_interlace(self) -> None:
        """Re-flag interlaced MXF exports with the real field order.

        FFmpeg's MXF muxer describes ProRes/JPEG 2000 essence as progressive
        and gives other interlaced essence a bottom-first FieldDominance for
        top-field-first video (see common/mxf_interlace.py). Deinterlaced
        (web/proxy) and progressive exports are left as FFmpeg wrote them.
        """
        output_file = self._state.file_helper.output_video_file
        if output_file.suffix.lower() != ".mxf" or not output_file.is_file():
            return

        field_order = self._state.opts.field_order
        if field_order is FieldOrder.AUTO:
            field_order = self._state.source_field_order
        profile_name = self._state.profile.name.lower()
        deinterlaced = profile_name == "web" or profile_name.endswith("_web")
        if field_order not in (FieldOrder.TFF, FieldOrder.BFF) or deinterlaced:
            return

        try:
            changes = fix_mxf_interlace(
                output_file, field_order is FieldOrder.TFF, self._state.output_line_map
            )
        except (OSError, ValueError) as error:
            self._state.export.append_message(
                ansi.error_color(f"Unable to fix MXF interlace metadata: {error}")
            )
            return

        if changes:
            self._state.export.append_message(
                ansi.success_color(
                    f"MXF flagged interlaced {field_order.name}: " + "; ".join(changes) + "."
                )
            )

    def _finish_mov_timecode_track(self) -> None:
        """Restore the flags of a MOV export's timecode track.

        FFmpeg copies the track tbc-export-metadata wrote but clears the flags
        of its sample description, drop-frame among them (see
        common/mov_timecode.py). The track file is only a carrier and is
        removed once the export holds the track.
        """
        track_file = self._state.file_helper.timecode_track_file
        if (
            not self._state.opts.export_metadata
            or track_file is None
            or track_file.suffix != ".mov"
            or not track_file.is_file()
        ):
            return

        output_file = self._state.file_helper.output_video_file
        try:
            if output_file.is_file():
                copy_timecode_flags(track_file, output_file)
            track_file.unlink()
        except OSError as error:
            self._state.export.append_message(
                ansi.error_color(f"Unable to finish the MOV timecode track: {error}")
            )

    def _probe_video_stream(self, video_file: Path) -> dict[str, Any] | None:
        """Return the first video stream from ffprobe of video_file."""
        if (ffprobe := self._resolve_ffprobe()) is None:
            return None

        result = subprocess.run(  # noqa: S603
            [
                str(ffprobe),
                "-v",
                "error",
                "-select_streams",
                "v:0",
                "-show_entries",
                "stream=index,width,height,sample_aspect_ratio,field_order",
                "-of",
                "json",
                str(video_file),
            ],
            check=False,
            capture_output=True,
            text=True,
        )

        try:
            return json.loads(result.stdout)["streams"][0]
        except (json.JSONDecodeError, KeyError, IndexError, TypeError):
            return None

    def _resolve_ffprobe(self) -> Path | None:
        """Return path to ffprobe, preferring the location of the ffmpeg binary."""
        ffmpeg_tool = self._state.file_helper.tools.get(ProcessName.FFMPEG)

        candidates: list[Path | str] = (
            ffmpeg_tool
            if isinstance(ffmpeg_tool, list)
            else [ffmpeg_tool]
            if ffmpeg_tool is not None
            else []
        )

        for candidate in candidates:
            if (ffprobe := Path(candidate).with_name("ffprobe")).is_file():
                return ffprobe

        if (ffprobe := shutil.which("ffprobe")) is not None:
            return Path(ffprobe)

        return None

    def _create_wrapper_groups(self) -> None:
        """Create wrappers and runs processes based off export mode."""
        procs: ProcessName = ProcessName.NONE
        export_mode = self._state.current_export_mode
        tbc_types = self._state.tbc_types

        create_group = partial(WrapperGroup, self._state)

        # group 1 (vbi)
        # run process vbi
        if self._state.opts.process_vbi:
            procs |= ProcessName.TBC_PROCESS_VBI

            self._procs[create_group(export_mode, TBCType.NONE, procs)] = []

        procs = ProcessName.NONE

        # group 2 (standalone)
        # run export metadata
        if self._state.opts.export_metadata:
            procs |= ProcessName.TBC_EXPORT_METADATA

        if procs != ProcessName.NONE:
            self._procs[create_group(export_mode, TBCType.NONE, procs)] = []

        procs = ProcessName.NONE

        # group 3 (decoding/encoding)
        if export_mode != ExportMode.LUMA_4FSC:
            if not self._state.opts.no_dropout_correct:
                procs |= ProcessName.TBC_DROPOUT_CORRECT

            procs |= ProcessName.TBC_CHROMA_DECODER

        # we always want ffmpeg
        procs |= ProcessName.FFMPEG

        # check for luma only
        if export_mode == ExportMode.LUMA:
            # remove chroma if luma only
            tbc_types &= ~TBCType.CHROMA

        # two step enabled, create 2 separate groups for luma/chroma
        if self._state.opts.two_step and export_mode is ExportMode.CHROMA_MERGE:
            self._procs[create_group(ExportMode.LUMA, TBCType.LUMA, procs)] = []
            self._procs[create_group(export_mode, TBCType.CHROMA, procs)] = []
        else:
            self._procs[create_group(export_mode, tbc_types, procs)] = []

    async def _task_dispatcher(self) -> Any:
        """Create the tasks and pipes."""
        # check output location is valid
        self._state.file_helper.check_output_dir()
        self._state.file_helper.check_output_file()

        for group in self._procs:
            # add the procs to the groups
            self._procs[group] = [
                Process(self._state, self._stop_event, wrapper)
                for wrapper in group.wrappers
            ]

        # create progress handler task if enabled
        if not self._state.opts.no_progress:
            self._progress_handler = ProgressHandler(
                self._state,
                [proc for procs in self._procs.values() for proc in procs],
                self._stop_event,
            )

            self._tasks.add(
                asyncio.create_task(self._progress_handler.print_progress_coroutine())
            )

        self._has_run = True
        await self._run_procs()

    async def _run_procs(self) -> None:
        """Run all procs.

        This will loop through process groups and run all of the procs in a group
        before moving to the next group.
        """
        for group, procs in self._procs.items():
            async with AsyncExitStack() as pipe_stack:
                # add required pipes to stack
                for pipe_group in group.consumable_pipes:
                    await pipe_stack.enter_async_context(pipe_group.pipe)

                self._state.current_export_mode = group.export_mode

                # start task killer for group
                self._tasks.add(asyncio.create_task(self._proc_killer(procs)))

                for proc in procs:
                    self._proc_tasks.add(asyncio.create_task(proc.run()))

                # check the return values of procs as they finish and ensure they
                # are valid
                for proc_state in asyncio.as_completed(self._proc_tasks):
                    try:
                        success = (await proc_state).success
                    except Exception:
                        logging.getLogger("console").exception("Process failed")
                        success = False

                    if not success:
                        logging.getLogger("console").debug(
                            "Process not successful, exiting"
                        )

                        # Let the group's other procs finish starting before
                        # stopping them: a subprocess cancelled while it starts
                        # can leave asyncio waiting on it forever (Python 3.11).
                        await asyncio.wait(
                            [asyncio.ensure_future(proc.wait_started()) for proc in procs],
                            timeout=10,
                        )

                        # process wants to exit
                        await self._exit_all()

                        # every proc has stopped once its task is done
                        await asyncio.wait(self._proc_tasks, timeout=30)
                        return

    async def _proc_killer(self, procs: list[Process]) -> None:
        """Proc killing task.

        This watches proc states and kills if the only remaining procs are flagged with
        stop_on_last_alive.

        Some procs (tbc-dropout-correct) do not support certain arguments (-s/-l) will
        run until finished. This is solved on POSIX systems by closing the pipe once the
        consumer is finished, but this does not work on NT systems. This ensures they do
        not keep running.
        """
        while not self._proc_error_event.is_set() and not self._stop_event.is_set():
            await asyncio.sleep(0.1)

            running = [proc for proc in procs if proc.state.running]
            has_run_count = sum(1 for proc in procs if proc.state.has_run)

            if not running:
                break

            if not has_run_count:
                continue

            if has_run_count == len(procs) and all(
                proc.wrapper.stop_on_last_alive for proc in running
            ):
                for proc in running:
                    logging.getLogger("console").debug(
                        f"Killing {proc.wrapper.process_name}:{proc.wrapper.tbc_type} "
                        f"as all other procs have ended"
                    )
                    await proc.stop()

                break

    def _print_wrappers(self) -> None:
        """Print wrapper details."""
        for idx, group in enumerate(self._procs):
            logging.getLogger("console").info(ansi.dim(f"Step {idx + 1}"))

            for wrapper in group.wrappers:
                # create a string showing ENV items
                env_variables = (
                    "".join(f"{k}={v} " for k, v in wrapper.env.items())
                    if wrapper.env is not None
                    else ""
                )

                tbc_type_str = (
                    f"({FlagHelper.get_flags_str(wrapper.tbc_type, '+')})"
                    if wrapper.tbc_type is not TBCType.NONE
                    else ""
                )

                logging.getLogger("console").info(
                    ansi.dim(f"{wrapper.process_name} {tbc_type_str}\n")
                    + f"{env_variables}{wrapper.command}\n"
                )

                # proc the post-fn command to show changes on the output
                wrapper.post_fn()

    def _print_completion_message(self) -> None:
        """Print completion message based on success/failure."""
        message_suffix = (
            f" at {strings.current_timestamp()[:-4]} "
            f"after {str(datetime.now() - self._start_time)[:-3]}"
        )

        # add concealments if they were returned
        if (concealments := self._state.export.concealments) is not None:
            message_suffix += f" with {concealments} dropout concealments"

        if self._proc_error_event.is_set():
            logging.getLogger("console").error(f"Export failed{message_suffix}.")

            if self._user_cancellation_event.is_set():
                logging.getLogger("console").error("Export cancelled by user.")
        else:
            logging.getLogger("console").info(
                ansi.success_color(f"\nExport finished{message_suffix}.")
            )

    async def _exit_all(self) -> None:
        """Exit all running procs."""
        self._proc_error_event.set()

        # exit running procs
        for proc in [proc for procs in self._procs.values() for proc in procs]:
            if proc.state.running:
                logging.getLogger("console").debug(
                    f"Stopping {proc.wrapper.process_name}"
                )

                await proc.stop()
