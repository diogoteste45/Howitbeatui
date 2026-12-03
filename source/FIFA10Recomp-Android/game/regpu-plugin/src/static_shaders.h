// FIFA 10's shaders for ReGPU's first boot: every shader the game ships, its recorded pipelines and
// a progress screen, so a new player's first run compiles everything up front (once, behind the
// screen) instead of skipping draws mid-game while each shader compiles.
#pragma once

#include <cstdint>
#include <filesystem>
#include <vector>

#include <regpu/regpu.h>

namespace rex::memory {
class Memory;
}
namespace rex::system {
class KernelState;
}

namespace fifa10 {

// Call once before regpu::Start(): where the game files, the guest memory and the seed are.
void InitStaticShaders(rex::memory::Memory* memory, rex::system::KernelState* kernel,
                       std::filesystem::path game_dir, std::filesystem::path seed_file);

// Host::staticShaders: the shader containers in data0.big's shader archives
// (data/fifarna/shader*.big, chunkzip-compressed .fxo files) and in the loaded modules' .rdata.
std::vector<regpu::ScannedShader> StaticShaders();

// Host::pipelineSeed: regpu_pipelines.txt beside the game (tools/make_regpu_seed.py), or null.
const char* PipelineSeed();

// Host::bootScreen: a 1280x720 RGBA progress screen.
bool BootScreen(const wchar_t* title, uint32_t done, uint32_t total, std::vector<uint8_t>& rgba);

}  // namespace fifa10
