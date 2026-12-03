#define SDL_MAIN_HANDLED
#include <SDL3/SDL_main.h>
#include <SDL3/SDL_system.h>
#include <SDL3/SDL.h>

#include <jni.h>

#include <android/log.h>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <sys/stat.h>

#include <rex/main_android.h>
#include <rex/app/title_app.h>
#include <rex/gpu/graphics_system.h>
#include <rex/settings_registry.h>

#include "generated/default/fifa_rexglue_init.h"

void InitializeFifaTouchController();
void StartAndroidCpuAffinity();
void StopAndroidCpuAffinity();
class FifaRexglueApp;

namespace {
constexpr char kTag[] = "FIFA10-ReXGlue";
constexpr size_t kPathCapacity = 4096;
std::atomic<FifaRexglueApp*> g_active_app{nullptr};

struct AndroidGamePaths {
  std::array<char, kPathCapacity> game{};
  std::array<char, kPathCapacity> user{};
  std::array<char, kPathCapacity> cache{};
  std::array<char, kPathCapacity> app_root{};
  std::array<char, kPathCapacity> adreno_driver_dir{};
  std::array<char, 256> adreno_driver_lib{};
  std::array<char, kPathCapacity> adreno_hook_dir{};
  std::array<char, kPathCapacity> adreno_tmp_dir{};
  std::array<char, kPathCapacity> adreno_redirect_dir{};
  bool game_valid = false;
  bool user_valid = false;
  bool cache_valid = false;
  bool app_root_valid = false;
  bool adreno_driver_valid = false;
  bool fps60_enabled = false;
  std::array<char, 16> gpu_driver{};
};

bool CopyPath(char* destination, size_t capacity, const char* source) {
  if (!destination || capacity == 0 || !source) return false;
  size_t length = 0;
  while (length < capacity && source[length] != '\0') ++length;
  if (length == 0 || length >= capacity) return false;
  std::memcpy(destination, source, length);
  destination[length] = '\0';
  return true;
}

void ParsePathArguments(int argc, char** argv, AndroidGamePaths& paths) {
  constexpr char kGame[] = "--game_data_root=";
  constexpr char kUser[] = "--user_data_root=";
  constexpr char kCache[] = "--cache_root=";
  constexpr char kAdrenoDir[] = "--adreno_driver_dir=";
  constexpr char kAdrenoLib[] = "--adreno_driver_lib=";
  constexpr char kAdrenoHook[] = "--adreno_hook_dir=";
  constexpr char kAdrenoTmp[] = "--adreno_tmp_dir=";
  constexpr char kAdrenoRedirect[] = "--adreno_redirect_dir=";
  constexpr char kGpuDriver[] = "--gpu_driver=";
  for (int i = 0; i < argc; ++i) {
    const char* arg = argv && argv[i] ? argv[i] : nullptr;
    if (!arg) continue;
    if (std::strncmp(arg, kGame, sizeof(kGame) - 1) == 0) {
      paths.game_valid = CopyPath(paths.game.data(), paths.game.size(), arg + sizeof(kGame) - 1);
    } else if (std::strncmp(arg, kUser, sizeof(kUser) - 1) == 0) {
      paths.user_valid = CopyPath(paths.user.data(), paths.user.size(), arg + sizeof(kUser) - 1);
    } else if (std::strncmp(arg, kCache, sizeof(kCache) - 1) == 0) {
      paths.cache_valid = CopyPath(paths.cache.data(), paths.cache.size(), arg + sizeof(kCache) - 1);
    } else if (std::strncmp(arg, kAdrenoDir, sizeof(kAdrenoDir) - 1) == 0) {
      paths.adreno_driver_valid = CopyPath(paths.adreno_driver_dir.data(), paths.adreno_driver_dir.size(), arg + sizeof(kAdrenoDir) - 1);
    } else if (std::strncmp(arg, kAdrenoLib, sizeof(kAdrenoLib) - 1) == 0) {
      CopyPath(paths.adreno_driver_lib.data(), paths.adreno_driver_lib.size(), arg + sizeof(kAdrenoLib) - 1);
    } else if (std::strncmp(arg, kAdrenoHook, sizeof(kAdrenoHook) - 1) == 0) {
      CopyPath(paths.adreno_hook_dir.data(), paths.adreno_hook_dir.size(), arg + sizeof(kAdrenoHook) - 1);
    } else if (std::strncmp(arg, kAdrenoTmp, sizeof(kAdrenoTmp) - 1) == 0) {
      CopyPath(paths.adreno_tmp_dir.data(), paths.adreno_tmp_dir.size(), arg + sizeof(kAdrenoTmp) - 1);
    } else if (std::strncmp(arg, kAdrenoRedirect, sizeof(kAdrenoRedirect) - 1) == 0) {
      CopyPath(paths.adreno_redirect_dir.data(), paths.adreno_redirect_dir.size(), arg + sizeof(kAdrenoRedirect) - 1);
    } else if (std::strncmp(arg, kGpuDriver, sizeof(kGpuDriver) - 1) == 0) {
      CopyPath(paths.gpu_driver.data(), paths.gpu_driver.size(), arg + sizeof(kGpuDriver) - 1);
    } else if (std::strcmp(arg, "--fps60=1") == 0) {
      paths.fps60_enabled = true;
    }
  }
  paths.adreno_driver_valid = paths.adreno_driver_valid && paths.adreno_driver_lib[0] != '\0' &&
                              paths.adreno_hook_dir[0] != '\0';
}

bool BuildFallbackPaths(AndroidGamePaths& paths) {
  const char* root = SDL_GetAndroidExternalStoragePath();
  if (!root || root[0] == '\0') {
    __android_log_print(ANDROID_LOG_ERROR, kTag, "SDL_GetAndroidExternalStoragePath failed: %s",
                        SDL_GetError());
    return false;
  }
  if (!CopyPath(paths.app_root.data(), paths.app_root.size(), root)) {
    __android_log_print(ANDROID_LOG_ERROR, kTag, "Android external files path is invalid or too long");
    return false;
  }
  paths.app_root_valid = true;
  if (!paths.game_valid) {
    const int n = std::snprintf(paths.game.data(), paths.game.size(), "%s/FIFA10Game", root);
    paths.game_valid = n > 0 && static_cast<size_t>(n) < paths.game.size();
  }
  if (!paths.user_valid) {
    const int n = std::snprintf(paths.user.data(), paths.user.size(), "%s/FIFA10UserData", root);
    paths.user_valid = n > 0 && static_cast<size_t>(n) < paths.user.size();
  }
  if (!paths.cache_valid) {
    const int n = std::snprintf(paths.cache.data(), paths.cache.size(), "%s/FIFA10Cache", root);
    paths.cache_valid = n > 0 && static_cast<size_t>(n) < paths.cache.size();
  }
  return paths.game_valid && paths.user_valid && paths.cache_valid;
}

void LogFile(const char* label, const char* path) {
  struct stat info {};
  if (path && stat(path, &info) == 0) {
    __android_log_print(ANDROID_LOG_INFO, kTag, "%s exists size=%lld path=%s",
                        label, static_cast<long long>(info.st_size), path);
  } else {
    __android_log_print(ANDROID_LOG_WARN, kTag, "%s missing path=%s",
                        label, path ? path : "(null)");
  }
}
}  // namespace


class FifaRexglueApp final : public rex::app::TitleApp {
 public:
  explicit FifaRexglueApp(const AndroidGamePaths& paths)
      : TitleApp("fifa_rexglue", kPPCImageConfig), paths_(paths) {}

 protected:
  rex::Result<void> OnConfigure(rex::SettingsRegistry& settings) override {
    if (!paths_.game_valid || !paths_.user_valid || !paths_.cache_valid) {
      return std::unexpected(rex::Error(rex::ErrorCategory::kConfig,
                                        "Android game/user/cache paths are invalid"));
    }
    const char* app_root = paths_.app_root_valid ? paths_.app_root.data() : paths_.game.data();
    const auto apply = [&settings](const char* name, const char* value) -> rex::Result<void> {
      return settings.SetText(rex::SettingLayer::kTitle, name, value);
    };
    if (auto result = apply("app.root", app_root); !result) return result;
    if (auto result = apply("app.user_root", paths_.user.data()); !result) return result;
    if (auto result = apply("app.cache_root", paths_.cache.data()); !result) return result;
    if (auto result = apply("title.game_root", paths_.game.data()); !result) return result;
    const char* gpu_driver = paths_.gpu_driver[0] ? paths_.gpu_driver.data() : "renut";
    if (std::strcmp(gpu_driver, "renut") != 0 && std::strcmp(gpu_driver, "vulkan") != 0) {
      return std::unexpected(rex::Error(rex::ErrorCategory::kConfig,
                                        "Unsupported Android GPU driver; choose renut or vulkan"));
    }
    if (auto result = apply("gpu.driver", gpu_driver); !result) return result;
    __android_log_print(ANDROID_LOG_INFO, kTag, "Selected Xenos renderer: %s", gpu_driver);
    // Mobile speakers are stereo; avoid requesting a six-channel Android AudioTrack.
    if (auto result = apply("apu.force_stereo", "true"); !result) return result;
    // Keep a 128 ms producer queue to absorb short ARM scheduling spikes.
    if (auto result = apply("apu.max_queued_frames", "24"); !result) return result;
    // Optional 60 FPS mode: cap host presentation at 60, but drive guest VBlank
    // interrupts at 120 Hz. The title can consume every other VBlank for its frame
    // pacing; a 60 Hz guest interrupt clock can therefore leave it at 30 FPS.
    // Audio/XMA processing remains on its independent AAudio path.
    if (auto result = apply("gpu.frame_limit", paths_.fps60_enabled ? "60" : "0"); !result) return result;
    if (auto result = apply("gpu.vblank_rate", paths_.fps60_enabled ? "120" : "0"); !result) return result;
    if (auto result = apply("gpu.vsync", paths_.fps60_enabled ? "false" : "true"); !result) return result;

    __android_log_print(ANDROID_LOG_INFO, kTag,
                        "SettingsRegistry paths: game=%s user=%s cache=%s",
                        paths_.game.data(), paths_.user.data(), paths_.cache.data());
    __android_log_print(ANDROID_LOG_INFO, kTag,
                        "Audio config: force_stereo=true max_queued_frames=24");
    __android_log_print(ANDROID_LOG_INFO, kTag, "FPS mode: enabled=%d gpu.frame_limit=%s gpu.vblank_rate=%s gpu.vsync=%s",
                        paths_.fps60_enabled ? 1 : 0, paths_.fps60_enabled ? "60" : "0",
                        paths_.fps60_enabled ? "120" : "0", paths_.fps60_enabled ? "false" : "true");
    char xex[ kPathCapacity ]{};
    int n = std::snprintf(xex, sizeof(xex), "%s/default.xex", paths_.game.data());
    if (n > 0 && static_cast<size_t>(n) < sizeof(xex)) LogFile("default.xex", xex);
    n = std::snprintf(xex, sizeof(xex), "%s/fifadllzf.xex", paths_.game.data());
    if (n > 0 && static_cast<size_t>(n) < sizeof(xex)) LogFile("fifadllzf.xex", xex);
    return rex::Ok();
  }

 public:
  bool Is60FpsEnabled() const { return paths_.fps60_enabled; }

 private:
  AndroidGamePaths paths_;
};

static int FifaAndroidEntry(FifaRexglueApp& app, const rex::CLIArgList& args) {
  __android_log_print(ANDROID_LOG_INFO, kTag, "SDL_main entered; calling App::Init");
  auto init_result = app.Init(args);
  const bool init_ok = static_cast<bool>(init_result);
  __android_log_print(ANDROID_LOG_INFO, kTag, "App::Init returned ok=%d phase=%d",
                      init_ok ? 1 : 0, static_cast<int>(app.GetPhase()));
  if (!init_ok) {
    __android_log_print(ANDROID_LOG_ERROR, kTag, "App::Init failed: %s",
                        init_result.error().GetDescription().c_str());
  } else {
    // Keep the title's main thread on the fastest CPU cluster and the Xenos
    // command processor on the next cluster, based on live CPU capacity.
    // The watcher discovers threads created later by LaunchTitle as well.
    StartAndroidCpuAffinity();
    // Re-apply in the runtime layer after the settings registry is fully populated.
    // Host presentation stays capped at 60; guest VBlank runs at 120 so titles that
    // consume every second interrupt are not accidentally limited to 30 FPS.
    auto& settings = REX_SETTINGS();
    const char* cap = app.Is60FpsEnabled() ? "60" : "0";
    const char* vblank = app.Is60FpsEnabled() ? "120" : "0";
    if (auto result = settings.SetText(rex::SettingLayer::kRuntime, "gpu.frame_limit", cap); !result) {
      __android_log_print(ANDROID_LOG_WARN, kTag, "gpu.frame_limit update failed: %s", result.error().GetDescription().c_str());
    }
    if (auto result = settings.SetText(rex::SettingLayer::kRuntime, "gpu.vblank_rate", vblank); !result) {
      __android_log_print(ANDROID_LOG_WARN, kTag, "gpu.vblank_rate update failed: %s", result.error().GetDescription().c_str());
    }
    if (auto result = settings.SetText(rex::SettingLayer::kRuntime, "gpu.vsync", app.Is60FpsEnabled() ? "false" : "true"); !result) {
      __android_log_print(ANDROID_LOG_WARN, kTag, "gpu.vsync update failed: %s", result.error().GetDescription().c_str());
    }
    __android_log_print(ANDROID_LOG_INFO, kTag, "Runtime FPS settings: enabled=%d frame_limit=%s vblank_rate=%s vsync=%s",
                        app.Is60FpsEnabled() ? 1 : 0, cap, vblank, app.Is60FpsEnabled() ? "false" : "true");
    g_active_app.store(&app, std::memory_order_release);
    InitializeFifaTouchController();
    __android_log_print(ANDROID_LOG_INFO, kTag, "App::Init OK; touch controller initialized; calling LaunchTitle");
    auto launch_result = app.LaunchTitle();
    const bool launch_ok = static_cast<bool>(launch_result);
    __android_log_print(ANDROID_LOG_INFO, kTag, "LaunchTitle returned ok=%d phase=%d",
                        launch_ok ? 1 : 0, static_cast<int>(app.GetPhase()));
    if (!launch_ok) {
      __android_log_print(ANDROID_LOG_ERROR, kTag, "LaunchTitle failed: %s",
                          launch_result.error().GetDescription().c_str());
    } else {
      __android_log_print(ANDROID_LOG_INFO, kTag, "Entering ReXGlue Run loop");
      app.Run();
      __android_log_print(ANDROID_LOG_INFO, kTag, "ReXGlue Run loop returned");
    }
  }
  StopAndroidCpuAffinity();
  g_active_app.store(nullptr, std::memory_order_release);
  const int exit_code = app.Shutdown();
  __android_log_print(ANDROID_LOG_INFO, kTag, "ReXGlue shutdown complete: exit=%d", exit_code);
  return exit_code;
}

// The SDK CLIArgList parser is intentionally bypassed. Android paths are parsed
// from SDL argv with bounded C strings, then applied through SettingsRegistry.
extern "C" int SDL_main(int argc, char** argv) {
  __android_log_print(ANDROID_LOG_INFO, kTag, "SDL_main entered argc=%d", argc);
  AndroidGamePaths paths;
  ParsePathArguments(argc, argv, paths);
  if (!BuildFallbackPaths(paths)) {
    __android_log_print(ANDROID_LOG_ERROR, kTag, "Could not resolve game/user/cache paths");
    return 2;
  }
  __android_log_print(ANDROID_LOG_INFO, kTag, "Paths accepted: game=%s user=%s cache=%s",
                      paths.game.data(), paths.user.data(), paths.cache.data());
  setenv("FIFA10_CACHE_ROOT", paths.cache.data(), 1);
  if (paths.app_root_valid) {
    setenv("REX_APP_DIR", paths.app_root.data(), 1);
    std::error_code path_error;
    std::filesystem::create_directories(std::filesystem::path(paths.app_root.data()) / "logs", path_error);
    __android_log_print(ANDROID_LOG_INFO, kTag, "Renut app directory=%s logs_ready=%d",
                        paths.app_root.data(), path_error ? 0 : 1);
  }
  if (paths.adreno_driver_valid) {
    setenv("FIFA_ADRENO_DRIVER_DIR", paths.adreno_driver_dir.data(), 1);
    setenv("FIFA_ADRENO_DRIVER_LIB", paths.adreno_driver_lib.data(), 1);
    setenv("FIFA_ADRENO_HOOK_DIR", paths.adreno_hook_dir.data(), 1);
    // Plume/ReNUT expects the same names used by Zandatsu.
    setenv("REX_VULKAN_DRIVER_DIR", paths.adreno_driver_dir.data(), 1);
    setenv("REX_VULKAN_DRIVER_NAME", paths.adreno_driver_lib.data(), 1);
    setenv("REX_NATIVE_LIB_DIR", paths.adreno_hook_dir.data(), 1);
    if (paths.adreno_tmp_dir[0]) setenv("FIFA_ADRENO_TMP_DIR", paths.adreno_tmp_dir.data(), 1);
    if (paths.adreno_redirect_dir[0]) setenv("FIFA_ADRENO_REDIRECT_DIR", paths.adreno_redirect_dir.data(), 1);
    __android_log_print(ANDROID_LOG_INFO, kTag,
                        "AdrenoTools configured: driver=%s library=%s hooks=%s",
                        paths.adreno_driver_dir.data(), paths.adreno_driver_lib.data(),
                        paths.adreno_hook_dir.data());
  } else {
    unsetenv("FIFA_ADRENO_DRIVER_DIR");
    unsetenv("FIFA_ADRENO_DRIVER_LIB");
    unsetenv("FIFA_ADRENO_HOOK_DIR");
    unsetenv("REX_VULKAN_DRIVER_DIR");
    unsetenv("REX_VULKAN_DRIVER_NAME");
    unsetenv("REX_NATIVE_LIB_DIR");
    unsetenv("FIFA_ADRENO_TMP_DIR");
    unsetenv("FIFA_ADRENO_REDIRECT_DIR");
    __android_log_print(ANDROID_LOG_INFO, kTag, "AdrenoTools disabled; using system Vulkan driver");
  }
  const rex::CLIArgList empty_args{};
  FifaRexglueApp app(paths);
  __android_log_print(ANDROID_LOG_INFO, kTag, "TitleApp object constructed");
  return FifaAndroidEntry(app, empty_args);
}

extern "C" JNIEXPORT jfloat JNICALL
Java_com_falido34_fifa10recomp_FifaGameActivity_nativeGetGameFps(JNIEnv*, jclass) {
  FifaRexglueApp* app = g_active_app.load(std::memory_order_acquire);
  if (!app) return -1.0f;
  return static_cast<jfloat>(app->GetGraphics().GetFrameStats().fps);
}

extern "C" JNIEXPORT jfloat JNICALL
Java_com_falido34_fifa10recomp_FifaGameActivity_nativeGetGameFrameTimeMs(JNIEnv*, jclass) {
  FifaRexglueApp* app = g_active_app.load(std::memory_order_acquire);
  if (!app) return -1.0f;
  return static_cast<jfloat>(app->GetGraphics().GetFrameStats().frame_time_ms);
}
