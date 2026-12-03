"""Finds references to a guest address: data words, and lis+addi/ori pairs in code."""
import argparse, bisect, glob, os, re, struct

ap = argparse.ArgumentParser()
ap.add_argument("--dump", required=True)
ap.add_argument("--generated", required=True)
ap.add_argument("--base", required=True)
ap.add_argument("--target", required=True)
args = ap.parse_args()
target = int(args.target, 16)

starts = set()
for p in glob.glob(os.path.join(args.generated, "*_funcs.h")):
    starts.update(int(m, 16) for m in re.findall(r"DECLARE_REX_FUNC\(sub_([0-9A-F]{8})\)", open(p, errors="replace").read()))
starts = sorted(starts)
func_of = lambda a: starts[bisect.bisect_right(starts, a) - 1]

for path in sorted(glob.glob(os.path.join(args.dump, args.base.upper() + "_*.bin"))):
    name, va = os.path.basename(path)[len(args.base) + 1:-4].rsplit("_", 1)
    va = int(va, 16)
    data = open(path, "rb").read()
    n = len(data) // 4
    words = struct.unpack(">%dI" % n, data[: n * 4])
    if name == ".text":
        for i, w in enumerate(words):
            # lis rd, hi: hi is the target's high half, plus one when addi's low half is negative
            hi = w & 0xFFFF
            if (w >> 26) != 15 or ((w >> 16) & 0x1F) != 0 or hi not in ((target >> 16), ((target >> 16) + 1) & 0xFFFF):
                continue
            rd = (w >> 21) & 0x1F
            for j in range(i + 1, min(i + 9, n)):
                x = words[j]
                op = x >> 26
                if op == 14 and ((x >> 16) & 0x1F) == rd:
                    lo = x & 0xFFFF
                    v = (hi << 16) + (lo - 0x10000 if lo & 0x8000 else lo)
                elif op == 24 and ((x >> 21) & 0x1F) == rd:
                    v = (hi << 16) | (x & 0xFFFF)
                else:
                    continue
                if v & 0xFFFFFFFF == target:
                    print(f"code ref at 0x{va + i * 4:08X} in sub_{func_of(va + i * 4):08X}")
                break
    else:
        for i, w in enumerate(words):
            if w == target:
                print(f"data ref in {name} at 0x{va + i * 4:08X}")
