"""FIFA 10 (Xbox 360) localisation database (data/loc/*.db, EA "t3db" v8, big-endian).

  t3db_loc.py dump  <lang.db> <out.tsv>                 hashid, stringid, text (\\n escaped)
  t3db_loc.py patch <lang.db> <edits.tsv> <out.db>      edits: stringid<TAB>new text

Layout (worked out from eng_us.db):
  0x00 "DB\\0\\x08", 0x04 u32 01000000 (endianness), 0x08 u32 file size, 0x10 u32 table count,
  0x14 u32 header CRC, 0x18 table list {shortname[4], u32 offset}, then a u32 CRC.
  Table header @0x24: u32 ?, u32 record bytes (16), u32 ?, u32 string-area bytes, u16 ?, u16 ?,
  u16 record count, u16 valid records, u32 ffff, u8 field count, pad, u32 ?, u32 fields CRC,
  fields {u32 type, u32 bit offset, shortname[4], u32 depth}.
  Records: u32 stringid offset, u32 text offset, u32 hashid, u32 0 (offsets into the string area).
  String area: Huffman tree (nodes of two 2-byte entries; 00 xx = leaf byte xx, else child node
  index), then each string = length (u8 for stringid, u16 for text) + MSB-first Huffman bits of
  the characters and a terminating NUL, padded to a byte; identical strings are shared.
"""
import struct
import sys


class LocDb:
    def __init__(self, data: bytes):
        self.data = data
        assert data[:4] == b"DB\0\x08"
        self.tbl = struct.unpack_from(">I", data, 0x1C)[0] + 0x24
        self.count = struct.unpack_from(">H", data, 0x36)[0]
        nfields = data[0x3C]
        self.rec0 = 0x48 + nfields * 16
        self.sa = self.rec0 + self.count * 16
        self.sa_size = struct.unpack_from(">I", data, 0x30)[0]
        first = min(struct.unpack_from(">I", data, self.rec0 + 16 * i)[0] for i in range(self.count))
        self.tree = data[self.sa:self.sa + first]
        self.nodes = [(self.tree[i:i + 2], self.tree[i + 2:i + 4]) for i in range(0, len(self.tree), 4)]
        self.codes = {}
        self._walk(0, "")

    def _walk(self, node, prefix):
        for bit in (0, 1):
            e = self.nodes[node][bit]
            if e[0] == 0:
                self.codes[e[1]] = prefix + str(bit)
            else:
                self._walk(e[0], prefix + str(bit))

    def decode(self, off: int, lenbytes: int) -> bytes:
        pos = self.sa + off
        n = int.from_bytes(self.data[pos:pos + lenbytes], "big")
        pos += lenbytes
        out, node, bit = bytearray(), 0, 0
        while len(out) < n:
            v = (self.data[pos] >> (7 - bit)) & 1
            bit += 1
            if bit == 8:
                bit, pos = 0, pos + 1
            e = self.nodes[node][v]
            if e[0] == 0:
                out.append(e[1])
                node = 0
            else:
                node = e[0]
        return bytes(out)

    def encode(self, s: bytes, lenbytes: int) -> bytes:
        missing = sorted(set(b for b in s if b not in self.codes))
        if missing:
            raise ValueError(f"bytes not in the Huffman tree: {bytes(missing)!r} in {s!r}")
        bits = "".join(self.codes[b] for b in s)
        bits += "0" * (8 - len(bits) % 8)   # EA always pads: a whole 0 byte when already aligned
        body = int(bits, 2).to_bytes(len(bits) // 8, "big")
        return len(s).to_bytes(lenbytes, "big") + body

    def records(self):
        for i in range(self.count):
            so, to, h, _ = struct.unpack_from(">IIiI", self.data, self.rec0 + 16 * i)
            yield h, self.decode(so, 1), self.decode(to, 2)

    def rebuild(self, edits: dict) -> bytes:
        """Re-encodes every string (with `edits` applied by stringid) into a new string area.
        Strings are written in the original order; offsets, sizes and the file size are updated."""
        d = bytearray(self.data[:self.rec0])
        area = bytearray(self.tree)
        recs = bytearray()
        def put(s: bytes, lenbytes: int) -> int:
            if not s:
                return 0xFFFFFFFF  # empty strings are not stored
            off = len(area)
            area.extend(self.encode(s, lenbytes))
            return off

        for i, (h, sid, text) in enumerate(self.records()):
            text = edits.get(sid.decode("utf-8"), text)
            so = put(sid, 1)
            to = put(text, 2)
            recs += struct.pack(">IIiI", so, to, h, 0)
        out = d + recs + area
        out += bytes(-len(out) % 8)                 # data padded to 8 bytes, then the data CRC
        out += bytes(4)
        struct.pack_into(">I", out, 0x30, len(area))
        struct.pack_into(">I", out, 0x08, len(out))
        # CRC-32 (MSB-first, poly 04C11DB7, init FFFFFFFF, no final xor) of: the header,
        # the table header, and everything from the records to the final CRC.
        struct.pack_into(">I", out, 0x14, crc32_msb(out[0x00:0x14]))
        struct.pack_into(">I", out, 0x20, crc32_msb(out[0x18:0x20]))
        struct.pack_into(">I", out, 0x44, crc32_msb(out[0x24:0x44]))
        struct.pack_into(">I", out, len(out) - 4, crc32_msb(out[0x48:len(out) - 4]))
        return bytes(out)


_CRC_TABLE = []
for _i in range(256):
    _c = _i << 24
    for _ in range(8):
        _c = ((_c << 1) ^ 0x04C11DB7) & 0xFFFFFFFF if _c & 0x80000000 else (_c << 1) & 0xFFFFFFFF
    _CRC_TABLE.append(_c)


def crc32_msb(data: bytes) -> int:
    c = 0xFFFFFFFF
    for x in data:
        c = ((c << 8) & 0xFFFFFFFF) ^ _CRC_TABLE[((c >> 24) ^ x) & 0xFF]
    return c


def esc(b: bytes) -> str:
    return b.decode("utf-8", "replace").replace("\\", "\\\\").replace("\n", "\\n").replace("\r", "\\r").replace("\t", "\\t")


def unesc(s: str) -> bytes:
    out, i = [], 0
    while i < len(s):
        if s[i] == "\\" and i + 1 < len(s):
            out.append({"n": "\n", "r": "\r", "t": "\t", "\\": "\\"}.get(s[i + 1], s[i + 1])); i += 2
        else:
            out.append(s[i]); i += 1
    return "".join(out).encode("utf-8")


def main():
    cmd = sys.argv[1]
    db = LocDb(open(sys.argv[2], "rb").read())
    if cmd == "dump":
        with open(sys.argv[3], "w", encoding="utf-8") as f:
            for h, sid, text in db.records():
                f.write(f"{h}\t{esc(sid)}\t{esc(text)}\n")
    elif cmd == "patch":
        edits = {}
        for line in open(sys.argv[3], encoding="utf-8"):
            line = line.rstrip("\n")
            if line and not line.startswith("#"):
                sid, text = line.split("\t", 1)
                edits[sid] = unesc(text)
        open(sys.argv[4], "wb").write(db.rebuild(edits))
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main()
