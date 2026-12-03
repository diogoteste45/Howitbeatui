#!/usr/bin/env python3
"""Extract FIFA 10 Xbox 360 Xenos shader containers from data0.big for Renut.

The game stores its FXO shader packs as nested EA BIG4 archives wrapped in
EA chunkzip (zlib) streams. XenosRecomp scans each FXO for 0x102A11xx
ShaderContainer records, so the original FXO files are preserved verbatim.
No game data is copied into this repository.
"""
from __future__ import annotations

import argparse
import hashlib
import os
import struct
import sys
import zlib
from pathlib import Path, PurePosixPath

MAX_ENTRIES = 200_000
MAX_EXPANDED = 512 * 1024 * 1024


def parse_big4(data: bytes, label: str):
    if len(data) < 16 or data[:4] not in (b"BIG4", b"BIGF"):
        raise ValueError(f"{label}: invalid BIG4/BIGF header")
    declared_size = struct.unpack_from("<I", data, 4)[0]
    count, index_end = struct.unpack_from(">II", data, 8)
    if count > MAX_ENTRIES or index_end < 16 or index_end > len(data):
        raise ValueError(f"{label}: invalid archive table bounds")
    pos = 16
    entries = []
    for i in range(count):
        if pos + 8 > index_end:
            raise ValueError(f"{label}: truncated entry {i}")
        offset, size = struct.unpack_from(">II", data, pos)
        pos += 8
        end = data.find(b"\0", pos, index_end)
        if end < 0:
            raise ValueError(f"{label}: unterminated name at entry {i}")
        name = data[pos:end].decode("latin-1", "replace")
        pos = end + 1
        if offset > len(data) or size > len(data) - offset:
            raise ValueError(f"{label}: entry outside archive: {name}")
        entries.append((offset, size, name))
    if declared_size not in (len(data), len(data) & 0xFFFFFFFF):
        print(f"warning: {label}: header size {declared_size}, actual {len(data)}", file=sys.stderr)
    return entries


def decompress_chunkzip(data: bytes, label: str) -> bytes:
    if len(data) < 20 or data[:8] != b"chunkzip":
        raise ValueError(f"{label}: expected chunkzip stream")
    expanded_size = int.from_bytes(data[8:12], "big")
    chunk_size = int.from_bytes(data[12:16], "big")
    if expanded_size > MAX_EXPANDED or chunk_size == 0:
        raise ValueError(f"{label}: unreasonable chunkzip sizes")
    pos = 16
    output = bytearray()
    chunks = 0
    while pos < len(data):
        if pos + 4 > len(data):
            raise ValueError(f"{label}: truncated chunk header")
        compressed_size = int.from_bytes(data[pos:pos + 4], "big")
        pos += 4
        if compressed_size == 0 or compressed_size > len(data) - pos:
            raise ValueError(f"{label}: invalid compressed chunk size")
        output.extend(zlib.decompress(data[pos:pos + compressed_size]))
        pos += compressed_size
        chunks += 1
        if len(output) > expanded_size:
            raise ValueError(f"{label}: expanded beyond declared size")
    if len(output) != expanded_size:
        raise ValueError(f"{label}: expanded {len(output)} bytes, expected {expanded_size}")
    print(f"  {label}: chunkzip {len(data)} -> {len(output)} bytes ({chunks} chunks, {chunk_size}-byte nominal chunks)")
    return bytes(output)


def count_xenos_containers(blob: bytes) -> int:
    count = 0
    limit = len(blob) - 36
    for pos in range(0, max(0, limit), 4):
        flags, virtual_size, physical_size = struct.unpack_from(">III", blob, pos)
        if flags & 0xFFFFFF00 != 0x102A1100:
            continue
        data_size = virtual_size + physical_size
        if data_size < 36 or data_size > len(blob) - pos:
            continue
        field1c, field20 = struct.unpack_from(">II", blob, pos + 28)
        if field1c == 0 and field20 == 0:
            count += 1
    return count


def safe_filename(name: str) -> str:
    # The FXO entry names are flat filenames; discard any archive path components.
    return PurePosixPath(name.replace("\\", "/")).name or "unnamed.fxo"


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("game_dir", type=Path, help="FIFA 10 game folder containing data0.big")
    ap.add_argument("--out", type=Path, required=True, help="output folder outside the repository")
    args = ap.parse_args()
    archive = args.game_dir / "data0.big"
    if not archive.is_file():
        ap.error(f"data0.big not found: {archive}")
    data = archive.read_bytes()
    top = parse_big4(data, "data0.big")
    wanted = {"data/fifarna/shader.big": "shader", "data/fifarna/shaderboot.big": "shaderboot"}
    found = {name: (off, size) for off, size, name in top if name.lower() in wanted}
    missing = set(wanted) - set(found)
    if missing:
        ap.error("missing shader pack(s) in data0.big: " + ", ".join(sorted(missing)))

    args.out.mkdir(parents=True, exist_ok=True)
    total_files = total_containers = 0
    unique_hashes = set()
    for archive_name, subdir in wanted.items():
        off, size = found[archive_name]
        nested = decompress_chunkzip(data[off:off + size], archive_name)
        entries = parse_big4(nested, archive_name)
        target = args.out / subdir
        target.mkdir(parents=True, exist_ok=True)
        pack_files = pack_containers = 0
        for file_off, file_size, name in entries:
            if not name.lower().endswith(".fxo"):
                continue
            blob = nested[file_off:file_off + file_size]
            containers = count_xenos_containers(blob)
            if not containers:
                continue
            filename = safe_filename(name)
            output = target / filename
            if output.exists():
                if output.read_bytes() == blob:
                    pack_files += 1
                    pack_containers += containers
                    total_files += 1
                    total_containers += containers
                    unique_hashes.add(hashlib.sha256(blob).digest())
                    continue
                stem, suffix = output.stem, output.suffix
                output = target / f"{stem}_{hashlib.sha1(blob).hexdigest()[:8]}{suffix}"
            output.write_bytes(blob)
            pack_files += 1
            pack_containers += containers
            total_files += 1
            total_containers += containers
            unique_hashes.add(hashlib.sha256(blob).digest())
        print(f"  {subdir}: {pack_files}/{len(entries)} FXO files, {pack_containers} Xenos shader containers")
    print(f"Extracted {total_files} FXO files containing {total_containers} shader containers ({len(unique_hashes)} unique FXO files).")
    print(f"Output: {args.out}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
