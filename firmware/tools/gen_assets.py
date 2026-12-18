#!/usr/bin/env python3
"""Generates anti-aliased font and icon bitmaps for the Deck firmware.

Output: src/gfx/assets.h and src/gfx/assets.cpp (8-bit alpha masks in flash).
Run:  python tools/gen_assets.py   (needs: pip install pillow cairosvg)
Only needed when fonts/icons change; generated files are committed.
"""
import io, os
from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
A = os.path.join(HERE, "assets")
OUT = os.path.join(HERE, "..", "src", "gfx")

FULL = [chr(c) for c in range(0x20, 0x7F)] + [chr(c) for c in range(0xA0, 0x180)] + list("•…–—‘’“”„−←→↑↓€₿")
DIGITS = list("0123456789:.,-−°% $€+/")

FONTS = [
    # name, file, px, charset
    ("F12", "Inter-Medium.woff", 12, FULL),
    ("F14", "Inter-SemiBold.woff", 14, FULL),
    ("F17", "Inter-SemiBold.woff", 17, FULL),
    ("F22", "Inter-SemiBold.woff", 22, FULL),
    ("F34", "Inter-Bold.woff", 34, FULL),
    ("F56", "Inter-SemiBold.woff", 56, DIGITS),
    ("F92", "Inter-SemiBold.woff", 92, DIGITS),
    # extra families for the Wallpaper app
    ("P17", "Poppins-Bold.ttf", 17, FULL),
    ("P34", "Poppins-Bold.ttf", 34, FULL),
    ("P56", "Poppins-Bold.ttf", 56, DIGITS),
    ("P92", "Poppins-Bold.ttf", 92, DIGITS),
    ("L17", "Lora-Variable.ttf@SemiBold", 17, FULL),
    ("L34", "Lora-Variable.ttf@SemiBold", 34, FULL),
    ("L56", "Lora-Variable.ttf@SemiBold", 56, DIGITS),
    ("L92", "Lora-Variable.ttf@SemiBold", 92, DIGITS),
    ("M17", "DejaVuSansMono-Bold.ttf", 17, FULL),
    ("M34", "DejaVuSansMono-Bold.ttf", 34, FULL),
    ("M56", "DejaVuSansMono-Bold.ttf", 56, DIGITS),
    ("M92", "DejaVuSansMono-Bold.ttf", 92, DIGITS),
]

ICONS = [
    # name, svg, sizes
    ("sun", "sun-fill.svg", [18, 22, 52]),
    ("moon", "moon-fill.svg", [18, 22, 52]),
    ("cloud", "cloud-fill.svg", [18, 22, 52]),
    ("drop", "drop-fill.svg", [8, 10, 18]),
    ("snow", "snowflake-fill.svg", [8, 10, 18]),
    ("bolt", "lightning-fill.svg", [10, 12, 24]),
    ("fog", "cloud-fog-fill.svg", [18, 22, 52]),
    ("usb", "usb-fill.svg", [44]),
    ("desktop", "desktop-tower-fill.svg", [40]),
    ("music", "music-notes-fill.svg", [16, 40]),
    ("play", "play-fill.svg", [14]),
    ("pause", "pause-fill.svg", [14]),
    ("wifi", "wifi-high-fill.svg", [14, 40]),
    ("cpu", "cpu-fill.svg", [14]),
    ("pin", "map-pin-fill.svg", [12]),
]

def c_ident(s):
    return s.replace("-", "_")

def render_glyph(font, ch):
    l, t, r, b = font.getbbox(ch, anchor="ls")
    adv = font.getlength(ch)
    w, h = max(0, r - l), max(0, b - t)
    if w == 0 or h == 0:
        return 0, 0, 0, 0, adv, b""
    im = Image.new("L", (w + 4, h + 4), 0)
    ImageDraw.Draw(im).text((2 - l, 2 - t), ch, font=font, fill=255, anchor="ls")
    bb = im.getbbox()
    if not bb:
        return 0, 0, 0, 0, adv, b""
    im = im.crop(bb)
    xo = bb[0] - 2 + l
    yo = bb[1] - 2 + t
    return im.width, im.height, xo, yo, adv, im.tobytes()

def gen_fonts(h, c):
    for name, file, px, chars in FONTS:
        var = None
        if "@" in file:
            file, var = file.split("@")
        font = ImageFont.truetype(os.path.join(A, file), px)
        if var:
            font.set_variation_by_name(var)
        asc, desc = font.getmetrics()
        chars = sorted(set(chars), key=ord)
        glyphs, data = [], bytearray()
        for ch in chars:
            try:
                if font.getmask(ch).getbbox() is None and ch != " " and ch != "\u00a0":
                    continue
            except Exception:
                continue
            w, hh, xo, yo, adv, bits = render_glyph(font, ch)
            glyphs.append((ord(ch), w, hh, xo, yo, int(round(adv * 4)), len(data)))
            data += bits
        digit_adv = max(g[5] for g in glyphs if chr(g[0]).isdigit())
        cap = font.getbbox("H", anchor="ls")
        cap_h = -cap[1]
        c.append(f"static const uint8_t {name}_data[] = {{")
        for i in range(0, len(data), 32):
            c.append("  " + ",".join(str(x) for x in data[i:i + 32]) + ",")
        c.append("};")
        c.append(f"static const Glyph {name}_glyphs[] = {{")
        for g in glyphs:
            c.append("  {%d,%d,%d,%d,%d,%d,%d}," % g)
        c.append("};")
        c.append(f"const Font {name} = {{{name}_glyphs, {len(glyphs)}, {name}_data, {asc}, {desc}, {cap_h}, {digit_adv}}};")
        h.append(f"extern const Font {name};")
        print(f"{name}: {len(glyphs)} glyphs, {len(data)} bytes")

def gen_icons(h, c):
    import cairosvg
    for name, file, sizes in ICONS:
        svg = open(os.path.join(A, file), "rb").read()
        for s in sizes:
            png = cairosvg.svg2png(bytestring=svg, output_width=s * 4, output_height=s * 4)
            im = Image.open(io.BytesIO(png)).convert("RGBA").split()[3]
            im = im.resize((s, s), Image.LANCZOS)
            ident = f"I_{c_ident(name)}_{s}"
            c.append(f"static const uint8_t {ident}_d[] = {{" + ",".join(str(x) for x in im.tobytes()) + "};")
            c.append(f"const Icon {ident} = {{{s}, {s}, {ident}_d}};")
            h.append(f"extern const Icon {ident};")

def gen_widget_icons(h, c):
    import cairosvg
    d = os.path.join(A, "widget")
    names = sorted(f[:-4] for f in os.listdir(d) if f.endswith(".svg"))
    rows = []
    for name in names:
        svg = open(os.path.join(d, name + ".svg"), "rb").read()
        ids = []
        for s in (24, 40):
            png = cairosvg.svg2png(bytestring=svg, output_width=s * 4, output_height=s * 4)
            im = Image.open(io.BytesIO(png)).convert("RGBA").split()[3].resize((s, s), Image.LANCZOS)
            ident = f"WI_{c_ident(name)}_{s}"
            c.append(f"static const uint8_t {ident}_d[] = {{" + ",".join(str(x) for x in im.tobytes()) + "};")
            c.append(f"static const Icon {ident} = {{{s}, {s}, {ident}_d}};")
            ids.append(ident)
        rows.append(f'  {{"{name}", &{ids[0]}, &{ids[1]}}},')
    c.append("const NamedIcon WIDGET_ICONS[] = {")
    c += rows
    c.append("};")
    c.append(f"const int WIDGET_ICON_COUNT = {len(rows)};")
    h.append("struct NamedIcon { const char* name; const Icon* small; const Icon* large; };")
    h.append("extern const NamedIcon WIDGET_ICONS[];")
    h.append("extern const int WIDGET_ICON_COUNT;")
    print(f"widget icons: {len(rows)}")

def main():
    h = ["// Generated by tools/gen_assets.py - do not edit", "#pragma once", '#include "font.h"', ""]
    c = ["// Generated by tools/gen_assets.py - do not edit", '#include "assets.h"', ""]
    gen_fonts(h, c)
    gen_icons(h, c)
    gen_widget_icons(h, c)
    open(os.path.join(OUT, "assets.h"), "w").write("\n".join(h) + "\n")
    open(os.path.join(OUT, "assets.cpp"), "w").write("\n".join(c) + "\n")

if __name__ == "__main__":
    main()
