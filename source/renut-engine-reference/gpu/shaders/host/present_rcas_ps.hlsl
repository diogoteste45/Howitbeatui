// Zandatsu (renut/0019): AMD FidelityFX FSR 1 RCAS, the second pass of present_effect = fsr: the intermediate image
// (EASU's, or the bilinear scan-out's when the frame is not upscaled) sharpened to the output, then the gamma ramp.
//   textureIndex = the intermediate image (read 1:1); samplerIndex's bits = the sharpness reduction in stops (float,
//   present_fsr_sharpness_reduction); param0/param1 as present_ps.
#include "utility.hlsli"
#include "present_output.hlsli"

#define A_GPU 1
#define A_HLSL 1
// Zandatsu (renut/0052): half-precision RCAS (FSR_RCAS_H), matching present_easu_ps.hlsl (renut/0021).
// Without -enable-16bit-types ffx_a.h maps AH* to min16float (SPIR-V RelaxedPrecision), which Mali and
// Adreno execute at 2x FP16 throughput without needing shaderFloat16.
#define A_HALF 1
#include "ffx_a.h"

AH4 FsrRcasLoadH(ASW2 p)
{
    return AH4(g_Textures[g_Push.textureIndex].Load(int3(p, 0)));  // SwordMan (renut/0021): uniform index
}
void FsrRcasInputH(inout AH1 r, inout AH1 g, inout AH1 b) {}

#define FSR_RCAS_H 1
#include "ffx_fsr1.h"

struct PSInput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

float4 main(PSInput input) : SV_Target0
{
    AU4 con;
    FsrRcasCon(con, asfloat(g_Push.samplerIndex));
    AH3 color;
    FsrRcasH(color.r, color.g, color.b, AU2(PresentPixel(input.uv)), con);
    return float4(PresentOutput(AF3(color)), 1.0);
}
