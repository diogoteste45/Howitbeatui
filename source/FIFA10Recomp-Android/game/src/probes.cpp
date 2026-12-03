// Generic diagnostic probes for [[midasm_hook]]s (declared in game_hooks.h).
// Edit kNames to label probes; the hook placements live in fifadllzf_hooks.toml.
// Output: probe_trace.log next to the exe, only when FIFA10_PROBES=1.

#include "game_hooks.h"

#include <rex/platform.h>

#if REX_PLATFORM_ANDROID
// Diagnostic probes are intentionally inert in Android release builds. The
// hook points remain present so the game code and generated offsets stay the same.
#define DEFINE_PROBE(n) void Probe##n(PPCRegister&, PPCRegister&, PPCRegister&) {}
DEFINE_PROBE(0)
DEFINE_PROBE(1)
DEFINE_PROBE(2)
DEFINE_PROBE(3)
DEFINE_PROBE(4)
DEFINE_PROBE(5)
DEFINE_PROBE(6)
DEFINE_PROBE(7)
DEFINE_PROBE(8)
DEFINE_PROBE(9)
DEFINE_PROBE(10)
DEFINE_PROBE(11)
DEFINE_PROBE(12)
DEFINE_PROBE(13)
DEFINE_PROBE(14)
DEFINE_PROBE(15)
#undef DEFINE_PROBE
#else
#include <windows.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <unordered_set>

namespace {

constexpr uint64_t kGuestBase = 0x100000000ull;  // fixed by the SDK's guest arena mapping

const char* const kNames[16] = {
    "LoginStateConnect::Process state (r11=state, r3=this, r4=time)",
    "LoginStateIsp::Process log (r4=level, r5=msg, r11)",
    "LoginStateIsp NetConnStatus result (r3=result, r31=this, r30)",
    "LoginState*::Start (a=vtable of this: 823BB340 Connect, 823BB430 LoadIspAccountInfo?, 823BB534 Login, 823BB588 ?, 823BB5D8 Logout, 823BB62C ShowMaintenance, 823BB68C Unsuspend)",
    "NetConn state (r11=state, r31=this, r3)",
    "NetConn status store (r11=status fourcc, r31=this, r3)",
    "ConnectionManagerConcrete::StartLogin (r3=this, r4, r5)",
    "ConnectionManagerConcrete::Login (r3=this, r4, r5)",
    "LoginStateConnect::onBlazeStateChange (r3=this, r4, r5)",
    "LoginStateLogin log (r4=level, r5=msg, r11)",
    "LoginStateIsp::Start (r3=this)",
    "StartLogin server (r6=name, r7=port, r8=env)",
    "LoginStateCheckUser::Process log (r4=level, r5=msg, r11)",
    "LoginStateLoadConfig::Process log (r4=level, r5=msg, r11)",
    "LoginStateCheckUser::Start (r3=this)",
    "UI lookup sub_836C8098 (r3=this, r4=name, r5)",
};

bool Enabled() {
  static const bool on = [] {
    const char* e = std::getenv("FIFA10_PROBES");
    return e && *e && *e != '0';
  }();
  return on;
}

bool Readable(uint32_t guest, size_t n) {
  if (guest < 0x10000) return false;
  MEMORY_BASIC_INFORMATION mbi{};
  if (!VirtualQuery(reinterpret_cast<void*>(kGuestBase + guest), &mbi, sizeof(mbi))) return false;
  if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return false;
  uintptr_t end = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
  return kGuestBase + guest + n <= end;
}

// Formats a register: hex, plus a fourcc if printable, plus the guest string it points at.
std::string Describe(uint32_t v) {
  char buf[64];
  std::snprintf(buf, sizeof(buf), "%08X", v);
  std::string s = buf;
  char cc[5] = {char(v >> 24), char(v >> 16), char(v >> 8), char(v), 0};
  bool fourcc = true;
  for (int i = 0; i < 4; ++i) fourcc &= (cc[i] >= 32 && cc[i] < 127);
  if (fourcc) s += std::string(" '") + cc + "'";
  if (Readable(v, 4)) {
    const char* p = reinterpret_cast<const char*>(kGuestBase + v);
    std::string str;
    for (int i = 0; i < 160 && Readable(v + i, 1); ++i) {
      char ch = p[i];
      if (!ch) break;
      if (ch < 32 || ch >= 127) { str.clear(); break; }
      str += ch;
    }
    if (str.size() >= 4) s += " \"" + str + "\"";
  }
  return s;
}

void Log(int id, uint32_t a, uint32_t b, uint32_t c) {
  if (!Enabled()) return;
  static CRITICAL_SECTION lock = [] {
    CRITICAL_SECTION cs;
    InitializeCriticalSection(&cs);
    return cs;
  }();
  // Log each distinct (a, b, c) combination once per probe (capped), so probes on hot
  // functions called with alternating arguments do not flood the log.
  static std::unordered_set<uint64_t> seen[16];
  const uint64_t key = (uint64_t(a) * 0x9E3779B97F4A7C15ull) ^ (uint64_t(b) << 21) ^ (uint64_t(b) >> 11) ^
                       (uint64_t(c) * 0xC2B2AE3D27D4EB4Full);
  EnterCriticalSection(&lock);
  // Hot probes (NetConn state/status, called every frame) log each distinct value once;
  // all others log every hit, capped per probe.
  static int count[16];
  const bool hot = id == 4 || id == 5 || id == 15;
  const bool log = hot ? (seen[id].size() < 4096 && seen[id].insert(key).second) : (count[id]++ < 400);
  if (log) {
    FILE* out = nullptr;
    fopen_s(&out, "probe_trace.log", "a");
    if (out) {
      fprintf(out, "[%llu ms] pid=%lu tid=%lu P%d %s\n    a=%s\n    b=%s\n    c=%s\n", GetTickCount64(),
              GetCurrentProcessId(), GetCurrentThreadId(), id, kNames[id], Describe(a).c_str(), Describe(b).c_str(),
              Describe(c).c_str());
      fclose(out);
    }
  }
  LeaveCriticalSection(&lock);
}

}  // namespace

#define DEFINE_PROBE(n) \
  void Probe##n(PPCRegister& a, PPCRegister& b, PPCRegister& c) { Log(n, a.u32, b.u32, c.u32); }
DEFINE_PROBE(0)
DEFINE_PROBE(1)
DEFINE_PROBE(2)
// Probe3: logs the vtable of the object in r3 (identifies the class) instead of r3 itself.
void Probe3(PPCRegister& a, PPCRegister& b, PPCRegister& c) {
  uint32_t vt = 0;
  if (Readable(a.u32, 4)) vt = _byteswap_ulong(*reinterpret_cast<const uint32_t*>(kGuestBase + a.u32));
  Log(3, vt, b.u32, c.u32);
}
DEFINE_PROBE(4)
DEFINE_PROBE(5)
DEFINE_PROBE(6)
DEFINE_PROBE(7)
DEFINE_PROBE(8)
DEFINE_PROBE(9)
DEFINE_PROBE(10)
DEFINE_PROBE(11)
DEFINE_PROBE(12)
DEFINE_PROBE(13)
DEFINE_PROBE(14)
DEFINE_PROBE(15)

#endif  // REX_PLATFORM_ANDROID
