// PC SETTINGS as the last tab of the title's GAME SETTINGS screen, with the PC options as its own
// rows (Resolution, Display Mode, ... Restart Game), drawn and edited by the title's screen itself.
//
// The screen (data1.big: ui/external/ion_sports07/screens/misc/gamesettings.big and
// ui/game/screens/settings/gamesettingdata.big, EA Apt movies) gets its tabs, their names, their rows
// and each row's text, choices and value from script natives (ION_Settings.GetCategoriesIDs /
// GetCategoryNames / GetCategorySettingsIDs / GetSettingDescription / GetChoiceListIDs /
// GetChoiceListDisplayStrings / Get/Set/GetDefaultSettingValue), which call the settings backend
// (the object at 0x83A2B844, vtable 0x823FDAB8). Each backend method fills a script value object
// through its vtable: lists +4 size (a no-op) and +8 element i; a description +16 member (name,
// text); a value +12 (value). A written value is read from its object with +12. Strings are plain
// byte strings.
//
// These overrides (the generated functions are weak aliases: a definition here replaces them, and
// __imp__sub_* is the original) add the PC tabs (kPcTabs) to every list of tabs, name them, and
// answer for their rows (setting ids kPcSettingBase + row) from rexruntime's PC settings
// (xam_ui.cpp: PcRow*). A row's description object starts as a real on/off setting's
// (IntroSequence), so the control type and the fields the screen expects are the title's own; the
// title and description text are then replaced. Nothing is written to the title's own settings.

#include <rex/ppc.h>
#include <rex/logging.h>

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace rex::kernel::xam {
int PcRowCount();
const char* PcRowLabel(int row);
const char* PcRowDescription(int row);
int PcRowChoiceCount(int row);
const char* PcRowChoice(int row, int choice);
int PcRowValue(int row);
void PcRowSet(int row, int value);
}  // namespace rex::kernel::xam
namespace pc = rex::kernel::xam;

extern "C" REX_FUNC(__imp__sub_82B15BB0);  // categories of a mode (this, mode, out)
extern "C" REX_FUNC(__imp__sub_82B15F60);  // category names (this, mode, out[category])
extern "C" REX_FUNC(__imp__sub_82B16310);  // settings of a category (this, mode, category, out)
extern "C" REX_FUNC(__imp__sub_82B15528);  // setting description (this, category, setting, out)
extern "C" REX_FUNC(__imp__sub_82B6F338);  // choice ids (this, category, setting, out)
extern "C" REX_FUNC(__imp__sub_82B701D0);  // choice labels (this, category, setting, out)
extern "C" REX_FUNC(__imp__sub_82B154B0);  // default value (this, category, setting, out)
extern "C" REX_FUNC(__imp__sub_82B4AE18);  // current value (this, category, setting, out)
extern "C" REX_FUNC(__imp__sub_82B4AF40);  // set value (this, category, setting, value)
extern "C" REX_FUNC(__imp__sub_82B17618);  // settings image (this, mode, category, setting, value, out)

namespace {

// Tabs of at most five rows: the screen shows five, and a longer list scrolls, which takes L1/R1 for
// paging, so the player could not leave the tab (the title's own tabs never scroll here).
constexpr uint32_t kPcCategoryFirst = 24;  // unused by the title (its categories are 0..20)
struct PcTab {
  const char* name;
  int count;
  int rows[5];  // PcRow indices (rexruntime's option order)
};
// (Restart Game is option 11; its second appearance is listed as 12, a setting id of its own, since
// the screen keys rows by setting id.)
constexpr int kRestartRow = 11, kRestartRowCopy = 12;
constexpr PcTab kPcTabs[] = {
    {"DISPLAY", 5, {0, 1, 10, 6, kRestartRow}},  // Resolution, Display Mode, Aspect Ratio, Button Prompts, Restart
    {"GRAPHICS", 4, {7, 8, 9, kRestartRowCopy}},  // Renderer, Upscaler, Upscaler Quality, Restart
    {"PERFORMANCE", 4, {4, 5, 2, 3}},             // Frame Rate, V-Sync, Anti-Aliasing, Anisotropic Filtering
};
constexpr uint32_t kPcTabCount = sizeof(kPcTabs) / sizeof(kPcTabs[0]);
const PcTab* TabFor(uint32_t category) {
  return category >= kPcCategoryFirst && category < kPcCategoryFirst + kPcTabCount ? &kPcTabs[category - kPcCategoryFirst]
                                                                                    : nullptr;
}
constexpr uint32_t kPcSettingBase = 200;   // + PcRow index; the title's settings are 0..69
constexpr uint32_t kBorrowedCategory = 3;  // VISUAL
constexpr uint32_t kBorrowedSetting = 27;  // IntroSequence: an on/off toggle
constexpr uint32_t kModeJumpTable = 0x823FC838;    // sub_82B15BB0's case byte per mode (0..21)
constexpr uint32_t kNameTitle = 0x823F22C4;        // "title" (.rdata)
constexpr uint32_t kNameDescription = 0x823F2290;  // "description" (.rdata)

uint32_t Load32(uint8_t* base, uint32_t a) {
  uint32_t v;
  std::memcpy(&v, base + a, 4);
  return __builtin_bswap32(v);
}

// Calls the object's virtual method at vtable offset `off` with r4, r5.
void CallVirtual(PPCContext& ctx, uint8_t* base, uint32_t obj, uint32_t off, uint64_t r4, uint64_t r5) {
  const uint32_t fn = Load32(base, Load32(base, obj) + off);
  ctx.r3.u64 = obj;
  ctx.r4.u64 = r4;
  ctx.r5.u64 = r5;
  rex::runtime::ResolveIndirectFunction(fn)(ctx, base);
}

// A byte string on the guest stack for the duration of one call (the callee copies it).
class GuestText {
 public:
  GuestText(PPCContext& ctx, uint8_t* base, const char* text) : ctx_(ctx), saved_(ctx.r1.u32) {
    const uint32_t len = uint32_t(std::strlen(text)) + 1;
    addr_ = (saved_ - 64 - len) & ~15u;
    std::memcpy(base + addr_, text, len);
    ctx.r1.u64 = (addr_ - 128) & ~15u;  // the callee's frames go below the text
  }
  ~GuestText() { ctx_.r1.u64 = saved_; }
  uint32_t addr() const { return addr_; }

 private:
  PPCContext& ctx_;
  uint32_t saved_;
  uint32_t addr_;
};

void SetText(PPCContext& ctx, uint8_t* base, uint32_t obj, uint32_t off, uint64_t key, const char* text) {
  GuestText t(ctx, base, text);
  CallVirtual(ctx, base, obj, off, key, t.addr());
}

// FIFA10_TRACE_SETTINGS=1: log the settings backend calls (the first 3000).
bool Tracing() {
  static const bool on = [] {
    const char* v = std::getenv("FIFA10_TRACE_SETTINGS");
    return v && *v == '1';
  }();
  return on;
}
void Trace(const char* what, PPCContext& ctx) {
  static std::atomic<int> n{0};
  if (Tracing() && n.fetch_add(1) < 3000)
    REXLOG_INFO("[settings] {} r4={} r5={} r6={:08X} r7={}", what, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32);
}

// Our row for a (category, setting) pair, else -1.
// (By the setting alone: the description and choice-list calls pass the screen's mode, not the
// category, in r4. The title's settings are 0..69, so 200+ is only ever ours.)
int PcRow(PPCContext& ctx) {
  int row = int(ctx.r5.u32) - int(kPcSettingBase);
  if (row == kRestartRowCopy) row = kRestartRow;
  return row >= 0 && row < pc::PcRowCount() ? row : -1;
}

// Number of categories sub_82B15BB0 writes for a mode (its jump table's case -> count).
uint32_t CategoryCount(uint8_t* base, uint32_t mode) {
  if (mode > 21) return 2;
  switch (base[kModeJumpTable + mode]) {
    case 0x00: return 7;
    case 0x33: return 5;
    case 0x58: return 3;
    case 0x6F: return 4;
    case 0x8D: return 6;
    case 0xB9: return 4;
    default: return 2;
  }
}

}  // namespace

// Tabs: the title's, then PC SETTINGS.
extern "C" REX_FUNC(sub_82B15BB0) {
  Trace("categories", ctx);
  const uint32_t mode = ctx.r4.u32, out = ctx.r5.u32;
  __imp__sub_82B15BB0(ctx, base);
  const uint32_t n = CategoryCount(base, mode);
  for (uint32_t t = 0; t < kPcTabCount; ++t) CallVirtual(ctx, base, out, 8, n + t, kPcCategoryFirst + t);
}

// Tab names (indexed by category).
extern "C" REX_FUNC(sub_82B15F60) {
  Trace("names", ctx);
  const uint32_t out = ctx.r5.u32;
  __imp__sub_82B15F60(ctx, base);
  for (uint32_t t = 0; t < kPcTabCount; ++t) SetText(ctx, base, out, 8, kPcCategoryFirst + t, kPcTabs[t].name);
}

// The rows of a tab.
extern "C" REX_FUNC(sub_82B16310) {
  Trace("rows", ctx);
  const PcTab* tab = TabFor(ctx.r5.u32);
  if (!tab) return __imp__sub_82B16310(ctx, base);
  const uint32_t out = ctx.r6.u32;
  CallVirtual(ctx, base, out, 4, tab->count, 0);
  for (int i = 0; i < tab->count; ++i) CallVirtual(ctx, base, out, 8, i, kPcSettingBase + tab->rows[i]);
}

// A row's title and description.
extern "C" REX_FUNC(sub_82B15528) {
  Trace("description", ctx);
  const int row = PcRow(ctx);
  if (row < 0) return __imp__sub_82B15528(ctx, base);
  const uint32_t out = ctx.r6.u32;
  ctx.r4.u64 = kBorrowedCategory;
  ctx.r5.u64 = kBorrowedSetting;
  __imp__sub_82B15528(ctx, base);
  SetText(ctx, base, out, 16, kNameTitle, pc::PcRowLabel(row));
  SetText(ctx, base, out, 16, kNameDescription, pc::PcRowDescription(row));
}

// A row's choices: ids 0..n-1 and their labels.
extern "C" REX_FUNC(sub_82B6F338) {
  Trace("choice-ids", ctx);
  const int row = PcRow(ctx);
  if (row < 0) return __imp__sub_82B6F338(ctx, base);
  const uint32_t out = ctx.r6.u32;
  const int n = pc::PcRowChoiceCount(row);
  CallVirtual(ctx, base, out, 4, n, 0);
  for (int i = 0; i < n; ++i) CallVirtual(ctx, base, out, 8, i, i);
}

extern "C" REX_FUNC(sub_82B701D0) {
  Trace("choice-labels", ctx);
  const int row = PcRow(ctx);
  if (row < 0) return __imp__sub_82B701D0(ctx, base);
  const uint32_t out = ctx.r6.u32;
  const int n = pc::PcRowChoiceCount(row);
  CallVirtual(ctx, base, out, 4, n, 0);
  for (int i = 0; i < n; ++i) SetText(ctx, base, out, 8, i, pc::PcRowChoice(row, i));
}

// The "default" of a row is its current value: RESTORE DEFAULTS leaves the PC options alone.
extern "C" REX_FUNC(sub_82B154B0) {
  Trace("default", ctx);
  const int row = PcRow(ctx);
  if (row < 0) return __imp__sub_82B154B0(ctx, base);
  CallVirtual(ctx, base, ctx.r6.u32, 12, pc::PcRowValue(row), 0);
}

extern "C" REX_FUNC(sub_82B4AE18) {
  Trace("get", ctx);
  const int row = PcRow(ctx);
  if (row < 0) return __imp__sub_82B4AE18(ctx, base);
  CallVirtual(ctx, base, ctx.r6.u32, 12, pc::PcRowValue(row), 0);
}

// The picture shown for a row (stadium, ball, camera...): reads the settings table at the setting's
// index, which for our ids is past its end (strings read as pointers: the screen crashed). Ours get
// the borrowed setting's (none).
extern "C" REX_FUNC(sub_82B17618) {
  Trace("image", ctx);
  if (TabFor(ctx.r5.u32) || ctx.r6.u32 >= kPcSettingBase) {
    ctx.r5.u64 = kBorrowedCategory;
    ctx.r6.u64 = kBorrowedSetting;
    ctx.r7.u64 = 0;
  }
  __imp__sub_82B17618(ctx, base);
}

extern "C" REX_FUNC(sub_82B4AF40) {
  Trace("set", ctx);
  const int row = PcRow(ctx);
  if (row < 0) return __imp__sub_82B4AF40(ctx, base);
  const uint32_t value_obj = ctx.r6.u32;
  CallVirtual(ctx, base, value_obj, 12, 0, 0);
  const int value = int(ctx.r3.u32);
  if (Tracing()) REXLOG_INFO("[settings] set row {} = {} (was {})", row, value, pc::PcRowValue(row));
  pc::PcRowSet(row, value);
}
