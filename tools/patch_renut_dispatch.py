#!/usr/bin/env python3
"""Patch the exact original ARM64 ReNUT library at vkCreateDevice.
Build the position-independent payload from renut_dispatch.S. Preserve all
existing segment virtual addresses, dynamic relocations and symbols.
"""
import hashlib
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

ORIGINAL_SHA = 'cd23437a270f13b37190b9c670c771c808d5f8b5bbc9a8e91f54255f992e0a9d'
CALL = 0x20053c
STUB = 0x23ccb0
SHIFT = 0x4000

PATCHES = [(CALL,STUB,'20013fd6'),(0x201fb8,0x23cd98,'740200f9'),(0x1f1644,0x23cdd4,'00013fd6')]

# V4 diagnostic: trace the actual call site before entering Vulkan.
# These offsets are valid only for ORIGINAL_SHA. The trace tail-calls the
# original function with its original arguments and return address.
TRACE_STUBS = {8: 0x23cf50, 9: 0x23cf58, 10: 0x23cf60}
TRACE_SITES = {0x1f1ab0: 8, 0x1f1c00: 10, 0x1f1fc0: 9, 0x1f2de8: 8, 0x1f3130: 8, 0x1f33a0: 9, 0x1f363c: 9, 0x1f4a34: 8, 0x1f5274: 9, 0x1f6a08: 8, 0x1f6c40: 8, 0x1f6e80: 8, 0x1f6f14: 8, 0x1f6ff0: 8, 0x1f7090: 8, 0x1f7144: 8, 0x1f7234: 9, 0x1f7264: 8, 0x1f729c: 8, 0x1f7304: 9, 0x1f7370: 8, 0x1f7390: 8, 0x1f73fc: 8, 0x1f7634: 8, 0x1f7e38: 9, 0x1f7e6c: 9, 0x1f7f04: 9, 0x1f7f3c: 9, 0x1f7f60: 9, 0x1f7fe0: 9, 0x1f8054: 8, 0x1f82cc: 10, 0x1f8338: 9, 0x1f838c: 9, 0x1f8c0c: 8, 0x1f8f28: 8, 0x1f8f90: 9, 0x1f91c0: 8, 0x1f9758: 8, 0x13f878: 8, 0x148800: 8, 0x148824: 9, 0x148844: 8, 0x14885c: 8, 0x148940: 9, 0x148964: 9, 0x14897c: 8, 0x1489c8: 8, 0x1489dc: 8}
PATCHES += [(site, TRACE_STUBS[reg], struct.pack('<I', 0xd63f0000 | (reg << 5)).hex()) for site, reg in TRACE_SITES.items()]

def build_payload():
    # V3: preserve instance dispatch except BDA, reject failed VkBuffer creation,
    # and trace BDA calls without changing the original getter's stack frame.
    return bytes.fromhex('fd7bbda9fd030091f35301a9f51300f9f30303aa690500b4280440f90abd9652ca73a772e80400b40b0140b97f010a6b60000054080540f9fbffff170b1140b90b04003420013fd680040035750240f9950300b4140d00d0881a42f9680200b4e00315aa6109001000013fd6c00000b5881a42f9e00315aa8109003000013fd6400100b4080d00d0001d03f9e30300aa8000805281090030c20900500df2ff97000080520d000014080d00d008a941f9880000b4e00315aae1031faa00013fd67f0200f9c0008052e1070030020a005000f2ff97e0008012f51340f9f35341a9fd7bc3a8c0035fd6880640f9680000b4740200f9c0035fd6fd7bbfa9fd030091e00314aa2bd1fe977f0200f9c0008052a1050030e2080030eef1ff97fd7bc1a8c0035fd6fd7bbda9fd030091f35301a9f51300f9f30300aaf40301aaf50308aae30300aa240840f980008052c1030030c2080050dff1ff97e00313aae10314aaa0023fd6f30300aae30300aa80008052a1020030a2080030d6f1ff97e00313aaf51340f9f35341a9fd7bc3a8c0035fd6766b4765744275666665724465766963654164647265737300766b476574427566666572446576696365416464726573734b4852004649464131302d52454e55540042444120646576696365206469737061746368207265736f6c7665643a2025702028696e7374616e6365207461626c6520707265736572766564290052654e55543a2042444120756e617661696c61626c65206f722064697361626c656400506c756d653a20566b42756666657220616c6c6f636174696f6e206661696c65643b2072657475726e696e67206e756c6c206275666665720042444120626567696e3a206465766963653d2570206275666665723d25700042444120656e643a20616464726573733d257000') + bytes.fromhex('000000f00308aa05000014f00309aa03000014f0030aaa01000014ffc304d1e00700a9e20f01a9e41702a9e61f03a9e82704a9ea2f05a9ec3706a9ee3f07a9f04708a9fe4b00f911423bd5f14f00f9e00705ade20f06ade41707ade61f08ad23eeff90c30303cb631000d1e40310aa80008052a1020010020300106ef1ff97e00745ade20f46ade41747ade61f48adf14f40f911421bd5fe4b40f9f04748a9ee3f47a9ec3746a9ea2f45a9e82744a9e61f43a9e41742a9e20f41a9e00740a9ffc3049100021fd64649464131302d52454e55542d564b0063616c6c736974653d3078256c78207461726765743d257000')

def patch(original: bytes, payload: bytes) -> bytes:
    assert hashlib.sha256(original).hexdigest() == ORIGINAL_SHA, 'unexpected ReNUT input'
    assert original[:6] == b'\x7fELF\x02\x01' and struct.unpack_from('<H', original, 18)[0] == 183
    assert original[CALL:CALL+4] == bytes.fromhex('20013fd6'), 'unexpected vkCreateDevice call'
    assert 0 < len(payload) < 0x1000
    phoff, shoff = struct.unpack_from('<QQ', original, 32)
    phentsize, phnum, shentsize, shnum, shstrndx = struct.unpack_from('<HHHHH', original, 54)
    assert (phentsize, shentsize) == (56, 64)
    phdrs = [list(struct.unpack_from('<II6Q', original, phoff+i*phentsize)) for i in range(phnum)]
    shdrs = [list(struct.unpack_from('<II4QII2Q', original, shoff+i*shentsize)) for i in range(shnum)]
    rx = [p for p in phdrs if p[0] == 1 and p[1] == 5]
    assert len(rx) == 1 and rx[0][2:7] == [0,0,0,STUB,STUB]
    assert all(p[3] >= STUB + len(payload) for p in phdrs if p[0] == 1 and p is not rx[0])
    out = bytearray(original[:STUB] + payload + b'\0'*(SHIFT-len(payload)) + original[STUB:])
    delta = STUB-CALL
    assert delta % 4 == 0 and -(1<<27) <= delta < (1<<27)
    for call,target,expected in PATCHES:
        assert original[call:call+4].hex() == expected
        struct.pack_into('<I',out,call,0x94000000 | (((target-call)//4)&0x3ffffff))
    for i,p in enumerate(phdrs):
        if p is rx[0]:
            p[5] += len(payload); p[6] += len(payload)
        elif p[2] >= STUB:
            p[2] += SHIFT
        if p[0] == 1: assert p[2] % p[7] == p[3] % p[7]
        struct.pack_into('<II6Q',out,phoff+i*phentsize,*p)
    oldstr = shdrs[shstrndx]
    strings = original[oldstr[4]:oldstr[4]+oldstr[5]]
    newname = len(strings)
    strings += b'.renutfix\0'
    for s in shdrs:
        if s[4] >= STUB: s[4] += SHIFT
    oldstr[4] = len(out); oldstr[5] = len(strings)
    out.extend(strings)
    out.extend(b'\0'*(-len(out)%8))
    newshoff = len(out)
    shdrs.append([newname,1,6,STUB,STUB,len(payload),0,0,4,0])
    for s in shdrs: out.extend(struct.pack('<II4QII2Q',*s))
    struct.pack_into('<Q',out,40,newshoff)
    struct.pack_into('<H',out,60,len(shdrs))
    assert out[STUB:STUB+len(payload)] == payload
    return bytes(out)

def verify(path):
    b = Path(path).read_bytes()
    for call,target,_ in PATCHES:
        branch = struct.unpack_from('<I',b,call)[0]
        assert branch == 0x94000000 | (((target-call)//4)&0x3ffffff), 'ReNUT call patch missing'
    payload = build_payload()
    assert b[STUB:STUB+len(payload)] == payload, 'Native payload mismatch'
    phoff = struct.unpack_from('<Q',b,32)[0]
    phnum = struct.unpack_from('<H',b,56)[0]
    for i in range(phnum):
        p=struct.unpack_from('<II6Q',b,phoff+56*i)
        if p[0]==1 and p[1]==5 and p[3]<=STUB<p[3]+p[5]:
            assert b[STUB:STUB+4]==bytes.fromhex('fd7bbda9')
            print('ReNUT patched executable segment verified')
            return
    raise AssertionError('Patch not in executable LOAD segment')

if __name__ == '__main__':
    path=Path(sys.argv[1])
    if len(sys.argv)>2 and sys.argv[2]=='--verify':
        verify(path)
    else:
        path.write_bytes(patch(path.read_bytes(),build_payload()))
        verify(path)
        print('ReNUT: device-specific BDA resolution; SHA256',hashlib.sha256(path.read_bytes()).hexdigest())
