from __future__ import annotations

import struct
from typing import TYPE_CHECKING

from tbc_video_export.common.mov_timecode import copy_timecode_flags

if TYPE_CHECKING:
    from pathlib import Path


def _box(kind: bytes, content: bytes, large: bool = False) -> bytes:
    if large:
        return struct.pack(">I4sQ", 1, kind, 16 + len(content)) + content
    return struct.pack(">I4s", 8 + len(content), kind) + content


def _track(handler: bytes, sample_format: bytes, flags: int) -> bytes:
    entry = struct.pack(">I4s6xHII", 34, sample_format, 1, 0, flags) + bytes(10)
    return _box(
        b"trak",
        _box(b"tkhd", bytes(84))
        + _box(
            b"mdia",
            _box(b"mdhd", bytes(24))
            + _box(b"hdlr", bytes(4) + b"mhlr" + handler + bytes(12))
            + _box(
                b"minf",
                _box(b"stbl", _box(b"stsd", struct.pack(">II", 0, 1) + entry)),
            ),
        ),
    )


def _flags(movie: bytes) -> list[int]:
    """Return the flags field of every 34-byte sample entry in the file."""
    return [
        struct.unpack_from(">I", movie, at + 20)[0]
        for at in range(len(movie) - 33)
        if movie[at : at + 4] == struct.pack(">I", 34)
        and movie[at + 4 : at + 8] in (b"tmcd", b"apch")
    ]


def test_copy_timecode_flags(tmp_path: Path) -> None:  # noqa: D103
    # the carrier tbc-export-metadata writes: a drop-frame timecode track
    source = tmp_path / "carrier.mov"
    source.write_bytes(
        _box(b"ftyp", b"qt  ")
        + _box(b"mdat", bytes(4))
        + _box(b"moov", _box(b"mvhd", bytes(100)) + _track(b"tmcd", b"tmcd", 3))
    )
    # the export: a video track first, the movie box after large media data,
    # and the copied timecode track with its flags cleared
    target = tmp_path / "export.mov"
    target.write_bytes(
        _box(b"ftyp", b"qt  ")
        + _box(b"wide", b"")
        + _box(b"mdat", bytes(4096), large=True)
        + _box(
            b"moov",
            _box(b"mvhd", bytes(100))
            + _track(b"vide", b"apch", 7)
            + _track(b"tmcd", b"tmcd", 0),
        )
    )

    assert copy_timecode_flags(source, target)
    assert _flags(target.read_bytes()) == [7, 3]
    # nothing left to change
    assert not copy_timecode_flags(source, target)


def test_copy_timecode_flags_without_a_timecode_track(tmp_path: Path) -> None:  # noqa: D103
    source = tmp_path / "carrier.mov"
    source.write_bytes(_box(b"moov", _track(b"tmcd", b"tmcd", 3)))
    target = tmp_path / "export.mov"
    content = _box(b"ftyp", b"qt  ") + _box(b"moov", _track(b"vide", b"apch", 7))
    target.write_bytes(content)

    assert not copy_timecode_flags(source, target)
    assert target.read_bytes() == content

    # not a QuickTime file at all
    target.write_bytes(b"\x1a\x45\xdf\xa3 matroska")
    assert not copy_timecode_flags(source, target)
