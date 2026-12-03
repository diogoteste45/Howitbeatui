"""EA RefPack (QFS) compression, as used inside FIFA 10's APT .big entries (magic 10 FB).

decompress(data) -> bytes
compress(data)   -> bytes   (valid RefPack using literal runs only: larger than EA's output but
                             accepted by every RefPack decoder)
"""


def decompress(src: bytes) -> bytes:
    flags = src[0]
    assert src[1] == 0xFB, src[:2].hex()
    pos = 2
    if flags & 0x01:            # compressed-size field present
        pos += 3 if not flags & 0x80 else 4
    size_len = 4 if flags & 0x80 else 3
    size = int.from_bytes(src[pos:pos + size_len], "big")
    pos += size_len
    out = bytearray()
    while pos < len(src):
        b0 = src[pos]
        if b0 < 0x80:
            b1 = src[pos + 1]; pos += 2
            lit = b0 & 3
            n = ((b0 >> 2) & 7) + 3
            dist = ((b0 & 0x60) << 3) + b1 + 1
        elif b0 < 0xC0:
            b1, b2 = src[pos + 1], src[pos + 2]; pos += 3
            lit = b1 >> 6
            n = (b0 & 0x3F) + 4
            dist = ((b1 & 0x3F) << 8) + b2 + 1
        elif b0 < 0xE0:
            b1, b2, b3 = src[pos + 1], src[pos + 2], src[pos + 3]; pos += 4
            lit = b0 & 3
            n = ((b0 & 0x0C) << 6) + b3 + 5
            dist = ((b0 & 0x10) << 12) + (b1 << 8) + b2 + 1
        elif b0 < 0xFC:
            pos += 1
            lit = ((b0 & 0x1F) << 2) + 4
            out += src[pos:pos + lit]; pos += lit
            continue
        else:
            pos += 1
            lit = b0 & 3
            out += src[pos:pos + lit]
            break
        out += src[pos:pos + lit]; pos += lit
        for _ in range(n):
            out.append(out[-dist])
    assert len(out) == size, (len(out), size)
    return bytes(out)


def compress(data: bytes) -> bytes:
    """Greedy LZ RefPack (hash chains on 3-byte prefixes)."""
    n = len(data)
    out = bytearray(b"\x10\xFB")
    out += n.to_bytes(3, "big")
    head, prev = {}, [0] * n
    lit_start, pos = 0, 0

    def flush_literals(upto, keep):
        """Emit literals data[lit_start:upto] leaving `keep` (0-3) for the next copy command."""
        nonlocal lit_start
        while upto - lit_start - keep >= 4:
            k = min(112, (upto - lit_start - keep) // 4 * 4)
            out.append(0xE0 + (k - 4) // 4)
            out.extend(data[lit_start:lit_start + k])
            lit_start += k

    def insert(i):
        if i + 3 <= n:
            h = data[i:i + 3]
            prev[i] = head.get(h, -1)
            head[h] = i

    while pos < n:
        best_len, best_dist = 0, 0
        if pos + 3 <= n:
            cand, tries = head.get(data[pos:pos + 3], -1), 0
            while cand >= 0 and tries < 64:
                dist = pos - cand
                if dist > 131072:
                    break
                ln = 0
                while ln < 1028 and pos + ln < n and data[cand + ln] == data[pos + ln]:
                    ln += 1
                if ln > best_len:
                    best_len, best_dist = ln, dist
                cand, tries = prev[cand], tries + 1
        # minimum lengths per command form
        ok = (best_len >= 3 and best_dist <= 1024) or (best_len >= 4 and best_dist <= 16384) or best_len >= 5
        if not ok:
            insert(pos)
            pos += 1
            continue
        lits = pos - lit_start
        flush_literals(pos, lits % 4)
        lit = pos - lit_start
        d = best_dist - 1
        if best_len <= 10 and best_dist <= 1024:
            ln = best_len
            out += bytes([((d >> 3) & 0x60) | ((ln - 3) << 2) | lit, d & 0xFF])
        elif best_len <= 67 and best_dist <= 16384:
            ln = best_len
            out += bytes([0x80 | (ln - 4), (lit << 6) | (d >> 8), d & 0xFF])
        else:
            ln = min(best_len, 1028)
            out += bytes([0xC0 | ((d >> 12) & 0x10) | (((ln - 5) >> 6) & 0x0C) | lit, (d >> 8) & 0xFF, d & 0xFF, (ln - 5) & 0xFF])
        out += data[lit_start:pos]
        for i in range(pos, pos + ln):
            insert(i)
        pos += ln
        lit_start = pos
    flush_literals(n, (n - lit_start) % 4)
    out.append(0xFC + (n - lit_start))
    out += data[lit_start:]
    return bytes(out)


def compress_literal(data: bytes) -> bytes:
    out = bytearray(b"\x10\xFB")
    out += len(data).to_bytes(3, "big")
    pos = 0
    while len(data) - pos >= 4:
        n = min(112, (len(data) - pos) // 4 * 4)
        out.append(0xE0 + (n - 4) // 4)
        out += data[pos:pos + n]; pos += n
    rest = len(data) - pos
    out.append(0xFC + rest)
    out += data[pos:]
    return bytes(out)


if __name__ == "__main__":
    import os
    blob = os.urandom(1000) + bytes(300)
    assert decompress(compress(blob)) == blob
    print("ok")
