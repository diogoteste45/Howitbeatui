"""EA BIG4 archive tool (FIFA 10 data/loc/locale.big and friends).

  big4.py list   <archive.big>
  big4.py unpack <archive.big> <outdir>
  big4.py pack   <outdir> <archive.big> [--like <original.big>]   (keeps the original file order)

Format (big-endian except the total size): "BIG4", u32le archive size, u32 file count,
u32 header size, then per file: u32 offset, u32 size, NUL-terminated name. Data is aligned.
"""
import os
import struct
import sys


def read_index(data: bytes):
    assert data[:4] in (b"BIG4", b"BIGF"), data[:4]
    count, header = struct.unpack_from(">II", data, 8)
    pos, files = 16, []
    for _ in range(count):
        off, size = struct.unpack_from(">II", data, pos)
        pos += 8
        end = data.index(b"\0", pos)
        files.append((data[pos:end].decode("latin1"), off, size))
        pos = end + 1
    return files, header


def pack(root: str, names: list[str], out: str, align: int = 0x40):
    header = 16 + sum(8 + len(n) + 1 for n in names) + 8  # + "L286" style trailer slot
    pos = (header + align - 1) // align * align
    entries, blobs = [], []
    for n in names:
        b = open(os.path.join(root, n), "rb").read()
        entries.append((pos, len(b), n))
        blobs.append((pos, b))
        pos = (pos + len(b) + align - 1) // align * align
    buf = bytearray(pos)
    buf[0:4] = b"BIG4"
    struct.pack_into("<I", buf, 4, pos)
    struct.pack_into(">II", buf, 8, len(names), header)
    p = 16
    for off, size, n in entries:
        struct.pack_into(">II", buf, p, off, size)
        p += 8
        nb = n.encode("latin1") + b"\0"
        buf[p:p + len(nb)] = nb
        p += len(nb)
    buf[p:p + 6] = b"L286" + bytes([0x15, 0x05])   # EA packer signature + version, as in the originals
    for off, b in blobs:
        buf[off:off + len(b)] = b
    open(out, "wb").write(buf)


def main():
    cmd = sys.argv[1]
    if cmd in ("list", "unpack"):
        data = open(sys.argv[2], "rb").read()
        files, header = read_index(data)
        for name, off, size in files:
            print(f"{off:08X} {size:9d} {name}")
            if cmd == "unpack":
                path = os.path.join(sys.argv[3], name)
                os.makedirs(os.path.dirname(path) or ".", exist_ok=True)
                open(path, "wb").write(data[off:off + size])
        if cmd == "unpack":
            with open(os.path.join(sys.argv[3], "_order.txt"), "w") as f:
                f.write("\n".join(n for n, _, _ in files))
    elif cmd == "pack":
        root, out = sys.argv[2], sys.argv[3]
        names = open(os.path.join(root, "_order.txt")).read().split("\n")
        pack(root, names, out)
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main()
