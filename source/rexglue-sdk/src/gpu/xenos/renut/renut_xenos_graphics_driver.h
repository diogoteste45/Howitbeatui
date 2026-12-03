#pragma once

#include "gpu/xenos/xenos_graphics_driver_base.h"

namespace rex::gpu::renut {

class RenutCommandProcessor;

class RenutXenosGraphicsDriver final : public XenosGraphicsDriverBase {
 public:
  RenutXenosGraphicsDriver();
  std::string_view GetName() const override { return "renut"; }
  ~RenutXenosGraphicsDriver() override;

  Result<void> SetSurface(const NativeWindow& window) override;
  void ResizeSurface(u32 width, u32 height) override;
  bool BeginPresent() override { return false; }
  void EndPresent() override {}
  void RenderOverlays(ImDrawData&) override {}

 protected:
  void CreateProvider(bool with_presentation) override;
  std::unique_ptr<CommandProcessor> CreateCommandProcessor() override;
};

}  // namespace rex::gpu::renut
