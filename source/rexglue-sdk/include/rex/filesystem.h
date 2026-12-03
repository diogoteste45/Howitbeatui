#pragma once
#include <rex/platform/file.h>
namespace rex::filesystem {
inline std::filesystem::path GetExecutableFolder() {
  return rex::platform::GetExecutableFolder();
}
}
