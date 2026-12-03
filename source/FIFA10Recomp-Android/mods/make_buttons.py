"""Generates PlayStation-style replacements for FIFA 10's Xbox 360 button icons.

make_icon(name, original_rgba) -> new RGBA image of the same size, or None to keep the original.
Face buttons, START/SELECT and the PS button are drawn from scratch (4x supersampled); the grey
shoulder / trigger / stick icons keep EA's artwork and only get new lettering.
"""
import os

from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageFont

SS = 4  # supersampling factor
FONT = r"C:\Windows\Fonts\arialbd.ttf"

# PS3-era symbol colours
CROSS = (124, 178, 232)
CIRCLE = (255, 102, 102)
SQUARE = (227, 147, 218)
TRIANGLE = (64, 226, 160)


def _font(px):
    return ImageFont.truetype(FONT, px)


def _shadow(img: Image.Image, offset=(1, 2), blur=1.5, alpha=150) -> Image.Image:
    a = img.getchannel("A").point(lambda v: v * alpha // 255)
    sh = Image.new("RGBA", img.size, (0, 0, 0, 0))
    sh.putalpha(a)
    sh = ImageChops.offset(sh, *offset).filter(ImageFilter.GaussianBlur(blur))
    out = Image.new("RGBA", img.size, (0, 0, 0, 0))
    out.alpha_composite(sh)
    out.alpha_composite(img)
    return out


def _gloss(size, shape_fn, rim=(70, 70, 72, 255)):
    """EA's PS3 icon look: dark rim, body shaded white (top) to light grey (bottom).
    shape_fn(draw, inset, fill) draws the shape inset by `inset` pixels (supersampled)."""
    big = Image.new("RGBA", size, (0, 0, 0, 0))
    shape_fn(ImageDraw.Draw(big), 0, rim)
    mask = Image.new("L", size, 0)
    shape_fn(ImageDraw.Draw(mask), SS * 1.2, 255)
    grad = Image.new("RGBA", size)
    gd = ImageDraw.Draw(grad)
    for y in range(size[1]):
        t = y / max(1, size[1] - 1)
        v = int(255 - 75 * t)
        gd.line((0, y, size[0], y), fill=(v, v, v + 2 if v < 253 else 255, 255))
    big.paste(grad, (0, 0), mask)
    return big


def face_button(size, box, symbol):
    """EA's PS3 face-button icon: glossy white disc, dark rim, bold black symbol."""
    w, h = size
    x0, y0, x1, y1 = [v * SS for v in box]
    big = _gloss((w * SS, h * SS), lambda d, i, f: d.ellipse((x0 + i, y0 + i, x1 - i, y1 - i), fill=f))
    d = ImageDraw.Draw(big)
    cx, cy = (x0 + x1) / 2, (y0 + y1) / 2
    s = (x1 - x0) * 0.24                     # symbol half-size
    lw = max(int((x1 - x0) * 0.12), SS)     # stroke width
    col = (16, 16, 18, 255)
    if symbol == "cross":
        d.line((cx - s, cy - s, cx + s, cy + s), fill=col, width=lw)
        d.line((cx - s, cy + s, cx + s, cy - s), fill=col, width=lw)
    elif symbol == "circle":
        d.ellipse((cx - s, cy - s, cx + s, cy + s), outline=col, width=lw)
    elif symbol == "square":
        q = s * 0.88
        d.rectangle((cx - q, cy - q, cx + q, cy + q), outline=col, width=lw)
    elif symbol == "triangle":
        t = s * 1.08
        pts = [(cx, cy - t), (cx + t * 0.98, cy + t * 0.72), (cx - t * 0.98, cy + t * 0.72)]
        d.line(pts + [pts[0]], fill=col, width=lw, joint="curve")
    return _shadow(big.resize(size, Image.LANCZOS))


def flat_button(size, box, kind):
    """Grey PlayStation START (right-pointing triangle), SELECT (flat bar) or PS button."""
    w, h = size
    big = Image.new("RGBA", (w * SS, h * SS), (0, 0, 0, 0))
    d = ImageDraw.Draw(big)
    x0, y0, x1, y1 = [v * SS for v in box]
    d.ellipse((x0, y0, x1, y1), fill=(235, 235, 235, 255), outline=(120, 120, 120, 255), width=SS)
    cx, cy, s = (x0 + x1) / 2, (y0 + y1) / 2, (x1 - x0) * 0.24
    ink = (40, 40, 40, 255)
    if kind == "start":
        d.polygon([(cx - s * 0.7, cy - s), (cx + s, cy), (cx - s * 0.7, cy + s)], fill=ink)
    elif kind == "select":
        d.rounded_rectangle((cx - s * 1.1, cy - s * 0.45, cx + s * 1.1, cy + s * 0.45), radius=s * 0.3, fill=ink)
    elif kind == "ps":
        f = _font(int((y1 - y0) * 0.42))
        d.text((cx, cy), "PS", font=f, fill=ink, anchor="mm")
    return _shadow(big.resize(size, Image.LANCZOS))


def shoulder_pill(size, box, text):
    """EA's PS3 L1/R1/L2/R2 icon: glossy white rounded pill, dark rim, bold black label."""
    w, h = size
    x0, y0, x1, y1 = [v * SS for v in box]
    rad = (y1 - y0) * 0.32
    big = _gloss((w * SS, h * SS),
                 lambda d, i, f: d.rounded_rectangle((x0 + i, y0 + i, x1 - i, y1 - i), radius=max(1, rad - i), fill=f))
    d = ImageDraw.Draw(big)
    f = _font(int((y1 - y0) * 0.78))
    bb = d.textbbox((0, 0), text, font=f, anchor="mm")
    maxw = (x1 - x0) * 0.80
    if bb[2] - bb[0] > maxw:
        f = _font(int((y1 - y0) * 0.78 * maxw / (bb[2] - bb[0])))
    d.text(((x0 + x1) / 2, (y0 + y1) / 2 + SS * 0.5), text, font=f, fill=(16, 16, 18, 255), anchor="mm")
    return _shadow(big.resize(size, Image.LANCZOS), offset=(0, 1), blur=1.0, alpha=110)


# Single shoulder icons carry the PHYSICAL DualShock label (Xbox LB sits where L1 is), for gameplay
# help. The paired icons are menu-only: ltrt = the tab buttons = L1/R1 (bumpers, after the
# input-code swap in build_mod.py), lbrb = L2/R2.
PILLS = {"lb": "L1", "rb": "R1", "lt": "L2", "rt": "R2"}


def relabel(img: Image.Image, old_box, text, size_px=None):
    """Erase the dark lettering inside `old_box` (pixels much darker than the button body) and
    draw `text` centred in its place, in the same ink colour."""
    img = img.copy()
    px = img.load()
    x0, y0, x1, y1 = old_box
    ink, ink_n, letters = [0, 0, 0], 0, []
    for y in range(y0, y1):
        row = [px[x, y] for x in range(x0, x1)]
        body = [p for p in row if p[3] > 200 and sum(p[:3]) > 520]
        fill = tuple(sorted(body)[len(body) // 2]) if body else None
        for x in range(x0, x1):
            p = px[x, y]
            if p[3] > 200 and sum(p[:3]) < 400 and fill:
                ink = [ink[i] + p[i] for i in range(3)]; ink_n += 1
                letters.append((x, y))
                px[x, y] = fill
    if not letters:
        return img
    # letter halo pixels (anti-aliasing) between ink and body: blend toward the body
    ink = tuple(v // ink_n for v in ink) + (255,)
    lx0 = min(x for x, _ in letters); lx1 = max(x for x, _ in letters) + 1
    ly0 = min(y for _, y in letters); ly1 = max(y for _, y in letters) + 1
    for y in range(max(y0, ly0 - 1), min(y1, ly1 + 1)):
        row = [px[x, y] for x in range(x0, x1)]
        body = [p for p in row if p[3] > 200 and sum(p[:3]) > 520]
        if not body:
            continue
        fill = tuple(sorted(body)[len(body) // 2])
        for x in range(max(x0, lx0 - 1), min(x1, lx1 + 1)):
            p = px[x, y]
            if p[3] > 200 and sum(p[:3]) < 560:
                px[x, y] = fill
    # new text, supersampled, fitted to the old lettering's box
    hgt = size_px or (ly1 - ly0 + 1)
    big = Image.new("RGBA", (img.width * SS, img.height * SS), (0, 0, 0, 0))
    d = ImageDraw.Draw(big)
    f = _font(int(hgt * SS * 1.32))
    cx, cy = (lx0 + lx1) / 2 * SS, (ly0 + ly1) / 2 * SS
    bb = d.textbbox((0, 0), text, font=f, anchor="mm")
    maxw = (lx1 - lx0 + 3) * SS
    if bb[2] - bb[0] > maxw:  # squeeze to the old width
        f = _font(int(hgt * SS * 1.32 * maxw / (bb[2] - bb[0])))
    d.text((cx, cy), text, font=f, fill=ink, anchor="mm")
    img.alpha_composite(big.resize(img.size, Image.LANCZOS))
    return img


def dualshock_icon(size, bbox):
    """White DualShock 3 silhouette icon in the style of EA's Xbox 360 controller icons (white
    body, grey edge, black details), fitted to `bbox` (the original icon's opaque area)."""
    w, h = size
    big = Image.new("RGBA", (w * SS, h * SS), (0, 0, 0, 0))
    bx0, by0, bx1, by1 = [v * SS for v in bbox]
    W, H = bx1 - bx0, by1 - by0
    X = lambda f: bx0 + f * W  # noqa: E731
    Y = lambda f: by0 + f * H  # noqa: E731
    # Proportions measured from EA's own PS3 icon (FIFA 10 PS3, controller settings screen).
    shape = Image.new("L", big.size, 0)
    d = ImageDraw.Draw(shape)
    d.rounded_rectangle((X(0.03), Y(0.14), X(0.97), Y(0.74)), radius=H * 0.20, fill=255)   # body
    d.ellipse((X(0.13), Y(0.03), X(0.31), Y(0.30)), fill=255)                             # L1 hump
    d.ellipse((X(0.69), Y(0.03), X(0.87), Y(0.30)), fill=255)                             # R1 hump
    for x0, x1 in ((0.0, 0.26), (0.74, 1.0)):                                             # grips
        d.rounded_rectangle((X(x0), Y(0.40), X(x1), Y(1.0)), radius=W * 0.11, fill=255)
    # notch between the grips (the player colour shows through here)
    d.polygon([(X(0.31), Y(0.71)), (X(0.69), Y(0.71)), (X(0.775), Y(1.01)), (X(0.225), Y(1.01))], fill=0)
    out = Image.new("RGBA", big.size, (120, 120, 122, 0))     # thin grey edge ...
    out.putalpha(shape)
    inner = shape.filter(ImageFilter.MinFilter(SS + 1 if SS % 2 == 0 else SS))
    out.paste(Image.new("RGBA", big.size, (236, 236, 236, 255)), (0, 0), inner)  # ... white body
    dd = ImageDraw.Draw(out)
    ink = (22, 22, 24, 255)
    R = W * 0.136                                     # big discs: d-pad (left), face buttons (right)
    lx, ly, rx, ry = X(0.20), Y(0.37), X(0.80), Y(0.36)
    dd.ellipse((lx - R, ly - R, lx + R, ly + R), fill=ink)
    dd.ellipse((rx - R, ry - R, rx + R, ry + R), fill=ink)
    o, s = W * 0.062, W * 0.030                      # d-pad: four white pads
    for dx, dy in ((0, -1), (1, 0), (0, 1), (-1, 0)):
        cx, cy = lx + dx * o, ly + dy * o
        dd.rounded_rectangle((cx - s, cy - s, cx + s, cy + s), radius=s * 0.4, fill=(236, 236, 236, 255))
    o, r = W * 0.068, W * 0.032                      # face buttons: four grey dots
    for dx, dy in ((0, -1), (1, 0), (0, 1), (-1, 0)):
        cx, cy = rx + dx * o, ry + dy * o
        dd.ellipse((cx - r, cy - r, cx + r, cy + r), fill=(112, 112, 116, 255))
    for fx in (0.345, 0.655):                        # sticks: white caps with thick black rings
        cx, cy, r = X(fx), Y(0.585), W * 0.092
        dd.ellipse((cx - r, cy - r, cx + r, cy + r), fill=ink)
        r2 = r * 0.70
        dd.ellipse((cx - r2, cy - r2, cx + r2, cy + r2), fill=(236, 236, 236, 255))
    for fx in (0.40, 0.60):                          # SELECT / START dashes
        dd.rounded_rectangle((X(fx) - W * 0.022, Y(0.33) - H * 0.022, X(fx) + W * 0.022, Y(0.33) + H * 0.022),
                             radius=H * 0.02, fill=ink)
    r = W * 0.026                                    # PS button
    dd.ellipse((X(0.5) - r, Y(0.465) - r, X(0.5) + r, Y(0.465) + r), fill=ink)
    return out.resize(size, Image.LANCZOS)


PS3_ICON = os.path.join(os.path.dirname(os.path.abspath(__file__)), "ps3_controller_icon.png")
# The same icon taken from the player's own PS3 copy (build_mod.ps3_dualshock_icon), when
# ps3_controller_icon.png isn't there (it is EA's art: not in the repository).
PS3_ICON_IMAGE = None


def ps3_controller_icon(size, bbox):
    """EA's own DualShock 3 icon (cut from the PS3 version's controller settings screen, notch
    between the grips transparent so the game's player colour shows through), scaled into the
    original icon's opaque area. Falls back to the drawn version if there is neither."""
    if os.path.exists(PS3_ICON):
        src = Image.open(PS3_ICON)
    elif PS3_ICON_IMAGE is not None:
        src = PS3_ICON_IMAGE
    else:
        return dualshock_icon(size, bbox)
    src = src.convert("RGBA").convert("RGBa")   # premultiplied for clean edges
    x0, y0, x1, y1 = bbox
    art = src.resize((x1 - x0, y1 - y0), Image.LANCZOS).convert("RGBA")
    out = Image.new("RGBA", size, (0, 0, 0, 0))
    out.alpha_composite(art, (x0, y0))
    return out


def fit_photo(photo: Image.Image, size) -> Image.Image:
    """Scale a controller photo into a texture of `size`, keeping its aspect ratio, centred."""
    photo = photo.crop(photo.getchannel("A").getbbox())
    s = min(size[0] / photo.width, size[1] / photo.height)
    p = photo.resize((max(1, round(photo.width * s)), max(1, round(photo.height * s))), Image.LANCZOS)
    out = Image.new("RGBA", size, (0, 0, 0, 0))
    out.alpha_composite(p, ((size[0] - p.width) // 2, (size[1] - p.height) // 2))
    return out


# Xbox 360 controller artwork: (file stem, texture entry) -> kind
CONTROLLER_ICONS = {("controllers", "6"), ("controllersetup", "41"), ("controllersetup", "47"),
                    ("fifacontroller", "6"), ("fifacontroller", "19"), ("fifacontroller", "26"),
                    ("stdcontroller", "6"), ("stdcontroller", "19"), ("stdcontroller", "26")}
# photo replacements: (stem, entry) -> (stem, entry) of the PS3 photo shipped on the disc
CONTROLLER_PHOTOS = {("controller_xbox360", "2"): ("controller_ps3", "2"),
                     ("8c_controllersetup", "13"): ("8c_controllersetup", "16")}

FACE = {"a": "cross", "b": "circle", "x": "square", "y": "triangle"}
LABELS = {"lb": "L1", "rb": "R1", "lt": "L2", "rt": "R2", "l3": "L3", "r3": "R3"}


def _letter_box(img: Image.Image):
    """Bounding box of the dark lettering on a light button body."""
    px = img.load()
    pts = [(x, y) for y in range(img.height) for x in range(img.width)
           if px[x, y][3] > 200 and sum(px[x, y][:3]) < 400]
    return (min(x for x, _ in pts), min(y for _, y in pts), max(x for x, _ in pts) + 1, max(y for _, y in pts) + 1)


def _find(base: Image.Image, img: Image.Image):
    """Offset where `base` (the plain stick disc) sits inside `img` (a variant with arrows)."""
    b, v = base.load(), img.load()
    best = None
    for dy in range(0, img.height - base.height + 1):
        for dx in range(0, img.width - base.width + 1):
            err = 0
            for y in range(0, base.height, 2):
                for x in range(0, base.width, 2):
                    p, q = b[x, y], v[x + dx, y + dy]
                    if p[3] > 200:
                        err += sum(abs(p[i] - q[i]) for i in range(4))
            if best is None or err < best[0]:
                best = (err, dx, dy)
    return best[1], best[2]


_STICK_BASE = {}


def stick(name: str, orig: Image.Image, label: str, base: Image.Image):
    """Relabel a stick icon: only the lettering area of the plain disc (located in this variant)."""
    if not _STICK_BASE.get(label):
        _STICK_BASE[label] = _letter_box(base)
    lx0, ly0, lx1, ly1 = _STICK_BASE[label]
    dx, dy = _find(base, orig)
    box = (max(lx0 + dx - 1, 0), max(ly0 + dy - 1, 0), min(lx1 + dx + 1, orig.width), min(ly1 + dy + 1, orig.height))
    return relabel(orig, box, label)


def make_icon(name: str, entry: str, orig: Image.Image, stick_base=None):
    """stick_base: the decoded las_none / ras_none image (plain disc), for the stick variants."""
    """name = art file stem (a, lbrb, las_u, ...), entry = texture entry inside it ('2', '5')."""
    size = orig.size
    if name in FACE:
        return face_button(size, (1, 1, 21, 21), FACE[name])
    if name == "start":
        return flat_button(size, (1, 1, 22, 22), "start")
    if name == "select":
        return flat_button(size, (1, 1, 22, 22), "select")
    if name == "hud":
        return flat_button(size, (2, 2, 27, 27), "ps")
    if name in PILLS:
        return shoulder_pill(size, (2, 3, min(size[0] - 2, 31), 21), PILLS[name])
    if name in ("lbrb", "ltrt"):   # entry 2 = left button, 5 = right button
        lab = {"lbrb": ("L2", "R2"), "ltrt": ("L1", "R1")}[name][0 if entry == "2" else 1]
        return shoulder_pill(size, (2, 3, min(size[0] - 2, 31), 21), lab)
    if name in LABELS:
        return relabel(orig, (0, 0) + size, LABELS[name])
    if name in ("las", "ras"):     # stick-press art (flattened disc): relabel like L3/R3
        return relabel(orig, (0, 0) + size, "L" if name == "las" else "R")
    if name.startswith("las") or name.startswith("ras"):
        return stick(name, orig, "L" if name.startswith("las") else "R", stick_base)
    return None  # dpad, controllers: unchanged


if __name__ == "__main__":
    # preview sheet from the decoded originals in work/btn_png
    import glob
    src = os.path.join(os.path.dirname(__file__), "work", "btn_png")
    items = []
    for p in sorted(glob.glob(os.path.join(src, "*_*.png"))):
        stem = os.path.basename(p)[:-4]
        if stem.startswith("_"):
            continue
        name, entry = stem.rsplit("_", 1)
        orig = Image.open(p).convert("RGBA")
        base = None
        if name[:3] in ("las", "ras"):
            base = Image.open(os.path.join(src, name[:3] + "_none_2.png")).convert("RGBA")
        new = make_icon(name, entry, orig, base)
        if new is not None:
            items.append((stem, orig, new))
    cols, cw, ch = 8, 200, 100
    sheet = Image.new("RGBA", (cols * cw, ((len(items) + cols - 1) // cols) * ch), (70, 70, 70, 255))
    dr = ImageDraw.Draw(sheet)
    for n, (stem, o, nw) in enumerate(items):
        x, y = (n % cols) * cw, (n // cols) * ch
        sheet.alpha_composite(o.resize((o.width * 2, o.height * 2), Image.NEAREST), (x + 4, y + 4))
        sheet.alpha_composite(nw.resize((nw.width * 2, nw.height * 2), Image.NEAREST), (x + 100, y + 4))
        dr.text((x + 4, y + 86), stem, fill=(255, 255, 255, 255))
    sheet.save(os.path.join(src, "_preview.png"))
    print(len(items), "icons")
