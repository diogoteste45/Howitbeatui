// ImmediateDrawer for ReXApp's ImGui overlays on ReGPU's Direct3D 12 device (see overlay_drawer.h).
//
// Everything is recorded on the frame's own command list (Host::drawOverlay): texture uploads are
// copies from an upload buffer at the start of the next overlay draw, vertices and indices go in a
// per-frame slice of a persistently mapped upload ring. Objects the GPU may still read (textures,
// upload buffers) are released a few overlay frames later.
#include "overlay_drawer.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <thread>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d12.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <rex/logging.h>
#include <rex/runtime.h>
#include <rex/ui/imgui_drawer.h>

#include <regpu/regpu.h>

using Microsoft::WRL::ComPtr;

namespace fifa10 {
namespace {

constexpr uint32_t kMaxTextures = 1024;           // descriptor slots (0: white)
constexpr uint32_t kFramesInFlight = 4;           // ring slices / delayed releases
constexpr uint64_t kRingSlice = 4ull << 20;       // vertex + index bytes per overlay frame

constexpr char kShader[] = R"(
cbuffer Constants : register(b0) { float2 scale; float2 offset; uint sampler_mode; };
Texture2D tex : register(t0);
SamplerState linear_clamp : register(s0);
SamplerState point_clamp : register(s1);
SamplerState linear_wrap : register(s2);
SamplerState point_wrap : register(s3);
struct VSIn { float2 pos : POSITION; float2 uv : TEXCOORD; float4 color : COLOR; };
struct PSIn { float4 pos : SV_Position; float2 uv : TEXCOORD; float4 color : COLOR; };
PSIn VSMain(VSIn i) {
  PSIn o;
  o.pos = float4(i.pos * scale + offset, 0.0, 1.0);
  o.uv = i.uv;
  o.color = i.color;
  return o;
}
float4 PSMain(PSIn i) : SV_Target {
  float4 t;
  if (sampler_mode == 0) t = tex.Sample(linear_clamp, i.uv);
  else if (sampler_mode == 1) t = tex.Sample(point_clamp, i.uv);
  else if (sampler_mode == 2) t = tex.Sample(linear_wrap, i.uv);
  else t = tex.Sample(point_wrap, i.uv);
  return t * i.color;
}
)";

class OverlayTexture;

class OverlayDrawer final : public rex::ui::ImmediateDrawer {
 public:
  ~OverlayDrawer() override = default;

  std::unique_ptr<rex::ui::ImmediateTexture> CreateTexture(uint32_t width, uint32_t height,
                                                           rex::ui::ImmediateTextureFilter filter,
                                                           bool is_repeated, const uint8_t* data) override;
  void Begin(rex::ui::UIDrawContext& context, float coordinate_space_width,
             float coordinate_space_height) override;
  void BeginDrawBatch(const rex::ui::ImmediateDrawBatch& batch) override;
  void Draw(const rex::ui::ImmediateDraw& draw) override;
  void EndDrawBatch() override {}
  void End() override { list_ = nullptr; }

  void ReleaseTexture(uint32_t slot, ComPtr<ID3D12Resource> resource);

  // One overlay frame over `back_buffer` (in PRESENT), on our own list, executed on `queue`.
  void Frame(ID3D12CommandQueue* queue, ID3D12Resource* back_buffer, uint64_t rtv, uint32_t width, uint32_t height,
             rex::ui::ImGuiDrawer* imgui);

  // Shader compiles and pipelines take a moment: built on a thread of their own, so the renderer's
  // thread never waits for them (the overlay is simply not drawn until then).
  bool ReadyOrStartInit() {
    if (ready_flag_.load(std::memory_order_acquire)) return true;
    if (!regpu::D3D12Device() || init_started_.exchange(true)) return false;
    std::thread([this] {
      std::lock_guard lock(mutex_);
      if (Init()) ready_flag_.store(true, std::memory_order_release);
    }).detach();
    return false;
  }

 private:
  std::atomic<bool> ready_flag_{false}, init_started_{false};
  struct PendingUpload {
    ComPtr<ID3D12Resource> texture, upload;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
  };
  struct Graveyard {
    uint64_t frame;
    ComPtr<ID3D12Resource> resource;
    uint32_t slot;  // descriptor slot to free (0: none)
  };

  bool Init();
  bool CreateTextureResources(uint32_t width, uint32_t height, const uint8_t* data, uint32_t slot);
  D3D12_CPU_DESCRIPTOR_HANDLE CpuSlot(uint32_t slot) const {
    D3D12_CPU_DESCRIPTOR_HANDLE h = heap_->GetCPUDescriptorHandleForHeapStart();
    h.ptr += SIZE_T(slot) * srv_stride_;
    return h;
  }
  D3D12_GPU_DESCRIPTOR_HANDLE GpuSlot(uint32_t slot) const {
    D3D12_GPU_DESCRIPTOR_HANDLE h = heap_->GetGPUDescriptorHandleForHeapStart();
    h.ptr += UINT64(slot) * srv_stride_;
    return h;
  }
  void ApplyConstants(uint32_t sampler_mode);

  std::mutex mutex_;  // textures can be created and destroyed from other threads
  bool init_tried_ = false, ready_ = false;
  ID3D12Device* device_ = nullptr;
  ComPtr<ID3D12RootSignature> root_;
  ComPtr<ID3D12PipelineState> pso_triangles_, pso_lines_;
  ComPtr<ID3D12DescriptorHeap> heap_;
  UINT srv_stride_ = 0;
  std::vector<uint32_t> free_slots_;
  std::vector<PendingUpload> pending_;
  std::deque<Graveyard> graveyard_;
  ComPtr<ID3D12Resource> ring_, white_;
  uint8_t* ring_cpu_ = nullptr;
  uint64_t frame_ = 0, ring_used_ = 0;
  // our own command list, one allocator per frame in flight, and the fence that tells them apart
  ComPtr<ID3D12CommandAllocator> allocators_[kFramesInFlight];
  ComPtr<ID3D12GraphicsCommandList> own_list_;
  ComPtr<ID3D12Fence> fence_;
  HANDLE fence_event_ = nullptr;
  uint64_t fence_values_[kFramesInFlight] = {}, next_fence_ = 1, frame_slot_ = 0;
  bool recorded_ = false;
  std::mutex frame_mutex_;
  DWORD thread_id_ = 0;

  // between Begin and End
  ID3D12GraphicsCommandList* list_ = nullptr;
  uint32_t rt_width_ = 0, rt_height_ = 0;
  float coord_width_ = 1, coord_height_ = 1;
  bool batch_ok_ = false, batch_indexed_ = false;
  uint32_t current_mode_ = ~0u;
};

class OverlayTexture final : public rex::ui::ImmediateTexture {
 public:
  OverlayTexture(OverlayDrawer* owner, uint32_t width, uint32_t height, uint32_t slot, uint32_t sampler_mode)
      : ImmediateTexture(width, height), owner_(owner), slot_(slot), sampler_mode_(sampler_mode) {}
  ~OverlayTexture() override { owner_->ReleaseTexture(slot_, std::move(resource)); }
  uint32_t slot() const { return slot_; }
  uint32_t sampler_mode() const { return sampler_mode_; }
  ComPtr<ID3D12Resource> resource;

 private:
  OverlayDrawer* owner_;
  uint32_t slot_, sampler_mode_;
};

using D3DCompileFn = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR,
                                      UINT, UINT, ID3DBlob**, ID3DBlob**);

ComPtr<ID3DBlob> Compile(D3DCompileFn compile, const char* entry, const char* target) {
  ComPtr<ID3DBlob> code, errors;
  if (FAILED(compile(kShader, sizeof(kShader) - 1, "overlay", nullptr, nullptr, entry, target,
                     D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors))) {
    REXLOG_ERROR("regpu overlay: shader {} failed: {}", entry,
                 errors ? static_cast<const char*>(errors->GetBufferPointer()) : "?");
    return nullptr;
  }
  return code;
}

bool OverlayDrawer::Init() {
  if (init_tried_) return ready_;
  device_ = static_cast<ID3D12Device*>(regpu::D3D12Device());
  if (!device_) return false;  // before regpu::Start: try again later
  init_tried_ = true;

  // ReGPU ships d3dcompiler_47.dll beside the game for its own shaders.
  HMODULE compiler = LoadLibraryW(L"d3dcompiler_47.dll");
  auto compile = compiler ? reinterpret_cast<D3DCompileFn>(GetProcAddress(compiler, "D3DCompile")) : nullptr;
  if (!compile) {
    REXLOG_ERROR("regpu overlay: d3dcompiler_47.dll not found");
    return false;
  }
  ComPtr<ID3DBlob> vs = Compile(compile, "VSMain", "vs_5_0"), ps = Compile(compile, "PSMain", "ps_5_0");
  if (!vs || !ps) return false;

  // Root signature: 5 constants (b0), one SRV table (t0), four static samplers.
  D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND};
  D3D12_ROOT_PARAMETER params[2]{};
  params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
  params[0].Constants = {0, 0, 5};
  params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
  params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
  params[1].DescriptorTable = {1, &range};
  params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
  D3D12_STATIC_SAMPLER_DESC samplers[4]{};
  for (int i = 0; i < 4; i++) {
    auto& s = samplers[i];
    s.Filter = (i & 1) ? D3D12_FILTER_MIN_MAG_MIP_POINT : D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    s.AddressU = s.AddressV = s.AddressW = (i & 2) ? D3D12_TEXTURE_ADDRESS_MODE_WRAP : D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    s.MaxLOD = D3D12_FLOAT32_MAX;
    s.ShaderRegister = i;
    s.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
  }
  D3D12_ROOT_SIGNATURE_DESC rs{2, params, 4, samplers, D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT};
  ComPtr<ID3DBlob> blob, error;
  if (FAILED(D3D12SerializeRootSignature(&rs, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error)) ||
      FAILED(device_->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&root_)))) {
    REXLOG_ERROR("regpu overlay: root signature failed");
    return false;
  }

  D3D12_INPUT_ELEMENT_DESC layout[] = {
      {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
      {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 8, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
      {"COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 16, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
  };
  D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
  pso.pRootSignature = root_.Get();
  pso.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
  pso.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
  auto& rt = pso.BlendState.RenderTarget[0];
  rt.BlendEnable = TRUE;
  rt.SrcBlend = D3D12_BLEND_SRC_ALPHA;
  rt.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
  rt.BlendOp = D3D12_BLEND_OP_ADD;
  rt.SrcBlendAlpha = D3D12_BLEND_ONE;
  rt.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
  rt.BlendOpAlpha = D3D12_BLEND_OP_ADD;
  rt.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
  pso.SampleMask = UINT_MAX;
  pso.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
  pso.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
  pso.RasterizerState.DepthClipEnable = TRUE;
  pso.InputLayout = {layout, 3};
  pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
  pso.NumRenderTargets = 1;
  pso.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
  pso.SampleDesc.Count = 1;
  if (FAILED(device_->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&pso_triangles_)))) return false;
  pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE;
  if (FAILED(device_->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&pso_lines_)))) return false;

  D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, kMaxTextures, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
  if (FAILED(device_->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&heap_)))) return false;
  srv_stride_ = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
  for (uint32_t s = kMaxTextures - 1; s >= 1; s--) free_slots_.push_back(s);

  D3D12_HEAP_PROPERTIES upload{D3D12_HEAP_TYPE_UPLOAD};
  D3D12_RESOURCE_DESC buf{D3D12_RESOURCE_DIMENSION_BUFFER, 0, kRingSlice * kFramesInFlight, 1, 1, 1,
                          DXGI_FORMAT_UNKNOWN, {1, 0}, D3D12_TEXTURE_LAYOUT_ROW_MAJOR, D3D12_RESOURCE_FLAG_NONE};
  if (FAILED(device_->CreateCommittedResource(&upload, D3D12_HEAP_FLAG_NONE, &buf, D3D12_RESOURCE_STATE_GENERIC_READ,
                                              nullptr, IID_PPV_ARGS(&ring_))) ||
      FAILED(ring_->Map(0, nullptr, reinterpret_cast<void**>(&ring_cpu_))))
    return false;

  for (auto& a : allocators_)
    if (FAILED(device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&a)))) return false;
  if (FAILED(device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocators_[0].Get(), nullptr,
                                        IID_PPV_ARGS(&own_list_))))
    return false;
  own_list_->Close();
  if (FAILED(device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_)))) return false;
  fence_event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);

  // Slot 0: a white texel for untextured draws (kept here: pending_ lets go of it once recorded).
  const uint32_t white = 0xFFFFFFFFu;
  if (!CreateTextureResources(1, 1, reinterpret_cast<const uint8_t*>(&white), 0)) return false;
  white_ = pending_.back().texture;
  ready_ = true;
  REXLOG_INFO("regpu overlay: ready");
  return true;
}

// The texture (copy destination until its upload runs) and its upload buffer; the copy is queued.
bool OverlayDrawer::CreateTextureResources(uint32_t width, uint32_t height, const uint8_t* data, uint32_t slot) {
  D3D12_HEAP_PROPERTIES def{D3D12_HEAP_TYPE_DEFAULT}, upload{D3D12_HEAP_TYPE_UPLOAD};
  D3D12_RESOURCE_DESC td{D3D12_RESOURCE_DIMENSION_TEXTURE2D, 0, width, height, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM,
                         {1, 0}, D3D12_TEXTURE_LAYOUT_UNKNOWN, D3D12_RESOURCE_FLAG_NONE};
  PendingUpload p;
  if (FAILED(device_->CreateCommittedResource(&def, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                              IID_PPV_ARGS(&p.texture))))
    return false;
  UINT64 bytes = 0;
  device_->GetCopyableFootprints(&td, 0, 1, 0, &p.footprint, nullptr, nullptr, &bytes);
  D3D12_RESOURCE_DESC bd{D3D12_RESOURCE_DIMENSION_BUFFER, 0, bytes, 1, 1, 1, DXGI_FORMAT_UNKNOWN, {1, 0},
                         D3D12_TEXTURE_LAYOUT_ROW_MAJOR, D3D12_RESOURCE_FLAG_NONE};
  if (FAILED(device_->CreateCommittedResource(&upload, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_GENERIC_READ,
                                              nullptr, IID_PPV_ARGS(&p.upload))))
    return false;
  uint8_t* cpu = nullptr;
  if (FAILED(p.upload->Map(0, nullptr, reinterpret_cast<void**>(&cpu)))) return false;
  for (uint32_t y = 0; y < height; y++)
    std::memcpy(cpu + p.footprint.Offset + uint64_t(y) * p.footprint.Footprint.RowPitch,
                data ? data + uint64_t(y) * width * 4 : nullptr, width * 4);
  p.upload->Unmap(0, nullptr);
  D3D12_SHADER_RESOURCE_VIEW_DESC sd{};
  sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
  sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
  sd.Texture2D.MipLevels = 1;
  device_->CreateShaderResourceView(p.texture.Get(), &sd, CpuSlot(slot));
  pending_.push_back(std::move(p));
  return true;
}

std::unique_ptr<rex::ui::ImmediateTexture> OverlayDrawer::CreateTexture(uint32_t width, uint32_t height,
                                                                        rex::ui::ImmediateTextureFilter filter,
                                                                        bool is_repeated, const uint8_t* data) {
  if (!ready_flag_.load(std::memory_order_acquire)) return nullptr;  // (ImGuiDrawer asks again next frame)
  std::lock_guard lock(mutex_);
  if (free_slots_.empty() || !width || !height || !data) return nullptr;
  const uint32_t slot = free_slots_.back();
  free_slots_.pop_back();
  if (!CreateTextureResources(width, height, data, slot)) {
    free_slots_.push_back(slot);
    return nullptr;
  }
  const uint32_t mode = (filter == rex::ui::ImmediateTextureFilter::kNearest ? 1u : 0u) | (is_repeated ? 2u : 0u);
  auto texture = std::make_unique<OverlayTexture>(this, width, height, slot, mode);
  texture->resource = pending_.back().texture;
  return texture;
}

void OverlayDrawer::ReleaseTexture(uint32_t slot, ComPtr<ID3D12Resource> resource) {
  std::lock_guard lock(mutex_);
  graveyard_.push_back({frame_, std::move(resource), slot});
}

void OverlayDrawer::ApplyConstants(uint32_t sampler_mode) {
  if (sampler_mode == current_mode_) return;
  current_mode_ = sampler_mode;
  const float scale_x = 2.0f / coord_width_, scale_y = -2.0f / coord_height_;
  uint32_t c[5];
  std::memcpy(&c[0], &scale_x, 4);
  std::memcpy(&c[1], &scale_y, 4);
  const float off_x = -1.0f, off_y = 1.0f;
  std::memcpy(&c[2], &off_x, 4);
  std::memcpy(&c[3], &off_y, 4);
  c[4] = sampler_mode;
  list_->SetGraphicsRoot32BitConstants(0, 5, c, 0);
}

void OverlayDrawer::Begin(rex::ui::UIDrawContext& context, float coordinate_space_width,
                          float coordinate_space_height) {
  list_ = nullptr;
  auto* overlay = dynamic_cast<OverlayDrawContext*>(&context);
  if (!overlay || !ready_flag_.load(std::memory_order_acquire)) return;
  std::lock_guard lock(mutex_);
  list_ = overlay->list();
  recorded_ = true;
  rt_width_ = context.render_target_width();
  rt_height_ = context.render_target_height();
  coord_width_ = coordinate_space_width > 0 ? coordinate_space_width : float(rt_width_);
  coord_height_ = coordinate_space_height > 0 ? coordinate_space_height : float(rt_height_);
  ring_used_ = 0;
  current_mode_ = ~0u;

  // Textures the GPU no longer reads.
  while (!graveyard_.empty() && graveyard_.front().frame + kFramesInFlight < frame_) {
    if (graveyard_.front().slot) free_slots_.push_back(graveyard_.front().slot);
    graveyard_.pop_front();
  }
  // Uploads queued since the last overlay frame (the buffers live on in the graveyard).
  for (auto& p : pending_) {
    D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
    dst.pResource = p.texture.Get();
    dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    src.pResource = p.upload.Get();
    src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    src.PlacedFootprint = p.footprint;
    list_->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = p.texture.Get();
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    list_->ResourceBarrier(1, &b);
    // Both stay alive until the GPU is past this frame: the upload buffer, and the texture in case
    // its owner let go of it before then.
    graveyard_.push_back({frame_, std::move(p.upload), 0});
    graveyard_.push_back({frame_, std::move(p.texture), 0});
  }
  pending_.clear();

  D3D12_CPU_DESCRIPTOR_HANDLE rtv{SIZE_T(overlay->rtv())};
  list_->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
  D3D12_VIEWPORT vp{0, 0, float(rt_width_), float(rt_height_), 0, 1};
  list_->RSSetViewports(1, &vp);
  ID3D12DescriptorHeap* heaps[] = {heap_.Get()};
  list_->SetDescriptorHeaps(1, heaps);
  list_->SetGraphicsRootSignature(root_.Get());
}

void OverlayDrawer::BeginDrawBatch(const rex::ui::ImmediateDrawBatch& batch) {
  batch_ok_ = false;
  if (!list_ || !batch.vertices || batch.vertex_count <= 0) return;
  const uint64_t vbytes = uint64_t(batch.vertex_count) * sizeof(rex::ui::ImmediateVertex);
  const uint64_t ibytes = batch.indices ? (uint64_t(batch.index_count) * 2 + 3) & ~3ull : 0;
  if (ring_used_ + vbytes + ibytes > kRingSlice) return;  // (a frame of UI never comes near 4 MB)
  const uint64_t base = frame_slot_ * kRingSlice + ring_used_;
  std::memcpy(ring_cpu_ + base, batch.vertices, vbytes);
  D3D12_VERTEX_BUFFER_VIEW vbv{ring_->GetGPUVirtualAddress() + base, UINT(vbytes), sizeof(rex::ui::ImmediateVertex)};
  list_->IASetVertexBuffers(0, 1, &vbv);
  batch_indexed_ = batch.indices != nullptr;
  if (batch_indexed_) {
    std::memcpy(ring_cpu_ + base + vbytes, batch.indices, size_t(batch.index_count) * 2);
    D3D12_INDEX_BUFFER_VIEW ibv{ring_->GetGPUVirtualAddress() + base + vbytes, UINT(batch.index_count * 2),
                                DXGI_FORMAT_R16_UINT};
    list_->IASetIndexBuffer(&ibv);
  }
  ring_used_ += (vbytes + ibytes + 255) & ~255ull;
  batch_ok_ = true;
}

void OverlayDrawer::Draw(const rex::ui::ImmediateDraw& draw) {
  if (!batch_ok_ || draw.count <= 0) return;
  // Scissor in render target pixels (the coordinate space is stretched over the whole target).
  LONG left = 0, top = 0, right = LONG(rt_width_), bottom = LONG(rt_height_);
  if (draw.scissor) {
    const float sx = float(rt_width_) / coord_width_, sy = float(rt_height_) / coord_height_;
    left = std::clamp(LONG(draw.scissor_left * sx), 0L, LONG(rt_width_));
    top = std::clamp(LONG(draw.scissor_top * sy), 0L, LONG(rt_height_));
    right = std::clamp(LONG(draw.scissor_right * sx + 0.999f), 0L, LONG(rt_width_));
    bottom = std::clamp(LONG(draw.scissor_bottom * sy + 0.999f), 0L, LONG(rt_height_));
    if (right <= left || bottom <= top) return;
  }
  D3D12_RECT rect{left, top, right, bottom};
  list_->RSSetScissorRects(1, &rect);
  auto* texture = static_cast<OverlayTexture*>(draw.texture);
  list_->SetGraphicsRootDescriptorTable(1, GpuSlot(texture ? texture->slot() : 0));
  ApplyConstants(texture ? texture->sampler_mode() : 0);
  const bool lines = draw.primitive_type == rex::ui::ImmediatePrimitiveType::kLines;
  list_->SetPipelineState(lines ? pso_lines_.Get() : pso_triangles_.Get());
  list_->IASetPrimitiveTopology(lines ? D3D_PRIMITIVE_TOPOLOGY_LINELIST : D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  if (batch_indexed_)
    list_->DrawIndexedInstanced(UINT(draw.count), 1, UINT(draw.index_offset), draw.base_vertex, 0);
  else
    list_->DrawInstanced(UINT(draw.count), 1, UINT(draw.base_vertex), 0);
}

void OverlayDrawer::Frame(ID3D12CommandQueue* queue, ID3D12Resource* back_buffer, uint64_t rtv, uint32_t width,
                          uint32_t height, rex::ui::ImGuiDrawer* imgui) {
  // ReGPU presents from more than one thread (the frame, and the held frame during stalls): one
  // overlay frame at a time on our single list.
  std::lock_guard frame_lock(frame_mutex_);
  if (thread_id_ != GetCurrentThreadId()) {
    if (thread_id_) REXLOG_INFO("regpu overlay: presenting thread changed ({} -> {})", thread_id_, GetCurrentThreadId());
    thread_id_ = GetCurrentThreadId();
  }
  // This frame's allocator and ring slice, once the GPU is done with their last use.
  frame_++;
  frame_slot_ = frame_ % kFramesInFlight;
  if (fence_->GetCompletedValue() < fence_values_[frame_slot_]) {
    fence_->SetEventOnCompletion(fence_values_[frame_slot_], fence_event_);
    WaitForSingleObject(fence_event_, 1000);
  }
  auto* allocator = allocators_[frame_slot_].Get();
  allocator->Reset();
  own_list_->Reset(allocator, nullptr);
  D3D12_RESOURCE_BARRIER b{};
  b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
  b.Transition.pResource = back_buffer;
  b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
  b.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
  b.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
  own_list_->ResourceBarrier(1, &b);
  recorded_ = false;
  OverlayDrawContext context(own_list_.Get(), rtv, width, height);
  imgui->Draw(context);  // (Begin... End through this drawer when an overlay is open)
  std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
  own_list_->ResourceBarrier(1, &b);
  own_list_->Close();
  if (!recorded_) return;  // nothing open: the list goes unused
  ID3D12CommandList* lists[] = {own_list_.Get()};
  queue->ExecuteCommandLists(1, lists);
  fence_values_[frame_slot_] = next_fence_++;
  queue->Signal(fence_.Get(), fence_values_[frame_slot_]);
}

OverlayDrawer* g_overlay = nullptr;

}  // namespace

std::unique_ptr<rex::ui::ImmediateDrawer> CreateOverlayDrawer() {
  auto drawer = std::make_unique<OverlayDrawer>();
  g_overlay = drawer.get();
  return drawer;
}

void DrawOverlay(void* queue, void* back_buffer, uint64_t rtv, uint32_t width, uint32_t height) {
  auto* runtime = rex::Runtime::instance();
  auto* drawer = runtime ? runtime->imgui_drawer() : nullptr;
  if (!drawer || !queue || !back_buffer || !width || !height || !g_overlay || !g_overlay->ReadyOrStartInit()) return;
  g_overlay->Frame(static_cast<ID3D12CommandQueue*>(queue), static_cast<ID3D12Resource*>(back_buffer), rtv, width,
                   height, drawer);
}

}  // namespace fifa10
