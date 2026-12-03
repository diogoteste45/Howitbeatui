#include <rex/platform.h>
#include <rex/platform/dynlib.h>

static_assert(REX_PLATFORM_LINUX || REX_PLATFORM_MAC, "This file is POSIX-only");

#include <dlfcn.h>

#if REX_PLATFORM_ANDROID && defined(REX_ANDROID_ADRENOTOOLS)
#include <adrenotools/driver.h>
#include <vulkan/vulkan.h>
#include <android/log.h>
#include <cstdlib>
#endif

#include <string>

#if REX_PLATFORM_ANDROID && defined(REX_ANDROID_ADRENOTOOLS)
namespace {
bool ProbeVulkanDevice(void* handle, std::string* failure) {
  const auto fail = [failure](const std::string& message) {
    if (failure) *failure = message;
    return false;
  };
  if (!handle) return fail("adrenotools_open_libvulkan returned null");
  auto get_proc = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(handle, "vkGetInstanceProcAddr"));
  if (!get_proc) return fail("vkGetInstanceProcAddr export missing");
  auto create_instance = reinterpret_cast<PFN_vkCreateInstance>(get_proc(VK_NULL_HANDLE, "vkCreateInstance"));
  if (!create_instance) return fail("vkCreateInstance entry point missing");
  VkApplicationInfo app_info{};
  app_info.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
  app_info.pApplicationName = "FIFA10 Recomp GPU Capability Probe";
  app_info.applicationVersion = 1;
  app_info.pEngineName = "ReXGlue";
  app_info.engineVersion = 1;
  app_info.apiVersion = VK_API_VERSION_1_0;
  VkInstanceCreateInfo create_info{};
  create_info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
  create_info.pApplicationInfo = &app_info;
  VkInstance instance = VK_NULL_HANDLE;
  const VkResult create_result = create_instance(&create_info, nullptr, &instance);
  if (create_result != VK_SUCCESS || instance == VK_NULL_HANDLE)
    return fail("vkCreateInstance failed VkResult=" + std::to_string(static_cast<int>(create_result)));
  auto enumerate = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(get_proc(instance, "vkEnumeratePhysicalDevices"));
  auto destroy_instance = reinterpret_cast<PFN_vkDestroyInstance>(get_proc(instance, "vkDestroyInstance"));
  auto get_properties = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(get_proc(instance, "vkGetPhysicalDeviceProperties"));
  uint32_t device_count = 0;
  const VkResult count_result = enumerate ? enumerate(instance, &device_count, nullptr) : VK_ERROR_INITIALIZATION_FAILED;
  if (count_result != VK_SUCCESS || device_count == 0) {
    if (destroy_instance) destroy_instance(instance, nullptr);
    return fail("vkEnumeratePhysicalDevices failed VkResult=" + std::to_string(static_cast<int>(count_result)) +
                " count=" + std::to_string(device_count));
  }
  VkPhysicalDevice physical_device = VK_NULL_HANDLE;
  device_count = 1;
  const VkResult device_result = enumerate(instance, &device_count, &physical_device);
  if (device_result != VK_SUCCESS || device_count == 0 || physical_device == VK_NULL_HANDLE) {
    if (destroy_instance) destroy_instance(instance, nullptr);
    return fail("physical-device enumeration failed VkResult=" + std::to_string(static_cast<int>(device_result)));
  }
  if (get_properties) {
    VkPhysicalDeviceProperties properties{};
    get_properties(physical_device, &properties);
    __android_log_print(ANDROID_LOG_INFO, "FIFA10-GPU",
                        "Vulkan GPU=%s vendor=0x%04x device=0x%04x type=%u driver=0x%08x api=%u.%u.%u maxImage2D=%u",
                        properties.deviceName, properties.vendorID, properties.deviceID,
                        static_cast<unsigned>(properties.deviceType), properties.driverVersion,
                        VK_VERSION_MAJOR(properties.apiVersion), VK_VERSION_MINOR(properties.apiVersion),
                        VK_VERSION_PATCH(properties.apiVersion), properties.limits.maxImageDimension2D);
  }
  if (destroy_instance) destroy_instance(instance, nullptr);
  return true;
}
}  // namespace
#endif


namespace rex::platform {

DynamicLibrary::~DynamicLibrary() {
  Close();
}

DynamicLibrary::DynamicLibrary(DynamicLibrary&& other) noexcept
    : handle_(other.handle_), last_error_(std::move(other.last_error_)) {
  other.handle_ = nullptr;
}

DynamicLibrary& DynamicLibrary::operator=(DynamicLibrary&& other) noexcept {
  if (this != &other) {
    Close();
    handle_ = other.handle_;
    last_error_ = std::move(other.last_error_);
    other.handle_ = nullptr;
  }
  return *this;
}

bool DynamicLibrary::Load(const std::filesystem::path& path, SymbolResolution mode) {
  Close();
  int flags = (mode == SymbolResolution::kImmediate) ? RTLD_NOW : RTLD_LAZY;
#if REX_PLATFORM_ANDROID && defined(REX_ANDROID_ADRENOTOOLS)
  // Intercept only the Xenos Vulkan loader. Driver and hook files remain in
  // app-private/native-library storage, never on shared external storage.
  if (path.filename() == "libvulkan.so") {
    const char* driver_dir = std::getenv("FIFA_ADRENO_DRIVER_DIR");
    const char* driver_lib = std::getenv("FIFA_ADRENO_DRIVER_LIB");
    const char* hook_dir = std::getenv("FIFA_ADRENO_HOOK_DIR");
    if (driver_dir && driver_dir[0] && driver_lib && driver_lib[0] && hook_dir && hook_dir[0]) {
      const char* tmp_dir = std::getenv("FIFA_ADRENO_TMP_DIR");
      const char* redirect_dir = std::getenv("FIFA_ADRENO_REDIRECT_DIR");
      int adreno_flags = ADRENOTOOLS_DRIVER_CUSTOM;
      if (redirect_dir && redirect_dir[0]) adreno_flags |= ADRENOTOOLS_DRIVER_FILE_REDIRECT;
      handle_ = adrenotools_open_libvulkan(flags, adreno_flags,
          (tmp_dir && tmp_dir[0]) ? tmp_dir : nullptr, hook_dir,
          driver_dir, driver_lib,
          (redirect_dir && redirect_dir[0]) ? redirect_dir : nullptr, nullptr);
      std::string probe_failure;
      if (handle_ && ProbeVulkanDevice(handle_, &probe_failure)) {
        __android_log_print(ANDROID_LOG_INFO, "FIFA10-AdrenoTools",
                            "Custom Vulkan driver passed probe: %s (%s)", driver_lib, driver_dir);
        last_error_.clear();
        return true;
      }
      if (handle_) {
        dlclose(handle_);
        handle_ = nullptr;
      }
      if (probe_failure.empty()) {
        const char* loader_error = dlerror();
        probe_failure = loader_error ? loader_error : "unknown loader error";
      }
      __android_log_print(ANDROID_LOG_ERROR, "FIFA10-AdrenoTools",
                          "Custom driver %s failed probe: %s; falling back to system Vulkan",
                          driver_lib, probe_failure.c_str());
    } else {
      __android_log_print(ANDROID_LOG_INFO, "FIFA10-AdrenoTools",
                          "No compatible custom driver selected; using system Vulkan");
    }
  }
#endif
  handle_ = dlopen(path.c_str(), flags);
  if (!handle_) {
    const char* text = dlerror();
    last_error_ = text ? text : "unknown dlopen failure";
    return false;
  }
  last_error_.clear();
#if REX_PLATFORM_ANDROID && defined(REX_ANDROID_ADRENOTOOLS)
  if (path.filename() == "libvulkan.so") {
    std::string system_probe_failure;
    if (!ProbeVulkanDevice(handle_, &system_probe_failure)) {
      __android_log_print(ANDROID_LOG_WARN, "FIFA10-GPU",
                          "System Vulkan probe could not enumerate a GPU: %s",
                          system_probe_failure.c_str());
    } else {
      __android_log_print(ANDROID_LOG_INFO, "FIFA10-GPU",
                          "System Vulkan driver passed GPU identity probe");
    }
  }
#endif
  return true;
}

bool DynamicLibrary::Attach(const std::filesystem::path& path) {
  Close();
  handle_ = dlopen(path.c_str(), RTLD_LAZY | RTLD_NOLOAD);
  if (!handle_) {
    const char* text = dlerror();
    last_error_ = text ? text : "unknown dlopen failure";
    return false;
  }
  last_error_.clear();
  return true;
}

void DynamicLibrary::Close() {
  if (handle_) {
    dlclose(handle_);
    handle_ = nullptr;
  }
}

void* DynamicLibrary::GetRawSymbol(const char* name) const {
  if (!handle_)
    return nullptr;
  return dlsym(handle_, name);
}

}  // namespace rex::platform
