"""EA chunkzip, the compression of most entries in FIFA 10's data*.big archives (magic "chunkzip").

Format (big-endian): "chunkzip", u32 uncompressed size, u32 chunk size (uncompressed bytes per chunk,
0x2D000 in FIFA 10), then per chunk a u32 compressed size and a zlib stream, back to back.

  decompress(data) -> bytes
"""
import struct
import zlib


def is_chunkzip(data: bytes) -> bool:
    return data[:8] == b"chunkzip"


def decompress(data: bytes) -> bytes:
    assert is_chunkzip(data), data[:8]
    total, _chunk = struct.unpack_from(">II", data, 8)
    pos, out = 16, bytearray()
    while len(out) < total and pos + 4 <= len(data):
        n = struct.unpack_from(">I", data, pos)[0]
        pos += 4
        if n:
            out += zlib.decompress(data[pos:pos + n])
            pos += n
    assert len(out) == total, (len(out), total)
    return bytes(out)
