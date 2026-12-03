// Xenos point sprites: a point list draws a screen-aligned square per point,
// the size the vertex shader exports (oPts.x) or else the render state's,
// clamped to the render state's minimum and maximum, with the coordinate
// across the square (0,0 top left to 1,1 bottom right) in the pixel shader's
// generated register (iPointCoord in XenosRecomp's pixel shaders). The host
// draws them as points through this shader, which emits each as a strip.
//
// The vertex layout is what XenosRecomp (RENUT_RECOMP) writes for every vertex
// shader and pixel shader (see rectangle_list_gs.hlsl). A vertex shader that
// killed its vertex exports a negative size.

struct Vertex
{
    float4 position : SV_Position;
    float4 texcoord[10] : TEXCOORD0;
    float4 color[2] : COLOR0;
    float2 pointCoord : POINTCOORD;
    float pointSize : POINTSIZE;
};

// SharedConstants (draw.cpp): at 1312 the render state's point width and
// height and minimum and maximum size, at 1328 the size of the host viewport
// (what clip space spans), all in guest pixels (the host viewport is the
// render resolution scale times that, so sprites scale with it).
#if defined(__spirv__)
// Zandatsu (renut/0057): read SharedConstants from the dynamic UBO at set 7 (remapped to set 4 by
// RemapDrawShaderSets when compact sets are active, video.cpp:382) instead of vk::RawBufferLoad
// (PhysicalStorageBuffer), which crashes libGLES_mali.so cmpbe_v2_compile_multiple_shaders at 0x40
// (issues #47, #83, #101).
struct BanjoSharedConstants { float4 v[84]; };
[[vk::binding(0, 7)]] ConstantBuffer<BanjoSharedConstants> g_BanjoShared;

float4 PointState() { return g_BanjoShared.v[82]; }
float4 ViewportState() { return g_BanjoShared.v[83]; }

#if defined(BANJO_DEKO3D)
static const float kUp = 1.0;
#else
// The vertex shaders' clip space has y flipped (-fvk-invert-y).
static const float kUp = -1.0;
#endif
#else
cbuffer SharedConstants : register(b2, space4)
{
    float4 g_PointState : packoffset(c82);
    float4 g_ViewportState : packoffset(c83);
};

float4 PointState() { return g_PointState; }
float4 ViewportState() { return g_ViewportState; }

static const float kUp = 1.0;
#endif

[maxvertexcount(4)]
void main(point Vertex input[1], inout TriangleStream<Vertex> output)
{
    const Vertex v = input[0];
    if (v.pointSize < 0.0)
        return;

    const float4 state = PointState();
    float2 size = v.pointSize > 0.0 ? v.pointSize.xx : state.xy;
    if (state.w > 0.0)
        size = min(size, state.w);
    size = max(size, state.z);

    // Half the size in clip space: a pixel is 2 / viewport of the NDC range.
    const float2 half_size = size / ViewportState().xy * v.position.w;
    const float2 corners[4] = { float2(-1.0, 1.0), float2(1.0, 1.0), float2(-1.0, -1.0), float2(1.0, -1.0) };
    const float2 coords[4] = { float2(0.0, 0.0), float2(1.0, 0.0), float2(0.0, 1.0), float2(1.0, 1.0) };
    [unroll] for (uint i = 0; i < 4; ++i)
    {
        Vertex corner = v;
        corner.position.xy += corners[i] * float2(1.0, kUp) * half_size;
        corner.pointCoord = coords[i];
        output.Append(corner);
    }
}
