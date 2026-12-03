// Zandatsu (renut/0019): AMD FidelityFX FSR 1 EASU, the first pass of present_effect = fsr when the frame is upscaled
// (backend/present.cpp, RecordEffectPrePass): the guest frame into the intermediate image of the output's size.
//   scale/translate = the frame's share of the texture (as present_vs); param0/param1 = the output's width/height.
#include "utility.hlsli"

#define A_GPU 1
#define A_HLSL 1
// SwordMan (Android, renut/0021): the half-precision EASU (FSR_EASU_H). Without -enable-16bit-types ffx_a.h's half
// types are min16float, which DXC emits as 32-bit floats with RelaxedPrecision: Turnip (ir3) and Mali do those in
// 16 bits, and the device needs no shaderFloat16. The index is the push constant's, uniform: no
// NonUniformResourceIndex. RP5 at 305 MHz (SD480+ profile), 540p to 1080p: EASU ~13 ms a frame in 32 bits.
#define A_HALF 1
#include "ffx_a.h"

AH4 FsrEasuRH(AF2 p)
{
    return AH4(g_Textures[g_Push.textureIndex].GatherRed(g_Samplers[g_Push.samplerIndex], p));
}
AH4 FsrEasuGH(AF2 p)
{
    return AH4(g_Textures[g_Push.textureIndex].GatherGreen(g_Samplers[g_Push.samplerIndex], p));
}
AH4 FsrEasuBH(AF2 p)
{
    return AH4(g_Textures[g_Push.textureIndex].GatherBlue(g_Samplers[g_Push.samplerIndex], p));
}

#define FSR_EASU_H 1
#include "ffx_fsr1.h"

struct PSInput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

float4 main(PSInput input) : SV_Target0
{
    uint w, h;
    g_Textures[g_Push.textureIndex].GetDimensions(w, h);
    const float2 size = float2(w, h);
    const float2 view = g_Push.scale * size;  // the frame, in source texels
    AU4 con0, con1, con2, con3;
    FsrEasuCon(con0, con1, con2, con3, view.x, view.y, size.x, size.y, g_Push.param0, g_Push.param1);
    // The frame starts at translate (the fit's trim): moved in source texels.
    con0.zw = asuint(asfloat(con0.zw) + g_Push.translate * size);
    AH3 color;
    FsrEasuH(color, AU2(input.position.xy), con0, con1, con2, con3);
    return float4(AF3(color), 1.0);
}
