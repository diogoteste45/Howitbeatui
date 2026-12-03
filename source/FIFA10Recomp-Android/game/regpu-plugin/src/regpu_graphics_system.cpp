// rexgpu-regpu for FIFA 10: ReGPU (https://github.com/zer0ducksgiven/ReGPU, MIT) in place of the
// SDK's xenos renderer. The generic part (host callbacks, interrupts, register access, resolve
// write-back) follows Forza Horizon 1: ReImagined's plugin (MIT); the FIFA part maps the game's
// PC SETTINGS screen onto ReGPU's settings.
#include "regpu_graphics_system.h"
#include "static_shaders.h"
#include "overlay_drawer.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>  // CommandLineToArgvW

#include <rex/cvar.h>
#include <rex/kernel/xboxkrnl/video.h>
#include <rex/logging.h>
#include <rex/runtime.h>
#include <rex/system/function_dispatcher.h>
#include <rex/system/kernel_state.h>
#include <rex/system/mmio_handler.h>
#include <rex/system/thread_state.h>
#include <rex/system/xmemory.h>
#include <rex/system/xthread.h>
#include <rex/system/xvideo.h>
#include <rex/ui/window.h>

#include <regpu/driver.h>
#include <regpu/regpu.h>

// Settings the SDK's xenos renderer defines (rexgpu-xenos.dll, not loaded with this plugin). The
// PC SETTINGS screen and the launcher use them; they are registered when this DLL loads, after the
// command line and fifa10.toml were read, so SetupGuestGpu reads both again.
REXCVAR_DEFINE_INT32(resolution_scale, 1, "GPU", "Output resolution: 1 = 1280x720, 2 = 2560x1440, 3 = 3840x2160, 4 = 5120x2880");
REXCVAR_DEFINE_INT32(anisotropic_override, 0, "GPU", "Texture filtering: 0 the game's, 2 = 2x, 3 = 4x, 4 = 8x, 5 = 16x");
REXCVAR_DEFINE_STRING(swap_post_effect, "none", "GPU", "Swap post effect (xenos renderer only)");
REXCVAR_DEFINE_STRING(readback_resolve, "fast", "GPU", "(xenos renderer only)");
REXCVAR_DEFINE_BOOL(edram_ownership_no_wrap, false, "GPU", "(xenos renderer only)");
REXCVAR_DEFINE_INT32(frame_rate_cap, 0, "GPU", "Frame rate limit: 0 = 60, -1 = uncapped");
// ReGPU's upscalers. upscaler: off, fsr1, fsr3, dlss (fsr3/dlss need a build with them);
// upscale_quality: 0 native (anti-aliasing only), 1 quality, 2 balanced, 3 performance, 4 ultra performance.
REXCVAR_DEFINE_STRING(upscaler, "off", "GPU", "ReGPU upscaler: off, fsr1, fsr3, dlss");
REXCVAR_DEFINE_INT32(upscale_quality, 1, "GPU", "ReGPU upscaler quality: 0 native .. 4 ultra performance");

namespace fifa10 {
namespace {
constexpr uint32_t kRegisterBase = 0x7FC80000;

rex::memory::Memory* g_memory = nullptr;
rex::runtime::FunctionDispatcher* g_dispatcher = nullptr;
rex::system::KernelState* g_kernel = nullptr;
std::mutex g_threadsMutex;
std::vector<rex::system::object_ref<rex::system::XHostThread>> g_threads;
std::atomic<bool> g_running{false};
std::atomic<uint64_t> g_swapCount{0};

// "--name=value" from the command line ("" when absent).
std::string StartingFlag(const char* name) {
  int argc = 0;
  LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  std::string value;
  const std::wstring prefix = L"--" + std::wstring(name, name + strlen(name)) + L"=";
  for (int i = 1; argv && i < argc; i++)
    if (std::wstring_view(argv[i]).rfind(prefix, 0) == 0)
      for (const wchar_t* p = argv[i] + prefix.size(); *p; p++) value += char(*p);
  LocalFree(argv);
  return value;
}

std::filesystem::path ExeDir() {
  wchar_t exe[MAX_PATH] = {};
  GetModuleFileNameW(nullptr, exe, MAX_PATH);
  return std::filesystem::path(exe).parent_path();
}

uint32_t Alloc(bool physical, uint32_t size, uint32_t align) {
  if (!physical) return g_memory->SystemHeapAlloc(size, align);
  // The 0xA0000000 view (64 KB pages), where ReGPU expects physical memory: whole pages, as
  // MmAllocatePhysicalMemoryEx does.
  constexpr uint32_t kPage = 64 * 1024;
  auto* heap = g_memory->LookupHeapByType(true, kPage);
  const uint32_t base = heap->heap_base();
  uint32_t address = 0;
  if (!heap->AllocRange(base, base + heap->heap_size() - 1, (size + kPage - 1) & ~(kPage - 1),
                        std::max(align, kPage),
                        rex::memory::kMemoryAllocationReserve | rex::memory::kMemoryAllocationCommit,
                        rex::memory::kMemoryProtectRead | rex::memory::kMemoryProtectWrite,
                        /*top_down=*/true, &address)) {
    REXLOG_ERROR("regpu: physical alloc of {:#x} bytes (align {:#x}) failed", size, align);
    return 0;
  }
  return address;
}

// ReGPU's threads (vblank interrupt, command processor) are guest threads: they need a PPCContext.
void CreateThread(const char* name, void (*body)(PPCContext&)) {
  auto* thread = new rex::system::XHostThread(g_kernel, 128 * 1024, 0, [body]() {
    body(*rex::system::XThread::GetCurrentThread()->thread_state()->context());
    return 0;
  });
  thread->set_name(name);
  thread->Create();
  std::lock_guard lock(g_threadsMutex);
  g_threads.emplace_back(thread);
}

uint32_t CurrentPcr() { return rex::system::XThread::GetCurrentThread()->pcr_ptr(); }

// The graphics interrupt: ExecuteInterrupt takes the dispatcher's lock and sets the arguments.
void GuestCall(PPCContext& ctx, uint32_t address) {
  auto* thread = rex::system::XThread::GetCurrentThread();
  uint64_t args[] = {ctx.r3.u64, ctx.r4.u64};
  g_dispatcher->ExecuteInterrupt(thread->thread_state(), address, args, 2);
}
void InterruptLockAcquire(int) {}
void InterruptLockRelease() {}

// Resolved images stay on the GPU; FIFA10_REGPU_WRITEBACK picks which also go back to guest memory
// for the CPU: "some" (default: an image the first time it is resolved, and again after 60 frames
// without it), "all" (every resolve, a frame late), "now" (every resolve at once), "none".
regpu::Writeback ResolveWriteback(const regpu::ResolveCopy& copy) {
  static const std::string mode = std::getenv("FIFA10_REGPU_WRITEBACK") ? std::getenv("FIFA10_REGPU_WRITEBACK") : "some";
  regpu::Writeback w;
  if (mode == "none") return w;
  if (mode == "some") {
    static std::mutex mutex;
    static std::unordered_map<uint64_t, uint64_t> lastSeen;
    const uint64_t key = uint64_t(copy.base) << 32 ^ uint64_t(copy.width) << 18 ^ uint64_t(copy.height) << 6 ^
                         copy.format ^ (copy.depth ? 1ull << 63 : 0);
    const uint64_t now = g_swapCount.load(std::memory_order_relaxed);
    std::lock_guard lock(mutex);
    auto [it, fresh] = lastSeen.try_emplace(key, now);
    const bool stale = !fresh && now - it->second > 60;
    it->second = now;
    if (!fresh && !stale) return w;
  }
  w.mode = mode == "now" ? regpu::Writeback::Mode::Now : regpu::Writeback::Mode::Deferred;
  return w;
}

regpu::Config::Upscaler ParseUpscaler(const std::string& u) {
  return u == "fsr1" ? regpu::Config::Upscaler::Fsr1
         : u == "fsr3" ? regpu::Config::Upscaler::Fsr3
         : u == "dlss" ? regpu::Config::Upscaler::Dlss
                       : regpu::Config::Upscaler::Off;
}

// The PC SETTINGS screen changes these while the game runs (rex::cvar::SetFlagByName): frame rate
// limit + V-Sync, texture filtering and the upscaler follow at once; the resolution restarts the game.
void FollowSettings() {
  static std::string lastCap = "?", lastVsync = "?", lastAniso = "?", lastUp = "?", lastQ = "?";
  const std::string cap = rex::cvar::GetFlagByName("frame_rate_cap"), vsync = rex::cvar::GetFlagByName("host_vsync");
  if (cap != lastCap || vsync != lastVsync) {
    lastCap = cap;
    lastVsync = vsync;
    const int fps = std::atoi(cap.c_str());  // 0 = the video mode's (60), -1 = uncapped
    regpu::SetFrameLimit(fps > 0 ? uint32_t(fps) : fps < 0 ? 1000u : 60u, vsync == "true");
    // The title presents once per vblank: the vblank rate is its frame rate (as the SDK's renderer).
    regpu::driver::SetRefreshRate(fps > 0 ? double(fps) : fps < 0 ? 0.0 : 60.0);
    REXLOG_INFO("regpu: frame rate limit {}, vsync {}", cap, vsync);
  }
  if (const std::string aniso = rex::cvar::GetFlagByName("anisotropic_override"); aniso != lastAniso) {
    lastAniso = aniso;
    const int level = std::atoi(aniso.c_str());  // 0 the game's, 2..5 = 2x..16x
    regpu::SetAnisotropy(level <= 0 ? -1 : 1 << (level - 1));
  }
  const std::string up = rex::cvar::GetFlagByName("upscaler"), q = rex::cvar::GetFlagByName("upscale_quality");
  if (up != lastUp || q != lastQ) {
    lastUp = up;
    lastQ = q;
    regpu::GetConfig().upscaler = ParseUpscaler(up);
    regpu::GetConfig().quality = uint32_t(std::clamp(std::atoi(q.c_str()), 0, 4));
    REXLOG_INFO("regpu: upscaler {}, quality {}", up, q);
  }
}

void SettingsLoop() {
  while (g_running) {
    FollowSettings();
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
  }
}

// FIFA 10's player materials (skin, kits, shorts, ...) finish with
//   v = Mul9((r2.xyzz), (r1.xyzz)) + (r0.xyzz); r0.xyz = v.xyz;   albedo x light + shine
//   v = Mul9((r0.xyzz), (pc[10].zzzz)); r0.xyz = v.xyz;           exposure
// then the gamma (log / exp). The shine term (the floodlights' specular highlights and the cube map
// reflections) came out far stronger under ReGPU than under the Classic renderer: players looked
// plastic, worst at night. Every input and ALU rule checked out the same as Classic's, so the cause
// isn't known; the Classic look is kept by scaling the term here. FIFA10_PLAYER_SHINE=0..1 (default
// 0: matte, as Classic; 1: ReGPU's own result).
uint32_t RewriteShader(uint64_t hash, std::string& hlsl, bool pixel) {
  if (!pixel) return 0;
  static const std::string combine = "v = Mul9((r2.xyzz), (r1.xyzz)) + (r0.xyzz); r0.xyz = v.xyz;";
  static const std::string exposure = "v = Mul9((r0.xyzz), (pc[10].zzzz)); r0.xyz = v.xyz;";
  const size_t at = hlsl.find(combine);
  if (at == std::string::npos) return 0;
  const size_t next = hlsl.find(exposure, at);
  if (next == std::string::npos || next - at > 400) return 0;  // the very next instruction
  // shine x vuser[0].x (OnDraw: FIFA10_PLAYER_SHINE, default 0)
  hlsl.replace(at, combine.size(), "v = Mul9((r2.xyzz), (r1.xyzz)) + (r0.xyzz) * vuser[0].x; r0.xyz = v.xyz;");
  // The kits' self-shadow (the per-player shadow map's test, min + saturate): vuser[0].y > 0.5 lights
  // the kit fully instead (FIFA10_PLAYER_SELF_SHADOW=0, for A/B).
  static const std::string shadow = "s = min((r0.yyxx).w, (r0.yyxx).x); s = saturate(s); ps = s; r1.y = v.y; r0.x = s.xxxx.x;";
  if (const size_t sh = hlsl.find(shadow); sh != std::string::npos)
    hlsl.insert(sh + shadow.size(), " if (vuser[0].y > 0.5) r0.x = 1.0;");
  REXLOG_INFO("regpu: player shader {:016x}: shine and self-shadow follow FIFA10_PLAYER_SHINE / FIFA10_PLAYER_SELF_SHADOW", hash);
  return 1;  // tagged: OnDraw supplies vuser[0]
}

// The player shaders' live settings (environment, so the debug server's "env" can change them in play).
float EnvFloat(const char* name, float fallback) {
  const char* v = std::getenv(name);
  return v && *v ? float(std::atof(v)) : fallback;
}

void OnDraw(uint64_t, uint64_t, uint32_t, uint32_t psTag, const float (*)[4], float user[4][4]) {
  if (psTag != 1) return;
  user[0][0] = std::clamp(EnvFloat("FIFA10_PLAYER_SHINE", 0.0f), 0.0f, 1.0f);
  user[0][1] = EnvFloat("FIFA10_PLAYER_SELF_SHADOW", 1.0f) > 0.5f ? 0.0f : 1.0f;
}

// A ReGPU switch on unless its environment variable says otherwise (FIFA10_REGPU_STOCK=1: none;
// FIFA10_REGPU_SKIP=NAME,NAME: those left off, for A/B tests).
void DefaultSwitch(const char* name) {
  if (std::getenv("FIFA10_REGPU_STOCK") || std::getenv(name)) return;
  if (const char* skip = std::getenv("FIFA10_REGPU_SKIP"); skip && std::string(skip).find(name) != std::string::npos) return;
  _putenv_s(name, "1");
  regpu::driver::SetSwitch(name, true);
}
}  // namespace

ReGpuGraphicsSystem::~ReGpuGraphicsSystem() { Shutdown(); }

X_STATUS ReGpuGraphicsSystem::SetupPresentation(rex::ui::WindowedAppContext*) {
  // ReGPU creates its device in regpu::Start(), which needs Host filled: done in SetupGuestGpu.
  presentation_ = true;
  return X_STATUS_SUCCESS;
}

void ReGpuGraphicsSystem::FillHost() {
  regpu::Host& host = regpu::GetHost();
  host.base = g_memory->virtual_membase();
  host.physicalSection = nullptr;
  host.alloc = Alloc;
  host.createThread = CreateThread;
  host.currentPcr = CurrentPcr;
  host.guestCall = GuestCall;
  host.interruptLockAcquire = InterruptLockAcquire;
  host.interruptLockRelease = InterruptLockRelease;
  host.resolveWriteback = ResolveWriteback;
  host.onSwap = [](uint64_t frame) { g_swapCount.store(frame, std::memory_order_relaxed); };
  host.rewriteShader = RewriteShader;  // the player materials' shine (see above)
  host.onDraw = OnDraw;
  // First boot: every shader the game ships (data0.big's effects, the executables), the recorded
  // pipelines (regpu_pipelines.txt), compiled behind a progress screen before the game goes on, so a
  // new player doesn't see draws skipped while shaders compile mid-game. FIFA10_REGPU_NO_PREPARE=1: off.
  if (!std::getenv("FIFA10_REGPU_NO_PREPARE")) {
    std::filesystem::path game_dir;
    if (auto* runtime = rex::Runtime::instance()) game_dir = runtime->game_data_root();
    fifa10::InitStaticShaders(g_memory, g_kernel, game_dir, ExeDir() / "regpu_pipelines.txt");
    host.staticShaders = fifa10::StaticShaders;
    host.staticShadersSaved = [] { return true; };  // (the search takes ~0.1 s: no "searching" screen)
    host.pipelineSeed = fifa10::PipelineSeed;
    host.bootScreen = fifa10::BootScreen;
  }
  // FIFA10_REGPU_OVERLAY=0: no overlays at all; =nohook: the drawer exists but is never drawn (A/B).
  const char* overlay = std::getenv("FIFA10_REGPU_OVERLAY");
  if (!overlay || (std::string(overlay) != "0" && std::string(overlay) != "nohook")) host.drawOverlay = DrawOverlay;
}

std::unique_ptr<rex::ui::ImmediateDrawer> ReGpuGraphicsSystem::CreateOverlayDrawer() {
  if (const char* overlay = std::getenv("FIFA10_REGPU_OVERLAY"); overlay && std::string(overlay) == "0") return nullptr;
  return fifa10::CreateOverlayDrawer();
}

X_STATUS ReGpuGraphicsSystem::SetupGuestGpu(rex::runtime::FunctionDispatcher* dispatcher,
                                            rex::system::KernelState* kernel_state) {
  g_dispatcher = dispatcher;
  g_memory = dispatcher->memory();
  g_kernel = kernel_state;
  FillHost();

  // This DLL's settings exist now: read fifa10.toml again, then the command line (it wins).
  const auto toml = ExeDir() / "fifa10.toml";
  if (std::filesystem::exists(toml)) rex::cvar::LoadConfig(toml);
  for (const char* name : {"resolution_scale", "anisotropic_override", "upscaler", "upscale_quality", "frame_rate_cap"})
    if (const std::string v = StartingFlag(name); !v.empty()) rex::cvar::SetFlagByName(name, v);

  regpu::Config& config = regpu::GetConfig();
  const int scale = std::clamp(REXCVAR_GET(resolution_scale), 1, 4);
  // PC SETTINGS > Resolution: the exact output height (resolution_height, the SDK's: 1080 = 1920 x
  // 1080, a scale of 1.5), else 720 x resolution_scale (settings saved before 1080p existed).
  int height = std::atoi(rex::cvar::GetFlagByName("resolution_height").c_str());
  if (height < 720 || height > 2880) height = 720 * scale;
  config.width = uint32_t(height * 16 / 9);
  config.height = uint32_t(height);
  // PC SETTINGS > Aspect Ratio 4:3 (aspect_ratio, the SDK's): the game is told the display is 4:3
  // and then draws a 960x720 frame of its own; the output is 4:3 too.
  if (rex::cvar::GetFlagByName("aspect_ratio") == "4:3") {
    config.frameWidth = 960;
    config.width = uint32_t(height * 4 / 3);
  }
  config.vsync = rex::cvar::GetFlagByName("host_vsync") == "true";
  const int cap = std::atoi(rex::cvar::GetFlagByName("frame_rate_cap").c_str());
  config.maxFps = cap > 0 ? uint32_t(cap) : cap < 0 ? 1000u : 60u;
  config.upscaler = ParseUpscaler(REXCVAR_GET(upscaler));
  config.quality = uint32_t(std::clamp(REXCVAR_GET(upscale_quality), 0, 4));
  config.windowTitle = L"FIFA 10 (ReGPU)";
  // Present into ReXGlue's window (it keeps input, focus, closing and fullscreen).
  if (auto* runtime = rex::Runtime::instance(); runtime && runtime->display_window())
    config.hostWindow = runtime->display_window()->GetNativeWindowHandle();
  if (auto* runtime = rex::Runtime::instance(); runtime && !runtime->cache_root().empty())
    config.userDir = runtime->cache_root() / "regpu";
  else
    config.userDir = ExeDir() / "regpu_cache";
  std::filesystem::create_directories(config.userDir);
  REXLOG_INFO("regpu: output {}x{}, vsync {}, frame limit {}, upscaler {} q{}, cache {}", config.width, config.height,
              config.vsync, config.maxFps, REXCVAR_GET(upscaler), config.quality, config.userDir.string());

  // Same register range as the SDK's own GraphicsSystem.
  g_memory->AddVirtualMappedRange(kRegisterBase, 0xFFFF0000, 0x0000FFFF, this,
                                  reinterpret_cast<rex::runtime::MMIOReadCallback>(ReadRegisterThunk),
                                  reinterpret_cast<rex::runtime::MMIOWriteCallback>(WriteRegisterThunk));

  // ReGPU behaviours that are console-accurate in general (Forza Horizon's plugin measured each):
  // gamma-signed fetches and gamma-encoding resolves of 8_8_8_8_GAMMA surfaces; shaders and pipelines
  // built in the background; opaque draws wait for their pipeline instead of being skipped once;
  // fences written when the command processor reaches them; draws translated on their own thread;
  // vertex fetches not clamped to the fetch size; the game's own anisotropy per fetch.
  // (Not REGPU_TEXTURE_GAMMA / REGPU_RESOLVE_GAMMA, which Forza Horizon needs: in FIFA 10 they made
  // the scene overbright and flat, kits and skin clipped to solid colours.)
  DefaultSwitch("REGPU_ASYNC_SHADERS");
  DefaultSwitch("REGPU_ASYNC_PIPELINES");
  DefaultSwitch("REGPU_NO_SETTLED_SKIP");
  DefaultSwitch("REGPU_EARLY_FENCES");
  DefaultSwitch("REGPU_DRAW_THREAD");
  DefaultSwitch("REGPU_NO_FETCH_BOUNDS");
  DefaultSwitch("REGPU_ANISO_FROM_FETCH");
  // FIFA 10's font engine draws glyphs into its glyph-cache textures on the CPU, a few hundred bytes
  // at a time: ReGPU's sampled change check (every 64th dword) missed most of them and kept the old
  // glyphs (the title screen's "PRESS START" and copyright lines came out with wrong letters). Every
  // dword is hashed instead.
  DefaultSwitch("REGPU_FULL_CONTENT_HASH");
  // The packed mip tail (Xenia's offsets, as the SDK's renderer uses): without it mip chains stop at
  // 32 texels, and a texture smaller than that has no levels at all. The arena screens' 8x8 LED
  // pattern, repeated thousands of times across the screen, then aliased into rainbow moire over the
  // live feed instead of averaging out.
  DefaultSwitch("REGPU_MIP_TAIL");

  regpu::Start();
  started_ = true;
  g_running = true;
  FollowSettings();
  std::thread(SettingsLoop).detach();
  return X_STATUS_SUCCESS;
}

uint32_t ReGpuGraphicsSystem::ReadRegisterThunk(void*, ReGpuGraphicsSystem*, uint32_t addr) {
  return regpu::driver::ReadRegister((addr & 0xFFFF) >> 2);
}

void ReGpuGraphicsSystem::WriteRegisterThunk(void*, ReGpuGraphicsSystem*, uint32_t addr, uint32_t value) {
  regpu::driver::WriteRegister((addr & 0xFFFF) >> 2, value);
}

void ReGpuGraphicsSystem::SetInterruptCallback(uint32_t callback, uint32_t user_data) {
  regpu::driver::SetInterruptCallback(callback, user_data);
}

void ReGpuGraphicsSystem::InitializeRingBuffer(uint32_t ptr, uint32_t size_log2) {
  regpu::driver::InitializeRingBuffer(ptr, size_log2);
}

void ReGpuGraphicsSystem::EnableReadPointerWriteBack(uint32_t ptr, uint32_t block_size_log2) {
  regpu::driver::EnableReadPointerWriteBack(ptr, block_size_log2);
}

void ReGpuGraphicsSystem::InitializeShaderStorage(const std::filesystem::path&, uint32_t, bool) {}

void ReGpuGraphicsSystem::Shutdown() {
  if (!started_) return;
  started_ = false;
  g_running = false;
  regpu::SaveCaches();  // ReGPU has no Stop(); its threads run until the process exits
}
}  // namespace fifa10
