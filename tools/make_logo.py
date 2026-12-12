#!/usr/bin/env python3
"""Draws the startup logo and writes data/logo.bin for the DS.

    python3 -I tools/make_logo.py data/logo.bin [preview.ppm] [--leaf]

Needs nothing but Python. The picture is drawn directly at 256x192, so every pixel is deliberate (decision 119):
- an open book with a leaf growing out of it (a leaf with a midrib, a lit and a shaded half), on a grid of
  2 x 2 screen pixels. With --leaf the leaf stands alone, larger, without the book;
- the name "DSLeaf" in round letters made of strokes (NAME_STROKES), on the same grid, with a small shadow;
- a thin rule with a small leaf in its middle;
- the tagline in the program's own reading font, the built-in 6x12 (source/font_6x12.c, a converted Terminus under the
  SIL Open Font License, third_party/terminus).

The file is three palettes (normal, dark and sepia, in the order of the app's themes) of 64
colours of 2 bytes each (RGB555, little endian), then 256 x 192 bytes of colour numbers from
0 to 63, row by row, with the background as 0. The pixels are the same for every theme, only
the colours differ (decision 095). The app adds 128 to each number, because the first 64
palette entries belong to the text themes.
"""
import math
import re
import sys
from pathlib import Path

W, H = 256, 192
ROOT = Path(__file__).resolve().parent.parent
U = 2  # one "big pixel" of the emblem and the name is U x U screen pixels

# The shape of the leaf, in cells of the grid (see leaf_cells). The second set is the leaf that stands alone.
LEAF_ON_BOOK = {
    "length": 27.0,         # from the base to the tip, along the midrib
    "width": 8.8,           # the widest half width
    "taper_base": 0.62,     # how round the base is (smaller is rounder)
    "taper_tip": 1.6,       # how long the taper to the tip is (bigger is sharper)
    "bend": 40.0,           # degrees the leaf turns between the base and the tip, clockwise (curling to the right)
    "heading": 68.0,        # the direction the leaf leaves the base, in degrees from the right, counter-clockwise
    "stem": 6.0,            # length of the stem
    "rim": 1.4,             # width of the lit rim
}
LEAF_ALONE = dict(LEAF_ON_BOOK, length=47.0, width=14.5, stem=9.0, bend=44.0, heading=74.0, rim=1.6)

# The book, in cells (see book_cells).
BOOK = {
    "half": 19,       # half its width
    "page": 21,       # the height of a page at its outer edge
    "rise": 4.0,      # how much higher the outer edge of a page is than the spine
    "lift": 2.0,      # how much higher the lower edge of a page is at its outer edge than at the spine
    "foot": 1,        # the spine sticks out one cell under the cover, this many cells to each side of the middle
    "leaf_at": 8,     # how far down the spine the leaf's stem ends
}

# Where things are, in screen pixels from the top: (emblem, name, rule, tagline) with the book and without.
TOPS_BOOK = (13, 103, 143, 155)
TOPS_LEAF = (8, 110, 150, 162)
NAME_GAP = 2      # cells between two letters of the name
NAME_SHADOW = 2   # screen pixels the name's shadow is moved down and right

# The colours have roles; each theme gives each role a colour (decision 095).
(BG, NAME, SHADOW, TAGLINE, OUTLINE, LEAF_LT, LEAF_MID, LEAF_DK, LEAF_RIB, LEAF_HI, PAGE, PAGE_LINE, RULE, COVER) = range(14)
ROLES = 14
THEMES = {
    "normal": {   # the dark green of the first logo, the name a pale green
        BG: (24, 56, 48), NAME: (224, 240, 208), SHADOW: (10, 28, 22), TAGLINE: (160, 208, 88),
        OUTLINE: (12, 36, 28), LEAF_LT: (140, 204, 66), LEAF_MID: (92, 172, 62), LEAF_DK: (50, 138, 54), LEAF_RIB: (28, 96, 46),
        LEAF_HI: (188, 232, 110), PAGE: (216, 228, 196), PAGE_LINE: (150, 178, 132), RULE: (70, 116, 80),
        COVER: (88, 128, 84),   # a muted green, darker than the band of pages it lies under
    },
    "dark": {     # black, a light grey name and the green kept for the leaf and the tagline (decision 064)
        BG: (0, 0, 0), NAME: (232, 232, 232), SHADOW: (44, 44, 44), TAGLINE: (160, 208, 88),
        OUTLINE: (8, 30, 14), LEAF_LT: (140, 204, 66), LEAF_MID: (92, 172, 62), LEAF_DK: (50, 138, 54), LEAF_RIB: (28, 96, 46),
        LEAF_HI: (188, 232, 110), PAGE: (200, 204, 196), PAGE_LINE: (130, 138, 128), RULE: (64, 72, 64), COVER: (72, 92, 74),
    },
    "sepia": {    # dark brown, and the leaf and the tagline in tan and brown (decision 078)
        BG: (56, 32, 16), NAME: (252, 240, 212), SHADOW: (28, 16, 8), TAGLINE: (212, 168, 104),
        OUTLINE: (30, 17, 8), LEAF_LT: (214, 164, 92), LEAF_MID: (170, 120, 60), LEAF_DK: (124, 82, 40), LEAF_RIB: (88, 55, 26),
        LEAF_HI: (240, 200, 132), PAGE: (236, 220, 184), PAGE_LINE: (180, 152, 108), RULE: (112, 76, 44), COVER: (122, 94, 60),
    },
}

def load_font6x12():
    """The 256 glyphs of the built-in 6x12 font: 12 bytes each, bit 0 is the leftmost pixel."""
    text = (ROOT / "source/font_6x12.c").read_text()
    body = text[text.index("font_6x12_data"):]
    values = [int(v, 16) for v in re.findall(r"0x[0-9a-fA-F]{2}", body[:body.index("};")])]
    assert values[:4] == [0x44, 0x53, 0x4C, 0x46] and values[5:7] == [6, 12], values[:8]   # "DSLF", 6 wide, 12 high
    return [values[8 + i * 12: 8 + i * 12 + 12] for i in range(256)]

class Canvas:
    def __init__(self):
        self.px = [[BG] * W for _ in range(H)]   # roles, not colours

    def dot(self, x, y, colour):
        if 0 <= x < W and 0 <= y < H:
            self.px[y][x] = colour

    def block(self, x, y, colour, size):
        """A big pixel of size x size screen pixels with its corner at (x, y)."""
        for dy in range(size):
            for dx in range(size):
                self.dot(x + dx, y + dy, colour)

# ---- The name ----
# Every letter is a few strokes: lines through the middles of cells that are drawn 3 cells thick with round ends. The
# capitals are 16 cells high (y from 1.5 to 14.5 along the middle of the strokes), the small letters 13.
def arc(cx, cy, r, a0, a1, steps=24):
    """Points on a circle from angle a0 to a1 in degrees, measured clockwise on the screen from the right."""
    return [(cx + r * math.cos(math.radians(a0 + (a1 - a0) * i / steps)), cy + r * math.sin(math.radians(a0 + (a1 - a0) * i / steps)))
            for i in range(steps + 1)]

NAME_ROWS = 16
NAME_STROKES = {   # letter: (width in cells, [strokes])
    "D": (12, [[(1.5, 1.5), (1.5, 14.5)],
               [(1.5, 1.5), (5.5, 1.5)] + arc(5.5, 6.5, 5, -90, 0) + arc(5.5, 9.5, 5, 0, 90) + [(1.5, 14.5)]]),
    "S": (11, [arc(5.5, 4.75, 3.25, -25, -270) + arc(5.5, 11.25, 3.25, -90, 155)]),
    "L": (10, [[(1.5, 1.5), (1.5, 14.5), (8.5, 14.5)]]),
    "e": (13, [[(1.5, 9.5), (11.5, 9.5)] + arc(6.5, 9.5, 5, 0, -305)]),
    "a": (13, [arc(6.5, 9.5, 5, 0, 360), [(11.5, 4.5), (11.5, 14.5)]]),   # a round a with one storey (the user's choice)
    "f": (9, [[(3.5, 14.5), (3.5, 4.5)] + arc(6.5, 4.5, 3, 180, 270) + [(7.5, 1.5)], [(1.5, 6.5), (6.5, 6.5)]]),
}
STROKE = 1.5   # half the thickness of a stroke, in cells

def distance_to(px, py, line):
    best = 1e9
    for (ax, ay), (bx, by) in zip(line, line[1:]):
        dx, dy = bx - ax, by - ay
        t = 0.0 if dx == dy == 0 else max(0.0, min(1.0, ((px - ax) * dx + (py - ay) * dy) / (dx * dx + dy * dy)))
        best = min(best, math.hypot(px - ax - t * dx, py - ay - t * dy))
    return best

def letter_cells(ch):
    width, strokes = NAME_STROKES[ch]
    return width, {(x, y) for y in range(NAME_ROWS) for x in range(width)
                   if any(distance_to(x + 0.5, y + 0.5, s) <= STROKE + 0.05 for s in strokes)}

def name_width(text):
    """In cells."""
    return sum(NAME_STROKES[ch][0] for ch in text) + NAME_GAP * (len(text) - 1)

def draw_name(c, text, top, left):
    """`top` and `left` are screen pixels. The shadow first, then the letters over it."""
    for colour, off in ((SHADOW, NAME_SHADOW), (NAME, 0)):
        x = left
        for ch in text:
            width, cells = letter_cells(ch)
            for (cx, cy) in cells:
                c.block(x + cx * U + off, top + cy * U + off, colour, U)
            x += (width + NAME_GAP) * U

def draw_tagline(c, text, top, colour):
    glyphs = load_font6x12()
    left = (W - len(text) * 6) // 2
    for i, ch in enumerate(text):
        for y, bits in enumerate(glyphs[ord(ch)]):
            for b in range(6):
                if (bits >> b) & 1:
                    c.dot(left + i * 6 + b, top + y, colour)

# A small leaf for the middle of the rule, one screen pixel a cell: L light, D dark (its midrib).
SMALL_LEAF = ["......LLL.",
              "....LLLDL.",
              "..LLLLDLL.",
              ".LLLLDLL..",
              ".LLLDLLL..",
              ".LLDLLL...",
              ".DDLL.....",
              "D........."]

def draw_rule(c, top, half):
    """A thin line, `half` screen pixels to each side of the middle, with a gap in its middle that holds a small leaf."""
    mid = W // 2
    for x in range(mid - half, mid + half):
        if abs(x - mid) > 9:
            c.dot(x, top + 4, RULE)
    for y, row in enumerate(SMALL_LEAF):
        for x, ch in enumerate(row):
            if ch != ".":
                c.dot(mid - 5 + x, top + y, LEAF_LT if ch == "L" else LEAF_DK)

# ---- The emblem ----
def outlined(colour):
    """Adds a one cell outline round a shape (a dictionary of cell: role)."""
    out = dict(colour)
    for (x, y) in colour:
        for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1)):
            if (x + dx, y + dy) not in colour:
                out[(x + dx, y + dy)] = OUTLINE
    return out

def leaf_cells(leaf):
    """A pixel art leaf as cell: role, with the end of its stem at cell (0, 0) and y pointing down.

    The leaf is symmetrical around its midrib, and the midrib is bent along a
    circular arc, so the stem (which continues the same arc backwards) always
    meets the middle of the base. The left side of the midrib is lit and the right
    side is in shade. Every cell is placed by its distance along the midrib (u) and
    across it (v)."""
    length, width = leaf["length"], leaf["width"]
    a_base, a_tip = leaf["taper_base"], leaf["taper_tip"]
    turn = math.radians(leaf["bend"])
    radius = length / turn                               # of the arc the midrib follows
    heading = math.radians(leaf["heading"])

    # Work with y pointing up, then flip into screen cells. The arc turns clockwise,
    # so its centre is to the right of the direction of travel.
    centre = (radius * math.sin(heading), -radius * math.cos(heading))   # the base of the blade is at (0, 0)
    phi_base = math.atan2(-centre[1], -centre[0])

    t_widest = a_base / (a_base + a_tip)
    f_widest = t_widest ** a_base * (1 - t_widest) ** a_tip

    def half_width(u):
        t = u / length
        if t <= 0.0 or t >= 1.0:
            return 0.0
        return width * (t ** a_base * (1 - t) ** a_tip) / f_widest

    def locate(px, py):
        """The distance along the midrib (u) and across it (v, positive to the left) of a point."""
        dx, dy = px - centre[0], py - centre[1]
        rho = math.hypot(dx, dy)
        phi = math.atan2(dy, dx)
        delta = (phi_base - phi + math.pi) % (2 * math.pi) - math.pi     # clockwise angle from the base
        return radius * delta, rho - radius

    colour = {}
    foot = None                                                    # the cell at the end of the stem
    reach = int(length + leaf["stem"] + 8)
    for gy in range(-reach, reach):
        for gx in range(-reach, reach):
            u, v = locate(gx + 0.5, gy + 0.5)
            hw = half_width(u)
            cell = (gx, -gy)
            if 0.0 < u < length and abs(v) <= hw and (hw >= 0.7 or u < length * 0.5):   # no lone pixel at the tip
                edge = hw - abs(v)                                  # distance to the edge of the leaf
                if abs(v) < 0.75 and 0.7 < u < length - 2:
                    colour[cell] = LEAF_RIB
                elif v > 0:                                         # the lit half
                    colour[cell] = LEAF_HI if edge < leaf["rim"] and 4.0 < u < length - 4.0 else LEAF_LT
                else:                                               # the half in shade
                    colour[cell] = LEAF_DK if edge < 1.7 else LEAF_MID
            elif -leaf["stem"] <= u <= 0.5 and abs(v) <= 0.95:
                colour[cell] = LEAF_DK                              # the stem
                if foot is None or u < foot[0]:
                    foot = (u, cell)
    fx, fy = foot[1]
    return {(x - fx, y - fy): role for (x, y), role in colour.items()}

def book_cells():
    """An open book seen from the front as cell: role, the top of its spine at cell (0, 0).

    The cover lies flat: it shows as a thin straight band of a muted colour under the pages and at their sides, and the
    spine sticks out a little under it. The pages have a little slope: their tops rise from the spine to the outer edges, more at the
    spine and nearly level at the edges, the lines of "text" follow them, and their lower edges rise the same way,
    less. Between the pages and the cover are the edges of the pages below them (a paler band, thicker towards the
    outer edges). The pages have a dark border, and the spine is a dark line."""
    half, page = BOOK["half"], BOOK["page"]

    def page_top(dx):
        t = min(dx / half, 1.0)
        return -round(BOOK["rise"] * (1 - (1 - t) ** 2))

    floor = page_top(half) + page + round(BOOK["lift"])             # where the pages lie on the cover, at the spine

    def page_bottom(dx):
        t = min(dx / half, 1.0)
        return floor - round(BOOK["lift"] * (1 - (1 - t) ** 2))

    colour = {}
    paper = set()                                                   # the cells of the two pages
    for dx in range(0, half + 3):
        for side in (-1, 1):
            x = side * dx
            if dx > half:                                           # the cover beside the pages
                for y in range(page_top(half) + 2, floor + 2):
                    colour[(x, y)] = COVER
                continue
            top, bottom = page_top(dx), page_bottom(dx)
            for y in range(top, bottom):
                role = PAGE
                row = y - top                                       # rows below the top of the page
                if dx == 0:
                    role = PAGE_LINE                                # the spine
                elif 4 <= dx <= half - 3 and row >= 3 and row % 3 == 0 and row <= page - 3:
                    role = PAGE_LINE                                # a line of text
                elif side > 0 and dx == 1:
                    role = PAGE_LINE                                # the right page is in the shade of the spine
                colour[(x, y)] = role
                paper.add((x, y))
            for y in range(bottom, floor + 1):
                colour[(x, y)] = PAGE_LINE                          # the pages below
            for y in range(floor + 1, floor + 2 + (1 if dx <= BOOK["foot"] else 0)):
                colour[(x, y)] = COVER                            # the cover, and the foot of the spine
    # A border round the pages in the colour of the outline: the cells of the band and of the cover that touch a page, and the spine.
    for (x, y) in paper:
        for dx, dy in ((1, 0), (-1, 0), (0, 1), (1, 1), (-1, 1)):
            if (x + dx, y + dy) in colour and (x + dx, y + dy) not in paper:
                colour[(x + dx, y + dy)] = OUTLINE
        if x == 0:
            colour[(x, y)] = PAGE_LINE                              # the spine, like the shade beside it
    return colour

def stamp(c, cells, left, top, thin=None):
    """Draws cells as big pixels. The columns `thin` cells to each side of column 0 are only one screen pixel wide,
    and what lies beyond them moves in by a pixel (the cover at the sides of the book is thinner than a cell)."""
    for (x, y), role in cells.items():
        px, width = left + x * U, U
        if thin is not None and abs(x) >= thin:
            width = 1 if abs(x) == thin else U
            px += -1 if x > thin else (1 if x < 0 else 0)
        for dy in range(U):
            for dx in range(width):
                c.dot(px + dx, top + y * U + dy, role)

def draw_emblem(c, top, with_book):
    """Centres the emblem and puts its highest cell at screen row `top`."""
    if with_book:
        shapes = [(outlined(book_cells()), 0, 0, BOOK["half"] + 2), (outlined(leaf_cells(LEAF_ON_BOOK)), 0, BOOK["leaf_at"], None)]
    else:
        shapes = [(outlined(leaf_cells(LEAF_ALONE)), 0, 0, None)]
    xs = [x + ox for cells, ox, oy, thin in shapes for (x, y) in cells]
    ys = [y + oy for cells, ox, oy, thin in shapes for (x, y) in cells]
    left = (W - (max(xs) - min(xs) + 1) * U) // 2 - min(xs) * U
    for cells, ox, oy, thin in shapes:
        stamp(c, cells, left + ox * U, top + (oy - min(ys)) * U, thin)

def build(with_book=True):
    c = Canvas()
    emblem, name_top, rule, tagline = TOPS_BOOK if with_book else TOPS_LEAF
    draw_emblem(c, emblem, with_book)
    name = "DSLeaf"
    draw_name(c, name, name_top, (W - name_width(name) * U - NAME_SHADOW) // 2)
    draw_rule(c, rule, name_width(name) * U // 2)                   # as wide as the name
    draw_tagline(c, "A better way to read on DS", tagline, TAGLINE)
    return c

def write(c, path):
    out = bytearray()
    for row in c.px:
        out += bytes(row)               # the role numbers are the colour numbers, in every theme
    pal = bytearray()
    for name in ("normal", "dark", "sepia"):
        colours = [THEMES[name][r] for r in range(ROLES)] + [(0, 0, 0)] * (64 - ROLES)
        for r, g, b in colours:
            pal += ((r >> 3) | ((g >> 3) << 5) | ((b >> 3) << 10)).to_bytes(2, "little")
    Path(path).write_bytes(bytes(pal) + bytes(out))
    return ROLES

if __name__ == "__main__":
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    if not args:
        sys.exit(__doc__)
    canvas = build(with_book="--leaf" not in sys.argv)
    n = write(canvas, args[0])
    print(f"wrote {args[0]}: {n} colours in 3 palettes, {3 * 64 * 2 + W * H} bytes")
    if len(args) > 1:       # preview.ppm gives preview_normal.ppm, preview_dark.ppm and preview_sepia.ppm
        stem = args[1][:-4] if args[1].endswith(".ppm") else args[1]
        for name in THEMES:
            data = bytearray(b"P6\n%d %d\n255\n" % (W, H))
            for row in canvas.px:
                for role in row:
                    data += bytes(THEMES[name][role])
            Path(f"{stem}_{name}.ppm").write_bytes(bytes(data))
