"""Restore the flags of a QuickTime timecode track FFmpeg has copied.

A MOV export gets its timecode track from a small QuickTime file written by
``tbc-export-metadata --timecode-mov`` (one sample per unbroken run of
timecode) that FFmpeg copies in with ``-c:d copy``. FFmpeg (7.1) keeps the
samples and their durations but writes the sample description again with its
flags cleared, so a drop-frame track would be read as non-drop: 01:00:00;00
becomes 00:59:56:12. The flags are four bytes at a fixed place in that
description, which this copies over from the source track.
"""

from __future__ import annotations

import struct
from typing import TYPE_CHECKING

if TYPE_CHECKING:
    from collections.abc import Iterator
    from pathlib import Path


def _boxes(data: bytes, start: int, end: int) -> Iterator[tuple[bytes, int, int]]:
    """Yield (type, content start, end) of the boxes in data[start:end]."""
    while start + 8 <= end:
        size, kind = struct.unpack_from(">I4s", data, start)
        if size < 8 or start + size > end:
            return
        yield kind, start + 8, start + size
        start += size


def _timecode_flags_offset(file_name: Path) -> int | None:  # noqa: C901
    """Return the file offset of the flags of the first timecode track."""
    with file_name.open("rb") as file:
        # the movie box is small; the media data beside it may not be
        position = 0
        while True:
            file.seek(position)
            header = file.read(16)
            if len(header) < 8:  # noqa: PLR2004
                return None
            size, kind = struct.unpack_from(">I4s", header)
            header_size = 8
            if size == 1 and len(header) == 16:  # noqa: PLR2004
                size = struct.unpack_from(">Q", header, 8)[0]
                header_size = 16
            if kind == b"moov":
                break
            if size < header_size:
                # a box that runs to the end of the file: no movie box after it
                return None
            position += size
        content = position + header_size
        file.seek(content)
        movie = file.read(size - header_size) if size else file.read()

    def find(kind: bytes, start: int, end: int) -> tuple[int, int] | None:
        return next(
            ((s, e) for k, s, e in _boxes(movie, start, end) if k == kind), None
        )

    for kind, start, end in _boxes(movie, 0, len(movie)):
        if kind != b"trak" or (media := find(b"mdia", start, end)) is None:
            continue
        handler = find(b"hdlr", *media)
        # handler: version/flags, component type, component subtype
        if handler is None or movie[handler[0] + 8 : handler[0] + 12] != b"tmcd":
            continue
        box = media
        for inner in (b"minf", b"stbl", b"stsd"):
            if (found := find(inner, *box)) is None:
                break
            box = found
        else:
            # version/flags, entry count; then the entry: size, format, six
            # reserved bytes, data reference index, four reserved bytes, flags
            if movie[box[0] + 12 : box[0] + 16] == b"tmcd":
                return content + box[0] + 28
    return None


def copy_timecode_flags(source: Path, target: Path) -> bool:
    """Give target's timecode track the flags of source's; True if it changed."""
    source_offset = _timecode_flags_offset(source)
    target_offset = _timecode_flags_offset(target)
    if source_offset is None or target_offset is None:
        return False

    with source.open("rb") as file:
        file.seek(source_offset)
        flags = file.read(4)
    with target.open("r+b") as file:
        file.seek(target_offset)
        if file.read(4) == flags:
            return False
        file.seek(target_offset)
        file.write(flags)
    return True
