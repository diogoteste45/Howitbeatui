#include <android/log.h>

#include <dirent.h>
#include <fcntl.h>
#include <sched.h>
#include <pthread.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace {
constexpr char kTag[] = "FIFA10-CPU";
constexpr auto kScanInterval = std::chrono::seconds(2);

bool ReadSmallFile(const char* path, char* output, size_t capacity) {
  if (!output || capacity < 2) return false;
  const int fd = open(path, O_RDONLY | O_CLOEXEC);
  if (fd < 0) return false;
  ssize_t count = read(fd, output, capacity - 1);
  close(fd);
  if (count <= 0) return false;
  while (count > 0 && (output[count - 1] == '\n' || output[count - 1] == '\r')) {
    --count;
  }
  output[count] = '\0';
  return true;
}

bool ReadCpuValues(const char* relative_path, const cpu_set_t& allowed,
                   std::array<long, CPU_SETSIZE>& values) {
  long highest = -1;
  long lowest = -1;
  const long configured = sysconf(_SC_NPROCESSORS_CONF);
  const int count = configured > 0 ? std::min<long>(configured, CPU_SETSIZE) : CPU_SETSIZE;
  for (int cpu = 0; cpu < count; ++cpu) {
    values[cpu] = -1;
    if (!CPU_ISSET(cpu, &allowed)) continue;
    char path[128];
    char data[32];
    std::snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%d/%s", cpu, relative_path);
    if (!ReadSmallFile(path, data, sizeof(data))) continue;
    const long value = std::atol(data);
    if (value <= 0) continue;
    values[cpu] = value;
    highest = highest < 0 ? value : std::max(highest, value);
    lowest = lowest < 0 ? value : std::min(lowest, value);
  }
  return highest > lowest;
}

std::string CpuList(const cpu_set_t& mask) {
  std::string result;
  for (int cpu = 0; cpu < CPU_SETSIZE; ++cpu) {
    if (!CPU_ISSET(cpu, &mask)) continue;
    if (!result.empty()) result += ',';
    result += std::to_string(cpu);
  }
  return result;
}

class CpuAffinityWatcher {
 public:
  CpuAffinityWatcher() {
    if (!sched_getaffinity(0, sizeof(allowed_), &allowed_)) {
      std::array<long, CPU_SETSIZE> values{};
      const char* source = "cpu_capacity";
      if (!ReadCpuValues(source, allowed_, values)) {
        source = "cpufreq/cpuinfo_max_freq";
        if (!ReadCpuValues(source, allowed_, values)) {
          __android_log_print(ANDROID_LOG_INFO, kTag,
                              "CPU affinity unchanged: topology has no distinguishable clusters");
          return;
        }
      }
      long prime_value = -1;
      long next_value = -1;
      for (long value : values) prime_value = std::max(prime_value, value);
      for (long value : values) {
        if (value > 0 && value < prime_value) next_value = std::max(next_value, value);
      }
      CPU_ZERO(&prime_);
      CPU_ZERO(&gpu_);
      for (int cpu = 0; cpu < CPU_SETSIZE; ++cpu) {
        if (values[cpu] == prime_value) CPU_SET(cpu, &prime_);
        if (next_value > 0 && values[cpu] == next_value) CPU_SET(cpu, &gpu_);
      }
      enabled_ = CPU_COUNT(&prime_) > 0;
      __android_log_print(ANDROID_LOG_INFO, kTag,
                          "CPU topology source=%s prime={%s} gpu_commands={%s}", source,
                          CpuList(prime_).c_str(), CpuList(gpu_).c_str());
      if (next_value <= 0) {
        gpu_ = prime_;
        __android_log_print(ANDROID_LOG_WARN, kTag,
                            "No second CPU cluster found; GPU Commands shares prime cluster");
      }
    } else {
      __android_log_print(ANDROID_LOG_WARN, kTag,
                          "sched_getaffinity failed: %s", std::strerror(errno));
    }
    if (enabled_) worker_ = std::thread([this] { Run(); });
  }

  ~CpuAffinityWatcher() { Stop(); }

  void Stop() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      stopping_ = true;
    }
    condition_.notify_all();
    if (worker_.joinable()) worker_.join();
  }

 private:
  void ApplyForName(pid_t tid, const char* name, const cpu_set_t& target) {
    cpu_set_t current;
    if (sched_getaffinity(tid, sizeof(current), &current) == 0 && CPU_EQUAL(&current, &target)) return;
    if (sched_setaffinity(tid, sizeof(target), &target) != 0) {
      __android_log_print(ANDROID_LOG_WARN, kTag, "affinity failed thread=%s tid=%d target={%s}: %s",
                          name, tid, CpuList(target).c_str(), std::strerror(errno));
      return;
    }
    __android_log_print(ANDROID_LOG_INFO, kTag, "thread=%s tid=%d affinity={%s}",
                        name, tid, CpuList(target).c_str());
  }

  void Scan() {
    DIR* directory = opendir("/proc/self/task");
    if (!directory) return;
    while (const dirent* entry = readdir(directory)) {
      if (entry->d_name[0] < '0' || entry->d_name[0] > '9') continue;
      const pid_t tid = static_cast<pid_t>(std::atoi(entry->d_name));
      char path[96];
      char name[32];
      std::snprintf(path, sizeof(path), "/proc/self/task/%d/comm", tid);
      if (!ReadSmallFile(path, name, sizeof(name))) continue;
      if (std::strstr(name, "XThread") != nullptr) {
        if (std::strcmp(name, "Main XThread") == 0) {
          ApplyForName(tid, name, prime_);
        } else {
          __android_log_print(ANDROID_LOG_DEBUG, kTag,
                              "thread candidate name=%s tid=%d (not main title thread)", name, tid);
        }
      } else if (std::strcmp(name, "GPU Commands") == 0) {
        ApplyForName(tid, name, gpu_);
      }
    }
    closedir(directory);
  }

  void Run() {
    pthread_setname_np(pthread_self(), "FIFA affinity");
    while (true) {
      Scan();
      std::unique_lock<std::mutex> lock(mutex_);
      if (condition_.wait_for(lock, kScanInterval, [this] { return stopping_; })) return;
    }
  }

  cpu_set_t allowed_{};
  cpu_set_t prime_{};
  cpu_set_t gpu_{};
  bool enabled_ = false;
  bool stopping_ = false;
  std::mutex mutex_;
  std::condition_variable condition_;
  std::thread worker_;
};

std::unique_ptr<CpuAffinityWatcher> g_watcher;
}  // namespace

void StartAndroidCpuAffinity() {
  if (!g_watcher) g_watcher = std::make_unique<CpuAffinityWatcher>();
}

void StopAndroidCpuAffinity() {
  if (g_watcher) {
    g_watcher->Stop();
    g_watcher.reset();
  }
}
