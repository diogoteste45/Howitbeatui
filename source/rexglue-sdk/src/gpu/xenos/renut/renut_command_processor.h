#pragma once

#include <array>
#include <atomic>
#include <map>
#include <memory>
#include <utility>

#include "gpu/xenos/command_processor.h"

namespace renut::gpu { struct ShaderRecord; namespace d3d { struct Device; } }

namespace rex::gpu::renut {

class RenutCommandProcessor final : public CommandProcessor {
 public:
  RenutCommandProcessor(XenosGraphicsDriverBase* graphics_system, const TitleInfo& title_info,
                        IPhysicalMemory& physical_memory, IPhysicalWriteWatch& write_watch,
                        IGuestInterrupts& guest_interrupts);
  ~RenutCommandProcessor() override;

 protected:
  bool SetupContext() override;
  void ShutdownContext() override;
  Shader* LoadShader(xenos::ShaderType shader_type, u32 guest_address,
                     const u32* host_address, u32 dword_count) override;
  void IssueSwap(u32 frontbuffer_ptr, u32 width, u32 height) override;
  bool IssueDraw(xenos::PrimitiveType prim_type, u32 index_count,
                 IndexBuffer* index_buffer_info, bool major_mode_explicit) override;
  bool IssueCopy() override;

 private:
  using ShaderKey = std::pair<u64, bool>;  // raw microcode hash, pixel stage
  std::map<ShaderKey, std::unique_ptr<Shader>> shaders_;
  std::map<ShaderKey, ::renut::gpu::ShaderRecord*> shader_records_;
  bool draw_bridge_logged_ = false;
  bool copy_bridge_logged_ = false;
  bool d3d_state_logged_ = false;
  bool d3d_draw_submitted_logged_ = false;
  bool BuildD3DDeviceSnapshot(::renut::gpu::d3d::Device& device, bool require_vertex_shader = true);
  bool IssueCopyOnRenderThread();
  std::map<u32, u32> surface_records_;  // current slot -> immutable guest D3D surface record
  std::map<std::array<u32, 6>, u32> surface_record_cache_;  // immutable descriptor -> record VA
  std::map<u32, u32> texture_records_;  // current Xenos fetch slot -> immutable D3D texture record
  std::map<std::array<u32, 6>, u32> texture_record_cache_;  // immutable fetch descriptor -> record VA
  std::map<std::array<u32, 4>, u32> index_buffer_records_;  // immutable index descriptor -> record VA
  u32 index_buffer_record_va_ = 0;  // most recently bound index record
  // Dedicated scan-out texture record; accessed only on Renut render thread.
  u32 swap_texture_record_va_ = 0;
};

}  // namespace rex::gpu::renut
