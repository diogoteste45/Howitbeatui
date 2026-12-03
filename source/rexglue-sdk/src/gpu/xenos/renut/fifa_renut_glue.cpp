#include <cstdlib>
#include <dlfcn.h>
#include <string>
#include <android/log.h>

#include <adrenotools/driver.h>
#include <rex/cvar.h>
#include <rex/logging.h>

#include "renut_engine/gpu/backend/video.h"

REXCVAR_DECLARE(std::string, swordman_renut_compact_sets);
REXCVAR_DEFINE_BOOL(swordman_renut_clear_fold, true, "FIFA10/Renut",
                    "Fold a full-target clear into the Vulkan render-pass load operation")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);


// Standalone FIFA defaults for Zandatsu's optional scan-out filters.
REXCVAR_DEFINE_STRING(present_effect, "bilinear", "FIFA10 Renut", "Scan-out filter");
REXCVAR_DEFINE_DOUBLE(present_fsr_sharpness_reduction, 0.0, "FIFA10 Renut", "FSR sharpness");
REXCVAR_DEFINE_DOUBLE(present_cas_additional_sharpness, 0.0, "FIFA10 Renut", "CAS sharpness");

namespace plume {
void SetAndroidClearFold(bool enabled);
}

namespace {
void* OpenFifaVulkanDriver() {
  const char* driver_dir = std::getenv("REX_VULKAN_DRIVER_DIR");
  const char* driver_name = std::getenv("REX_VULKAN_DRIVER_NAME");
  const char* hook_dir = std::getenv("REX_NATIVE_LIB_DIR");
  if (!driver_dir || !*driver_dir || !driver_name || !*driver_name || !hook_dir || !*hook_dir) {
    REXLOG_INFO("FIFA10 Renut: using system Vulkan driver");
    return nullptr;
  }
  std::string dir(driver_dir), hooks(hook_dir);
  if (dir.back() != '/') dir += '/';
  if (hooks.back() != '/') hooks += '/';
  void* handle = adrenotools_open_libvulkan(RTLD_NOW, ADRENOTOOLS_DRIVER_CUSTOM, nullptr,
                                           hooks.c_str(), dir.c_str(), driver_name, nullptr, nullptr);
  if (handle) {
    REXLOG_INFO("FIFA10 Renut: loaded Vulkan driver {}{}", dir, driver_name);
  } else {
    const char* error = dlerror();
    REXLOG_ERROR("FIFA10 Renut: custom Vulkan driver {}{} failed ({}); using system driver",
                 dir, driver_name, error ? error : "no detail");
  }
  return handle;
}
}  // namespace

extern "C" void* plume_android_vulkan_library() {
  static void* const handle = OpenFifaVulkanDriver();
  return handle;
}

bool FifaRenutPrepareDevice() {
  __android_log_print(ANDROID_LOG_INFO, "FIFA10-RENUT", "CreateHostDevice begin");
  // Qualcomm Adreno 7xx Gen 3 / 8xx drivers can expose fewer than eight sets.
  // The compact layout is valid on both Adreno and Mali and avoids a late pipeline failure.
  REXCVAR_SET(swordman_renut_compact_sets, std::string("on"));
  plume::SetAndroidClearFold(REXCVAR_GET(swordman_renut_clear_fold));
  const bool ready = renut::gpu::Video::CreateHostDevice();
  __android_log_print(ready ? ANDROID_LOG_INFO : ANDROID_LOG_ERROR, "FIFA10-RENUT",
                      "CreateHostDevice result=%d", ready ? 1 : 0);
  if (!ready) REXLOG_ERROR("FIFA10 Renut: Vulkan host device creation failed");
  return ready;
}
