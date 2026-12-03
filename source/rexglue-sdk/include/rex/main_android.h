#pragma once
#include <cstdint>
#include <filesystem>
#include <rex/platform.h>
namespace rex {
REX_API std::filesystem::path GetAndroidAppDirectory();
REX_API std::filesystem::path GetAndroidNativeLibraryDirectory();
REX_API int32_t GetAndroidApiLevel();
REX_API int32_t GetAndroidAPILevel();
}
