// Debug helpers (Windows): symbolized host stacks for access violations and an optional
// hardware write-watch on a guest address. Generated guest functions are named
// sub_XXXXXXXX, so the stacks show which guest code ran.
//
// Write-watch: set FIFA10_WATCH="<global_ptr>:<offset>" (hex), e.g. 83A31A38:64. A helper thread
// waits until the guest word at <global_ptr> is non-null, then watches <ptr>+<offset> in all threads.

#pragma once

#include <windows.h>
#include <dbghelp.h>
#include <tlhelp32.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <unordered_set>

#pragma comment(lib, "dbghelp.lib")

namespace fifa10 {

constexpr uintptr_t kGuestBase = 0x100000000ull;  // fixed by the SDK's guest arena mapping

inline std::atomic<uintptr_t> g_watch_host_addr{0};
inline thread_local bool t_in_probe = false;

inline bool EnsureSymbols() {
  static HANDLE process = GetCurrentProcess();
  static bool ready = (SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME), SymInitialize(process, nullptr, TRUE));
  return ready;
}

inline void DumpStack(FILE* out, CONTEXT* from) {
  HANDLE process = GetCurrentProcess();
  bool symbols = EnsureSymbols();
  void* frames[48];
  USHORT count = RtlCaptureStackBackTrace(0, 48, frames, nullptr);
  (void)from;
  alignas(SYMBOL_INFO) char buffer[sizeof(SYMBOL_INFO) + 256];
  for (USHORT i = 0; i < count; ++i) {
    auto* symbol = reinterpret_cast<SYMBOL_INFO*>(buffer);
    symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
    symbol->MaxNameLen = 255;
    DWORD64 displacement = 0;
    if (symbols && SymFromAddr(process, reinterpret_cast<DWORD64>(frames[i]), &displacement, symbol)) {
      fprintf(out, "  #%02u %s+0x%llx\n", i, symbol->Name, displacement);
    } else {
      fprintf(out, "  #%02u %p\n", i, frames[i]);
    }
  }
}

// Committed host regions backing guest 0x00000000-0x40000000 (the title's 4 KB virtual heap).
inline void DumpGuestLowMap(FILE* out) {
  fprintf(out, "--- committed guest regions below 0x40000000\n");
  uintptr_t p = kGuestBase;
  int lines = 0;
  while (p < kGuestBase + 0x40000000ull && lines < 64) {
    MEMORY_BASIC_INFORMATION mbi{};
    if (!VirtualQuery(reinterpret_cast<void*>(p), &mbi, sizeof(mbi))) break;
    uintptr_t end = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    if (mbi.State == MEM_COMMIT) {
      fprintf(out, "  %08llX-%08llX protect=%lX\n",
              static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(mbi.BaseAddress) - kGuestBase),
              static_cast<unsigned long long>(end - kGuestBase), mbi.Protect);
      ++lines;
    }
    p = end;
  }
}

inline void DumpOtherThreads(FILE* out) {
  HANDLE process = GetCurrentProcess();
  if (!EnsureSymbols()) {
    return;
  }
  HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
  if (snapshot == INVALID_HANDLE_VALUE) {
    return;
  }
  THREADENTRY32 entry{sizeof(entry)};
  for (BOOL ok = Thread32First(snapshot, &entry); ok; ok = Thread32Next(snapshot, &entry)) {
    if (entry.th32OwnerProcessID != GetCurrentProcessId() || entry.th32ThreadID == GetCurrentThreadId()) {
      continue;
    }
    HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, entry.th32ThreadID);
    if (!thread) {
      continue;
    }
    if (SuspendThread(thread) != static_cast<DWORD>(-1)) {
      CONTEXT ctx{};
      ctx.ContextFlags = CONTEXT_FULL;
      if (GetThreadContext(thread, &ctx)) {
        fprintf(out, "--- thread %lu\n", entry.th32ThreadID);
        STACKFRAME64 frame{};
        frame.AddrPC = {ctx.Rip, 0, AddrModeFlat};
        frame.AddrFrame = {ctx.Rbp, 0, AddrModeFlat};
        frame.AddrStack = {ctx.Rsp, 0, AddrModeFlat};
        alignas(SYMBOL_INFO) char buffer[sizeof(SYMBOL_INFO) + 256];
        bool guest_seen = false;
        for (int depth = 0; depth < 40; ++depth) {
          if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, process, thread, &frame, &ctx, nullptr,
                           SymFunctionTableAccess64, SymGetModuleBase64, nullptr) ||
              !frame.AddrPC.Offset) {
            break;
          }
          auto* symbol = reinterpret_cast<SYMBOL_INFO*>(buffer);
          symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
          symbol->MaxNameLen = 255;
          DWORD64 displacement = 0;
          if (SymFromAddr(process, frame.AddrPC.Offset, &displacement, symbol)) {
            if (strstr(symbol->Name, "sub_")) {
              guest_seen = true;
            }
            fprintf(out, "  #%02d %s+0x%llx\n", depth, symbol->Name, displacement);
          } else {
            fprintf(out, "  #%02d %p\n", depth, reinterpret_cast<void*>(frame.AddrPC.Offset));
          }
        }
        (void)guest_seen;
      }
      ResumeThread(thread);
    }
    CloseHandle(thread);
  }
  CloseHandle(snapshot);
}

inline LONG WINAPI TracerHandler(EXCEPTION_POINTERS* info) {
  static std::atomic<int> reports{0};
  const auto* rec = info->ExceptionRecord;
  if (t_in_probe) {
    return EXCEPTION_CONTINUE_SEARCH;
  }
  bool is_watch = rec->ExceptionCode == EXCEPTION_SINGLE_STEP && (info->ContextRecord->Dr6 & 1);
  if (!is_watch && rec->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) {
    return EXCEPTION_CONTINUE_SEARCH;
  }
  if (reports.load() >= 40) {
    if (is_watch) {
      info->ContextRecord->Dr6 = 0;
      return EXCEPTION_CONTINUE_EXECUTION;
    }
    return EXCEPTION_CONTINUE_SEARCH;
  }
  int index = reports.fetch_add(1);

  FILE* out = nullptr;
  fopen_s(&out, "crash_trace.log", "a");
  if (!out) {
    return EXCEPTION_CONTINUE_SEARCH;
  }
  if (is_watch) {
    uint32_t value = _byteswap_ulong(*reinterpret_cast<volatile uint32_t*>(g_watch_host_addr.load()));
    fprintf(out, "=== watch hit #%d: guest write, value now 0x%08X (thread %lu)\n", index, value,
            GetCurrentThreadId());
    info->ContextRecord->Dr6 = 0;
  } else {
    fprintf(out, "=== access violation #%d: %s of host %p (thread %lu)\n", index,
            rec->ExceptionInformation[0] == 1 ? "write" : "read",
            reinterpret_cast<void*>(rec->ExceptionInformation[1]), GetCurrentThreadId());
  }
  DumpStack(out, info->ContextRecord);
  if (!is_watch && index == 0) {
    DumpGuestLowMap(out);
    DumpOtherThreads(out);
  }
  fclose(out);
  return is_watch ? EXCEPTION_CONTINUE_EXECUTION : EXCEPTION_CONTINUE_SEARCH;
}

inline bool ReadGuestU32(uint32_t guest, uint32_t* value) {
  MEMORY_BASIC_INFORMATION mbi{};
  if (!VirtualQuery(reinterpret_cast<void*>(kGuestBase + guest), &mbi, sizeof(mbi)) ||
      mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) {
    return false;
  }
  *value = _byteswap_ulong(*reinterpret_cast<volatile uint32_t*>(kGuestBase + guest));
  return true;
}

inline DWORD WINAPI WatchThread(LPVOID param) {
  auto* spec = static_cast<std::pair<uint32_t, uint32_t>*>(param);
  const DWORD self = GetCurrentThreadId();
  std::unordered_set<DWORD> armed;
  for (;;) {
    Sleep(2);
    if (!g_watch_host_addr.load()) {
      uint32_t ptr = 0;
      if (ReadGuestU32(spec->first, &ptr) && ptr) {
        g_watch_host_addr.store(kGuestBase + ptr + spec->second);
      }
      continue;
    }
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
      continue;
    }
    THREADENTRY32 entry{sizeof(entry)};
    for (BOOL ok = Thread32First(snapshot, &entry); ok; ok = Thread32Next(snapshot, &entry)) {
      if (entry.th32OwnerProcessID != GetCurrentProcessId() || entry.th32ThreadID == self ||
          armed.count(entry.th32ThreadID)) {
        continue;
      }
      HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT, FALSE,
                                 entry.th32ThreadID);
      if (!thread) {
        continue;
      }
      if (SuspendThread(thread) != static_cast<DWORD>(-1)) {
        CONTEXT ctx{};
        ctx.ContextFlags = CONTEXT_DEBUG_REGISTERS;
        if (GetThreadContext(thread, &ctx)) {
          ctx.Dr0 = g_watch_host_addr.load();
          ctx.Dr7 |= 1ull | (1ull << 16) | (3ull << 18);  // local enable, write, 4 bytes
          SetThreadContext(thread, &ctx);
          armed.insert(entry.th32ThreadID);
        }
        ResumeThread(thread);
      }
      CloseHandle(thread);
    }
    CloseHandle(snapshot);
  }
}

inline void InstallAccessViolationTracer() {
  AddVectoredExceptionHandler(1, TracerHandler);
  if (const char* env = std::getenv("FIFA10_WATCH")) {
    static std::pair<uint32_t, uint32_t> spec;
    if (sscanf_s(env, "%x:%x", &spec.first, &spec.second) == 2) {
      CreateThread(nullptr, 0, WatchThread, &spec, 0, nullptr);
    }
  }
}

}  // namespace fifa10
