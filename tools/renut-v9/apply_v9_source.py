#!/usr/bin/env python3
"""Apply the V9 source fixes to the exact FIFA source snapshot extracted in CI."""
from pathlib import Path
import re
import sys

root=Path(sys.argv[1])
engine=Path(sys.argv[2])
cp=root/'rexglue-sdk/src/gpu/xenos/renut/renut_command_processor.cpp'
hp=cp.with_suffix('.h')
dp=engine/'app/src/renut_engine/gpu/render/draw.cpp'
dh=dp.with_suffix('.h')
s,h,d,dhs=[p.read_text() for p in (cp,hp,dp,dh)]
def rep(s,a,b):
    assert s.count(a)==1,(a[:150],s.count(a))
    return s.replace(a,b,1)
s=re.sub(r'#if defined\(__ANDROID__\)\n  // Recovery guard:.*?\n#endif\n','',s,count=1,flags=re.S)
s=rep(s,'#include "gpu/xenos/renut/renut_command_processor.h"','#include "gpu/xenos/renut/renut_command_processor.h"\n#include "gpu/xenos/renut/fifa_resolve_pixel.h"\n#include <rex/xenos/format.h>')
h=rep(h,'  bool BuildD3DDeviceSnapshot(::renut::gpu::d3d::Device& device, bool require_vertex_shader = true);','''  bool BuildD3DDeviceSnapshot(::renut::gpu::d3d::Device& device,
                             bool require_vertex_shader = true,
                             u32 resolve_min_height = 0);
  std::map<u32, std::pair<u32, u32>> resolved_scanouts_;
  std::array<u32, 6> swap_fetch_words_{};
  bool boot_surface_seeded_ = false;''')
s=rep(s,'bool RenutCommandProcessor::SetupContext() {\n  g_renut_last_successful_rt0_surface_va.store(0, std::memory_order_release);','''bool RenutCommandProcessor::SetupContext() {
  g_renut_guest_swap_presented.store(false, std::memory_order_release);
  g_renut_last_fallback_present_ns.store(0, std::memory_order_relaxed);
  g_renut_last_successful_rt0_surface_va.store(0, std::memory_order_release);
  boot_surface_seeded_ = false;
  if (register_file_) {
    auto& regs = *register_file_;
    if (!regs[xenos::Register::RB_SURFACE_INFO] &&
        !regs[xenos::Register::PA_SC_SCREEN_SCISSOR_BR] &&
        !regs[xenos::Register::PA_SC_WINDOW_SCISSOR_BR]) {
      regs[xenos::Register::RB_SURFACE_INFO] = 1280u;
      regs[xenos::Register::PA_SC_SCREEN_SCISSOR_BR] = 8191u | (8191u << 16);
      boot_surface_seeded_ = true;
      __android_log_print(ANDROID_LOG_INFO, "FIFA10-RENUT", "V9 boot_surface_seed pitch=1280 outer_scissor=8191x8191");
    }
  }''')
s=rep(s,'  rgpu::render_thread::Drain();\n  {','  rgpu::render_thread::Drain();\n  resolved_scanouts_.clear();\n  swap_fetch_words_.fill(0);\n  {')
s=rep(s,'bool RenutCommandProcessor::BuildD3DDeviceSnapshot(rgpu::d3d::Device& device, bool require_vertex_shader) {','''bool RenutCommandProcessor::BuildD3DDeviceSnapshot(rgpu::d3d::Device& device,
                                                    bool require_vertex_shader,
                                                    u32 resolve_min_height) {
  if (!register_file_) return false;''')
s,n=re.subn(r'(values\.(?:BlendRed|BlendGreen|BlendBlue|BlendAlpha|AlphaRef|Vport[XYZ](?:Scale|Offset)) = )(regs\[xenos::Register::\w+\]);',r'\1std::bit_cast<float>(\2);',s)
assert n==11,n
s=rep(s,'    const auto reg = static_cast<xenos::Register>(u32(xenos::Register::RB_COLOR_INFO) + i);','    const auto reg = xenos::reg::RB_COLOR_INFO::kRTRegisterIndices[i];')
s=rep(s,'  if (mode == xenos::EDRAMMode::kColorDepth && !width) {','  if ((mode == xenos::EDRAMMode::kColorDepth || mode == xenos::EDRAMMode::kDepthOnly) && !width) {')
s=rep(s,'  if (mode == xenos::EDRAMMode::kColorDepth && viewport_uninitialized && height <= 1) {\n    height = 720;\n    used_default_extent = true;\n  }','''  if (viewport_height || width != 1280u) boot_surface_seeded_ = false;
  if ((mode == xenos::EDRAMMode::kColorDepth || mode == xenos::EDRAMMode::kDepthOnly) &&
      ((viewport_uninitialized && height <= 1) || (boot_surface_seeded_ && !viewport_height))) {
    height = 720;
    used_default_extent = true;
  }
  if (mode == xenos::EDRAMMode::kCopy && resolve_min_height)
    height = std::max(height, resolve_min_height);
  dst.SurfaceInfo = surface_info_word;
  if (used_default_extent && !u32(dst.ScreenScissorBR))
    dst.ScreenScissorBR = width | (height << 16);''')
s=rep(s,'    const auto fetch = regs.GetTextureFetch(i);\n    const std::array<u32, 6> descriptor = {fetch.dword_0, fetch.dword_1, fetch.dword_2,','''    const auto fetch = regs.GetTextureFetch(i);
    if (fetch.type != xenos::FetchConstantType::kTexture) {
      *reinterpret_cast<be_u32*>(device_bytes + rgpu::d3d::kDeviceOffsetTextures + i * 4) = 0;
      continue;
    }
    const std::array<u32, 6> descriptor = {fetch.dword_0, fetch.dword_1, fetch.dword_2,''')
s=rep(s,'''    } else if (mode == xenos::EDRAMMode::kCopy) {
      // A copy packet switches RB_MODECONTROL away from color/depth, but its
      // source is the render target created by the preceding draw. Keep that
      // D3D9 binding alive for ReadRenderTargetLocked instead of clearing it.
      const auto previous = surface_records_.find(i);
      if (previous != surface_records_.end() &&
          rgpu::GuestPtr<BridgeSurfaceRecord>(previous->second)) {
        va = previous->second;
      }
    }''','''    } else if (mode == xenos::EDRAMMode::kCopy &&
               i == regs.Get<xenos::reg::RB_COPY_CONTROL>().copy_src_select) {
      const auto previous = surface_records_.find(i);
      if (previous != surface_records_.end()) {
        const auto* r = rgpu::GuestPtr<BridgeSurfaceRecord>(previous->second);
        if (r && ((u32(r->x360.word[0]) ^ surface_info_word) & 0x33FFFu) == 0 &&
            ((u32(r->x360.word[1]) ^ color_info) & 0x000F07FFu) == 0 &&
            rgpu::d3d::SurfaceHeight(u32(r->x360.word[3])) >= resolve_min_height)
          va = previous->second;
      }
      if (!va) va = bind_surface(i, color_info, 0);
    }''')
s=rep(s,'''  const u32 depth_va = mode == xenos::EDRAMMode::kColorDepth && depth_bound
      ? bind_surface(4, depth_info, depth_format) : 0;''','''  const bool copy_clear_depth = mode == xenos::EDRAMMode::kCopy &&
      regs.Get<xenos::reg::RB_COPY_CONTROL>().depth_clear_enable;
  u32 depth_va = 0;
  if ((mode == xenos::EDRAMMode::kColorDepth && depth_bound) || mode == xenos::EDRAMMode::kDepthOnly || copy_clear_depth) {
    const auto previous = surface_records_.find(4);
    if (copy_clear_depth && previous != surface_records_.end()) {
      const auto* r = rgpu::GuestPtr<BridgeSurfaceRecord>(previous->second);
      if (r && ((u32(r->x360.word[0]) ^ surface_info_word) & 0x33FFFu) == 0 &&
          ((u32(r->x360.word[1]) ^ depth_info) & 0x000107FFu) == 0 &&
          u32(r->x360.word[4]) == depth_format &&
          rgpu::d3d::SurfaceHeight(u32(r->x360.word[3])) >= resolve_min_height)
        depth_va = previous->second;
    }
    if (!depth_va) depth_va = bind_surface(4, depth_info, depth_format);
  }''')
s=rep(s,'  const u32 ps_va = find_shader_va(active_pixel_shader_);','  const u32 ps_va = mode == xenos::EDRAMMode::kDepthOnly ? 0 : find_shader_va(active_pixel_shader_);')
s=rep(s,'''  const u32 color0_va = u32(*reinterpret_cast<const be_u32*>(
      reinterpret_cast<const u8*>(&d3d_device) + rgpu::d3d::kDeviceOffsetRenderTargets));
  rgpu::render_thread::Queue([snapshot = d3d_device, call, draw_number, vs_va, ps_va, color0_va] {
    const bool drawn = rgpu::DrawStateLocked(reinterpret_cast<const u8*>(&snapshot), call, nullptr);''','''  auto* rt0 = reinterpret_cast<be_u32*>(reinterpret_cast<u8*>(&d3d_device) + rgpu::d3d::kDeviceOffsetRenderTargets);
  u32 color0_va = u32(*rt0);
  const auto draw_mode = register_file_->Get<xenos::reg::RB_MODECONTROL>().edram_mode;
  if (!color0_va && prim_type == xenos::PrimitiveType::kRectangleList &&
      draw_mode == xenos::EDRAMMode::kColorDepth && (u32(d3d_device.m_ValuesPacket.ColorMask) & 0xFu)) {
    u32 previous = 0;
    const auto it = surface_records_.find(0);
    if (it != surface_records_.end()) previous = it->second;
    if (!previous) previous = g_renut_last_successful_rt0_surface_va.load(std::memory_order_acquire);
    const auto* r = previous ? rgpu::GuestPtr<BridgeSurfaceRecord>(previous) : nullptr;
    const u32 pitch_word = u32(d3d_device.m_DestinationPacket.SurfaceInfo);
    const u32 color_word = u32(d3d_device.m_DestinationPacket.Color0Info);
    if (r && ((u32(r->x360.word[0]) ^ pitch_word) & 0x33FFFu) == 0 &&
        ((u32(r->x360.word[1]) ^ color_word) & 0x000F07FFu) == 0) {
      color0_va = previous;
      *rt0 = previous;
      static std::atomic_flag reported = ATOMIC_FLAG_INIT;
      if (!reported.test_and_set()) __android_log_print(ANDROID_LOG_INFO, "FIFA10-RENUT", "V9 rectlist_rt0_reused va=%08X", previous);
    }
  }
  static std::atomic_flag first_guest_index = ATOMIC_FLAG_INIT;
  if (call.indexed && !first_guest_index.test_and_set())
    __android_log_print(ANDROID_LOG_INFO, "FIFA10-RENUT", "V9 FIRST_GUEST_INDEXED seq=%u count=%u rt0=%08X", draw_number, call.count, color0_va);
  rgpu::render_thread::Queue([snapshot = d3d_device, call, draw_number, vs_va, ps_va, color0_va, draw_mode] {
    const bool drawn = rgpu::DrawStateLocked(reinterpret_cast<const u8*>(&snapshot), call, nullptr);
    if (!drawn && !color0_va && call.primitive == 8 && draw_number % 120 == 0)
      __android_log_print(ANDROID_LOG_WARN, "FIFA10-RENUT", "V9 rectlist_no_rt0 mode=%u depth=%08X mask=%08X", static_cast<unsigned>(draw_mode),
          u32(*reinterpret_cast<const be_u32*>(reinterpret_cast<const u8*>(&snapshot) + rgpu::d3d::kDeviceOffsetDepthStencil)), u32(snapshot.m_ValuesPacket.ColorMask));''')
s=rep(s,'  if (request.IsCopyingDepth() || request.IsClearingColor() || request.IsClearingDepth() ||\n      !copy_command_supported','  if (request.IsCopyingDepth() || !copy_command_supported')
s=rep(s,'  if (!BuildD3DDeviceSnapshot(d3d_device, false)) {','  if (!BuildD3DDeviceSnapshot(d3d_device, false, source_y + copy_height)) {')
s=rep(s,'''      u32 pixel = source_row[x];
      if (request.copy_dest_info.copy_dest_swap) {
        pixel = (pixel & 0xFF00FF00u) | ((pixel & 0x000000FFu) << 16) |
                ((pixel & 0x00FF0000u) >> 16);
      }
      if (request.copy_dest_info.copy_dest_endian == xenos::Endian128::k8in32) {
        pixel = __builtin_bswap32(pixel);
      }''','''      const u32 pixel = fifa_resolve::Pack8888(source_row[x],
          request.copy_dest_info.copy_dest_swap != 0,
          request.copy_dest_info.copy_dest_endian == xenos::Endian128::k8in32);''')
s=rep(s,'''    rgpu::ReleaseHostTexturesInMemoryLocked(physical_start, request.copy_dest_extent_length);
  }
  if (!copy_bridge_logged_)''','''    rgpu::ReleaseHostTexturesInMemoryLocked(physical_start, request.copy_dest_extent_length);
    const rgpu::ClearRect rect{static_cast<i32>(source_x), static_cast<i32>(source_y),
        static_cast<i32>(source_x + copy_width), static_cast<i32>(source_y + copy_height)};
    const auto* device_bytes = reinterpret_cast<const u8*>(&d3d_device);
    const auto surface_va = [&](u32 offset) { return u32(*reinterpret_cast<const be_u32*>(device_bytes + offset)); };
    const auto clear = fifa_resolve::DecodeColor(request.rb_color_clear);
    const float color[4] = {clear[0], clear[1], clear[2], clear[3]};
    const u32 depth_word = request.rb_depth_clear;
    const u32 depth24 = (depth_word >> 8) & 0xFFFFFFu;
    const auto depth_format = static_cast<xenos::DepthRenderTargetFormat>(request.depth_edram_info.format);
    const float z = depth_format == xenos::DepthRenderTargetFormat::kD24FS8
        ? xenos::Float20e4To32(depth24) * 0.5f : xenos::UNorm24To32(depth24);
    if (request.IsClearingColor() && !rgpu::ClearResolveSurfaceLocked(
          surface_va(rgpu::d3d::kDeviceOffsetRenderTargets + 4 * source_slot), false, rect, color, z, depth_word & 255u)) {
      __android_log_print(ANDROID_LOG_ERROR, "FIFA10-RENUT", "V9 resolve_color_clear_failed seq=%u", resolve_seq);
      return false;
    }
    if (request.IsClearingDepth() && !rgpu::ClearResolveSurfaceLocked(
          surface_va(rgpu::d3d::kDeviceOffsetDepthStencil), true, rect, color, z, depth_word & 255u)) {
      __android_log_print(ANDROID_LOG_ERROR, "FIFA10-RENUT", "V9 resolve_depth_clear_failed seq=%u", resolve_seq);
      return false;
    }
    const u32 base = request.copy_dest_base & kPhysicalAddressMask;
    resolved_scanouts_.erase(u32((*register_file_)[xenos::Register::RB_COPY_DEST_BASE]) & kPhysicalAddressMask);
    if (source_x == 0 && source_y == 0 && dest_x == 0 && dest_y == 0 &&
        base == (u32((*register_file_)[xenos::Register::RB_COPY_DEST_BASE]) & kPhysicalAddressMask) &&
        copy_width == dest_pitch.copy_dest_pitch && copy_height <= dest_pitch.copy_dest_height) {
      if (resolved_scanouts_.size() >= 64 && !resolved_scanouts_.count(base)) resolved_scanouts_.clear();
      resolved_scanouts_[base] = {copy_width, copy_height};
    }
  }
  if (resolve_seq <= 8 || resolve_seq % 120 == 0)
    __android_log_print(ANDROID_LOG_INFO, "FIFA10-RENUT", "V9 resolve_ok seq=%u color_clear=%d depth_clear=%d dst=%08X", resolve_seq, request.IsClearingColor(), request.IsClearingDepth(), physical_start);
  if (!copy_bridge_logged_)''')
start=s.index('      if (host_ready) {\n        // XE_SWAP\'s fetch slot')
end=s.index('      if (host_ready && rt0_surface_va) {',start)
s=s[:start]+'''      rgpu::TextureFetch fetch{};
      for (u32 i = 0; i < 6; ++i) fetch.dword[i] = fetch_words[i];
      const u32 phys = (fetch.BasePage() << 12) & kPhysicalAddressMask;
      const auto resolved = resolved_scanouts_.find(phys);
      u32 fw = 0, fh = 0, fd = 0;
      if (fetch.IsTexture()) fetch.Size(fw, fh, fd);
      if (host_ready && resolved != resolved_scanouts_.end() && fetch.IsTexture() &&
          fetch.Dimension() == rgpu::TextureDimension::Tex2D && !fetch.Stacked() && fd == 1 &&
          static_cast<u32>(fetch.Format()) == 6 && fetch.Tiled() && fetch.BasePage() &&
          fw == active_width && fh == active_height &&
          resolved->second.first >= fw && resolved->second.second >= fh) {
        if (!swap_texture_record_va_) {
          auto* record = rgpu::CreateRecord<BridgeTextureRecord>(rgpu::RecordKind::Texture);
          if (record) {
            record->x360.resource.Common = rgpu::kCommonD3DCreated | u32(rgpu::d3d::ResourceType::Texture);
            record->x360.resource.ReferenceCount = 1;
            swap_texture_record_va_ = record->self_va;
          }
        }
        auto* record = swap_texture_record_va_ ? rgpu::GuestPtr<BridgeTextureRecord>(swap_texture_record_va_) : nullptr;
        if (record) {
          if (swap_fetch_words_ != fetch_words) {
            rgpu::ReleaseHostTextureLocked(swap_texture_record_va_);
            swap_fetch_words_ = fetch_words;
          }
          for (u32 i = 0; i < 6; ++i) record->x360.Format.dword[i] = fetch_words[i];
          const auto binding = rgpu::BindTextureLocked(swap_texture_record_va_, fetch);
          rgpu::FlushTextureFillsLocked();
          image = rgpu::FrontBufferImageLocked(swap_texture_record_va_);
          if (image.texture && binding.slot != rgpu::kInvalidDescriptor) {
            image.descriptor = binding.slot;
            if (swap_number <= 8 || swap_number % 120 == 0)
              __android_log_print(ANDROID_LOG_INFO, "FIFA10-RENUT", "V9 XE_SWAP_RESOLVED seq=%u phys=%08X size=%ux%u", swap_number, phys, fw, fh);
            g_renut_guest_swap_presented.store(true, std::memory_order_release);
          } else image = rgpu::PresentImage{};
        }
      }
'''+s[end:]
s=rep(s,'      if (host_ready && rt0_surface_va) {','      if (host_ready && !image.texture && rt0_surface_va) {')
s=rep(s,'    if (image.texture) {\n      g_renut_guest_swap_presented.store(true, std::memory_order_release);\n    }\n','')
s=rep(s,'    rgpu::render_thread::QueueUnlocked([color0_va] {\n      rgpu::PresentImage image{};','    rgpu::render_thread::QueueUnlocked([color0_va] {\n      if (g_renut_guest_swap_presented.load(std::memory_order_acquire)) return;\n      rgpu::PresentImage image{};')
s=s.replace('RT0 fallback presentation active (no XE_SWAP received)','RT0 fallback presentation active (no resolved XE_SWAP image yet)')
d=rep(d,'''  swordman::gpu_markers::After(cmd, marker);
  if (export_count) {''','''  swordman::gpu_markers::After(cmd, marker);
  #if defined(FIFA10_RENUT)
  static bool first_indexed = false, first_textured = false;
  if (call.indexed && geometry.indexed && !first_indexed) {
    first_indexed = true;
    RGPU_INFO("V9 FIRST_INDEXED_DRAW count={} indices={} VS={:016X} PS={:016X}", call.count, geometry.index_count, vs->hash, ps ? ps->hash : 0);
  }
  if (!first_textured && texture_mask) {
    for (u32 r = 0; r < d3d::kTextureFetchSlots; ++r) {
      if (!(texture_mask & (1u << r))) continue;
      const u32 va = device.U32(d3d::kDeviceOffsetTextures + r * 4);
      const HostTexture* tex = va ? FindHostTextureLocked(va) : nullptr;
      if (tex && tex->texture) {
        first_textured = true;
        RGPU_INFO("V9 FIRST_TEXTURED_DRAW slot={} va={:08X} size={}x{} mask={:08X} VS={:016X} PS={:016X}", r, va, tex->width, tex->height, texture_mask, vs->hash, ps ? ps->hash : 0);
        break;
      }
    }
  }
  #endif
  if (export_count) {''')
a=d.index('void ClearTargets(const Targets &t,')
b=d.index('// Depth resolve (shaders/host/depth_resolve.hlsli)',a)
c=d[a:b].replace('void ClearTargets(', 'bool ClearTargets(',1).replace('    return;','    return false;')
c=rep(c,'  swordman::gpu_markers::After(cmd, clear_marker);\n}', '  swordman::gpu_markers::After(cmd, clear_marker);\n  return true;\n}')
d=d[:a]+c+d[b:]
idx=d.index('void ClearStateLocked(const u8 *device_state,')
d=d[:idx]+'''bool ClearResolveSurfaceLocked(u32 va, bool depth_target, const ClearRect &r,
                               const float color[4], float depth, u32 stencil) {
  if (!va || !Video::EnsureCommandListLocked()) return false;
  auto &s = State();
  SyncBound(s);
  HostSurface *surface = GetHostSurfaceLocked(va);
  if (!surface || !surface->texture || surface->depth != depth_target ||
      r.x1 < 0 || r.y1 < 0 || r.x2 <= r.x1 || r.y2 <= r.y1 ||
      u32(r.x2) > surface->width || u32(r.y2) > surface->height) return false;
  Targets t;
  t.width = surface->width;
  t.height = surface->height;
  t.scale = surface->scale;
  if (depth_target) t.depth = surface;
  else t.colors[t.color_count++] = surface;
  const plume::RenderRect rect(r.x1, r.y1, r.x2, r.y2);
  return ClearTargets(t, depth_target ? 0x30u : 1u, rect, color, depth, stencil);
}

'''+d[idx:]
dhs=rep(dhs,'// D3DDevice_Resolve. flags & 7: source (0-3 render target, 4 depth);','''// Resolve-side clear; caller holds State().mutex.
bool ClearResolveSurfaceLocked(u32 va, bool depth_target, const ClearRect &rect,
                               const float color[4], float depth, u32 stencil);

// D3DDevice_Resolve. flags & 7: source (0-3 render target, 4 depth);''')
for p,t in ((cp,s),(hp,h),(dp,d),(dh,dhs)):
    p.write_text(t)
(cp.parent/'fifa_resolve_pixel.h').write_text('''#pragma once
#include <array>
#include <cstdint>
namespace fifa_resolve {
constexpr std::uint32_t Pack8888(std::uint32_t argb_bytes, bool swap_rb, bool endian8in32) {
  std::uint32_t v = (argb_bytes >> 8) | (argb_bytes << 24);
  if (swap_rb) v = (v & 0xff00ff00u) | ((v & 255u) << 16) | ((v >> 16) & 255u);
  if (endian8in32) v = ((v & 255u) << 24) | ((v & 0xff00u) << 8) | ((v >> 8) & 0xff00u) | (v >> 24);
  return v;
}
constexpr std::array<float, 4> DecodeColor(std::uint32_t v) {
  return {float(v & 255u) / 255.f, float((v >> 8) & 255u) / 255.f,
          float((v >> 16) & 255u) / 255.f, float(v >> 24) / 255.f};
}
}
''')
print("Applied V9 source-level resolve, clear, scanout and draw diagnostics.")
