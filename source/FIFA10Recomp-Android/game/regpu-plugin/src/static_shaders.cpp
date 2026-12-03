// FIFA 10's shaders for ReGPU's first boot (see static_shaders.h).
//
// Where FIFA 10 keeps its shaders:
//   - data0.big (BIG4) holds data/fifarna/shader.big and shaderboot.big: BIG4 archives of the game's
//     effects (.fxo), stored "chunkzip" (tools/chunkzip.py). Each effect holds Xbox 360 shader
//     containers: magic 0x102A1100 (pixel) / 0x102A1101 (vertex), u32 [1] = offset of the data blob,
//     u32 [6] = offset of the program info, whose first two u32 are the microcode's offset in the
//     blob and its size in bytes. ~380 shaders.
//   - the executables' .rdata (the UI, movie and D3D runtime shaders): the same containers, read from
//     the loaded images in guest memory (the files themselves are encrypted). ~80 more.
// Each is trimmed as ReGPU trims a shader the game loads (ucode::UsedDwords), so the hashes match.
// The vertex shaders FIFA patches at load (per vertex declaration) come back through the seed's "V"
// lines, which ReGPU rebuilds from these.
#include "static_shaders.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <fstream>
#include <mutex>
#include <string>
#include <unordered_set>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <rex/logging.h>
#include <rex/system/kernel_state.h>
#include <rex/system/user_module.h>
#include <rex/system/xex_module.h>
#include <rex/system/xmemory.h>

#include "gpu/ucode.h"  // ReGPU's UsedDwords

// stb_image's zlib decoder (chunkzip chunks are zlib streams); static: no clash with other copies.
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#include "stb_image.h"

namespace fifa10 {
namespace {

rex::memory::Memory* g_memory = nullptr;
rex::system::KernelState* g_kernel = nullptr;
std::filesystem::path g_gameDir, g_seedFile;

uint32_t Be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
uint32_t Le32(const uint8_t* p) { return uint32_t(p[3]) << 24 | uint32_t(p[2]) << 16 | uint32_t(p[1]) << 8 | p[0]; }
uint16_t Le16(const uint8_t* p) { return uint16_t(p[1] << 8 | p[0]); }

uint64_t Fnv(const void* data, size_t bytes) {
  uint64_t h = 0xCBF29CE484222325ull;
  const auto* b = static_cast<const uint8_t*>(data);
  for (size_t i = 0; i < bytes; i++) h = (h ^ b[i]) * 0x100000001B3ull;
  return h;
}

struct Collector {
  std::vector<regpu::ScannedShader> shaders;
  std::unordered_set<uint64_t> seen;
  size_t containers = 0;

  // Every shader container in [buf, buf + size).
  void Scan(const uint8_t* buf, size_t size) {
    if (size < 0x40) return;
    for (size_t h = 0; h + 0x20 <= size; h += 4) {
      if (buf[h] != 0x10 || buf[h + 1] != 0x2A || buf[h + 2] != 0x11 || buf[h + 3] > 1) continue;
      const bool pixel = buf[h + 3] == 0;
      const uint64_t blob = h + uint64_t(Be32(buf + h + 4)), info = h + uint64_t(Be32(buf + h + 24));
      if (info + 8 > size || blob > size) continue;
      const uint32_t offset = Be32(buf + info), bytes = Be32(buf + info + 4);
      if (!bytes || bytes % 4 || bytes > 0x20000 || blob + offset + bytes > size) continue;
      containers++;
      std::vector<uint32_t> code(bytes / 4);
      std::memcpy(code.data(), buf + blob + offset, bytes);  // (as in guest memory: big-endian words)
      code.resize(ucode::UsedDwords(code.data(), uint32_t(code.size())));
      if (code.empty() || !seen.insert(Fnv(code.data(), code.size() * 4) ^ (pixel ? 1 : 0)).second) continue;
      shaders.push_back({pixel, std::move(code)});
    }
  }
};

std::vector<uint8_t> ReadFile(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary | std::ios::ate);
  if (!in) return {};
  std::vector<uint8_t> data(size_t(in.tellg()));
  in.seekg(0);
  in.read(reinterpret_cast<char*>(data.data()), std::streamsize(data.size()));
  return in ? data : std::vector<uint8_t>{};
}

// BIG4 / BIGF: "BIG4", u32le archive size, u32 count, u32 header size, then (u32 offset, u32 size,
// NUL-terminated name) per file, big-endian. Calls f(name, data, size) for each entry in bounds.
template <typename F>
void ForEachBigEntry(const uint8_t* data, size_t size, F&& f) {
  if (size < 16 || (std::memcmp(data, "BIG4", 4) && std::memcmp(data, "BIGF", 4))) return;
  const uint32_t count = Be32(data + 8);
  size_t pos = 16;
  for (uint32_t i = 0; i < count && pos + 9 <= size; i++) {
    const uint32_t offset = Be32(data + pos), bytes = Be32(data + pos + 4);
    pos += 8;
    const auto* name = reinterpret_cast<const char*>(data + pos);
    const size_t len = strnlen(name, size - pos);
    pos += len + 1;
    if (uint64_t(offset) + bytes <= size) f(std::string_view(name, len), data + offset, size_t(bytes));
  }
}

// chunkzip: "chunkzip", u32 total, u32 chunk size, then (u32 compressed size, zlib stream) per chunk.
std::vector<uint8_t> Unchunkzip(const uint8_t* data, size_t size) {
  if (size < 16 || std::memcmp(data, "chunkzip", 8)) return {};
  const uint32_t total = Be32(data + 8);
  std::vector<uint8_t> out(total);
  size_t pos = 16, written = 0;
  while (written < total && pos + 4 <= size) {
    const uint32_t n = Be32(data + pos);
    pos += 4;
    if (!n) continue;
    if (pos + n > size) return {};
    const int got = stbi_zlib_decode_buffer(reinterpret_cast<char*>(out.data() + written), int(total - written),
                                            reinterpret_cast<const char*>(data + pos), int(n));
    if (got <= 0) return {};
    written += size_t(got);
    pos += n;
  }
  if (written != total) return {};
  return out;
}

void ScanArchives(Collector& c) {
  // The player's own game files (the mods' data0.big copies change the menus, not the shaders).
  const std::filesystem::path path = g_gameDir / "data0.big";
  const std::vector<uint8_t> data0 = ReadFile(path);
  if (data0.empty()) {
    REXLOG_WARN("regpu: static shaders: can't read {}", path.string());
    return;
  }
  size_t archives = 0;
  ForEachBigEntry(data0.data(), data0.size(), [&](std::string_view name, const uint8_t* entry, size_t bytes) {
    if (name.rfind("data/fifarna/shader", 0) != 0 || name.size() < 4 || name.substr(name.size() - 4) != ".big") return;
    std::vector<uint8_t> inner = Unchunkzip(entry, bytes);
    if (inner.empty()) inner.assign(entry, entry + bytes);
    archives++;
    ForEachBigEntry(inner.data(), inner.size(),
                    [&](std::string_view, const uint8_t* fx, size_t fxBytes) { c.Scan(fx, fxBytes); });
  });
  REXLOG_INFO("regpu: static shaders: {} shader archive(s) in data0.big", archives);
}

// The loaded image's PE sections (headers little-endian, as any PE): scans the read-only data.
void ScanModule(Collector& c, rex::system::UserModule* module) {
  if (!module) return;
  const uint32_t base = module->xex_module()->base_address();
  const uint8_t* image = g_memory->TranslateVirtual<const uint8_t*>(base);
  if (!base || !image || image[0] != 'M' || image[1] != 'Z') return;
  const uint32_t pe = Le32(image + 0x3C);
  if (pe > 0x1000 || std::memcmp(image + pe, "PE\0\0", 4)) return;
  const uint16_t sections = Le16(image + pe + 6), optional = Le16(image + pe + 20);
  const uint8_t* table = image + pe + 24 + optional;
  for (uint16_t i = 0; i < sections && i < 96; i++) {
    const uint8_t* s = table + i * 40;
    const std::string name(reinterpret_cast<const char*>(s), strnlen(reinterpret_cast<const char*>(s), 8));
    if (name != ".rdata") continue;
    const uint32_t vsize = Le32(s + 8), rva = Le32(s + 12);
    if (!vsize || vsize > 0x4000000) continue;
    const size_t before = c.shaders.size();
    c.Scan(g_memory->TranslateVirtual<const uint8_t*>(base + rva), vsize);
    REXLOG_INFO("regpu: static shaders: {} {} at {:08X} ({} KB): {} shaders", module->name(), name, base + rva, vsize >> 10,
                c.shaders.size() - before);
  }
}

}  // namespace

void InitStaticShaders(rex::memory::Memory* memory, rex::system::KernelState* kernel, std::filesystem::path game_dir,
                       std::filesystem::path seed_file) {
  g_memory = memory;
  g_kernel = kernel;
  g_gameDir = std::move(game_dir);
  g_seedFile = std::move(seed_file);
}

std::vector<regpu::ScannedShader> StaticShaders() {
  const auto start = std::chrono::steady_clock::now();
  Collector c;
  ScanArchives(c);
  const size_t fromArchives = c.shaders.size();
  if (g_kernel) {
    ScanModule(c, g_kernel->GetExecutableModule().get());
    for (const char* name : {"fifadllzf.xex", "fifadllzf"}) {
      auto module = g_kernel->GetModule(name, true);
      if (module && module->module_type() == rex::system::XModule::ModuleType::kUserModule) {
        ScanModule(c, static_cast<rex::system::UserModule*>(module.get()));
        break;
      }
    }
  }
  REXLOG_INFO("regpu: static shaders: {} ({} from the archives, {} from the executables; {} containers) in {} ms",
              c.shaders.size(), fromArchives, c.shaders.size() - fromArchives, c.containers,
              std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count());
  return std::move(c.shaders);
}

const char* PipelineSeed() {
  static const std::string seed = [] {
    std::ifstream in(g_seedFile, std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    REXLOG_INFO("regpu: pipeline seed {}: {} bytes", g_seedFile.string(), text.size());
    return text;
  }();
  return seed.empty() ? nullptr : seed.c_str();
}

// The first-boot screen: FIFA-green, the step, a note that it happens once, and a progress bar.
bool BootScreen(const wchar_t* title, uint32_t done, uint32_t total, std::vector<uint8_t>& rgba) {
  constexpr int W = 1280, H = 720;
  static std::mutex mutex;
  std::lock_guard lock(mutex);
  static HDC dc = nullptr;
  static HBITMAP bitmap = nullptr;
  static uint32_t* pixels = nullptr;
  static HFONT big = nullptr, small = nullptr;
  if (!dc) {
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = W;
    bi.bmiHeader.biHeight = -H;  // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    dc = CreateCompatibleDC(nullptr);
    void* bits = nullptr;
    bitmap = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dc || !bitmap || !bits) return false;
    pixels = static_cast<uint32_t*>(bits);
    SelectObject(dc, bitmap);
    big = CreateFontW(-52, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    small = CreateFontW(-24, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
  }
  // background: a dark pitch-green vertical gradient (0x00RRGGBB in the DIB)
  for (int y = 0; y < H; y++) {
    const int t = y * 255 / (H - 1);
    const uint32_t r = 4 + t * 2 / 255, g = 34 - t * 22 / 255, b = 14 - t * 8 / 255;
    std::fill(pixels + size_t(y) * W, pixels + size_t(y + 1) * W, (r << 16) | (g << 8) | b);
  }
  SetBkMode(dc, TRANSPARENT);
  RECT r{0, 228, W, 300};
  SelectObject(dc, big);
  SetTextColor(dc, RGB(255, 255, 255));
  const std::wstring step = !std::wcscmp(title, L"BUILDING PIPELINES") ? L"Building graphics pipelines"
                            : !std::wcscmp(title, L"PREPARING SHADERS") ? L"Finding the game's shaders"
                                                                        : L"Compiling shaders";
  DrawTextW(dc, step.c_str(), -1, &r, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
  SelectObject(dc, small);
  SetTextColor(dc, RGB(190, 214, 196));
  r = {0, 304, W, 340};
  DrawTextW(dc, L"First start only: later starts skip this.", -1, &r, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
  // progress bar
  const RECT bar{340, 400, 940, 420};
  HBRUSH back = CreateSolidBrush(RGB(20, 52, 30)), fill = CreateSolidBrush(RGB(120, 220, 90));
  FillRect(dc, &bar, back);
  if (total) {
    RECT f = bar;
    f.right = bar.left + LONG(int64_t(bar.right - bar.left) * std::min(done, total) / total);
    FillRect(dc, &f, fill);
    wchar_t text[64];
    swprintf(text, 64, L"%u / %u", std::min(done, total), total);
    r = {0, 430, W, 466};
    DrawTextW(dc, text, -1, &r, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
  }
  DeleteObject(back);
  DeleteObject(fill);
  GdiFlush();
  rgba.resize(size_t(W) * H * 4);
  for (size_t i = 0; i < size_t(W) * H; i++) {
    const uint32_t p = pixels[i];
    rgba[i * 4 + 0] = uint8_t(p >> 16);
    rgba[i * 4 + 1] = uint8_t(p >> 8);
    rgba[i * 4 + 2] = uint8_t(p);
    rgba[i * 4 + 3] = 255;
  }
  return true;
}

}  // namespace fifa10
