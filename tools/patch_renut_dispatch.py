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

# Retain the successful device and buffer fixes. Remove expensive per-draw tracing.
PATCHES = [(CALL,STUB,'20013fd6'),(0x201fb8,0x23cd98,'740200f9')]
RESOLVE_ENTRY = 0x1163e4
RESOLVE_STUB = 0x23cf50
SCANOUT_ENTRY = 0x117290
SCANOUT_STUB = 0x23d0b8

def build_payload():
    # Existing V3 payload, aligned to the verified resolve callback address.
    payload = bytes.fromhex('fd7bbda9fd030091f35301a9f51300f9f30303aa690500b4280440f90abd9652ca73a772e80400b40b0140b97f010a6b60000054080540f9fbffff170b1140b90b04003420013fd680040035750240f9950300b4140d00d0881a42f9680200b4e00315aa6109001000013fd6c00000b5881a42f9e00315aa8109003000013fd6400100b4080d00d0001d03f9e30300aa8000805281090030c20900500df2ff97000080520d000014080d00d008a941f9880000b4e00315aae1031faa00013fd67f0200f9c0008052e1070030020a005000f2ff97e0008012f51340f9f35341a9fd7bc3a8c0035fd6880640f9680000b4740200f9c0035fd6fd7bbfa9fd030091e00314aa2bd1fe977f0200f9c0008052a1050030e2080030eef1ff97fd7bc1a8c0035fd6fd7bbda9fd030091f35301a9f51300f9f30300aaf40301aaf50308aae30300aa240840f980008052c1030030c2080050dff1ff97e00313aae10314aaa0023fd6f30300aae30300aa80008052a1020030a2080030d6f1ff97e00313aaf51340f9f35341a9fd7bc3a8c0035fd6766b4765744275666665724465766963654164647265737300766b476574427566666572446576696365416464726573734b4852004649464131302d52454e55540042444120646576696365206469737061746368207265736f6c7665643a2025702028696e7374616e6365207461626c6520707265736572766564290052654e55543a2042444120756e617661696c61626c65206f722064697361626c656400506c756d653a20566b42756666657220616c6c6f636174696f6e206661696c65643b2072657475726e696e67206e756c6c206275666665720042444120626567696e3a206465766963653d2570206275666665723d25700042444120656e643a20616464726573733d257000000000fd7bbaa9fd030091f35301a9f30300aaff2b00b9000c80529ef1ff97f40300aae10313aae2a3009114000094ff7f03a9ff7f04a9f42b00f9e0c300910d1dfc97e02b40f9400000b41e0000948120fc97f32b40b9800080522107001062070030e303132a73f1ff97e003132af35341a9fd7bc6a8c0035fd608600091080400a9020800f9c9010010ca010010092900a9a90100100a030010092901a9090100100a010010092902a9090300104a040010092903a90a2100f9c0035fd6c0035fd6f0f9ff17fd7bbea9fd030091f35301a913d040a9000c80526ef1ff97e10313aae20314aae5ffff97f35341a9fd7bc2a8c0035fd6082440a90a0840f9282400a92a0800f9c0035fd6fd7bbea9fd030091f30b00f9130840f9000440f9fa64fb9700000012600200b9f30b40f9fd7bc2a8c0035fd6e0031faac0035fd64649464131302d52454e5554005265736f6c766520636f6d706c657465643a20737563636573733d256400')
    payload += bytes((-len(payload)) % 4)
    assert STUB + len(payload) == SCANOUT_STUB
    return payload + bytes.fromhex('fd7bbfa9fd030091e00313aae1e3009106000094fd7bc1a860000035631240b96f68fb170669fb17fd7bb6a9fd030091f35301a9f55b02a9f76303a9f30300aaf40301aa681a40b9090500123f090071e1110054691e40b92a1500125f19007161110054491150372a7d0c530a1100345f814071c2100054692e40b93f01087161100054692640b92910f837692a40b929250653c90f0035692240b92a3100534a0500116b3240b95f010b6b010f00547f011471c10e00542a650d534a0500116b3640b95f010b6b210e00547f410b71e10d00542a7d1a53aa0d0035087916531fa10071410d0054691e40b9294d1412691e40b9294d14120a0090d22a07a0f229010a8b0a00a4d23f010aeb080c0054763dfc97c00b0036750640f9480200f0165946f9560b00b4b74656b9f703003580078052e852fc97a00a00b4f80300aa080316cbc80200b409fd60d3890200b5f703082a1f7f00a91f7f01a91f7f02a91f1b00f91f3b00b90860a05208008272080300b90820a052080700b968008052083700b9173b00b9e003172a610080525453fc97b74616b905000014e00318aa3553fc973a000014d842378b682643290809c05a2909c05a08a70329682644290809c05a2909c05a08a70429682645290809c05a2909c05a08a70529ff7f04a9ff7f05a9ff7f06a9ff7f07a9e003172a61620091e2630191e80301916560fd97f74340b9ff0e007123040054ff060031e0030054e84740b91f05007181030054f82f40f9580300b4083f40f9080300b409ab51293f011471a10200545f410b7161020054880200f908530291880600f9971200b989aa022989aa03299f2600b9681240b91f190072e100005480008052a1010010e2010030631e40b9e403172a92f0ff97200080520200001400008052f76343a9f55b42a9f35341a9fd7bcaa8c0035fd64649464131302d52454e55540056372070726573656e74696e672058455f535741502066657463683d2530387820736c6f743d257500')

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
    # Replace the unconditional Android success stub with a tail branch to the
    # synchronous render-thread callback. Do not change the caller's LR.
    assert original[RESOLVE_ENTRY:RESOLVE_ENTRY+4].hex() == 'fd7bbfa9'
    struct.pack_into('<I',out,RESOLVE_ENTRY,0x14000000 | (((RESOLVE_STUB-RESOLVE_ENTRY)//4)&0x3ffffff))
    # Use the real guest scan-out texture when the known 720p RGBA8 fetch is valid.
    assert original[SCANOUT_ENTRY:SCANOUT_ENTRY+4].hex() == '631240b9'
    struct.pack_into('<I',out,SCANOUT_ENTRY,0x14000000 | (((SCANOUT_STUB-SCANOUT_ENTRY)//4)&0x3ffffff))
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
    assert struct.unpack_from('<I',b,RESOLVE_ENTRY)[0] == 0x14000000 | (((RESOLVE_STUB-RESOLVE_ENTRY)//4)&0x3ffffff)
    assert struct.unpack_from('<I',b,SCANOUT_ENTRY)[0] == 0x14000000 | (((SCANOUT_STUB-SCANOUT_ENTRY)//4)&0x3ffffff)
    assert b[0x1f1644:0x1f1648].hex() == '00013fd6', 'BDA hot path must not log'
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
