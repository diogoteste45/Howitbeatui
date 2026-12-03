#pragma once

#include <string_view>
#include <rex/logging/log_category.h>
#include <rex/logging/logger.h>

namespace rex {
using LogCategoryId = log::LogCategory;
inline log::LogCategory RegisterLogCategory(std::string_view name) {
  return log::LogCategory(name, name);
}
}  // namespace rex
