// Minimal platform/game compatibility for running the generic Renut D3D renderer
// inside FIFA10. These are deliberately limited to optional Zandatsu/SA2/Banjo
// enhancements; no Xenos draw or resource operation is implemented here.
#include <atomic>
#include <cstdint>
#include <string>

#include <rex/logging.h>

namespace {
std::atomic<bool> g_gpu_lost{false};
}

namespace sa2::enh {
bool CpuMaster() { return false; }
bool NonCpuMaster() { return false; }
}
namespace sa2::render {
bool Docked() { return false; }
int32_t RenderHeightOf(bool) { return 720; }
void OnPresented(uint64_t) {}
}
extern "C" const bool g_banjo_store_cards = false;
std::atomic<uint64_t> g_sa2_game_frames{0};

// Plume's Android fork exposes Zandatsu's optional device-loss gate. FIFA10
// does not ship that app-level watchdog, so report loss and leave queue policy
// to Vulkan/ReXGlue rather than importing unrelated app state.
extern "C" void zandatsu_gpu_gate() {}
extern "C" void zandatsu_gpu_lost(const char* call) {
  g_gpu_lost.store(true, std::memory_order_release);
  REXLOG_ERROR("FIFA10 Renut: Vulkan device lost in {}", call ? call : "unknown call");
}

namespace plume { struct RenderCommandList; }
namespace swordman::gpu_markers {
struct Info;
bool On() { return false; }
uint32_t Before(plume::RenderCommandList*, const Info&) { return 0; }
void After(plume::RenderCommandList*, uint32_t) {}
void OnDeviceLost() { REXLOG_ERROR("FIFA10 Renut: Vulkan device lost (GPU marker diagnostics disabled)"); }
void DumpRingOnHang() {}
}
namespace swordman::frame_dump {
bool On() { return false; }
bool Active(uint64_t) { return false; }
void Line(const std::string&) {}
}
