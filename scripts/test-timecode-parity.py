#!/usr/bin/env python3
"""Check that the two start-timecode implementations agree.

The rules that turn per-field VITC into a per-frame timecode exist twice:
TimecodeStream in C++ (tbc-export-metadata --timecode-csv / --ffmetadata) and
TBCJsonHelper.get_timecode in tbc-video-export. Which one an export uses
depends on --export-metadata, so they must give the same answer.

This builds captures' worth of randomly damaged VITC (unread fields, misreads,
repeated pictures, cuts, holes, drop-frame, fields paired across two pictures)
and compares the two frame by frame.
"""

from __future__ import annotations

import argparse
import csv
import json
import random
import subprocess
import sys
import tempfile
from pathlib import Path

SKIP_EXIT_CODE = 77
DROP_FRAME_DAY = 17982 * 6 * 24
CAPTURES = 40
FRAMES = 600
SAMPLED_FRAMES = 60


def vitc_data(count: int, rate: int, drop: bool) -> list[int]:
    """Return the eight raw VITC groups for a frame count."""
    if drop:
        count %= DROP_FRAME_DAY
        ten_minutes, remainder = divmod(count, 17982)
        count += 18 * ten_minutes
        if remainder >= 2:
            count += 2 * ((remainder - 2) // 1798)
    number = count % rate
    second = count // rate % 60
    minute = count // (rate * 60) % 60
    hour = count // (rate * 3600) % 24
    return [
        number % 10,
        number // 10 | (4 if drop else 0),
        second % 10,
        second // 10,
        minute % 10,
        minute // 10,
        hour % 10,
        hour // 10,
    ]


def build_capture(seed: int) -> dict:
    """Return TBC metadata whose fields carry randomly damaged VITC."""
    rng = random.Random(seed)
    system = "NTSC" if seed % 2 else "PAL"
    rate = 30 if system == "NTSC" else 25
    fields: list[dict] = [
        {"isFirstField": index % 2 == 0, "seqNo": index + 1}
        for index in range(FRAMES * 2)
    ]

    drop = rate == 30 and rng.random() < 0.5
    count = rng.randrange(0, 24 * 3600 * 25)
    straddled = rng.random() < 0.25
    read_chance = rng.choice([1.0, 0.9, 0.5, 0.15, 0.03])
    unread_head = rng.choice([0, 0, 7, 60])

    frame = 0
    while frame < FRAMES:
        stretch = rng.choice([5, 20, 80, 300, FRAMES])
        if rng.random() < 0.3:
            # a cut to an unrelated timecode
            count = rng.randrange(0, 24 * 3600 * 25)
            if rate == 30:
                drop = rng.random() < 0.5
        hole = rng.random() < 0.3
        for _ in range(stretch):
            if frame >= FRAMES:
                break
            for which in (0, 1):
                if frame < unread_head or hole or rng.random() > read_chance:
                    continue
                value = count + (1 if (straddled and which == 1) else 0)
                if rng.random() < 0.01:
                    value = rng.randrange(0, 24 * 3600 * 25)  # a misread
                if rng.random() < 0.01:
                    value = count - 1  # a repeated picture
                fields[frame * 2 + which]["vitc"] = {
                    "vitcData": vitc_data(value, rate, drop)
                }
            frame += 1
            count += 1

    return {
        "videoParameters": {"system": system, "numberOfSequentialFields": FRAMES * 2},
        "fields": fields,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--build", required=True, help="CMake build directory path")
    parser.add_argument("--source", required=True, help="Source tree root path")
    args = parser.parse_args()

    build_dir = Path(args.build).resolve()
    source_dir = Path(args.source).resolve()

    export_tool = next(
        (
            candidate
            for candidate in (
                build_dir / "bin" / "tbc-export-metadata",
                build_dir / "bin" / "tbc-export-metadata.exe",
            )
            if candidate.is_file()
        ),
        None,
    )
    if export_tool is None:
        print("SKIP: tbc-export-metadata binary not found in build/bin.")
        return SKIP_EXIT_CODE

    sys.path.insert(0, str(source_dir / "src" / "tbc-video-export" / "src"))
    from tbc_video_export.common.tbc_json_helper import TBCJsonHelper

    mismatches = 0
    compared = 0
    with_timecode = 0
    with tempfile.TemporaryDirectory(prefix="timecode-parity-") as work:
        for seed in range(CAPTURES):
            metadata = build_capture(seed)
            metadata_path = Path(work) / f"capture-{seed}.tbc.json"
            csv_path = Path(work) / f"capture-{seed}.csv"
            metadata_path.write_text(json.dumps(metadata), encoding="utf-8")

            result = subprocess.run(
                [
                    str(export_tool),
                    "--quiet",
                    "--timecode-csv",
                    str(csv_path),
                    str(metadata_path),
                ],
                check=False,
                capture_output=True,
                text=True,
            )
            if result.returncode != 0 or not csv_path.is_file():
                print(
                    f"FAIL: tbc-export-metadata failed on capture {seed}:\n"
                    f"{result.stderr}",
                    file=sys.stderr,
                )
                return 1

            with csv_path.open(encoding="utf-8", newline="") as csv_file:
                rows = list(csv.DictReader(csv_file))
            if len(rows) != FRAMES:
                print(
                    f"FAIL: capture {seed}: {len(rows)} CSV rows for {FRAMES} frames",
                    file=sys.stderr,
                )
                return 1
            if any(row["timecode"] for row in rows):
                with_timecode += 1

            helper = TBCJsonHelper(None, json.dumps(metadata))
            frames = random.Random(seed).sample(range(FRAMES), SAMPLED_FRAMES)
            for frame in sorted({0, FRAMES - 1, *frames}):
                expected = rows[frame]["timecode"] or "00:00:00:00"
                actual = helper.get_timecode(frame + 1)
                compared += 1
                if expected != actual:
                    mismatches += 1
                    print(
                        f"FAIL: capture {seed} ({metadata['videoParameters']['system']}) "
                        f"frame {frame + 1}: tbc-export-metadata {expected}, "
                        f"tbc-video-export {actual}",
                        file=sys.stderr,
                    )

    # Guard against the generator going quiet: most captures must have timecode
    if with_timecode < CAPTURES // 2:
        print(
            f"FAIL: only {with_timecode} of {CAPTURES} captures had any timecode",
            file=sys.stderr,
        )
        return 1

    print(
        f"{compared} frames of {CAPTURES} captures compared "
        f"({with_timecode} with timecode), {mismatches} mismatches"
    )
    return 1 if mismatches else 0


if __name__ == "__main__":
    sys.exit(main())
