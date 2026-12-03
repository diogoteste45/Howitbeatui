"""Xbox 360 XPR2 single-texture packages as used by FIFA 10's APT button art (DXT5 / k_DXT4_5,
tiled, 8-in-16 endian, one mip level).

  decode(xpr: bytes) -> PIL.Image (RGBA)
  encode(xpr: bytes, img: PIL.Image) -> bytes   (same header/layout, new pixels; size must match)

XPR2: "XPR2", u32 header size, u32 data size, u32 resource count, then {fourcc, u32 offset,
u32 size, u32 name offset} per resource (offsets from byte 12). A TX2D resource is a 52-byte
D3D texture header whose last 24 bytes are the GPU texture fetch constant (see SDK xenos.h).
Texel data starts at 12 + header size.
"""
import struct

from PIL import Image


def _fetch(xpr: bytes):
    assert xpr[:4] == b"XPR2"
    hdr_size, data_size, count = struct.unpack_from(">III", xpr, 4)
    fourcc, off, size, name = struct.unpack_from(">4sIII", xpr, 16)
    assert fourcc == b"TX2D", fourcc
    d = struct.unpack_from(">6I", xpr, 12 + off + 28)
    info = {
        "tiled": d[0] >> 31,
        "pitch": ((d[0] >> 22) & 0x1FF) << 5,
        "format": d[1] & 0x3F,
        "endian": (d[1] >> 6) & 3,
        "width": (d[2] & 0x1FFF) + 1,
        "height": ((d[2] >> 13) & 0x1FFF) + 1,
        "mip_max": (d[4] >> 6) & 0xF,
        "data": 12 + hdr_size,
        "data_size": data_size,
    }
    return info


def _tiled_offset(x: int, y: int, width: int, log_bpp: int) -> int:
    """XGAddress2DTiledOffset: element (x, y) of a tiled surface whose row pitch is `width`
    elements of 2**log_bpp bytes; returns an element index."""
    aligned_width = (width + 31) & ~31
    macro = ((x >> 5) + (y >> 5) * (aligned_width >> 5)) << (log_bpp + 7)
    micro = ((x & 7) + ((y & 6) << 2)) << log_bpp
    offset = macro + ((micro & ~15) << 1) + (micro & 15) + ((y & 8) << (3 + log_bpp)) + ((y & 1) << 4)
    return (((offset & ~511) << 3) + ((offset & 448) << 2) + (offset & 63) + ((y & 16) << 7) +
            (((((y & 8) >> 2) + (x >> 3)) & 3) << 6)) >> log_bpp


def _swap16(b: bytes) -> bytes:
    out = bytearray(b)
    out[0::2], out[1::2] = b[1::2], b[0::2]
    return bytes(out)


def _rgb565(c):
    return ((c >> 11) & 31) * 255 // 31, ((c >> 5) & 63) * 255 // 63, (c & 31) * 255 // 31


def _dxt5_block(blk: bytes):
    a0, a1 = blk[0], blk[1]
    abits = int.from_bytes(blk[2:8], "little")
    alphas = [a0, a1] + ([(a0 * (7 - i) + a1 * i) // 7 for i in range(1, 7)] if a0 > a1 else
                         [(a0 * (5 - i) + a1 * i) // 5 for i in range(1, 5)] + [0, 255])
    c0, c1 = struct.unpack_from("<HH", blk, 8)
    p0, p1 = _rgb565(c0), _rgb565(c1)
    cols = [p0, p1, tuple((2 * a + b) // 3 for a, b in zip(p0, p1)), tuple((a + 2 * b) // 3 for a, b in zip(p0, p1))]
    cbits = int.from_bytes(blk[12:16], "little")
    px = []
    for i in range(16):
        r, g, b = cols[(cbits >> (2 * i)) & 3]
        px.append((r, g, b, alphas[(abits >> (3 * i)) & 7]))
    return px


def _blocks(info):
    bw, bh = info["width"] // 4, info["height"] // 4
    pitch_blocks = max(info["pitch"] // 4, bw)
    for by in range(bh):
        for bx in range(bw):
            if info["tiled"]:
                off = _tiled_offset(bx, by, pitch_blocks, 4) * 16
            else:
                off = (by * pitch_blocks + bx) * 16
            yield bx, by, info["data"] + off


def decode(xpr: bytes) -> Image.Image:
    info = _fetch(xpr)
    assert info["format"] == 0x14 and info["endian"] == 1, info
    img = Image.new("RGBA", (info["width"], info["height"]))
    for bx, by, off in _blocks(info):
        px = _dxt5_block(_swap16(xpr[off:off + 16]))
        for i, p in enumerate(px):
            img.putpixel((bx * 4 + i % 4, by * 4 + i // 4), p)
    return img


# ---------------------------------------------------------------------------- DXT5 encoder
def _to565(r, g, b):
    return ((r * 31 + 127) // 255) << 11 | ((g * 63 + 127) // 255) << 5 | ((b * 31 + 127) // 255)


def _encode_block(px) -> bytes:
    # alpha: 8-level ramp between min and max
    al = [p[3] for p in px]
    a0, a1 = max(al), min(al)
    if a0 == a1:
        aidx = [0] * 16
    else:
        ramp = [a0, a1] + [(a0 * (7 - i) + a1 * i) // 7 for i in range(1, 7)]
        aidx = [min(range(8), key=lambda k: abs(ramp[k] - a)) for a in al]
    abits = sum(i << (3 * n) for n, i in enumerate(aidx))
    ablk = bytes([a0, a1]) + abits.to_bytes(6, "little")
    # colour: endpoints = the two most distant opaque-ish colours (weighted by alpha)
    pts = [p[:3] for p in px if p[3] > 8] or [p[:3] for p in px]
    best = (0, pts[0], pts[0])
    for i in range(len(pts)):
        for j in range(i + 1, len(pts)):
            d = sum((a - b) ** 2 for a, b in zip(pts[i], pts[j]))
            if d > best[0]:
                best = (d, pts[i], pts[j])
    c0, c1 = _to565(*best[1]), _to565(*best[2])
    if c0 < c1:
        c0, c1 = c1, c0
    if c0 == c1:
        cidx = [0] * 16
    else:
        p0, p1 = _rgb565(c0), _rgb565(c1)
        pal = [p0, p1, tuple((2 * a + b) // 3 for a, b in zip(p0, p1)), tuple((a + 2 * b) // 3 for a, b in zip(p0, p1))]
        cidx = [min(range(4), key=lambda k: sum((a - b) ** 2 for a, b in zip(pal[k], p[:3]))) for p in px]
    cbits = sum(i << (2 * n) for n, i in enumerate(cidx))
    return ablk + struct.pack("<HH", c0, c1) + cbits.to_bytes(4, "little")


def from_dds(template: bytes, dds: bytes) -> bytes:
    """An XPR2 holding a DDS DXT5 texture (e.g. the PS3 version's button art), at the DDS's own
    size: the template's header (any XPR2 DXT5 texture of up to 128x128) with the size and pitch
    changed, and the DXT5 blocks copied as they are (no re-encoding), 8-in-16 swapped and tiled.
    (The data size follows the texture; the GPU reads the texture by its own size and pitch.)"""
    assert dds[:4] == b"DDS " and dds[84:88] == b"DXT5", dds[:4] + dds[84:88]
    height, width = struct.unpack_from("<II", dds, 12)
    assert width % 4 == 0 and height % 4 == 0 and width <= 2048 and height <= 2048, (width, height)
    info = _fetch(template)
    assert info["format"] == 0x14 and info["endian"] == 1 and info["tiled"], info
    hdr_size = struct.unpack_from(">I", template, 4)[0]
    # tiled DXT5: 16-byte blocks in 32x32-block macro tiles (128x128 texels each)
    data_size = (((width // 4) + 31) & ~31) * (((height // 4) + 31) & ~31) * 16
    out = bytearray(template[:12 + hdr_size]) + bytearray(data_size)
    struct.pack_into(">I", out, 8, data_size)
    off = struct.unpack_from(">I", template, 20)[0]
    fetch = 12 + off + 28
    d0, d2 = struct.unpack_from(">I", out, fetch)[0], struct.unpack_from(">I", out, fetch + 8)[0]
    pitch = max(32, (width + 31) & ~31)
    d0 = (d0 & ~(0x1FF << 22)) | ((pitch >> 5) << 22)
    d2 = (d2 & ~0x3FFFFFF) | (width - 1) | ((height - 1) << 13)
    struct.pack_into(">I", out, fetch, d0)
    struct.pack_into(">I", out, fetch + 8, d2)
    blocks = dds[128:]
    bw = width // 4
    info = _fetch(bytes(out))
    for bx, by, o in _blocks(info):
        src = (by * bw + bx) * 16
        out[o:o + 16] = _swap16(blocks[src:src + 16])
    return bytes(out)


def encode(xpr: bytes, img: Image.Image) -> bytes:
    info = _fetch(xpr)
    assert info["format"] == 0x14 and info["endian"] == 1, info
    img = img.convert("RGBA")
    assert img.size == (info["width"], info["height"]), (img.size, info)
    out = bytearray(xpr)
    for bx, by, off in _blocks(info):
        px = [img.getpixel((bx * 4 + i % 4, by * 4 + i // 4)) for i in range(16)]
        out[off:off + 16] = _swap16(_encode_block(px))
    return bytes(out)
