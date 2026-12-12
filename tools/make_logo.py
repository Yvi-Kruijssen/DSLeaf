#!/usr/bin/env python3
"""Draws the startup logo and writes data/logo.bin for the DS.

    python3 -I tools/make_logo.py data/logo.bin [preview.ppm] [--no-ivy]

Needs nothing but Python. The picture is drawn directly at 256x192, so every pixel is deliberate (decision 123):
- a soft, dithered oval of light on the dark ground, centred on the emblem;
- the emblem of decision 119: an open book with a leaf growing out of it (a leaf with a midrib, a lit and a shaded
  half), on a grid of 2 x 2 screen pixels;
- the name "DSLeaf" in bold letters, drawn by hand on the pixel grid, with a two-tone face, an outline and a
  drop shadow;
- the thin rule with a small leaf in its middle of decision 119, as wide as the name;
- the tagline in the program's own reading font, the built-in 6x12 (source/font_6x12.c, a converted Terminus under the
  SIL Open Font License, third_party/terminus);
- ivy climbing from the two bottom corners part of the way up the sides, in dim tones just off the ground, drawn last
  and only on ground pixels, so every pixel of the parts above stays as it was. --no-ivy leaves it out.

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
U = 2  # one "big pixel" of the emblem is U x U screen pixels

# ---- Colours ----
# Every pixel holds a role; each theme gives each role a colour (decision 095). Roles 0 to 8 are the ones the test
# looks at: 0 the ground, 1 the name (the lightest of them). The emblem's and the rule's
# colours (E_OUTLINE to COVER) are those of decision 119; the rest are decision 123's.
ROLE_NAMES = """BG NAME NAME_LO NAME_EXT OUTLINE TAGLINE GLOW1 GLOW2 E_OUTLINE
LEAF_LT LEAF_MID LEAF_DK LEAF_RIB LEAF_HI PAGE PAGE_LINE RULE COVER
IVY1 IVY2 IVY3 IVY4 IVY5""".split()
for _i, _n in enumerate(ROLE_NAMES):
    globals()[_n] = _i
ROLES = len(ROLE_NAMES)

THEMES = {
    "normal": {
        BG: (24, 56, 48), NAME: (232, 248, 216), NAME_LO: (176, 216, 160), NAME_EXT: (16, 40, 32), OUTLINE: (8, 24, 16),
        TAGLINE: (152, 200, 112), GLOW1: (32, 64, 56), GLOW2: (40, 72, 56),
        E_OUTLINE: (12, 36, 28), LEAF_LT: (140, 204, 66), LEAF_MID: (92, 172, 62), LEAF_DK: (50, 138, 54), LEAF_RIB: (28, 96, 46),
        LEAF_HI: (188, 232, 110), PAGE: (216, 228, 196), PAGE_LINE: (150, 178, 132), RULE: (70, 116, 80), COVER: (88, 128, 84),
        IVY1: (24, 64, 48), IVY2: (32, 72, 48), IVY3: (40, 80, 56), IVY4: (56, 96, 56), IVY5: (72, 112, 64),
    },
    "dark": {
        BG: (0, 0, 0), NAME: (240, 240, 240), NAME_LO: (184, 184, 184), NAME_EXT: (40, 40, 40), OUTLINE: (0, 0, 0),
        TAGLINE: (152, 200, 112), GLOW1: (8, 8, 8), GLOW2: (16, 16, 16),
        E_OUTLINE: (8, 30, 14), LEAF_LT: (140, 204, 66), LEAF_MID: (92, 172, 62), LEAF_DK: (50, 138, 54), LEAF_RIB: (28, 96, 46),
        LEAF_HI: (188, 232, 110), PAGE: (200, 204, 196), PAGE_LINE: (130, 138, 128), RULE: (64, 72, 64), COVER: (72, 92, 74),
        IVY1: (0, 8, 0), IVY2: (8, 16, 8), IVY3: (8, 24, 16), IVY4: (16, 32, 24), IVY5: (24, 40, 32),
    },
    "sepia": {
        BG: (56, 32, 16), NAME: (248, 240, 208), NAME_LO: (224, 192, 144), NAME_EXT: (32, 16, 8), OUTLINE: (24, 16, 8),
        TAGLINE: (216, 168, 104), GLOW1: (64, 40, 24), GLOW2: (72, 48, 24),
        E_OUTLINE: (30, 17, 8), LEAF_LT: (214, 164, 92), LEAF_MID: (170, 120, 60), LEAF_DK: (124, 82, 40), LEAF_RIB: (88, 55, 26),
        LEAF_HI: (240, 200, 132), PAGE: (236, 220, 184), PAGE_LINE: (180, 152, 108), RULE: (112, 76, 44), COVER: (122, 94, 60),
        IVY1: (64, 40, 16), IVY2: (80, 48, 16), IVY3: (88, 56, 24), IVY4: (104, 64, 24), IVY5: (120, 76, 32),
    },
}

class Canvas:
    def __init__(self):
        self.px = [[BG] * W for _ in range(H)]   # roles, not colours

    def dot(self, x, y, role):
        if 0 <= x < W and 0 <= y < H:
            self.px[y][x] = role

    def get(self, x, y):
        return self.px[y][x] if 0 <= x < W and 0 <= y < H else BG


# ---- The pool of light ----
def dithered(x, y, over):
    """Whether a pixel `over` pixels beyond the edge of a lit area still gets its light: a band of checks four
    pixels wide."""
    if over <= 0:
        return True
    return over <= 4 and (x + y) % 2 == 0


def draw_glow(c, cx, cy, rx, ry, inner=0.5):
    """Two soft steps of light round (cx, cy)."""
    for y in range(H):
        for x in range(W):
            d = math.hypot((x + 0.5 - cx) / rx, (y + 0.5 - cy) / ry)        # 1 at the edge of the outer step
            if dithered(x, y, (d - inner) * ry):
                c.dot(x, y, GLOW2)
            elif dithered(x, y, (d - 1.0) * ry):
                c.dot(x, y, GLOW1)


# The shape of the leaf, in cells of the grid (see leaf_cells).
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

# The book, in cells (see book_cells).
BOOK = {
    "half": 19,       # half its width
    "page": 21,       # the height of a page at its outer edge
    "rise": 4.0,      # how much higher the outer edge of a page is than the spine
    "lift": 2.0,      # how much higher the lower edge of a page is at its outer edge than at the spine
    "foot": 1,        # the spine sticks out one cell under the cover, this many cells to each side of the middle
    "leaf_at": 8,     # how far down the spine the leaf's stem ends
}

# ---- The emblem ----
def outlined(colour):
    """Adds a one cell outline round a shape (a dictionary of cell: role)."""
    out = dict(colour)
    for (x, y) in colour:
        for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1)):
            if (x + dx, y + dy) not in colour:
                out[(x + dx, y + dy)] = E_OUTLINE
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
                colour[(x + dx, y + dy)] = E_OUTLINE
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

def draw_emblem(c, top):
    """Centres the emblem (the book with its leaf) and puts its highest cell at screen row `top`."""
    shapes = [(outlined(book_cells()), 0, 0, BOOK["half"] + 2), (outlined(leaf_cells(LEAF_ON_BOOK)), 0, BOOK["leaf_at"], None)]
    xs = [x + ox for cells, ox, oy, thin in shapes for (x, y) in cells]
    ys = [y + oy for cells, ox, oy, thin in shapes for (x, y) in cells]
    left = (W - (max(xs) - min(xs) + 1) * U) // 2 - min(xs) * U
    for cells, ox, oy, thin in shapes:
        stamp(c, cells, left + ox * U, top + (oy - min(ys)) * U, thin)

# ---- The divider (decision 119) ----
# A small leaf for the middle of the rule, one screen pixel a cell: L light, D dark (its midrib).
SMALL_LEAF = ["......LLL.",
              "....LLLDL.",
              "..LLLLDLL.",
              ".LLLLDLL..",
              ".LLLDLLL..",
              ".LLDLLL...",
              ".DDLL.....",
              "D........."]

def draw_divider(c, top, half):
    """A thin line, `half` screen pixels to each side of the middle, with a gap in its middle that holds a small leaf."""
    mid = W // 2
    for x in range(mid - half, mid + half):
        if abs(x - mid) > 9:
            c.dot(x, top + 4, RULE)
    for y, row in enumerate(SMALL_LEAF):
        for x, ch in enumerate(row):
            if ch != ".":
                c.dot(mid - 5 + x, top + y, LEAF_LT if ch == "L" else LEAF_DK)

# ---- The name ----
# The letters of the name, drawn by hand on the pixel grid: capitals 24 pixels high, small letters 17, vertical
# strokes 5 pixels, horizontal ones 5 in the capitals and 4 in the small letters. "#" is the face of the letter.
GLYPHS = {
    "D": ["##############......",
          "################....",
          "#################...",
          "##################..",
          "###################.",
          "#####........######.",
          "#####.........######",
          "#####..........#####",
          "#####..........#####",
          "#####..........#####",
          "#####..........#####",
          "#####..........#####",
          "#####..........#####",
          "#####..........#####",
          "#####..........#####",
          "#####..........#####",
          "#####..........#####",
          "#####.........######",
          "#####........######.",
          "###################.",
          "##################..",
          "#################...",
          "################....",
          "##############......"],
    "S": ["....##########....",
          "..##############..",
          ".################.",
          ".################.",
          "######......######",
          "#####........####.",
          "#####.........##..",
          "#####.............",
          "######............",
          ".##########.......",
          ".#############....",
          "..##############..",
          "..##############..",
          "....#############.",
          ".......##########.",
          "............######",
          ".............#####",
          "..##.........#####",
          ".####........#####",
          "######......######",
          ".################.",
          ".################.",
          "..##############..",
          "....##########...."],
    "L": ["#####..........",
          "#####..........",
          "#####..........",
          "#####..........",
          "#####..........",
          "#####..........",
          "#####..........",
          "#####..........",
          "#####..........",
          "#####..........",
          "#####..........",
          "#####..........",
          "#####..........",
          "#####..........",
          "#####..........",
          "#####..........",
          "#####..........",
          "#####..........",
          "#####..........",
          "###############",
          "###############",
          "###############",
          "###############",
          "##############."],
    "e": ["....##########....",
          "...############...",
          "..##############..",
          ".################.",
          "######......######",
          "#####........#####",
          "#####........#####",
          "#####........#####",
          "##################",
          "##################",
          "##################",
          "#####.............",
          "######............",
          ".################.",
          "..##############..",
          "...############...",
          "....##########...."],
    "a": ["....##############",
          "...###############",
          "..################",
          ".#################",
          "######.......#####",
          "#####........#####",
          "#####........#####",
          "#####........#####",
          "#####........#####",
          "#####........#####",
          "#####........#####",
          "######.......#####",
          ".#################",
          "..################",
          "...###############",
          "....##############",
          "....##############"],
    "f": [".....#######.",
          "...##########",
          "..###########",
          "..###########",
          "..#####......",
          "..#####......",
          "..#####......",
          "############.",
          "############.",
          "############.",
          "############.",
          "..#####......",
          "..#####......",
          "..#####......",
          "..#####......",
          "..#####......",
          "..#####......",
          "..#####......",
          "..#####......",
          "..#####......",
          "..#####......",
          "..#####......",
          "..#####......",
          "..#####......"],
}
CAP = 24


def make_glyphs():
    g = {}
    for ch, rows in GLYPHS.items():
        off = CAP - len(rows)              # the small letters sit on the baseline
        g[ch] = (len(rows[0]), {(x, y + off) for y, row in enumerate(rows) for x, v in enumerate(row) if v == "#"})
    return g


GAP = 3


def draw_name(c, text, top):
    g = make_glyphs()
    total = sum(g[ch][0] for ch in text) + GAP * (len(text) - 1)
    left = (W - total - 2) // 2
    face = set()
    x = left
    for ch in text:
        w, px = g[ch]
        face |= {(x + gx, top + gy) for gx, gy in px}
        x += w + GAP
    ext = {(x + dx, y + dy) for (x, y) in face for dx, dy in ((0, 1), (0, 2), (1, 2), (1, 3), (0, 3))} - face
    body = face | ext
    for (x, y) in body:
        for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1)):
            if (x + dx, y + dy) not in body:
                c.dot(x + dx, y + dy, OUTLINE)
    for (x, y) in ext:
        c.dot(x, y, NAME_EXT)
    for (x, y) in face:
        row = y - top
        lo = row >= 15 or (row == 14 and (x + y) % 2 == 0)
        c.dot(x, y, NAME_LO if lo else NAME)
    return left, total


# ---- The tagline ----
def load_font6x12():
    """The 256 glyphs of the built-in 6x12 font: 12 bytes each, bit 0 is the leftmost pixel."""
    text = (ROOT / "source/font_6x12.c").read_text()
    body = text[text.index("font_6x12_data"):]
    values = [int(v, 16) for v in re.findall(r"0x[0-9a-fA-F]{2}", body[:body.index("};")])]
    assert values[:4] == [0x44, 0x53, 0x4C, 0x46] and values[5:7] == [6, 12], values[:8]   # "DSLF", 6 wide, 12 high
    return [values[8 + i * 12: 8 + i * 12 + 12] for i in range(256)]


def draw_tagline(c, text, top, role):
    glyphs = load_font6x12()
    left = (W - len(text) * 6) // 2
    for i, ch in enumerate(text):
        for y, bits in enumerate(glyphs[ord(ch)]):
            for b in range(6):
                if (bits >> b) & 1:
                    c.dot(left + i * 6 + b, top + y, role)


# ---- The ivy ----
# Ivy climbing from the two bottom corners and part of the way up the sides, thinning out as it rises and gone by the
# upper third, so the ground of the picture is weighted and its top stays open. Depth comes from four layers: "ghost"
# leaves in checks of the faintest tone, "far" leaves in one flat tone, "mid" and "near" leaves with a lit half (towards
# the upper left, like the book) and a shaded half, and on each side one or two "lit" leaves that catch a little more
# light. A nearer leaf is cut out of what lies behind it by a one pixel gap of the ground. The ivy only ever replaces
# ground pixels and keeps clear of everything else.
# The leaves, drawn by hand pixel by pixel, one grid per size and pose (no leaf is rotated or sheared by the program).
# Sizes: A about 11 pixels across, B 9, C 7, D 5. Poses: "up" flat-on with its tip up, "tl"/"tr" turned with the tip
# to the upper left/right, "fs" foreshortened (turned away, one side lobe hidden). Each grid's "o" is where the stalk joins
# the leaf (it is drawn as stalk); "#" is the leaf, "+" its lit part (the lobe turned to the light, upper left), "-" its
# shaded part (the sinuses and the side away from the light), "v" a pale vein fanning out from the base.
IVY_SPRITES = {
    "A_up": [".....+.....",
            "....++#....",
            "....+v#....",
            "...++v##...",
            ".+.++v##.#.",
            "++v##v##v#-",
            "++#v#v#v#--",
            ".+######--.",
            "..##-.#--..",
            ".....o....."],
    "A_tl": ["..+........",
             "..++#......",
             "..+v##.###.",
             "..+#v#-###.",
             "...#v###v-.",
             ".++##v#v-..",
             ".+vv###--..",
             "++###--....",
             "...#--.o..."],
    "A_tr": ["........+..",
             "......++#..",
             ".++#.+#v#..",
             ".++#-#v##..",
             ".+v###v#...",
             "..#v#v##-#.",
             "..#####vv-.",
             "....####---",
             "...o.#--..."],
    "B_up": ["....+....",
             "...++#...",
             "..++v##..",
             "+.+#v##.#",
             "++v#v##--",
             ".+##v##-.",
             "..##.#-..",
             "....o...."],
    "B_tl": ["..+......",
             "..++#....",
             "..+v##.#.",
             "..+#v#v#.",
             ".+v#v##-.",
             "++####--.",
             "..#--....",
             "...-.o..."],
    "B_tr": ["......+..",
             "....++#..",
             ".+.+#v#..",
             ".+v#v##..",
             ".+##v#v-.",
             ".######--",
             "....#--..",
             "...o.-..."],
    "B_fs": ["...+..",
             "..++#.",
             "..+v#.",
             "+.+v#-",
             "++#v#-",
             ".+#v--",
             "..#-..",
             "..o..."],
    "C_up": ["...+...",
            "..++#..",
            ".++##-.",
            "++###--",
            ".+##--.",
            "..#.-..",
            "...o..."],
    "C_tl": [".+.....",
             ".++....",
             ".+##...",
             "++###-.",
             ".###--.",
             "..#-.o."],
    "C_tr": [".....+.",
             "....+#.",
             "...+##.",
             ".++###-",
             ".###--.",
             ".o.#-.."],
    "D_up": ["..+..",
             ".++#.",
             "++##-",
             ".#.-.",
             "..o.."],
    "D_tl": [".+...",
             ".+#..",
             "++#-.",
             ".#-..",
             "...o."],
    "D_tr": ["...+.",
             "..+#.",
             ".+##-",
             "..#-.",
             ".o..."],
}
# the role of each mark of a sprite, by depth (the lit part, the leaf, the shaded part, the veins and the stalk)
IVY_TONES = {
    "ghost": {"+": IVY1, "#": IVY1, "-": IVY1, "v": IVY1, "o": IVY1},
    "far":   {"+": IVY1, "#": IVY1, "-": IVY1, "v": IVY1, "o": IVY1},
    "mid":   {"+": IVY3, "#": IVY2, "-": IVY1, "v": IVY3, "o": IVY1},
    "near":  {"+": IVY4, "#": IVY3, "-": IVY2, "v": IVY4, "o": IVY2},
    "lit":   {"+": IVY5, "#": IVY4, "-": IVY3, "v": IVY5, "o": IVY2},
}
IVY_ORDER = ["ghost", "far", "mid", "near", "lit"]
IVY_BOX = (8, 8, 247, 183)          # inside the edges tw wants clear
IVY_CLEAR = 3                       # pixels kept free round everything that is not ground
IVY_FADE = 100                      # above this row the runners are dotted, fading out


def spline(points, steps=16):
    """A smooth curve through the points (Catmull-Rom)."""
    pts = [points[0]] + list(points) + [points[-1]]
    out = []
    for i in range(1, len(pts) - 2):
        p0, p1, p2, p3 = pts[i - 1], pts[i], pts[i + 1], pts[i + 2]
        for s in range(steps):
            t = s / steps
            out.append(tuple(0.5 * (2 * p1[k] + (p2[k] - p0[k]) * t + (2 * p0[k] - 5 * p1[k] + 4 * p2[k] - p3[k]) * t * t
                                    + (3 * p1[k] - p0[k] - 3 * p2[k] + p3[k]) * t ** 3) for k in (0, 1)))
    out.append(points[-1])
    return out


def pixel_path(points):
    """A smooth curve through the points as a clean one pixel line (8-connected, without L-shaped corners)."""
    px = []
    for (x, y) in spline(points):
        p = (int(math.floor(x + 0.5)), int(math.floor(y + 0.5)))
        if not px:
            px.append(p)
            continue
        x0, y0 = px[-1]
        n = max(abs(p[0] - x0), abs(p[1] - y0))
        for i in range(1, n + 1):
            q = (x0 + round((p[0] - x0) * i / n), y0 + round((p[1] - y0) * i / n))
            if q != px[-1]:
                px.append(q)
    out = []
    for i, p in enumerate(px):
        if out and i + 1 < len(px) and abs(out[-1][0] - px[i + 1][0]) == 1 and abs(out[-1][1] - px[i + 1][1]) == 1:
            continue
        out.append(p)
    return out


def ivy_leaf(ax, ay, name):
    """A leaf sprite placed with its "o" (where the stalk joins it) at (ax, ay): {pixel: mark}, marks "+#-v"."""
    rows = IVY_SPRITES[name]
    ox, oy = next((x, y) for y, row in enumerate(rows) for x, ch in enumerate(row) if ch == "o")
    return {(ax + x - ox, ay + y - oy): ch for y, row in enumerate(rows) for x, ch in enumerate(row) if ch in "+#-v"}


# The ivy: runners (their points from the root up, and their depth) and leaves (where the stalk joins the leaf, the
# sprite and the depth). Each leaf is on a stalk from the nearest runner. The leaves get smaller and further back as
# the ivy rises, and neighbours face different ways, turned towards the light or away from it.
IVY_RUNNERS = [
    ([(11, 183), (16, 177), (22, 172), (25, 164), (23, 154), (19, 145), (16, 135), (15, 124), (17, 113), (16, 102), (14, 93), (15, 86)], "near"),
    ([(16, 177), (24, 181), (31, 181), (36, 179)], "mid"),
    ([(14, 179), (11, 170), (10, 161), (11, 155)], "far"),
    ([(24, 168), (29, 160), (30, 150), (30, 141), (28, 133)], "far"),
    ([(244, 183), (240, 176), (235, 170), (233, 161), (236, 151), (239, 141), (240, 130), (237, 119), (239, 108), (241, 101)], "near"),
    ([(240, 176), (232, 181), (225, 181), (220, 178)], "mid"),
    ([(242, 179), (245, 171), (246, 165)], "far"),
    ([(234, 167), (229, 160), (227, 150), (227, 141)], "far"),
]
IVY_LEAVES = [
    # left: a few leaves at the root, thinning as it climbs, each on its stalk with ground round it
    (16, 180, "A_up", "near"), (34, 177, "B_up", "far"), (28, 166, "A_tr", "near"), (12, 162, "B_tr", "mid"),
    (32, 154, "C_tr", "mid"), (25, 147, "A_up", "lit"), (28, 132, "C_up", "ghost"),
    (13, 125, "B_tl", "mid"), (19, 113, "C_tr", "mid"),
    (20, 102, "C_up", "mid"), (13, 93, "D_tl", "ghost"), (17, 86, "D_tr", "ghost"),
    # right: the same plant, not its mirror image
    (240, 180, "A_tl", "near"), (220, 177, "B_tl", "far"), (229, 167, "A_up", "near"),
    (237, 156, "A_tr", "lit"), (225, 150, "B_tl", "mid"), (241, 140, "B_fs", "near"),
    (227, 139, "C_up", "ghost"), (235, 127, "B_up", "mid"), (240, 115, "C_tr", "mid"),
    (236, 106, "C_tl", "far"), (240, 98, "D_up", "ghost"),
]

def draw_ivy(c):
    x0, y0, x1, y1 = IVY_BOX
    # what the ivy must keep clear of: every pixel that is not ground, and a margin round it
    keep = set()
    for y in range(H):
        for x in range(W):
            if c.px[y][x] != BG:
                for dy in range(-IVY_CLEAR, IVY_CLEAR + 1):
                    for dx in range(-IVY_CLEAR, IVY_CLEAR + 1):
                        keep.add((x + dx, y + dy))
    layer = {}                                          # pixel: (depth index, role)

    def put(x, y, d, role):
        if not (x0 <= x <= x1 and y0 <= y <= y1) or (x, y) in keep:
            return False
        if role == BG:
            layer.pop((x, y), None)
        else:
            layer[(x, y)] = (d, role)
        return True

    runners = [(pixel_path(pts), depth) for pts, depth in IVY_RUNNERS]
    for d, depth in enumerate(IVY_ORDER):
        tones = IVY_TONES[depth]
        for path, rd in runners:
            if rd == depth:
                for i, (x, y) in enumerate(path):
                    if (depth != "ghost" and y >= IVY_FADE) or (x + y) % 2 == 0:   # dotted where it fades out
                        put(x, y, d, IVY2 if depth == "near" and i < 10 else IVY1)
                    if depth == "near" and i < 6:            # the old wood at the root is thicker
                        put(x + 1, y, d, IVY1)
        for ax, ay, name, ld in IVY_LEAVES:
            if ld != depth:
                continue
            leaf = ivy_leaf(ax, ay, name)
            sx, sy = min(((px - ax) ** 2 + (py - ay) ** 2, (px, py)) for path, _ in runners for (px, py) in path
                         if (px, py) not in leaf)[1]
            n = max(abs(sx - ax), abs(sy - ay))
            if n > 5:
                print(f"ivy leaf at {ax},{ay}: a stalk of {n}", file=sys.stderr)
            for i in range(1, n + 1):                       # the stalk, from the runner to the leaf
                if depth != "ghost" or i % 2 == 0:
                    put(sx + round((ax - sx) * i / n), sy + round((ay - sy) * i / n), d, tones["o"])
            for (x, y) in leaf:                             # a gap of ground where it lies over something further back
                for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1)):
                    q = (x + dx, y + dy)
                    if q not in leaf and q in layer and layer[q][0] < d:
                        put(q[0], q[1], d, BG)
            for (x, y), mark in leaf.items():
                if depth == "ghost" and (x + y) % 2:
                    continue
                if not put(x, y, d, tones[mark]):
                    print(f"ivy leaf at {ax},{ay} clipped at {x},{y}", file=sys.stderr)
    for (x, y), (d, role) in layer.items():
        c.dot(x, y, role)


# Where things are, in screen pixels from the top. The glow is centred on the emblem (a little below the middle of
# its box, where the book's weight is), and ends above the name.
LAYOUT = {"emblem": 21, "glow": (62, 74, 43), "name": 114, "rule": 149, "tagline": 161}
RULE_HALF = 60      # the rule reaches from x 68 to 187: as wide as the name with its shadow


def build():
    c = Canvas()
    gy, grx, gry = LAYOUT["glow"]
    draw_glow(c, W // 2, gy, grx, gry)
    draw_emblem(c, LAYOUT["emblem"])
    draw_name(c, "DSLeaf", LAYOUT["name"])
    draw_divider(c, LAYOUT["rule"], RULE_HALF)
    draw_tagline(c, "A better way to read on DS", LAYOUT["tagline"], TAGLINE)
    if "--no-ivy" not in sys.argv:
        draw_ivy(c)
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
    canvas = build()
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
