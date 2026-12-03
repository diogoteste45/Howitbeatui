#pragma once
#include <cstdint>
#include <initializer_list>
#include <mutex>
#include <string>
#include <utility>
#include <string_view>
namespace rex::cvar {
inline std::string GetFlagByName(std::string_view) { return {}; }
template <typename T> inline T Query(std::string_view) { return T{}; }
enum class Lifecycle { kInitOnly, kHotReload, kRequiresRestart };
template <typename T> class CVar {
 public:
  template <typename U> CVar(const char*, U&& initial, const char*, const char*) : value_(std::forward<U>(initial)) {}
  T Get() const { std::lock_guard lock(mutex_); return value_; }
  void Set(T value) { std::lock_guard lock(mutex_); value_ = std::move(value); }
  CVar& allowed(std::initializer_list<T>) { return *this; }
  CVar& range(T, T) { return *this; }
  CVar& lifecycle(Lifecycle) { return *this; }
 private:
  mutable std::mutex mutex_;
  T value_{};
};
}  // namespace rex::cvar
#define REXCVAR_DECLARE(type, name) extern ::rex::cvar::CVar<type>& g_cvar_##name
#define REXCVAR_DEFINE_STRING(name, initial, category, description) ::rex::cvar::CVar<std::string>& g_cvar_##name = []() -> ::rex::cvar::CVar<std::string>& { static ::rex::cvar::CVar<std::string> storage{#name, initial, category, description}; return storage; }()
#define REXCVAR_DEFINE_BOOL(name, initial, category, description) ::rex::cvar::CVar<bool>& g_cvar_##name = []() -> ::rex::cvar::CVar<bool>& { static ::rex::cvar::CVar<bool> storage{#name, initial, category, description}; return storage; }()
#define REXCVAR_DEFINE_INT32(name, initial, category, description) ::rex::cvar::CVar<int32_t>& g_cvar_##name = []() -> ::rex::cvar::CVar<int32_t>& { static ::rex::cvar::CVar<int32_t> storage{#name, initial, category, description}; return storage; }()
#define REXCVAR_DEFINE_DOUBLE(name, initial, category, description) ::rex::cvar::CVar<double>& g_cvar_##name = []() -> ::rex::cvar::CVar<double>& { static ::rex::cvar::CVar<double> storage{#name, initial, category, description}; return storage; }()
#define REXCVAR_GET(name) (g_cvar_##name.Get())
#define REXCVAR_SET(name, value) (g_cvar_##name.Set(value))
