from __future__ import annotations

import asyncio
import sys
import time
from types import SimpleNamespace
from typing import TYPE_CHECKING
from unittest.mock import MagicMock

from tbc_video_export.common.enums import ProcessName, TBCType
from tbc_video_export.process.process import Process
from tbc_video_export.process.process_handler import ProcessHandler

if TYPE_CHECKING:
    from pathlib import Path

# A process that runs until it is killed
SLEEPER = [sys.executable, "-c", "import time; time.sleep(60)"]


def _state() -> MagicMock:
    state = MagicMock()
    state.opts.show_process_output = False
    state.opts.log_process_output = False
    return state


def _wrapper(command: list[str], name: ProcessName) -> SimpleNamespace:
    return SimpleNamespace(
        process_name=name,
        tbc_type=TBCType.COMBINED,
        command=SimpleNamespace(data=command),
        stdin=None,
        stdout=asyncio.subprocess.DEVNULL,
        stderr=asyncio.subprocess.PIPE,
        env=None,
        pipes=[],
        log_stdout=False,
        ignore_error=False,
        log_output=False,
        stop_on_last_alive=False,
    )


def _not_a_program(tmp_path: Path) -> str:
    """A file the tool search would accept that cannot be executed."""
    path = tmp_path / "tbc-dropout-correct"
    path.write_text("not a program\n")
    path.chmod(0o644)
    return str(path)


class _Group:
    consumable_pipes: list = []  # noqa: RUF012
    export_mode = None


def test_process_that_cannot_start_fails_without_raising(tmp_path: Path) -> None:  # noqa: D103
    async def run() -> tuple[Process, object]:
        proc = Process(
            _state(),
            asyncio.Event(),
            _wrapper([_not_a_program(tmp_path)], ProcessName.TBC_DROPOUT_CORRECT),
        )
        result = await proc.run()
        await asyncio.wait_for(proc.wait_started(), 1)
        return proc, result

    _, result = asyncio.run(run())

    assert result.errored
    assert result.ended
    assert not result.success


def test_handler_stops_the_group_when_a_tool_cannot_start(tmp_path: Path) -> None:  # noqa: D103
    # The chain's first tool cannot start while the others are starting; the
    # export must stop them and return rather than hang.
    async def run() -> tuple[ProcessHandler, list[Process], float]:
        state = _state()
        handler = ProcessHandler(state)
        procs = [
            Process(state, handler._stop_event, wrapper)  # noqa: SLF001
            for wrapper in (
                _wrapper([_not_a_program(tmp_path)], ProcessName.TBC_DROPOUT_CORRECT),
                _wrapper(SLEEPER, ProcessName.TBC_CHROMA_DECODER),
                _wrapper(SLEEPER, ProcessName.FFMPEG),
            )
        ]
        handler._procs = {_Group(): procs}  # type: ignore[dict-item]  # noqa: SLF001

        start = time.monotonic()
        await asyncio.wait_for(handler._run_procs(), 20)  # noqa: SLF001
        return handler, procs, time.monotonic() - start

    handler, procs, elapsed = asyncio.run(run())

    assert elapsed < 10
    assert handler._proc_error_event.is_set()  # noqa: SLF001
    assert all(task.done() for task in handler._proc_tasks)  # noqa: SLF001
    assert procs[0].state.errored
    # the sleepers were stopped, not left to run out their 60 s
    assert all(proc.state.ended and not proc.state.success for proc in procs[1:])
