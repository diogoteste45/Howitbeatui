# FIFA10 Renut backend: native D3D-to-Vulkan renderer adapted to Xenia's Xenos state.
if (NOT FIFA_RENUT_SOURCE_DIR OR NOT FIFA_RENUT_OUT_DIR)
  message(FATAL_ERROR "Set FIFA_RENUT_SOURCE_DIR and FIFA_RENUT_OUT_DIR to build rexgpu-xenos-renut")
endif ()

set(RENUT_SOURCE_ROOT "${FIFA_RENUT_PROJECT_ROOT}")
if (NOT RENUT_SOURCE_ROOT)
  set(RENUT_SOURCE_ROOT "${FIFA_RENUT_SOURCE_DIR}")
endif ()
set(RENUT_APP_DIR "${FIFA_RENUT_SOURCE_DIR}/app")
set(RENUT_GPU_DIR "${RENUT_APP_DIR}/src/renut_engine/gpu")
set(RENUT_XR_DIR "${RENUT_APP_DIR}/thirdparty/reblue-XenosRecomp")

foreach (required
    "${RENUT_GPU_DIR}/backend/video.cpp"
    "${RENUT_GPU_DIR}/guest/guest_records.cpp"
  "${RENUT_GPU_DIR}/guest/sa2_screen.cpp"
    "${FIFA_RENUT_OUT_DIR}/shader_cache.cpp"
    "${FIFA_RENUT_OUT_DIR}/fifa10_shader_ucode_map.h"
    "${FIFA_RENUT_OUT_DIR}/host_shaders/present_ps.spirv.h")
  if (NOT EXISTS "${required}")
    message(FATAL_ERROR "Missing FIFA10 Renut input: ${required}")
  endif ()
endforeach ()

if (NOT TARGET rex::o1heap)
  if (NOT FIFA_RENUT_O1HEAP_DIR OR NOT EXISTS "${FIFA_RENUT_O1HEAP_DIR}/o1heap/o1heap.c")
    message(FATAL_ERROR "Set FIFA_RENUT_O1HEAP_DIR to the O1Heap source tree")
  endif ()
  add_library(fifa_renut_o1heap STATIC "${FIFA_RENUT_O1HEAP_DIR}/o1heap/o1heap.c")
  target_include_directories(fifa_renut_o1heap PUBLIC "${FIFA_RENUT_O1HEAP_DIR}/o1heap")
  set_target_properties(fifa_renut_o1heap PROPERTIES POSITION_INDEPENDENT_CODE ON)
  add_library(rex::o1heap ALIAS fifa_renut_o1heap)
endif ()

# Android Vulkan backend (the submodule must have patches/renut applied).
if (NOT TARGET plume)
  add_subdirectory("${RENUT_APP_DIR}/thirdparty/plume" "${CMAKE_BINARY_DIR}/fifa10-renut-plume")
endif ()
if (TARGET plume)
  # The vendored VMA/Plume headers are built with the SDK's global -Werror policy.
  target_compile_options(plume PRIVATE -Wno-error -Wno-unused-parameter -Wno-unused-variable -Wno-missing-field-initializers -Wno-shadow -Wno-shadow-field -Wno-misleading-indentation -Wno-unused-private-field)
endif ()

# Small dependencies used by the Renut shader cache and shader container reader.
set(RENUT_ZSTD_LIB_DIR "${RENUT_XR_DIR}/thirdparty/zstd/lib")
file(GLOB renut_zstd_sources "${RENUT_ZSTD_LIB_DIR}/common/*.c" "${RENUT_ZSTD_LIB_DIR}/decompress/*.c")
add_library(fifa_renut_zstd STATIC ${renut_zstd_sources})
target_include_directories(fifa_renut_zstd PUBLIC "${RENUT_ZSTD_LIB_DIR}")
target_compile_definitions(fifa_renut_zstd PRIVATE ZSTD_DISABLE_ASM)

set(RENUT_FMT_DIR "${RENUT_XR_DIR}/thirdparty/fmt")
add_library(fifa_renut_fmt STATIC "${RENUT_FMT_DIR}/src/format.cc")
target_include_directories(fifa_renut_fmt PUBLIC "${RENUT_FMT_DIR}/include")
set_target_properties(fifa_renut_fmt PROPERTIES POSITION_INDEPENDENT_CODE ON)
set(RENUT_XXHASH_DIR "${RENUT_XR_DIR}/thirdparty/xxHash")
add_library(fifa_renut_xxhash STATIC "${RENUT_XXHASH_DIR}/xxhash.c")
target_include_directories(fifa_renut_xxhash PUBLIC "${RENUT_XXHASH_DIR}")

set(RENUT_SMOLV_DIR "${RENUT_XR_DIR}/thirdparty/smol-v/source")
add_library(fifa_renut_smolv STATIC "${RENUT_SMOLV_DIR}/smolv.cpp")
target_include_directories(fifa_renut_smolv PUBLIC "${RENUT_SMOLV_DIR}")
target_compile_options(fifa_renut_smolv PRIVATE -Wno-unused-parameter)
set_target_properties(fifa_renut_zstd fifa_renut_xxhash fifa_renut_smolv PROPERTIES POSITION_INDEPENDENT_CODE ON)

set(FIFA_RENUT_CORE_SOURCES
  "${RENUT_GPU_DIR}/backend/backend.cpp"
  "${RENUT_GPU_DIR}/backend/gpu_profile.cpp"
  "${RENUT_GPU_DIR}/backend/memory_report.cpp"
  "${RENUT_GPU_DIR}/backend/native_window.cpp"
  "${RENUT_GPU_DIR}/backend/present.cpp"
  "${RENUT_GPU_DIR}/backend/queued.cpp"
  "${RENUT_GPU_DIR}/backend/render_thread.cpp"
  "${RENUT_GPU_DIR}/backend/video.cpp"
  "${RENUT_GPU_DIR}/d3d/d3d_native_state.cpp"
  "${RENUT_GPU_DIR}/guest/callbacks.cpp"
  "${RENUT_GPU_DIR}/guest/command_buffers.cpp"
  "${RENUT_GPU_DIR}/guest/guest_records.cpp"
  "${RENUT_GPU_DIR}/guest/sa2_screen.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/fifa_renut_shader_records.cpp"
  "${RENUT_GPU_DIR}/overlay/overlay_drawer.cpp"
  "${RENUT_GPU_DIR}/overlay/overlay_ui.cpp"
  "${RENUT_GPU_DIR}/render/draw.cpp"
  "${RENUT_GPU_DIR}/render/format.cpp"
  "${RENUT_GPU_DIR}/render/graphics_options.cpp"
  "${RENUT_GPU_DIR}/render/pipeline.cpp"
  "${RENUT_GPU_DIR}/render/shader_library.cpp"
  "${RENUT_GPU_DIR}/render/surfaces.cpp"
  "${RENUT_GPU_DIR}/render/texture_layout.cpp"
  "${RENUT_GPU_DIR}/render/textures.cpp"
  "${RENUT_GPU_DIR}/render/upload_ring.cpp"
  "${RENUT_GPU_DIR}/render/vertex_format.cpp"
  "${RENUT_GPU_DIR}/banjo_renut_select.cpp"
  "${RENUT_GPU_DIR}/banjo_renut_tuning.cpp"
  "${RENUT_GPU_DIR}/banjo_renut_checks.cpp"
  "${RENUT_GPU_DIR}/banjo_renut_record.cpp"
  "${RENUT_GPU_DIR}/sa2_renut_pacing.cpp"
  "${RENUT_APP_DIR}/src/renut_engine/display_sync.cpp"
  "${RENUT_APP_DIR}/src/renut_engine/perf/frame_stats.cpp"
  "${RENUT_APP_DIR}/src/renut_engine/sa2_compat/frame_latency.cpp"
  "${RENUT_SOURCE_ROOT}/third_party/mgr-nx-deko/sdk/src/ui/immediate_drawer.cpp"
  "${RENUT_SOURCE_ROOT}/third_party/mgr-nx-deko/sdk/src/ui/graphics_util.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/fifa_renut_game_compat.cpp"
  "${RENUT_APP_DIR}/src/renut_engine/sa2_compat/sa2_compat.cpp"
  "${RENUT_SOURCE_ROOT}/src/renut_effects.cpp"
  "${FIFA_RENUT_OUT_DIR}/shader_cache.cpp"
)
set_source_files_properties("${FIFA_RENUT_OUT_DIR}/shader_cache.cpp" PROPERTIES SKIP_PRECOMPILE_HEADERS ON)

add_library(fifa_renut_core STATIC ${FIFA_RENUT_CORE_SOURCES})
set_target_properties(fifa_renut_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(fifa_renut_core PRIVATE
  "${RENUT_APP_DIR}"
  "${RENUT_APP_DIR}/src"
  "${RENUT_APP_DIR}/src/renut_engine/sa2_compat"
  "${RENUT_APP_DIR}/src/renut_engine"
  "${RENUT_SOURCE_ROOT}/third_party/mgr-nx-deko/sdk/src"
  "${RENUT_SOURCE_ROOT}/third_party/mgr-nx-deko/app/src"
  "${RENUT_APP_DIR}/thirdparty/plume"
  "${RENUT_SOURCE_ROOT}/src"
  "${RENUT_XXHASH_DIR}"
  "${RENUT_GPU_DIR}/shaders"
  "${RENUT_XR_DIR}/XenosRecomp"
  "${FIFA_RENUT_OUT_DIR}"
  "${REXGLUE_ROOT}/src"
  "${REXGLUE_ROOT}/include"
  "${REXGLUE_ROOT}/thirdparty/imgui"
  "${PROJECT_BINARY_DIR}/include"
  "${FIFA_RENUT_FIDELITYFX_DIR}"
)
target_compile_definitions(fifa_renut_core PRIVATE RENUT_RECOMP=1 FIFA10_RENUT=1 SM_HAS_ZEROFG=0)
target_compile_options(fifa_renut_core PRIVATE -ffp-contract=off -fno-strict-aliasing -Wno-error -Wno-unused-parameter -Wno-unused-variable -Wno-missing-field-initializers -Wno-shadow -Wno-shadow-field -Wno-misleading-indentation -Wno-unused-private-field)
target_link_libraries(fifa_renut_core PRIVATE
  rex::base rex::kernel rex::app rex::ui rex::gpu rex::xenos
  plume fifa_renut_zstd fifa_renut_smolv fifa_renut_xxhash fifa_renut_fmt rex::o1heap android
)
if (TARGET SDL3::SDL3)
  target_link_libraries(fifa_renut_core PRIVATE SDL3::SDL3)
endif ()
if (TARGET fmt::fmt)
  target_link_libraries(fifa_renut_core PRIVATE fmt::fmt)
endif ()
if (TARGET rexui)
  target_link_libraries(fifa_renut_core PRIVATE rexui)
endif ()
if (TARGET imgui)
  target_link_libraries(fifa_renut_core PRIVATE imgui)
endif ()
if (TARGET adrenotools)
  target_link_libraries(fifa_renut_core PRIVATE adrenotools)
endif ()

rexgpu_xenos_library(
  rexgpu-xenos-renut gpu-xenos-renut "ReXGlue FIFA10 native Renut renderer"
  renut_xenos_provider.cpp
  renut_xenos_graphics_driver.cpp
  renut_command_processor.cpp
  fifa_renut_glue.cpp
)
target_compile_definitions(rexgpu-xenos-renut PRIVATE REX_GPU_XENOS_STATIC FIFA10_RENUT=1 RENUT_RECOMP=1)
target_include_directories(rexgpu-xenos-renut PRIVATE
  "${RENUT_APP_DIR}"
  "${RENUT_APP_DIR}/src"
  "${RENUT_APP_DIR}/src/renut_engine/sa2_compat"
  "${RENUT_APP_DIR}/src/renut_engine"
  "${RENUT_SOURCE_ROOT}/third_party/mgr-nx-deko/sdk/src"
  "${RENUT_SOURCE_ROOT}/third_party/mgr-nx-deko/app/src"
  "${RENUT_APP_DIR}/thirdparty/plume"
  "${RENUT_SOURCE_ROOT}/src"
  "${RENUT_XXHASH_DIR}"
  "${RENUT_GPU_DIR}/shaders"
  "${RENUT_XR_DIR}/XenosRecomp"
  "${RENUT_XXHASH_DIR}"
  "${FIFA_RENUT_OUT_DIR}"
)
target_compile_options(rexgpu-xenos-renut PRIVATE -ffp-contract=off -fno-strict-aliasing -Wno-error -Wno-unused-parameter -Wno-unused-variable -Wno-missing-field-initializers -Wno-shadow -Wno-shadow-field -Wno-misleading-indentation -Wno-unused-private-field)
target_link_libraries(rexgpu-xenos-renut PRIVATE rexgpu-xenos-base rexgpu fifa_renut_core)
if (TARGET adrenotools)
  target_link_libraries(rexgpu-xenos-renut PRIVATE adrenotools)
endif ()
if (ANDROID)
  target_link_libraries(rexgpu-xenos-renut PRIVATE log android)
endif ()
