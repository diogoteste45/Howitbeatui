#pragma once
#include <atomic>
#include <cstdint>

namespace rex::perf {
// The Renut ZeroFG path is disabled in this Android build; provide the legacy query for source
// compatibility. Native display pacing remains owned by ReXGlue's Android frame scheduler.
inline float GetDisplayRefreshRate() { return 60.0f; }
struct PresentStats { std::atomic<uint64_t> generated{0}; std::atomic<uint64_t> shown{0}; };
inline PresentStats& GetPresentStats() { static PresentStats stats; return stats; }
struct MainThreadFrameStats {
  std::atomic<uint64_t> frames{0};
  std::atomic<uint64_t> total_ns{0};
};
inline MainThreadFrameStats& GetMainThreadFrameStats() {
  static MainThreadFrameStats stats;
  return stats;
}
inline void RecordMainThreadFrame(double milliseconds) {
  auto& stats = GetMainThreadFrameStats();
  stats.total_ns.fetch_add(static_cast<uint64_t>(milliseconds * 1000000.0),
                           std::memory_order_relaxed);
  stats.frames.fetch_add(1, std::memory_order_relaxed);
}
inline void RecordGpuFrame(double milliseconds) {
  auto& stats = GetPresentStats();
  stats.generated.fetch_add(static_cast<uint64_t>(milliseconds * 1000000.0),
                            std::memory_order_relaxed);
  stats.shown.fetch_add(1, std::memory_order_relaxed);
}
}  // namespace rex::perf
