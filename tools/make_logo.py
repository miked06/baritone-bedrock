#!/usr/bin/env python3
"""Generate the Baritone Bedrock application logo.

The logo is an isometric bedrock cube with a golden path winding across its
top and down the front face.  Everything is rendered from scratch with a tiny
software rasterizer and encoded with only the Python standard library, so the
build is deterministic and does not need Pillow or an image editor.

Outputs:
    apps/logo.ico   16, 24, 32, 48, 64, 128 and 256 px Windows icon
    apps/logo.png   256 px preview (skip with --no-png)

Run from anywhere:
    python tools/make_logo.py
"""

from __future__ import annotations

import argparse
import math
import struct
import zlib
from pathlib import Path
from typing import Callable, Iterable, Sequence

Point = tuple[float, float]
RGB = tuple[int, int, int]

SIZES = (16, 24, 32, 48, 64, 128, 256)
PNG_SIZES = frozenset({256})  # PNG is only recommended for the 256 px frame
PREVIEW_SIZE = 256

REPO_ROOT = Path(__file__).resolve().parent.parent
DEFAULT_ICO = REPO_ROOT / "apps" / "logo.ico"
DEFAULT_PNG = REPO_ROOT / "apps" / "logo.png"


# ---------------------------------------------------------------------------
# Isometric geometry, in normalized icon coordinates (0..1, y pointing down)
# ---------------------------------------------------------------------------

T: Point = (0.500, 0.105)  # top corner of the cube
R: Point = (0.895, 0.315)  # right corner of the top face
B: Point = (0.500, 0.525)  # front corner where the three visible faces meet
L: Point = (0.105, 0.315)  # left corner of the top face

L2: Point = (0.105, 0.685)  # bottom of the left edge
B2: Point = (0.500, 0.895)  # bottom of the front edge
R2: Point = (0.895, 0.685)  # bottom of the right edge

TOP_FACE = (T, R, B, L)
LEFT_FACE = (L, B, B2, L2)
RIGHT_FACE = (B, R, R2, B2)
CUBE_BOTTOM = B2

# A golden trail that enters the top face from the left, winds to the front
# corner and continues down the front-left face.
TOP_PATH: tuple[Point, ...] = (
    (0.180, 0.330),
    (0.265, 0.362),
    (0.350, 0.345),
    (0.435, 0.386),
    (0.472, 0.458),
    (0.500, 0.525),
)
LEFT_PATH: tuple[Point, ...] = (
    (0.500, 0.525),
    (0.462, 0.600),
    (0.482, 0.668),
    (0.424, 0.728),
    (0.446, 0.798),
    (0.400, 0.826),
)

# Jagged cracks carved into the bedrock, one list per face.  They are clipped
# to the face polygon, so endpoints may sit right on an edge.
CRACKS: dict[str, tuple[tuple[Point, ...], ...]] = {
    "top": (
        ((0.300, 0.250), (0.336, 0.283), (0.322, 0.317), (0.366, 0.340)),
        ((0.600, 0.202), (0.636, 0.242), (0.616, 0.278), (0.654, 0.303)),
        ((0.698, 0.318), (0.724, 0.347), (0.706, 0.377)),
        ((0.590, 0.438), (0.618, 0.414)),
        ((0.432, 0.300), (0.456, 0.279), (0.447, 0.258)),
    ),
    "left": (
        ((0.166, 0.390), (0.226, 0.462), (0.206, 0.535), (0.266, 0.593)),
        ((0.388, 0.574), (0.338, 0.641), (0.356, 0.699), (0.314, 0.760)),
        ((0.196, 0.626), (0.250, 0.660), (0.238, 0.702)),
        ((0.300, 0.520), (0.320, 0.548), (0.306, 0.570)),
    ),
    "right": (
        ((0.556, 0.636), (0.610, 0.592), (0.668, 0.620), (0.724, 0.572)),
        ((0.790, 0.386), (0.754, 0.440), (0.784, 0.486)),
        ((0.584, 0.748), (0.630, 0.784), (0.686, 0.748)),
        ((0.676, 0.470), (0.706, 0.492), (0.696, 0.520)),
    ),
}

# ---------------------------------------------------------------------------
# Palette
# ---------------------------------------------------------------------------

OUTLINE: RGB = (18, 20, 24)
INNER_EDGE: RGB = (25, 28, 33)
RIM_LIGHT: RGB = (191, 197, 204)

PATH_OUTLINE: RGB = (58, 35, 12)
PATH_BODY: RGB = (231, 158, 52)
PATH_BODY_TOP: RGB = (244, 176, 66)
PATH_BODY_LOW: RGB = (214, 132, 38)
PATH_HIGHLIGHT: RGB = (255, 220, 128)

# Per-face colors from darkest to lightest: (pit, dark, mid, light, chip).
FACE_PALETTES: dict[str, tuple[RGB, RGB, RGB, RGB, RGB]] = {
    "top": ((32, 36, 41), (62, 67, 74), (108, 114, 121), (166, 172, 180), (218, 223, 229)),
    "left": ((18, 20, 24), (36, 40, 45), (71, 77, 84), (114, 120, 127), (158, 164, 171)),
    "right": ((11, 13, 15), (24, 27, 31), (50, 55, 61), (84, 90, 97), (120, 126, 133)),
}


# ---------------------------------------------------------------------------
# Deterministic noise / bedrock texture
# ---------------------------------------------------------------------------

GRID_N = 128


def _hash2(ix: int, iy: int, seed: int) -> float:
    n = (ix * 374761393 + iy * 668265263 + seed * 1442695041) & 0xFFFFFFFF
    n = ((n ^ (n >> 13)) * 1274126177) & 0xFFFFFFFF
    n ^= n >> 16
    return n / 4294967295.0


def _value_noise(x: float, y: float, seed: int) -> float:
    x0 = math.floor(x)
    y0 = math.floor(y)
    fx = x - x0
    fy = y - y0
    ux = fx * fx * (3.0 - 2.0 * fx)
    uy = fy * fy * (3.0 - 2.0 * fy)
    a = _hash2(x0, y0, seed)
    b = _hash2(x0 + 1, y0, seed)
    c = _hash2(x0, y0 + 1, seed)
    d = _hash2(x0 + 1, y0 + 1, seed)
    return (a + (b - a) * ux) * (1.0 - uy) + (c + (d - c) * ux) * uy


class _Lcg:
    """Tiny deterministic 32-bit generator so every machine draws the same logo."""

    def __init__(self, seed: int) -> None:
        self.state = seed & 0xFFFFFFFF

    def next_float(self) -> float:
        self.state = (self.state * 1664525 + 1013904223) & 0xFFFFFFFF
        return self.state / 4294967296.0


def _make_grid(seed: int) -> list[float]:
    """Chunky Voronoi rock texture in face-local (u, v) coordinates.

    Each cell gets a random bedrock gray, and the borders between cells are
    pushed dark, which gives the cracked, mosaic-like look of Minecraft
    bedrock without drawing hundreds of individual pixels.
    """
    rng = _Lcg(seed)
    cells = 8
    sites: list[tuple[float, float, float]] = []
    for gy in range(cells):
        for gx in range(cells):
            u = (gx + 0.5 + (rng.next_float() - 0.5) * 0.86) / cells
            v = (gy + 0.5 + (rng.next_float() - 0.5) * 0.86) / cells
            tone = 0.03 + 0.74 * (rng.next_float() ** 1.30)
            sites.append((u, v, tone))

    n = GRID_N
    grid = [0.0] * (n * n)
    inv = 1.0 / (n - 1)
    edge_width = 0.022
    for y in range(n):
        v = y * inv
        row = y * n
        for x in range(n):
            u = x * inv
            f1 = 1e9
            f2 = 1e9
            tone = 0.0
            for su, sv, st in sites:
                du = u - su
                dv = v - sv
                d = du * du + dv * dv
                if d < f1:
                    f2 = f1
                    f1 = d
                    tone = st
                elif d < f2:
                    f2 = d
            edge = math.sqrt(f2) - math.sqrt(f1)
            border = min(1.0, edge / edge_width)
            border = border * border * (3.0 - 2.0 * border)
            grain = (_value_noise(u * 38.0, v * 38.0, seed + 71) - 0.5) * 0.24
            grain += (_value_noise(u * 17.0, v * 17.0, seed + 173) - 0.5) * 0.12
            value = tone * (0.28 + 0.72 * border) + grain
            if value < 0.0:
                value = 0.0
            elif value > 1.0:
                value = 1.0
            grid[row + x] = value
    return grid


_GRIDS: dict[str, list[float]] | None = None


def _grids() -> dict[str, list[float]]:
    global _GRIDS
    if _GRIDS is None:
        _GRIDS = {
            "top": _make_grid(1337),
            "left": _make_grid(7331),
            "right": _make_grid(4242),
        }
    return _GRIDS


def _sample_grid(grid: list[float], u: float, v: float) -> float:
    n = GRID_N
    x = min(max(u, 0.0), 1.0) * (n - 1)
    y = min(max(v, 0.0), 1.0) * (n - 1)
    x0 = int(x)
    y0 = int(y)
    x1 = x0 + 1 if x0 + 1 < n else x0
    y1 = y0 + 1 if y0 + 1 < n else y0
    fx = x - x0
    fy = y - y0
    row0 = y0 * n
    row1 = y1 * n
    top = grid[row0 + x0] + (grid[row0 + x1] - grid[row0 + x0]) * fx
    bottom = grid[row1 + x0] + (grid[row1 + x1] - grid[row1 + x0]) * fx
    return top + (bottom - top) * fy


# ---------------------------------------------------------------------------
# Rasterizer
# ---------------------------------------------------------------------------


class Canvas:
    __slots__ = ("w", "h", "px")

    def __init__(self, w: int, h: int) -> None:
        self.w = w
        self.h = h
        self.px = bytearray(w * h * 4)

    def put(self, x: int, y: int, color: RGB) -> None:
        i = (y * self.w + x) * 4
        px = self.px
        px[i] = color[0]
        px[i + 1] = color[1]
        px[i + 2] = color[2]
        px[i + 3] = 255

    def blend_black(self, x: int, y: int, alpha: float) -> None:
        if alpha <= 0.0:
            return
        i = (y * self.w + x) * 4
        px = self.px
        dst_a = px[i + 3] / 255.0
        inv = 1.0 - alpha
        out_a = alpha + dst_a * inv
        if out_a <= 0.0:
            return
        px[i] = 0
        px[i + 1] = 0
        px[i + 2] = 0
        px[i + 3] = int(round(out_a * 255.0))


def _signed_area(poly: Sequence[Point]) -> float:
    area = 0.0
    count = len(poly)
    for i in range(count):
        x0, y0 = poly[i]
        x1, y1 = poly[(i + 1) % count]
        area += x0 * y1 - x1 * y0
    return 0.5 * area


def _clip_polygon(subject: Sequence[Point], clip: Sequence[Point]) -> list[Point]:
    """Sutherland-Hodgman clip of a polygon against a convex polygon."""
    if not subject:
        return []
    sign = 1.0 if _signed_area(clip) > 0.0 else -1.0
    output: list[Point] = list(subject)
    count = len(clip)
    for i in range(count):
        if not output:
            break
        ax, ay = clip[i]
        bx, by = clip[(i + 1) % count]
        ex = bx - ax
        ey = by - ay
        source = output
        output = []
        prev = source[-1]
        dp = (ex * (prev[1] - ay) - ey * (prev[0] - ax)) * sign
        prev_in = dp >= -1e-9
        for cur in source:
            dc = (ex * (cur[1] - ay) - ey * (cur[0] - ax)) * sign
            cur_in = dc >= -1e-9
            if cur_in != prev_in:
                t = dp / (dp - dc)
                output.append((prev[0] + t * (cur[0] - prev[0]), prev[1] + t * (cur[1] - prev[1])))
            if cur_in:
                output.append(cur)
            prev = cur
            dp = dc
            prev_in = cur_in
    return output


def _fill_polygon(
    canvas: Canvas,
    poly: Sequence[Point],
    shader: Callable[[int, int], RGB] | RGB,
) -> None:
    """Scanline-fill a polygon (pixel centers sampled at +0.5)."""
    if len(poly) < 3:
        return
    w = canvas.w
    h = canvas.h
    ymin = min(p[1] for p in poly)
    ymax = max(p[1] for p in poly)
    y_start = max(0, math.floor(ymin - 0.5))
    y_end = min(h - 1, math.ceil(ymax - 0.5) - 1)
    if y_start > y_end:
        return
    count = len(poly)
    edges = []
    for i in range(count):
        x0, y0 = poly[i]
        x1, y1 = poly[(i + 1) % count]
        if y0 != y1:
            if y0 < y1:
                edges.append((x0, y0, x1, y1))
            else:
                edges.append((x1, y1, x0, y0))
    is_color = not callable(shader)
    if is_color:
        assert isinstance(shader, tuple)
        cr, cg, cb = shader
        px = canvas.px
    for y in range(y_start, y_end + 1):
        yc = y + 0.5
        xs = []
        for x0, y0, x1, y1 in edges:
            if y0 <= yc < y1:
                xs.append(x0 + (yc - y0) * (x1 - x0) / (y1 - y0))
        if len(xs) < 2:
            continue
        xs.sort()
        row = y * w
        for k in range(0, len(xs) - 1, 2):
            xa = xs[k]
            xb = xs[k + 1]
            start = max(0, math.ceil(xa - 0.5))
            end = min(w, math.ceil(xb - 0.5))
            if start >= end:
                continue
            if is_color:
                base = (row + start) * 4
                for x in range(start, end):
                    px[base] = cr
                    px[base + 1] = cg
                    px[base + 2] = cb
                    px[base + 3] = 255
                    base += 4
            else:
                for x in range(start, end):
                    canvas.put(x, y, shader(x, y))  # type: ignore[misc]


def _circle(cx: float, cy: float, r: float) -> list[Point]:
    segments = max(10, min(40, int(r * 1.2) + 10))
    step = 2.0 * math.pi / segments
    return [(cx + math.cos(i * step) * r, cy + math.sin(i * step) * r) for i in range(segments)]


def _stroke_shapes(points: Sequence[Point], width: float, round_caps: bool = True) -> list[list[Point]]:
    """Build quads and joint discs covering a round-capped polyline stroke."""
    r = width * 0.5
    shapes: list[list[Point]] = []
    for i in range(len(points) - 1):
        x0, y0 = points[i]
        x1, y1 = points[i + 1]
        dx = x1 - x0
        dy = y1 - y0
        length = math.hypot(dx, dy)
        if length < 1e-9:
            continue
        nx = -dy / length * r
        ny = dx / length * r
        shapes.append([(x0 + nx, y0 + ny), (x1 + nx, y1 + ny), (x1 - nx, y1 - ny), (x0 - nx, y0 - ny)])
    joints = points if round_caps else points[1:-1]
    for px_, py_ in joints:
        shapes.append(_circle(px_, py_, r))
    return shapes


def _draw_stroke(
    canvas: Canvas,
    points: Sequence[Point],
    width: float,
    color: RGB | Callable[[int, int], RGB],
    clip: Sequence[Point] | None = None,
) -> None:
    for shape in _stroke_shapes(points, width):
        poly = _clip_polygon(shape, clip) if clip is not None else shape
        if len(poly) >= 3:
            _fill_polygon(canvas, poly, color)


def _shift_and_scale(points: Sequence[Point], dx: float, dy: float, scale: float) -> list[Point]:
    return [(x * scale + dx, y * scale + dy) for x, y in points]


# ---------------------------------------------------------------------------
# Icon painting
# ---------------------------------------------------------------------------


def _draw_shadow(canvas: Canvas) -> None:
    w = canvas.w
    cx = 0.5 * w
    cy = 0.893 * w
    rx = 0.345 * w
    ry = 0.058 * w
    y0 = max(0, int(math.floor(cy - ry)))
    y1 = min(canvas.h - 1, int(math.ceil(cy + ry)))
    x0 = max(0, int(math.floor(cx - rx)))
    x1 = min(canvas.w - 1, int(math.ceil(cx + rx)))
    inv_rx = 1.0 / rx
    inv_ry = 1.0 / ry
    for y in range(y0, y1 + 1):
        ny = (y + 0.5 - cy) * inv_ry
        ny2 = ny * ny
        if ny2 >= 1.0:
            continue
        row = y * w
        for x in range(x0, x1 + 1):
            nx = (x + 0.5 - cx) * inv_rx
            d = nx * nx + ny2
            if d < 1.0:
                canvas.blend_black(x, y, ((1.0 - d) ** 1.7) * 0.42)


def _face_shader(face: str, size: int, big_w: float) -> Callable[[int, int], RGB]:
    grid = _grids()[face]
    pit, dark, mid, light, chip = FACE_PALETTES[face]
    contrast = 1.0 if size >= 48 else 0.88
    inv_w = 1.0 / big_w
    is_top = face == "top"
    is_left = face == "left"

    def shader(x: int, y: int) -> RGB:
        xn = (x + 0.5) * inv_w
        yn = (y + 0.5) * inv_w
        if is_top:
            # top face is spanned by the two isometric axes leaving L
            a = (xn - 0.105) / 0.395
            b = (yn - 0.315) / 0.210
            u = (a + b) * 0.5
            v = (a - b) * 0.5
        elif is_left:
            u = (xn - 0.105) / 0.395
            v = (yn - 0.315 - u * 0.210) / 0.370
        else:
            u = (xn - 0.500) / 0.395
            v = (yn - 0.525 + u * 0.210) / 0.370
        n = _sample_grid(grid, u, v)
        if contrast != 1.0:
            n = 0.46 + (n - 0.46) * contrast
        if n < 0.16:
            k = n / 0.16
            a0, b0 = pit, dark
        elif n < 0.42:
            k = (n - 0.16) / 0.26
            a0, b0 = dark, mid
        elif n < 0.76:
            k = (n - 0.42) / 0.34
            a0, b0 = mid, light
        else:
            k = min(1.0, (n - 0.76) / 0.24)
            a0, b0 = light, chip
        r = a0[0] + (b0[0] - a0[0]) * k
        g = a0[1] + (b0[1] - a0[1]) * k
        b = a0[2] + (b0[2] - a0[2]) * k
        # light from upper-left, ambient occlusion towards the bottom
        if is_top:
            shade = 1.055 - 0.075 * (0.55 * xn + 0.45 * yn)
        elif is_left:
            depth = (yn - 0.315) / 0.580
            if depth < 0.0:
                depth = 0.0
            elif depth > 1.0:
                depth = 1.0
            shade = 1.08 - 0.22 * depth
        else:
            depth = (yn - 0.315) / 0.580
            if depth < 0.0:
                depth = 0.0
            elif depth > 1.0:
                depth = 1.0
            shade = 1.06 - 0.26 * depth
        if size <= 24:
            shade += 0.06
        r *= shade
        g *= shade
        b *= shade
        return (
            min(255, max(0, int(round(r)))),
            min(255, max(0, int(round(g)))),
            min(255, max(0, int(round(b)))),
        )

    return shader


def _scaled(points: Iterable[Point], w: int) -> list[Point]:
    return [(x * w, y * w) for x, y in points]


def _paint(canvas: Canvas, size: int) -> None:
    w = canvas.w
    _draw_shadow(canvas)

    top_big = _scaled(TOP_FACE, w)
    left_big = _scaled(LEFT_FACE, w)
    right_big = _scaled(RIGHT_FACE, w)
    faces = (
        ("top", top_big),
        ("left", left_big),
        ("right", right_big),
    )
    for name, poly in faces:
        _fill_polygon(canvas, poly, _face_shader(name, size, w))

    # Bedrock cracks, only where they will survive the downsample.
    if size >= 40:
        crack_width = max(0.0055, 0.30 / size) * w
        crack_colors: dict[str, RGB] = {
            "top": (36, 39, 44),
            "left": (21, 23, 27),
            "right": (13, 15, 18),
        }
        for name, poly in faces:
            for crack in CRACKS[name]:
                _draw_stroke(
                    canvas,
                    _scaled(crack, w),
                    crack_width,
                    crack_colors[name],
                    clip=poly,
                )

    # Dark structural edges.
    inner_w = max(0.007, 0.55 / size) * w
    vertical_w = max(0.008, 0.60 / size) * w
    outline_w = max(0.010, 0.85 / size) * w

    _draw_stroke(canvas, _scaled((L, B), w), inner_w, INNER_EDGE)
    _draw_stroke(canvas, _scaled((B, R), w), inner_w, INNER_EDGE)
    _draw_stroke(canvas, _scaled((B, B2), w), vertical_w, INNER_EDGE)

    # Light bevel along the two lit back edges of the top face.
    if size >= 32:
        rim_w = max(0.0045, 0.45 / size) * w
        cx_t, cy_t = 0.5 * w, 0.315 * w
        # distance from the top-face center to the T-L / T-R lines
        d_center = abs((L[0] - T[0]) * (0.315 - T[1]) - (L[1] - T[1]) * (0.5 - T[0])) / math.hypot(
            L[0] - T[0], L[1] - T[1]
        ) * w
        inset = outline_w * 0.5 + rim_w * 0.5 + max(0.0018, 0.35 / size) * w
        factor = min(0.42, inset / max(d_center, 1e-6))
        for a, b in ((T, L), (T, R)):
            ax = a[0] * w + (cx_t - a[0] * w) * factor
            ay = a[1] * w + (cy_t - a[1] * w) * factor
            bx = b[0] * w + (cx_t - b[0] * w) * factor
            by = b[1] * w + (cy_t - b[1] * w) * factor
            _draw_stroke(canvas, [(ax, ay), (bx, by)], rim_w, RIM_LIGHT)

    # Outer silhouette on top of the face edges.
    silhouette = (T, R, R2, B2, L2, L)
    for i in range(len(silhouette)):
        a = silhouette[i]
        b = silhouette[(i + 1) % len(silhouette)]
        _draw_stroke(canvas, _scaled((a, b), w), outline_w, OUTLINE)

    # Golden path, clipped to the faces it lies on.
    path_w = (0.098 if size >= 32 else 0.105) * w
    outline_extra = max(0.018, 0.36 / size) * w
    top_path = _scaled(TOP_PATH, w)
    left_path = _scaled(LEFT_PATH, w)

    # Dark border first, then body, then highlight, for both faces.
    _draw_stroke(canvas, top_path, path_w + 2.0 * outline_extra, PATH_OUTLINE, clip=top_big)
    _draw_stroke(canvas, left_path, path_w + 2.0 * outline_extra, PATH_OUTLINE, clip=left_big)

    def top_body(x: int, y: int) -> RGB:
        k = min(1.0, max(0.0, (y / w - 0.30) / 0.25))
        return (
            int(round(PATH_BODY_TOP[0] + (PATH_BODY_LOW[0] - PATH_BODY_TOP[0]) * k)),
            int(round(PATH_BODY_TOP[1] + (PATH_BODY_LOW[1] - PATH_BODY_TOP[1]) * k)),
            int(round(PATH_BODY_TOP[2] + (PATH_BODY_LOW[2] - PATH_BODY_TOP[2]) * k)),
        )

    def left_body(x: int, y: int) -> RGB:
        k = min(1.0, max(0.0, (y / w - 0.52) / 0.32))
        return (
            int(round(216 + (232 - 216) * k)),
            int(round(136 + (160 - 136) * k)),
            int(round(40 + (54 - 40) * k)),
        )

    _draw_stroke(canvas, top_path, path_w, top_body, clip=top_big)
    _draw_stroke(canvas, left_path, path_w, left_body, clip=left_big)

    if size >= 32:
        hl_w = max(0.020, 0.55 / size) * w
        top_shift = (0.0, -0.020)
        left_shift = (-0.015, 0.0)
        shifted_top = _scaled([(x + top_shift[0], y + top_shift[1]) for x, y in TOP_PATH], w)
        shifted_left = _scaled([(x + left_shift[0], y + left_shift[1]) for x, y in LEFT_PATH], w)
        _draw_stroke(canvas, shifted_top, hl_w, PATH_HIGHLIGHT, clip=top_big)
        _draw_stroke(canvas, shifted_left, hl_w, PATH_HIGHLIGHT, clip=left_big)


def _downsample(canvas: Canvas, size: int, ss: int) -> bytes:
    w = canvas.w
    px = canvas.px
    out = bytearray(size * size * 4)
    inv_n = 1.0 / (ss * ss)
    for y in range(size):
        for x in range(size):
            sr = sg = sb = sa = 0
            base_x = x * ss
            for dy in range(ss):
                row = ((y * ss + dy) * w + base_x) * 4
                for _ in range(ss):
                    a = px[row + 3]
                    if a:
                        sr += px[row] * a
                        sg += px[row + 1] * a
                        sb += px[row + 2] * a
                        sa += a
                    row += 4
            j = (y * size + x) * 4
            if sa:
                out[j] = min(255, int(round(sr / sa)))
                out[j + 1] = min(255, int(round(sg / sa)))
                out[j + 2] = min(255, int(round(sb / sa)))
                out[j + 3] = min(255, int(round(sa * inv_n)))
    return bytes(out)


def render_icon(size: int) -> bytes:
    """Render one square RGBA frame (top-down rows) for the given size."""
    ss = 8 if size <= 32 else 4
    canvas = Canvas(size * ss, size * ss)
    _paint(canvas, size)
    return _downsample(canvas, size, ss)


# ---------------------------------------------------------------------------
# PNG and ICO encoding
# ---------------------------------------------------------------------------


def _png_chunk(tag: bytes, payload: bytes) -> bytes:
    return struct.pack(">I", len(payload)) + tag + payload + struct.pack(">I", zlib.crc32(tag + payload) & 0xFFFFFFFF)


def encode_png(rgba: bytes, width: int, height: int) -> bytes:
    stride = width * 4
    raw = bytearray()
    for y in range(height):
        raw.append(0)  # filter type: None
        raw.extend(rgba[y * stride : (y + 1) * stride])
    ihdr = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    return (
        b"\x89PNG\r\n\x1a\n"
        + _png_chunk(b"IHDR", ihdr)
        + _png_chunk(b"IDAT", zlib.compress(bytes(raw), 9))
        + _png_chunk(b"IEND", b"")
    )


def encode_dib(rgba: bytes, width: int, height: int) -> bytes:
    """Encode a 32-bit bottom-up BGRA DIB plus its 1-bit AND mask."""
    xor = bytearray(width * height * 4)
    mask_stride = ((width + 31) // 32) * 4
    and_mask = bytearray(mask_stride * height)
    for y in range(height):
        src_y = height - 1 - y
        src_row = src_y * width * 4
        dst_row = y * width * 4
        mask_row = y * mask_stride
        for x in range(width):
            s = src_row + x * 4
            d = dst_row + x * 4
            a = rgba[s + 3]
            xor[d] = rgba[s + 2]  # B
            xor[d + 1] = rgba[s + 1]  # G
            xor[d + 2] = rgba[s]  # R
            xor[d + 3] = a
            if a == 0:
                and_mask[mask_row + (x >> 3)] |= 0x80 >> (x & 7)
    header = struct.pack(
        "<IiiHHIIiiII",
        40,
        width,
        height * 2,
        1,
        32,
        0,
        len(xor) + len(and_mask),
        0,
        0,
        0,
        0,
    )
    return header + bytes(xor) + bytes(and_mask)


def build_ico(images: dict[int, bytes]) -> bytes:
    sizes = sorted(images)
    header = struct.pack("<HHH", 0, 1, len(sizes))
    offset = 6 + 16 * len(sizes)
    entries = bytearray()
    payload = bytearray()
    for size in sizes:
        rgba = images[size]
        if size in PNG_SIZES:
            data = encode_png(rgba, size, size)
        else:
            data = encode_dib(rgba, size, size)
        width_byte = 0 if size >= 256 else size
        entries.extend(struct.pack("<BBBBHHII", width_byte, width_byte, 0, 0, 1, 32, len(data), offset))
        payload.extend(data)
        offset += len(data)
    return header + bytes(entries) + bytes(payload)


# ---------------------------------------------------------------------------
# CLI
# ---------------------------------------------------------------------------


def main(argv: Sequence[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Generate the Baritone Bedrock logo (ICO + PNG preview).")
    parser.add_argument("--out", type=Path, default=DEFAULT_ICO, help=f"output ICO path (default: {DEFAULT_ICO})")
    parser.add_argument("--png", type=Path, default=DEFAULT_PNG, help=f"preview PNG path (default: {DEFAULT_PNG})")
    parser.add_argument("--no-png", action="store_true", help="skip writing the PNG preview")
    args = parser.parse_args(argv)

    images = {size: render_icon(size) for size in SIZES}
    ico = build_ico(images)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_bytes(ico)
    print(f"wrote {args.out} ({len(ico):,} bytes)")

    if not args.no_png:
        preview = images[PREVIEW_SIZE]
        args.png.parent.mkdir(parents=True, exist_ok=True)
        args.png.write_bytes(encode_png(preview, PREVIEW_SIZE, PREVIEW_SIZE))
        print(f"wrote {args.png} ({PREVIEW_SIZE}x{PREVIEW_SIZE} preview)")
    for size in SIZES:
        kind = "PNG" if size in PNG_SIZES else "DIB"
        print(f"  {size:3d}x{size:<3d} {kind}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
