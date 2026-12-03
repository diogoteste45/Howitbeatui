#include "gpu/xenos/renut/renut_xenos_graphics_driver.h"

#include "gpu/xenos/renut/renut_command_processor.h"
#include "renut_engine/gpu/backend/video.h"
#include <rex/logging.h>
#include <android/log.h>

bool FifaRenutPrepareDevice();

namespace rex::gpu::renut {

RenutXenosGraphicsDriver::RenutXenosGraphicsDriver() = default;
RenutXenosGraphicsDriver::~RenutXenosGraphicsDriver() = default;

Result<void> RenutXenosGraphicsDriver::SetSurface(const NativeWindow& window) {
  __android_log_print(ANDROID_LOG_INFO, "FIFA10-RENUT", "SetSurface entered type=%u window=%p",
                      static_cast<unsigned>(window.type), window.window);
  // Renut owns the Android swapchain and presents the Xenos fetch-slot-0
  // texture directly through Plume. Do not construct ReXGlue's Vulkan
  // XenosPresentation as that would create a second swapchain for the same
  // ANativeWindow.
  if (!FifaRenutPrepareDevice()) {
    __android_log_print(ANDROID_LOG_ERROR, "FIFA10-RENUT", "SetSurface: host device initialization FAILED");
    REXLOG_ERROR("FIFA10 Renut: failed to initialize Vulkan host device; refusing an unusable graphics driver");
    return Err(ErrorCategory::kRuntime, "FIFA10 Renut Vulkan host device initialization failed");
  }
  __android_log_print(ANDROID_LOG_INFO, "FIFA10-RENUT", "SetSurface completed; host device ready");
  return Ok();
}

void RenutXenosGraphicsDriver::ResizeSurface(u32, u32) {
  ::renut::gpu::Video::RequestResize();
}

void RenutXenosGraphicsDriver::CreateProvider(bool) {}

std::unique_ptr<CommandProcessor> RenutXenosGraphicsDriver::CreateCommandProcessor() {
  return std::make_unique<RenutCommandProcessor>(this, title_info_, *physical_memory_,
                                                  *write_watch_, *guest_interrupts_);
}

}  // namespace rex::gpu::renut
