/**
 * @file    gpu/backend/present.cpp
 * @brief   End of frame: swapchain acquire, guest image scan-out, overlay,
 *          submit and present.
 */
#include <algorithm>
#if defined(__ANDROID__)
#include <android/log.h>
#endif
#include <cmath>
#include <atomic>
#include <bit>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <mutex>
#include <string>

#include <plume_render_interface.h>
#if defined(__ANDROID__)
#include <plume_vulkan.h>  // Zandatsu (renut/0032)
#if defined(SM_HAS_ZEROFG) && SM_HAS_ZEROFG
#include <zerofg/zerofg.h>  // Zandatsu (Phase 6): ZeroFG v1.1.0 optical-flow frame generation
#endif
#endif

#include <rex/cvar.h>
#include <rex/perf/frame_rate.h>  // Zandatsu (renut/0025): the display's refresh, the presents

#include "renut_engine/gpu/backend/backend.h"
#include "renut_engine/gpu/backend/gpu_profile.h"
#include "renut_engine/gpu/render/draw.h"
#include "renut_engine/gpu/render/textures.h"
#include "renut_engine/gpu/log.h"
#include "renut_engine/gpu/overlay/overlay_ui.h"
#include "renut_engine/gpu/overlay/overlay_drawer.h"  // banjo-nx (2026-10-19): HasLatest
#include "renut_engine/gpu/banjo_renut_tuning.h"
#include "renut_engine/gpu/banjo_renut_record.h"  // Zandatsu (Phase 6 / ZeroFG): Drain() before raw VkCommandBuffer
#include "renut_engine/gpu/backend/render_thread.h"
#include "renut_engine/gpu/backend/video.h"
#include "renut_engine/gpu/backend/video_internal.h"
#include "renut_engine/gpu/banjo_renut_capture.h"
#if defined(PLUME_DEKO3D)
#include <plume_deko3d.h>  // banjo-nx: banjo_renut_capture_raw's format check
#endif
#include "renut_gpu_markers.h"  // SwordMan (Android): swordman_renut_gpu_markers (patch 0014)

// banjo-nx (2026-10-17, deko3d renderer tests): the captures copy the game's frame texture as it is (4-byte formats only,
// its channels as BGRA), without the scan-out pass: which of the two a wrong capture comes from.
REXCVAR_DEFINE_STRING(swordman_renut_scissor_pass, "auto", "Banjo/Renut",
                      "Zandatsu: each scissor change opens another render pass with the scissor as its render area: "
                      "auto (three-digit Mali GPUs), true or false");
REXCVAR_DEFINE_STRING(swordman_renut_scissor_area, "16", "Banjo/Renut",
                      "Zandatsu: the render area of those passes: exact (the scissor), 16 or 64 (the scissor widened "
                      "to blocks of that size) or full (the whole target)");
REXCVAR_DEFINE_STRING(swordman_renut_present_own_list, "auto", "Banjo/Renut",
                      "Zandatsu: the output to the screen in a command list of its own: auto (three-digit Mali GPUs), "
                      "true or false");
REXCVAR_DEFINE_BOOL(banjo_renut_capture_raw, false, "Banjo/Renut",
                    "Test: frame captures copy the game's frame texture itself instead of the scanned-out picture "
                    "(deko3d builds, 4-byte formats)");

// banjo-nx (2026-10-18, the deko3d depth of field): one of the game's textures on screen and in the captures in place of
// the frame, to compare a pass's inputs between the back ends (the [trace] resolve lines name the headers).
REXCVAR_DEFINE_STRING(banjo_renut_diag_show_texture, "", "Banjo/Renut",
                      "Diagnostic: show the host texture of this guest texture header (hex address, as the [trace] "
                      "resolve lines name them) instead of the frame, on screen and in captures");
REXCVAR_DEFINE_DOUBLE(banjo_renut_diag_show_gamma, 1.0, "Banjo/Renut",
                      "Diagnostic: banjo_renut_diag_show_texture's exponent (depth near 1 shows with 64 or so)");

// sa2-nx (2026-10-20): SA2's display gamma ramp at scan-out. Its Direct3D sets the ramp once at boot through the
// display's curve (VdGetCurrentDisplayGamma: [64] = 193, [128] = 462 of 1023, not the identity), and the Xbox 360's
// display controller applies it to every pixel it sends; the emulated GPU and sa2-nx's native renderer do the same
// (DC_LUT registers). Renut presented without it: every frame came out lighter than both (12-16 levels in the
// midtones, renut-renderer.md). Same lookup as theirs: each channel's 8-bit value picks its entry.
REXCVAR_DEFINE_BOOL(sa2_renut_gamma_ramp, true, "SA2/Renderer",
                    "Renut's renderer: apply the game's display gamma ramp at scan-out, as the Xbox 360's display "
                    "controller, the emulated GPU and the native renderer do (off: the frame as rendered, lighter)");

// SwordMan (2026-10-26): FitFrame below; widescreen: guest/sa2_screen.cpp.
REXCVAR_DEFINE_STRING(swordman_aspect, "original", "SwordMan",
                      "Proporcao: original = 16:9 com barras; stretch = esticar ate a tela; widescreen = o jogo "
                      "desenha na proporcao da tela (hor+, vale no proximo arranque do jogo)")
    .allowed({"original", "stretch", "widescreen"})
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

// Zandatsu (Phase 6 / renut/0067): ZeroFG v1.1.0 optical-flow frame generation (off / reallyzero / zero).
REXCVAR_DEFINE_STRING(swordman_zerofg_mode, "off", "SwordMan",
                      "Geracao de quadros ZeroFG v1.1.0 (Vulkan 1.3): off, reallyzero (rapido) ou zero (qualidade)")
    .allowed({"off", "reallyzero", "zero"})
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_INT32(swordman_zerofg_max_height, 720, "SwordMan",
                     "Altura maxima de trabalho do ZeroFG (720 = otimo equilibrio GPU/qualidade; 0 = nativo)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_BOOL(renut_vsync, true, "Nuts&Bolts/Graphics",
                    "Show each frame at the display's refresh: no tearing, and the game runs at "
                    "the refresh rate (frame_cap then only limits below it). Off shows frames at "
                    "once, with tearing.");

#if defined(__ANDROID__)
// Zandatsu (renut/0019): AMD FSR 1 and CAS at scan-out, with the SDK presenter's options (ui/presenter.cpp, the same
// as the emulated GPU's): present_effect (bilinear, cas, fsr), present_fsr_sharpness_reduction,
// present_cas_additional_sharpness. Read every frame: they change live from the app's menu.
REXCVAR_DECLARE(std::string, present_effect);
REXCVAR_DECLARE(double, present_fsr_sharpness_reduction);
REXCVAR_DECLARE(double, present_cas_additional_sharpness);
#include "host_shaders/present_cas_ps.spirv.h"
#include "host_shaders/present_easu_ps.spirv.h"
#include "host_shaders/present_rcas_ps.spirv.h"
#include "host_shaders/present_sgsr_ps.spirv.h"  // Zandatsu (renut/0058): SGSR1 Edge Direction
#include "host_shaders/frame_interp_ps.spirv.h"  // Zandatsu (renut/0025)
#endif

namespace renut::gpu {

namespace {

// renut_vsync onto the swapchain (both backends start with it on). Vulkan
// makes the change by recreating the swapchain, which needsResize asks for.
void ApplyVsync(VideoState &s) {
  static bool applied = true;
  const bool vsync = REXCVAR_GET(renut_vsync);
  if (vsync == applied)
    return;
  s.swap_chain->setVsyncEnabled(vsync);
  applied = vsync;
  RGPU_INFO("Vsync {}", vsync ? "on" : "off");
}

// Zandatsu (renut/0025): the real frame's lists after a generated one (dbz3_frame_interpolation, below).
void WaitInterpListsLocked(VideoState &s);

#if defined(__ANDROID__)
// Zandatsu (renut/0030, issues #2, #13 e #23): nas Mali-G710/G720 a imagem sai recortada a partir do canto, em pixels da
// tela, num tamanho que vem dos passes anteriores do jogo: 1024x720 a 720p e 2048x1440 a 1440p na v1.1, 1920x1080 a 1080p
// com o viewport e o scissor repetidos dentro do passe (renut/0029). Os primeiros frames, sem passes do jogo, saem
// inteiros. Tentativa, sem causa provada: a saida para a tela numa lista de comandos so dela, depois de submeter a do jogo.
// swordman_renut_present_own_list: auto = so nas Mali de tres digitos (G310, G615, G710, G720...).
struct OwnPresent {
  bool built = false, failed = false;
  std::unique_ptr<plume::RenderCommandList> lists[kFramesInFlight];
  std::unique_ptr<plume::RenderCommandFence> fences[kFramesInFlight];
  std::unique_ptr<plume::RenderCommandSemaphore> acquire[kFramesInFlight];
  bool submitted[kFramesInFlight] = {};
  uint32_t index = 0;
};
OwnPresent g_own;

void WaitOwnPresent(VideoState &s) {
  for (uint32_t i = 0; i < kFramesInFlight; ++i) {
    if (g_own.submitted[i]) {
      s.queue->waitForCommandFence(g_own.fences[i].get());
      g_own.submitted[i] = false;
    }
  }
}

bool MaliWithThreeDigits(const std::string &name) {
  if (name.find("Immortalis") != std::string::npos)
    return true;
  if (name.find("Mali") == std::string::npos)
    return false;
  // Zandatsu (renut/0054): Mali-G1* (5th Gen+ Lumex, e.g. Dimensity 9500) also uses the CSF architecture.
  if (name.find("Mali-G1") != std::string::npos && (name.find("Mali-G1-") != std::string::npos ||
      name.find("Mali-G1 ") != std::string::npos || name.size() == name.find("Mali-G1") + 7))
    return true;
  for (size_t i = name.find('G'); i != std::string::npos; i = name.find('G', i + 1)) {
    size_t n = 0;
    while (i + 1 + n < name.size() && name[i + 1 + n] >= '0' && name[i + 1 + n] <= '9')
      ++n;
    if (n >= 3)
      return true;
  }
  return false;
}

// Zandatsu (renut/0032, issues #2 e #36): o minimapa fora do quadro nas mesmas Mali; ver plume_vulkan.cpp.
// renut/0036: lido a cada frame (o menu do jogo troca os dois ao vivo, para o teste na POCO X7 Pro), com log na troca.
void ApplyScissorPass(VideoState &s) {
  static const bool mali = MaliWithThreeDigits(s.device->getDescription().name);
  static std::string lastPass, lastArea;
  const std::string mode = REXCVAR_GET(swordman_renut_scissor_pass);
  const std::string area = REXCVAR_GET(swordman_renut_scissor_area);
  if (mode == lastPass && area == lastArea)
    return;
  lastPass = mode;
  lastArea = area;
  const bool on = mode == "true" || (mode != "false" && mali);
  const int areaMode = area == "16" ? 16 : area == "64" ? 64 : area == "full" ? -1 : 0;
  plume::SetAndroidScissorPass(on);
  plume::SetAndroidScissorArea(areaMode);
  RGPU_INFO("swordman_renut_scissor_pass = {}: {}; swordman_renut_scissor_area = {}: {}", mode,
            on ? "um passe por scissor" : "scissor no mesmo passe", area,
            areaMode == 0 ? "renderArea exato" : areaMode < 0 ? "renderArea do alvo inteiro"
                                                           : areaMode == 16 ? "renderArea em blocos de 16"
                                                                            : "renderArea em blocos de 64");
}

bool UseOwnPresent(VideoState &s) {
  ApplyScissorPass(s);
  static const bool wanted = [&] {
    const std::string mode = REXCVAR_GET(swordman_renut_present_own_list);
    const bool on = mode == "true" || (mode != "false" && MaliWithThreeDigits(s.device->getDescription().name));
    RGPU_INFO("swordman_renut_present_own_list = {}: {}", mode, on ? "saida numa lista propria" : "saida na lista do jogo");
    return on;
  }();
  if (!wanted || g_own.failed)
    return false;
  if (!g_own.built) {
    bool ok = true;
    for (uint32_t i = 0; i < kFramesInFlight && ok; ++i) {
      g_own.lists[i] = s.queue->createCommandList();
      g_own.fences[i] = s.device->createCommandFence();
      g_own.acquire[i] = s.device->createCommandSemaphore();
      ok = g_own.lists[i] && g_own.fences[i] && g_own.acquire[i];
    }
    g_own.built = ok;
    g_own.failed = !ok;
    if (!ok)
      RGPU_ERROR("swordman_renut_present_own_list: sem lista propria, saida na lista do jogo");
  }
  return g_own.built;
}
#endif

void RebuildSwapChain(VideoState &s) {
  // Submit rather than abandon an open list: plume tracks layouts on record.
  if (s.list_open)
    detail::SubmitAndAdvance(s, nullptr, nullptr);
  detail::WaitAllSubmitted(s);
  WaitInterpListsLocked(s);
#if defined(__ANDROID__)
  WaitOwnPresent(s);
#endif
  s.swap_framebuffers.clear();
  if (!s.swap_chain->resize() || !detail::BuildSwapChainTargets(s)) {
    if (s.swap_chain->getWidth() && s.swap_chain->getHeight())
      RGPU_ERROR("Swapchain resize failed");  // 0x0 while minimized is expected
  }
}

// SwordMan (2026-10-26): how the game's frame fills a screen that is not its shape (a 20:9 phone, say).
// original: the whole frame, with bars; stretch: the whole frame stretched over the screen; widescreen: the game
// renders at the screen's shape (guest/sa2_screen.cpp, the game's screen width at start), so it fills it as is.
// Before, the frame covered the screen and lost up to 15% of each edge (made for maximized PC windows), which on a
// phone cut the HUD.

struct FrameFit {
  plume::RenderViewport viewport;
  float visible[2] = {1.0f, 1.0f};  // the share of the frame shown on each axis
};

FrameFit FitFrame(uint32_t out_w, uint32_t out_h, uint32_t src_w, uint32_t src_h) {
  FrameFit fit;
  fit.viewport = plume::RenderViewport(0.0f, 0.0f, float(out_w), float(out_h));
  const std::string &aspect = REXCVAR_GET(swordman_aspect);
  // Zandatsu (renut/0064): in widescreen mode, fill the entire screen on 2D menus/videos too
  // (sampling only the clean 0..1280 region via FrontBufferImageLocked) so there are no 16:9 bars.
  if (src_w == 0 || src_h == 0 || out_w == 0 || out_h == 0 || aspect == "stretch" || aspect == "widescreen")
    return fit;
  const float out_aspect = float(out_w) / float(out_h);
  const float src_aspect = float(src_w) / float(src_h);
  // Within half a percent: a frame of the screen's shape whose width was rounded to 16.
  if (std::fabs(src_aspect / out_aspect - 1.0f) < 0.005f)
    return fit;
  float w = float(out_w), h = float(out_h);
  if (src_aspect > out_aspect)
    h = w / src_aspect;
  else
    w = h * src_aspect;
  fit.viewport = plume::RenderViewport((float(out_w) - w) * 0.5f, (float(out_h) - h) * 0.5f, w, h);
  return fit;
}

// sa2-nx (2026-10-20, sa2_renut_gamma_ramp): the game's display gamma ramp (Video::SetGammaRamp), a 256 x 1 float
// texture in a bindless slot that the present shader reads.
struct GammaRamp {
  // The game thread's last copy (SetGammaRamp's compare, that thread only).
  uint8_t seen[1536] = {};
  bool seen_any = false;
  // Handed to the render thread.
  std::mutex mutex;
  uint8_t words[1536] = {};
  std::atomic<uint64_t> version{0};
  // Render thread, under State().mutex.
  uint64_t uploaded = 0;  // the version the texels below hold
  float texels[256 * 4] = {};
  std::unique_ptr<plume::RenderTexture> texture;
  std::unique_ptr<plume::RenderTextureView> view;
  uint32_t slot = kInvalidDescriptor;
};
GammaRamp g_gamma;

constexpr plume::RenderFormat kGammaRampFormat = plume::RenderFormat::R32G32B32A32_FLOAT;

// Before the frame's scan-out: the ramp goes to the texture. Every frame (4 KB), not only when the game changes it
// (SA2: once, at boot): banjo-nx found a frame's command list can be dropped at start-up, and its one upload with it
// (its run 78: black output until the ramp changed again).
void UpdateGammaRampLocked(VideoState &s) {
  GammaRamp &g = g_gamma;
  const uint64_t version = g.version.load(std::memory_order_acquire);
  if (!version || !REXCVAR_GET(sa2_renut_gamma_ramp))
    return;
  if (!g.texture) {
    g.texture = s.device->createTexture(plume::RenderTextureDesc::Texture2D(256, 1, 1, kGammaRampFormat));
    if (!g.texture)
      return;
    g.texture->setName("sa2-nx gamma ramp");
    g.view = g.texture->createTextureView(plume::RenderTextureViewDesc::Texture2D(kGammaRampFormat));
    g.slot = Video::AllocateTextureSlotLocked();
    if (!g.view || g.slot == kInvalidDescriptor) {
      g.view.reset();
      g.texture.reset();
      g.slot = kInvalidDescriptor;
      return;
    }
    Video::SetTextureSlotLocked(g.slot, g.texture.get(), g.view.get());
  }
  if (!Video::EnsureCommandListLocked())
    return;
  UploadAllocation staging = s.uploads[s.frame].Allocate(256 * 16, 512);
  if (!staging)
    return;
  const bool changed = version != g.uploaded;
  if (changed) {
    uint8_t words[1536];
    {
      std::lock_guard lock(g.mutex);
      std::memcpy(words, g.words, sizeof(words));
    }
    // The native renderer's table (sa2_native_targets.cpp RecomputeRamp): the 10-bit value / 1023, alpha 1.
    for (uint32_t i = 0; i < 256; ++i) {
      for (uint32_t c = 0; c < 3; ++c) {
        const uint8_t *w = words + (c * 256 + i) * 2;
        const uint32_t value = ((uint32_t(w[0]) << 8 | w[1]) >> 6) & 0x3FF;
        g.texels[i * 4 + c] = float(value) / 1023.0f;
      }
      g.texels[i * 4 + 3] = 1.0f;
    }
  }
  std::memcpy(staging.cpu, g.texels, sizeof(g.texels));
  const float *texels = g.texels;
  plume::RenderCommandList *cmd = s.command_list;
  cmd->barriers(plume::RenderBarrierStage::COPY,
                plume::RenderTextureBarrier(g.texture.get(), plume::RenderTextureLayout::COPY_DEST));
  cmd->copyTextureRegion(plume::RenderTextureCopyLocation::Subresource(g.texture.get(), 0),
                         plume::RenderTextureCopyLocation::PlacedFootprint(staging.ref.ref, kGammaRampFormat, 256, 1,
                                                                           1, 256, staging.ref.offset));
  cmd->barriers(plume::RenderBarrierStage::GRAPHICS,
                plume::RenderTextureBarrier(g.texture.get(), plume::RenderTextureLayout::SHADER_READ));
  if (changed)
    RGPU_INFO("sa2-nx: the game's display gamma ramp at scan-out (sa2_renut_gamma_ramp): [0] {:.0f}, [64] {:.0f}, "
              "[128] {:.0f}, [255] {:.0f} of 1023 (red)",
              texels[0] * 1023.0f, texels[64 * 4] * 1023.0f, texels[128 * 4] * 1023.0f, texels[255 * 4] * 1023.0f);
  g.uploaded = version;
}

void RecordScanOut(VideoState &s, const PresentImage &image, uint32_t out_w, uint32_t out_h) {
  plume::RenderCommandList *cmd = s.command_list;
  if (image.layout && *image.layout != plume::RenderTextureLayout::SHADER_READ) {
    cmd->barriers(plume::RenderBarrierStage::GRAPHICS,
                  plume::RenderTextureBarrier(image.texture, plume::RenderTextureLayout::SHADER_READ));
    *image.layout = plume::RenderTextureLayout::SHADER_READ;
  }

  const uint32_t src_w = image.source_width ? image.source_width : image.width;
  const uint32_t src_h = image.source_height ? image.source_height : image.height;
  const FrameFit fit = FitFrame(out_w, out_h, src_w, src_h);
  const plume::RenderViewport &vp = fit.viewport;
  cmd->setViewports(vp);
  cmd->setScissors(plume::RenderRect(int32_t(vp.x), int32_t(vp.y), int32_t(vp.x + vp.width),
                                     int32_t(vp.y + vp.height)));

  cmd->setGraphicsPipelineLayout(s.utility_layout.get());
  cmd->setPipeline(s.present_pipeline.get());
  cmd->setGraphicsDescriptorSet(s.texture_set.get(), 0);
  cmd->setGraphicsDescriptorSet(s.sampler_set.get(), 1);

  UtilityPush push{};
  // The frame's share of the texture, less what the fit trims from its edges.
  const float frame_u = image.width ? float(src_w) / float(image.width) : 1.0f;
  const float frame_v = image.height ? float(src_h) / float(image.height) : 1.0f;
  push.scale[0] = frame_u * fit.visible[0];
  push.scale[1] = frame_v * fit.visible[1];
  push.translate[0] = frame_u * (1.0f - fit.visible[0]) * 0.5f;
  push.translate[1] = frame_v * (1.0f - fit.visible[1]) * 0.5f;
  push.texture_index = image.descriptor;
  push.sampler_index = kLinearClampSamplerSlot;
  push.param0 = image.gamma > 0.0f ? image.gamma : s.output_gamma;
  // sa2-nx: the game's gamma ramp (not on banjo_renut_diag_show_texture's texture): its slot as param1's bits, 0 =
  // none (slots 0-2 are the null textures, never the ramp's).
  const uint32_t ramp_slot = image.gamma <= 0.0f && g_gamma.uploaded && g_gamma.slot != kInvalidDescriptor &&
                                     REXCVAR_GET(sa2_renut_gamma_ramp)
                                 ? g_gamma.slot
                                 : 0u;
  push.param1 = std::bit_cast<float>(ramp_slot);
  cmd->setGraphicsPushConstants(0, &push, 0, sizeof(push));
  {
    // SwordMan (Android): GPU marker (swordman_renut_gpu_markers).
    swordman::gpu_markers::Info marker_info;
    marker_info.kind = swordman::gpu_markers::kScanOut;
    const uint32_t marker = swordman::gpu_markers::Before(cmd, marker_info);
    cmd->drawInstanced(3, 1, 0, 0);
    swordman::gpu_markers::After(cmd, marker);
  }
}

#if defined(__ANDROID__)
// Zandatsu (renut/0019): present_effect on the scan-out, as the emulated GPU's presenter does it.
//   fsr: AMD FSR 1. EASU from the frame into an image of the scan-out's size when that is larger than the frame (else
//        the bilinear scan-out into it), then RCAS from that image to the output.
//   cas: the bilinear scan-out into that image, then AMD CAS (sharpen only) from it to the output.
// The game's gamma ramp and the output gamma go with the second pass. bilinear, the diagnostic texture view and a
// pipeline that failed to build: the single pass of RecordScanOut. The captures (CaptureFrameLocked) stay bilinear.
constexpr plume::RenderFormat kEffectFormat = plume::RenderFormat::R8G8B8A8_UNORM;  // kSwapChainFormat (video.cpp)

enum class Effect { kBilinear, kFsr, kCas, kSgsr };

struct PresentEffect {
  bool built = false, failed = false;
  std::unique_ptr<plume::RenderShader> easu_ps, rcas_ps, cas_ps, sgsr_ps;
  std::unique_ptr<plume::RenderPipeline> easu, linear, rcas, cas, sgsr;  // linear: present_ps into the image
  std::unique_ptr<plume::RenderTexture> target;
  std::unique_ptr<plume::RenderTextureView> view;
  std::unique_ptr<plume::RenderFramebuffer> framebuffer;
  uint32_t slot = kInvalidDescriptor, width = 0, height = 0;
};
PresentEffect g_effect;

std::unique_ptr<plume::RenderPipeline> EffectPipeline(VideoState &s, plume::RenderShader *ps, const char *name) {
  plume::RenderGraphicsPipelineDesc desc;
  desc.pipelineLayout = s.utility_layout.get();
  desc.vertexShader = s.present_vs.get();
  desc.pixelShader = ps;
  desc.primitiveTopology = plume::RenderPrimitiveTopology::TRIANGLE_LIST;
  desc.cullMode = plume::RenderCullMode::NONE;
  desc.renderTargetCount = 1;
  desc.renderTargetFormat[0] = kEffectFormat;
  desc.renderTargetBlend[0] = plume::RenderBlendDesc::Copy();
  desc.depthTargetFormat = plume::RenderFormat::UNKNOWN;
  std::unique_ptr<plume::RenderPipeline> pipeline = s.device->createGraphicsPipeline(desc);
  if (pipeline)
    pipeline->setName(name);
  return pipeline;
}

// Once, the first time an effect is asked for.
bool BuildEffectPipelines(VideoState &s) {
  PresentEffect &e = g_effect;
  if (e.built || e.failed)
    return e.built;
  e.easu_ps = CreateHostShader(s.device.get(), RENUT_HOST_SHADER(present_easu_ps), "present_easu_ps");
  e.rcas_ps = CreateHostShader(s.device.get(), RENUT_HOST_SHADER(present_rcas_ps), "present_rcas_ps");
  e.cas_ps = CreateHostShader(s.device.get(), RENUT_HOST_SHADER(present_cas_ps), "present_cas_ps");
  e.sgsr_ps = CreateHostShader(s.device.get(), RENUT_HOST_SHADER(present_sgsr_ps), "present_sgsr_ps");
  if (e.easu_ps && e.rcas_ps && e.cas_ps && e.sgsr_ps && s.present_ps) {
    e.easu = EffectPipeline(s, e.easu_ps.get(), "renut present: FSR EASU");
    e.linear = EffectPipeline(s, s.present_ps.get(), "renut present: bilinear to the effect image");
    e.rcas = EffectPipeline(s, e.rcas_ps.get(), "renut present: FSR RCAS");
    e.cas = EffectPipeline(s, e.cas_ps.get(), "renut present: CAS");
    e.sgsr = EffectPipeline(s, e.sgsr_ps.get(), "renut present: SGSR1 Edge Direction");
  }
  e.built = e.easu && e.linear && e.rcas && e.cas && e.sgsr;
  e.failed = !e.built;
  if (e.failed)
    RGPU_ERROR("present_effect: the FSR/CAS/SGSR pipelines failed to build; bilinear scan-out");
  else
    RGPU_INFO("present_effect: FSR 1 (EASU + RCAS), CAS and SGSR 1 Edge pipelines ready");
  return e.built;
}

// The image between the passes, the scan-out's size (one bindless slot, kept).
bool EnsureEffectTarget(VideoState &s, uint32_t w, uint32_t h) {
  PresentEffect &e = g_effect;
  if (e.target && e.width == w && e.height == h)
    return true;
  if (e.target) {
    detail::WaitAllSubmitted(s);  // the frames in flight still read the old one (only on a resize)
    WaitInterpListsLocked(s);
  }
  e.framebuffer.reset();
  e.view.reset();
  e.target.reset();
  e.width = e.height = 0;
  plume::RenderTextureDesc desc = plume::RenderTextureDesc::Texture2D(w, h, 1, kEffectFormat);
  desc.flags |= plume::RenderTextureFlag::RENDER_TARGET;
  e.target = s.device->createTexture(desc);
  if (!e.target)
    return false;
  e.target->setName("renut present effect image");
  e.view = e.target->createTextureView(plume::RenderTextureViewDesc::Texture2D(kEffectFormat));
  const plume::RenderTexture *attachment = e.target.get();
  e.framebuffer = s.device->createFramebuffer(plume::RenderFramebufferDesc(&attachment, 1));
  if (e.slot == kInvalidDescriptor)
    e.slot = Video::AllocateTextureSlotLocked();
  if (!e.view || !e.framebuffer || e.slot == kInvalidDescriptor) {
    e.framebuffer.reset();
    e.view.reset();
    e.target.reset();
    return false;
  }
  Video::SetTextureSlotLocked(e.slot, e.target.get(), e.view.get());
  e.width = w;
  e.height = h;
  RGPU_INFO("present_effect: effect image {}x{}", w, h);
  return true;
}

// Before the output's render pass: the first pass into the effect image. The effect the scan-out then takes
// (RecordEffectScanOut), bilinear when there is none.
Effect RecordEffectPrePass(VideoState &s, const PresentImage &image, uint32_t out_w, uint32_t out_h) {
  const std::string &name = REXCVAR_GET(present_effect);
  const Effect effect = name == "fsr"    ? Effect::kFsr
                        : name == "cas"  ? Effect::kCas
                        : name == "sgsr" ? Effect::kSgsr
                                         : Effect::kBilinear;
  if (effect == Effect::kBilinear || image.gamma > 0.0f)  // image.gamma: banjo_renut_diag_show_texture, as it is
    return Effect::kBilinear;
  // Zandatsu (renut/0058): SGSR1 Edge Direction is single-pass — no intermediate texture or extra render pass.
  if (effect == Effect::kSgsr) {
    if (!BuildEffectPipelines(s))
      return Effect::kBilinear;
    if (image.layout && *image.layout != plume::RenderTextureLayout::SHADER_READ) {
      s.command_list->barriers(plume::RenderBarrierStage::GRAPHICS,
                               plume::RenderTextureBarrier(image.texture, plume::RenderTextureLayout::SHADER_READ));
      *image.layout = plume::RenderTextureLayout::SHADER_READ;
    }
    return Effect::kSgsr;
  }
  const uint32_t src_w = image.source_width ? image.source_width : image.width;
  const uint32_t src_h = image.source_height ? image.source_height : image.height;
  const FrameFit fit = FitFrame(out_w, out_h, src_w, src_h);
  const uint32_t w = uint32_t(fit.viewport.width + 0.5f), h = uint32_t(fit.viewport.height + 0.5f);
  if (!w || !h || !BuildEffectPipelines(s) || !EnsureEffectTarget(s, w, h))
    return Effect::kBilinear;
  PresentEffect &e = g_effect;
  plume::RenderCommandList *cmd = s.command_list;
  if (image.layout && *image.layout != plume::RenderTextureLayout::SHADER_READ) {
    cmd->barriers(plume::RenderBarrierStage::GRAPHICS,
                  plume::RenderTextureBarrier(image.texture, plume::RenderTextureLayout::SHADER_READ));
    *image.layout = plume::RenderTextureLayout::SHADER_READ;
  }
  cmd->barriers(plume::RenderBarrierStage::GRAPHICS,
                plume::RenderTextureBarrier(e.target.get(), plume::RenderTextureLayout::COLOR_WRITE));
  cmd->setFramebuffer(e.framebuffer.get());
  cmd->setViewports(plume::RenderViewport(0.0f, 0.0f, float(w), float(h)));
  cmd->setScissors(plume::RenderRect(0, 0, int32_t(w), int32_t(h)));
  cmd->setGraphicsPipelineLayout(s.utility_layout.get());
  // EASU only upscales: a frame as large as the output or larger goes in bilinear (FSR is then RCAS alone).
  const bool easu = effect == Effect::kFsr && (float(w) > float(src_w) * fit.visible[0] + 0.5f ||
                                               float(h) > float(src_h) * fit.visible[1] + 0.5f);
  cmd->setPipeline(easu ? e.easu.get() : e.linear.get());
  cmd->setGraphicsDescriptorSet(s.texture_set.get(), 0);
  cmd->setGraphicsDescriptorSet(s.sampler_set.get(), 1);
  UtilityPush push{};
  // As RecordScanOut: the frame's share of the texture, less what the fit trims from its edges.
  const float frame_u = image.width ? float(src_w) / float(image.width) : 1.0f;
  const float frame_v = image.height ? float(src_h) / float(image.height) : 1.0f;
  push.scale[0] = frame_u * fit.visible[0];
  push.scale[1] = frame_v * fit.visible[1];
  push.translate[0] = frame_u * (1.0f - fit.visible[0]) * 0.5f;
  push.translate[1] = frame_v * (1.0f - fit.visible[1]) * 0.5f;
  push.texture_index = image.descriptor;
  push.sampler_index = kLinearClampSamplerSlot;
  // EASU: the output's size; present_ps: no gamma and no ramp here (the second pass applies them).
  push.param0 = easu ? float(w) : 1.0f;
  push.param1 = easu ? float(h) : 0.0f;
  cmd->setGraphicsPushConstants(0, &push, 0, sizeof(push));
  cmd->drawInstanced(3, 1, 0, 0);
  cmd->setFramebuffer(nullptr);
  cmd->barriers(plume::RenderBarrierStage::GRAPHICS,
                plume::RenderTextureBarrier(e.target.get(), plume::RenderTextureLayout::SHADER_READ));
  return effect;
}

// In the output's render pass, in place of RecordScanOut: RCAS, CAS or single-pass SGSR1 Edge, with gamma ramp.
void RecordEffectScanOut(VideoState &s, const PresentImage &image, uint32_t out_w, uint32_t out_h, Effect effect) {
  const PresentEffect &e = g_effect;
  plume::RenderCommandList *cmd = s.command_list;
  const uint32_t src_w = image.source_width ? image.source_width : image.width;
  const uint32_t src_h = image.source_height ? image.source_height : image.height;
  const FrameFit fit = FitFrame(out_w, out_h, src_w, src_h);
  const plume::RenderViewport &vp = fit.viewport;
  cmd->setViewports(vp);
  cmd->setScissors(plume::RenderRect(int32_t(vp.x), int32_t(vp.y), int32_t(vp.x + vp.width),
                                     int32_t(vp.y + vp.height)));
  cmd->setGraphicsPipelineLayout(s.utility_layout.get());
  cmd->setPipeline(effect == Effect::kFsr    ? e.rcas.get()
                   : effect == Effect::kSgsr ? e.sgsr.get()
                                             : e.cas.get());
  cmd->setGraphicsDescriptorSet(s.texture_set.get(), 0);
  cmd->setGraphicsDescriptorSet(s.sampler_set.get(), 1);
  UtilityPush push{};
  if (effect == Effect::kSgsr) {
    const float frame_u = image.width ? float(src_w) / float(image.width) : 1.0f;
    const float frame_v = image.height ? float(src_h) / float(image.height) : 1.0f;
    push.scale[0] = frame_u * fit.visible[0];
    push.scale[1] = frame_v * fit.visible[1];
    push.translate[0] = frame_u * (1.0f - fit.visible[0]) * 0.5f;
    push.translate[1] = frame_v * (1.0f - fit.visible[1]) * 0.5f;
    push.texture_index = image.descriptor;
    push.sampler_index = kLinearClampSamplerSlot;
  } else {
    push.scale[0] = push.scale[1] = 1.0f;
    push.texture_index = e.slot;
    // The shaders read the image with Load: the sampler's word carries the sharpness (a float's bits).
    const float sharpness = effect == Effect::kFsr ? float(REXCVAR_GET(present_fsr_sharpness_reduction))
                                                   : float(REXCVAR_GET(present_cas_additional_sharpness));
    push.sampler_index = std::bit_cast<uint32_t>(sharpness);
  }
  push.param0 = s.output_gamma;
  const uint32_t ramp_slot =
      g_gamma.uploaded && g_gamma.slot != kInvalidDescriptor && REXCVAR_GET(sa2_renut_gamma_ramp) ? g_gamma.slot : 0u;
  push.param1 = std::bit_cast<float>(ramp_slot);
  cmd->setGraphicsPushConstants(0, &push, 0, sizeof(push));
  swordman::gpu_markers::Info marker_info;
  marker_info.kind = swordman::gpu_markers::kScanOut;
  const uint32_t marker = swordman::gpu_markers::Before(cmd, marker_info);
  cmd->drawInstanced(3, 1, 0, 0);
  swordman::gpu_markers::After(cmd, marker);
}
#endif

#if defined(__ANDROID__)
// Zandatsu (renut/0025): "120 FPS (interpolated)" in Renut's final pass, the emulated GPU's dbz3_frame_interpolation
// (patch 0092, same cvars and the same maths: shaders/host/frame_interp_ps.hlsl). Each new frame of the game (60 a
// second) is presented twice: first a frame generated halfway between the previous one and it, then itself; FIFO at
// 120 Hz shows them one vblank apart. The generated frame goes with the frame's own command list (the game's draws,
// the interpolation passes, its scan-out); the real one with a small list of its own after it (g_interp.lists), so
// the frame ring keeps its two frames in flight. Only with a display at 100 Hz or more and without the 30 FPS
// frame skip; anything else (first frame, a size change) presents the frame alone.
struct InterpPush {
  float scale[2];  // present_vs
  float translate[2];
  uint32_t pass, cur, prev, q_prev, q_cur, s_prev, s_cur, vs, v8, rows, cut, k, quality, mode, full_w, full_h;
};
static_assert(sizeof(InterpPush) == 80);

struct InterpTarget {
  std::unique_ptr<plume::RenderTexture> texture;
  std::unique_ptr<plume::RenderTextureView> view;
  std::unique_ptr<plume::RenderFramebuffer> framebuffer;
  plume::RenderTextureLayout layout = plume::RenderTextureLayout::UNKNOWN;
  uint32_t slot = kInvalidDescriptor, width = 0, height = 0;
};

struct FrameInterp {
  bool built = false, failed = false;
  std::unique_ptr<plume::RenderPipelineLayout> layout;
  std::unique_ptr<plume::RenderShader> ps;
  std::unique_ptr<plume::RenderPipeline> rgba8, rgba16f, r32f, gen;
  InterpTarget q[2], s[2], hist[2], vs, v8, rows, cut, image;
  std::unique_ptr<plume::RenderFramebuffer> gen_fb[2];  // image + hist[i]
  uint32_t width = 0, height = 0, k = 1, index = 0;
  bool history = false;
  // The real frame's present after the generated one.
  std::unique_ptr<plume::RenderCommandList> lists[kFramesInFlight];
  std::unique_ptr<plume::RenderCommandFence> fences[kFramesInFlight];
  std::unique_ptr<plume::RenderCommandSemaphore> acquire[kFramesInFlight];
  bool submitted[kFramesInFlight] = {};
  uint32_t extra = 0;
  bool logged = false;
};
FrameInterp g_interp;

void WaitInterpListsLocked(VideoState &s) {
  for (uint32_t i = 0; i < kFramesInFlight; ++i) {
    if (g_interp.submitted[i]) {
      render_thread::WaitScope wait;
      s.queue->waitForCommandFence(g_interp.fences[i].get());
      g_interp.submitted[i] = false;
    }
  }
}

bool InterpOn() {
  if (!rex::cvar::Query<bool>("dbz3_frame_interpolation"))
    return false;
  const std::string skip = rex::cvar::GetFlagByName("dbz3_frameskip");
  if (!skip.empty() && std::atoi(skip.c_str()) > 0)
    return false;
  return rex::perf::GetDisplayRefreshRate() >= 100.0f;
}

std::unique_ptr<plume::RenderPipeline> InterpPipeline(VideoState &s, plume::RenderFormat format, uint32_t targets,
                                                      const char *name) {
  plume::RenderGraphicsPipelineDesc desc;
  desc.pipelineLayout = g_interp.layout.get();
  desc.vertexShader = s.present_vs.get();
  desc.pixelShader = g_interp.ps.get();
  desc.primitiveTopology = plume::RenderPrimitiveTopology::TRIANGLE_LIST;
  desc.cullMode = plume::RenderCullMode::NONE;
  desc.renderTargetCount = targets;
  for (uint32_t i = 0; i < targets; ++i) {
    desc.renderTargetFormat[i] = format;
    desc.renderTargetBlend[i] = plume::RenderBlendDesc::Copy();
  }
  desc.depthTargetFormat = plume::RenderFormat::UNKNOWN;
  std::unique_ptr<plume::RenderPipeline> pipeline = s.device->createGraphicsPipeline(desc);
  if (pipeline)
    pipeline->setName(name);
  return pipeline;
}

bool BuildInterp(VideoState &s) {
  FrameInterp &f = g_interp;
  if (f.built || f.failed)
    return f.built;
  plume::RenderDescriptorSetBuilder textures;  // the bindless tables, as BuildUtilityLayout's
  textures.begin();
  textures.addTexture(0, kTextureDescriptorCount);
  textures.end(true, kTextureDescriptorCount);
  plume::RenderDescriptorSetBuilder samplers;
  samplers.begin();
  samplers.addSampler(0, kSamplerDescriptorCount);
  samplers.end(true, kSamplerDescriptorCount);
  plume::RenderPipelineLayoutBuilder layout;
  layout.begin(false, true);
  layout.addDescriptorSet(textures);  // set 0 -> t0, space0
  layout.addDescriptorSet(samplers);  // set 1 -> s0, space1
  layout.addPushConstant(0, 2, sizeof(InterpPush),
                         plume::RenderShaderStageFlag::VERTEX | plume::RenderShaderStageFlag::PIXEL);
  layout.end();
  f.layout = layout.create(s.device.get());
  f.ps = CreateHostShader(s.device.get(), RENUT_HOST_SHADER(frame_interp_ps), "frame_interp_ps");
  if (f.layout && f.ps && s.present_vs) {
    f.rgba8 = InterpPipeline(s, plume::RenderFormat::R8G8B8A8_UNORM, 1, "renut frame interpolation (rgba8)");
    f.rgba16f = InterpPipeline(s, plume::RenderFormat::R16G16B16A16_FLOAT, 1, "renut frame interpolation (rgba16f)");
    f.r32f = InterpPipeline(s, plume::RenderFormat::R32_FLOAT, 1, "renut frame interpolation (r32f)");
    f.gen = InterpPipeline(s, plume::RenderFormat::R8G8B8A8_UNORM, 2, "renut frame interpolation (generated)");
  }
  bool lists = true;
  for (uint32_t i = 0; i < kFramesInFlight && lists; ++i) {
    f.lists[i] = s.queue->createCommandList();
    f.fences[i] = s.device->createCommandFence();
    f.acquire[i] = s.device->createCommandSemaphore();
    lists = f.lists[i] && f.fences[i] && f.acquire[i];
  }
  f.built = f.rgba8 && f.rgba16f && f.r32f && f.gen && lists;
  f.failed = !f.built;
  if (f.failed)
    RGPU_ERROR("dbz3_frame_interpolation: the pipelines failed to build; 60 FPS");
  else
    RGPU_INFO("dbz3_frame_interpolation: pipelines ready");
  return f.built;
}

bool MakeInterpTarget(VideoState &s, InterpTarget &t, uint32_t w, uint32_t h, plume::RenderFormat format,
                      const char *name, plume::RenderTextureFlags extra_flags = plume::RenderTextureFlag::NONE) {
  t.framebuffer.reset();
  t.view.reset();
  t.texture.reset();
  t.layout = plume::RenderTextureLayout::UNKNOWN;
  plume::RenderTextureDesc desc = plume::RenderTextureDesc::Texture2D(w, h, 1, format);
  desc.flags |= plume::RenderTextureFlag::RENDER_TARGET | extra_flags;
  t.texture = s.device->createTexture(desc);
  if (!t.texture)
    return false;
  t.texture->setName(name);
  t.view = t.texture->createTextureView(plume::RenderTextureViewDesc::Texture2D(format));
  const plume::RenderTexture *attachment = t.texture.get();
  t.framebuffer = s.device->createFramebuffer(plume::RenderFramebufferDesc(&attachment, 1));
  if (t.slot == kInvalidDescriptor)
    t.slot = Video::AllocateTextureSlotLocked();
  if (!t.view || !t.framebuffer || t.slot == kInvalidDescriptor)
    return false;
  Video::SetTextureSlotLocked(t.slot, t.texture.get(), t.view.get());
  t.width = w;
  t.height = h;
  return true;
}

// The images of a frame size (k = round(width / 1280), as patch 0092's).
bool EnsureInterpTargets(VideoState &s, uint32_t w, uint32_t h) {
  FrameInterp &f = g_interp;
  if (f.width == w && f.height == h)
    return true;
  if (f.width) {
    detail::WaitAllSubmitted(s);  // the frames in flight still read the old ones (a size change)
    WaitInterpListsLocked(s);
  }
  f.width = f.height = 0;
  f.history = false;
  const uint32_t k = std::max(1u, uint32_t(std::lround(float(w) / 1280.0f)));
  const uint32_t qw = (w + 4 * k - 1) / (4 * k), qh = (h + 4 * k - 1) / (4 * k);
  const uint32_t sw = (qw + 3) / 4, sh = (qh + 3) / 4;
  const uint32_t bw = (qw + 1) / 2, bh = (qh + 1) / 2;
  constexpr plume::RenderFormat rgba8 = plume::RenderFormat::R8G8B8A8_UNORM;
  constexpr plume::RenderFormat rgba16f = plume::RenderFormat::R16G16B16A16_FLOAT;
  bool ok = MakeInterpTarget(s, f.image, w, h, rgba8, "renut interpolation: generated frame") &&
            MakeInterpTarget(s, f.vs, sw, sh, rgba16f, "renut interpolation: coarse motion") &&
            MakeInterpTarget(s, f.v8, bw, bh, rgba16f, "renut interpolation: block motion") &&
            MakeInterpTarget(s, f.rows, 1, bh, plume::RenderFormat::R32_FLOAT, "renut interpolation: cut rows") &&
            MakeInterpTarget(s, f.cut, 1, 1, plume::RenderFormat::R32_FLOAT, "renut interpolation: cut");
  for (uint32_t i = 0; i < 2 && ok; ++i) {
    ok = MakeInterpTarget(s, f.q[i], qw, qh, rgba8, "renut interpolation: Q") &&
         MakeInterpTarget(s, f.s[i], sw, sh, rgba8, "renut interpolation: S") &&
         MakeInterpTarget(s, f.hist[i], w, h, rgba8, "renut interpolation: history");
    if (ok) {
      const plume::RenderTexture *attachments[] = {f.image.texture.get(), f.hist[i].texture.get()};
      f.gen_fb[i] = s.device->createFramebuffer(plume::RenderFramebufferDesc(attachments, 2));
      ok = f.gen_fb[i] != nullptr;
    }
  }
  if (!ok) {
    RGPU_ERROR("dbz3_frame_interpolation: images for {}x{} failed; 60 FPS", w, h);
    f.failed = true;
    return false;
  }
  f.width = w;
  f.height = h;
  f.k = k;
  RGPU_INFO("dbz3_frame_interpolation: {}x{} (k {}, motion blocks {}x{})", w, h, k, bw, bh);
  return true;
}

void InterpToLayout(plume::RenderCommandList *cmd, InterpTarget &t, plume::RenderTextureLayout layout) {
  if (t.layout == layout)
    return;
  cmd->barriers(plume::RenderBarrierStage::GRAPHICS, plume::RenderTextureBarrier(t.texture.get(), layout));
  t.layout = layout;
}

void InterpPass(VideoState &s, plume::RenderPipeline *pipeline, plume::RenderFramebuffer *framebuffer,
                std::initializer_list<InterpTarget *> targets, InterpPush push) {
  plume::RenderCommandList *cmd = s.command_list;
  for (InterpTarget *t : targets)
    InterpToLayout(cmd, *t, plume::RenderTextureLayout::COLOR_WRITE);
  const InterpTarget &first = **targets.begin();
  cmd->setFramebuffer(framebuffer);
  cmd->setViewports(plume::RenderViewport(0.0f, 0.0f, float(first.width), float(first.height)));
  cmd->setScissors(plume::RenderRect(0, 0, int32_t(first.width), int32_t(first.height)));
  cmd->setGraphicsPipelineLayout(g_interp.layout.get());
  cmd->setPipeline(pipeline);
  cmd->setGraphicsDescriptorSet(s.texture_set.get(), 0);
  cmd->setGraphicsDescriptorSet(s.sampler_set.get(), 1);
  cmd->setGraphicsPushConstants(0, &push, 0, sizeof(push));
  cmd->drawInstanced(3, 1, 0, 0);
  cmd->setFramebuffer(nullptr);
  for (InterpTarget *t : targets)
    InterpToLayout(cmd, *t, plume::RenderTextureLayout::SHADER_READ);
}

#if defined(SM_HAS_ZEROFG) && SM_HAS_ZEROFG
// Zandatsu (Phase 6 / renut/0067): ZeroFG v1.1.0 (ReallyZero / Zero) optical-flow frame generation on Vulkan 1.3.
// Works for both 30->60 FPS (with dbz3_frameskip=1 on 60/120 Hz) and 60->120 FPS (on >=100 Hz displays).
struct ZeroFGState {
  std::unique_ptr<zerofg::Interpolator> interp;
  std::string active_mode;
  bool unsupported = false;
  bool lists_ready = false;
  std::unique_ptr<plume::RenderPipeline> copy_pipeline;
  // 3-slot history ring + per-frame-in-flight output so frame N+1 never overwrites frame N while on the GPU.
  static constexpr uint32_t kHistCount = 3;
  InterpTarget hist[kHistCount];
  InterpTarget output[kFramesInFlight];
  uint32_t width = 0, height = 0, index = 0, frame_ctx = 0;
  uint64_t sequence = 0;
  bool history = false;
};
ZeroFGState g_zerofg;

bool EnsureInterpListsOnlyLocked(VideoState &s) {
  if (g_zerofg.lists_ready)
    return true;
  FrameInterp &f = g_interp;
  for (uint32_t i = 0; i < kFramesInFlight; ++i) {
    if (!f.lists[i])
      f.lists[i] = s.queue->createCommandList();
    if (!f.fences[i])
      f.fences[i] = s.device->createCommandFence();
    if (!f.acquire[i])
      f.acquire[i] = s.device->createCommandSemaphore();
    if (!f.lists[i] || !f.fences[i] || !f.acquire[i])
      return false;
  }
  g_zerofg.lists_ready = true;
  return true;
}

extern "C" uint32_t swordman_renut_frame_refreshes();

bool ZeroFGOn(std::string &mode_out) {
  mode_out = REXCVAR_GET(swordman_zerofg_mode);
  if (mode_out != "reallyzero" && mode_out != "zero")
    return false;
  const std::string skip = rex::cvar::GetFlagByName("dbz3_frameskip");
  const bool fps30 = !skip.empty() && std::atoi(skip.c_str()) > 0;
  if (fps30)
    return true;  // 30 -> 60 FPS works on 60 Hz and 120 Hz displays
  // Zandatsu (renut/0069, issue #131): in 60->120 mode, pause ZeroFG during 30 fps videos/cutscenes/menus
  // (swordman_renut_frame_refreshes() >= 2) to avoid cadence jitter and optical-flow flicker on cuts.
  if (swordman_renut_frame_refreshes() >= 2)
    return false;
  return rex::perf::GetDisplayRefreshRate() >= 100.0f;  // 60 -> 120 FPS needs >=100 Hz
}

void CopyToZeroFGHistoryLocked(VideoState &s, const PresentImage &image, InterpTarget &dst, uint32_t src_w,
                               uint32_t src_h, uint32_t dst_w, uint32_t dst_h) {
  plume::RenderCommandList *cmd = s.command_list;
  if (image.layout && *image.layout != plume::RenderTextureLayout::SHADER_READ) {
    cmd->barriers(plume::RenderBarrierStage::GRAPHICS,
                  plume::RenderTextureBarrier(image.texture, plume::RenderTextureLayout::SHADER_READ));
    *image.layout = plume::RenderTextureLayout::SHADER_READ;
  }
  InterpToLayout(cmd, dst, plume::RenderTextureLayout::COLOR_WRITE);
  cmd->setFramebuffer(dst.framebuffer.get());
  cmd->setViewports(plume::RenderViewport(0.0f, 0.0f, float(dst_w), float(dst_h)));
  cmd->setScissors(plume::RenderRect(0, 0, int32_t(dst_w), int32_t(dst_h)));
  cmd->setGraphicsPipelineLayout(s.utility_layout.get());
  cmd->setPipeline(g_zerofg.copy_pipeline.get());
  cmd->setGraphicsDescriptorSet(s.texture_set.get(), 0);
  cmd->setGraphicsDescriptorSet(s.sampler_set.get(), 1);
  UtilityPush push{};
  push.scale[0] = image.width ? float(src_w) / float(image.width) : 1.0f;
  push.scale[1] = image.height ? float(src_h) / float(image.height) : 1.0f;
  push.texture_index = image.descriptor;
  push.sampler_index = kLinearClampSamplerSlot;
  push.param0 = 1.0f;  // linear copy (0.0 -> pow(c, 0.0) = 1.0 = pure white!)
  push.param1 = 0.0f;  // no gamma ramp (applied once at scan-out)
  cmd->setGraphicsPushConstants(0, &push, 0, sizeof(push));
  cmd->drawInstanced(3, 1, 0, 0);
  cmd->setFramebuffer(nullptr);
  InterpToLayout(cmd, dst, plume::RenderTextureLayout::SHADER_READ);
}

bool ZeroFGInterpolateLocked(VideoState &s, const PresentImage &image, PresentImage &out) {
  std::string mode;
  if (g_zerofg.unsupported || !ZeroFGOn(mode)) {
    g_zerofg.history = false;
    return false;
  }
  if (!image.texture || image.descriptor == kInvalidDescriptor || image.gamma > 0.0f) {
    g_zerofg.history = false;
    return false;
  }
  const uint32_t src_w = image.source_width ? image.source_width : image.width;
  const uint32_t src_h = image.source_height ? image.source_height : image.height;
  if (!src_w || !src_h || !EnsureInterpListsOnlyLocked(s) || !Video::EnsureCommandListLocked())
    return false;
  const int32_t max_h = REXCVAR_GET(swordman_zerofg_max_height);
  uint32_t w = src_w, h = src_h;
  if (max_h > 0 && h > uint32_t(max_h)) {
    h = uint32_t(max_h) & ~1u;
    w = std::max(2u, ((src_w * h + src_h / 2) / src_h) & ~1u);
  }

  auto *vk_dev = static_cast<plume::VulkanDevice *>(s.device.get());
  auto *vk_if = vk_dev ? vk_dev->renderInterface : nullptr;
  if (!vk_dev || !vk_if || !vk_if->getInstanceProcAddr ||
      vk_dev->effectiveApiVersion < VK_API_VERSION_1_3 || !vk_dev->synchronization2Supported) {
    g_zerofg.unsupported = true;
    RGPU_WARN("ZeroFG: indisponivel nesta GPU (requer Vulkan 1.3 + synchronization2; API 0x{:X}, sync2 {})",
              vk_dev ? vk_dev->effectiveApiVersion : 0u, vk_dev ? vk_dev->synchronization2Supported : false);
    return false;
  }

  if (!g_zerofg.copy_pipeline) {
    plume::RenderGraphicsPipelineDesc desc;
    desc.pipelineLayout = s.utility_layout.get();
    desc.vertexShader = s.present_vs.get();
    desc.pixelShader = s.present_ps.get();
    desc.primitiveTopology = plume::RenderPrimitiveTopology::TRIANGLE_LIST;
    desc.cullMode = plume::RenderCullMode::NONE;
    desc.renderTargetCount = 1;
    desc.renderTargetFormat[0] = plume::RenderFormat::R8G8B8A8_UNORM;
    desc.renderTargetBlend[0] = plume::RenderBlendDesc::Copy();
    desc.depthTargetFormat = plume::RenderFormat::UNKNOWN;
    g_zerofg.copy_pipeline = s.device->createGraphicsPipeline(desc);
    if (!g_zerofg.copy_pipeline) {
      g_zerofg.unsupported = true;
      return false;
    }
  }

  if (!g_zerofg.interp || g_zerofg.active_mode != mode) {
    if (g_zerofg.interp) {
      detail::WaitAllSubmitted(s);
      WaitInterpListsLocked(s);
      g_zerofg.interp.reset();
    }
    zerofg::CreateInfo ci{};
    ci.vulkan.instance = vk_if->instance;
    ci.vulkan.physical_device = vk_dev->physicalDevice;
    ci.vulkan.device = vk_dev->vk;
    ci.vulkan.get_instance_proc_addr = vk_if->getInstanceProcAddr;
    ci.mode = (mode == "zero") ? zerofg::Mode::kZero : zerofg::Mode::kReallyZero;
    // On Mali (0x13B5) and Qualcomm proprietary Adreno drivers (0x5143 without Turnip/Freedreno, e.g. Adreno
    // 735/750 E031.45 in issues #131/#136/#145), use Backend::kCompat (avoids subgroup/int16 compute flicker).
    const auto &gpu_desc = s.device->getDescription();
    const uint32_t vendor_id = uint32_t(gpu_desc.vendor);
    const bool is_mali = vendor_id == 0x13B5u;
    const bool is_turnip = gpu_desc.name.find("Turnip") != std::string::npos ||
                           gpu_desc.name.find("turnip") != std::string::npos ||
                           gpu_desc.name.find("Purple") != std::string::npos ||
                           gpu_desc.name.find("Freedreno") != std::string::npos;
    const bool use_compat = is_mali || (vendor_id == 0x5143u && !is_turnip);
    ci.backend = use_compat ? zerofg::Backend::kCompat : zerofg::Backend::kAuto;
    ci.frame_context_count = kFramesInFlight;
    ci.capabilities.effective_api_version = vk_dev->effectiveApiVersion;
    ci.capabilities.synchronization2_enabled = vk_dev->synchronization2Supported;
    ci.capabilities.shader_storage_image_extended_formats_enabled = vk_dev->shaderStorageImageExtendedFormatsSupported;
    ci.capabilities.maintenance4_supported = vk_dev->maintenance4Supported;
    ci.capabilities.maintenance4_enabled = vk_dev->maintenance4Supported;
    ci.capabilities.shader_int16_supported = vk_dev->shaderInt16Supported;
    ci.capabilities.shader_int16_enabled = vk_dev->shaderInt16Supported;
    ci.capabilities.subgroup_size_control_supported = vk_dev->subgroupSizeControlSupported;
    ci.capabilities.subgroup_size_control_enabled = vk_dev->subgroupSizeControlSupported;
    ci.capabilities.compute_full_subgroups_supported = vk_dev->computeFullSubgroupsSupported;
    ci.capabilities.compute_full_subgroups_enabled = vk_dev->computeFullSubgroupsSupported;
    ci.capabilities.subgroup_size = vk_dev->subgroupSize;
    ci.capabilities.subgroup_supported_stages = vk_dev->subgroupSupportedStages;
    ci.capabilities.subgroup_supported_operations = vk_dev->subgroupSupportedOperations;
    zerofg::Status st = zerofg::Status::kSuccess;
    g_zerofg.interp = zerofg::Interpolator::Create(ci, &st);
    if (!g_zerofg.interp || st != zerofg::Status::kSuccess) {
      RGPU_ERROR("ZeroFG: Create({}) falhou (status {})", mode, int(st));
      g_zerofg.unsupported = true;
      return false;
    }
    g_zerofg.active_mode = mode;
    g_zerofg.width = g_zerofg.height = 0;
    g_zerofg.history = false;
    g_zerofg.sequence = 0;
    RGPU_INFO("ZeroFG v1.1.0: modo '{}' pronto ({:.0f} Hz)", mode, rex::perf::GetDisplayRefreshRate());
  }

  if (g_zerofg.width != w || g_zerofg.height != h) {
    if (g_zerofg.width) {
      detail::WaitAllSubmitted(s);
      WaitInterpListsLocked(s);
    }
    constexpr plume::RenderFormat rgba8 = plume::RenderFormat::R8G8B8A8_UNORM;
    bool ok = true;
    for (uint32_t k = 0; k < ZeroFGState::kHistCount && ok; ++k)
      ok = MakeInterpTarget(s, g_zerofg.hist[k], w, h, rgba8, "zerofg hist");
    for (uint32_t k = 0; k < kFramesInFlight && ok; ++k)
      ok = MakeInterpTarget(s, g_zerofg.output[k], w, h, rgba8, "zerofg output",
                            plume::RenderTextureFlag::STORAGE);
    if (!ok) {
      RGPU_ERROR("ZeroFG: falha ao criar texturas {}x{}", w, h);
      g_zerofg.unsupported = true;
      return false;
    }
    const zerofg::Status st = g_zerofg.interp->Resize(w, h, VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_UNORM);
    if (st != zerofg::Status::kSuccess) {
      RGPU_ERROR("ZeroFG: Resize({}x{}) falhou (status {})", w, h, int(st));
      g_zerofg.unsupported = true;
      return false;
    }
    g_zerofg.width = w;
    g_zerofg.height = h;
    g_zerofg.index = 0;
    g_zerofg.history = false;
    g_zerofg.sequence = 0;
    RGPU_INFO("ZeroFG: alvos {}x{} prontos (subgroup {})", w, h, vk_dev->subgroupSize);
  }

  const uint32_t i = g_zerofg.index;
  const uint32_t p = (i + ZeroFGState::kHistCount - 1) % ZeroFGState::kHistCount;
  const uint32_t next_i = (i + 1) % ZeroFGState::kHistCount;
  CopyToZeroFGHistoryLocked(s, image, g_zerofg.hist[i], src_w, src_h, w, h);
  ++g_zerofg.sequence;
  if (!g_zerofg.history) {
    g_zerofg.history = true;
    g_zerofg.index = next_i;
    return false;
  }

  // ZeroFG requires output.layout != VK_IMAGE_LAYOUT_UNDEFINED and transitions output back to output.layout.
  const uint32_t ctx = g_zerofg.frame_ctx;
  InterpTarget &out_target = g_zerofg.output[ctx];
  InterpToLayout(s.command_list, out_target, plume::RenderTextureLayout::SHADER_READ);

  auto make_zfg_image = [&](const InterpTarget &t, VkImageUsageFlags usage, uint64_t seq) {
    zerofg::Image zi{};
    const auto *vk_tex = static_cast<const plume::VulkanTexture *>(t.texture.get());
    const auto *vk_view = static_cast<const plume::VulkanTextureView *>(t.view.get());
    zi.image = vk_tex->vk;
    zi.view = vk_view->vk;
    zi.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    zi.format = VK_FORMAT_R8G8B8A8_UNORM;
    zi.width = w;
    zi.height = h;
    zi.usage = usage;
    zi.tiling = VK_IMAGE_TILING_OPTIMAL;
    zi.view_type = VK_IMAGE_VIEW_TYPE_2D;
    zi.creation_facts_known = true;
    zi.sequence = seq;
    return zi;
  };
  const VkImageUsageFlags kHistUsage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                       VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  const VkImageUsageFlags kOutUsage = kHistUsage | VK_IMAGE_USAGE_STORAGE_BIT;
  const zerofg::Image prev_img = make_zfg_image(g_zerofg.hist[p], kHistUsage, g_zerofg.sequence - 1);
  const zerofg::Image cur_img = make_zfg_image(g_zerofg.hist[i], kHistUsage, g_zerofg.sequence);
  const zerofg::Image out_img = make_zfg_image(out_target, kOutUsage, 0);

  // Drain the record worker so CopyToZeroFGHistoryLocked + InterpToLayout are played onto the real VkCommandBuffer
  // before ZeroFG records its Vulkan 1.3 compute dispatches directly into it.
  banjo::renut_gpu::record::Drain();
  plume::RenderCommandList *real_list = s.slot_list[s.frame] ? s.slot_list[s.frame] : s.command_lists[s.frame].get();
  VkCommandBuffer vk_cmd = static_cast<plume::VulkanCommandList *>(real_list)->vk;
  const zerofg::Status st =
      g_zerofg.interp->Interpolate(vk_cmd, ctx, prev_img, cur_img, 0.5f, out_img);
  g_zerofg.frame_ctx = (ctx + 1) % kFramesInFlight;
  g_zerofg.index = next_i;
  if (st != zerofg::Status::kSuccess) {
    static uint32_t err_log = 0;
    if (err_log++ < 8)
      RGPU_WARN("ZeroFG: Interpolate falhou (status {})", int(st));
    return false;
  }

  out = PresentImage{};
  out.texture = out_target.texture.get();
  out.layout = &out_target.layout;
  out.descriptor = out_target.slot;
  out.width = w;
  out.height = h;
  return true;
}
#endif

// Records the passes for the guest frame into the frame's list; true with the generated frame in out (none for the
// first frame after a start or a size change: the history is recorded, nothing to present yet).
bool InterpolateLocked(VideoState &s, const PresentImage &image, PresentImage &out) {
#if defined(SM_HAS_ZEROFG) && SM_HAS_ZEROFG
  if (ZeroFGInterpolateLocked(s, image, out))
    return true;
  {
    const std::string mode = REXCVAR_GET(swordman_zerofg_mode);
    if (!g_zerofg.unsupported && (mode == "reallyzero" || mode == "zero"))
      return false;  // ZeroFG selected (recording first history frame or paused during 30 fps cutscene)
  }
#endif
  FrameInterp &f = g_interp;
  if (f.failed)
    return false;
  if (!image.texture || image.descriptor == kInvalidDescriptor || image.gamma > 0.0f || !InterpOn()) {
    f.history = false;
    return false;
  }
  const uint32_t w = image.source_width ? image.source_width : image.width;
  const uint32_t h = image.source_height ? image.source_height : image.height;
  if (!w || !h || !BuildInterp(s) || !EnsureInterpTargets(s, w, h) || !Video::EnsureCommandListLocked())
    return false;
  if (!f.logged) {
    f.logged = true;
    RGPU_INFO("dbz3_frame_interpolation: on ({:.0f} Hz display)", rex::perf::GetDisplayRefreshRate());
  }
  plume::RenderCommandList *cmd = s.command_list;
  if (image.layout && *image.layout != plume::RenderTextureLayout::SHADER_READ) {
    cmd->barriers(plume::RenderBarrierStage::GRAPHICS,
                  plume::RenderTextureBarrier(image.texture, plume::RenderTextureLayout::SHADER_READ));
    *image.layout = plume::RenderTextureLayout::SHADER_READ;
  }
  const uint32_t i = f.index, p = i ^ 1u;
  InterpPush push{};
  push.scale[0] = push.scale[1] = 1.0f;
  push.cur = image.descriptor;
  push.prev = f.hist[p].slot;
  push.q_prev = f.q[p].slot;
  push.q_cur = f.q[i].slot;
  push.s_prev = f.s[p].slot;
  push.s_cur = f.s[i].slot;
  push.vs = f.vs.slot;
  push.v8 = f.v8.slot;
  push.rows = f.rows.slot;
  push.cut = f.cut.slot;
  push.k = f.k;
  push.quality = uint32_t(std::clamp(rex::cvar::Query<int32_t>("dbz3_frame_interpolation_quality"), 0, 2));
  push.full_w = w;
  push.full_h = h;
  const bool generate = f.history;
  push.mode = generate ? 0u : 1u;
  push.pass = 0;
  InterpPass(s, f.rgba8.get(), f.q[i].framebuffer.get(), {&f.q[i]}, push);
  push.pass = 1;
  InterpPass(s, f.rgba8.get(), f.s[i].framebuffer.get(), {&f.s[i]}, push);
  if (generate) {
    push.pass = 2;
    InterpPass(s, f.rgba16f.get(), f.vs.framebuffer.get(), {&f.vs}, push);
    push.pass = 3;
    InterpPass(s, f.rgba16f.get(), f.v8.framebuffer.get(), {&f.v8}, push);
    push.pass = 4;
    InterpPass(s, f.r32f.get(), f.rows.framebuffer.get(), {&f.rows}, push);
    push.pass = 5;
    InterpPass(s, f.r32f.get(), f.cut.framebuffer.get(), {&f.cut}, push);
  }
  push.pass = 6;
  InterpPass(s, f.gen.get(), f.gen_fb[i].get(), {&f.image, &f.hist[i]}, push);
  f.index = p;
  f.history = true;
  if (!generate)
    return false;
  out = PresentImage{};
  out.texture = f.image.texture.get();
  out.layout = &f.image.layout;
  out.descriptor = f.image.slot;
  out.width = w;
  out.height = h;
  return true;
}
#else
void WaitInterpListsLocked(VideoState &) {}
#endif

// banjo-nx: the test captures (banjo_renut_capture.h). CaptureFrame asks; the next Present, minimized or not, scans
// the guest image out once more into an offscreen target of the frame's size and reads it back.
struct FrameCapture {
  std::mutex mutex;
  std::condition_variable cv;
  std::atomic<uint64_t> requested{0};
  uint64_t served = 0;  // under mutex
  bool ok = false;
  rex::ui::RawImage image;
  // Render thread only. Kept between captures of one size (the recording takes one per frame); never in flight
  // between them, as each capture waits for the GPU.
  std::unique_ptr<plume::RenderTexture> target;
  std::unique_ptr<plume::RenderFramebuffer> framebuffer;
  std::unique_ptr<plume::RenderBuffer> readback;
  uint32_t width = 0, height = 0, row_texels = 0;
  uint64_t served_render = 0;
};
FrameCapture g_capture;

// The present pipeline's format (kSwapChainFormat in video.cpp).
constexpr plume::RenderFormat kCaptureFormat = plume::RenderFormat::B8G8R8A8_UNORM;

bool CaptureFrameLocked(VideoState &s, const PresentImage &image, rex::ui::RawImage &out) {
  const uint32_t w = image.source_width ? image.source_width : image.width;
  const uint32_t h = image.source_height ? image.source_height : image.height;
  if (!w || !h || !Video::EnsureCommandListLocked())
    return false;
  FrameCapture &c = g_capture;
  if (!c.target || c.width != w || c.height != h) {
    c.framebuffer.reset();
    c.target.reset();
    c.readback.reset();
    plume::RenderTextureDesc desc = plume::RenderTextureDesc::Texture2D(w, h, 1, kCaptureFormat);
    desc.flags |= plume::RenderTextureFlag::RENDER_TARGET;
    c.target = s.device->createTexture(desc);
    if (!c.target)
      return false;
    const plume::RenderTexture *attachment = c.target.get();
    c.framebuffer = s.device->createFramebuffer(plume::RenderFramebufferDesc(&attachment, 1));
    c.row_texels = (w + 63) & ~63u;  // D3D12 copies rows of 256-byte multiples
    c.readback = s.device->createBuffer(plume::RenderBufferDesc::ReadbackBuffer(uint64_t(c.row_texels) * h * 4));
    if (!c.framebuffer || !c.readback) {
      c.framebuffer.reset();
      c.target.reset();
      c.readback.reset();
      return false;
    }
    c.width = w;
    c.height = h;
  }
  plume::RenderCommandList *cmd = s.command_list;
  bool raw = false;
  bool raw_rgba = false;  // the frame texture's bytes are R G B A (else B G R A, as the scan-out's readback)
#if defined(PLUME_DEKO3D)
  if (REXCVAR_GET(banjo_renut_capture_raw) && IsDeko3D()) {
    const auto *t = static_cast<const plume::Deko3DTexture *>(image.texture);
    if (t && t->valid) {
      switch (t->desc.format) {
      case plume::RenderFormat::R8G8B8A8_TYPELESS:
      case plume::RenderFormat::R8G8B8A8_UNORM:
        raw = raw_rgba = true;
        break;
      case plume::RenderFormat::B8G8R8A8_UNORM:
        raw = true;
        break;
      default:
        break;
      }
    }
    static int logged = 0;
    if (t && logged++ < 4)
      RGPU_INFO("banjo_renut_capture_raw: frame texture {}x{} format {}{}", t->desc.width, t->desc.height,
                int(t->desc.format), raw ? "" : ": not 8-bit RGBA or BGRA, the scan-out is captured");
  }
#endif
  if (raw) {
    cmd->barriers(plume::RenderBarrierStage::COPY,
                  plume::RenderTextureBarrier(image.texture, plume::RenderTextureLayout::COPY_SOURCE));
    if (image.layout)
      *image.layout = plume::RenderTextureLayout::COPY_SOURCE;
    const plume::RenderBox box(0, 0, int32_t(w), int32_t(h));
    cmd->copyTextureRegion(
        plume::RenderTextureCopyLocation::PlacedFootprint(c.readback.get(), kCaptureFormat, w, h, 1, c.row_texels),
        plume::RenderTextureCopyLocation::Subresource(image.texture), 0, 0, 0, &box);
  } else {
  cmd->barriers(plume::RenderBarrierStage::GRAPHICS,
                plume::RenderTextureBarrier(c.target.get(), plume::RenderTextureLayout::COLOR_WRITE));
  cmd->setFramebuffer(c.framebuffer.get());
  RecordScanOut(s, image, w, h);
  cmd->setFramebuffer(nullptr);
  cmd->barriers(plume::RenderBarrierStage::COPY,
                plume::RenderTextureBarrier(c.target.get(), plume::RenderTextureLayout::COPY_SOURCE));
  cmd->copyTextureRegion(
      plume::RenderTextureCopyLocation::PlacedFootprint(c.readback.get(), kCaptureFormat, w, h, 1, c.row_texels),
      plume::RenderTextureCopyLocation::Subresource(c.target.get()));
  }
  // Submits the frame's work with the capture and waits; the next list starts with nothing bound.
  detail::SubmitAndWaitLocked(s);
  const auto *data = static_cast<const uint8_t *>(c.readback->map());
  if (!data)
    return false;
  out.width = w;
  out.height = h;
  out.stride = size_t(w) * 4;
  out.data.resize(size_t(w) * h * 4);
  for (uint32_t y = 0; y < h; ++y) {
    const uint8_t *row = data + size_t(y) * c.row_texels * 4;
    uint8_t *dest = out.data.data() + size_t(y) * w * 4;
    // B G R A -> R G B X; a raw RGBA frame texture is in order already (before 2026-10-17 it was swapped too: every
    // raw capture of the Ryujinx runs had red and blue exchanged, the screen itself did not).
    const uint32_t r = raw_rgba ? 0 : 2, b = raw_rgba ? 2 : 0;
    for (uint32_t x = 0; x < w; ++x) {
      dest[x * 4 + 0] = row[x * 4 + r];
      dest[x * 4 + 1] = row[x * 4 + 1];
      dest[x * 4 + 2] = row[x * 4 + b];
      dest[x * 4 + 3] = 0xFF;
    }
  }
  c.readback->unmap();
  return true;
}

// From PresentLocked: one relaxed load when nobody asked.
void ServeCaptureLocked(VideoState &s, const PresentImage *image) {
  FrameCapture &c = g_capture;
  const uint64_t requested = c.requested.load(std::memory_order_acquire);
  if (requested == c.served_render || !image || !image->texture || image->descriptor == kInvalidDescriptor)
    return;
  rex::ui::RawImage out;
  const bool ok = CaptureFrameLocked(s, *image, out);
  c.served_render = requested;
  {
    std::lock_guard lock(c.mutex);
    c.image = std::move(out);
    c.ok = ok;
    c.served = requested;
  }
  c.cv.notify_all();
}

// banjo_renut_diag_show_texture: the texture to show instead of the frame, when it has a 2D host texture and slot.
bool DiagTextureImageLocked(PresentImage &out) {
  static const std::string selector = REXCVAR_GET(banjo_renut_diag_show_texture);
  const u32 va = selector == "scene-depth" ? DiagnosticSceneDepthTextureLocked()
      : selector.empty() ? 0u : u32(std::strtoul(selector.c_str(), nullptr, 16));
  if (!va)
    return false;
  HostTexture *t = FindHostTextureLocked(va);
  if (!t || !t->texture || t->slot == UINT32_MAX || t->slot == kInvalidDescriptor ||
      t->dimension != TextureDimension::Tex2D || t->stacked)
    return false;
  out.texture = t->texture.get();
  out.layout = &t->layout;
  out.descriptor = t->slot;
  out.width = t->alloc_width;
  out.height = t->alloc_height;
  out.gamma = float(REXCVAR_GET(banjo_renut_diag_show_gamma));
  static u32 logged = 0;
  if (logged != va) {
    logged = va;
    RGPU_INFO("[diag-texture] {} -> {:08X}, {}x{}, format {}", selector, va, out.width, out.height, int(t->host_format));
  }
  return true;
}

// Zandatsu (renut/0025): kGenerated = the frame dbz3_frame_interpolation generated (its capture served before),
// kAfterGenerated = the real frame after it, from g_interp's own lists.
enum class PresentRole { kFrame, kGenerated, kAfterGenerated };

// Records the back-buffer pass and presents. Caller holds s.mutex.
void PresentLocked(VideoState &s, const PresentImage *image, PresentRole role = PresentRole::kFrame) {
#if defined(__ANDROID__)
  static std::atomic<uint32_t> diag_present_calls{0};
  const uint32_t diag_frame = diag_present_calls.fetch_add(1, std::memory_order_relaxed) + 1;
  const bool diag_log = diag_frame <= 3 || (diag_frame % 120) == 0;
  const auto diag_begin = std::chrono::steady_clock::now();
  if (diag_log) __android_log_print(ANDROID_LOG_INFO, "FIFA10-RENUT-PRESENT",
      "LOCKED begin frame=%u role=%u image=%p texture=%p descriptor=%u host_ready=%d",
      diag_frame, static_cast<unsigned>(role), static_cast<const void*>(image),
      image ? static_cast<void*>(image->texture) : nullptr,
      image ? image->descriptor : 0, s.host_ready ? 1 : 0);
#endif
  // Logs, once, why the GPU stopped if an earlier submission faulted.
  ReportDeviceLost(s.device.get());
  PresentImage diag_image;
  if (role == PresentRole::kFrame && image && DiagTextureImageLocked(diag_image))
    image = &diag_image;
#if defined(__ANDROID__)
  // SwordMan (Android): a new window after the background (video_internal.h).
  if (!detail::FollowAndroidWindow(s, REXCVAR_GET(renut_vsync))) {
    if (diag_log) __android_log_print(ANDROID_LOG_ERROR, "FIFA10-RENUT-PRESENT",
        "LOCKED abort frame=%u reason=FollowAndroidWindow", diag_frame);
    if (s.list_open)
      detail::SubmitAndAdvance(s, nullptr, nullptr);
    return;
  }
  if (diag_log) __android_log_print(ANDROID_LOG_INFO, "FIFA10-RENUT-PRESENT",
      "LOCKED window_ready frame=%u swapchain=%ux%u", diag_frame,
      s.swap_chain ? s.swap_chain->getWidth() : 0, s.swap_chain ? s.swap_chain->getHeight() : 0);
#endif
  ApplyVsync(s);
  if (s.swap_chain->needsResize() || s.resize_requested.exchange(false, std::memory_order_acq_rel))
    RebuildSwapChain(s);
  if (role != PresentRole::kAfterGenerated)  // Zandatsu (renut/0025): done before the generated frame
    UpdateGammaRampLocked(s);  // sa2-nx (2026-10-20): before the capture and the scan-out, which both apply it
  if (role == PresentRole::kFrame)
    ServeCaptureLocked(s, image);  // banjo-nx: test captures (banjo_renut_capture.h)
  if (s.swap_framebuffers.empty()) {
#if defined(__ANDROID__)
    if (diag_log) __android_log_print(ANDROID_LOG_ERROR, "FIFA10-RENUT-PRESENT",
        "LOCKED abort frame=%u reason=no_swap_framebuffers", diag_frame);
#endif
    // Minimized or failed resize: keep the frame ring moving without a present.
    if (s.list_open)
      detail::SubmitAndAdvance(s, nullptr, nullptr);
    return;
  }

#if defined(__ANDROID__)
  const bool after = role == PresentRole::kAfterGenerated;
  const uint32_t extra = g_interp.extra;
  // Zandatsu (renut/0030, Phase 6): o trabalho do jogo (e do ZeroFG) sai antes, e a saida para a tela vai numa lista
  // so dela tambem no kGenerated (evita o bug de recorte/cintilacao das Mali de 3 digitos nos frames gerados).
  const bool own = role != PresentRole::kAfterGenerated && UseOwnPresent(s);
  if (own && s.list_open)
    detail::SubmitAndAdvance(s, nullptr, nullptr);
  const uint32_t own_index = g_own.index;
  plume::RenderCommandSemaphore *acquire = own     ? g_own.acquire[own_index].get()
                                           : after ? g_interp.acquire[extra].get()
                                                   : s.acquire_semaphores[s.frame].get();
#else
  constexpr bool after = false;
  constexpr bool own = false;
  plume::RenderCommandSemaphore *acquire = s.acquire_semaphores[s.frame].get();
#endif
  uint32_t image_index = 0;
  auto acquire_image = [&] {
    render_thread::WaitScope wait;
    return s.swap_chain->acquireTexture(acquire, &image_index);
  };
#if defined(__ANDROID__)
  if (diag_log) __android_log_print(ANDROID_LOG_INFO, "FIFA10-RENUT-PRESENT",
      "ACQUIRE begin frame=%u framebuffer_count=%zu", diag_frame, s.swap_framebuffers.size());
#endif
  if (!acquire_image()) {
#if defined(__ANDROID__)
    if (diag_log) __android_log_print(ANDROID_LOG_WARN, "FIFA10-RENUT-PRESENT",
        "ACQUIRE failed frame=%u rebuilding_swapchain", diag_frame);
#endif
    RebuildSwapChain(s);
    if (!after && !own)
      acquire = s.acquire_semaphores[s.frame].get();
    if (s.swap_framebuffers.empty() || !acquire_image()) {
      if (s.list_open)
        detail::SubmitAndAdvance(s, nullptr, nullptr);
      return;
    }
  }
#if defined(__ANDROID__)
  if (diag_log) __android_log_print(ANDROID_LOG_INFO, "FIFA10-RENUT-PRESENT",
      "ACQUIRE ok frame=%u image_index=%u", diag_frame, image_index);
  // What s.command_list was (the frame's list when open, else none): uploads on the way (the overlay's textures) may
  // open the frame's list meanwhile, which then stays open for the next frame's draws.
  plume::RenderCommandList *outer = s.command_list;
  if (own) {
    if (g_own.submitted[own_index]) {
      render_thread::WaitScope wait;
      s.queue->waitForCommandFence(g_own.fences[own_index].get());
      g_own.submitted[own_index] = false;
    }
    s.command_list = g_own.lists[own_index].get();
    s.command_list->begin();
    s.own_present_list = true;
  } else if (after) {
    // The previous use of this list: two real frames ago.
    if (g_interp.submitted[extra]) {
      render_thread::WaitScope wait;
      s.queue->waitForCommandFence(g_interp.fences[extra].get());
      g_interp.submitted[extra] = false;
    }
    s.command_list = g_interp.lists[extra].get();
    s.command_list->begin();
  } else
#endif
  {
    if (!Video::EnsureCommandListLocked())
      return;
    static const uint32_t kProfileLabel = gpu_profile::Label("present and overlays");
    gpu_profile::Mark(s, kProfileLabel);
  }
  plume::RenderCommandList *cmd = s.command_list;
  plume::RenderTexture *back = s.swap_chain->getTexture(image_index);
  plume::RenderFramebuffer *back_fb = s.swap_framebuffers[image_index].get();
  const uint32_t out_w = s.swap_chain->getWidth();
  const uint32_t out_h = s.swap_chain->getHeight();

  const bool scan_out = image && image->texture && image->descriptor != kInvalidDescriptor;
#if defined(__ANDROID__)
  // Zandatsu (renut/0019): FSR/CAS's first pass, before the output's render pass.
  const Effect effect = scan_out ? RecordEffectPrePass(s, *image, out_w, out_h) : Effect::kBilinear;
#endif
  cmd->barriers(plume::RenderBarrierStage::GRAPHICS,
                plume::RenderTextureBarrier(back, plume::RenderTextureLayout::COLOR_WRITE));
  cmd->setFramebuffer(back_fb);
  // Letterbox bars (and the whole output when there is no guest image). banjo-nx (2026-10-19, GPU): not when the
  // frame covers the whole output, where the scan-out writes every pixel the clear would.
  bool covers = false;
  if (scan_out) {
    const FrameFit fit = FitFrame(out_w, out_h, image->source_width ? image->source_width : image->width,
                                  image->source_height ? image->source_height : image->height);
    covers = fit.viewport.x <= 0.0f && fit.viewport.y <= 0.0f && fit.viewport.x + fit.viewport.width >= float(out_w) &&
             fit.viewport.y + fit.viewport.height >= float(out_h);
  }
  if (!covers) {
    cmd->clearColor(0, plume::RenderColor(0.0f, 0.0f, 0.0f, 1.0f));
  }

#if defined(__ANDROID__)
  if (scan_out && effect != Effect::kBilinear)
    RecordEffectScanOut(s, *image, out_w, out_h, effect);
  else
#endif
  if (scan_out)
    RecordScanOut(s, *image, out_w, out_h);

  cmd->setViewports(plume::RenderViewport(0.0f, 0.0f, float(out_w), float(out_h)));
  cmd->setScissors(plume::RenderRect(0, 0, int32_t(out_w), int32_t(out_h)));
  // The SDK's own menus, then reNut's overlay over them.
  if (s.overlay_hook)
    s.overlay_hook(cmd, back_fb, out_w, out_h);
  overlay::DrawLocked(cmd, out_w, out_h);

  cmd->setFramebuffer(nullptr);
  cmd->barriers(plume::RenderBarrierStage::GRAPHICS,
                plume::RenderTextureBarrier(back, plume::RenderTextureLayout::PRESENT));

  plume::RenderCommandSemaphore *present_semaphore = s.present_semaphores[image_index].get();
#if defined(__ANDROID__)
  if (own) {
    s.own_present_list = false;
    cmd->end();
    if (s.command_list == cmd)
      s.command_list = outer;
    const plume::RenderCommandList *lists[] = {g_own.lists[own_index].get()};
    plume::RenderCommandSemaphore *acquires[] = {acquire};
    plume::RenderCommandSemaphore *signals[] = {present_semaphore};
    s.queue->executeCommandLists(lists, 1, acquires, 1, signals, 1, g_own.fences[own_index].get());
    g_own.submitted[own_index] = true;
    g_own.index = (own_index + 1) % kFramesInFlight;
  } else if (after) {
    cmd->end();
    if (s.command_list == cmd)
      s.command_list = outer;
    const plume::RenderCommandList *lists[] = {g_interp.lists[extra].get()};
    plume::RenderCommandSemaphore *acquires[] = {acquire};
    plume::RenderCommandSemaphore *signals[] = {present_semaphore};
    s.queue->executeCommandLists(lists, 1, acquires, 1, signals, 1, g_interp.fences[extra].get());
    g_interp.submitted[extra] = true;
    g_interp.extra = (extra + 1) % kFramesInFlight;
  } else
#endif
#if defined(__ANDROID__)
  if (diag_log) __android_log_print(ANDROID_LOG_INFO, "FIFA10-RENUT-PRESENT",
      "SUBMIT begin frame=%u back=%p extent=%ux%u scan_out=%d", diag_frame,
      static_cast<void*>(back), out_w, out_h, scan_out ? 1 : 0);
#endif
  detail::SubmitAndAdvance(s, acquire, present_semaphore);
#if defined(__ANDROID__)
  if (diag_log) __android_log_print(ANDROID_LOG_INFO, "FIFA10-RENUT-PRESENT",
      "SUBMIT returned frame=%u", diag_frame);
#endif
  plume::RenderCommandSemaphore *waits[] = {present_semaphore};
  bool presented;
#if defined(__ANDROID__)
  if (diag_log) __android_log_print(ANDROID_LOG_INFO, "FIFA10-RENUT-PRESENT",
      "SWAPCHAIN_PRESENT begin frame=%u image_index=%u vsync=%d", diag_frame,
      image_index, REXCVAR_GET(renut_vsync) ? 1 : 0);
#endif
  {
    // With vsync the present can hold until the display takes a frame.
    render_thread::WaitScope wait;
    presented = s.swap_chain->present(image_index, waits, 1);
  }
#if defined(__ANDROID__)
  if (diag_log) {
    const auto diag_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - diag_begin).count();
    __android_log_print(ANDROID_LOG_INFO, "FIFA10-RENUT-PRESENT",
        "LOCKED returned frame=%u presented=%d duration_ms=%lld", diag_frame,
        presented ? 1 : 0, static_cast<long long>(diag_ms));
  }
#endif
  if (!presented)
    s.resize_requested.store(true, std::memory_order_release);
}

} // namespace

namespace {

// A guest that has not presented for this long is stalled (loading, movie
// decode); the UI pump then presents the overlay on its own.
constexpr int64_t kGuestStallMs = 100;

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

} // namespace

// banjo-nx (2026-10-19, latency batch 3): the fences of the last guest presents' frames, as copies (the slot's fence is
// re-armed two frames later), for the display thread (renut_engine/display_sync.cpp) to test without waiting. Its own
// mutex: the render thread holds State().mutex for whole frames.
namespace {
constexpr uint32_t kPresentFences = 8;
struct PresentFence {
  uint64_t index = 0;
#if defined(PLUME_DEKO3D)
  plume::Deko3DFenceCopy fence;
#endif
};
std::mutex g_present_fence_mutex;
PresentFence g_present_fences[kPresentFences];
std::atomic<uint64_t> g_present_count{0};
} // namespace

void Video::SetGammaRamp(const uint8_t *big_endian_words) {
  GammaRamp &g = g_gamma;
  if (!big_endian_words || (g.seen_any && std::memcmp(g.seen, big_endian_words, sizeof(g.seen)) == 0))
    return;
  // A device that has no ramp yet (all zero) would black the picture out: the emulated display starts linear.
  bool any = false;
  for (uint32_t i = 0; i < sizeof(g.seen) && !any; ++i)
    any = big_endian_words[i] != 0;
  if (!any)
    return;
  std::memcpy(g.seen, big_endian_words, sizeof(g.seen));
  g.seen_any = true;
  {
    std::lock_guard lock(g.mutex);
    std::memcpy(g.words, big_endian_words, sizeof(g.words));
  }
  g.version.fetch_add(1, std::memory_order_acq_rel);
}

uint64_t Video::PresentCount() {
  return g_present_count.load(std::memory_order_acquire);
}

int Video::PresentDone(uint64_t index) {
#if defined(PLUME_DEKO3D)
  if (!index || index > g_present_count.load(std::memory_order_acquire))
    return -1;
  plume::Deko3DFenceCopy fence;
  {
    // Copied out: the test (an ioctl) runs without the mutex the render thread takes at every present.
    std::lock_guard lock(g_present_fence_mutex);
    const PresentFence &p = g_present_fences[index % kPresentFences];
    if (p.index != index)
      return 1;  // older than the ring: long finished (two frames in flight)
    fence = p.fence;
  }
  return plume::Deko3DFenceCopyDone(fence) ? 1 : 0;
#else
  (void)index;
  return -1;
#endif
}

void Video::Present(const PresentImage *image) {
  auto &s = State();
  if (s.shutting_down.load(std::memory_order_acquire))
    return;
  std::lock_guard lock(s.mutex);
  if (!s.host_ready || s.shutting_down.load(std::memory_order_acquire))
    return;
#if defined(__ANDROID__)
  // Zandatsu (renut/0025): dbz3_frame_interpolation, the generated frame first (g_interp above).
  PresentImage generated;
  if (image && InterpolateLocked(s, *image, generated)) {
    UpdateGammaRampLocked(s);
    ServeCaptureLocked(s, image);  // the captures stay the game's own frames
    PresentLocked(s, &generated, PresentRole::kGenerated);
    PresentLocked(s, image, PresentRole::kAfterGenerated);
    auto &stats = rex::perf::GetPresentStats();
    stats.generated.fetch_add(1, std::memory_order_relaxed);
    stats.shown.fetch_add(1, std::memory_order_relaxed);
  } else
#endif
  PresentLocked(s, image);
  s.last_guest_present_ms.store(NowMs(), std::memory_order_release);
  detail::LatencyTrimLocked(s);  // banjo-nx (2026-10-20, input latency, banjo_deko3d_latency_trim)
  {
    // The frame just submitted: the slot before the one SubmitAndAdvance moved to.
    std::lock_guard fence_lock(g_present_fence_mutex);
    const uint64_t index = g_present_count.load(std::memory_order_relaxed) + 1;
    PresentFence &p = g_present_fences[index % kPresentFences];
    p.index = index;
#if defined(PLUME_DEKO3D)
    p.fence = plume::Deko3DCopyFence(s.fences[(s.frame + kFramesInFlight - 1) % kFramesInFlight].get());
#endif
    g_present_count.store(index, std::memory_order_release);
  }
}

void Video::PresentOverlayOnly() {
  auto &s = State();
  if (s.shutting_down.load(std::memory_order_acquire))
    return;
  const int64_t now = NowMs();
  if (s.guest_ready &&
      now - s.last_guest_present_ms.load(std::memory_order_acquire) < kGuestStallMs)
    return;
  // The render thread holds the mutex while it waits on the UI thread for the
  // overlay, so never block on it here.
  std::unique_lock lock(s.mutex, std::try_to_lock);
  if (!lock.owns_lock() || !s.host_ready || s.shutting_down.load(std::memory_order_acquire))
    return;
  // banjo-nx (2026-10-19, the colour flash): while the guest stalls (loading) with nothing of the overlay to show,
  // nothing is presented: the display keeps the last frame, as the console's does. The re-present of the last front
  // buffer showed whatever that texture held by then, and the game may free or remake it while it loads: on deko3d a
  // new image's memory is not cleared (Vulkan's came zeroed), a full-screen frame of other data. With the overlay up
  // the last frame is presented under it, but only from a texture a resolve wrote (else the overlay on black).
  // banjo_renut_stall_present = true: as before.
  if (s.guest_ready && !banjo::renut_gpu::StallPresentOn() && !OverlayDrawer::HasLatest())
    return;
  PresentImage image =
      s.guest_ready && s.last_front_buffer ? FrontBufferImageLocked(s.last_front_buffer) : PresentImage{};
  if (image.texture && !banjo::renut_gpu::StallPresentOn() && !FrontBufferWrittenLocked(s.last_front_buffer))
    image = PresentImage{};
  PresentLocked(s, image.texture ? &image : nullptr);
}

bool CaptureFrame(rex::ui::RawImage &out, int timeout_ms) {
  FrameCapture &c = g_capture;
  std::unique_lock lock(c.mutex);
  const uint64_t ticket = c.requested.fetch_add(1, std::memory_order_acq_rel) + 1;
  if (!c.cv.wait_for(lock, std::chrono::milliseconds(timeout_ms), [&] { return c.served >= ticket; }) || !c.ok)
    return false;
  out = c.image;
  return true;
}

// sa2-nx (2026-10-20): the two halves (banjo_renut_capture.h).
uint64_t RequestFrameCapture() {
  return g_capture.requested.fetch_add(1, std::memory_order_acq_rel) + 1;
}

bool WaitFrameCapture(uint64_t ticket, rex::ui::RawImage &out, int timeout_ms) {
  FrameCapture &c = g_capture;
  std::unique_lock lock(c.mutex);
  if (!c.cv.wait_for(lock, std::chrono::milliseconds(timeout_ms), [&] { return c.served >= ticket; }) || !c.ok ||
      c.served != ticket)
    return false;
  out = c.image;
  return true;
}

} // namespace renut::gpu
