#!/usr/bin/env python3
"""Draws the match HUD's original icons as white lossless WebP files with coverage in alpha.

Every icon is a union and difference of simple shapes in a 16x16 unit square, rendered with 8x8 supersampling
at 1x (16 pixels) and 2x (32 pixels). The client tints them at draw time, like the killfeed icons. Run from the
repository root; it needs Python 3.9+ and cwebp on PATH.
"""

import argparse
import math
import pathlib
import struct
import subprocess
import tempfile
import zlib

UNITS = 16
SUPERSAMPLE = 8
SCALES = {"": 1, "2x": 2}


def circle(cx, cy, r):
    return lambda x, y: (x - cx) ** 2 + (y - cy) ** 2 <= r * r


def ring(cx, cy, outer, inner):
    return lambda x, y: inner * inner <= (x - cx) ** 2 + (y - cy) ** 2 <= outer * outer


def ellipse(cx, cy, rx, ry):
    return lambda x, y: ((x - cx) / rx) ** 2 + ((y - cy) / ry) ** 2 <= 1


def rect(x0, y0, x1, y1):
    return lambda x, y: x0 <= x <= x1 and y0 <= y <= y1


def rounded(x0, y0, x1, y1, r):
    def inside(x, y):
        if not (x0 <= x <= x1 and y0 <= y <= y1):
            return False
        nx = min(max(x, x0 + r), x1 - r)
        ny = min(max(y, y0 + r), y1 - r)
        return (x - nx) ** 2 + (y - ny) ** 2 <= r * r
    return inside


def capsule(ax, ay, bx, by, r):
    dx = bx - ax
    dy = by - ay
    length = dx * dx + dy * dy

    def inside(x, y):
        t = 0.0 if length == 0 else max(0.0, min(1.0, ((x - ax) * dx + (y - ay) * dy) / length))
        px = ax + t * dx
        py = ay + t * dy
        return (x - px) ** 2 + (y - py) ** 2 <= r * r
    return inside


def polygon(points):
    def inside(x, y):
        result = False
        j = len(points) - 1
        for i, (xi, yi) in enumerate(points):
            xj, yj = points[j]
            if (yi > y) != (yj > y) and x < (xj - xi) * (y - yi) / (yj - yi) + xi:
                result = not result
            j = i
        return result
    return inside


def star(cx, cy, outer, inner, points, rotation=-math.pi / 2):
    vertices = []
    for i in range(points * 2):
        radius = outer if i % 2 == 0 else inner
        angle = rotation + i * math.pi / points
        vertices.append((cx + radius * math.cos(angle), cy + radius * math.sin(angle)))
    return polygon(vertices)


def union(*shapes):
    return lambda x, y: any(shape(x, y) for shape in shapes)


def minus(shape, *holes):
    return lambda x, y: shape(x, y) and not any(hole(x, y) for hole in holes)


# Counter-terrorist side: a shield with a chevron cut through it.
CT = minus(
    polygon([(2, 1.5), (14, 1.5), (14, 8), (8, 14.8), (2, 8)]),
    polygon([(4.2, 5.2), (8, 8.4), (11.8, 5.2), (11.8, 7.4), (8, 10.6), (4.2, 7.4)]),
)

# Terrorist side: a balaclava with one eye slit, the mask the terrorist models wear.
T = minus(
    union(ellipse(8, 7.2, 5.6, 6.4), rounded(4.4, 10, 11.6, 15.4, 2.2)),
    rounded(3.2, 5.6, 12.8, 8.6, 1.5),
)

# Planted bomb: three charges strapped together under a timer band with three digits.
C4 = union(
    minus(
        union(
            rounded(1.4, 2.4, 5.0, 15.2, 1.6),
            rounded(6.2, 2.4, 9.8, 15.2, 1.6),
            rounded(11.0, 2.4, 14.6, 15.2, 1.6),
        ),
        rect(0, 6.4, 16, 11.6),
    ),
    minus(rounded(0.8, 7.0, 15.2, 11.0, 0.8), rect(4.0, 7.8, 12.0, 10.2)),
    rect(4.9, 8.5, 6.3, 9.5),
    rect(7.3, 8.5, 8.7, 9.5),
    rect(9.7, 8.5, 11.1, 9.5),
)

# Defuse kit: crossed wire cutters with round grips.
DEFUSE = union(
    capsule(3.2, 3.2, 11.5, 11.5, 1.1),
    capsule(12.8, 3.2, 4.5, 11.5, 1.1),
    ring(3.6, 12.4, 2.6, 1.2),
    ring(12.4, 12.4, 2.6, 1.2),
    circle(8, 7.4, 1.6),
)

# A player: a large head over broad shoulders, so it still reads at the alive pips' 10 pixels.
PLAYER = union(
    circle(8, 4.4, 3.6),
    minus(rounded(1.6, 9.2, 14.4, 20, 5.6), rect(0, 16, 16, 20)),
)

# A dead player or a zombie: a skull with hollow eyes and a jaw.
SKULL = minus(
    union(circle(8, 7, 6.2), rounded(4.8, 10, 11.2, 15, 1.2)),
    circle(5.6, 7.6, 1.7),
    circle(10.4, 7.6, 1.7),
    polygon([(8, 9.6), (7, 11.6), (9, 11.6)]),
    rect(6.6, 13, 7.2, 15.2),
    rect(8.8, 13, 9.4, 15.2),
)

# A countdown: a stopwatch face with a crown and a hand.
CLOCK = union(
    ring(8, 9, 6.4, 4.8),
    rect(6.6, 0.6, 9.4, 2),
    rect(7.5, 1.6, 8.5, 3),
    capsule(8, 9, 8, 5.6, 0.75),
    capsule(8, 9, 10.4, 10.6, 0.75),
)

# A highlight: a five-point star.
STAR = star(8, 8.6, 7.6, 3.2, 5)

ICONS = {
    "ct": CT,
    "t": T,
    "c4": C4,
    "defuse": DEFUSE,
    "player": PLAYER,
    "skull": SKULL,
    "clock": CLOCK,
    "star": STAR,
}


def render(shape, size):
    step = UNITS / size
    rows = []
    for py in range(size):
        row = bytearray()
        for px in range(size):
            covered = 0
            for sy in range(SUPERSAMPLE):
                y = (py + (sy + 0.5) / SUPERSAMPLE) * step
                for sx in range(SUPERSAMPLE):
                    x = (px + (sx + 0.5) / SUPERSAMPLE) * step
                    covered += shape(x, y)
            alpha = round(255 * covered / (SUPERSAMPLE * SUPERSAMPLE))
            row += bytes((255, 255, 255, alpha))
        rows.append(bytes(row))
    return rows


def write_png(path, size, rows):
    def chunk(kind, data):
        payload = kind + data
        return struct.pack(">I", len(data)) + payload + struct.pack(">I", zlib.crc32(payload) & 0xFFFFFFFF)

    bit_depth = 8
    rgba = 6
    header = struct.pack(">IIBBBBB", size, size, bit_depth, rgba, 0, 0, 0)
    raw = b"".join(b"\x00" + row for row in rows)
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(raw, 9)) +
                     chunk(b"IEND", b""))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", default="src/deploy/hud/cstrike/gfx/cse_hud",
                        help="folder that receives <name>.webp and 2x/<name>.webp")
    arguments = parser.parse_args()
    output = pathlib.Path(arguments.output)
    with tempfile.TemporaryDirectory() as scratch:
        for folder, scale in SCALES.items():
            target = output / folder
            target.mkdir(parents=True, exist_ok=True)
            size = UNITS * scale
            for name, shape in ICONS.items():
                png = pathlib.Path(scratch) / f"{name}-{scale}.png"
                write_png(png, size, render(shape, size))
                subprocess.run(["cwebp", "-quiet", "-lossless", "-exact", "-z", "9", str(png), "-o",
                                str(target / f"{name}.webp")], check=True)


if __name__ == "__main__":
    main()
