"""EA Blaze 2 "heat" TDF encoding, as used by FIFA 10 (BlazeSDK 2.7.2.0).

Worked out from the game's own decoder (fifadllzf.xex, vtable 0x8242E0C8, header reader
sub_82D3AE38, varint reader sub_82D391E8):

Field header = 4 bytes: 3-byte tag (4 chars, 6 bits each, char - 0x20) + 1 byte (type << 4 | size).
  size < 15: value is `size` bytes;  size == 15: a varint with the real size follows.
Types:
  0  struct  - fields (sorted by tag) until a single 0x00 byte; header size 0
  1  string  - bytes incl. trailing NUL, size = byte count
  2/3   int8/uint8      4/5 int16/uint16    6/7 int32/uint32    8/9 int64/uint64
         (big-endian, size = 1/2/4/8)
  10 list    - (format TBD)
  11 blob
  12 map     - (format TBD)
  13 union   - header size 0, varint active member index (127 = none), then the member as a
               field (normally tag VALU)
Varint: big-endian 7-bit groups, bit 7 set on every byte except the last.
Bool fields are int8 (type 2) with value 0/1.
"""

from __future__ import annotations

import struct
from dataclasses import dataclass, field
from typing import Any

T_STRUCT, T_STRING = 0, 1
T_INT8, T_UINT8, T_INT16, T_UINT16, T_INT32, T_UINT32, T_INT64, T_UINT64 = 2, 3, 4, 5, 6, 7, 8, 9
T_LIST, T_BLOB, T_MAP, T_UNION = 10, 11, 12, 13

INT_SIZES = {T_INT8: 1, T_UINT8: 1, T_INT16: 2, T_UINT16: 2, T_INT32: 4, T_UINT32: 4,
             T_INT64: 8, T_UINT64: 8}
TYPE_NAMES = {0: "struct", 1: "string", 2: "int8", 3: "uint8", 4: "int16", 5: "uint16",
              6: "int32", 7: "uint32", 8: "int64", 9: "uint64", 10: "list", 11: "blob",
              12: "map", 13: "union"}


# ----------------------------------------------------------------------------- tags / varints

def tag_to_int(name: str) -> int:
    v = 0
    for c in name.ljust(4)[:4]:
        v = (v << 6) | ((ord(c) - 0x20) & 0x3F)
    return v


def int_to_tag(v: int) -> str:
    return "".join(chr(((v >> (18 - 6 * i)) & 0x3F) + 0x20) for i in range(4)).rstrip()


def encode_varint(n: int) -> bytes:
    if n < 0:
        raise ValueError("negative varint")
    groups = [n & 0x7F]
    n >>= 7
    while n:
        groups.append(n & 0x7F)
        n >>= 7
    groups.reverse()
    return bytes([g | 0x80 for g in groups[:-1]] + [groups[-1]])


def decode_varint(buf: bytes, pos: int) -> tuple[int, int]:
    v = 0
    while buf[pos] & 0x80:
        v = (v | (buf[pos] & 0x7F)) << 7
        pos += 1
    v |= buf[pos]
    return v, pos + 1


# ----------------------------------------------------------------------------- values

@dataclass
class Union:
    """A TDF union: active member index + its value (a Struct or plain field value)."""
    index: int | None
    value: Any = None
    member_tag: str = "VALU"
    member_type: int = T_STRUCT


@dataclass
class List:
    """A TDF list: header(type 10, size 1) + varint count + one element type byte + elements.
    Empty lists are omitted entirely (that is what the game's encoder does)."""
    elem_type: int
    items: list


@dataclass
class Map:
    """A TDF map: header(type 12, size = entry count) + key type byte + key1 + value type byte +
    value1 + key2 + value2 ... (each type byte appears once, before the first key / value).
    Seen in FIFA 10's startMatchmaking request (ECRI map<string,string>)."""
    key_type: int
    value_type: int
    items: dict


@dataclass
class Field:
    """Explicitly typed field value, for when the type cannot be inferred."""
    type: int
    value: Any


Struct = dict  # tag -> value (str, bytes, int via Field, nested dict, Union)


# ----------------------------------------------------------------------------- encoder

def _header(tag: str, ftype: int, size: int) -> bytes:
    t = tag_to_int(tag)
    if size < 15:
        return bytes([(t >> 16) & 0xFF, (t >> 8) & 0xFF, t & 0xFF, (ftype << 4) | size])
    return bytes([(t >> 16) & 0xFF, (t >> 8) & 0xFF, t & 0xFF, (ftype << 4) | 0xF]) + encode_varint(size)


def encode_field(tag: str, value: Any) -> bytes:
    if isinstance(value, Field):
        ftype, v = value.type, value.value
    elif isinstance(value, str):
        ftype, v = T_STRING, value
    elif isinstance(value, dict):
        ftype, v = T_STRUCT, value
    elif isinstance(value, List):
        ftype, v = T_LIST, value
    elif isinstance(value, Map):
        ftype, v = T_MAP, value
    elif isinstance(value, Union):
        ftype, v = T_UNION, value
    elif isinstance(value, (bytes, bytearray)):
        ftype, v = T_BLOB, bytes(value)
    elif isinstance(value, bool):
        ftype, v = T_INT8, int(value)
    elif isinstance(value, int):
        ftype, v = T_UINT32, value
    else:
        raise TypeError(f"cannot encode {tag}={value!r}")

    if ftype == T_STRING:
        data = v.encode("utf-8") + b"\0"
        return _header(tag, T_STRING, len(data)) + data
    if ftype == T_BLOB:
        return _header(tag, T_BLOB, len(v)) + v
    if ftype in INT_SIZES:
        n = INT_SIZES[ftype]
        signed = ftype in (T_INT8, T_INT16, T_INT32, T_INT64)
        return _header(tag, ftype, n) + int(v).to_bytes(n, "big", signed=signed)
    if ftype == T_STRUCT:
        return _header(tag, T_STRUCT, 0) + encode_struct(v)
    if ftype == T_LIST:
        return _header(tag, T_LIST, 1) + encode_varint(len(v.items)) + _encode_list_items(v)
    if ftype == T_MAP:
        out = _header(tag, T_MAP, len(v.items))
        for i, (k, val) in enumerate(v.items.items()):
            out += _encode_scalar(v.key_type, k, i == 0) + _encode_scalar(v.value_type, val, i == 0)
        return out
    if ftype == T_UNION:
        if v.index is None:
            return _header(tag, T_UNION, 0) + encode_varint(127)
        return (_header(tag, T_UNION, 0) + encode_varint(v.index) +
                encode_field(v.member_tag, Field(v.member_type, v.value)))
    raise NotImplementedError(f"type {ftype} for {tag}")


def _encode_scalar(t: int, value, with_type: bool) -> bytes:
    """One map key or value: optional type byte, then the value (strings: varint size + bytes)."""
    if t == T_STRING:
        data = value.encode("utf-8") + b"\0"
        return (bytes([(T_STRING << 4) | 0xF]) if with_type else b"") + encode_varint(len(data)) + data
    if t in INT_SIZES:
        n = INT_SIZES[t]
        signed = t in (T_INT8, T_INT16, T_INT32, T_INT64)
        return (bytes([(t << 4) | n]) if with_type else b"") + int(value).to_bytes(n, "big", signed=signed)
    if t == T_STRUCT:
        return (b"\0" if with_type else b"") + encode_struct(value)
    raise NotImplementedError(f"map element type {t}")


def _encode_list_items(lst: List) -> bytes:
    t = lst.elem_type
    if t == T_STRUCT:
        return bytes([0x00]) + b"".join(encode_struct(item) for item in lst.items)
    if t == T_STRING:
        out = bytes([(T_STRING << 4) | 0xF])
        for item in lst.items:
            data = item.encode("utf-8") + b"\0"
            out += encode_varint(len(data)) + data
        return out
    if t in INT_SIZES:
        n = INT_SIZES[t]
        signed = t in (T_INT8, T_INT16, T_INT32, T_INT64)
        return bytes([(t << 4) | n]) + b"".join(int(i).to_bytes(n, "big", signed=signed) for i in lst.items)
    raise NotImplementedError(f"list of type {t}")


def _present(v) -> bool:
    return not (isinstance(v, List) and not v.items)


def encode_struct(fields: Struct) -> bytes:
    """Struct body: fields sorted by tag, then the 0x00 terminator."""
    body = b"".join(encode_field(t, fields[t]) for t in sorted(fields, key=tag_to_int) if _present(fields[t]))
    return body + b"\0"


def encode_message(fields: Struct) -> bytes:
    """Top-level message payload: fields sorted by tag, no terminator."""
    return b"".join(encode_field(t, fields[t]) for t in sorted(fields, key=tag_to_int) if _present(fields[t]))


# ----------------------------------------------------------------------------- decoder (for logs)

def decode_fields(buf: bytes, pos: int = 0, end: int | None = None, in_struct: bool = False):
    """Decodes fields into a list of (tag, type_name, value). Returns (list, new_pos)."""
    end = len(buf) if end is None else end
    out = []
    while pos < end:
        if in_struct and buf[pos] == 0:
            return out, pos + 1
        if pos + 4 > end:
            out.append(("?", "trailing", buf[pos:end].hex()))
            return out, end
        t = int.from_bytes(buf[pos:pos + 3], "big")
        tb = buf[pos + 3]
        ftype, size = tb >> 4, tb & 0xF
        pos += 4
        if size == 15:
            size, pos = decode_varint(buf, pos)
        tag = int_to_tag(t)
        if ftype == T_STRUCT:
            sub, pos = decode_fields(buf, pos, end, in_struct=True)
            out.append((tag, "struct", sub))
        elif ftype == T_UNION:
            idx, pos = decode_varint(buf, pos)
            if idx == 127:
                out.append((tag, "union", None))
            else:
                sub, pos = decode_fields(buf, pos, end, in_struct=False) if False else _one_field(buf, pos, end)
                out.append((tag, f"union[{idx}]", sub))
        elif ftype == T_STRING:
            out.append((tag, "string", buf[pos:pos + size].rstrip(b"\0").decode("utf-8", "replace")))
            pos += size
        elif ftype == T_LIST:
            items, pos = _decode_list(buf, pos, size)
            out.append((tag, f"list[{len(items)}]", items))
        elif ftype == T_MAP:
            items, pos = _decode_map(buf, pos, size)
            out.append((tag, f"map[{size}]", items))
        elif ftype in INT_SIZES:
            signed = ftype in (T_INT8, T_INT16, T_INT32, T_INT64)
            out.append((tag, TYPE_NAMES[ftype], int.from_bytes(buf[pos:pos + size], "big", signed=signed)))
            pos += size
        else:
            out.append((tag, TYPE_NAMES.get(ftype, f"type{ftype}"), buf[pos:pos + size].hex()))
            pos += size
    return out, pos


def _decode_one(buf: bytes, pos: int, et: int, es: int, label: str):
    if et == T_STRUCT:
        sub, pos = decode_fields(buf, pos, None, in_struct=True)
        return (label, "struct", sub), pos
    size = es
    if es == 15:
        size, pos = decode_varint(buf, pos)
    raw = buf[pos:pos + size]; pos += size
    if et == T_STRING:
        return (label, "string", raw.rstrip(b"\0").decode("utf-8", "replace")), pos
    if et in INT_SIZES:
        return (label, TYPE_NAMES[et], int.from_bytes(raw, "big", signed=et in (2, 4, 6, 8))), pos
    return (label, TYPE_NAMES.get(et, f"type{et}"), raw.hex()), pos


def _decode_map(buf: bytes, pos: int, count: int):
    items = []
    kt = vt = None
    for i in range(count):
        if kt is None:
            kt = buf[pos]; pos += 1
        k, pos = _decode_one(buf, pos, kt >> 4, kt & 0xF, "key")
        if vt is None:
            vt = buf[pos]; pos += 1
        v, pos = _decode_one(buf, pos, vt >> 4, vt & 0xF, f"[{k[2]}]")
        items.append(v)
    return items, pos


def _decode_list(buf: bytes, pos: int, dims: int):
    count, pos = decode_varint(buf, pos)
    items = []
    if count == 0:
        return items, pos
    tb = buf[pos]; pos += 1
    et, es = tb >> 4, tb & 0xF
    for i in range(count):
        if et == T_STRUCT:
            sub, pos = decode_fields(buf, pos, None, in_struct=True)
            items.append((f"[{i}]", "struct", sub))
            continue
        size = es
        if es == 15:
            size, pos = decode_varint(buf, pos)
        raw = buf[pos:pos + size]; pos += size
        if et == T_STRING:
            items.append((f"[{i}]", "string", raw.rstrip(b"\0").decode("utf-8", "replace")))
        elif et in INT_SIZES:
            items.append((f"[{i}]", TYPE_NAMES[et], int.from_bytes(raw, "big", signed=et in (2, 4, 6, 8))))
        else:
            items.append((f"[{i}]", TYPE_NAMES.get(et, f"type{et}"), raw.hex()))
    return items, pos


def _one_field(buf: bytes, pos: int, end: int):
    """Decodes exactly one field (a union member)."""
    t = int.from_bytes(buf[pos:pos + 3], "big")
    tb = buf[pos + 3]
    ftype, size = tb >> 4, tb & 0xF
    p = pos + 4
    if size == 15:
        size, p = decode_varint(buf, p)
    if ftype == T_STRUCT:
        sub, p = decode_fields(buf, p, end, in_struct=True)
        return [(int_to_tag(t), "struct", sub)], p
    # non-struct member: reuse the generic path on a one-field window
    one, p2 = decode_fields(buf, pos, end)
    return one[:1], pos + 4 + size


def pretty(fields, indent: int = 2) -> str:
    lines = []
    for tag, tname, val in fields:
        pad = " " * indent
        if isinstance(val, list):
            lines.append(f"{pad}{tag:<4} {tname}")
            lines.append(pretty(val, indent + 2))
        else:
            v = f"0x{val:X} ({val})" if isinstance(val, int) else repr(val)
            lines.append(f"{pad}{tag:<4} {tname:<7} {v}")
    return "\n".join(l for l in lines if l)


# ----------------------------------------------------------------------------- packets

HEADER = struct.Struct(">HHHHHH")  # length, component, command, error, msg type, msg id
MSG_REQUEST, MSG_REPLY, MSG_NOTIFY, MSG_ERROR = 0x0000, 0x1000, 0x2000, 0x3000
# The "msg type" word is the type in its top 4 bits only: the message number goes on into its low
# 12 bits once the 16-bit id field passes 65535 (the client numbers every request; FIFA 10 asks for
# in-game ads ~30 times a second, so that happens after about 40 minutes online). A reply echoes
# those bits with the id.
MSG_TYPE_MASK = 0xF000


def msg_number(pkt: "Packet") -> int:
    return ((pkt.msg_type & 0x0FFF) << 16) | pkt.msg_id


@dataclass
class Packet:
    component: int
    command: int
    error: int = 0
    msg_type: int = MSG_REQUEST
    msg_id: int = 0
    payload: bytes = b""

    def encode(self) -> bytes:
        return HEADER.pack(len(self.payload), self.component, self.command, self.error,
                           self.msg_type, self.msg_id) + self.payload


def read_packet(buf: bytearray) -> Packet | None:
    """Pops one complete packet from buf, or returns None if more data is needed."""
    if len(buf) < HEADER.size:
        return None
    length, comp, cmd, err, mtype, mid = HEADER.unpack_from(buf)
    if len(buf) < HEADER.size + length:
        return None
    payload = bytes(buf[HEADER.size:HEADER.size + length])
    del buf[:HEADER.size + length]
    return Packet(comp, cmd, err, mtype, mid, payload)


if __name__ == "__main__":
    # Self-test against the first captured FIFA 10 packet (Redirector getServerInstance).
    sample = bytes.fromhex(
        "00B600050001000000000000"
        "8B392B18322E372E322E3000" "8B4A6D1F155365702020352032303039"
        "2030353A35333A353000" "8ECBB4174649464131300" "08F3AF5184649464133363000"
        "8F6972123100" "93392B18372E352E342E3000" "96ED8016737465737400"
        "9B0A64D001DA1B35009F48671B46696661546573746572"
        "00E35A6498B13EBABEBABEBABE00" "B2F8C074656E5553"
        "BA1B651F0F666966612D323031302D78626C3200" "C2C87416586" "56E6F6E00"
        "C32BE61E78626F7833363053656375726500")
    buf = bytearray(sample)
    pkt = read_packet(buf)
    print(f"comp={pkt.component} cmd={pkt.command} type={pkt.msg_type:#x} id={pkt.msg_id} len={len(pkt.payload)}")
    fields, _ = decode_fields(pkt.payload)
    print(pretty(fields))
    # Round-trip a reply.
    reply = encode_message({
        "ADDR": Union(0, {"HOST": "127.0.0.1", "IP": Field(T_UINT32, 0x7F000001), "PORT": Field(T_UINT16, 10041)}),
        "SECU": Field(T_INT8, 0),
        "XDNS": Field(T_UINT32, 0),
    })
    print(reply.hex(" "))
    print(pretty(decode_fields(reply)[0]))
