"""Lists `stw rS,<off>(rA)` instructions in an address range, with the enclosing function start."""
import argparse, bisect, glob, os, re, struct

ap = argparse.ArgumentParser()
ap.add_argument("--dump", required=True)
ap.add_argument("--generated", required=True)
ap.add_argument("--base", required=True)
ap.add_argument("--offset", type=int, required=True)
ap.add_argument("--lo", required=True)
ap.add_argument("--hi", required=True)
args = ap.parse_args()

path = glob.glob(os.path.join(args.dump, args.base.upper() + "_.text_*.bin"))[0]
va0 = int(path.rsplit("_", 1)[1][:-4], 16)
data = open(path, "rb").read()
words = struct.unpack(">%dI" % (len(data) // 4), data[: len(data) // 4 * 4])
starts = set()
for p in glob.glob(os.path.join(args.generated, "*_funcs.h")):
    starts.update(int(m, 16) for m in re.findall(r"DECLARE_REX_FUNC\(sub_([0-9A-F]{8})\)", open(p, errors="replace").read()))
starts = sorted(starts)
lo, hi = int(args.lo, 16), int(args.hi, 16)
for i, w in enumerate(words):
    addr = va0 + i * 4
    if lo <= addr < hi and (w >> 26) in (36, 37) and (w & 0xFFFF) == args.offset:
        f = starts[bisect.bisect_right(starts, addr) - 1]
        print(f"0x{addr:08X} in sub_{f:08X}: stw r{(w >> 21) & 0x1F},{args.offset}(r{(w >> 16) & 0x1F})")
