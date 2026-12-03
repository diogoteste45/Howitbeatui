"""Summarises EA VP6 movies (.vp6: MVhd video header, SCHl audio header, then MV0K/MV0F video and
SCCl/SCDl audio chunks), so a PS3 movie can be checked against the Xbox 360 one it replaces.

  py -3 tools/vp6info.py FILE_OR_DIR [FILE_OR_DIR ...]
  py -3 tools/vp6info.py --compare XBOX_DIR PS3_DIR     same-named files side by side
"""
import os
import struct
import sys


def info(path):
    with open(path, 'rb') as f:
        head = f.read(1 << 16)
        size = os.path.getsize(path)
    if head[:4] != b'MVhd':
        return {'error': f'not an EA VP6 file (starts with {head[:4]!r})'}
    codec = head[8:12].decode('latin1')
    w, h = struct.unpack_from('<HH', head, 12)
    frames, largest, denom, num = struct.unpack_from('<IIII', head, 16)
    r = {'codec': codec, 'size': f'{w}x{h}', 'frames': frames, 'fps': round(denom / num, 3) if num else 0,
         'seconds': round(frames * num / denom, 1) if denom else 0, 'MB': round(size / 2**20, 1)}
    # The audio header: SCHl + platform tag (GSTR/PT..) and its patch bytes; codec fields differ per platform.
    at = struct.unpack_from('<I', head, 4)[0]
    tags = []
    while at + 8 <= len(head) and len(tags) < 12:
        tag = head[at:at + 4].decode('latin1')
        n = struct.unpack_from('<I', head, at + 4)[0]
        if tag == 'SCHl':
            r['audio_header'] = head[at + 8:at + n].hex(' ')
        tags.append(tag)
        if n < 8:
            break
        at += n
    r['chunks'] = ' '.join(tags)
    return r


def files(arg):
    if os.path.isdir(arg):
        return sorted(os.path.join(arg, n) for n in os.listdir(arg) if n.lower().endswith('.vp6'))
    return [arg]


if len(sys.argv) > 3 and sys.argv[1] == '--compare':
    a, b = sys.argv[2], sys.argv[3]
    names = sorted({n.lower() for n in os.listdir(a) if n.lower().endswith('.vp6')} |
                   {n.lower() for n in os.listdir(b) if n.lower().endswith('.vp6')})
    lookup = lambda d: {n.lower(): os.path.join(d, n) for n in os.listdir(d)}
    la, lb = lookup(a), lookup(b)
    for n in names:
        print(f'== {n}')
        for label, l in (('xbox', la), ('ps3 ', lb)):
            print(f'  {label}:', info(l[n]) if n in l else 'MISSING')
else:
    for arg in sys.argv[1:]:
        for p in files(arg):
            print(os.path.basename(p), info(p))
