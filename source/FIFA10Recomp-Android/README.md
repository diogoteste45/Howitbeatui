# FIFA 10 PC (recompiled)

An unofficial native PC port of **FIFA 10 for Xbox 360**, built by statically recompiling the game's
PowerPC code to x86-64 with the [ReXGlue SDK](https://github.com/rexglue/rexglue-sdk). It runs the
original game logic natively instead of emulating the console's CPU, with a modern Direct3D 12
renderer, online play through its own server, and a PlayStation-style option for the menus.

> **No game files are included.** You need your own copy of FIFA 10 for Xbox 360: the **USA** disc
> (*FIFA Soccer 10*: English, French, Spanish) or one of the three **European** discs (*FIFA 10*:
> English/Polish/Russian, French/German/Italian, Spanish/Czech/Hungarian). They are all the same build
> of the game, so players with any of them play together online. Other versions won't run.
> This project isn't affiliated with or endorsed by Electronic Arts.

## Features

**Renderers**
- **ReGPU** (default): a Direct3D 12 renderer that draws the console's GPU commands directly,
  instead of emulating its embedded memory.
  - Resolution scale from 720p up to 5120x2880, with FSR 1, FSR 3 or DLSS upscaling (DLSS needs an
    NVIDIA RTX card).
  - Anti-aliasing, anisotropic filtering, a frame-rate cap and V-Sync.
  - Compiles all of the game's shaders behind a progress screen on first start (about half a
    minute), so there are no shader hitches or missing effects in play.
- **Classic**: ReXGlue's emulation of the Xbox 360 GPU, kept as an alternative.

**Settings in the game**
- A PC section in MY FIFA 10 > GAME SETTINGS (the last three tabs: DISPLAY, GRAPHICS, PERFORMANCE)
  covers resolution, windowed, borderless or fullscreen display, 16:9 or 4:3, button prompts,
  renderer, upscaler, frame rate, V-Sync, anti-aliasing and texture filtering.
- A "Restart Now" option applies the settings that need a restart.

**Online play**
- Quick Match against friends through this project's own Blaze server (`server/`, Python), which the
  launcher starts when you host.
- Room codes, like Dolphin's: hosting gives you a code (K7QM-4XZP), and a friend anywhere joins with
  it. No port forwarding is needed. The two launchers find each other through free public MQTT
  brokers (the messages are encrypted with the code), learn their internet addresses from a STUN
  server, and connect directly with UDP hole punching. Everything runs through that one connection.
  As with Dolphin, a few routers (strict NAT, some CGNAT providers) can't be punched through; then
  the other player hosts, or the host opens ports.
- Joining by internet address still works: the launcher opens the host's ports with UPnP, or you
  forward them.
- Discord shows what you're playing, and friends can join from an invite or "Ask to Join". An
  invite carries the room code, so no ports are needed there either.

**PlayStation style** (optional, the default button style)
- PS3 button prompts and PlayStation wording throughout the menus. With your own FIFA 10 **PS3** copy,
  the button art is EA's own PS3 art; without it, PlayStation buttons are drawn.
- The PS3 version's tutorial videos and subtitles, taken from your PS3 copy.
- Xbox button prompts are one setting away.

**Launcher and installer**
- A single-file Windows installer (no administrator rights needed), with an uninstaller listed in
  Windows Settings > Apps.
- The launcher unpacks your FIFA 10 ISO itself (drag it onto the window, or click "ISO file..."),
  checks that it's the right version, and builds the PlayStation-style mod from your game files on
  first start.
- A Language choice among your disc's three languages (menus and text; the commentary language is
  in the game's settings).
- Your FIFA 10 PS3 copy (USA or Europe, a folder or a disc image; encrypted Redump images of both
  discs are unlocked by the launcher, no `.dkey` needed) adds EA's PS3 button art and the PS3
  tutorial videos.
- Online username, hosting (with a room code to share) or joining by room code or address, and the
  renderer choice. Hosting uses the Python that ships with the release.
- Updates itself: an installed launcher checks this repository's latest release when it starts and
  offers an Update button (it verifies the download against GitHub's SHA-256 and keeps your settings,
  game files and saves). "Check for updates" in its header turns this off.
- A "Quit to Desktop" item on the main menu, and the mouse cursor hidden in fullscreen.

## Playing

1. Download `FIFA10-PC-Setup.exe` from [Releases](../../releases) and run it. Windows may warn
   that it's from an unknown publisher (it isn't code-signed): click "More info", then "Run anyway".
2. Start **FIFA 10** from the shortcut. The first time, the launcher asks for your FIFA 10 Xbox 360
   ISO and unpacks it (about 6 GB, a few minutes, once).
3. Optional, for EA's PS3 button art and the PS3 tutorial videos: in the launcher, choose your FIFA
   10 PS3 copy (its `PS3_GAME` folder).
4. Press Play.

You need Windows 10 or 11 (64-bit) and a DirectX 12 graphics card (the Microsoft Visual C++ runtime
comes with the game). `dist/README.txt` is the players' guide that ships with the game, including
online play.

**Antivirus warnings:** the installer isn't code-signed, so a few scanners that judge files by
machine learning may flag it. Each release's SHA-256 is shown on the Releases page; the file there is
built from this repository's source.

## Building from source (Windows)

You need:
- Visual Studio 2022 with the C++ workload and its Clang tools (Visual Studio 18 lacks the compiler
  this project needs);
- CMake 3.25 or later, Ninja, Git, and Python 3.12 with Pillow;
- your FIFA 10 disc's files (USA or Europe; the code is recompiled from the USA disc's, which
  `game\assets` needs: the launcher's "ISO file..." button or any XISO tool unpacks them).

Run these from **"x64 Native Tools Command Prompt for VS 2022"** at the repository root:

```bat
git clone --recursive <this repository> fifa10-recomp
cd fifa10-recomp

:: 1. The ReXGlue SDK: the official v0.10.1 plus patches\rexglue-sdk.patch, built and installed into sdk-patched\
powershell -ExecutionPolicy Bypass -File tools\setup_sdk.ps1

:: 2. Recompile the game: copy default.xex and fifadllzf.xex from your disc into game\assets, then
cd game
..\sdk-patched\bin\rexglue.exe codegen fifa10_manifest.toml
cd ..

:: 3. Build the game, both renderers and the launcher
cmake -S game -B game\out\build\release -G Ninja -DCMAKE_BUILD_TYPE=Release ^
      -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl -DCMAKE_PREFIX_PATH=%CD%\sdk-patched
cmake --build game\out\build\release
powershell -ExecutionPolicy Bypass -File launcher\build.ps1

:: 4. The PlayStation-style mod and the icons, from your own game files (optional)
python mods\build_mod.py --data "<disc folder>" [--ps3 "<PS3 copy>"]
python mods\make_icons.py "<disc folder>"
```

Then run `game\out\build\release\FIFA 10 Launcher.exe`.

- **Changing the SDK:** edit `rexglue-sdk\`, rebuild it with `tools\setup_sdk.ps1` (it applies the
  patch only once), and save your changes with `tools\make_sdk_patch.ps1`.
- **Release builds:** set the version in `VERSION`, rebuild the game (its files carry that version),
  then `tools\make_installer.ps1 -Rezip` makes `dist\FIFA10-PC-Setup.exe`, with no EA files in it.
  It downloads the embeddable Python and Pillow that the launcher uses to build the mod on players'
  PCs. Publish it as release `v<VERSION>` with `FIFA10-PC-Setup.exe` attached: installed launchers
  update from the latest release whose tag is newer than their own version.
- **First-boot pipeline list:** `tools\make_regpu_seed.py` builds ReGPU's list from recorded play
  sessions (`game\regpu-plugin\data\regpu_pipelines.txt`: shader hashes and render state only).

### Layout

| Folder | What it is |
|---|---|
| `game/` | The project: codegen config (`*.toml`), the game's hooks and fixes (`src/`), the ReGPU plugin (`regpu-plugin/`) |
| `patches/` | This project's changes to the ReXGlue SDK (kernel, online, settings screen, renderer) |
| `thirdparty/ReGPU/` | ReGPU with this project's changes |
| `launcher/` | The launcher, the XDVDFS (Xbox 360 ISO) reader and the installer |
| `mods/` | The PlayStation-style mod builder |
| `server/` | The Blaze server and relay for online play |
| `tools/` | Build, packaging and reverse-engineering scripts |

## Credits

- [ReXGlue SDK](https://github.com/rexglue/rexglue-sdk): the static recompiler and runtime this port is
  built on.
- [Xenia](https://github.com/xenia-project/xenia): the Xbox 360 emulator whose research and code
  ReXGlue and ReGPU build on.
- [XenonRecomp](https://github.com/hedge-dev/XenonRecomp): pioneered modern Xbox 360 static
  recompilation.
- [ReGPU](https://github.com/zer0ducksgiven/ReGPU) (MIT): the Direct3D 12 renderer.
- *Forza Horizon 1: ReImagined*: its ReGPU plugin (MIT) is the model for this project's.
- [fifa09-recomp](https://github.com/ChunchunQ/fifa09-recomp): its online patch for the SDK (made
  for the NOBK.Online servers) and its game hooks were the starting point for online play here.
- [AMD FidelityFX SDK](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK) (FSR 1 and FSR 3),
  [NVIDIA DLSS](https://github.com/NVIDIA/DLSS),
  [DirectX-Headers](https://github.com/microsoft/DirectX-Headers) and Microsoft's D3DCompiler.
- [SDL](https://github.com/libsdl-org/SDL), [glslang](https://github.com/KhronosGroup/glslang),
  [Dear ImGui](https://github.com/ocornut/imgui), [stb](https://github.com/nothings/stb),
  [fmt](https://github.com/fmtlib/fmt) and [spdlog](https://github.com/gabime/spdlog), through the SDK.
- [Python](https://www.python.org) and [Pillow](https://python-pillow.org), which run the mod builder
  on players' PCs.

FIFA 10 is © Electronic Arts Inc. EA, EA SPORTS and FIFA are trademarks of their respective owners.
This repository holds only original code and tools: no game code, data, art or video from FIFA 10.
