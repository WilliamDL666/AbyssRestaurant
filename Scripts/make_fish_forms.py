# Derives every stage of each fish from its own fillet picture (UI_Fillet_N.png), so the yellowtail looks like the
# same yellowtail on the board, in the pan, on the plate and in the pot:
#   UI_Steak_N_Raw / _Cooked / _Burnt (512x256)   a block cut from the fillet; seared = browned + grill marks
#   UI_Slice_N (256x256)                           a thin slanted slice of the fillet (sashimi / nigiri topping)
#   UI_Poach_N (256x256)                           a chunk simmered in the stew: flesh gone opaque and pale
#   python make_fish_forms.py <SourceArt/Food>
import sys, os, math
from PIL import Image, ImageDraw, ImageFilter, ImageChops, ImageEnhance

SRC = sys.argv[1]
OUT = os.path.join(SRC, "forms")
os.makedirs(OUT, exist_ok=True)


def rounded_mask(size, r):
    m = Image.new("L", size, 0)
    ImageDraw.Draw(m).rounded_rectangle([0, 0, size[0] - 1, size[1] - 1], r, fill=255)
    return m.filter(ImageFilter.GaussianBlur(1.5))


def grade(img, mul, add=(0, 0, 0), sat=1.0):
    r, g, b, a = img.split()
    rgb = Image.merge("RGB", (r, g, b))
    rgb = ImageEnhance.Color(rgb).enhance(sat)
    r, g, b = rgb.split()
    ch = [c.point(lambda v, m=m, d=d: max(0, min(255, int(v * m + d)))) for c, m, d in zip((r, g, b), mul, add)]
    return Image.merge("RGBA", (*ch, a))


def fit(img, size):
    """paste img centred into a transparent canvas of size, scaled to fit"""
    c = Image.new("RGBA", size, (0, 0, 0, 0))
    t = img.copy()
    t.thumbnail((size[0] - 16, size[1] - 16), Image.LANCZOS)
    c.alpha_composite(t, ((size[0] - t.size[0]) // 2, (size[1] - t.size[1]) // 2))
    return c


def shadow(img, off=6, blur=7, alpha=90):
    a = img.split()[3].point(lambda v: v * alpha // 255)
    sh = Image.new("RGBA", img.size, (20, 10, 5, 0))
    sh.putalpha(a.filter(ImageFilter.GaussianBlur(blur)))
    out = Image.new("RGBA", img.size, (0, 0, 0, 0))
    out.alpha_composite(sh, (0, off))
    out.alpha_composite(img)
    return out


for f in range(3):
    fil = Image.open(os.path.join(SRC, "ui", "UI_Fillet_%d.png" % f)).convert("RGBA")
    x0, y0, x1, y1 = fil.split()[3].getbbox()
    W, H = x1 - x0, y1 - y0
    # --- steak: a block from the thick part of the fillet (the left 20..62 %)
    bx0, bx1 = x0 + int(W * 0.18), x0 + int(W * 0.60)
    # rows where the fillet is solid across the whole block
    a = fil.split()[3]
    rows = [y for y in range(y0, y1) if min(a.getpixel((bx0, y)), a.getpixel((bx1, y))) > 200]
    by0, by1 = min(rows), max(rows)
    block = fil.crop((bx0, by0, bx1, by1))
    block = block.resize((440, 200), Image.LANCZOS)
    m = rounded_mask(block.size, 34)
    block.putalpha(ImageChops.multiply(block.split()[3], m))
    # a slightly lighter cut face along the bottom edge for thickness
    raw = Image.new("RGBA", (440, 222), (0, 0, 0, 0))
    side = grade(block, (0.82, 0.78, 0.78))
    raw.alpha_composite(side, (0, 22))
    raw.alpha_composite(block, (0, 0))
    fit(shadow(raw), (512, 256)).save(os.path.join(OUT, "UI_Steak_%d_Raw.png" % f))

    def seared(dark):
        s = grade(raw, (0.80 - 0.5 * dark, 0.60 - 0.42 * dark, 0.42 - 0.3 * dark), (48 - 36 * dark, 24 - 18 * dark, 4), 0.55)
        # browned edges
        edge = Image.new("L", s.size, 0)
        ImageDraw.Draw(edge).rounded_rectangle([10, 8, s.size[0] - 11, s.size[1] - 9], 34, outline=255, width=22)
        edge = edge.filter(ImageFilter.GaussianBlur(10))
        dk = grade(s, (0.55, 0.45, 0.4))
        s = Image.composite(dk, s, ImageChops.multiply(edge, s.split()[3]))
        # grill marks
        gm = Image.new("L", s.size, 0)
        d = ImageDraw.Draw(gm)
        for k in range(4):
            x = 70 + k * 92
            d.line([(x, 168), (x + 70, 40)], fill=235, width=13)
        gm = gm.filter(ImageFilter.GaussianBlur(4))
        inner = Image.new("L", s.size, 0)
        ImageDraw.Draw(inner).rounded_rectangle([34, 30, s.size[0] - 35, s.size[1] - 40], 30, fill=255)
        gm = ImageChops.multiply(gm, inner.filter(ImageFilter.GaussianBlur(12)))
        mark = Image.new("RGBA", s.size, (int(40 - 30 * dark), int(18 - 14 * dark), 6, 255))
        s = Image.composite(mark, s, gm.point(lambda v: int(v * (200 + 55 * dark)) // 255))
        return fit(shadow(s), (512, 256))
    seared(0.0).save(os.path.join(OUT, "UI_Steak_%d_Cooked.png" % f))
    seared(1.0).save(os.path.join(OUT, "UI_Steak_%d_Burnt.png" % f))

    # --- slice: a thin piece from the middle, slanted, with the grain showing
    sx0, sx1 = x0 + int(W * 0.30), x0 + int(W * 0.52)
    srows = [y for y in range(y0, y1) if a.getpixel(((sx0 + sx1) // 2, y)) > 200]
    sl = fil.crop((sx0, min(srows), sx1, max(srows)))
    sl = sl.resize((236, 150), Image.LANCZOS)
    big = Image.new("RGBA", (256, 256), (0, 0, 0, 0))
    big.alpha_composite(sl, (10, 52))
    # slanted, softly rounded shape (a cut slice is a long rounded parallelogram)
    m = Image.new("L", (256, 256), 0)
    ImageDraw.Draw(m).rounded_rectangle([0, 0, 1, 1], 0, fill=0)
    ImageDraw.Draw(m).polygon([(14, 196), (66, 58), (244, 58), (192, 196)], fill=255)
    m = m.filter(ImageFilter.GaussianBlur(5)).point(lambda v: 255 if v > 128 else v * 2)
    big.putalpha(ImageChops.multiply(big.split()[3], m))
    big = big.rotate(-8, Image.BICUBIC)
    # a sheen along the top edge
    hl = Image.new("L", (256, 256), 0)
    ImageDraw.Draw(hl).line([(75, 74), (236, 58)], fill=90, width=10)
    hl = ImageChops.multiply(hl.filter(ImageFilter.GaussianBlur(6)), big.split()[3])
    big = Image.composite(Image.new("RGBA", big.size, (255, 255, 255, 255)), big, hl)
    big.putalpha(big.split()[3])
    shadow(big, 5, 6, 80).save(os.path.join(OUT, "UI_Slice_%d.png" % f))

    # --- poached chunk (in the stew): the slice gone opaque and pale, a touch golden from the broth
    po = grade(big, (0.55, 0.55, 0.52), (120, 108, 82), 0.35)
    shadow(po, 4, 5, 60).save(os.path.join(OUT, "UI_Poach_%d.png" % f))
    print("forms for fish", f)

# contact sheet for checking
names = ["Steak_%d_Raw", "Steak_%d_Cooked", "Steak_%d_Burnt", "Slice_%d", "Poach_%d"]
sheet = Image.new("RGBA", (5 * 300, 3 * 170), (40, 60, 90, 255))
for f in range(3):
    for i, n in enumerate(names):
        t = Image.open(os.path.join(OUT, "UI_" + (n % f) + ".png"))
        t.thumbnail((290, 160))
        sheet.alpha_composite(t, (i * 300 + 5, f * 170 + 5))
sheet.save(os.path.join(OUT, "_sheet.png"))
