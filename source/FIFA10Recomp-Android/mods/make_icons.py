"""Builds the Windows icons for fifa10.exe and the launcher from the game's own dashboard art.

The disc's `nxeart` package (Xbox 360 dashboard theme) holds nxebg.jpg, a 1920x1080 picture with the
EA SPORTS badge and the FIFA 10 wordmark on the green pitch background. The icons are cut from it:

    game/res/fifa10.ico     badge + wordmark (48-256 px), the red "10" alone at 16-32 px
    launcher/launcher.ico   the same with a red "play" badge in the corner

    python mods/make_icons.py "<extracted ISO folder>"
"""

import io
import os
import sys

from PIL import Image, ImageChops, ImageDraw, ImageFilter

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SIZES = [256, 128, 64, 48, 32, 24, 16]
SMALL = 32            # this size and below show only the "10"
S = 1024              # working resolution

# regions of nxebg.jpg (1920x1080)
LOGO_BOX = (325, 108, 885, 668)     # badge + "FIFA 10", square
TEN_BOX = (680, 466, 846, 632)      # the red "10", square
PITCH_BOX = (40, 640, 340, 940)     # plain pitch texture


def nxebg(data_root):
    pkg = open(os.path.join(data_root, "nxeart"), "rb").read()
    if pkg[:4] not in (b"PIRS", b"LIVE", b"CON "):
        raise SystemExit("nxeart is not an Xbox 360 package")
    start = pkg.find(b"\xff\xd8\xff", 0xC000)          # first file in the package: nxebg.jpg
    im = Image.open(io.BytesIO(pkg[start:]))   # the decoder stops at the image's own end marker
    im.load()
    if im.size != (1920, 1080):
        raise SystemExit(f"unexpected nxebg size {im.size}")
    return im.convert("RGB")


def rounded_mask(size, radius):
    m = Image.new("L", (size * 4, size * 4), 0)
    ImageDraw.Draw(m).rounded_rectangle((0, 0, size * 4 - 1, size * 4 - 1), radius * 4, fill=255)
    return m.resize((size, size), Image.LANCZOS)


def tile(bg, box, zoom_border=True):
    """square crop -> rounded tile with a thin light rim (visible on dark taskbars)"""
    art = bg.crop(box).resize((S, S), Image.LANCZOS)
    # gentle vignette lift so the tile is not too dark at small sizes
    art = Image.blend(art, Image.new("RGB", (S, S), (34, 70, 30)), 0.12)
    tile_img = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    radius = int(S * 0.19)
    tile_img.paste(art, (0, 0), rounded_mask(S, radius))
    if zoom_border:
        rim = Image.new("RGBA", (S, S), (0, 0, 0, 0))
        d = ImageDraw.Draw(rim)
        w = int(S * 0.018)
        d.rounded_rectangle((w // 2, w // 2, S - 1 - w // 2, S - 1 - w // 2), radius - w // 2,
                            outline=(255, 255, 255, 70), width=w)
        tile_img = Image.alpha_composite(tile_img, rim)
    return tile_img


def play_badge(img, frac, where="corner"):
    """red disc with a white play triangle, in the top-right corner or centred"""
    out = img.copy()
    d_size = int(S * frac)
    if where == "corner":
        x0, y0 = S - d_size - int(S * 0.035), int(S * 0.035)
    else:
        x0 = y0 = (S - d_size) // 2
    layer = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    # soft shadow
    sh = Image.new("L", (S, S), 0)
    ImageDraw.Draw(sh).ellipse((x0 + S * 0.01, y0 + S * 0.02, x0 + d_size + S * 0.01, y0 + d_size + S * 0.02), fill=150)
    sh = sh.filter(ImageFilter.GaussianBlur(S * 0.02))
    layer.paste((0, 0, 0, 255), (0, 0), sh)
    d = ImageDraw.Draw(layer)
    ring = int(d_size * 0.075)
    d.ellipse((x0, y0, x0 + d_size, y0 + d_size), fill=(255, 255, 255, 255))
    d.ellipse((x0 + ring, y0 + ring, x0 + d_size - ring, y0 + d_size - ring), fill=(214, 30, 38, 255))
    cx, cy, r = x0 + d_size / 2, y0 + d_size / 2, d_size * 0.24
    d.polygon([(cx - r * 0.75, cy - r), (cx - r * 0.75, cy + r), (cx + r * 1.05, cy)], fill=(255, 255, 255, 255))
    return Image.alpha_composite(out, layer)


def save_ico(path, big, small):
    frames = []
    for s in SIZES:
        src = small if s <= SMALL else big
        im = src.resize((s, s), Image.LANCZOS)
        if s <= SMALL:   # a touch of sharpening keeps the "10" crisp after the big downscale
            im = im.filter(ImageFilter.UnsharpMask(radius=0.6, percent=60, threshold=0))
        frames.append(im)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    frames[0].save(path, format="ICO", sizes=[(s, s) for s in SIZES], append_images=frames[1:])
    preview = Image.new("RGBA", (sum(SIZES) + 10 * len(SIZES), 256), (40, 40, 40, 255))
    x = 0
    for f in frames:
        preview.alpha_composite(f, (x, 256 - f.size[1]))
        x += f.size[0] + 10
    preview.save(os.path.splitext(path)[0] + "_preview.png")
    print("wrote", path)


ICON_SOURCE = os.path.join(ROOT, "game", "res", "icon_source.png")


def main():
    # The icon art chosen for the PC release (game/res/icon_source.png: EA SPORTS badge + FIFA 10 on
    # the pitch): the game and the launcher both use it, as is, at every size. With an extracted ISO
    # folder instead, the icons are cut from the disc's dashboard art as before.
    if len(sys.argv) == 1 and os.path.exists(ICON_SOURCE):
        art = Image.open(ICON_SOURCE).convert("RGBA").resize((S, S), Image.LANCZOS)
        save_ico(os.path.join(ROOT, "game", "res", "fifa10.ico"), art, art)
        save_ico(os.path.join(ROOT, "launcher", "launcher.ico"), art, art)
        return
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    bg = nxebg(sys.argv[1])
    logo = tile(bg, LOGO_BOX)
    ten = tile(bg, TEN_BOX)
    save_ico(os.path.join(ROOT, "game", "res", "fifa10.ico"), logo, ten)
    save_ico(os.path.join(ROOT, "launcher", "launcher.ico"), play_badge(logo, 0.30),
             play_badge(tile(bg, PITCH_BOX), 0.80, "centre"))


if __name__ == "__main__":
    main()
