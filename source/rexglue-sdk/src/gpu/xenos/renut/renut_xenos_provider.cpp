#include <array>
#include <android/log.h>
#include <memory>

#include <rex/driver.h>
#include <rex/driver_registration.h>
#include <rex/driver_module.h>
#include <rex/gpu/graphics_driver.h>
#include <rex/gpu/graphics_system.h>

#include "gpu/xenos/xenos_counters.h"
#include "gpu/xenos/xenos_graphics_driver_base.h"
#include "gpu/xenos/renut/renut_xenos_graphics_driver.h"

namespace rex::gpu::renut {
namespace {
std::unique_ptr<IDriver> CreateDriver() { return std::make_unique<RenutXenosGraphicsDriver>(); }
constexpr std::array<InterfaceType, 1> kRequired = {IGraphicsSystem::kInterface};
constexpr std::array<DriverRegistration, 1> kDrivers = {
    DriverRegistration{DriverType::kGraphics, "renut", GraphicsFamily::kXenos, &CreateDriver}};
}  // namespace

class RenutXenosProvider final : public IModule, public IDriverModule {
 public:
  REX_MODULE_SERVES(::rex::IDriverModule)
  std::string_view GetName() const override { return "rexgpu-xenos-renut"; }
  std::span<const InterfaceType> GetRequiredInterfaces() const override { return kRequired; }
  Result<void> Connect(IInterfaceFactory& factory) override {
    __android_log_print(ANDROID_LOG_INFO, "FIFA10-RENUT", "Renut provider connected; registering graphics driver name=renut");
    rex::memory::SetTagName(rex::gpu::kGPU, "GPU");
    rex::gpu::RegisterXenosCounters();
    if (auto* graphics = factory.Get<IGraphicsSystem>())
      XenosGraphicsDriverBase::SetGraphicsSettings(&graphics->GetSettings());
    return {};
  }
  void Disconnect() override { XenosGraphicsDriverBase::SetGraphicsSettings(nullptr); }
  Result<void> Init() override { return {}; }
  void Shutdown() override {}
  IInterface* QueryInterface(std::string_view name, u32 version) override {
    return FindModuleInterface<IDriverModule>(*this, name, version);
  }
  std::span<const DriverRegistration> GetDrivers() const override { return kDrivers; }
};
}  // namespace rex::gpu::renut

REX_DECLARE_MODULE(rex::gpu::renut::RenutXenosProvider)
