#!/usr/bin/env python3
"""Apply the Android AdrenoTools loader patch to a local ReXGlue SDK checkout."""
from pathlib import Path
import argparse


def replace_once(path: Path, old: str, new: str, marker: str) -> None:
    text = path.read_text()
    if marker in text:
        return
    if old not in text:
        raise SystemExit(f"Patch anchor missing in {path}: {marker}")
    path.write_text(text.replace(old, new, 1))


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("sdk", type=Path)
    sdk = ap.parse_args().sdk.resolve()
    replace_once(
        sdk / "CMakeLists.txt",
        "add_subdirectory(thirdparty)\n",
        '''add_subdirectory(thirdparty)\n\n# Optional rootless AdrenoTools integration for Android custom Vulkan drivers.\nif (ANDROID AND ADRENOTOOLS_SOURCE_DIR)\n  if (NOT CMAKE_ANDROID_ARCH_ABI)\n    set(CMAKE_ANDROID_ARCH_ABI arm64-v8a)\n  endif ()\n  add_subdirectory("${ADRENOTOOLS_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/adrenotools")\n  if (ADRENOTOOLS_HOOK_OUTPUT_DIR)\n    foreach (hook_target hook_impl main_hook file_redirect_hook gsl_alloc_hook)\n      set_target_properties(${hook_target} PROPERTIES\n        LIBRARY_OUTPUT_DIRECTORY "${ADRENOTOOLS_HOOK_OUTPUT_DIR}")\n    endforeach ()\n  endif ()\nendif ()\n''',
        "Optional rootless AdrenoTools integration",
    )
    replace_once(
        sdk / "src/base/CMakeLists.txt",
        "elseif (ANDROID)\n  target_link_libraries(rexbase PRIVATE android log dl)\nelseif (UNIX)",
        "elseif (ANDROID)\n  target_link_libraries(rexbase PRIVATE android log dl)\n  if (TARGET adrenotools)\n    target_link_libraries(rexbase PRIVATE adrenotools)\n    target_compile_definitions(rexbase PRIVATE REX_ANDROID_ADRENOTOOLS=1)\n  endif ()\nelseif (UNIX)",
        "REX_ANDROID_ADRENOTOOLS",
    )
    replace_once(
        sdk / "src/base/CMakeLists.txt",
        "target_include_directories(\n  rexbase PRIVATE ${PROJECT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/src ${PROJECT_SOURCE_DIR}/thirdparty\n)",
        "target_include_directories(\n  rexbase PRIVATE ${PROJECT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/src ${PROJECT_SOURCE_DIR}/thirdparty\n)\nif (TARGET adrenotools)\n  target_include_directories(rexbase PRIVATE ${PROJECT_SOURCE_DIR}/thirdparty/Vulkan-Headers/include)\nendif ()",
        "thirdparty/Vulkan-Headers/include",
    )
    replace_once(
        sdk / "src/base/dynlib_posix.cpp",
        "#include <adrenotools/driver.h>\n",
        "#include <adrenotools/driver.h>\n#include <vulkan/vulkan.h>\n",
        "#include <vulkan/vulkan.h>",
    )
    replace_once(
        sdk / "src/base/dynlib_posix.cpp",
        "namespace rex::platform {\n",
        """#if REX_PLATFORM_ANDROID && defined(REX_ANDROID_ADRENOTOOLS)\nnamespace {\nbool ProbeAdrenoVulkanDriver(void* handle) {\n  if (!handle) return false;\n  auto get_proc = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(handle, \"vkGetInstanceProcAddr\"));\n  if (!get_proc) return false;\n  auto create_instance = reinterpret_cast<PFN_vkCreateInstance>(get_proc(VK_NULL_HANDLE, \"vkCreateInstance\"));\n  if (!create_instance) return false;\n  VkApplicationInfo app_info{};\n  app_info.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;\n  app_info.pApplicationName = \"FIFA10 Recomp AdrenoTools Probe\";\n  app_info.applicationVersion = 1;\n  app_info.pEngineName = \"ReXGlue\";\n  app_info.engineVersion = 1;\n  app_info.apiVersion = VK_API_VERSION_1_0;\n  VkInstanceCreateInfo create_info{};\n  create_info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;\n  create_info.pApplicationInfo = &app_info;\n  VkInstance instance = VK_NULL_HANDLE;\n  if (create_instance(&create_info, nullptr, &instance) != VK_SUCCESS || instance == VK_NULL_HANDLE) return false;\n  auto enumerate = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(get_proc(instance, \"vkEnumeratePhysicalDevices\"));\n  auto destroy_instance = reinterpret_cast<PFN_vkDestroyInstance>(get_proc(instance, \"vkDestroyInstance\"));\n  uint32_t device_count = 0;\n  const bool enumerated = enumerate && enumerate(instance, &device_count, nullptr) == VK_SUCCESS && device_count > 0;\n  if (destroy_instance) destroy_instance(instance, nullptr);\n  return enumerated;\n}\n}  // namespace\n#endif\n\nnamespace rex::platform {\n""",
        "ProbeVulkanDevice",
    )
    replace_once(
        sdk / "src/base/dynlib_posix.cpp",
        """      if (handle_) {\n        __android_log_print(ANDROID_LOG_INFO, \"FIFA10-AdrenoTools\",\n                            \"Custom Vulkan driver loaded: %s (%s)\", driver_lib, driver_dir);\n        last_error_.clear();\n        return true;\n      }\n      __android_log_print(ANDROID_LOG_ERROR, \"FIFA10-AdrenoTools\",\n                          \"Failed to load custom driver %s; falling back to system Vulkan\", driver_lib);""",
        """      if (handle_ && ProbeAdrenoVulkanDriver(handle_)) {\n        __android_log_print(ANDROID_LOG_INFO, \"FIFA10-AdrenoTools\",\n                            \"Custom Vulkan driver passed probe: %s (%s)\", driver_lib, driver_dir);\n        last_error_.clear();\n        return true;\n      }\n      if (handle_) {\n        dlclose(handle_);\n        handle_ = nullptr;\n      }\n      __android_log_print(ANDROID_LOG_ERROR, \"FIFA10-AdrenoTools\",\n                          \"Custom driver %s failed Vulkan device probe; falling back to system Vulkan\", driver_lib);""",
        "Custom driver %s failed probe:",
    )
    replace_once(
        sdk / "src/base/dynlib_posix.cpp",
        "#include <dlfcn.h>\n",
        "#include <dlfcn.h>\n\n#if REX_PLATFORM_ANDROID && defined(REX_ANDROID_ADRENOTOOLS)\n#include <adrenotools/driver.h>\n#include <android/log.h>\n#include <cstdlib>\n#endif\n",
        "#include <adrenotools/driver.h>",
    )
    replace_once(
        sdk / "src/base/dynlib_posix.cpp",
        """  int flags = (mode == SymbolResolution::kImmediate) ? RTLD_NOW : RTLD_LAZY;\n  handle_ = dlopen(path.c_str(), flags);\n  if (!handle_) {""",
        """  int flags = (mode == SymbolResolution::kImmediate) ? RTLD_NOW : RTLD_LAZY;\n#if REX_PLATFORM_ANDROID && defined(REX_ANDROID_ADRENOTOOLS)\n  // Intercept only the Xenos Vulkan loader. Driver and hook files remain in\n  // app-private/native-library storage, never on shared external storage.\n  if (path.filename() == \"libvulkan.so\") {\n    const char* driver_dir = std::getenv(\"FIFA_ADRENO_DRIVER_DIR\");\n    const char* driver_lib = std::getenv(\"FIFA_ADRENO_DRIVER_LIB\");\n    const char* hook_dir = std::getenv(\"FIFA_ADRENO_HOOK_DIR\");\n    if (driver_dir && driver_dir[0] && driver_lib && driver_lib[0] && hook_dir && hook_dir[0]) {\n      const char* tmp_dir = std::getenv(\"FIFA_ADRENO_TMP_DIR\");\n      const char* redirect_dir = std::getenv(\"FIFA_ADRENO_REDIRECT_DIR\");\n      int adreno_flags = ADRENOTOOLS_DRIVER_CUSTOM;\n      if (redirect_dir && redirect_dir[0]) adreno_flags |= ADRENOTOOLS_DRIVER_FILE_REDIRECT;\n      handle_ = adrenotools_open_libvulkan(flags, adreno_flags,\n          (tmp_dir && tmp_dir[0]) ? tmp_dir : nullptr, hook_dir,\n          driver_dir, driver_lib,\n          (redirect_dir && redirect_dir[0]) ? redirect_dir : nullptr, nullptr);\n      if (handle_) {\n        __android_log_print(ANDROID_LOG_INFO, \"FIFA10-AdrenoTools\",\n                            \"Custom Vulkan driver loaded: %s (%s)\", driver_lib, driver_dir);\n        last_error_.clear();\n        return true;\n      }\n      __android_log_print(ANDROID_LOG_ERROR, \"FIFA10-AdrenoTools\",\n                          \"Failed to load custom driver %s; falling back to system Vulkan\", driver_lib);\n    }\n  }\n#endif\n  handle_ = dlopen(path.c_str(), flags);\n  if (!handle_) {""",
        "adrenotools_open_libvulkan(flags",
    )
    print(f"AdrenoTools SDK patch ready: {sdk}")


if __name__ == "__main__":
    main()
