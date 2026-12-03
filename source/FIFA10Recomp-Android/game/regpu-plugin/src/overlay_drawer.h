#pragma once
// ReXApp's ImGui overlays (the PC SETTINGS screen, notifications) on ReGPU: an ImmediateDrawer on
// ReGPU's D3D12 device, drawn into ReGPU's back buffer from Host::drawOverlay.
#include <cstdint>
#include <memory>

#include <rex/ui/immediate_drawer.h>
#include <rex/ui/presenter.h>

struct ID3D12GraphicsCommandList;

namespace fifa10 {

// What Host::drawOverlay hands over: the frame's command list and back buffer.
class OverlayDrawContext final : public rex::ui::UIDrawContext {
 public:
  OverlayDrawContext(ID3D12GraphicsCommandList* list, uint64_t rtv, uint32_t width, uint32_t height)
      : rex::ui::UIDrawContext(width, height), list_(list), rtv_(rtv) {}
  ID3D12GraphicsCommandList* list() const { return list_; }
  uint64_t rtv() const { return rtv_; }

 private:
  ID3D12GraphicsCommandList* list_;
  uint64_t rtv_;
};

std::unique_ptr<rex::ui::ImmediateDrawer> CreateOverlayDrawer();

// Host::drawOverlay: draws the app's ImGui overlays, if any are open, on the plugin's own command
// list, executed on ReGPU's queue right before Present.
void DrawOverlay(void* queue, void* back_buffer, uint64_t rtv, uint32_t width, uint32_t height);

}  // namespace fifa10
