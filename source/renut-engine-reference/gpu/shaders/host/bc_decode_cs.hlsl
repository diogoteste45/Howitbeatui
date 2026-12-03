// SwordMan (Android): decodes BC1-BC5 blocks (the guest's DXT1, DXT2/3, DXT4/5, DXT5A and DXN) into plain texels
// for a device without textureCompressionBC (Mali), or where the driver's BC copies are not trusted
// (swordman_renut_bc_decode). The staging holds the guest blocks already endian-swapped (ReadLevel in
// render/textures.cpp), in rows of blocks; the output is the decoded_blocks layout (DecodeBlockRow in
// render/format.cpp): each row of blocks is 4 rows of texels, dstRowPitch bytes apart, then copied into the
// texture as for any uncompressed format. One thread per block. Both buffers are reached by their device address
// (the upload ring's), so the pipeline has no descriptor sets.
// The decode follows the BCn rules of the Vulkan spec (Data Format specification, "S3TC" and "RGTC"); the
// approach (a compute pass per upload, a thread per block) is the one of Themaister's Granite (MIT) as used by
// leegao/bcn_layer, rewritten here for the five formats the Xbox 360 has.
// Must match BcDecodePush in render/textures.cpp.

struct BcDecodePush
{
    uint64_t src;          // device address of block (0, 0, 0)
    uint64_t dst;          // device address of texel (0, 0, 0)
    uint blocksW;
    uint blocksH;
    uint blockCount;       // blocksW * blocksH * depth
    uint format;           // 1 BC1, 2 BC2, 3 BC3, 4 BC4, 5 BC5
    uint srcRowPitch;      // bytes between rows of blocks
    uint srcSlicePitch;
    uint dstRowPitch;      // bytes between rows of texels
    uint dstSlicePitch;
};

[[vk::push_constant]] ConstantBuffer<BcDecodePush> g_Push;

uint Load(uint64_t address) { return vk::RawBufferLoad<uint>(address, 4); }
void Store(uint64_t address, uint value) { vk::RawBufferStore<uint>(address, value, 4); }

uint3 Rgb565(uint c)
{
    const uint r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
    return uint3((r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2));
}

// BC1 colour: four RGBA8 palette entries. 'opaque' (BC2/BC3) always uses the four-colour mode.
void ColorPalette(uint endpoints, bool opaque, out uint4 palette[4])
{
    const uint c0 = endpoints & 0xFFFF, c1 = endpoints >> 16;
    const uint3 a = Rgb565(c0), b = Rgb565(c1);
    palette[0] = uint4(a, 255);
    palette[1] = uint4(b, 255);
    if (opaque || c0 > c1) {
        palette[2] = uint4((2 * a + b + 1) / 3, 255);
        palette[3] = uint4((a + 2 * b + 1) / 3, 255);
    } else {
        palette[2] = uint4((a + b) / 2, 255);
        palette[3] = uint4(0, 0, 0, 0);
    }
}

// BC4 (and the alpha of BC3, each half of BC5): the 8 values of the block's two endpoints.
uint AlphaValue(uint a0, uint a1, uint index)
{
    if (index == 0) return a0;
    if (index == 1) return a1;
    if (a0 > a1) return ((8 - index) * a0 + (index - 1) * a1 + 3) / 7;
    if (index == 6) return 0;
    if (index == 7) return 255;
    return ((6 - index) * a0 + (index - 1) * a1 + 2) / 5;
}

// The 16 values of a BC4 block (two words), texel i in bits 8i of out[i / 4].
void DecodeAlpha(uint w0, uint w1, out uint rows[4])
{
    const uint a0 = w0 & 0xFF, a1 = (w0 >> 8) & 0xFF;
    // 48 bits of 3-bit indices from byte 2.
    const uint lo = (w0 >> 16) | (w1 << 16);  // indices 0-9 (and 2 bits of 10)
    const uint hi = w1 >> 8;                  // bits 24-47: indices 8-15
    for (uint y = 0; y < 4; ++y) {
        uint row = 0;
        for (uint x = 0; x < 4; ++x) {
            const uint i = y * 4 + x;
            const uint index = i < 8 ? (lo >> (3 * i)) & 7 : (hi >> (3 * (i - 8))) & 7;
            row |= AlphaValue(a0, a1, index) << (8 * x);
        }
        rows[y] = row;
    }
}

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    const uint block = id.x;
    if (block >= g_Push.blockCount)
        return;
    const uint bx = block % g_Push.blocksW;
    const uint rest = block / g_Push.blocksW;
    const uint by = rest % g_Push.blocksH;
    const uint bz = rest / g_Push.blocksH;
    const uint format = g_Push.format;
    if (format == 6) {
        // Zandatsu (renut/0050): BC1 (8 B) -> ASTC 4x4 LDR (16 B), 4x menos VRAM e banda na Mali.
        const uint64_t src = g_Push.src + uint64_t(bz) * g_Push.srcSlicePitch + uint64_t(by) * g_Push.srcRowPitch +
                             uint64_t(bx) * 8;
        const uint64_t dst = g_Push.dst + uint64_t(bz) * g_Push.dstSlicePitch + uint64_t(by) * g_Push.dstRowPitch +
                             uint64_t(bx) * 16;
        const uint endpoints = Load(src);
        const uint indices = Load(src + 4);
        const uint c0 = endpoints & 0xFFFF;
        const uint c1 = endpoints >> 16;
        const uint3 a = Rgb565(c0);
        const uint3 b = Rgb565(c1);
        uint w0, w1, w2, w3 = 0;
        if (c0 > c1) {
            // 4-color opaque: ASTC 4x4, 1 partition, CEM 8 (LDR RGB direct), 2-bit weights (0, 21, 43, 64).
            const bool swapped = (a.r + a.g + a.b) > (b.r + b.g + b.b);
            const uint3 e0 = swapped ? b : a;
            const uint3 e1 = swapped ? a : b;
            w0 = 0x10042u | (e0.r << 17) | (e1.r << 25);
            w1 = (e1.r >> 7) | (e0.g << 1) | (e1.g << 9) | (e0.b << 17) | (e1.b << 25);
            w2 = (e1.b >> 7);
            for (uint i = 0; i < 16; ++i) {
                const uint idx = (indices >> (2 * i)) & 3;
                uint w = (idx == 0) ? 0u : (idx == 1) ? 3u : (idx == 2) ? 1u : 2u;
                if (swapped) w = 3u - w;
                const uint rev = ((w & 1u) << 1) | (w >> 1);
                w3 |= rev << (30 - 2 * i);
            }
        } else {
            // 3-color + transparent (idx == 3).
            bool hasTrans = false;
            bool allTrans = true;
            uint3 sum = uint3(0, 0, 0);
            uint nOpaque = 0;
            for (uint i = 0; i < 16; ++i) {
                const uint idx = (indices >> (2 * i)) & 3;
                if (idx == 3) {
                    hasTrans = true;
                } else {
                    allTrans = false;
                    sum += (idx == 0) ? a : (idx == 1) ? b : ((a + b) >> 1);
                    nOpaque++;
                }
            }
            if (allTrans) {
                // ASTC Void-Extent constant (0, 0, 0, 0).
                w0 = 0xFFFFFDFCu;
                w1 = 0xFFFFFFFFu;
                w2 = 0u;
                w3 = 0u;
            } else if (!hasTrans) {
                const bool swapped = (a.r + a.g + a.b) > (b.r + b.g + b.b);
                const uint3 e0 = swapped ? b : a;
                const uint3 e1 = swapped ? a : b;
                w0 = 0x10042u | (e0.r << 17) | (e1.r << 25);
                w1 = (e1.r >> 7) | (e0.g << 1) | (e1.g << 9) | (e0.b << 17) | (e1.b << 25);
                w2 = (e1.b >> 7);
                for (uint i = 0; i < 16; ++i) {
                    const uint idx = (indices >> (2 * i)) & 3;
                    uint w = (idx == 0) ? 0u : (idx == 1) ? 3u : 1u;
                    if (swapped) w = 3u - w;
                    const uint rev = ((w & 1u) << 1) | (w >> 1);
                    w3 |= rev << (30 - 2 * i);
                }
            } else {
                // Punch-through alpha: ASTC CEM 12 (LDR RGBA direct), e0=(0,0,0,0), e1=(avg,255).
                const uint3 avg = sum / max(nOpaque, 1u);
                w0 = 0x18042u | (avg.r << 25);
                w1 = (avg.r >> 7) | (avg.g << 9) | (avg.b << 25);
                w2 = (avg.b >> 7) | (255u << 9);
                for (uint i = 0; i < 16; ++i) {
                    const uint idx = (indices >> (2 * i)) & 3;
                    const uint w = (idx == 3) ? 0u : 3u;
                    w3 |= w << (30 - 2 * i);
                }
            }
        }
        Store(dst, w0);
        Store(dst + 4, w1);
        Store(dst + 8, w2);
        Store(dst + 12, w3);
        return;
    }
    const uint blockBytes = (format == 1 || format == 4) ? 8 : 16;
    const uint64_t src = g_Push.src + uint64_t(bz) * g_Push.srcSlicePitch + uint64_t(by) * g_Push.srcRowPitch +
                         uint64_t(bx) * blockBytes;
    const uint texelBytes = format == 4 ? 1 : format == 5 ? 2 : 4;
    const uint64_t dst = g_Push.dst + uint64_t(bz) * g_Push.dstSlicePitch +
                         uint64_t(by * 4) * g_Push.dstRowPitch + uint64_t(bx) * 4 * texelBytes;

    if (format == 4 || format == 5) {
        uint r[4], g[4];
        DecodeAlpha(Load(src), Load(src + 4), r);
        if (format == 4) {
            for (uint y = 0; y < 4; ++y)
                Store(dst + uint64_t(y) * g_Push.dstRowPitch, r[y]);
            return;
        }
        DecodeAlpha(Load(src + 8), Load(src + 12), g);
        for (uint y = 0; y < 4; ++y) {
            // Two RG8 texels per word.
            const uint lo = (r[y] & 0xFF) | ((g[y] & 0xFF) << 8) | (((r[y] >> 8) & 0xFF) << 16) | (((g[y] >> 8) & 0xFF) << 24);
            const uint hi = ((r[y] >> 16) & 0xFF) | (((g[y] >> 16) & 0xFF) << 8) | ((r[y] >> 24) << 16) | ((g[y] >> 24) << 24);
            const uint64_t row = dst + uint64_t(y) * g_Push.dstRowPitch;
            Store(row, lo);
            Store(row + 4, hi);
        }
        return;
    }

    // BC1 colour block: at 0 for BC1, after the 8 alpha bytes for BC2 and BC3.
    const uint64_t color = format == 1 ? src : src + 8;
    uint4 palette[4];
    ColorPalette(Load(color), format != 1, palette);
    const uint indices = Load(color + 4);
    uint alpha[4];
    if (format == 3) {
        DecodeAlpha(Load(src), Load(src + 4), alpha);
    } else if (format == 2) {
        // 4 bits per texel, a row of four in each 16 bits.
        const uint w0 = Load(src), w1 = Load(src + 4);
        for (uint y = 0; y < 4; ++y) {
            const uint bits = ((y < 2 ? w0 : w1) >> (16 * (y & 1))) & 0xFFFF;
            uint row = 0;
            for (uint x = 0; x < 4; ++x)
                row |= ((bits >> (4 * x)) & 15) * 17 << (8 * x);
            alpha[y] = row;
        }
    }
    for (uint y = 0; y < 4; ++y) {
        const uint64_t row = dst + uint64_t(y) * g_Push.dstRowPitch;
        for (uint x = 0; x < 4; ++x) {
            const uint4 c = palette[(indices >> (2 * (y * 4 + x))) & 3];
            const uint a = format == 1 ? c.a : (alpha[y] >> (8 * x)) & 0xFF;
            Store(row + 4 * x, c.r | (c.g << 8) | (c.b << 16) | (a << 24));
        }
    }
}
