#!/usr/bin/env python3
"""Writes the tables of two marks on one letter, and of letters that change shape, in ui/thai_anchors.hpp, as HarfBuzz places them with the app's own fonts, and
tools/tests/thai_expected.txt, what tools/tests/thai_test.cpp compares the app with. Needs uharfbuzz and fonttools.

    make_thai_table.py [every]     every: all the consonants in the expected file, not only a few"""
import re, sys
from pathlib import Path
import uharfbuzz as hb
from fontTools.ttLib import TTFont

ROOT = Path(__file__).resolve().parent.parent
FIRST = [0x0E31, 0x0E34, 0x0E35, 0x0E36, 0x0E37, 0x0E4D]  # what sits on the letter
SECOND = [0x0E48, 0x0E49, 0x0E4A, 0x0E4B, 0x0E4C]  # what sits on that
BELOW = [0x0E38, 0x0E39]
AM = 0x0E33
WIDE, NARROW = chr(0x0E01), chr(0x0E1B)  # the letters with a tall right side take narrow marks, moved to the left


class Shaper:
    def __init__(self, weight):
        path = str(ROOT / f"app/fonts/NotoSansThai-{weight}.ttf")
        self.font, self.glyf = hb.Font(hb.Face(hb.Blob.from_file_path(path))), TTFont(path)
        self.names = self.glyf.getGlyphOrder()

    def __call__(self, text):  # [(glyph, x, y down)]
        b = hb.Buffer(); b.add_str(text); b.guess_segment_properties(); hb.shape(self.font, b)
        x, out = 0, []
        for info, p in zip(b.glyph_infos, b.glyph_positions):
            out.append((info.codepoint, x + p.x_offset, -p.y_offset)); x += p.x_advance
        return out

    def ink(self, text):  # the box of every glyph with something to see: x0 y0 x1 y1
        for glyph, x, y in self(text):
            g = self.glyf["glyf"][self.names[glyph]]
            if g.numberOfContours:
                yield from (x + g.xMin, y - g.yMax, x + g.xMax, y - g.yMin)


header = ROOT / "ui/thai_anchors.hpp"
source, lines = header.read_text(encoding="utf-8"), []
for weight in ("Regular", "Bold"):
    shape, rows = Shaper(weight), []
    for first in FIRST:
        for second in SECOND:
            for narrow, base in enumerate((WIDE, NARROW)):
                _, a, b = shape(base + chr(first) + chr(second))
                rows.append(f"    {{0x{first:04X}, 0x{second:04X}, {narrow}, {b[1] - a[1]}, {b[2] - a[2]}, {b[0]}}},")
    forms, plain = [], lambda text: shape(text)[0][0]
    for base in range(0x0E01, 0x0E2F):
        for mark in FIRST + [0x0E47] + SECOND + BELOW + [0x0E3A]:
            a, b = shape(chr(base) + chr(mark))
            if a[0] != plain(chr(base)):
                forms.append(f"    {{0x{base:04X}, 0x{mark:04X}, {a[0]}, {b[0] if b[0] != plain(chr(mark)) else 0}, {b[1]}, {b[2]}}},")
    for name, table in (("Stacked", rows), ("Forms", forms)):
        source, n = re.subn(rf"(k{weight}{name}\[\] = \{{\n).*?(\n\}};)", lambda m: m[1] + "\n".join(table) + m[2], source, flags=re.S)
        assert n == 1
        source, n = re.subn(rf"(k{weight}{name}, )\d+", lambda m: m[1] + str(len(table)), source)
        assert n == 1
    bases = range(0x0E01, 0x0E2F) if "every" in sys.argv else [0x0E01, 0x0E0D, 0x0E0F, 0x0E17, 0x0E19, 0x0E1B, 0x0E1F, 0x0E2C]
    above = FIRST + [0x0E47] + SECOND
    clusters = [[m] for m in above + BELOW + [AM]] + [[a, b] for a in FIRST[:-1] + BELOW for b in SECOND[:4]] + [[0x0E34, 0x0E4C], [0x0E38, 0x0E4C]] + [[t, AM] for t in SECOND[:4]]
    for base in bases:
        for marks in clusters:
            text = chr(base) + "".join(map(chr, marks))
            lines.append(" ".join([weight[0], text, *map(str, shape.ink(text))]))
header.write_text(source, encoding="utf-8")
(ROOT / "tools/tests/thai_expected.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")
print(len(lines), "clusters")
