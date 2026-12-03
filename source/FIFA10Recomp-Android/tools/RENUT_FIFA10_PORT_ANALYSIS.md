# Renut port analysis — FIFA 10 Xbox 360

Status: investigation in progress. The existing Xenia/ReXGlue renderer remains the production path; no Renut code is enabled in the APK yet.

## Shader assets found on the device

The user's FIFA 10 folder contains `data0.big`. Its EA BIG4 table contains two nested `chunkzip` shader packs:

- `data/fifarna/shader.big`: 88 FXO files, 309 Xenos shader containers.
- `data/fifarna/shaderboot.big`: 15 FXO files, 45 Xenos shader containers.

The chunkzip wrapper uses a big-endian expanded-size field, a nominal chunk-size field, then length-prefixed zlib chunks. The expanded payload is itself a BIG4 archive. The FXO files contain the same Xenos `ShaderContainer` signature that the Renut/XenosRecomp scanner recognizes (`flags & 0xFFFFFF00 == 0x102A1100`, bounded `virtualSize + physicalSize`, zero `field1C` and `field20`).

Validated extraction result: **103 FXO files, 354 shader containers** (99 unique FXO byte streams). The extraction utility is `tools/extract_fifa10_renut_shaders.py`. It reads the user's game folder and writes extracted files only to the selected output directory; it does not put copyrighted game data in Git.

Example:

```sh
python3 tools/extract_fifa10_renut_shaders.py \
  "/storage/emulated/0/Download/<FIFA 10 folder>" \
  --out "$HOME/projects/FIFA10-renut-shaders"
```

## Why the MGR hooks cannot be reused

The Renut integration in Zandatsu/mgr-nx-deko hooks MGR-specific D3D implementation functions (for example `sub_826B2418`, `sub_826B3510`, `sub_826BC928`, and `sub_826BCD40`). Those addresses are not function starts in FIFA 10's generated modules. The one coincidental address `sub_826B44C0` in `fifadllzf` is a TLS/locking helper, not the MGR D3D inline-data allocator.

FIFA 10's generated executable instead shows a lower-level XDK command-buffer path:

- `sub_82050F80` calls `VdGetSystemCommandBuffer` and `VdSwap` while building/writing command-buffer words.
- `sub_8205E898` calls `VdInitializeEngines` and installs the graphics interrupt callback.
- The current Xenia plugin consumes the Xenos/PM4 command stream. Renut expects the game's higher-level Direct3D device/draw/resource calls and does not accept PM4 directly.

Therefore the next renderer task is not a blind address substitution. We must either identify a genuine high-level D3D call layer in FIFA 10, or build a deliberate adapter from the Xenia command processor's decoded draw/resource state into Renut. The latter retains Xenia's PM4 decoding but uses Renut's Vulkan renderer; it is a larger integration than Zandatsu's MGR hook port.

## Shader translation progress and remaining compiler dependency

A native Termux HLSL-only build of XenosRecomp was produced in a scratch work directory (not in the repository). It successfully scanned the extracted FXO files and generated **273 distinct HLSL shaders** (about 22 MB) from the 354 containers. The tool reported 33 Boolean specialization constants across 11 shaders, no pixel-shader kill operations, and two shaders writing depth.

A representative vertex shader and pixel shader were tested with glslang 16.7. That is not a safe substitute for DXC: parsing fails on constructs used by Renut's generated HLSL (including HLSL object parameters and the `select` intrinsic), and the shared shader header uses DXC Vulkan extensions such as `vk::RawBufferLoad` and descriptor-heap semantics. Replacing these would require a separate shader-language port and validation, not a compiler flag.

The current Termux environment has no `dxc`/`libdxcompiler.so` installed. The official Linux DXC package used by the reference build is x86_64; do not silently substitute a different shader compiler without validating the generated SPIR-V and rendering output. The HLSL-only helper and all extracted game data remain in scratch directories outside Git.

## Safety constraints

- Keep Xenia as the default/fallback until the Renut path can initialize and render correctly.
- Do not alter the existing audio/XMA path as part of renderer work.
- Do not remove runtime guards or ignore unsupported Vulkan features to force a device through initialization.
- Keep user game data, extracted FXO files, HLSL dumps, and generated shader caches out of the source repository.

## Status update — 2026-12-02 (Termux ARM64)

- The experimental rexgpu-xenos-renut shared library now links successfully with --no-undefined on Android ARM64. The Renut engine, Plume Vulkan backend, fmt, O1Heap, FidelityFX and the 273-entry FIFA shader cache are included in the build.
- Android app-directory/API-level functions are now exported from rexbase and resolve correctly.
- Optional Zandatsu-only diagnostics and SA2/Banjo tuning are disabled or defaulted off for FIFA. The common UI helper implementation is linked.
- The experimental adapter now fails closed from IssueDraw and IssueCopy; it no longer returns success for work it did not submit. This is deliberate and prevents a false-positive renderer.
- The APK was not rebuilt or replaced. The known-good AdrenoTools APK remains untouched.

### Required Xenos-to-Renut work still outstanding

1. Build a per-draw D3D device snapshot from Xenos registers: fetch constants, shader constants/booleans, viewport/scissor, blend/depth/raster state, and draw parameters.
2. Create/reuse Renut guest records for the vertex/pixel shader, textures, index buffers and render targets.
3. Model Xenos EDRAM target allocation and derive valid target extents. Unlike the D3D title path, the FIFA command processor does not provide D3D CreateSurface objects with explicit width/height; RB_SURFACE_INFO only gives pitch/sample information. A guessed height would corrupt target allocation and is not acceptable.
4. Translate EDRAM clear/resolve/copy operations and front-buffer presentation.
5. Validate draw output, shader coverage, texture uploads, render-target aliasing, memory exports and Mali/Adreno Vulkan feature behavior before exposing the driver or packaging it.

The existing Xenia Vulkan renderer remains the production path. Renut is still experimental and must not be selected or packaged as a usable renderer until the above bridge is implemented and tested.

## 2026-12-02 bridge investigation: EDRAM extent and D3D snapshot

New source-level findings:
- The Xenos render-target cache already provides the correct EDRAM geometry model in `src/gpu/xenos/pipeline/render_target/cache.cpp`.
  - `pitch_tiles_at_32bpp = ceil((surface_pitch * msaa_x_scale) / kEDRAMTileWidthSamples)`.
  - Maximum target height is derived from `kEDRAMTileCount`, pitch tiles, MSAA Y scaling, guest 8192-pixel limit, and host limits.
  - Per-draw height is `min(GetRenderTargetHeight(...), DrawExtentEstimator::EstimateMaxY(...))`; the estimator combines window/screen scissor, window offset, viewport, and optionally CPU vertex-shader execution for unclipped draws.
  - EDRAM tile ownership length is calculated from that actual height, pitch, and 64bpp mode, including wrap and overlap with other render targets.
- Renut's `d3d::SurfaceDesc` already has all required fields: `SurfaceInfo`, `ColorInfo`, `HiControl`, `Size`, `Format`, `EdramSize`; `Size` packs `(height - 1) << 3 | (width - 1) << 18`. `GetHostSurfaceLocked` consumes these fields and uses `SurfaceWidth/SurfaceHeight`; `SurfaceColorFormat` gets the Xenos color format from `ColorInfo[19:16]`, while depth detection uses `Format & 0x3F` (22 = D24S8, 23 = D24FS8).
- Renut records are guest-visible structures allocated by `CreateRecord`; a compatible Xenos surface bridge can keep stable `SurfaceRecord` objects and update their Xenos descriptor words per draw. This is not implemented yet.
- `CommandProcessor` exposes `register_file_`, `physical_memory_`, and `active_vertex_shader_` / `active_pixel_shader_` to derived classes. Renut's `DrawStateLocked` requires a D3D device snapshot with exact private offsets for bound shaders, RTs, depth surface, streams, textures, index buffer, plus register packets and constants.
- D3D snapshot offsets are defined in Renut `gpu/d3d/d3d.h`: vertex declaration 12240, index buffer 12812, render targets 12816, depth surface 12832, stream sources 12836, stream strides 12904, textures 12920, pixel shader 13068, vertex shader 13072, predication 13084.
- Xenos texture/vertex fetch constants are directly accessible through `RegisterFile::GetTextureFetch` / `GetVertexFetch`; shader ALU constants start at register 0x4000 and fetch constants at 0x4800. Bool constants are written at 0x4900. Their stage partitioning still needs to be mapped before populating Renut's separate VS/PS banks.
- The bridge must still map Xenos fetch constants to Renut guest texture records, create a correct index-buffer record and vertex stream/declaration state, translate all required shader registers/packets, and implement EDRAM resolves/copies/front-buffer semantics. No production behavior or APK was changed in this investigation.
- Additional constant-bank mapping confirmed from ReXGlue: `SQ_VS_CONST.base` and `SQ_PS_CONST.base` select the starting vec4 indices for the two shader stages in the shared 512-vec4 ALU constant file (`0x4000`..`0x47FF`). `RegisterFile` stores the eight 32-bit bool banks at `0x4900`..`0x4907`, followed by 32 loop constants at `0x4908`..`0x4927`. This gives a concrete route to stage-specific float constant snapshots; bool-stage semantics still need confirmation against Xenia/Renut before copying them into the separate D3D VS/PS arrays.
- Parsed all 273 generated FIFA10 Renut shader-cache entries: the aggregate `textureFetchMask` uses only slots 0–12 and 16 (maximum slot 16). Thus the current Renut 26-slot D3D texture array is sufficient for the known FIFA10 shader set; no 32-slot expansion is needed for this title's cached shaders. This does not prove runtime shader-cache coverage for unknown shaders, so the bridge should still reject/log a cache miss or out-of-range fetch rather than truncate.
- Confirmed the bool/loop mapping directly in Renut `render/draw.cpp`: it reads eight consecutive dwords beginning at `Constants::VertexShaderB` as the complete 256 Xenos bool constants, then the D3D layout has 32 consecutive loop dwords (`VertexShaderI[16]` + `PixelShaderI[16]`). Therefore the Xenos 8 bool words and 32 loop words can be copied contiguously into the corresponding Renut region; no speculative VS/PS bool split is needed. Renut's shader bool specialization mask also covers 8 words.

## 2026-12-02: Renut D3D snapshot and EDRAM surface ABI verified

Further inspection established the exact ABI needed for the next bridge stage:
- Renut `d3d::Device` snapshot is 13,088 bytes. Its fixed register packet offsets are: constants `0x480`, destination packet `0x2880`, window packet `0x28C0`, values packet `0x28CC`, program packet `0x2920`, control packet `0x2934`; private resource bindings include vertex declaration `12240`, index buffer `12812`, RT pointers `12816..12831`, depth pointer `12832`, stream pointers `12836..12900`, stream strides `12904..12919`, texture pointers `12920..13023`, pixel shader `13068`, vertex shader `13072`.
- Xenos `RegisterFile::GetTextureFetch(0..31)` and `GetVertexFetch(78..95)` expose the native six-dword texture and two-dword vertex fetch constants. Renut expects 26 texture pointers, 18 vertex fetch constants; FIFA10's cached shader mask proves only slots 0–12 and 16 are currently needed.
- Xenos draw packet passes a transient `IndexBuffer` descriptor containing guest physical base, length, count, format and endian. This is sufficient to build a stable Renut `d3d::IndexBuffer` record, but the draw path must also account for Xenos endian conversion and the base/index offset semantics.
- Renut `GetHostSurfaceLocked` does not require a renderer-specific surface registry; it reads the guest `d3d::SurfaceDesc` immediately after a 24-byte `d3d::Resource` header. A bridge-owned `CreateRecord` can therefore represent an Xenos RT if its descriptor is exact. The descriptor requires SurfaceInfo, ColorInfo, HiControl, packed Size, D3DFORMAT and EdramSize; EDRAM allocation is derived from pitch, sample count, 64bpp and tile ownership.
- Exact Xenos EDRAM constants: 80 sample columns × 16 sample rows per tile, 2048 tiles, 5120 bytes per tile. `GetSurfacePitchTiles` accounts for 4x MSAA and 64bpp. ReXGlue's render-target cache additionally derives maximum height from the 11-bit EDRAM addressing period and clamps it by guest/host limits; the per-draw `DrawExtentEstimator` clamps this further using scissor/viewport and optionally interpreted vertex shader positions.

No partial record is being used to submit draws yet: a surface descriptor without a complete device snapshot, correct stream/declaration records, shader bindings, and resolve/present coherence could produce corrupted frames. `IssueDraw` and `IssueCopy` remain fail-closed; production Vulkan remains untouched.

## 2026-12-02 bridge investigation: record ABI and draw-call mapping

- Verified the Renut resource record ABI from resource.cpp: a surface record is exactly a d3d::Surface (48-byte X360 prefix: 24-byte Resource plus six descriptor dwords), followed by RecordKind and self_va. CreateRecord<T> allocates guest-visible memory and registers its guest VA; GetHostSurfaceLocked reads the six descriptor dwords at surface_va + sizeof(Resource). This permits a bridge-owned surface record without invoking MGR's native CreateSurface hook or its separate EDRAM allocator, provided the descriptor and lifetime are correct.
- SurfaceDesc field order is confirmed: SurfaceInfo, ColorInfo, HiControl, Size, Format, EdramSize. The Renut target cache derives dimensions from Size, format from ColorInfo[19:16] for color and Format & 0x3F for depth, and builds host target dimensions from the descriptor plus any tiling extent. EdramSize is part of the guest ABI and must reflect the Xenos tile span, not a guessed allocation.
- The Xenos draw packet provides all index descriptor fields needed to start the conversion: guest_base, length, count, format, and endianness. VGT_DRAW_INITIATOR provides primitive type, source selection, index width and count; VGT_INDX_OFFSET, VGT_MIN_VTX_INDX, VGT_MAX_VTX_INDX, and VGT_MULTI_PRIM_IB_RESET_INDX provide the associated vertex-index semantics. Renut DrawCall distinguishes indexed/non-indexed, start_vertex, start_index, base_vertex, and count, so these values still need a deliberate conversion rather than a raw struct cast.
- Confirmed Xenos register layouts for draw extent and render-target setup: RB_SURFACE_INFO.surface_pitch/msaa_samples, RB_COLOR_INFO.color_base/color_format/color_exp_bias, RB_DEPTH_INFO.depth_base/depth_format, screen/window scissor rectangles and window offset, plus RB_COPY_DEST_INFO and RB_COPY_DEST_PITCH for resolves. DrawExtentEstimator::EstimateMaxY can be called from the derived command processor with its live register_file_, GetXenosSettings(), and physical_memory_; it uses the active analyzed vertex shader when CPU estimation is enabled.
- SQ_VS_CONST.base and SQ_PS_CONST.base are explicit vec4 offsets into the shared ALU constant bank. The Xenos RegisterFile exposes raw dwords and typed register views, while GetTextureFetch and GetVertexFetch copy their packed fetch descriptors. Renut d3d::Device snapshot can be filled as a byte image with its statically asserted offsets; it must not be represented by an unrelated C++ object layout.
- DrawStateLocked is a render-thread operation and requires Video::State().mutex. GetHostSurfaceLocked/GetHostShader and other Renut record lookups assume records remain registered and alive for queued GPU work. The adapter therefore needs a stable per-resource cache and deferred destruction aligned with Renut render-thread/in-flight lifetime, not temporary stack records.
- IssueDraw is called on the command processor worker after PM4 state writes; it currently has access to register_file_, active_vertex_shader_, active_pixel_shader_, physical_memory_, and the transient index descriptor. The adapter can build the device snapshot at this point, but must marshal the operation onto Renut's render thread and hold the Renut state mutex before calling DrawStateLocked.
- No source or APK behavior changed in this pass. IssueDraw/IssueCopy still refuse unsupported work; the existing Xenia Vulkan path remains the only usable renderer.
- Confirmed the correct threading handoff API: Renut exposes render_thread::Queue(work), which executes after prior GPU work on the renderer-owned thread with Video::State().mutex already held. QueueUnlocked is for work that takes the mutex itself. The FIFA command processor worker must enqueue a copied device snapshot and owned DrawCall data; it must not call DrawStateLocked directly or capture a pointer to the transient IndexBuffer descriptor. Any generated index/surface records must remain registered until the queued draw has consumed them and GPU work has retired.


## 2026-12-02 — Renut bridge: surface record ABI verified

Inspected upstream Renut resource creation and surface implementation directly. Confirmed the exact guest-visible record ABI:

- Every D3D resource begins with a 24-byte `d3d::Resource` header (Common, ReferenceCount, Fence, ReadFence, Identifier, BaseFlush).
- A surface is exactly 48 bytes: Resource header followed by six big-endian dwords at offsets +0x18..+0x2C.
- `d3d::SurfaceDesc` is exactly 24 bytes: SurfaceInfo (+0x18), ColorInfo/DepthInfo (+0x1C), HiControl (+0x20), Size (+0x24), Format (+0x28), EdramSize (+0x2C).
- Renut `GetHostSurfaceLocked(surface_va)` reads those six descriptor words from guest memory, derives width/height from Size, and caches a host target by EDRAM base, pitch, MSAA, depth/color, format and resolution scale.
- `SurfaceRecord` host suffix is `RecordKind kind` + `u32 self_va`; it is allocated with `CreateRecord<SurfaceRecord>`, which registers the guest VA. Therefore a bridge-owned surface record can use the exact same prefix and registry contract without importing Zandatsu's D3D resource hooks or EDRAM allocator.
- Upstream CreateSurface's EDRAM allocator is game/D3D-specific and allocates a range from a 0x1800-tile bitmap. Do NOT reuse that allocator for FIFA. FIFA's Xenos render-target cache owns EDRAM semantics and must provide the base/pitch/MSAA/height/format metadata.
- Upstream D3D SurfaceInfo encoding: low 14 bits pitch-in-tiles; bits 16..17 encode MSAA; ColorInfo low 12 bits EDRAM base and bits 16..19 color target format. D3D Size encodes (width-1) in bits 18..31 and (height-1) in bits 3..17. EdramSize is bytes, 5120 per EDRAM tile.
- Xenos register ABI is available directly via protected `register_file_->values[]` and `RegisterFile::GetTextureFetch/GetVertexFetch`. RB_SURFACE_INFO, RB_COLOR_INFO, RB_DEPTH_INFO, scissor and viewport registers have typed unions in `rex/xenos/register.h`.
- Xenos format-to-Renut color target format enum mapping is direct for values 0..7 and 14..15; Renut's D3D SurfaceDesc Format is a distinct D3DFORMAT low-six-bit value and must be mapped through the actual format table, not by copying the Xenos color-format nibble.
- ReXGlue's DrawExtentEstimator is the correct way to derive per-draw maximum Y when vertex shader analysis is available. Its public helper requires the estimator instance's private dependencies; don't duplicate it with a simplistic scissor-only height. For initial surface records, use the same target-height/cache path used by the Xenia Vulkan renderer or add a narrow shared API to expose that calculation.

### Next implementation boundary
Build a small bridge-owned surface-record cache (color RT 0..3 and depth) with exact descriptor layout, lifetime tied to EDRAM target identity, and explicit invalidation when base/pitch/MSAA/format/extent changes. Then populate D3D Device snapshot fields and resource bindings. Do not call DrawStateLocked until every bound pointer in the snapshot resolves to a valid Renut record and texture/index/vertex memory is valid. Resolve/copy remains separately blocked.


## 2026-12-02 — D3D-first bridge implementation checkpoint

Implemented and successfully compiled the first live D3D9 device-state snapshot builder in `src/gpu/xenos/renut/renut_command_processor.{h,cpp}`.

The builder now translates Xenos register state into Renut's big-endian D3D device layout:
- 26 texture fetch constants and 18 vertex fetch constants (Xenos slots 78..95).
- All 256 VS and 256 PS float constant vectors.
- All eight bool constant dwords, split into D3D VS/PS bool banks as Renut expects.
- All 32 loop constant dwords, split into VS/PS banks.
- Destination packet: color/depth surface registers, coherency bases and screen scissor.
- Window packet and viewport/state values (vertex limits, index offset, blend color, stencil masks, alpha reference and viewport transforms).
- Program and control packets: SQ program/context/interpolator/wrapping and RB depth/blend/color/clip/mode/VTE/EDRAM controls.
- Active vertex/pixel shader bindings are resolved to the actual Renut shader-record guest VAs; no fabricated guest pointers are written.

The snapshot is currently built and logged during Xenos draw dispatch, but it is NOT yet passed to `DrawStateLocked`. That remains intentionally gated until D3D vertex declaration/stream, index buffer, texture and render/depth surface records are bound and validated. In particular, copying texture fetch constants alone does not make texture resources valid. Resolve/copy and presentation remain separate blockers.

Build verified: `rexgpu-xenos-renut` linked successfully for Android ARM64 after the change. No APK rebuilt; known-good Vulkan/Xenia APK remains unchanged.


## 2026-12-02 — D3D snapshot validation pass 2

- Corrected VS/PS float constant snapshots to honor the live `SQ_VS_CONST.base` and `SQ_PS_CONST.base` windows. Each stage now reads from the shared 512-vec4 Xenos constant file at its selected base, with out-of-range entries zeroed; it no longer assumes fixed banks at 0 and 256.
- Replaced verified numeric register offsets with typed Xenos register accessors for `RB_COLOR_MASK`, blend constants, alpha reference, viewport transforms, `RB_BLENDCONTROL0`, and `RB_HIZCONTROL`. Register table confirms the previous `0x2104` color-mask mapping was correct.
- ARM64 Renut target rebuilt successfully after both changes. No APK generated; no renderer enablement or audio changes.
- Next bridge task remains resource binding: surface records/EDRAM descriptors first, then texture fetches and vertex/index streams. `DrawStateLocked` must remain gated until target and stream data are valid.


## 2026-12-02 — D3D resource bridge checkpoint 3

Implemented and ARM64-compiled the first live resource bridge:
- Xenos color/depth EDRAM registers now produce guest-visible D3DSurface records with the D3D ABI prefix, surface pitch, EDRAM base/format, HiZ control, and a size derived from the active scissor/viewport extent. Renut's normal `GetHostSurfaceLocked` path creates the host targets from these records.
- Xenos texture fetch slots now produce guest-visible D3DBaseTexture headers. Their six fetch words are copied into the exact D3D header and device texture-pointer slots; Renut's existing texture uploader continues reading the original guest physical texture memory.
- Indexed draws now get a D3DIndexBuffer record with the real guest physical base, byte length, 16/32-bit index width, and endian mode. This avoids the D3D-UP shortcut, which would have lost Xenos endian information.
- `IssueDraw` now builds a `DrawCall` and invokes Renut's real `DrawStateLocked` while holding the renderer state mutex. A one-time log distinguishes first accepted D3D draw from a rejected draw.
- Shutdown releases Renut host surface/texture cache entries and unregisters the bridge records.

Build result: `rexgpu-xenos-renut` ARM64 target succeeds. `git diff --check` passed. No APK generated and no runtime claim made.

Known remaining gates before calling this complete: validate target height/size derivation against live FIFA 10 registers; confirm the first draw is accepted on-device; implement Xenos EDRAM copy/resolve (`IssueCopy` is still fail-closed); validate swap/presentation and texture/vertex data on an actual game session. Keep the current Xenia Vulkan renderer as default until those checks pass.

## 2026-12-02 — Resolve/copy path audit (D3D-first)

- Rebuilt `rexgpu-xenos-renut` incrementally; Ninja reports no pending compile work and exits successfully.
- Confirmed Renut's `ResolveStateLocked` is a D3D texture-to-texture resolve path. It resolves a guest D3D texture record from an existing host surface; it does not implement the Xenos `RB_COPY_CONTROL/RB_COPY_DEST_*` EDRAM-to-physical-memory copy packet.
- Confirmed ReXGlue's `draw_state::GetResolveInfo` computes the Xenos source rectangle, MSAA sample selection, EDRAM layout, destination tiling/extent and output format. Its normal Vulkan/D3D12 render-target-cache resolve then runs a dedicated EDRAM copy shader and writes the destination guest memory.
- Therefore, calling Renut `ResolveStateLocked` from `IssueCopy()` with a synthetic texture would be semantically wrong: it would update a host texture, not the guest physical destination that the game samples afterward.
- Keep `IssueCopy()` fail-closed until a real EDRAM copy bridge exists. Next implementation target is a backend-neutral Xenos resolve request/executor that reuses ReXGlue's `ResolveRequest` calculations and the existing EDRAM copy shader semantics, with a Renut-compatible GPU execution path or a verified CPU fallback. Do not claim resolve support before destination guest memory is updated correctly.
- Draw-side audit: Renut automatically derives vertex declarations and stream data from the active shader's vfetch metadata and the 18 vertex-fetch constants in the D3D device snapshot. Index-buffer guest addresses are read through `AddressPtr`, which accepts physical addresses below `0x20000000`; the bridge's Xenos DMA base representation is compatible with that path. Continue validating format/endian and bounds before treating draws as complete.

## 2026-12-02 — D3D state validation and driver integration checkpoint

- Corrected float-constant snapshot bounds: Renut now honors both `SQ_VS_CONST.base/size` and `SQ_PS_CONST.base/size`, matching ReXGlue's shader interpreter window semantics. Constants outside the selected window or shared 512-vec4 file are zeroed.
- Verified `RB_COLOR_MASK` is the named `xenos::Register::RB_COLOR_MASK`; removed reliance on a raw numeric register offset in the snapshot.
- Fixed `RenutXenosGraphicsDriver::SetSurface`: failed Vulkan host-device creation now returns a runtime error instead of reporting successful surface setup. This prevents selecting a Renut driver that cannot render.
- Rebuilt `rexgpu-xenos-renut` successfully for Android ARM64 after both changes. `git diff --check` passes. Artifact is `out/android-arm64/librexgpu-xenos-renut.so` (ELF AArch64, Android API 24).
- Integration audit found the current app package still contains only `librexgpu-xenos-vulkan.so` and does not yet package/load `librexgpu-xenos-renut.so`. Do not copy the experimental module into the APK yet: driver selection/module discovery and safe fallback must be wired first.
- Resolve remains intentionally fail-closed. The Renut EDRAM surfaces are host render textures, whereas Xenos copy packets require sampling the Xenos EDRAM image and writing the guest physical destination. A correct path needs an explicit EDRAM readback/copy implementation and synchronization; the generic Renut texture resolve is not equivalent.

## Android module discovery / opt-in packaging audit (2 Dec 2026)

- ReXGlue loads GPU providers dynamically through `ModuleGroup::Load()` using `FindLibraryFile()`; Android POSIX `GetLibraryFolder()` resolves the folder containing `librexbase.so` via `dladdr()`. Thus a `librexgpu-xenos-renut.so` placed alongside the other JNI libraries is discoverable without adding it to the SDL Java `getLibraries()` list.
- `App::Init()` loads the core `rexgpu` module, then `GetDriverModules()` requests `rexgpu-xenos-<driver>`. The `RenutXenosProvider` registers driver name `renut`, so selecting `gpu.driver=renut` triggers the exact dynamic module name. Default remains `any` -> `vulkan` on Android.
- `GraphicsSettings::driver` help now documents `renut` as experimental; it is init-only. No default selection was changed.
- The local Android build script now builds and packages `librexgpu-xenos-renut.so` only if the configured CMake build exposes that target. It still leaves the runtime default at Vulkan. This is opt-in module availability, not activation.
- Dependency audit: all non-system `DT_NEEDED` libraries of Renut are already in the app's `jniLibs/arm64-v8a`; remaining `liblog`, `libandroid`, `libdl`, `libm`, and `libc` are Android system libraries. Exported `ReXCreateInterface`, `ReXEnumerateInterfaces`, and `ReXBuildIdentity` symbols are present.
- Rebuilt `rexgpu-xenos-renut` successfully for Android ARM64/API 24. SHA-256: `34fef493ed255556edf7b608c5d04e16b9a3b78e5601461756466c45b4715264`.
- Not yet packaged into an APK or selected at runtime. The working APK and current `jniLibs` remain unchanged. Before enabling it, finish D3D copy/resolve, verify resource bindings/present path, and test dynamic loading plus rollback on-device.

## EDRAM resolve bridge findings (2 Dec 2026)

- The upstream Renut D3D renderer is explicitly a native D3D-level path with no PM4 ring and no Xenos EDRAM tile store. Our bridge's Xenos EDRAM records are metadata used to build render surfaces; they are not a physical 10 MiB Xenos EDRAM allocation.
- ReXGlue `draw_state::GetResolveInfo()` is the authoritative parser for `RB_COPY_CONTROL`, resolve triangle coordinates, scissor, source EDRAM base/pitch/MSAA/format, destination format, tiled pitch/height, destination extent, sample selection and clear values. It is reusable in Renut and should remain the source of truth for the packet interpretation.
- ReXGlue Vulkan/D3D12 `RenderTargetCache::Resolve()` then dispatches one of nine Xenos resolve compute shader variants against its own EDRAM storage buffer and writes guest shared memory. Renut cannot reuse that path directly because its host surfaces are plume textures, not that EDRAM buffer.
- Renut exports `renut::gpu::ReadRenderTargetLocked(device_state, source, width, height, words)`. It performs GPU readback of a bound color RT and returns untiled X8R8G8B8 guest words (bytes FF RR GG BB), averaging host pixels for render-resolution scale. It supports readback of a D3D color target, not Xenos depth, selected MSAA sample semantics, arbitrary copy conversion formats, or Xenos destination tiling.
- A future CPU fallback can be built from this readback for a deliberately narrow supported subset (single-sampled 32bpp color, compatible source/destination format, no exponent bias, no unsupported copy flags), then write via `GetPhysicalForWrite()` using Xenos `GetTiledOffset2D()`. All other resolve modes must continue to return false until a matching GPU/CPU implementation exists.
- Do not call `ResolveStateLocked()` as a substitute: it resolves D3D surfaces into D3D texture records, not Xenos `RB_COPY_DEST_BASE` physical memory.

## First constrained EDRAM-to-guest resolve implementation (2 Dec 2026)

- `RenutCommandProcessor::IssueCopy()` now uses the canonical `draw_state::GetResolveInfo()` parser and implements a deliberately narrow CPU fallback: raw command, color RT 0..3, single-sample, 32bpp Xenos `8:8:8:8`, destination `ColorFormat::k_8_8_8_8`, no exp bias/swap/array/layer, no clear, no endian transform, sample select 0, no draw-resolution scaling.
- Source pixel origin is reconstructed from `color_edram_info.base_tiles - color_original_base` using the 32bpp EDRAM tile dimensions (80x16) and pitch, plus ReXGlue's in-tile offsets. The Renut readback is requested through the active D3D render-target slot.
- Destination addresses use ReXGlue's `copy_dest_base`, destination offsets and `xenos::GetTiledOffset2D`. The entire tiled write set is preflighted before modifying guest memory. Existing destination bytes are preserved in a bounded (64 MiB max) staging vector.
- The write is committed through `IPhysicalMemory::CopyToPhysical`, not a raw writable span, so ReXGlue physical-write callbacks are notified. Renut's own cached host textures overlapping the destination are explicitly retired after the write. Pending texture fills are flushed before readback.
- Found that upstream `ReadRenderTargetLocked` deliberately forced alpha to 0xFF for its photo-capture X8R8G8B8 contract. Added an opt-in `preserve_alpha` flag in `TargetReadbackPush` and `target_readback_cs.hlsl`; the default remains unchanged for photo capture. The Xenos resolve calls readback with alpha preservation enabled.
- The HLSL shader was compiled on-device with `glslangValidator` to Vulkan 1.1 SPIR-V, then emitted as the generated `target_readback_cs.spirv.h` consumed by this Android build. SPIR-V was 5,312 bytes and verified to retain the 32-byte push layout with `preserveAlpha` at offset 20; the module build then succeeded.
- Latest Renut module SHA-256: `e88d9310d034d9fc53442ee033fe33512bc17f8c4554dc425962659cf6e251f8`.
- This is not yet runtime-validated against FIFA 10. It remains intentionally fail-closed for all unsupported formats, depth, MSAA, conversions, clears, endian transforms, arrays and scaled resolves. Do not ship/activate as the default driver before a live game test verifies the byte order, source origin, and cache coherency.

- Follow-up copy-state fix: `BuildD3DDeviceSnapshot` now reuses the previous D3D render-target bindings when `RB_MODECONTROL` is in copy mode, and allows the copy path to build a snapshot without an active vertex shader. Without this, the snapshot cleared the render-target pointers before `ReadRenderTargetLocked`, making every resolve fail despite the prior draw having created a valid surface.
- Tiled destination preflight was checked against ReXGlue's 2D tiled upper-bound formula for 640x480, 1280x720 and 1920x1080 32bpp surfaces; all pixel addresses fit the computed extent. This validates address bounds only, not actual guest byte ordering on a running title.

## 2026-12-02 — Resolve staging safety and Xenos swap source

- Added a 64 MiB upper bound to Renut's CPU source readback before allocating the full top-left-to-resolve-origin staging image. Large targets with a small resolve near the bottom-right now fail closed instead of risking a large Android allocation.
- Removed the per-pixel destination-offset vector. Destination tiling is preflighted in a first pass and recomputed in the write pass, avoiding another allocation proportional to the pixel count while preserving the all-or-nothing validation before guest memory is modified.
- Reworked IssueSwap to match ReXGlue's actual Xenos swap contract: fetch slot 0 is the scan-out texture. The bridge now updates/creates its guest D3D texture record, calls Renut's normal BindTextureLocked uploader, flushes deferred texture fills, and builds PresentImage from the resulting host texture and bindless descriptor. It honors the swap packet's active width/height, clamped to the texture dimensions. It no longer assumes the Xenos packet's frontbuffer_ptr is a Renut D3D texture VA.
- ARM64 rexgpu-xenos-renut rebuilt successfully after these changes. Still no FIFA 10 runtime test; swap now follows the same fetch-slot-0 data source as ReXGlue Vulkan, but the first real present, channel swizzle, and frame output must be confirmed on-device.

- Indexed draw audit found one missing Xenos state value: Renut's DrawCall::base_vertex was left at zero even though Xenos DMA draws use VGT_INDX_OFFSET. IssueDraw now passes the signed register value for indexed draws, so Renut rebases indices using the title's actual base vertex. Primitive numeric values were checked against Renut's D3DPRIMITIVETYPE mapping and match for the supported Xenos primitive set.
- Extended the Xenos index-offset mapping to auto-index draws as well: indexed DMA uses signed DrawCall::base_vertex, while non-indexed auto-index uses the 24-bit VGT_INDX_OFFSET in DrawCall::start_vertex. This matches ReXGlue's draw-extent logic, which applies the offset to both DMA and auto-index vertices.

## 2026-12-02 — Android integration and experimental APK

- The Renut provider is discovered by ReXGlue through its module name rexgpu-xenos-renut; the APK packages librexgpu-xenos-renut.so in lib/arm64-v8a, alongside the existing Vulkan module. The native library directory is the loader search directory returned by ReXGlue GetLibraryFolder, so the module can be loaded dynamically by ModuleGroup.
- Added an Android renderer selector: Renut (experimental, default for this test build) or Vulkan (compatibility). The selection is passed as --gpu_driver= and applied to the init-only gpu.driver setting.
- Renut owns its Plume/Android swapchain and obtains the SDL ANativeWindow itself. Its driver now overrides SetSurface to initialize Renut directly instead of constructing ReXGlue's separate Vulkan XenosPresentation/second swapchain. The generic present loop is intentionally bypassed; Xenos swap still calls NotifySwap so ReXGlue frame statistics and frame waits are updated.
- The release APK built successfully as versionCode 5 / versionName 0.5.0. APK ZIP integrity and APK v2 signature verification passed. The APK contains both librexgpu-xenos-renut.so and librexgpu-xenos-vulkan.so; its signing certificate SHA-256 matches the installed v0.4.0 build. The audio library SHA-256 remains 0ad0d62616708849c1acaf10d0387e50b803153f767faf4a1934835fd15d6bb0.
- Experimental APK: /storage/emulated/0/Download/FIFA10Recomp/FIFA10Recomp-Renut-Experimental.apk, SHA-256 9f812f7c8b7963b76be1e376bed0ebb961f03f4946d518bf8bca26c4acd12a5b. The previous installed v0.4.0 APK was restored from Package Manager to FIFA10Recomp-AdrenoTools.apk (versionCode 4) as a rollback copy.
- Static packaging/linkage checks passed. No FIFA 10 gameplay run has yet validated the Renut first frame, draw output, texture formats, or resolve correctness. This APK is explicitly an on-device test build, not a validated replacement for Vulkan.
