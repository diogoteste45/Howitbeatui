#include "gpu/xenos/renut/renut_command_processor.h"
#include "gpu/xenos/xenos_graphics_driver_base.h"

#include "gpu/xenos/draw_state.h"
#include "gpu/xenos/physical_memory.h"
#include <rex/xenos/texture.h>

#include <xxhash.h>

#include <algorithm>

#include <mutex>
#include <bit>
#include <cstring>
#include <cmath>
#include <atomic>
#include <chrono>
#include <future>
#include <vector>
#include <filesystem>
#include <fstream>
#include <unordered_set>
#include <android/log.h>

#include <rex/logging.h>

#include "renut_engine/gpu/backend/video.h"
#include "renut_engine/gpu/backend/render_thread.h"
#include "renut_engine/gpu/d3d/d3d.h"
#include "renut_engine/gpu/guest/guest_records.h"
#include "renut_engine/gpu/guest/guest_memory.h"
#include "renut_engine/gpu/render/surfaces.h"
#include "renut_engine/gpu/render/textures.h"
#include "renut_engine/gpu/guest/resources.h"
#include "renut_engine/gpu/render/draw.h"
#include "renut_engine/gpu/render/pipeline.h"
#include "renut_engine/gpu/render/shader_library.h"

namespace rex::gpu::renut {
namespace rgpu = ::renut::gpu;

namespace {
// A guest swap is authoritative only after Renut has actually resolved a valid scan-out texture.
// Merely receiving IssueSwap must not disable RT0 fallback when its fetch cannot be bound.
std::atomic<bool> g_renut_guest_swap_presented{false};
// Do not let a late rejected draw replace the last render target that actually
// received a successful draw before XE_SWAP.
std::atomic<u32> g_renut_last_successful_rt0_surface_va{0};
std::atomic<int64_t> g_renut_last_fallback_present_ns{0};

// Guest-visible D3DSurface prefix plus the host record trailer expected by
// Renut's guest-record registry. The first 48 bytes are the exact XDK ABI.
struct BridgeSurfaceRecord {
  rgpu::d3d::Surface x360;
  rgpu::RecordKind kind = rgpu::RecordKind::Surface;
  u32 self_va = 0;
};
struct BridgeTextureRecord {
  rgpu::d3d::BaseTexture x360;
  rgpu::RecordKind kind = rgpu::RecordKind::Texture;
  u32 self_va = 0;
};
struct BridgeIndexBufferRecord {
  rgpu::d3d::IndexBuffer x360;
  rgpu::RecordKind kind = rgpu::RecordKind::IndexBuffer;
  u32 self_va = 0;
};
static_assert(offsetof(BridgeSurfaceRecord, kind) == sizeof(rgpu::d3d::Surface));
static_assert(offsetof(BridgeTextureRecord, kind) == sizeof(rgpu::d3d::BaseTexture));
static_assert(offsetof(BridgeIndexBufferRecord, kind) == sizeof(rgpu::d3d::IndexBuffer));

u32 SurfaceSizeWord(u32 width, u32 height) {
  width = std::clamp(width, 1u, 0x4000u);
  height = std::clamp(height, 1u, 0x8000u);
  return ((height - 1) << 3) | ((width - 1) << 18);
}
}  // namespace

RenutCommandProcessor::RenutCommandProcessor(XenosGraphicsDriverBase* graphics_system,
                                             const TitleInfo& title_info,
                                             IPhysicalMemory& physical_memory,
                                             IPhysicalWriteWatch& write_watch,
                                             IGuestInterrupts& guest_interrupts)
    : CommandProcessor(graphics_system, title_info, physical_memory, write_watch, guest_interrupts) {}

RenutCommandProcessor::~RenutCommandProcessor() = default;

bool RenutCommandProcessor::SetupContext() {
  g_renut_last_successful_rt0_surface_va.store(0, std::memory_order_release);
  __android_log_print(ANDROID_LOG_INFO, "FIFA10-RENUT", "DIAG setup begin host_ready=%d", rgpu::Video::HostReady() ? 1 : 0);
  if (!rgpu::records::Init()) {
    __android_log_print(ANDROID_LOG_ERROR, "FIFA10-RENUT", "DIAG setup failed stage=guest_record_heap");
    REXLOG_ERROR("FIFA10 Renut: guest record heap initialization failed");
    return false;
  }
  if (!rgpu::Video::HostReady()) {
    __android_log_print(ANDROID_LOG_ERROR, "FIFA10-RENUT", "DIAG setup failed stage=vulkan_host_ready");
    REXLOG_ERROR("FIFA10 Renut: Vulkan host device is not ready");
    return false;
  }
  __android_log_print(ANDROID_LOG_INFO, "FIFA10-RENUT", "DIAG setup complete renderer=renut-xenos-vulkan");
  REXLOG_INFO("FIFA10 Renut: Xenos command processor attached to native Vulkan renderer");
  return true;
}

void RenutCommandProcessor::ShutdownContext() {
  // All queued draws/presents must consume their guest records before teardown.
  rgpu::render_thread::Drain();
  {
    std::lock_guard lock(rgpu::State().mutex);
    for (const auto& [descriptor, va] : surface_record_cache_) {
      (void)descriptor;
      rgpu::ReleaseHostSurfaceLocked(va);
      if (auto* record = rgpu::GuestPtr<BridgeSurfaceRecord>(va))
        rgpu::DestroyRecord(record);
    }
    surface_record_cache_.clear();
    surface_records_.clear();
    g_renut_last_successful_rt0_surface_va.store(0, std::memory_order_release);
    for (const auto& [descriptor, va] : texture_record_cache_) {
      (void)descriptor;
      rgpu::ReleaseHostTextureLocked(va);
      if (auto* record = rgpu::GuestPtr<BridgeTextureRecord>(va))
        rgpu::DestroyRecord(record);
    }
    texture_record_cache_.clear();
    texture_records_.clear();
    if (swap_texture_record_va_) {
      if (auto* record = rgpu::GuestPtr<BridgeTextureRecord>(swap_texture_record_va_)) {
        rgpu::ReleaseHostTextureLocked(swap_texture_record_va_);
        rgpu::DestroyRecord(record);
      }
      swap_texture_record_va_ = 0;
    }
    for (const auto& [descriptor, va] : index_buffer_records_) {
      (void)descriptor;
      if (auto* record = rgpu::GuestPtr<BridgeIndexBufferRecord>(va))
        rgpu::DestroyRecord(record);
    }
    index_buffer_records_.clear();
    index_buffer_record_va_ = 0;
  }
  for (auto& [key, record] : shader_records_) {
    (void)key;
    rgpu::DestroyShaderRecord(record);
  }
  shader_records_.clear();
  shaders_.clear();
  rgpu::Video::BeginShutdown();
}

Shader* RenutCommandProcessor::LoadShader(xenos::ShaderType shader_type, u32 guest_address,
                                          const u32* host_address, u32 dword_count) {
  if (!host_address || !dword_count) {
    __android_log_print(ANDROID_LOG_ERROR, "FIFA10-RENUT",
                        "LoadShader invalid stage=%u guest=0x%08X ptr=%p dwords=%u",
                        static_cast<unsigned>(shader_type), guest_address, host_address, dword_count);
    return nullptr;
  }
  // The offline FIFA10 map hashes the complete microcode byte range from the
  // FXO container (including the final CF/data dwords). Do not trim with
  // ReGPU::UsedDwords here: that produces a different key and guarantees a
  // cache miss for valid entries such as DF905B70BACF8AE3.
  const u32* shader_code = host_address;
  const u64 ucode_hash = XXH3_64bits(shader_code, size_t(dword_count) * sizeof(u32));
  const bool pixel = shader_type == xenos::ShaderType::kPixel;
  const ShaderKey key{ucode_hash, pixel};

  auto shader_it = shaders_.find(key);
  if (shader_it != shaders_.end()) {
    static std::atomic<u32> shader_reuses{0};
    const u32 n = shader_reuses.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n <= 8) __android_log_print(ANDROID_LOG_DEBUG, "FIFA10-RENUT",
        "DIAG shader reuse stage=%s hash=%016llX guest=0x%08X",
        pixel ? "pixel" : "vertex", static_cast<unsigned long long>(ucode_hash), guest_address);
    return shader_it->second.get();
  }

  const ::ShaderCacheEntry* entry = rgpu::FindShaderEntryByUcodeHash(ucode_hash, pixel);
  u64 lookup_hash = ucode_hash;
  bool endian_normalized = false;
  if (!entry) {
    // Xenos shader words can reach the command processor in the opposite byte
    // order from the original FXO container. Try a per-dword byte swap, but
    // never fall back to a size-only or approximate shader match.
    std::vector<u32> swapped(dword_count);
    for (u32 i = 0; i < dword_count; ++i) swapped[i] = __builtin_bswap32(host_address[i]);
    const u64 swapped_hash = XXH3_64bits(swapped.data(), swapped.size() * sizeof(u32));
    if (const auto* swapped_entry = rgpu::FindShaderEntryByUcodeHash(swapped_hash, pixel)) {
      entry = swapped_entry;
      lookup_hash = swapped_hash;
      endian_normalized = true;
      __android_log_print(ANDROID_LOG_WARN, "FIFA10-RENUT",
          "SHADER CACHE HIT_ENDIAN stage=%s guest=0x%08X raw=0x%016llX normalized=0x%016llX dwords=%u",
          pixel ? "pixel" : "vertex", guest_address,
          static_cast<unsigned long long>(ucode_hash),
          static_cast<unsigned long long>(swapped_hash), dword_count);
    } else {
      __android_log_print(ANDROID_LOG_ERROR, "FIFA10-RENUT",
          "SHADER CACHE MISS stage=%s guest=0x%08X raw=0x%016llX bswap=0x%016llX dwords=%u bytes=%u",
          pixel ? "pixel" : "vertex", guest_address,
          static_cast<unsigned long long>(ucode_hash),
          static_cast<unsigned long long>(swapped_hash), dword_count, dword_count * 4);
    }
  }
  if (!entry) {
    // Preserve the exact guest microcode on device so missing FIFA shaders can
    // be analyzed and added to the offline Renut cache. Never substitute a
    // shader by size or a nearby hash.
    static std::mutex capture_mutex;
    static std::unordered_set<u64> captured;
    const u64 capture_key = ucode_hash ^ (pixel ? 0x9E3779B97F4A7C15ull : 0ull);
    {
      // Keep the lock through the write: a failed first attempt must not poison
      // the de-duplication set and suppress every later retry for this shader.
      std::lock_guard lock(capture_mutex);
      if (captured.find(capture_key) == captured.end()) {
        const char* cache_root = std::getenv("FIFA10_CACHE_ROOT");
        if (!cache_root || !cache_root[0]) {
          __android_log_print(ANDROID_LOG_ERROR, "FIFA10-RENUT",
              "SHADER UCODE CAPTURE FAILED reason=cache_root_unset stage=%s hash=%016llX",
              pixel ? "pixel" : "vertex", static_cast<unsigned long long>(ucode_hash));
        } else {
          std::error_code ec;
          const auto dir = std::filesystem::path(cache_root) / "renut" / "missing_ucode";
          std::filesystem::create_directories(dir, ec);
          if (ec) {
            __android_log_print(ANDROID_LOG_ERROR, "FIFA10-RENUT",
                "SHADER UCODE CAPTURE FAILED reason=mkdir stage=%s hash=%016llX dir=%s error=%s",
                pixel ? "pixel" : "vertex", static_cast<unsigned long long>(ucode_hash),
                dir.string().c_str(), ec.message().c_str());
          } else {
            const char* stage = pixel ? "ps" : "vs";
            char filename[112]{};
            std::snprintf(filename, sizeof(filename), "%s_%016llX_guest_%08X.bin", stage,
                          static_cast<unsigned long long>(ucode_hash), guest_address);
            const auto path = dir / filename;
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            if (!out) {
              __android_log_print(ANDROID_LOG_ERROR, "FIFA10-RENUT",
                  "SHADER UCODE CAPTURE FAILED reason=open stage=%s hash=%016llX path=%s",
                  stage, static_cast<unsigned long long>(ucode_hash), path.string().c_str());
            } else {
              out.write(reinterpret_cast<const char*>(host_address),
                        static_cast<std::streamsize>(size_t(dword_count) * sizeof(u32)));
              out.flush();
              const bool write_ok = out.good();
              out.close();
              if (!write_ok || !std::filesystem::exists(path, ec) || ec ||
                  std::filesystem::file_size(path, ec) != size_t(dword_count) * sizeof(u32) || ec) {
                __android_log_print(ANDROID_LOG_ERROR, "FIFA10-RENUT",
                    "SHADER UCODE CAPTURE FAILED reason=write stage=%s hash=%016llX path=%s error=%s",
                    stage, static_cast<unsigned long long>(ucode_hash), path.string().c_str(),
                    ec ? ec.message().c_str() : "size_or_stream_mismatch");
              } else {
                captured.insert(capture_key);
                __android_log_print(ANDROID_LOG_WARN, "FIFA10-RENUT",
                    "SHADER UCODE CAPTURED stage=%s hash=%016llX dwords=%u bytes=%u path=%s",
                    stage, static_cast<unsigned long long>(ucode_hash), dword_count,
                    dword_count * 4, path.string().c_str());
              }
            }
          }
        }
      }
    }
    REXLOG_ERROR("FIFA10 Renut: shader cache miss (stage={}, ucode=0x{:016X}, dwords={})",
                 pixel ? "pixel" : "vertex", ucode_hash, dword_count);
    return nullptr;
  }
  if (!endian_normalized) __android_log_print(ANDROID_LOG_INFO, "FIFA10-RENUT",
                      "SHADER CACHE HIT stage=%s guest=0x%08X ucode=0x%016llX cache=0x%016llX dwords=%u",
                      pixel ? "pixel" : "vertex", guest_address,
                      static_cast<unsigned long long>(lookup_hash),
                      static_cast<unsigned long long>(entry->hash), dword_count);

  auto shader = std::make_unique<Shader>(shader_type, ucode_hash, shader_code, dword_count);
  Shader* shader_ptr = shader.get();
  shaders_.emplace(key, std::move(shader));

  auto* record = rgpu::CreateRecord<rgpu::ShaderRecord>(
      pixel ? rgpu::RecordKind::PixelShader : rgpu::RecordKind::VertexShader);
  if (!record) {
    REXLOG_ERROR("FIFA10 Renut: unable to allocate guest shader record");
    shaders_.erase(key);
    return nullptr;
  }
  const auto resource_type = pixel ? rgpu::d3d::ResourceType::PixelShader : rgpu::d3d::ResourceType::VertexShader;
  record->x360.resource.Common = rgpu::kCommonD3DCreated | u32(resource_type);
  record->x360.resource.ReferenceCount = 1;
  record->hash = entry->hash;
  record->entry = entry;
  shader_records_.emplace(key, record);
  rgpu::PipelineShaderLoaded(entry);
  __android_log_print(ANDROID_LOG_INFO, "FIFA10-RENUT",
      "DIAG shader bound stage=%s guest=0x%08X hash=%016llX cache_hash=%016llX dwords=%u entry=%p",
      pixel ? "pixel" : "vertex", guest_address, static_cast<unsigned long long>(ucode_hash),
      static_cast<unsigned long long>(entry->hash), dword_count, static_cast<const void*>(entry));
  return shader_ptr;
}

void RenutCommandProcessor::IssueSwap(u32 frontbuffer_ptr, u32 frontbuffer_width, u32 frontbuffer_height) {
  static std::atomic<u32> swap_calls{0};
  const u32 swap_number = swap_calls.fetch_add(1, std::memory_order_relaxed) + 1;
  if (swap_number <= 8 || swap_number % 120 == 0) {
    __android_log_print(ANDROID_LOG_INFO, "FIFA10-RENUT",
        "DIAG IssueSwap entry seq=%u frontbuffer_phys=0x%08X extent=%ux%u",
        swap_number, frontbuffer_ptr, frontbuffer_width, frontbuffer_height);
  }
  // The XE_SWAP payload carries the physical scan-out address. Keep the
  // fetch's format/tiling fields from the preceding VdSwap Type-0 packet, but
  // force its base address to the exact physical buffer named by XE_SWAP.
  // This prevents a stale fetch slot from presenting an old guest allocation.
  // Snapshot the PM4 scan-out fetch on the command thread. Texture creation,
  // upload and presentation belong to Renut's render thread; taking State().mutex
  // here can deadlock against an in-flight render-thread item.
  u32 fetch_words[6]{};
  if (register_file_) {
    const auto fetch = register_file_->GetTextureFetch(0);
    fetch_words[0] = fetch.dword_0;
    fetch_words[1] = fetch.dword_1;
    fetch_words[2] = fetch.dword_2;
    fetch_words[3] = fetch.dword_3;
    fetch_words[4] = fetch.dword_4;
    fetch_words[5] = fetch.dword_5;
    // TextureFetch::base_address occupies bits 12..31 of dword_1 and is
    // expressed in 4 KiB pages. XE_SWAP supplies the authoritative physical
    // scan-out address, so do not trust a stale shader-fetch register value.
    fetch_words[1] = (fetch_words[1] & 0x00000FFFu) |
                     ((frontbuffer_ptr >> 12) & 0x000FFFFFu) << 12;
  }
  const u32 active_width = frontbuffer_width;
  const u32 active_height = frontbuffer_height;
  // IssueSwap gives us the Xenos physical scan-out address, not the guest
  // D3DSurface VA used by Renut's native D3D Present hook. The actual frame is
  // still resident in Renut's host EDRAM target (slot 0) at this boundary.
  // Keep the currently bound record only as a fallback if no successful draw
  // has been observed yet; the live last-drawn value is read in QueueFrame.
  const auto rt0_it = surface_records_.find(0);
  const u32 currently_bound_rt0 = rt0_it != surface_records_.end() ? rt0_it->second : 0;
  // BuildD3DDeviceSnapshot updates the bound RT before DrawStateLocked runs.
  // If that draw is rejected, the new surface has never received a pixel. Keep
  // presenting the most recent RT0 whose draw actually succeeded instead.
  // QueueFrame runs after earlier draw work, so resolve the last successful RT0
  // inside its callback, not here on the game thread. The previous version
  // captured the prior frame's RT0 before queued draws had finished.
  const u32 fallback_rt0_surface_va = currently_bound_rt0;
  __android_log_print(ANDROID_LOG_INFO, "FIFA10-RENUT",
      "DIAG IssueSwap queue seq=%u base=0x%08X extent=%ux%u rt0_surface=0x%08X fetch0=%08X/%08X/%08X/%08X/%08X/%08X",
      swap_number, frontbuffer_ptr, active_width, active_height, fallback_rt0_surface_va,
      fetch_words[0], fetch_words[1], fetch_words[2], fetch_words[3], fetch_words[4], fetch_words[5]);
  rgpu::render_thread::QueueFrame([this, swap_number, fallback_rt0_surface_va,
      fetch_words = std::array<u32, 6>{fetch_words[0], fetch_words[1], fetch_words[2],
          fetch_words[3], fetch_words[4], fetch_words[5]}, active_width, active_height] {
    __android_log_print(ANDROID_LOG_INFO, "FIFA10-RENUT",
        "DIAG IssueSwap callback begin seq=%u", swap_number);
    rgpu::PresentImage image{};
    // FIFO render-queue ordering guarantees this observes the draws submitted
    // before this swap. Select the surface only after those draws have run.
    const u32 last_drawn_rt0 = g_renut_last_successful_rt0_surface_va.load(std::memory_order_acquire);
    const u32 rt0_surface_va = last_drawn_rt0 ? last_drawn_rt0 : fallback_rt0_surface_va;
    __android_log_print(ANDROID_LOG_INFO, "FIFA10-RENUT",
        "DIAG IssueSwap resolved_rt0 seq=%u last_drawn=0x%08X fallback=0x%08X selected=0x%08X",
        swap_number, last_drawn_rt0, fallback_rt0_surface_va, rt0_surface_va);
    {
      // IssueSwap is a frame boundary: the game thread may be waiting for this
      // QueueFrame to complete while it still owns State().mutex through a guest
      // callback. Blocking here creates a lock/wait cycle. Never stall the render
      // queue on this optional scan-out lookup; keep RT0 fallback active and retry
      // on the next frame if the state is temporarily busy.
      std::unique_lock lock(rgpu::State().mutex, std::try_to_lock);
      if (!lock.owns_lock()) {
        __android_log_print(ANDROID_LOG_WARN, "FIFA10-RENUT",
            "DIAG IssueSwap state_lock_busy seq=%u action=skip_guest_scanout_keep_rt0_fallback",
            swap_number);
        return;
      }
      // We already own State().mutex here. Video::HostReady() also locks that
      // non-recursive mutex, so calling it from this critical section deadlocks
      // the render thread at the first XE_SWAP. Read the guarded field directly.
      const bool host_ready = rgpu::State().host_ready;
      __android_log_print(ANDROID_LOG_INFO, "FIFA10-RENUT",
          "DIAG IssueSwap state_lock_acquired seq=%u host_ready=%d", swap_number,
          host_ready ? 1 : 0);
      if (host_ready) {
        // XE_SWAP's fetch slot is a guest-memory scan-out copy. FIFA10 has not
        // issued a resolve into that buffer, and Renut's texture upload path can
        // dereference guest texture memory before the live EDRAM target is used.
        // Present the actual RT0 host surface below instead; this is the image
        // that Renut rendered and avoids touching an uninitialized guest fetch.
        __android_log_print(ANDROID_LOG_INFO, "FIFA10-RENUT",
            "DIAG IssueSwap guest_scanout_bind_skipped seq=%u action=present_live_rt0", swap_number);
      }
      // Prefer the live Renut EDRAM color target over the guest-memory fetch.
      // Unlike the physical XE_SWAP pointer, this is the exact host image that
      // DrawStateLocked just rendered. The old bridge sampled fetch slot 0,
      // although no IssueCopy/resolve had populated that guest-memory buffer;
      // that produced a valid Vulkan texture containing only black/stale data.
      if (host_ready && rt0_surface_va) {
        auto* surface = rgpu::GetHostSurfaceLocked(rt0_surface_va);
        if (surface && surface->texture && !surface->depth &&
            surface->samples == plume::RenderSampleCount::COUNT_1) {
          const u32 descriptor = rgpu::SurfaceSampleSlotLocked(surface);
          if (descriptor != rgpu::kInvalidDescriptor) {
            image = rgpu::PresentImage{};
            image.texture = surface->texture.get();
            image.layout = &surface->layout;
            image.descriptor = descriptor;
            image.width = surface->scale.Size(surface->width);
            image.height = surface->scale.Size(surface->height);
            const u32 w = active_width ? std::min(active_width, surface->width) : surface->width;
            const u32 h = active_height ? std::min(active_height, surface->height) : surface->height;
            image.source_width = surface->scale.Size(w);
            image.source_height = surface->scale.Size(h);
            __android_log_print(ANDROID_LOG_INFO, "FIFA10-RENUT",
                "DIAG IssueSwap using_rt0 seq=%u va=0x%08X texture=%p descriptor=%u target=%ux%u source=%ux%u",
                swap_number, rt0_surface_va, static_cast<void*>(image.texture), descriptor,
                image.width, image.height, image.source_width, image.source_height);
          }
        } else if (swap_number <= 8 || swap_number % 120 == 0) {
          __android_log_print(ANDROID_LOG_WARN, "FIFA10-RENUT",
              "DIAG IssueSwap rt0_unavailable seq=%u va=0x%08X surface=%p texture=%p depth=%d samples=%u",
              swap_number, rt0_surface_va, static_cast<void*>(surface),
              surface ? static_cast<void*>(surface->texture.get()) : nullptr,
              surface && surface->depth ? 1 : 0,
              surface ? static_cast<unsigned>(surface->samples) : 0);
        }
      }
    }
    // Video::Present takes State().mutex itself, so this call is deliberately
    // outside the render-thread queue item's lock.
    if (!image.texture) {
      __android_log_print(ANDROID_LOG_ERROR, "FIFA10-RENUT",
          "DIAG swap has no scanout texture swap=%u fetch0=%08X/%08X/%08X/%08X/%08X/%08X extent=%ux%u",
          swap_number, fetch_words[0], fetch_words[1], fetch_words[2], fetch_words[3],
          fetch_words[4], fetch_words[5], active_width, active_height);
    }
    if (image.texture) {
      g_renut_guest_swap_presented.store(true, std::memory_order_release);
    }
    __android_log_print(ANDROID_LOG_INFO, "FIFA10-RENUT",
        "DIAG IssueSwap present_begin seq=%u valid=%d", swap_number, image.texture ? 1 : 0);
    rgpu::Video::Present(image.texture ? &image : nullptr);
    __android_log_print(ANDROID_LOG_INFO, "FIFA10-RENUT",
        "DIAG IssueSwap present_done seq=%u", swap_number);
    if (swap_number <= 8 || swap_number % 120 == 0) {
      __android_log_print(ANDROID_LOG_INFO, "FIFA10-RENUT",
          "DIAG IssueSwap result seq=%u valid_scanout=%d image=%p extent=%ux%u source=%ux%u",
          swap_number, image.texture ? 1 : 0, static_cast<void*>(image.texture), image.width, image.height,
          image.source_width, image.source_height);
    }
  });
  __android_log_print(ANDROID_LOG_INFO, "FIFA10-RENUT",
      "DIAG IssueSwap queue_return seq=%u", swap_number);
}


bool RenutCommandProcessor::BuildD3DDeviceSnapshot(rgpu::d3d::Device& device, bool require_vertex_shader) {
  // Translate Xenos registers into the big-endian D3D9 device layout consumed
  // by Renut. Bound resource records are added by the next bridge stage.
  const xenos::RegisterFile& regs = *register_file_;
  auto& constants = device.m_Constants;
  for (u32 i = 0; i < rgpu::d3d::kTextureFetchSlots; ++i) {
    const auto fetch = regs.GetTextureFetch(i);
    const u32 words[6] = {fetch.dword_0, fetch.dword_1, fetch.dword_2,
                          fetch.dword_3, fetch.dword_4, fetch.dword_5};
    for (u32 d = 0; d < 6; ++d) constants.TextureFetch[i].dword[d] = words[d];
  }
  for (u32 i = 0; i < rgpu::d3d::kVertexFetchConstants; ++i) {
    const auto fetch = regs.GetVertexFetch(rgpu::d3d::kFirstVertexFetchIndex + i);
    constants.VertexFetch[i].dword[0] = fetch.dword_0;
    constants.VertexFetch[i].dword[1] = fetch.dword_1;
  }
  // SQ_VS_CONST / SQ_PS_CONST select the first vec4 in the shared 512-entry
  // Xenos float-constant file. Do not assume the game's current banks start
  // at 0 and 256: titles can move either window independently.
  const auto vs_constant_window = regs.Get<xenos::reg::SQ_VS_CONST>();
  const auto ps_constant_window = regs.Get<xenos::reg::SQ_PS_CONST>();
  for (u32 i = 0; i < 256; ++i) {
    const u32 vs_index = vs_constant_window.base + i;
    const u32 ps_index = ps_constant_window.base + i;
    const bool vs_valid = i <= vs_constant_window.size && vs_index < 512;
    const bool ps_valid = i <= ps_constant_window.size && ps_index < 512;
    for (u32 c = 0; c < 4; ++c) {
      constants.VertexShaderF[i][c] = vs_valid
          ? std::bit_cast<float>(regs.values[0x4000 + vs_index * 4 + c]) : 0.0f;
      constants.PixelShaderF[i][c] = ps_valid
          ? std::bit_cast<float>(regs.values[0x4000 + ps_index * 4 + c]) : 0.0f;
    }
  }
  for (u32 i = 0; i < 8; ++i) {
    if (i < 4) constants.VertexShaderB[i] = regs.values[0x4900 + i];
    else constants.PixelShaderB[i - 4] = regs.values[0x4900 + i];
  }
  for (u32 i = 0; i < 16; ++i) {
    constants.VertexShaderI[i] = regs.values[0x4908 + i];
    constants.PixelShaderI[i] = regs.values[0x4918 + i];
  }

  auto& dst = device.m_DestinationPacket;
  dst.SurfaceInfo = regs[xenos::Register::RB_SURFACE_INFO];
  dst.Color0Info = regs[xenos::Register::RB_COLOR_INFO];
  dst.DepthInfo = regs[xenos::Register::RB_DEPTH_INFO];
  dst.Color1Info = regs[xenos::Register::RB_COLOR1_INFO];
  dst.Color2Info = regs[xenos::Register::RB_COLOR2_INFO];
  dst.Color3Info = regs[xenos::Register::RB_COLOR3_INFO];
  for (u32 i = 0; i < 8; ++i) dst.CoherDestBase[i] = regs.values[0x2006 + i];
  dst.ScreenScissorTL = regs[xenos::Register::PA_SC_SCREEN_SCISSOR_TL];
  dst.ScreenScissorBR = regs[xenos::Register::PA_SC_SCREEN_SCISSOR_BR];
  device.m_WindowPacket.WindowOffset = regs[xenos::Register::PA_SC_WINDOW_OFFSET];
  device.m_WindowPacket.WindowScissorTL = regs[xenos::Register::PA_SC_WINDOW_SCISSOR_TL];
  device.m_WindowPacket.WindowScissorBR = regs[xenos::Register::PA_SC_WINDOW_SCISSOR_BR];

  auto& values = device.m_ValuesPacket;
  values.MaxVtxIndx = regs[xenos::Register::VGT_MAX_VTX_INDX];
  values.MinVtxIndx = regs[xenos::Register::VGT_MIN_VTX_INDX];
  values.IndxOffset = regs[xenos::Register::VGT_INDX_OFFSET];
  // Match ReXGlue's native Xenos backends: RB_COLOR_MASK alone is not the
  // effective D3D colour write mask. It must be intersected with the outputs
  // actually written by the bound pixel shader and normalized for the RT
  // format, otherwise Renut can enable writes to outputs the shader never
  // produces (or mis-handle packed formats).
  values.ColorMask = active_pixel_shader_
      ? draw_state::GetNormalizedColorMask(regs, active_pixel_shader_->GetWritesColorTargets())
      : 0;
  values.BlendRed = regs[xenos::Register::RB_BLEND_RED];
  values.BlendGreen = regs[xenos::Register::RB_BLEND_GREEN];
  values.BlendBlue = regs[xenos::Register::RB_BLEND_BLUE];
  values.BlendAlpha = regs[xenos::Register::RB_BLEND_ALPHA];
  values.StencilRefMaskBF = regs[xenos::Register::RB_STENCILREFMASK_BF];
  values.StencilRefMask = regs[xenos::Register::RB_STENCILREFMASK];
  values.AlphaRef = regs[xenos::Register::RB_ALPHA_REF];
  values.VportXScale = regs[xenos::Register::PA_CL_VPORT_XSCALE];
  values.VportXOffset = regs[xenos::Register::PA_CL_VPORT_XOFFSET];
  values.VportYScale = regs[xenos::Register::PA_CL_VPORT_YSCALE];
  values.VportYOffset = regs[xenos::Register::PA_CL_VPORT_YOFFSET];
  values.VportZScale = regs[xenos::Register::PA_CL_VPORT_ZSCALE];
  values.VportZOffset = regs[xenos::Register::PA_CL_VPORT_ZOFFSET];
  auto& program = device.m_ProgramPacket;
  program.ProgramControl = regs[xenos::Register::SQ_PROGRAM_CNTL];
  program.ContextMisc = regs[xenos::Register::SQ_CONTEXT_MISC];
  program.InterpolatorControl = regs[xenos::Register::SQ_INTERPOLATOR_CNTL];
  program.Wrapping0 = regs[xenos::Register::SQ_WRAPPING_0];
  program.Wrapping1 = regs[xenos::Register::SQ_WRAPPING_1];
  auto& control = device.m_ControlPacket;
  control.DepthControl = regs[xenos::Register::RB_DEPTHCONTROL];
  control.BlendControl0 = regs[xenos::Register::RB_BLENDCONTROL0];
  control.ColorControl = regs[xenos::Register::RB_COLORCONTROL];
  control.HiControl = regs[xenos::Register::RB_HIZCONTROL];
  control.ClipControl = regs[xenos::Register::PA_CL_CLIP_CNTL];
  control.ModeControl = regs[xenos::Register::PA_SU_SC_MODE_CNTL];
  control.VteControl = regs[xenos::Register::PA_CL_VTE_CNTL];
  control.EdramModeControl = regs[xenos::Register::RB_MODECONTROL];
  control.BlendControl1 = regs[xenos::Register::RB_BLENDCONTROL1];
  control.BlendControl2 = regs[xenos::Register::RB_BLENDCONTROL2];
  control.BlendControl3 = regs[xenos::Register::RB_BLENDCONTROL3];

  // Build guest-visible surface records from the live Xenos EDRAM target
  // registers. Width comes from the hardware pitch; the screen scissor gives
  // the active target extent. The record descriptor retains the original
  // Xenos EDRAM base/format/MSAA fields for Renut's surface cache.
  const auto surface_info = regs.Get<xenos::reg::RB_SURFACE_INFO>();
  const auto mode = regs.Get<xenos::reg::RB_MODECONTROL>().edram_mode;
  u32 width = surface_info.surface_pitch;
  // PA_SC_SCREEN_SCISSOR_BR is normally 8191,8191 by design. It is only
  // the outer hardware limit, not the game's active framebuffer extent.
  // Intersect it with PA_SC_WINDOW_SCISSOR via the same helper used by the
  // native Xenos draw path, then use the viewport only as a secondary bound.
  draw_state::Scissor active_scissor{};
  draw_state::GetScissor(regs, active_scissor, false);
  const u32 scissor_height = active_scissor.extent[1]
      ? active_scissor.offset[1] + active_scissor.extent[1] : 0;
  const float viewport_y_scale = std::bit_cast<float>(regs[xenos::Register::PA_CL_VPORT_YSCALE]);
  const float viewport_height_f = std::isfinite(viewport_y_scale)
      ? std::clamp(std::ceil(std::abs(viewport_y_scale) * 2.0f), 0.0f, 32768.0f) : 0.0f;
  const u32 viewport_height = static_cast<u32>(viewport_height_f);
  // The active scissor and viewport are independent upper bounds. Taking
  // their maximum turns the default 8192-pixel screen scissor into an 8193px
  // render target even for a 720p title. Use the tighter valid bound instead.
  u32 height = scissor_height && viewport_height
      ? std::min(scissor_height, viewport_height)
      : std::max(scissor_height, viewport_height);
  u32 surface_info_word = surface_info.value;
  const bool viewport_uninitialized = viewport_y_scale == 0.0f && scissor_height == 0;
  bool used_default_extent = false;
  // Early FIFA 10 PM4 draws can arrive before the guest writes the viewport
  // and pitch registers. Give RT0 the title's native 720p extent so the real
  // D3D surface can be created and rendered; later valid registers replace it.
  if (mode == xenos::EDRAMMode::kColorDepth && !width) {
    width = 1280;
    surface_info_word = (surface_info_word & ~0x3FFFu) | (width & 0x3FFFu);
    used_default_extent = true;
  }
  if (mode == xenos::EDRAMMode::kColorDepth && viewport_uninitialized && height <= 1) {
    height = 720;
    used_default_extent = true;
  }
  if (used_default_extent) {
    static std::atomic_flag extent_logged = ATOMIC_FLAG_INIT;
    if (!extent_logged.test_and_set(std::memory_order_relaxed))
      __android_log_print(ANDROID_LOG_WARN, "FIFA10-RENUT",
          "RT0 early-register fallback extent=%ux%u; guest surface registers were not initialized",
          width, height);
  }
  static std::atomic<u32> extent_diagnostics{0};
  const u32 extent_log_seq = extent_diagnostics.fetch_add(1, std::memory_order_relaxed) + 1;
  if (extent_log_seq <= 8) {
    const auto screen_br = regs.Get<xenos::reg::PA_SC_SCREEN_SCISSOR_BR>();
    const auto window_br = regs.Get<xenos::reg::PA_SC_WINDOW_SCISSOR_BR>();
    __android_log_print(ANDROID_LOG_INFO, "FIFA10-RENUT",
        "RT0 extent seq=%u pitch=%u active_scissor=%u+%u viewport_y=%g viewport_px=%u final=%ux%u screen_br=%d,%d window_br=%d,%d",
        extent_log_seq, width, active_scissor.offset[1], active_scissor.extent[1],
        viewport_y_scale, viewport_height, width, height,
        screen_br.br_x, screen_br.br_y, window_br.br_x, window_br.br_y);
  }
  const auto depth_control = regs.Get<xenos::reg::RB_DEPTHCONTROL>();
  const bool depth_bound = depth_control.z_enable || depth_control.z_write_enable || depth_control.stencil_enable;
  auto bind_surface = [&](u32 slot, u32 info_word, u32 d3d_format) -> u32 {
    if (!width || !height) return 0;
    const std::array<u32, 6> descriptor = {
        surface_info_word, info_word, regs[xenos::Register::RB_HIZCONTROL],
        SurfaceSizeWord(width, height), d3d_format, 0};
    auto found = surface_record_cache_.find(descriptor);
    if (found != surface_record_cache_.end()) {
      surface_records_[slot] = found->second;
      return found->second;
    }
    auto* record = rgpu::CreateRecord<BridgeSurfaceRecord>(rgpu::RecordKind::Surface);
    if (!record) return 0;
    record->x360.resource.Common = rgpu::kCommonD3DCreated |
        u32(rgpu::d3d::ResourceType::Surface);
    record->x360.resource.ReferenceCount = 1;
    for (u32 i = 0; i < descriptor.size(); ++i) record->x360.word[i] = descriptor[i];
    const u32 va = record->self_va;
    surface_record_cache_.emplace(descriptor, va);
    surface_records_[slot] = va;
    return va;
  };
  auto* device_bytes = reinterpret_cast<u8*>(&device);
  // Renut resolves sampled textures through the D3DBaseTexture header, not
  // just the fetch constant. Synthesize the exact guest header from the
  // current Xenos fetch slot; texture bytes remain in the original guest
  // physical memory and are uploaded by Renut's normal texture path.
  for (u32 i = 0; i < rgpu::d3d::kTextureFetchSlots; ++i) {
    const auto fetch = regs.GetTextureFetch(i);
    const std::array<u32, 6> descriptor = {fetch.dword_0, fetch.dword_1, fetch.dword_2,
                                             fetch.dword_3, fetch.dword_4, fetch.dword_5};
    auto found = texture_record_cache_.find(descriptor);
    u32 va = 0;
    if (found != texture_record_cache_.end()) {
      va = found->second;
    } else {
      auto* record = rgpu::CreateRecord<BridgeTextureRecord>(rgpu::RecordKind::Texture);
      if (!record) continue;
      record->x360.resource.Common = rgpu::kCommonD3DCreated |
          u32(rgpu::d3d::ResourceType::Texture);
      record->x360.resource.ReferenceCount = 1;
      for (u32 d = 0; d < descriptor.size(); ++d) record->x360.Format.dword[d] = descriptor[d];
      va = record->self_va;
      texture_record_cache_.emplace(descriptor, va);
    }
    texture_records_[i] = va;
    *reinterpret_cast<be_u32*>(device_bytes + rgpu::d3d::kDeviceOffsetTextures + i * 4) = va;
  }
  for (u32 i = 0; i < rgpu::d3d::kMaxRenderTargets; ++i) {
    const auto reg = static_cast<xenos::Register>(u32(xenos::Register::RB_COLOR_INFO) + i);
    const u32 color_info = regs[reg];
    const u32 write_mask = (regs[xenos::Register::RB_COLOR_MASK] >> (i * 4)) & 0xFu;
    // A target at EDRAM base 0 with format 0 is valid; include it when the
    // pixel shader writes it even though its info register is all zero.
    const bool bound = i == 0 || color_info != 0 || write_mask != 0;
    u32 va = 0;
    if (mode == xenos::EDRAMMode::kColorDepth && bound) {
      va = bind_surface(i, color_info, 0);
    } else if (mode == xenos::EDRAMMode::kCopy) {
      // A copy packet switches RB_MODECONTROL away from color/depth, but its
      // source is the render target created by the preceding draw. Keep that
      // D3D9 binding alive for ReadRenderTargetLocked instead of clearing it.
      const auto previous = surface_records_.find(i);
      if (previous != surface_records_.end() &&
          rgpu::GuestPtr<BridgeSurfaceRecord>(previous->second)) {
        va = previous->second;
      }
    }
    *reinterpret_cast<be_u32*>(device_bytes + rgpu::d3d::kDeviceOffsetRenderTargets + i * 4) = va;
  }
  const u32 depth_info = regs[xenos::Register::RB_DEPTH_INFO];
  const u32 depth_format = regs.Get<xenos::reg::RB_DEPTH_INFO>().depth_format == xenos::DepthRenderTargetFormat::kD24FS8
      ? 23u : 22u;  // D3D format IDs consumed by Renut::IsDepthFormat().
  const u32 depth_va = mode == xenos::EDRAMMode::kColorDepth && depth_bound
      ? bind_surface(4, depth_info, depth_format) : 0;
  *reinterpret_cast<be_u32*>(device_bytes + rgpu::d3d::kDeviceOffsetDepthStencil) = depth_va;

  auto find_shader_va = [this](const Shader* shader) -> u32 {
    if (!shader) return 0;
    for (const auto& [key, owned] : shaders_) {
      if (owned.get() != shader) continue;
      const auto it = shader_records_.find(key);
      return it != shader_records_.end() && it->second ? it->second->self_va : 0;
    }
    return 0;
  };
  const u32 vs_va = find_shader_va(active_vertex_shader_);
  const u32 ps_va = find_shader_va(active_pixel_shader_);
  *reinterpret_cast<be_u32*>(reinterpret_cast<u8*>(&device) + rgpu::d3d::kDeviceOffsetVertexShader) = vs_va;
  *reinterpret_cast<be_u32*>(reinterpret_cast<u8*>(&device) + rgpu::d3d::kDeviceOffsetPixelShader) = ps_va;
  return !require_vertex_shader || vs_va != 0;
}

bool RenutCommandProcessor::IssueDraw(xenos::PrimitiveType prim_type, u32 index_count,
                                      IndexBuffer* index_buffer_info, bool) {
  // Match the native Vulkan/D3D12 command processors: an Xenos draw packet
  // issued while EDRAM is in copy mode is a resolve, not raster work. Running
  // it through DrawStateLocked leaves the destination texture stale, so later
  // post-process shaders sample black/old data even though ordinary draws run.
  if (register_file_ &&
      register_file_->Get<xenos::reg::RB_MODECONTROL>().edram_mode == xenos::EDRAMMode::kCopy) {
    static std::atomic<u32> copy_draws{0};
    const u32 n = copy_draws.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n <= 8 || n % 120 == 0)
      __android_log_print(ANDROID_LOG_INFO, "FIFA10-RENUT",
          "DIAG copy-mode draw dispatched to IssueCopy seq=%u primitive=%u count=%u",
          n, static_cast<unsigned>(prim_type), index_count);
    return IssueCopy();
  }
  static std::atomic<u32> draw_calls{0};
  const u32 draw_number = draw_calls.fetch_add(1, std::memory_order_relaxed) + 1;
  rgpu::d3d::Device d3d_device{};
  const bool d3d_state_ready = BuildD3DDeviceSnapshot(d3d_device);
  if (draw_number == 1 || draw_number % 120 == 0) {
    __android_log_print(ANDROID_LOG_INFO, "FIFA10-RENUT",
        "DRAW count=%u primitive=%u indices=%u indexed=%d VS=%p PS=%p snapshot=%d",
        draw_number, static_cast<unsigned>(prim_type), index_count,
        index_buffer_info && index_buffer_info->guest_base ? 1 : 0,
        static_cast<void*>(active_vertex_shader_), static_cast<void*>(active_pixel_shader_),
        d3d_state_ready ? 1 : 0);
  }
  if (d3d_state_ready && !d3d_state_logged_) {
    d3d_state_logged_ = true;
    REXLOG_INFO("FIFA10 Renut: D3D9 snapshot populated (state, shader, surface records); checking draw resources");
  }
  if (!d3d_state_ready || !index_count) {
    if (draw_number <= 32 || draw_number % 120 == 0) {
      __android_log_print(ANDROID_LOG_ERROR, "FIFA10-RENUT",
          "DIAG draw rejected seq=%u reason=%s count=%u primitive=%u VS=%p PS=%p index_buffer=%p",
          draw_number, !d3d_state_ready ? "missing_vertex_shader_or_snapshot" : "zero_indices",
          index_count, static_cast<unsigned>(prim_type), static_cast<void*>(active_vertex_shader_),
          static_cast<void*>(active_pixel_shader_), static_cast<void*>(index_buffer_info));
    }
    if (draw_number <= 3) {
      const auto surface = register_file_->Get<xenos::reg::RB_SURFACE_INFO>();
      const auto tl = register_file_->Get<xenos::reg::PA_SC_SCREEN_SCISSOR_TL>();
      const auto br = register_file_->Get<xenos::reg::PA_SC_SCREEN_SCISSOR_BR>();
      const auto mode = register_file_->Get<xenos::reg::RB_MODECONTROL>();
      __android_log_print(ANDROID_LOG_ERROR, "FIFA10-RENUT",
          "DRAW BLOCKED snapshot=%d index_count=%u active_vs=%p active_ps=%p pitch=%u msaa=%u edram_mode=%u scissor=(%u,%u)-(%u,%u) viewport_y_scale=%08X",
          d3d_state_ready ? 1 : 0, index_count,
          static_cast<void*>(active_vertex_shader_), static_cast<void*>(active_pixel_shader_),
          surface.surface_pitch, static_cast<unsigned>(surface.msaa_samples),
          static_cast<unsigned>(mode.edram_mode), tl.tl_x, tl.tl_y, br.br_x, br.br_y,
          register_file_->values[static_cast<u32>(xenos::Register::PA_CL_VPORT_YSCALE)]);
    }
    return false;
  }

  rgpu::DrawCall call{};
  call.primitive = static_cast<u32>(prim_type);
  call.count = index_count;
  call.indexed = index_buffer_info && index_buffer_info->guest_base != 0;
  // The Xenos DMA draw's VGT_INDX_OFFSET is the signed base-vertex applied
  // after reading each index. Renut uses DrawCall::base_vertex when rebasing
  // guest indices into its host index buffer; leaving it zero silently shifts
  // every indexed mesh whose title uses a nonzero index offset.
  const i32 vertex_index_offset =
      register_file_->Get<i32>(xenos::Register::VGT_INDX_OFFSET);
  if (call.indexed) {
    call.base_vertex = vertex_index_offset;
  } else {
    // Auto-index draws generate 0..count-1 before applying the same 24-bit
    // VGT_INDX_OFFSET. Renut's non-indexed stream path represents that start
    // through DrawCall::start_vertex.
    call.start_vertex = static_cast<u32>(vertex_index_offset) & 0x00FFFFFFu;
  }
  if (call.indexed) {
    const bool index32 = index_buffer_info->format == xenos::IndexFormat::kInt32;
    if (index_buffer_info->length < size_t(index_count) * (index32 ? 4u : 2u)) {
      __android_log_print(ANDROID_LOG_ERROR, "FIFA10-RENUT",
          "DIAG draw rejected seq=%u reason=index_buffer_too_short count=%u length=%zu format=%u guest=0x%08X",
          draw_number, index_count, index_buffer_info->length, static_cast<unsigned>(index_buffer_info->format),
          index_buffer_info->guest_base);
      return false;
    }
    const u32 endian = static_cast<u32>(index_buffer_info->endianness) & 3u;
    const u32 byte_length = static_cast<u32>(
        std::min<size_t>(index_buffer_info->length, UINT32_MAX));
    const std::array<u32, 4> descriptor = {
        index_buffer_info->guest_base, byte_length, index32 ? 1u : 0u, endian};
    auto found = index_buffer_records_.find(descriptor);
    if (found != index_buffer_records_.end()) {
      index_buffer_record_va_ = found->second;
    } else {
      auto* record = rgpu::CreateRecord<BridgeIndexBufferRecord>(rgpu::RecordKind::IndexBuffer);
      if (!record) {
        __android_log_print(ANDROID_LOG_ERROR, "FIFA10-RENUT", "DIAG draw rejected seq=%u reason=index_record_allocation_failed", draw_number);
        return false;
      }
      record->x360.resource.Common = rgpu::kCommonD3DCreated |
          u32(rgpu::d3d::ResourceType::IndexBuffer) | (endian << 29) |
          (index32 ? rgpu::d3d::kIndexBufferCommon32Bit : 0u);
      record->x360.resource.ReferenceCount = 1;
      record->x360.Address = descriptor[0];
      record->x360.Size = descriptor[1];
      index_buffer_record_va_ = record->self_va;
      index_buffer_records_.emplace(descriptor, index_buffer_record_va_);
    }
    *reinterpret_cast<be_u32*>(reinterpret_cast<u8*>(&d3d_device) + rgpu::d3d::kDeviceOffsetIndexBuffer) =
        index_buffer_record_va_;
  }

  const u32 vs_va = u32(*reinterpret_cast<const be_u32*>(
      reinterpret_cast<const u8*>(&d3d_device) + rgpu::d3d::kDeviceOffsetVertexShader));
  const u32 ps_va = u32(*reinterpret_cast<const be_u32*>(
      reinterpret_cast<const u8*>(&d3d_device) + rgpu::d3d::kDeviceOffsetPixelShader));
  const u32 color0_va = u32(*reinterpret_cast<const be_u32*>(
      reinterpret_cast<const u8*>(&d3d_device) + rgpu::d3d::kDeviceOffsetRenderTargets));
  rgpu::render_thread::Queue([snapshot = d3d_device, call, draw_number, vs_va, ps_va, color0_va] {
    const bool drawn = rgpu::DrawStateLocked(reinterpret_cast<const u8*>(&snapshot), call, nullptr);
    if (drawn && color0_va)
      g_renut_last_successful_rt0_surface_va.store(color0_va, std::memory_order_release);
    static std::atomic<u32> drawn_count{0}, dropped_count{0};
    const u32 accepted_total = drawn ? drawn_count.fetch_add(1, std::memory_order_relaxed) + 1 : drawn_count.load(std::memory_order_relaxed);
    const u32 dropped_total = drawn ? dropped_count.load(std::memory_order_relaxed) : dropped_count.fetch_add(1, std::memory_order_relaxed) + 1;
    if (draw_number <= 32 || draw_number % 120 == 0 || (!drawn && dropped_total <= 64)) {
      __android_log_print(drawn ? ANDROID_LOG_INFO : ANDROID_LOG_ERROR, "FIFA10-RENUT",
          "DIAG draw result seq=%u accepted=%d accepted_total=%u dropped_total=%u VS_VA=0x%08X PS_VA=0x%08X RT0_VA=0x%08X primitive=%u count=%u indexed=%d start=%u base=%d",
          draw_number, drawn ? 1 : 0, accepted_total, dropped_total, vs_va, ps_va, color0_va,
          call.primitive, call.count, call.indexed ? 1 : 0, call.start_vertex, call.base_vertex);
    }
    if (color0_va && (draw_number <= 16 || draw_number % 120 == 0)) {
      // render_thread::Queue executes this callback with State().mutex already held.
      // DrawStateLocked and GetHostSurfaceLocked both require that same lock; taking
      // it again here deadlocked the render thread immediately after its first draw,
      // preventing all later draws and the RT0 fallback presentation from running.
      auto* surface = rgpu::GetHostSurfaceLocked(color0_va);
      __android_log_print(surface && surface->texture ? ANDROID_LOG_INFO : ANDROID_LOG_WARN,
          "FIFA10-RENUT", "DIAG RT0 state va=0x%08X host=%p texture=%p depth=%d samples=%u size=%ux%u scale=%u drawn=%d",
          color0_va, static_cast<void*>(surface), surface ? static_cast<void*>(surface->texture.get()) : nullptr,
          surface && surface->depth ? 1 : 0,
          surface ? static_cast<unsigned>(surface->samples) : 0,
          surface ? surface->width : 0, surface ? surface->height : 0,
          surface ? surface->scale.code : 0, drawn ? 1 : 0);
    }
    if (!color0_va || g_renut_guest_swap_presented.load(std::memory_order_acquire)) return;
    const int64_t now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    int64_t previous = g_renut_last_fallback_present_ns.load(std::memory_order_relaxed);
    constexpr int64_t interval_ns = 16666667;
    if (now_ns - previous < interval_ns ||
        !g_renut_last_fallback_present_ns.compare_exchange_strong(
            previous, now_ns, std::memory_order_acq_rel, std::memory_order_relaxed)) return;
    rgpu::render_thread::QueueUnlocked([color0_va] {
      rgpu::PresentImage image{};
      {
        std::lock_guard lock(rgpu::State().mutex);
        auto* surface = rgpu::GetHostSurfaceLocked(color0_va);
        if (!surface || !surface->texture || surface->depth ||
            surface->samples != plume::RenderSampleCount::COUNT_1) return;
        const u32 descriptor = rgpu::SurfaceSampleSlotLocked(surface);
        if (descriptor == rgpu::kInvalidDescriptor) return;
        image.texture = surface->texture.get();
        image.layout = &surface->layout;
        image.descriptor = descriptor;
        image.width = surface->scale.Size(surface->width);
        image.height = surface->scale.Size(surface->height);
        image.source_width = image.width;
        image.source_height = image.height;
      }
      static std::atomic<u32> fallback_attempts{0};
      const u32 attempt = fallback_attempts.fetch_add(1, std::memory_order_relaxed) + 1;
      if (attempt <= 8 || attempt % 120 == 0) {
        __android_log_print(image.texture ? ANDROID_LOG_INFO : ANDROID_LOG_ERROR, "FIFA10-RENUT",
            "DIAG RT0 fallback attempt=%u va=0x%08X texture=%p descriptor=%u size=%ux%u",
            attempt, color0_va, static_cast<void*>(image.texture), image.descriptor, image.width, image.height);
      }
      static std::atomic_flag fallback_logged = ATOMIC_FLAG_INIT;
      if (!fallback_logged.test_and_set(std::memory_order_relaxed))
        __android_log_print(ANDROID_LOG_INFO, "FIFA10-RENUT", "RT0 fallback presentation active (no XE_SWAP received)");
      rgpu::Video::Present(&image);
    });
  });
  if (!d3d_draw_submitted_logged_) {
    d3d_draw_submitted_logged_ = true;
    REXLOG_INFO("FIFA10 Renut: first Xenos draw queued on the native render thread");
  }
  return true;
}

bool RenutCommandProcessor::IssueCopy() {
#if defined(__ANDROID__)
  // Recovery guard: the Android Renut command-list/readback bridge currently
  // crashes inside ReadRenderTargetLocked while dispatching its compute pass.
  // Keep the guest render thread alive and preserve the normal draw/present
  // path; do not enter the unverified CPU readback path until its command-list
  // lifetime/ABI is fixed. This does not affect the separate Xenos Vulkan path.
  static std::atomic<u32> skipped_android_resolves{0};
  const u32 skipped = skipped_android_resolves.fetch_add(1, std::memory_order_relaxed) + 1;
  if (skipped <= 8 || skipped % 120 == 0)
    __android_log_print(ANDROID_LOG_WARN, "FIFA10-RENUT",
        "DIAG Android resolve temporarily bypassed seq=%u; preserving game execution", skipped);
  return true;
#endif
  // Xenos resolve packets are synchronous from the guest's point of view. Run
  // the readback after all queued draws on Renut's render thread, then return
  // only after the guest-memory write and cache invalidation have completed.
  static std::atomic<u32> copy_calls{0};
  const u32 call = copy_calls.fetch_add(1, std::memory_order_relaxed) + 1;
  if (call <= 8 || call % 120 == 0)
    __android_log_print(ANDROID_LOG_INFO, "FIFA10-RENUT",
        "DIAG IssueCopy enter seq=%u queue=render_thread", call);
  auto completed = std::make_shared<std::promise<bool>>();
  auto result = completed->get_future();
  rgpu::render_thread::QueueUnlocked([this, completed, call] {
    const bool ok = IssueCopyOnRenderThread();
    if (call <= 8 || call % 120 == 0)
      __android_log_print(ANDROID_LOG_INFO, "FIFA10-RENUT",
          "DIAG IssueCopy worker_done seq=%u success=%d", call, ok ? 1 : 0);
    completed->set_value(ok);
  });
  const bool ok = result.get();
  if (call <= 8 || call % 120 == 0)
    __android_log_print(ANDROID_LOG_INFO, "FIFA10-RENUT",
        "DIAG IssueCopy return seq=%u success=%d", call, ok ? 1 : 0);
  return ok;
}

bool RenutCommandProcessor::IssueCopyOnRenderThread() {
  static std::atomic_flag once = ATOMIC_FLAG_INIT;
  if (!once.test_and_set()) __android_log_print(ANDROID_LOG_INFO, "FIFA10-RENUT", "FIRST IssueCopy");
  // CPU bridge for bitwise-equivalent 32bpp 8:8:8:8 resolves. Xenos emits
  // both RAW and CONVERT commands for this case; CONVERT is still a byte-for-
  // byte copy when source and destination formats are bitwise equivalent.
  if (!register_file_) {
    __android_log_print(ANDROID_LOG_ERROR, "FIFA10-RENUT",
        "DIAG resolve abort reason=register_file_null");
    return false;
  }

  const auto copy_fetch0 = register_file_->GetVertexFetch(0);
  draw_state::ResolveRequest request;
  if (!draw_state::GetResolveInfo(GetXenosSettings(), *register_file_, physical_memory_,
                                  1, 1, false, false, request)) {
    static std::atomic<u32> parse_failures{0};
    const u32 n = parse_failures.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n <= 32 || n % 120 == 0) {
      const auto copy_control = register_file_->Get<xenos::reg::RB_COPY_CONTROL>();
      const auto surface = register_file_->Get<xenos::reg::RB_SURFACE_INFO>();
      __android_log_print(ANDROID_LOG_ERROR, "FIFA10-RENUT",
          "DIAG resolve abort reason=parse_failed seq=%u mode=%u cmd=%u src=%u sample=%u fetch0_type=%u fetch0_size=%u fetch0_addr=0x%08X fetch0_endian=%u surface_pitch=%u msaa=%u scissor=%08X,%08X",
          n, static_cast<unsigned>(register_file_->Get<xenos::reg::RB_MODECONTROL>().edram_mode),
          static_cast<unsigned>(copy_control.copy_command), copy_control.copy_src_select,
          static_cast<unsigned>(copy_control.copy_sample_select),
          static_cast<unsigned>(copy_fetch0.type), copy_fetch0.size, copy_fetch0.address,
          static_cast<unsigned>(copy_fetch0.endian), surface.surface_pitch,
          static_cast<unsigned>(surface.msaa_samples),
          register_file_->values[static_cast<u32>(xenos::Register::PA_SC_SCREEN_SCISSOR_TL)],
          register_file_->values[static_cast<u32>(xenos::Register::PA_SC_SCREEN_SCISSOR_BR)]);
    }
    return false;
  }
  if (!request.coordinate_info.width_div_8 || !request.height_div_8) {
    static std::atomic<u32> empty_regions{0};
    const u32 n = empty_regions.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n <= 16 || n % 120 == 0)
      __android_log_print(ANDROID_LOG_WARN, "FIFA10-RENUT",
          "DIAG resolve empty_region seq=%u width_div8=%u height_div8=%u clear_color=%d clear_depth=%d",
          n, request.coordinate_info.width_div_8, request.height_div_8,
          request.IsClearingColor() ? 1 : 0, request.IsClearingDepth() ? 1 : 0);
    return !request.IsClearingColor() && !request.IsClearingDepth();
  }
  const bool resolves_all_samples =
      (request.color_edram_info.msaa_samples == xenos::MSAASamples::k1X &&
       request.copy_dest_coordinate_info.copy_sample_select == xenos::CopySampleSelect::k0) ||
      (request.color_edram_info.msaa_samples == xenos::MSAASamples::k2X &&
       request.copy_dest_coordinate_info.copy_sample_select == xenos::CopySampleSelect::k01) ||
      (request.color_edram_info.msaa_samples >= xenos::MSAASamples::k4X &&
       request.copy_dest_coordinate_info.copy_sample_select == xenos::CopySampleSelect::k0123);
  const bool formats_bitwise_equivalent = !request.IsCopyingDepth() &&
      xenos::IsColorResolveFormatBitwiseEquivalent(
          static_cast<xenos::ColorRenderTargetFormat>(request.color_edram_info.format),
          static_cast<xenos::ColorFormat>(request.copy_dest_info.copy_dest_format));
  const bool copy_command_supported =
      request.rb_copy_control.copy_command == xenos::CopyCommand::kRaw ||
      (request.rb_copy_control.copy_command == xenos::CopyCommand::kConvert &&
       formats_bitwise_equivalent);
  const bool destination_endian_supported =
      request.copy_dest_info.copy_dest_endian == xenos::Endian128::kNone ||
      request.copy_dest_info.copy_dest_endian == xenos::Endian128::k8in32;
  if (request.IsCopyingDepth() || request.IsClearingColor() || request.IsClearingDepth() ||
      !copy_command_supported || !resolves_all_samples || request.color_edram_info.format_is_64bpp ||
      request.color_edram_info.format != static_cast<u32>(xenos::ColorRenderTargetFormat::k_8_8_8_8) ||
      request.copy_dest_info.copy_dest_format != xenos::ColorFormat::k_8_8_8_8 ||
      request.copy_dest_info.copy_dest_exp_bias != 0 ||
      !destination_endian_supported ||
      request.copy_dest_info.copy_dest_array || request.copy_dest_info.copy_dest_layer != 0 ||
      request.coordinate_info.draw_resolution_scale_x != 1 ||
      request.coordinate_info.draw_resolution_scale_y != 1) {
    static std::atomic<u32> unsupported_modes{0};
    const u32 n = unsupported_modes.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n <= 32 || n % 120 == 0)
      __android_log_print(ANDROID_LOG_WARN, "FIFA10-RENUT",
          "DIAG resolve unsupported seq=%u depth=%d clear_color=%d clear_depth=%d command=%u equivalent=%d msaa=%u bpp64=%d src_format=%u dst_format=%u exp_bias=%d swap=%d array=%d layer=%u endian=%u sample=%u all_samples=%d scale=%ux%u",
          n, request.IsCopyingDepth() ? 1 : 0, request.IsClearingColor() ? 1 : 0,
          request.IsClearingDepth() ? 1 : 0, static_cast<unsigned>(request.rb_copy_control.copy_command),
          formats_bitwise_equivalent ? 1 : 0,
          static_cast<unsigned>(request.color_edram_info.msaa_samples), request.color_edram_info.format_is_64bpp ? 1 : 0,
          request.color_edram_info.format, static_cast<unsigned>(request.copy_dest_info.copy_dest_format),
          request.copy_dest_info.copy_dest_exp_bias, request.copy_dest_info.copy_dest_swap ? 1 : 0,
          request.copy_dest_info.copy_dest_array ? 1 : 0, request.copy_dest_info.copy_dest_layer,
          static_cast<unsigned>(request.copy_dest_info.copy_dest_endian),
          static_cast<unsigned>(request.copy_dest_coordinate_info.copy_sample_select),
          resolves_all_samples ? 1 : 0,
          request.coordinate_info.draw_resolution_scale_x, request.coordinate_info.draw_resolution_scale_y);
    return false;
  }

  const u32 source_slot = request.rb_copy_control.copy_src_select;
  if (source_slot >= xenos::kMaxColorRenderTargets || !request.copy_dest_extent_length ||
      !request.color_edram_info.pitch_tiles) {
    return false;
  }

  // Reconstruct the source pixel origin from the EDRAM tile origin plus the
  // in-tile offsets calculated by ReXGlue's canonical resolve parser.
  const u32 tile_delta = (request.color_edram_info.base_tiles - request.color_original_base) &
                         (xenos::kEDRAMTileCount - 1);
  const u32 source_tile_x = tile_delta % request.color_edram_info.pitch_tiles;
  const u32 source_tile_y = tile_delta / request.color_edram_info.pitch_tiles;
  // EDRAM tile dimensions are expressed in samples, not pixels. Convert the
  // tile origin back to pixel coordinates for MSAA2/4 before combining it
  // with the already pixel-based in-tile offsets. Without this, MSAA2 doubles
  // the vertical source origin and MSAA4 doubles both axes, so readback can
  // fetch the wrong part of the render target (or clamp past its edge).
  const u32 sample_log2_x = request.color_edram_info.msaa_samples >= xenos::MSAASamples::k4X ? 1u : 0u;
  const u32 sample_log2_y = request.color_edram_info.msaa_samples >= xenos::MSAASamples::k2X ? 1u : 0u;
  const u32 source_x = (source_tile_x * xenos::kEDRAMTileWidthSamples >> sample_log2_x) +
                       request.coordinate_info.edram_offset_x_div_8 * 8;
  const u32 source_y = (source_tile_y * xenos::kEDRAMTileHeightSamples >> sample_log2_y) +
                       request.coordinate_info.edram_offset_y_div_8 * 8;
  const u32 copy_width = request.coordinate_info.width_div_8 * 8;
  const u32 copy_height = request.height_div_8 * 8;
  static std::atomic<u32> resolve_requests{0};
  const u32 resolve_seq = resolve_requests.fetch_add(1, std::memory_order_relaxed) + 1;
  if (resolve_seq <= 8 || resolve_seq % 120 == 0)
    __android_log_print(ANDROID_LOG_INFO, "FIFA10-RENUT",
        "DIAG resolve request seq=%u src_slot=%u msaa=%u sample=%u src_tile=%u,%u src_px=%u,%u size=%ux%u dest=0x%08X extent=0x%08X+%u pitch=%u height=%u",
        resolve_seq, source_slot, static_cast<unsigned>(request.color_edram_info.msaa_samples),
        static_cast<unsigned>(request.copy_dest_coordinate_info.copy_sample_select),
        source_tile_x, source_tile_y, source_x, source_y, copy_width, copy_height,
        request.copy_dest_base, request.copy_dest_extent_start, request.copy_dest_extent_length,
        register_file_->Get<xenos::reg::RB_COPY_DEST_PITCH>().copy_dest_pitch,
        register_file_->Get<xenos::reg::RB_COPY_DEST_PITCH>().copy_dest_height);
  if (!copy_width || !copy_height || source_x > UINT32_MAX - copy_width ||
      source_y > UINT32_MAX - copy_height) {
    return false;
  }

  rgpu::d3d::Device d3d_device{};
  if (!BuildD3DDeviceSnapshot(d3d_device, false)) {
    __android_log_print(ANDROID_LOG_ERROR, "FIFA10-RENUT",
        "DIAG resolve abort reason=d3d_snapshot_failed src_slot=%u src_px=%u,%u size=%ux%u",
        source_slot, source_x, source_y, copy_width, copy_height);
    return false;
  }

  u32 read_width = source_x + copy_width;
  u32 read_height = source_y + copy_height;
  // ReadRenderTargetLocked currently reads from the top-left of the target.
  // Bound that staging allocation before entering Renut's readback path; a
  // small resolve near the lower-right of a large surface must not trigger an
  // unexpectedly multi-hundred-megabyte temporary on Android.
  constexpr u64 kMaxCpuReadbackBytes = 64ull * 1024ull * 1024ull;
  const u64 readback_bytes = u64(read_width) * read_height * sizeof(u32);
  if (!read_width || !read_height || readback_bytes > kMaxCpuReadbackBytes) {
    if (!copy_bridge_logged_) {
      copy_bridge_logged_ = true;
      REXLOG_WARN("FIFA10 Renut: resolve source readback exceeds the 64 MiB CPU staging limit");
    }
    return false;
  }
  std::vector<u32> source_words;
  {
    std::lock_guard lock(rgpu::State().mutex);
    // Complete deferred texture uploads before the resolve can overwrite their
    // guest-memory source, then synchronously read the current D3D render target.
    rgpu::FlushTextureFillsLocked();
    const bool read_ok = rgpu::ReadRenderTargetLocked(reinterpret_cast<const u8*>(&d3d_device), source_slot,
                                      read_width, read_height, source_words, true);
    if (!read_ok || read_width < source_x + copy_width || read_height < source_y + copy_height ||
        source_words.size() < size_t(read_width) * read_height) {
      static std::atomic<u32> read_failures{0};
      const u32 n = read_failures.fetch_add(1, std::memory_order_relaxed) + 1;
      if (n <= 8 || n % 120 == 0)
        __android_log_print(ANDROID_LOG_ERROR, "FIFA10-RENUT",
            "DIAG resolve readback_failed seq=%u ok=%d requested=%ux%u actual=%ux%u words=%zu",
            n, read_ok ? 1 : 0, source_x + copy_width, source_y + copy_height,
            read_width, read_height, source_words.size());
      if (!copy_bridge_logged_) {
        copy_bridge_logged_ = true;
        REXLOG_ERROR("FIFA10 Renut: color resolve source render target could not be read back");
      }
      return false;
    }
  }

  const auto dest_pitch = register_file_->Get<xenos::reg::RB_COPY_DEST_PITCH>();
  if (!dest_pitch.copy_dest_pitch || !dest_pitch.copy_dest_height ||
      request.copy_dest_coordinate_info.pitch_aligned_div_32 == 0 ||
      request.copy_dest_coordinate_info.height_aligned_div_32 == 0) {
    return false;
  }
  const u32 dest_x = request.copy_dest_coordinate_info.offset_x_div_8 * 8;
  const u32 dest_y = request.copy_dest_coordinate_info.offset_y_div_8 * 8;
  if (dest_x > dest_pitch.copy_dest_pitch || dest_y > dest_pitch.copy_dest_height ||
      copy_width > dest_pitch.copy_dest_pitch - dest_x ||
      copy_height > dest_pitch.copy_dest_height - dest_y) {
    return false;
  }

  constexpr u32 kMaxCpuResolveBytes = 64u * 1024u * 1024u;
  if (request.copy_dest_extent_length > kMaxCpuResolveBytes ||
      u64(request.copy_dest_extent_start & kPhysicalAddressMask) +
              request.copy_dest_extent_length > (u64{1} << 29)) {
    return false;
  }
  std::vector<std::byte> destination(request.copy_dest_extent_length);
  const u32 physical_start = request.copy_dest_extent_start & kPhysicalAddressMask;
  if (!physical_memory_.CopyFromPhysical(physical_start, destination)) return false;
  const u64 extent_end = u64(request.copy_dest_extent_start) + request.copy_dest_extent_length;
  // Validate the complete destination before writing anything. Recompute the
  // deterministic tile offsets during the copy instead of retaining one u32
  // per pixel (another 64 MiB at the staging limit).
  for (u32 y = 0; y < copy_height; ++y) {
    for (u32 x = 0; x < copy_width; ++x) {
      const i32 tiled_offset = xenos::GetTiledOffset2D(
          static_cast<i32>(dest_x + x), static_cast<i32>(dest_y + y),
          dest_pitch.copy_dest_pitch, 2);
      if (tiled_offset < 0) return false;
      const u64 destination_address = u64(request.copy_dest_base) +
                                      static_cast<u32>(tiled_offset);
      if (destination_address < request.copy_dest_extent_start ||
          destination_address + sizeof(u32) > extent_end) {
        return false;
      }
    }
  }
  for (u32 y = 0; y < copy_height; ++y) {
    const u32* source_row = source_words.data() + size_t(source_y + y) * read_width + source_x;
    for (u32 x = 0; x < copy_width; ++x) {
      const i32 tiled_offset = xenos::GetTiledOffset2D(
          static_cast<i32>(dest_x + x), static_cast<i32>(dest_y + y),
          dest_pitch.copy_dest_pitch, 2);
      const u32 destination_offset = static_cast<u32>(
          u64(request.copy_dest_base) + static_cast<u32>(tiled_offset) -
          request.copy_dest_extent_start);
      // Match Xenos resolve output transforms: optional R/B channel swap,
      // followed by the destination's 8-in-32 byte endian conversion.
      u32 pixel = source_row[x];
      if (request.copy_dest_info.copy_dest_swap) {
        pixel = (pixel & 0xFF00FF00u) | ((pixel & 0x000000FFu) << 16) |
                ((pixel & 0x00FF0000u) >> 16);
      }
      if (request.copy_dest_info.copy_dest_endian == xenos::Endian128::k8in32) {
        pixel = __builtin_bswap32(pixel);
      }
      std::memcpy(destination.data() + destination_offset, &pixel, sizeof(pixel));
    }
  }
  if (!physical_memory_.CopyToPhysical(physical_start, destination)) {
    __android_log_print(ANDROID_LOG_ERROR, "FIFA10-RENUT",
        "DIAG resolve guest_write_failed seq=%u physical=0x%08X bytes=%u",
        resolve_seq, physical_start, request.copy_dest_extent_length);
    return false;
  }
  if (resolve_seq <= 8 || resolve_seq % 120 == 0)
    __android_log_print(ANDROID_LOG_INFO, "FIFA10-RENUT",
        "DIAG resolve guest_write_ok seq=%u physical=0x%08X bytes=%u copied=%ux%u",
        resolve_seq, physical_start, request.copy_dest_extent_length, copy_width, copy_height);
  {
    std::lock_guard lock(rgpu::State().mutex);
    // Renut's host texture cache is not attached to ReXGlue's write-watch
    // listener, so explicitly retire cached textures overlapping this resolve.
    rgpu::ReleaseHostTexturesInMemoryLocked(physical_start, request.copy_dest_extent_length);
  }
  if (!copy_bridge_logged_) {
    copy_bridge_logged_ = true;
    REXLOG_INFO("FIFA10 Renut: first supported 32bpp Xenos color resolve copied to guest memory (R/B and endian transforms applied)");
  }
  return true;
}

}  // namespace rex::gpu::renut
