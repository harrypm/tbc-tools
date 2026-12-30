#!/usr/bin/env python3
"""Draw the tbc-chroma-encoder application icon.

tbc-analyse's icon with a new picture on its screen: colour bars above the
composite waveform of one line of them (sync, burst, and each 75% bar's
luma step with its chroma envelope, under its bar), in the colours of
tbc-analyse's own screen. The monitor is tbc-analyse's, pixel for pixel, at
each of its sizes (16, 32, 64, 128 and 256 pixels); only the screen is
drawn here. The 256 pixel screen is drawn at 128 and doubled, as
tbc-analyse's is.

Reads ../../../tbc-analyse/Graphics/<size>-analyse.png (relative to this
script) and writes <size>-encoder.png and appicon.ico (every size, as PNG
images) beside this script, or into --out. Python 3 standard library only.

    python3 make_icon.py [--out DIR] [--preview FILE]

--preview also writes tbc-analyse's icon and this one side by side at every
size, enlarged, to look at.
"""

import argparse
import os
import struct
import zlib
from collections import Counter

HERE = os.path.dirname(os.path.abspath(__file__))
ANALYSE = os.path.join(HERE, '..', '..', '..', 'tbc-analyse', 'Graphics')
SIZES = (16, 32, 64, 128, 256)

# tbc-analyse's screen colours (R, G, B, A)
SCREEN = (64, 64, 64, 255)
GRATICULE = (196, 196, 196, 255)
TRACE = (109, 189, 109, 255)
ENVELOPE = (168, 221, 154, 255)

# The bars, left to right, and their 75% composite levels in IRE (luma, and
# the chroma's half amplitude around it)
BARS = [
    ((236, 236, 236, 255), 75.0, 0.0),   # white
    ((238, 226, 44, 255), 66.5, 33.4),   # yellow
    ((44, 214, 226, 255), 52.6, 47.3),   # cyan
    ((52, 204, 72, 255), 44.1, 44.2),    # green
    ((216, 62, 212, 255), 31.0, 44.2),   # magenta
    ((228, 52, 52, 255), 22.4, 47.3),    # red
    ((54, 74, 228, 255), 8.6, 33.4),     # blue
]
IRE_TOP = 100.0     # top row of the waveform
IRE_BOTTOM = -40.0  # bottom row: sync tip


def read_png(path):
    """8-bit, non-interlaced PNG -> (width, height, rows of RGBA tuples)."""
    data = open(path, 'rb').read()
    if data[:8] != b'\x89PNG\r\n\x1a\n':
        raise ValueError('%s: not a PNG file' % path)
    pos, idat, palette, trns = 8, b'', None, None
    while pos < len(data):
        length, kind = struct.unpack('>I4s', data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + length]
        if kind == b'IHDR':
            width, height, depth, ctype, _, _, interlace = struct.unpack('>IIBBBBB', body)
        elif kind == b'PLTE':
            palette = [tuple(body[i:i + 3]) for i in range(0, len(body), 3)]
        elif kind == b'tRNS':
            trns = body
        elif kind == b'IDAT':
            idat += body
        pos += 12 + length
    if depth != 8 or interlace:
        raise ValueError('%s: only 8-bit, non-interlaced PNG files are read' % path)
    channels = {6: 4, 2: 3, 3: 1, 4: 2, 0: 1}[ctype]
    raw = zlib.decompress(idat)
    stride = width * channels
    rows, prev, i = [], bytearray(stride), 0
    for _ in range(height):
        kind, line = raw[i], bytearray(raw[i + 1:i + 1 + stride])
        i += 1 + stride
        for x in range(stride):
            a = line[x - channels] if x >= channels else 0
            b = prev[x]
            c = prev[x - channels] if x >= channels else 0
            if kind == 1:
                line[x] = (line[x] + a) & 255
            elif kind == 2:
                line[x] = (line[x] + b) & 255
            elif kind == 3:
                line[x] = (line[x] + (a + b) // 2) & 255
            elif kind == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[x] = (line[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        rows.append(bytes(line))
        prev = line
    out = []
    for line in rows:
        row = []
        for x in range(width):
            v = line[x * channels:(x + 1) * channels]
            if ctype == 6:
                row.append(tuple(v))
            elif ctype == 2:
                row.append(tuple(v) + (255,))
            elif ctype == 3:
                row.append(palette[v[0]] + ((trns[v[0]] if trns and v[0] < len(trns) else 255),))
            elif ctype == 4:
                row.append((v[0], v[0], v[0], v[1]))
            else:
                row.append((v[0], v[0], v[0], 255))
        out.append(row)
    return width, height, out


def png(rows):
    raw = b''.join(b'\x00' + b''.join(bytes(p) for p in line) for line in rows)

    def chunk(kind, data):
        body = kind + data
        return struct.pack('>I', len(data)) + body + struct.pack('>I', zlib.crc32(body) & 0xFFFFFFFF)

    header = struct.pack('>IIBBBBB', len(rows[0]), len(rows), 8, 6, 0, 0, 0)
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', header)
            + chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b''))


def ico(images):
    """images: [(size, png bytes)] -> .ico bytes with PNG images."""
    out = struct.pack('<HHH', 0, 1, len(images))
    offset = 6 + 16 * len(images)
    data = b''
    for size, image in images:
        out += struct.pack('<BBBBHHII', size % 256, size % 256, 0, 0, 1, 32, len(image), offset)
        offset += len(image)
        data += image
    return out + data


def on_screen(p):
    """A pixel of tbc-analyse's screen: its background, its green trace, or
    its light grey graticule (the bezel's greys are darker)."""
    r, g, b, a = p
    return p == SCREEN or (a == 255 and g - max(r, b) >= 20) or (a == 255 and r == g == b >= 190)


def find_screen(px, size):
    """The screen of tbc-analyse's monitor: x0, y0, x1, y1 (ends excluded),
    the edges where most rows and columns of the screen start and end."""
    left, right, top, bottom = Counter(), Counter(), Counter(), Counter()
    for y in range(size):
        xs = [x for x in range(size) if on_screen(px[y][x])]
        if len(xs) > size // 3:
            left[xs[0]] += 1
            right[xs[-1]] += 1
    for x in range(size):
        ys = [y for y in range(size) if on_screen(px[y][x])]
        if len(ys) > size // 3:
            top[ys[0]] += 1
            bottom[ys[-1]] += 1
    return (left.most_common(1)[0][0], top.most_common(1)[0][0],
            right.most_common(1)[0][0] + 1, bottom.most_common(1)[0][0] + 1)


def split(total, parts):
    """Integer widths for 'parts' columns sharing 'total' pixels."""
    return [(i + 1) * total // parts - i * total // parts for i in range(parts)]


def draw_screen(width, height):
    """The picture for a screen of width x height pixels: rows of RGBA."""
    px = [[SCREEN] * width for _ in range(height)]

    def rect(x0, y0, x1, y1, colour):
        for y in range(max(y0, 0), min(y1, height)):
            for x in range(max(x0, 0), min(x1, width)):
                px[y][x] = colour

    tiny = height < 12
    blank = max(2, (width + 3) // 6)   # blanking at the left: sync and burst
    margin = 0 if tiny else max(1, (height + 17) // 34)
    bars_y0 = margin
    bars_y1 = bars_y0 + (3 if tiny else (height * 2 + 2) // 5)
    wave_y0 = bars_y1 + (1 if tiny else margin)
    wave_y1 = height - margin
    rows = wave_y1 - wave_y0

    def row(ire):
        if tiny:  # four rows: the bars' levels only
            return wave_y0 + min(rows - 1, max(0, int(round((75.0 - ire) / 22.0))))
        r = int(round((IRE_TOP - ire) / (IRE_TOP - IRE_BOTTOM) * (rows - 1)))
        return wave_y0 + min(max(r, 0), rows - 1)

    # Bars
    columns = []
    x = blank
    for (colour, luma, chroma), w in zip(BARS, split(width - blank, len(BARS))):
        rect(x, bars_y0, x + w, bars_y1, colour)
        columns.append((x, x + w, luma, chroma))
        x += w

    # Graticule: peak white and blanking level
    if not tiny:
        for ire in (IRE_TOP, 0.0):
            rect(0, row(ire), width, row(ire) + 1, GRATICULE)

    # Chroma envelopes (and the burst), then the trace over them
    sync_x0 = max(1, blank // 8)
    sync_x1 = sync_x0 + max(1, (blank * 3) // 8)
    burst_x0 = sync_x1 + max(1, blank // 8)
    burst_x1 = blank - (1 if blank >= 6 else 0)
    if not tiny and burst_x1 > burst_x0:
        rect(burst_x0, row(20.0), burst_x1, row(-20.0) + 1, ENVELOPE)
    for x0, x1, luma, chroma in columns:
        if chroma > 0:
            if tiny:
                rect(x0, row(luma) - 1, x1, row(luma) + 2, ENVELOPE)
            else:
                rect(x0, row(luma + chroma), x1, row(luma - chroma) + 1, ENVELOPE)

    def trace_h(x0, x1, r):
        rect(x0, r, x1, r + 1, TRACE)

    def trace_v(x, r0, r1):
        rect(x, min(r0, r1), x + 1, max(r0, r1) + 1, TRACE)

    blank_row = row(0.0)
    if tiny:
        trace_h(0, blank, blank_row)
    else:
        sync_row = row(IRE_BOTTOM)
        trace_h(0, sync_x0, blank_row)
        trace_v(sync_x0, blank_row, sync_row)
        trace_h(sync_x0, sync_x1, sync_row)
        trace_v(sync_x1 - 1, sync_row, blank_row)
        trace_h(sync_x1, blank, blank_row)
    previous = blank_row
    for x0, x1, luma, chroma in columns:
        level = row(luma)
        trace_v(x0, previous, level)
        trace_h(x0, x1, level)
        previous = level
    return px


def icon(size):
    """tbc-analyse's icon at this size, with the encoder's screen."""
    width, height, px = read_png(os.path.join(ANALYSE, '%d-analyse.png' % size))
    if (width, height) != (size, size):
        raise ValueError('%d-analyse.png is %dx%d' % (size, width, height))
    x0, y0, x1, y1 = find_screen(px, size)
    w, h = x1 - x0, y1 - y0
    if size == 256:
        half = draw_screen(w // 2, h // 2)
        screen = [[half[y // 2][min(x // 2, w // 2 - 1)] for x in range(w)] for y in range(min(h, 2 * len(half)))]
        screen += [[SCREEN] * w] * (h - len(screen))
    else:
        screen = draw_screen(w, h)
    # Rounded corners (128 and 256): the bezel's pixels inside the
    # rectangle stay as they are
    corner = 0 if size < 128 else size // 32
    out = [list(line) for line in px]
    for y in range(h):
        for x in range(w):
            original = px[y0 + y][x0 + x]
            near_corner = min(x, w - 1 - x) < corner and min(y, h - 1 - y) < corner
            if near_corner and original != SCREEN and original[0] == original[1] == original[2]:
                continue
            out[y0 + y][x0 + x] = screen[y][x]
    return out, (x0, y0, x1, y1)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('--out', default=HERE)
    parser.add_argument('--preview', help="also write tbc-analyse's icon and this one side by side")
    args = parser.parse_args()

    images = {}
    for size in SIZES:
        images[size], screen = icon(size)
        print('%3d px: screen x %d-%d, y %d-%d' % (size, screen[0], screen[2] - 1, screen[1], screen[3] - 1))
    encoded = {size: png(rows) for size, rows in images.items()}
    for size, data in encoded.items():
        with open(os.path.join(args.out, '%d-encoder.png' % size), 'wb') as f:
            f.write(data)
    with open(os.path.join(args.out, 'appicon.ico'), 'wb') as f:
        f.write(ico(sorted(encoded.items())))

    if args.preview:
        # Two rows (tbc-analyse's, then this one), every size enlarged to
        # 256 pixels, on a light and a dark background
        tile = 272
        sheet = [[(255, 255, 255, 255)] * (tile * len(SIZES) * 2) for _ in range(tile * 2)]
        for col, size in enumerate(SIZES):
            factor = 256 // size
            analyse = read_png(os.path.join(ANALYSE, '%d-analyse.png' % size))[2]
            for r, rows in enumerate((analyse, images[size])):
                for band, bg in enumerate(((236, 236, 236, 255), (40, 40, 44, 255))):
                    ox, oy = (col * 2 + band) * tile, r * tile
                    for y in range(tile):
                        for x in range(tile):
                            sheet[oy + y][ox + x] = bg
                    for y in range(256):
                        for x in range(256):
                            p = rows[y // factor][x // factor]
                            if p[3] == 255:
                                sheet[oy + 8 + y][ox + 8 + x] = p
                            elif p[3]:
                                a = p[3] / 255.0
                                sheet[oy + 8 + y][ox + 8 + x] = tuple(int(p[i] * a + bg[i] * (1 - a)) for i in range(3)) + (255,)
        with open(args.preview, 'wb') as f:
            f.write(png(sheet))


if __name__ == '__main__':
    main()
