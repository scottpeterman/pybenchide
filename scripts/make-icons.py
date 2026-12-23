#!/usr/bin/env python3
"""Makes resources/icon/ from resources/splash.png: python3 scripts/make-icons.py

The puma's head from 32 pixels up. Below that it is a smudge, so the title bar
and the task bar's small sizes get the letters instead. Needs Pillow and
DejaVu Sans Bold; the results are committed, so a build needs neither.
"""
import pathlib

from PIL import Image, ImageDraw, ImageEnhance, ImageFont

ROOT = pathlib.Path(__file__).resolve().parent.parent
OUT = ROOT / "resources" / "icon"
HEAD = (800, 0, 1420, 620)  # in splash.png
BACK = (4, 16, 24)
TEAL = (45, 242, 224)
FONT = "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"


def rounded(im):
    n = im.width
    mask = Image.new("L", (n * 4, n * 4), 0)
    ImageDraw.Draw(mask).rounded_rectangle((0, 0, n * 4 - 1, n * 4 - 1), n * 4 * 0.2, fill=255)
    im = im.convert("RGBA")
    im.putalpha(mask.resize((n, n), Image.LANCZOS))
    return im


def head(n):
    im = Image.open(ROOT / "resources" / "splash.png").convert("RGB").crop(HEAD)
    im = ImageEnhance.Brightness(ImageEnhance.Contrast(im).enhance(1.25)).enhance(1.25)
    return rounded(im.resize((n, n), Image.LANCZOS))


def letters(n):
    k = 16
    im = Image.new("RGB", (n * k, n * k), BACK)
    d = ImageDraw.Draw(im)
    font = ImageFont.truetype(FONT, int(n * k * 0.66))
    x0, y0, x1, y1 = d.textbbox((0, 0), "Py", font=font)
    x, y = (n * k - (x1 - x0)) / 2 - x0, (n * k - (y1 - y0)) / 2 - y0
    d.text((x, y), "P", font=font, fill="white")
    d.text((x + d.textlength("P", font=font), y), "y", font=font, fill=TEAL)
    return rounded(im.resize((n, n), Image.LANCZOS))


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    sizes = {n: letters(n) for n in (16, 20, 24)} | {n: head(n) for n in (32, 48, 64, 128, 256, 512)}
    for n in (16, 24, 32, 48, 64, 128, 256):
        sizes[n].save(OUT / f"pybenchide-{n}.png")
    ico = [sizes[n] for n in (256, 128, 64, 48, 32, 24, 20, 16)]
    # Bitmaps, not PNGs: rc.exe has not always taken PNGs at the small sizes.
    ico[0].save(OUT / "pybenchide.ico", sizes=[i.size for i in ico], append_images=ico[1:],
                bitmap_format="bmp")
    # The Mac draws no 16 px title bar icon, and wants a margin round the tile.
    tile = Image.new("RGBA", (1024, 1024))
    tile.paste(head(824), (100, 100))
    tile.save(OUT / "pybenchide.icns")


main()
