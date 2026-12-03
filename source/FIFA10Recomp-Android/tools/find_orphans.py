"""Finds guest functions the recompiler missed: 32-bit big-endian code pointers stored in
data sections (vtables, callback tables) that are neither a known function start nor a
known jump-table label. Prints them as [functions] override entries.

Needs a section dump from `REX_DUMP_IMAGE_DIR=<dir> rexglue codegen ...` and the generated
sources of the module.
"""
import argparse
import glob
import os
import re
import struct
import sys

ap = argparse.ArgumentParser()
ap.add_argument("--dump", required=True)
ap.add_argument("--generated", required=True, help="generated/<module> directory")
ap.add_argument("--base", required=True, help="module image base, e.g. 82300000")
ap.add_argument("--out", help="write override entries to this file")
args = ap.parse_args()

prefix = args.base.upper() + "_"
sections = {}
for path in glob.glob(os.path.join(args.dump, prefix + "*.bin")):
    name, va = os.path.basename(path)[len(prefix):-4].rsplit("_", 1)
    sections[(name, int(va, 16))] = open(path, "rb").read()

text = [(va, d) for (n, va), d in sections.items() if n == ".text"]
if not text:
    sys.exit("no .text section in dump")
code_lo = min(va for va, _ in text)
code_hi = max(va + len(d) for va, d in text)

known = set()
sub_re = re.compile(r"\bsub_([0-9A-F]{8})\b")
loc_re = re.compile(r"\bloc_([0-9A-F]{8})\b")
for path in glob.glob(os.path.join(args.generated, "*.cpp")) + glob.glob(os.path.join(args.generated, "*.h")):
    with open(path, "r", errors="replace") as f:
        data = f.read()
    known.update(int(m, 16) for m in sub_re.findall(data))
    known.update(int(m, 16) for m in loc_re.findall(data))
import_addrs = set()
for path in glob.glob(os.path.join(args.generated, "*_register.cpp")):
    with open(path, "r", errors="replace") as f:
        import_addrs.update(int(m, 16) for m in re.findall(r"SetFunction\(0x([0-9A-F]{8}), __imp__", f.read()))
known |= import_addrs
print(f"known function starts/labels: {len(known)}", file=sys.stderr)

candidates = {}
for (name, va), data in sections.items():
    if name not in (".rdata", ".data") and not name.startswith(".embsec"):
        continue
    for off in range(0, len(data) - 3, 4):
        v = struct.unpack_from(">I", data, off)[0]
        if code_lo <= v < code_hi and v % 4 == 0 and v not in known:
            candidates.setdefault(v, []).append(va + off)

print(f"orphan code pointers: {len(candidates)}", file=sys.stderr)

text_words = {}
for va, data in text:
    n = len(data) // 4
    text_words[va] = struct.unpack(">%dI" % n, data[: n * 4])


def word_at(addr):
    for va, words in text_words.items():
        idx = (addr - va) // 4
        if va <= addr and 0 <= idx < len(words):
            return words[idx]
    return None


def starts_function(addr):
    """A function entry follows a terminator: blr, bctr, plain b, trap, or padding."""
    w = word_at(addr - 4)
    if w is None:
        return True
    return w in (0x4E800020, 0x4E800420, 0x7FE00008, 0) or ((w >> 26) == 18 and not (w & 1))

# A conditional branch (bc, no link) target is a label inside a function, never a function entry.
cond_targets = set()
for va, data in text:
    n = len(data) // 4
    words = struct.unpack(">%dI" % n, data[: n * 4])
    for i, w in enumerate(words):
        if (w >> 26) == 16 and not (w & 1):
            disp = w & 0xFFFC
            disp = disp - 0x10000 if disp & 0x8000 else disp
            cond_targets.add((disp if w & 2 else va + i * 4 + disp) & 0xFFFFFFFF)

# Pointers materialised in code: lis rD,hi ; addi/ori rD,rD,lo (a few instructions apart).
lis_hits = 0
for va, data in text:
    n = len(data) // 4
    words = struct.unpack(">%dI" % n, data[: n * 4])
    for i, w in enumerate(words):
        if (w >> 26) != 15 or ((w >> 16) & 0x1F) != 0:
            continue
        rd = (w >> 21) & 0x1F
        hi = w & 0xFFFF
        if hi < 0x8200 or hi > 0x8600:
            continue
        for j in range(i + 1, min(i + 9, n)):
            x = words[j]
            op = x >> 26
            if op == 14 and ((x >> 16) & 0x1F) == rd:  # addi rA,rS... fields: rD=bits21-25, rA=bits16-20
                lo = x & 0xFFFF
                lo = lo - 0x10000 if lo & 0x8000 else lo
                v = ((hi << 16) + lo) & 0xFFFFFFFF
            elif op == 24 and ((x >> 21) & 0x1F) == rd:  # ori rA,rS,imm
                v = (hi << 16) | (x & 0xFFFF)
            else:
                continue
            if code_lo <= v < code_hi and v % 4 == 0 and v not in known:
                candidates.setdefault(v, []).append(va + i * 4)
                lis_hits += 1
            break
print(f"code-built pointers added: {lis_hits}; total candidates: {len(candidates)}", file=sys.stderr)
dropped = [v for v in candidates if v in cond_targets or not starts_function(v)]
for v in dropped:
    del candidates[v]
print(f"dropped {len(dropped)} conditional-branch targets; remaining: {len(candidates)}", file=sys.stderr)
lines = [f"0x{v:08X} = {{}}" for v in sorted(candidates)]
if args.out:
    existing = set()
    if os.path.exists(args.out):
        with open(args.out) as f:
            content = f.read()
        existing = {int(m, 16) for m in re.findall(r"^(0x[0-9A-Fa-f]+)\s*=", content, re.M)}
        bad = cond_targets | import_addrs  # import thunks are emitted by the SDK itself
        pruned = [a for a in existing if a in bad or not starts_function(a)]
        if pruned:
            prune_set = set(pruned)
            kept = [l for l in content.splitlines()
                    if not (re.match(r"^(0x[0-9A-Fa-f]+)\s*=", l) and int(l.split("=")[0].strip(), 16) in prune_set)]
            with open(args.out, "w") as f:
                f.write("\n".join(kept) + "\n")
            existing -= set(pruned)
            print(f"pruned {len(pruned)} existing entries (conditional-branch targets / import thunks)", file=sys.stderr)
    new = [l for v, l in zip(sorted(candidates), lines) if v not in existing]
    with open(args.out, "a") as f:
        f.write("\n".join(new) + ("\n" if new else ""))
    print(f"appended {len(new)} entries to {args.out}", file=sys.stderr)
else:
    print("\n".join(lines))
