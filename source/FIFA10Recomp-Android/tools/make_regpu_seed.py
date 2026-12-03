"""Builds ReGPU's shipped pipeline list for FIFA 10 (game/regpu-plugin/data/regpu_pipelines.txt).

ReGPU records every pipeline a session draws with in <cache>/regpu/pipelines.manifest (and the shaders'
microcode in <cache>/regpu/shadercache/*.ucode). This merges any number of those caches (yours, your
testers') into the seed the plugin hands ReGPU (Host::pipelineSeed), which builds them all on a
player's first boot, behind the "preparing shaders" screen, instead of mid-game.

The seed holds no game code: "P" lines are shader hashes and render state; "V" lines describe each
vertex shader FIFA patches at load as its shipped shader (by hash) plus the few instruction words that
differ, so ReGPU rebuilds it from the player's own game files (see VertexPatch in ReGPU's renderer.cpp).

  py -3 tools/make_regpu_seed.py --game <FIFA 10 folder> [--out <file>] <cache dir> [<cache dir> ...]

A cache dir is a ReGPU user dir (the folder with pipelines.manifest and shadercache/), for example
%USERPROFILE%\\Documents\\fifa10\\cache\\regpu. The existing seed (--out) is merged in as well.
"""
import argparse
import glob
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import big4  # noqa: E402
import chunkzip  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_OUT = os.path.join(HERE, "..", "game", "regpu-plugin", "data", "regpu_pipelines.txt")


def fnv(data: bytes) -> int:
    h = 0xCBF29CE484222325
    for b in data:
        h = ((h ^ b) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return h


# --- ReGPU's ucode::UsedDwords (src/gpu/ucode.cpp): the dwords up to the last exec'd instruction ---
EXEC_OPS = {1, 2, 3, 4, 5, 6, 13, 14}
END_OPS = {2, 4, 6, 14}
CALL_JMP_RETURN = {9, 10, 11}


def used_dwords(code: bytes) -> int:
    dwords = len(code) // 4
    words = struct.unpack(">%dI" % dwords, code[:dwords * 4])
    cfs, cf_end, valid = [], dwords // 3, False
    triple = 0
    while triple < cf_end and triple * 3 + 2 < dwords:
        w0, w1, w2 = words[triple * 3:triple * 3 + 3]
        pair = [(w0, w1 & 0xFFFF), (((w1 >> 16) | (w2 << 16)) & 0xFFFFFFFF, w2 >> 16)]
        ended = False
        for lo, hi in pair:
            op = (hi >> 12) & 0xF
            cfs.append((lo, op))
            if op in EXEC_OPS and (lo >> 12) & 7:
                cf_end = min(cf_end, lo & 0xFFF)
            if op in END_OPS:
                ended = True
        if ended:
            valid = True
            break
        triple += 1
    if not valid:
        return dwords
    slots = 0
    for lo, op in cfs:
        if op in CALL_JMP_RETURN:
            return dwords  # (subroutines: ReGPU keeps the whole program)
        if op in EXEC_OPS and (lo >> 12) & 7:
            slots = max(slots, (lo & 0xFFF) + ((lo >> 12) & 7))
    return slots * 3 if slots and slots * 3 <= dwords else dwords


# --- the shaders FIFA 10 ships: Xbox 360 shader containers (0x102A1100 pixel, 0x102A1101 vertex) ---
def containers(buf: bytes):
    """(pixel, microcode) for every shader container in buf."""
    out = []
    for h in range(0, len(buf) - 0x20, 4):
        if buf[h:h + 3] != b"\x10\x2a\x11" or buf[h + 3] > 1:
            continue
        w = struct.unpack_from(">8I", buf, h)
        blob, info = h + w[1], h + w[6]
        if info + 8 > len(buf) or blob > len(buf):
            continue
        off, size = struct.unpack_from(">II", buf, info)
        if not size or size % 4 or size > 0x20000 or blob + off + size > len(buf):
            continue
        out.append((buf[h + 3] == 0, buf[blob + off:blob + off + size]))
    return out


def shipped_vertex_shaders(game: str):
    """hash -> trimmed microcode of every vertex shader in data0.big's shader archives."""
    path = os.path.join(game, "data0.big")
    with open(path, "rb") as f:
        data = f.read()
    files, _ = big4.read_index(data)
    shaders = {}
    for name, off, size in files:
        if not (name.startswith("data/fifarna/shader") and name.endswith(".big")):
            continue
        entry = data[off:off + size]
        inner = chunkzip.decompress(entry) if chunkzip.is_chunkzip(entry) else entry
        for pixel, code in containers(inner):
            if pixel:
                continue
            code = code[:used_dwords(code) * 4]
            shaders[fnv(code)] = code
    return shaders


def v_line(runtime: bytes, runtime_hash: int, by_length):
    """VertexPatch::Line: the shipped shader of the same length differing in the fewest (<= 32) 3-dword groups."""
    n = len(runtime) // 4
    best = None
    for shipped_hash, code in by_length.get(n, []):
        groups = []
        for i in range(n):
            if code[i * 4:i * 4 + 4] != runtime[i * 4:i * 4 + 4] and (not groups or groups[-1] != i // 3):
                groups.append(i // 3)
                if len(groups) > 32:
                    break
        if len(groups) <= 32 and (best is None or len(groups) < len(best[1])):
            best = (shipped_hash, groups)
    if not best or not best[1]:
        return None
    line = "V %x %x" % (best[0], runtime_hash)
    for g in best[1]:
        w = [struct.unpack_from("<I", runtime, (g * 3 + k) * 4)[0] if g * 3 + k < n else 0 for k in range(3)]
        line += " %x:%x.%x.%x" % (g, w[0], w[1], w[2])
    return line


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--game", required=True, help="FIFA 10 folder (with data0.big)")
    ap.add_argument("--out", default=DEFAULT_OUT)
    ap.add_argument("caches", nargs="+", help="ReGPU cache dirs (pipelines.manifest + shadercache/)")
    args = ap.parse_args()

    shipped = shipped_vertex_shaders(args.game)
    by_length = {}
    for h, code in shipped.items():
        by_length.setdefault(len(code) // 4, []).append((h, code))
    print("shipped vertex shaders: %d" % len(shipped))

    p_lines, v_lines = [], {}
    seen_p = set()

    def add_manifest_text(text):
        for line in text.splitlines():
            line = line.strip()
            if line.startswith("P ") and line not in seen_p:
                seen_p.add(line)
                p_lines.append(line)
            elif line.startswith("V "):
                parts = line.split()
                if len(parts) >= 3:
                    v_lines.setdefault(int(parts[2], 16), line)

    if os.path.exists(args.out):
        add_manifest_text(open(args.out, encoding="ascii").read())
    for cache in args.caches:
        manifest = os.path.join(cache, "pipelines.manifest")
        if os.path.exists(manifest):
            add_manifest_text(open(manifest, encoding="ascii").read())
        for f in glob.glob(os.path.join(cache, "shadercache", "vs_*.ucode")):
            h = int(os.path.basename(f)[3:19], 16)
            if h in shipped or h in v_lines:
                continue
            code = open(f, "rb").read()
            if fnv(code) != h:
                continue
            line = v_line(code, h, by_length)
            if line:
                v_lines[h] = line

    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    with open(args.out, "w", encoding="ascii", newline="\n") as out:
        out.write("# ReGPU pipeline seed for FIFA 10 (tools/make_regpu_seed.py): shader hashes and render state only.\n")
        for line in sorted(v_lines.values()):
            out.write(line + "\n")
        for line in p_lines:
            out.write(line + "\n")
    print("%s: %d pipelines, %d vertex shader variants" % (args.out, len(p_lines), len(v_lines)))


if __name__ == "__main__":
    main()
