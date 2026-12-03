/**
 * @file    gpu/render/format.cpp
 */
#include "renut_engine/gpu/render/format.h"

#include "renut_engine/gpu/backend/backend.h"      // banjo-nx (2026-10-19): IsDeko3D
#include "renut_engine/gpu/banjo_renut_tuning.h"  // banjo-nx (2026-10-19): Depth24On

#include <cstring>
#if defined(__ARM_NEON) || defined(__aarch64__)
#include <arm_neon.h>
#endif

#include <rex/cvar.h>

// SwordMan (Android): the same 24-bit depth on Vulkan with swordman_renut_d24s8 (a test of the Turnip hang: ARMSX2
// documents one with D32S8 and discard). The scene's depth is D24S8 on the Xenos; D24FS8 stays 32-bit float.
REXCVAR_DEFINE_BOOL(swordman_renut_d24s8, false, "SwordMan",
                    "Renut (Vulkan): the game's D24S8 depth targets as D24_UNORM_S8_UINT instead of D32_SFLOAT_S8_UINT")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace renut::gpu {

plume::RenderFormat ColorTargetFormat(GpuColorFormat format) {
  switch (format) {
  case GpuColorFormat::Fmt8_8_8_8:
  case GpuColorFormat::Fmt8_8_8_8_Gamma:
    return plume::RenderFormat::R8G8B8A8_UNORM;
  case GpuColorFormat::Fmt2_10_10_10:
    return plume::RenderFormat::R16G16B16A16_UNORM;
  case GpuColorFormat::Fmt2_10_10_10_Float:
  case GpuColorFormat::Fmt16_16_16_16_Float:
    return plume::RenderFormat::R16G16B16A16_FLOAT;
  case GpuColorFormat::Fmt16_16:
    return plume::RenderFormat::R16G16_SNORM;
  case GpuColorFormat::Fmt16_16_16_16:
    return plume::RenderFormat::R16G16B16A16_SNORM;
  case GpuColorFormat::Fmt16_16_Float:
    return plume::RenderFormat::R16G16_FLOAT;
  case GpuColorFormat::Fmt32_Float:
    return plume::RenderFormat::R32_FLOAT;
  case GpuColorFormat::Fmt32_32_Float:
    return plume::RenderFormat::R32G32_FLOAT;
  default:
    return plume::RenderFormat::R8G8B8A8_UNORM;
  }
}

plume::RenderFormat DepthTargetFormat() {
  // Both Xenos depth formats (24-bit unorm and 20e4 float) fit in 32-bit float
  // depth; plume offers no 24-bit depth format.
  return plume::RenderFormat::D32_FLOAT_S8_UINT;
}

plume::RenderFormat DepthTargetFormat(u32 d3d_format) {
  // banjo-nx (2026-10-19, banjo_deko3d_depth24): the Xenos stores D24S8 depth as 24-bit unorm; a host Z24S8 target
  // holds the same values (a resolve or a fetch gives the unorm as a float, as the Xenos's does) in half the bytes of
  // D32_FLOAT_S8_UINT. The 20e4 float format (D24FS8) has no host equivalent and stays 32-bit float.
  if ((d3d_format & 0x3F) == u32(GpuTextureFormat::Fmt24_8) && (IsDeko3D() || REXCVAR_GET(swordman_renut_d24s8)) &&
      banjo::renut_gpu::Depth24On())
    return plume::RenderFormat::D24_UNORM_S8_UINT;
  return DepthTargetFormat();
}

plume::RenderBlend ConvertBlendFactor(u32 factor) {
  switch (static_cast<D3DBlend>(factor)) {
  case D3DBlend::Zero:
    return plume::RenderBlend::ZERO;
  case D3DBlend::One:
    return plume::RenderBlend::ONE;
  case D3DBlend::SrcColor:
    return plume::RenderBlend::SRC_COLOR;
  case D3DBlend::InvSrcColor:
    return plume::RenderBlend::INV_SRC_COLOR;
  case D3DBlend::SrcAlpha:
    return plume::RenderBlend::SRC_ALPHA;
  case D3DBlend::InvSrcAlpha:
    return plume::RenderBlend::INV_SRC_ALPHA;
  case D3DBlend::DestColor:
    return plume::RenderBlend::DEST_COLOR;
  case D3DBlend::InvDestColor:
    return plume::RenderBlend::INV_DEST_COLOR;
  case D3DBlend::DestAlpha:
    return plume::RenderBlend::DEST_ALPHA;
  case D3DBlend::InvDestAlpha:
    return plume::RenderBlend::INV_DEST_ALPHA;
  case D3DBlend::BlendFactor:
  case D3DBlend::ConstantAlpha:
    return plume::RenderBlend::BLEND_FACTOR;
  case D3DBlend::InvBlendFactor:
  case D3DBlend::InvConstantAlpha:
    return plume::RenderBlend::INV_BLEND_FACTOR;
  case D3DBlend::SrcAlphaSat:
    return plume::RenderBlend::SRC_ALPHA_SAT;
  default:
    return plume::RenderBlend::ONE;
  }
}

plume::RenderBlendOperation ConvertBlendOp(u32 op) {
  switch (static_cast<D3DBlendOp>(op)) {
  case D3DBlendOp::Subtract:
    return plume::RenderBlendOperation::SUBTRACT;
  case D3DBlendOp::Min:
    return plume::RenderBlendOperation::MIN;
  case D3DBlendOp::Max:
    return plume::RenderBlendOperation::MAX;
  case D3DBlendOp::RevSubtract:
    return plume::RenderBlendOperation::REV_SUBTRACT;
  case D3DBlendOp::Add:
  default:
    return plume::RenderBlendOperation::ADD;
  }
}

plume::RenderComparisonFunction ConvertCompareFunction(u32 func) {
  switch (static_cast<D3DCmpFunc>(func & 7)) {
  case D3DCmpFunc::Never:
    return plume::RenderComparisonFunction::NEVER;
  case D3DCmpFunc::Less:
    return plume::RenderComparisonFunction::LESS;
  case D3DCmpFunc::Equal:
    return plume::RenderComparisonFunction::EQUAL;
  case D3DCmpFunc::LessEqual:
    return plume::RenderComparisonFunction::LESS_EQUAL;
  case D3DCmpFunc::Greater:
    return plume::RenderComparisonFunction::GREATER;
  case D3DCmpFunc::NotEqual:
    return plume::RenderComparisonFunction::NOT_EQUAL;
  case D3DCmpFunc::GreaterEqual:
    return plume::RenderComparisonFunction::GREATER_EQUAL;
  case D3DCmpFunc::Always:
  default:
    return plume::RenderComparisonFunction::ALWAYS;
  }
}

plume::RenderStencilOp ConvertStencilOp(u32 op) {
  switch (static_cast<D3DStencilOp>(op & 7)) {
  case D3DStencilOp::Zero:
    return plume::RenderStencilOp::ZERO;
  case D3DStencilOp::Replace:
    return plume::RenderStencilOp::REPLACE;
  case D3DStencilOp::IncrSat:
    return plume::RenderStencilOp::INCREMENT_AND_CLAMP;
  case D3DStencilOp::DecrSat:
    return plume::RenderStencilOp::DECREMENT_AND_CLAMP;
  case D3DStencilOp::Invert:
    return plume::RenderStencilOp::INVERT;
  case D3DStencilOp::Incr:
    return plume::RenderStencilOp::INCREMENT_AND_WRAP;
  case D3DStencilOp::Decr:
    return plume::RenderStencilOp::DECREMENT_AND_WRAP;
  case D3DStencilOp::Keep:
  default:
    return plume::RenderStencilOp::KEEP;
  }
}

TextureFormatInfo GetTextureFormatInfo(GpuTextureFormat format, bool is_signed) {
  using F = plume::RenderFormat;
  using C = TexelConversion;
  auto plain = [](F host, u32 bytes) {
    return TextureFormatInfo{host, C::Copy, 1, bytes, bytes, false};
  };
  auto expand = [](F host, C conversion, u32 guest_bytes, u32 host_bytes) {
    return TextureFormatInfo{host, conversion, 1, guest_bytes, host_bytes, false};
  };
  auto bc = [](F host, u32 bytes) { return TextureFormatInfo{host, C::Copy, 4, bytes, bytes, true}; };

  using T = GpuTextureFormat;
  switch (format) {
  case T::Fmt8:
  case T::Fmt8_A:
  case T::Fmt8_B:
    return plain(is_signed ? F::R8_SNORM : F::R8_UNORM, 1);
  case T::Fmt8_8:
    return plain(is_signed ? F::R8G8_SNORM : F::R8G8_UNORM, 2);
  case T::Fmt8_8_8_8:
  case T::Fmt8_8_8_8_A:
  case T::Fmt8_8_8_8_As16_16_16_16:
    return plain(is_signed ? F::R8G8B8A8_SNORM : F::R8G8B8A8_UNORM, 4);
  case T::Fmt1_5_5_5:
    return expand(F::R8G8B8A8_UNORM, C::R5G5B5A1, 2, 4);
  case T::Fmt5_6_5:
    return expand(F::R8G8B8A8_UNORM, C::R5G6B5, 2, 4);
  case T::Fmt4_4_4_4:
    return expand(F::R8G8B8A8_UNORM, C::R4G4B4A4, 2, 4);
  case T::Fmt2_10_10_10:
  case T::Fmt2_10_10_10_As16_16_16_16:
    return expand(F::R16G16B16A16_UNORM, C::R10G10B10A2, 4, 8);
  case T::Fmt11_11_10:
  case T::Fmt11_11_10_As16_16_16_16:
    return expand(F::R16G16B16A16_UNORM, C::R11G11B10, 4, 8);
  case T::Fmt10_11_11:
  case T::Fmt10_11_11_As16_16_16_16:
    return expand(F::R16G16B16A16_UNORM, C::R10G11B11, 4, 8);
  case T::FmtDXT1:
  case T::FmtDXT1_As16_16_16_16:
    return bc(F::BC1_UNORM, 8);
  case T::FmtDXT2_3:
  case T::FmtDXT2_3_As16_16_16_16:
    return bc(F::BC2_UNORM, 16);
  case T::FmtDXT4_5:
  case T::FmtDXT4_5_As16_16_16_16:
    return bc(F::BC3_UNORM, 16);
  case T::FmtDXT5A:
    return bc(F::BC4_UNORM, 8);
  case T::FmtDXN:
    return bc(F::BC5_UNORM, 16);
  case T::FmtCTX1: {
    TextureFormatInfo info{F::R8G8_UNORM, C::CTX1, 4, 8, 4 * 4 * 2, false};
    info.decoded_blocks = true;
    return info;
  }
  case T::Fmt24_8:
  case T::Fmt24_8_Float:
    return expand(F::R32_FLOAT, C::Depth24, 4, 4);
  case T::Fmt16:
  case T::Fmt16_Expand:
    return plain(is_signed ? F::R16_SNORM : F::R16_UNORM, 2);
  case T::Fmt16_16:
  case T::Fmt16_16_Expand:
    return plain(is_signed ? F::R16G16_SNORM : F::R16G16_UNORM, 4);
  case T::Fmt16_16_16_16:
  case T::Fmt16_16_16_16_Expand:
    return plain(is_signed ? F::R16G16B16A16_SNORM : F::R16G16B16A16_UNORM, 8);
  case T::Fmt16_Float:
    return plain(F::R16_FLOAT, 2);
  case T::Fmt16_16_Float:
    return plain(F::R16G16_FLOAT, 4);
  case T::Fmt16_16_16_16_Float:
    return plain(F::R16G16B16A16_FLOAT, 8);
  case T::Fmt32_Float:
    return plain(F::R32_FLOAT, 4);
  case T::Fmt32_32_Float:
    return plain(F::R32G32_FLOAT, 8);
  case T::Fmt32_32_32_32_Float:
    return plain(F::R32G32B32A32_FLOAT, 16);
  default:
    return {};
  }
}

TextureFormatInfo DecodedBcInfo(const TextureFormatInfo &info, bool bc1_astc) {
  using F = plume::RenderFormat;
  if (!info.compressed)
    return info;
  TextureFormatInfo out = info;
  uint32_t texel_bytes = 4;
  switch (info.host) {
  case F::BC1_UNORM:
    if (bc1_astc) {
      out.conversion = TexelConversion::BC1_ASTC;
      out.host = F::ASTC_4x4_UNORM;
      out.host_block_bytes = 16;
      out.compressed = true;
      out.decoded_blocks = false;
      return out;
    }
    out.conversion = TexelConversion::BC1;
    out.host = F::R8G8B8A8_UNORM;
    break;
  case F::BC2_UNORM:
    out.conversion = TexelConversion::BC2;
    out.host = F::R8G8B8A8_UNORM;
    break;
  case F::BC3_UNORM:
    out.conversion = TexelConversion::BC3;
    out.host = F::R8G8B8A8_UNORM;
    break;
  case F::BC4_UNORM:
    out.conversion = TexelConversion::BC4;
    out.host = F::R8_UNORM;
    texel_bytes = 1;
    break;
  case F::BC5_UNORM:
    out.conversion = TexelConversion::BC5;
    out.host = F::R8G8_UNORM;
    texel_bytes = 2;
    break;
  default:
    return info;
  }
  out.host_block_bytes = info.block_size * info.block_size * texel_bytes;
  out.compressed = false;
  out.decoded_blocks = true;
  return out;
}

namespace {

inline uint8_t Expand(uint32_t value, uint32_t bits) {
  const uint32_t max = (1u << bits) - 1;
  return uint8_t((value * 255u + max / 2) / max);
}

inline uint16_t Expand16(uint32_t value, uint32_t bits) {
  const uint32_t max = (1u << bits) - 1;
  return uint16_t((uint64_t(value) * 65535u + max / 2) / max);
}

} // namespace

void ConvertTexels(TexelConversion conversion, const uint8_t *src, uint8_t *dst, uint32_t count) {
  // Xenos packs the first component in the lowest bits; the host formats put
  // it first in memory, so components are kept in XYZW order and the fetch
  // constant's swizzle is applied by the texture view.
  switch (conversion) {
  case TexelConversion::Copy:
    break;
  case TexelConversion::R5G6B5: {
    uint32_t i = 0;
#if defined(__ARM_NEON) || defined(__aarch64__)
    const uint16x8_t m5 = vdupq_n_u16(0x1F), m6 = vdupq_n_u16(0x3F);
    const uint8x8_t opaque = vdup_n_u8(0xFF);
    for (; i + 8 <= count; i += 8, src += 16, dst += 32) {
      const uint16x8_t v = vld1q_u16(reinterpret_cast<const uint16_t *>(src));
      const uint8x8_t r5 = vmovn_u16(vandq_u16(v, m5));
      const uint8x8_t g6 = vmovn_u16(vandq_u16(vshrq_n_u16(v, 5), m6));
      const uint8x8_t b5 = vmovn_u16(vshrq_n_u16(v, 11));
      uint8x8x4_t rgba;
      rgba.val[0] = vorr_u8(vshl_n_u8(r5, 3), vshr_n_u8(r5, 2));
      rgba.val[1] = vorr_u8(vshl_n_u8(g6, 2), vshr_n_u8(g6, 4));
      rgba.val[2] = vorr_u8(vshl_n_u8(b5, 3), vshr_n_u8(b5, 2));
      rgba.val[3] = opaque;
      vst4_u8(dst, rgba);
    }
#endif
    for (; i < count; ++i, src += 2, dst += 4) {
      uint16_t v;
      std::memcpy(&v, src, 2);
      dst[0] = Expand(v & 0x1F, 5);
      dst[1] = Expand((v >> 5) & 0x3F, 6);
      dst[2] = Expand((v >> 11) & 0x1F, 5);
      dst[3] = 0xFF;
    }
    break;
  }
  case TexelConversion::R5G5B5A1: {
    uint32_t i = 0;
#if defined(__ARM_NEON) || defined(__aarch64__)
    const uint16x8_t m5 = vdupq_n_u16(0x1F);
    for (; i + 8 <= count; i += 8, src += 16, dst += 32) {
      const uint16x8_t v = vld1q_u16(reinterpret_cast<const uint16_t *>(src));
      const uint8x8_t r5 = vmovn_u16(vandq_u16(v, m5));
      const uint8x8_t g5 = vmovn_u16(vandq_u16(vshrq_n_u16(v, 5), m5));
      const uint8x8_t b5 = vmovn_u16(vandq_u16(vshrq_n_u16(v, 10), m5));
      const uint8x8_t a1 = vmovn_u16(vreinterpretq_u16_s16(vshrq_n_s16(vreinterpretq_s16_u16(v), 15)));
      uint8x8x4_t rgba;
      rgba.val[0] = vorr_u8(vshl_n_u8(r5, 3), vshr_n_u8(r5, 2));
      rgba.val[1] = vorr_u8(vshl_n_u8(g5, 3), vshr_n_u8(g5, 2));
      rgba.val[2] = vorr_u8(vshl_n_u8(b5, 3), vshr_n_u8(b5, 2));
      rgba.val[3] = a1;
      vst4_u8(dst, rgba);
    }
#endif
    for (; i < count; ++i, src += 2, dst += 4) {
      uint16_t v;
      std::memcpy(&v, src, 2);
      dst[0] = Expand(v & 0x1F, 5);
      dst[1] = Expand((v >> 5) & 0x1F, 5);
      dst[2] = Expand((v >> 10) & 0x1F, 5);
      dst[3] = (v & 0x8000) ? 0xFF : 0x00;
    }
    break;
  }
  case TexelConversion::R4G4B4A4: {
    uint32_t i = 0;
#if defined(__ARM_NEON) || defined(__aarch64__)
    const uint16x8_t m4 = vdupq_n_u16(0xF);
    for (; i + 8 <= count; i += 8, src += 16, dst += 32) {
      const uint16x8_t v = vld1q_u16(reinterpret_cast<const uint16_t *>(src));
      const uint8x8_t r4 = vmovn_u16(vandq_u16(v, m4));
      const uint8x8_t g4 = vmovn_u16(vandq_u16(vshrq_n_u16(v, 4), m4));
      const uint8x8_t b4 = vmovn_u16(vandq_u16(vshrq_n_u16(v, 8), m4));
      const uint8x8_t a4 = vmovn_u16(vshrq_n_u16(v, 12));
      uint8x8x4_t rgba;
      rgba.val[0] = vorr_u8(vshl_n_u8(r4, 4), r4);
      rgba.val[1] = vorr_u8(vshl_n_u8(g4, 4), g4);
      rgba.val[2] = vorr_u8(vshl_n_u8(b4, 4), b4);
      rgba.val[3] = vorr_u8(vshl_n_u8(a4, 4), a4);
      vst4_u8(dst, rgba);
    }
#endif
    for (; i < count; ++i, src += 2, dst += 4) {
      uint16_t v;
      std::memcpy(&v, src, 2);
      dst[0] = Expand(v & 0xF, 4);
      dst[1] = Expand((v >> 4) & 0xF, 4);
      dst[2] = Expand((v >> 8) & 0xF, 4);
      dst[3] = Expand((v >> 12) & 0xF, 4);
    }
    break;
  }
  case TexelConversion::R10G10B10A2:
  case TexelConversion::R11G11B10:
  case TexelConversion::R10G11B11: {
    uint32_t bits[4];
    if (conversion == TexelConversion::R10G10B10A2) {
      bits[0] = 10, bits[1] = 10, bits[2] = 10, bits[3] = 2;
    } else if (conversion == TexelConversion::R11G11B10) {
      bits[0] = 11, bits[1] = 11, bits[2] = 10, bits[3] = 0;
    } else {
      bits[0] = 10, bits[1] = 11, bits[2] = 11, bits[3] = 0;
    }
    for (uint32_t i = 0; i < count; ++i, src += 4, dst += 8) {
      uint32_t v;
      std::memcpy(&v, src, 4);
      uint16_t out[4];
      uint32_t shift = 0;
      for (uint32_t c = 0; c < 4; ++c) {
        if (!bits[c]) {
          out[c] = 0xFFFF;
          continue;
        }
        out[c] = Expand16((v >> shift) & ((1u << bits[c]) - 1), bits[c]);
        shift += bits[c];
      }
      std::memcpy(dst, out, 8);
    }
    break;
  }
  case TexelConversion::Depth24: {
    uint32_t i = 0;
#if defined(__ARM_NEON) || defined(__aarch64__)
    constexpr float kInvDepth24 = 1.0f / float(0xFFFFFF);
    for (; i + 4 <= count; i += 4, src += 16, dst += 16) {
      const uint32x4_t v = vshrq_n_u32(vld1q_u32(reinterpret_cast<const uint32_t *>(src)), 8);
      vst1q_f32(reinterpret_cast<float *>(dst), vmulq_n_f32(vcvtq_f32_u32(v), kInvDepth24));
    }
#endif
    for (; i < count; ++i, src += 4, dst += 4) {
      uint32_t v;
      std::memcpy(&v, src, 4);
      const float depth = float(v >> 8) / float(0xFFFFFF);
      std::memcpy(dst, &depth, 4);
    }
    break;
  }
  case TexelConversion::CTX1:
  case TexelConversion::Unsupported:
    break;
  }
}

namespace {

// SwordMan (Android): BC decoding on the CPU, as bc_decode_cs does it (swordman_renut_bc_decode = cpu).
uint32_t Load32(const uint8_t *p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
  return v;
}

void Rgb565(uint32_t c, uint32_t out[3]) {
  const uint32_t r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
  out[0] = (r << 3) | (r >> 2);
  out[1] = (g << 2) | (g >> 4);
  out[2] = (b << 3) | (b >> 2);
}

// The 16 colours of a BC1 colour block as RGBA8 words, texel i at out[i].
void DecodeColorBlock(const uint8_t *block, bool opaque, uint32_t out[16]) {
  const uint32_t endpoints = Load32(block), indices = Load32(block + 4);
  const uint32_t c0 = endpoints & 0xFFFF, c1 = endpoints >> 16;
  uint32_t a[3], b[3], palette[4];
  Rgb565(c0, a);
  Rgb565(c1, b);
  auto pack = [](uint32_t r, uint32_t g, uint32_t bl, uint32_t al) { return r | (g << 8) | (bl << 16) | (al << 24); };
  palette[0] = pack(a[0], a[1], a[2], 255);
  palette[1] = pack(b[0], b[1], b[2], 255);
  if (opaque || c0 > c1) {
    palette[2] = pack((2 * a[0] + b[0] + 1) / 3, (2 * a[1] + b[1] + 1) / 3, (2 * a[2] + b[2] + 1) / 3, 255);
    palette[3] = pack((a[0] + 2 * b[0] + 1) / 3, (a[1] + 2 * b[1] + 1) / 3, (a[2] + 2 * b[2] + 1) / 3, 255);
  } else {
    palette[2] = pack((a[0] + b[0]) / 2, (a[1] + b[1]) / 2, (a[2] + b[2]) / 2, 255);
    palette[3] = 0;
  }
  for (uint32_t i = 0; i < 16; ++i)
    out[i] = palette[(indices >> (2 * i)) & 3];
}

// The 16 values of a BC4 block.
void DecodeAlphaBlock(const uint8_t *block, uint8_t out[16]) {
  const uint32_t a0 = block[0], a1 = block[1];
  uint64_t bits = 0;
  for (uint32_t i = 0; i < 6; ++i)
    bits |= uint64_t(block[2 + i]) << (8 * i);
  for (uint32_t i = 0; i < 16; ++i) {
    const uint32_t index = uint32_t(bits >> (3 * i)) & 7;
    uint32_t v;
    if (index == 0)
      v = a0;
    else if (index == 1)
      v = a1;
    else if (a0 > a1)
      v = ((8 - index) * a0 + (index - 1) * a1 + 3) / 7;
    else if (index == 6)
      v = 0;
    else if (index == 7)
      v = 255;
    else
      v = ((6 - index) * a0 + (index - 1) * a1 + 2) / 5;
    out[i] = uint8_t(v);
  }
}

void DecodeBcRow(TexelConversion conversion, const uint8_t *src, uint8_t *dst, uint32_t count,
                 uint32_t dst_row_pitch) {
  const uint32_t format = BcDecodeFormat(conversion);
  const uint32_t block_bytes = (format == 1 || format == 4) ? 8 : 16;
  const uint32_t texel_bytes = format == 4 ? 1 : format == 5 ? 2 : 4;
  for (uint32_t b = 0; b < count; ++b, src += block_bytes) {
    uint8_t *out = dst + size_t(b) * 4 * texel_bytes;
    if (format == 4 || format == 5) {
      uint8_t r[16], g[16];
      DecodeAlphaBlock(src, r);
      if (format == 5)
        DecodeAlphaBlock(src + 8, g);
      for (uint32_t i = 0; i < 16; ++i) {
        uint8_t *texel = out + size_t(i / 4) * dst_row_pitch + (i % 4) * texel_bytes;
        texel[0] = r[i];
        if (format == 5)
          texel[1] = g[i];
      }
      continue;
    }
    uint32_t color[16];
    DecodeColorBlock(format == 1 ? src : src + 8, format != 1, color);
    uint8_t alpha[16];
    if (format == 3) {
      DecodeAlphaBlock(src, alpha);
    } else if (format == 2) {
      for (uint32_t i = 0; i < 16; ++i)
        alpha[i] = uint8_t(((src[i / 2] >> (4 * (i & 1))) & 15) * 17);
    }
    for (uint32_t i = 0; i < 16; ++i) {
      uint32_t c = color[i];
      if (format != 1)
        c = (c & 0x00FFFFFFu) | (uint32_t(alpha[i]) << 24);
      std::memcpy(out + size_t(i / 4) * dst_row_pitch + (i % 4) * 4, &c, 4);
    }
  }
}

} // namespace

void DecodeBlockRow(TexelConversion conversion, const uint8_t *src, uint8_t *dst, uint32_t count,
                    uint32_t dst_row_pitch) {
  if (BcDecodeFormat(conversion)) {
    DecodeBcRow(conversion, src, dst, count, dst_row_pitch);
    return;
  }
  if (conversion != TexelConversion::CTX1)
    return;
  // CTX1, as the game's own encoder writes it (EncodeBlockCTX1, 0x828D1580):
  // two endpoints A and B of two components, then a 2-bit palette entry per
  // texel, one byte per row, texel x in bits 2x. Entries 0 and 1 are A and B,
  // 2 and 3 its 168:88 and 88:168 blends of them. In memory the block is
  // A.x A.y B.x B.y and rows 1 0 3 2; the fetch's 8in16 swap (applied before
  // this) leaves A.y A.x B.y B.x and rows 0 to 3.
  for (uint32_t b = 0; b < count; ++b, src += 8) {
    const uint8_t a[2] = {src[1], src[0]};
    const uint8_t e[2] = {src[3], src[2]};
    uint8_t palette[4][2];
    for (uint32_t c = 0; c < 2; ++c) {
      palette[0][c] = a[c];
      palette[1][c] = e[c];
      palette[2][c] = uint8_t((168u * a[c] + 88u * e[c] + 128u) >> 8);
      palette[3][c] = uint8_t((88u * a[c] + 168u * e[c] + 128u) >> 8);
    }
    for (uint32_t y = 0; y < 4; ++y) {
      const uint8_t row = src[4 + y];
      uint8_t *out = dst + size_t(y) * dst_row_pitch + size_t(b) * 4 * 2;
      for (uint32_t x = 0; x < 4; ++x) {
        const uint8_t *entry = palette[(row >> (2 * x)) & 3];
        out[x * 2 + 0] = entry[0];
        out[x * 2 + 1] = entry[1];
      }
    }
  }
}

void SwapEndian(u32 endian, const void *src, void *dst, size_t bytes) {
  const auto *s = static_cast<const uint8_t *>(src);
  auto *d = static_cast<uint8_t *>(dst);
  switch (endian & 3) {
  case 1: {  // 8in16
    size_t i = 0;
#if defined(__ARM_NEON) || defined(__aarch64__)
    for (; i + 32 <= bytes; i += 32) {
      const uint8x16_t a = vld1q_u8(s + i), b = vld1q_u8(s + i + 16);
      vst1q_u8(d + i, vrev16q_u8(a));
      vst1q_u8(d + i + 16, vrev16q_u8(b));
    }
    for (; i + 16 <= bytes; i += 16)
      vst1q_u8(d + i, vrev16q_u8(vld1q_u8(s + i)));
#endif
    for (; i + 1 < bytes; i += 2) {
      const uint8_t a = s[i], b = s[i + 1];
      d[i] = b;
      d[i + 1] = a;
    }
    break;
  }
  case 2: {  // 8in32
    size_t i = 0;
#if defined(__ARM_NEON) || defined(__aarch64__)
    for (; i + 32 <= bytes; i += 32) {
      const uint8x16_t a = vld1q_u8(s + i), b = vld1q_u8(s + i + 16);
      vst1q_u8(d + i, vrev32q_u8(a));
      vst1q_u8(d + i + 16, vrev32q_u8(b));
    }
    for (; i + 16 <= bytes; i += 16)
      vst1q_u8(d + i, vrev32q_u8(vld1q_u8(s + i)));
#endif
    for (; i + 3 < bytes; i += 4) {
      uint32_t v;
      std::memcpy(&v, s + i, 4);
      v = __builtin_bswap32(v);
      std::memcpy(d + i, &v, 4);
    }
    break;
  }
  case 3: {  // 16in32
    size_t i = 0;
#if defined(__ARM_NEON) || defined(__aarch64__)
    for (; i + 32 <= bytes; i += 32) {
      const uint16x8_t a = vld1q_u16(reinterpret_cast<const uint16_t *>(s + i));
      const uint16x8_t b = vld1q_u16(reinterpret_cast<const uint16_t *>(s + i + 16));
      vst1q_u16(reinterpret_cast<uint16_t *>(d + i), vrev32q_u16(a));
      vst1q_u16(reinterpret_cast<uint16_t *>(d + i + 16), vrev32q_u16(b));
    }
    for (; i + 16 <= bytes; i += 16)
      vst1q_u16(reinterpret_cast<uint16_t *>(d + i), vrev32q_u16(vld1q_u16(reinterpret_cast<const uint16_t *>(s + i))));
#endif
    for (; i + 3 < bytes; i += 4) {
      uint32_t v;
      std::memcpy(&v, s + i, 4);
      v = (v >> 16) | (v << 16);
      std::memcpy(d + i, &v, 4);
    }
    break;
  }
  default:
    if (d != s)
      std::memmove(d, s, bytes);
    break;
  }
}

} // namespace renut::gpu
