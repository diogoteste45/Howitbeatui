#include <rex/main_android.h>
#include <android/api-level.h>
#include <cstdlib>
namespace rex {
namespace {
std::filesystem::path FromEnvironment(const char* key) {
  const char* value = std::getenv(key);
  return value && *value ? std::filesystem::path(value) : std::filesystem::path{};
}
}
std::filesystem::path GetAndroidAppDirectory() {
  return FromEnvironment("REX_APP_DIR");
}
std::filesystem::path GetAndroidNativeLibraryDirectory() {
  return FromEnvironment("REX_NATIVE_LIB_DIR");
}
int32_t GetAndroidApiLevel() {
  static const int32_t value = android_get_device_api_level();
  return value;
}
int32_t GetAndroidAPILevel() {
  return GetAndroidApiLevel();
}
}
