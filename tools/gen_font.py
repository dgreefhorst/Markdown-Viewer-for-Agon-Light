#!/usr/bin/env python3
"""Generate src/font_pretty.h from Spleen 8x16 BDF (BSD-2-Clause).

Usage:
    # fetch the source font once (needs network)
    curl -L -o spleen-8x16.bdf \
      https://raw.githubusercontent.com/fcambus/spleen/master/spleen-8x16.bdf
    python3 tools/gen_font.py spleen-8x16.bdf src/font_pretty.h

Fonts are all 8 px wide, 16 px tall so the VDP text grid stays uniform
(80 columns, and rows = canvas height / 16). This lets us swap fonts per
run without breaking wrapping or scrolling.

  MD_FONT_BODY   8x16 regular
  MD_FONT_ITAL   8x16 italic    (synthesised skew)
  MD_FONT_HEAD_T 8x16 top half of a vertically doubled regular glyph
  MD_FONT_HEAD_B 8x16 bottom half of the same glyph

A heading is drawn as two consecutive text rows using HEAD_T then HEAD_B,
which makes the text visually twice as tall while remaining on the grid.
Bold is *not* a separate glyph set: it is shown as brighter white text.

Box-drawing bytes 0x80..0x87 are replaced with 8x16 line glyphs, matching
the byte values the markdown table renderer emits.
"""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
BDF = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, "spleen-8x16.bdf")
OUT = sys.argv[2] if len(sys.argv) > 2 else "font_pretty.h"

H = 16


def parse_bdf(path):
    glyphs, enc, in_bitmap, rows = {}, None, False, None
    with open(path, "r", encoding="latin-1") as f:
        for line in f:
            line = line.rstrip("\n")
            if line.startswith("ENCODING"):
                enc = int(line.split()[1])
            elif line.startswith("BITMAP"):
                in_bitmap, rows = True, []
            elif line.startswith("ENDCHAR"):
                if enc is not None and rows is not None:
                    glyphs[enc] = rows
                enc, in_bitmap, rows = None, False, None
            elif in_bitmap and line.strip():
                rows.append(int(line.strip(), 16))
    return glyphs


def blank():
    return [0] * H


def box_glyphs():
    V, Hh, R, L = 0x18, 0xFF, 0x1F, 0xF8
    return {
        0x80: [0x00] * 7 + [Hh, Hh] + [0x00] * 7,   # horizontal
        0x81: [V] * H,                              # vertical
        0x82: [0x00] * 7 + [R, R] + [V] * 7,        # top-left
        0x83: [0x00] * 7 + [L, L] + [V] * 7,        # top-right
        0x84: [V] * 7 + [R, R] + [0x00] * 7,        # bottom-left
        0x85: [V] * 7 + [L, L] + [0x00] * 7,        # bottom-right
        0x86: [V] * 7 + [R, R] + [V] * 7,           # tee left
        0x87: [V] * 7 + [L, L] + [V] * 7,           # tee right
    }


def latin1_map(glyphs, box):
    out = {}
    for b in range(256):
        if 0x80 <= b <= 0x87:
            out[b] = box[b]
        elif 0x20 <= b <= 0x7E or 0xA0 <= b <= 0xFF:
            out[b] = glyphs.get(b, blank())
        else:
            out[b] = blank()
    return out


def italic(rows):
    return [((r >> (2 - (y * 3 // 16))) & 0xFF) for y, r in enumerate(rows)]


def doubled(rows):
    out = []
    for r in rows:
        out.append(r)
        out.append(r)
    return out


def emit(name, table, f):
    f.write("static const unsigned char %s[256*%d] = {\n" % (name, H))
    for b in range(256):
        f.write("  " + ",".join("0x%02X" % v for v in table[b]) + ", /* %3d */\n" % b)
    f.write("};\n\n")


def main():
    glyphs = parse_bdf(BDF)
    box = box_glyphs()
    m = latin1_map(glyphs, box)

    body = dict(m)
    ital = {b: (box[b] if 0x80 <= b <= 0x87 else italic(m[b])) for b in range(256)}
    head_t = {b: doubled(m[b])[0:16] for b in range(256)}
    head_b = {b: doubled(m[b])[16:32] for b in range(256)}

    with open(OUT, "w") as f:
        f.write("/* Generated from Spleen 8x16 (BSD-2-Clause),\n")
        f.write("   Copyright (c) 2018-2026 Frederic Cambus, https://www.cambus.net/\n")
        f.write("   Converted for the Agon VDP font API. All fonts are 8x16.\n")
        f.write("   Heading glyphs are split into a top and bottom half. */\n")
        f.write("#ifndef MD_FONT_PRETTY_H\n#define MD_FONT_PRETTY_H\n\n")
        emit("MD_FONT_BODY", body, f)
        emit("MD_FONT_ITAL", ital, f)
        emit("MD_FONT_HEAD_T", head_t, f)
        emit("MD_FONT_HEAD_B", head_b, f)
        f.write("#endif\n")
    print("wrote %s (%d bytes of glyph data)" % (OUT, 256 * H * 4))


if __name__ == "__main__":
    main()
