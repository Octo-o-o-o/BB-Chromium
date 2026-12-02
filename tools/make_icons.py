"""Draw crisp OctoLab Brand01 app icon and light/dark bottom-bar glyphs. Pure stdlib."""
import math
import struct
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1] / "app" / "native" / "assets"
# Official OctoLab (octoooo.com) Brand01 · 墨赭 (Ink & Mechanism) icon tokens
TILE_BG = (28, 33, 29, 255)      # #1C211D Obsidian Ink Tile
TILE_RIM = (88, 99, 88, 255)     # #586358 Mineral Stone Rim
IVORY = (247, 245, 240, 255)     # #F7F5F0 Xuan Paper Ivory
COPPER = (205, 118, 85, 255)     # #CD7655 Eternal Copper
INK_LIGHT = (32, 33, 36, 255)
INK_DARK = (232, 234, 237, 255)
CLEAR = (0, 0, 0, 0)

_SLIT_ROTATIONS = tuple(
    (math.cos(math.radians(deg)), math.sin(math.radians(deg)))
    for deg in (0, 120, 240)
)


def chunk(tag, data):
    return (
        struct.pack(">I", len(data))
        + tag
        + data
        + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)
    )


def write_png(path, width, height, paint):
    rows = []
    for y in range(height):
        row = bytearray([0])
        for x in range(width):
            row.extend(paint(x, y))
        rows.append(row)
    raw = b"".join(rows)
    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(raw, 9))
    png += chunk(b"IEND", b"")
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(png)


def inside_round_rect(x, y, width, height, radius):
    if x < radius and y < radius:
        return (x - radius) ** 2 + (y - radius) ** 2 <= radius ** 2
    if x >= width - radius and y < radius:
        return (x - (width - radius - 1)) ** 2 + (y - radius) ** 2 <= radius ** 2
    if x < radius and y >= height - radius:
        return (x - radius) ** 2 + (y - (height - radius - 1)) ** 2 <= radius ** 2
    if x >= width - radius and y >= height - radius:
        return (x - (width - radius - 1)) ** 2 + (y - (height - radius - 1)) ** 2 <= radius ** 2
    return 0 <= x < width and 0 <= y < height


def dist_to_segment(px, py, ax, ay, bx, by):
    dx = bx - ax
    dy = by - ay
    length = dx * dx + dy * dy
    if length == 0:
        return ((px - ax) ** 2 + (py - ay) ** 2) ** 0.5
    t = ((px - ax) * dx + (py - ay) * dy) / length
    if t < 0:
        t = 0
    elif t > 1:
        t = 1
    qx = ax + t * dx
    qy = ay + t * dy
    return ((px - qx) ** 2 + (py - qy) ** 2) ** 0.5


def make_chevron(direction, ink):
    def paint(x, y):
        if direction < 0:
            segs = [((42, 32), (22, 32)), ((38, 16), (22, 32)), ((22, 32), (38, 48))]
        else:
            segs = [((22, 32), (42, 32)), ((26, 16), (42, 32)), ((42, 32), (26, 48))]
        for a, b in segs:
            if dist_to_segment(x, y, a[0], a[1], b[0], b[1]) <= 2.9:
                return ink
        return CLEAR
    return paint


def make_vertical_chevron(direction, ink):
    def paint(x, y):
        if direction < 0:
            segs = [((18, 38), (32, 24)), ((32, 24), (46, 38))]
        else:
            segs = [((18, 26), (32, 40)), ((32, 40), (46, 26))]
        for a, b in segs:
            if dist_to_segment(x, y, a[0], a[1], b[0], b[1]) <= 2.9:
                return ink
        return CLEAR
    return paint


def make_reload(ink):
    def paint(x, y):
        cx, cy, radius = 32, 32, 13
        distance = ((x - cx) ** 2 + (y - cy) ** 2) ** 0.5
        if radius - 3.0 <= distance <= radius and not (x > cx + 1 and y < cy - 1):
            return ink
        if dist_to_segment(x, y, 40, 17, 47, 23) <= 2.8 or dist_to_segment(x, y, 40, 17, 35, 24) <= 2.8:
            return ink
        return CLEAR
    return paint


def make_stop(ink):
    def paint(x, y):
        if dist_to_segment(x, y, 22, 22, 42, 42) <= 3.0:
            return ink
        if dist_to_segment(x, y, 42, 22, 22, 42) <= 3.0:
            return ink
        return CLEAR
    return paint


def make_menu(ink):
    def paint(x, y):
        for y0 in (21, 32, 43):
            if dist_to_segment(x, y, 18, y0, 46, y0) <= 2.6:
                return ink
        return CLEAR
    return paint


def make_lock(ink):
    def paint(x, y):
        # Shackle arc
        cx, cy = 32, 26
        dist = ((x - cx) ** 2 + (y - cy) ** 2) ** 0.5
        if y <= 27 and 7.5 <= dist <= 11.5:
            return ink
        # Body rounded box
        if 19 <= x <= 45 and 27 <= y <= 47:
            if inside_round_rect(x - 19, y - 27, 27, 21, 4):
                return ink
        return CLEAR
    return paint


def make_paste(ink):
    def paint(x, y):
        # Clipboard frame
        in_outer = 18 <= x <= 46 and 18 <= y <= 49
        in_inner = 22 <= x <= 42 and 22 <= y <= 45
        if in_outer and not in_inner:
            return ink
        if 25 <= x <= 39 and 14 <= y <= 20:
            return ink
        return CLEAR
    return paint


def _sample_app_icon(vx, vy):
    """Evaluate frameless BB10 Option A2 (OctoLab Brand01 Chromium Aperture) in 1024x1024 space."""
    dx = vx - 512.0
    dy = vy - 512.0
    dist2 = dx * dx + dy * dy

    # Frameless BB10 circular footprint (r=452 -> ~101px diameter in 114x114 canvas, no square tile)
    if dist2 > 452.0 * 452.0:
        return None
    # Crisp 20px Mineral Stone circular rim (matches VoLTE & Call Recorder stroke weight)
    if dist2 >= 432.0 * 432.0:
        return TILE_RIM

    # Central Eternal Copper lens core (r=160)
    if dist2 <= 160.0 * 160.0:
        return COPPER

    # Three tangent shutter blades (r_inner=212..r_outer=432, uniform 52px obsidian tangent slits)
    if dist2 >= 212.0 * 212.0:
        for cos_a, sin_a in _SLIT_ROTATIONS:
            rx = dx * cos_a + dy * sin_a
            ry = -dx * sin_a + dy * cos_a
            if rx >= 0.0 and -212.0 <= ry <= -160.0:
                return TILE_BG
        return IVORY

    return TILE_BG


def icon_paint(x, y):
    """8x8 supersampled anti-aliased renderer for 114x114 BB10 app icon."""
    scale = 1024.0 / 114.0
    sr = sg = sb = sa = 0
    for sy in range(8):
        vy = (y + (sy + 0.5) / 8.0) * scale
        for sx in range(8):
            vx = (x + (sx + 0.5) / 8.0) * scale
            color = _sample_app_icon(vx, vy)
            if color is not None:
                sr += color[0]
                sg += color[1]
                sb += color[2]
                sa += 1
    if sa == 0:
        return CLEAR
    return (
        round(sr / sa),
        round(sg / sa),
        round(sb / sa),
        round(255 * sa / 64),
    )


def main():
    write_png(ROOT / "icon.png", 114, 114, icon_paint)
    icons = [
        ("back", make_chevron(-1, INK_LIGHT), make_chevron(-1, INK_DARK)),
        ("forward", make_chevron(1, INK_LIGHT), make_chevron(1, INK_DARK)),
        ("reload", make_reload(INK_LIGHT), make_reload(INK_DARK)),
        ("stop", make_stop(INK_LIGHT), make_stop(INK_DARK)),
        ("more", make_menu(INK_LIGHT), make_menu(INK_DARK)),
        ("up", make_vertical_chevron(-1, INK_LIGHT), make_vertical_chevron(-1, INK_DARK)),
        ("down", make_vertical_chevron(1, INK_LIGHT), make_vertical_chevron(1, INK_DARK)),
        ("lock", make_lock((52, 168, 83, 255)), make_lock((129, 201, 149, 255))),
        ("paste", make_paste(INK_LIGHT), make_paste(INK_DARK)),
    ]
    for name, light_fn, dark_fn in icons:
        write_png(ROOT / "icons" / f"{name}.png", 64, 64, light_fn)
        write_png(ROOT / "icons" / f"{name}_dark.png", 64, 64, dark_fn)


if __name__ == "__main__":
    main()
