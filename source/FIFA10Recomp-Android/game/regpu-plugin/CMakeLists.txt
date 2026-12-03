# rexgpu-regpu: ReGPU (thirdparty/ReGPU, Direct3D 12) as a ReXGlue GPU plugin, loaded with
# --gpu_plugin=regpu in place of the SDK's xenos renderer. Built beside fifa10.exe.

# The SDK install holds include/rex/ppc/context.h and SIMDe, which ReGPU's ReXGlue guest ABI needs.
get_filename_component(_regpu_sdk "${rexglue_DIR}/../../.." ABSOLUTE)
get_filename_component(_thirdparty "${CMAKE_CURRENT_SOURCE_DIR}/../../thirdparty" ABSOLUTE)
set(_regpu_src "${_thirdparty}/ReGPU")

set(REGPU_GUEST_ABI rexglue CACHE STRING "" FORCE)
set(REGPU_REXGLUE_DIR "${_regpu_sdk}" CACHE PATH "" FORCE)
# FSR 1 (and ReGPU's other compute shaders) are compiled from AMD's FidelityFX SDK headers with fxc.
set(REGPU_FFX "${_thirdparty}/FidelityFX-SDK/Kits/FidelityFX" CACHE PATH "" FORCE)
# Temporal upscalers on ReGPU's motion vectors: FSR 3 (AMD's signed FidelityFX DLLs) and DLSS
# (NVIDIA's DLSS SDK, thirdparty/DLSS: headers, nvsdk_ngx lib, nvngx_dlss.dll).
set(REGPU_FSR3 ON CACHE BOOL "" FORCE)
set(REGPU_DLSS ON CACHE BOOL "" FORCE)
set(REGPU_DLSS_DIR "${_thirdparty}/DLSS" CACHE PATH "" FORCE)
set(REGPU_DLSS_LIB "${_thirdparty}/DLSS/lib/Windows_x86_64/x64/nvsdk_ngx_d.lib" CACHE FILEPATH "" FORCE)  # (/MD, like the game)
add_subdirectory("${_regpu_src}" regpu)

add_library(rexgpu-regpu SHARED
    src/overlay_drawer.cpp
    src/plugin_main.cpp
    src/regpu_graphics_system.cpp
    src/static_shaders.cpp
    ../res/regpu.rc)   # (version information)
set_source_files_properties(../res/regpu.rc PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_BINARY_DIR}")
target_compile_features(rexgpu-regpu PRIVATE cxx_std_23)
target_compile_definitions(rexgpu-regpu PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
target_link_libraries(rexgpu-regpu PRIVATE regpu rex::runtime shell32)
target_include_directories(rexgpu-regpu PRIVATE "${_regpu_src}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../rexglue-sdk/thirdparty/stb")  # (stb_image's zlib: chunkzip)
set_target_properties(rexgpu-regpu PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# ReGPU compiles its translated shaders with d3dcompiler_47.dll from beside the game.
find_file(FIFA10_D3DCOMPILER_47 d3dcompiler_47.dll
    PATHS "$ENV{WindowsSdkDir}/Redist/D3D/x64" "C:/Program Files (x86)/Windows Kits/10/Redist/D3D/x64" NO_DEFAULT_PATH)
if(FIFA10_D3DCOMPILER_47)
    add_custom_command(TARGET rexgpu-regpu POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${FIFA10_D3DCOMPILER_47}" "${CMAKE_BINARY_DIR}/d3dcompiler_47.dll")
endif()
# The recorded pipelines ReGPU builds on a player's first boot (tools/make_regpu_seed.py).
add_custom_command(TARGET rexgpu-regpu POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/data/regpu_pipelines.txt"
        "${CMAKE_BINARY_DIR}/regpu_pipelines.txt")
add_custom_command(TARGET rexgpu-regpu POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/licenses"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_regpu_src}/LICENSE" "${CMAKE_BINARY_DIR}/licenses/ReGPU.txt"
    # FSR 3 and DLSS runtimes, loaded from beside the game, with their licences
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${REGPU_FFX}/signedbin/amd_fidelityfx_loader_dx12.dll"
        "${REGPU_FFX}/signedbin/amd_fidelityfx_upscaler_dx12.dll"
        "${REGPU_FFX}/signedbin/amd_fidelityfx_framegeneration_dx12.dll"
        "${_thirdparty}/DLSS/lib/Windows_x86_64/rel/nvngx_dlss.dll"
        "${_thirdparty}/DLSS/lib/Windows_x86_64/rel/nvngx_dlssg.dll"
        "${CMAKE_BINARY_DIR}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_thirdparty}/DLSS/LICENSE.txt" "${CMAKE_BINARY_DIR}/licenses/NVIDIA-DLSS-SDK.txt")
