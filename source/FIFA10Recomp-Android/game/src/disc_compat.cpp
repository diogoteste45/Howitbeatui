// European FIFA 10 discs on this recompilation of the USA disc.
//
// FIFA 10 (Europe) comes as three discs: En/Pl/Ru, Fr/De/It and Es/Cs/Hu (data/loc/locale.big
// holds those three languages, data5.big their commentary). Their default.xex and fifadllzf.xex are
// the USA disc's build (Sep 5 2009) compiled a few hours later: every section is byte for byte the
// same except build stamps in fifadllzf's .rdata, the __TIME__ strings of a few files and the PE
// debug directory's time stamp and PDB id. So the recompiled code runs them as it is.
//
// One of those __TIME__ strings matters: the online code builds its matchup hash from it
// (sub_82CFBE08: the ONLINE/MATCHUPHASH setting, else the bytes of "hh:mm:ss" at 0x82424E20), and the
// hash keeps players with different builds apart. When the game module starts (its entry point,
// xstart: before any of its code runs), the stamps are therefore set to the USA disc's, so every disc
// is the same build to the game, and players of all four discs can play each other online.

#include <rex/ppc.h>
#include <rex/logging.h>

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <cstring>

extern "C" REX_FUNC(__imp__xstart);

namespace {

// fifadllzf's .rdata (0x82300600 ..): where the discs differ, and the USA disc's bytes.
struct Stamp {
  uint32_t addr;
  const char* usa;   // "hh:mm:ss"
};
constexpr Stamp kTimes[] = {
    {0x82396E0F, "05:56:15"}, {0x8239AEC0, "05:56:15"}, {0x823A43C7, "05:56:15"},
    {0x82424E20, "05:54:07"},   // the matchup hash's
    {0x8242D8C4, "05:53:50"}, {0x8244CFE4, "05:53:51"},
};
constexpr uint32_t kDebugTimeStamp = 0x82300B04;   // IMAGE_DEBUG_DIRECTORY.TimeDateStamp
constexpr uint8_t kUsaDebugTimeStamp[4] = {0x8E, 0x60, 0xA2, 0x4A};
constexpr uint32_t kPdbId = 0x825E1FD4;            // the GUID after "RSDS"
constexpr uint8_t kUsaPdbId[16] = {0xF4, 0x7E, 0x1F, 0x5E, 0xD1, 0xFE, 0xF4, 0x41,
                                   0x8C, 0xAC, 0xBE, 0x41, 0xC1, 0xA1, 0xEB, 0x66};

bool IsTime(const uint8_t* p) {
  auto digit = [](uint8_t c) { return c >= '0' && c <= '9'; };
  return digit(p[0]) && digit(p[1]) && p[2] == ':' && digit(p[3]) && digit(p[4]) && p[5] == ':' &&
         digit(p[6]) && digit(p[7]);
}

// The game build these stamps belong to: the same 2009 build (a different game or version is left alone).
bool SameBuild(const uint8_t* base) {
  for (const auto& t : kTimes)
    if (!IsTime(base + t.addr)) return false;
  return std::memcmp(base + kPdbId - 4, "RSDS", 4) == 0 && base[kDebugTimeStamp + 3] == 0x4A &&
         std::memcmp(base + 0x82424E20 - 20, "ONLINE/MATCHUPHASH", 18) == 0;
}

// Writes into the module's read-only data (the pages are made writable for the copy).
int Put(uint8_t* base, uint32_t addr, const void* bytes, size_t len) {
  uint8_t* host = base + addr;
  if (std::memcmp(host, bytes, len) == 0) return 0;
  DWORD old = 0;
  if (!VirtualProtect(host, len, PAGE_READWRITE, &old)) return 0;
  std::memcpy(host, bytes, len);
  VirtualProtect(host, len, old, &old);
  return 1;
}

std::atomic<bool> g_done{false};

}  // namespace

// fifadllzf.xex's entry point (DllMain): runs when default.xex loads the module, before its code.
extern "C" REX_FUNC(xstart) {
  if (!g_done.exchange(true)) {
    if (!SameBuild(base)) {
      REXLOG_WARN("[disc] game module: not the known FIFA 10 build, build stamps left as they are");
    } else {
      int changed = 0;
      for (const auto& t : kTimes) changed += Put(base, t.addr, t.usa, 8);
      changed += Put(base, kDebugTimeStamp, kUsaDebugTimeStamp, sizeof(kUsaDebugTimeStamp));
      changed += Put(base, kPdbId, kUsaPdbId, sizeof(kUsaPdbId));
      if (changed)
        REXLOG_INFO("[disc] European disc: {} build stamps set to the USA disc's (online play with every disc)", changed);
      else
        REXLOG_INFO("[disc] USA disc build");
    }
  }
  __imp__xstart(ctx, base);
}
