#!/usr/bin/env python3
"""Recover the original generated inputs locally from the user-supplied ELF.
Never commit recovered shader data. Only generate inside the build workspace.
"""
import hashlib
from pathlib import Path
import struct
import sys
import importlib.util

lib, out = Path(sys.argv[1]), Path(sys.argv[2])
b = lib.read_bytes()
assert hashlib.sha256(b).hexdigest() == "cd23437a270f13b37190b9c670c771c808d5f8b5bbc9a8e91f54255f992e0a9d"
assert b[:6] == b'\x7fELF\x02\x01'
assert struct.unpack_from('<H', b, 18)[0] == 183
out.mkdir(parents=True, exist_ok=True)
host = out / "host_shaders"
host.mkdir(exist_ok=True)

def get(off, size):
    data = b[off:off+size]
    assert len(data) == size
    return data

def vals(a):
    return ','.join(str(x) for x in a)

def array(name, data, external=False):
    rows = [','.join(f'0x{x:02x}' for x in data[i:i+24]) for i in range(0,len(data),24)]
    prefix = 'extern "C" const' if external else 'alignas(4) static const'
    return f'{prefix} uint8_t {name}[] = {{\n'+',\n'.join(rows)+'\n};\n'

compressed, decompressed, count, layout = struct.unpack_from('<QQQI', b, 0xded80)
assert (compressed, decompressed, count, layout) == (295649,1277940,332,8)
cache = get(0x96a98,compressed)
assert cache[:4] == b'\x28\xb5\x2f\xfd'
# Writable data is mapped with VA - file offset == 0x8000.
entries = list(struct.iter_unpack('<Q30I',get(0x2744f0,count*128)))
vertex = list(struct.iter_unpack('<6BH', get(0x27eaf0,1992)))
literals = list(struct.iter_unpack('<5I', get(0x27f2b8,4540)))
assert len(vertex)==249 and len(literals)==227
for row in entries:
    h,*v=row
    assert v[2]+v[3]<=decompressed
    assert v[23]+v[24]<=len(vertex)
    assert v[25]+v[26]<=len(literals)
lines=['#include "gpu/shaders/shader_cache.h"',
       'static_assert(sizeof(ShaderCacheEntry)==128);',
       'static_assert(sizeof(ShaderVertexInput)==8);',
       'static_assert(sizeof(ShaderLiteral)==20);',
       'ShaderCacheEntry g_shaderCacheEntries[] = {']
for h,*v in entries:
    lines.append('{'+f'0x{h:016x}ULL,'+vals(v[:7])+',{'+vals(v[7:15])+'},{'+vals(v[15:23])+'},'+vals(v[23:])+'},')
lines += ['};','ShaderVertexInput g_shaderVertexInputs[] = {']
lines += ['{'+vals(row)+'},' for row in vertex]
lines += ['};','ShaderLiteral g_shaderLiterals[] = {']
lines += ['{'+str(row[0])+',{'+vals(row[1:])+'}},' for row in literals]
lines += ['};',f'const size_t g_shaderCacheEntryCount={count};',
          f'const uint32_t g_shaderCacheLayout={layout};',
          f'const size_t g_spirvCacheCompressedSize={compressed};',
          f'const size_t g_spirvCacheDecompressedSize={decompressed};',
          'const uint8_t g_compressedDxilCache[]={0};',
          'const size_t g_dxilCacheCompressedSize=0;',
          'const size_t g_dxilCacheDecompressedSize=0;',
          array('g_compressedSpirvCache',cache,True)]
(out/'shader_cache.cpp').write_text('\n'.join(lines))
rows=list(struct.iter_unpack('<QQ?3x4I4x',get(0x92b88,13280)))
assert len(rows)==332
lines=['#pragma once','#include <cstddef>','#include <cstdint>',
'namespace renut::gpu {',
'struct Fifa10ShaderUcodeMapEntry { uint64_t ucode_hash; uint64_t container_hash; bool pixel; uint32_t code_size; uint32_t virtual_size; uint32_t physical_size; uint32_t physical_offset; };',
'inline constexpr Fifa10ShaderUcodeMapEntry kFifa10ShaderUcodeMap[] = {']
for u,c,p,*v in rows:
    lines.append('{'+f'0x{u:016x}ULL,0x{c:016x}ULL,'+('true' if p else 'false')+','+vals(v)+'},')
lines += ['};','inline constexpr size_t kFifa10ShaderUcodeMapCount=sizeof(kFifa10ShaderUcodeMap)/sizeof(kFifa10ShaderUcodeMap[0]);','}']
(out/'fifa10_shader_ucode_map.h').write_text('\n'.join(lines)+'\n')
shaders = {
'present_easu_ps':(0x75421,18544),'present_rcas_ps':(0x79c91,7788),
'present_cas_ps':(0x7bafd,5244),'present_sgsr_ps':(0x7cf79,10840),
'texture_mip_ps':(0x7fc03,2228),'present_vs':(0x804b7,1448),
'present_ps':(0x80a5f,2940),'resolve_copy_ps':(0x815db,1416),
'depth_resolve_ps':(0x81b63,3264),'depth_resolve_ms_ps':(0x82823,3156),
'rectangle_list_gs':(0x83477,5476),'point_sprite_gs':(0x849db,3672),
'stream_convert_cs':(0x85833,20268),'target_readback_cs':(0x8a75f,5312),
'bc_decode_cs':(0x8bc1f,21292),'overlay_vs':(0x90f67,1444),'overlay_ps':(0x9150b,1556)}
spec=importlib.util.spec_from_file_location('readback_fix',Path(__file__).resolve().parents[1]/'fix_renut_readback_spirv.py')
fix=importlib.util.module_from_spec(spec)
spec.loader.exec_module(fix)
for name,(off,size) in shaders.items():
    blob=get(off,size)
    assert blob[:4]==b'\x03\x02\x23\x07' and size%4==0
    if name=='target_readback_cs':
        blob=fix.repair(blob)
    (host/(name+'.spirv.h')).write_text('#pragma once\n#include <cstdint>\n'+array('g_'+name+'_spirv',blob))
print(f'Recovered original {count} shader entries, {len(rows)} microcode records, {len(shaders)} host shaders.')
print('Frame interpolation shader not present in ELF; compile from original HLSL if needed.')
