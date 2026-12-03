/**
 * @file    gpu/guest/widescreen.h
 * @brief   Widescreen: N&B renders its frame at the window's aspect ratio.
 *
 * The game's screen is 1280x720 (sub_823ED828). For a window wider than 16:9
 * (renut_aspect_ratio) the game is told a wider screen of the same height, so
 * its back buffer, viewports, safe areas and XUI root follow it, and its
 * projection widens (Hor+): the vertical field of view stays the game's.
 * The guest buffers it sizes for 1280 (sub_823191B8) are sized for the wider
 * screen. Decided the first time the game asks, and kept until restart.
 */
#pragma once

#include <cstdint>

namespace renut::gpu {

// The game's screen width: 1280, or wider for a widescreen window. The height
// stays 720.
uint32_t GuestScreenWidth();

// SwordMan (2026-10-26, sa2_screen.cpp): the game's screen width, set when it creates its device.
void SetGuestScreenWidth(uint32_t width);

// SwordMan (2026-10-26): a 1280x720 texture the game resolves its wider screen into is made the screen's width
// (render/draw.cpp, before the resolve). True when the header changed.
bool WidenScreenTexture(uint32_t header_va, uint32_t source_width, uint32_t source_height);

// SwordMan (2026-10-26): a 1280x720 render target (the scene's, which MGR sizes apart from its device) is made the
// screen's width when bound (render/surfaces.cpp). True when the header changed.
bool WidenScreenSurface(uint32_t surface_va);
// One WidenScreenSurface widened: its 1280x720 viewports and scissors are widened too (render/draw.cpp).
bool IsWidenedSurface(uint32_t surface_va);

// SwordMan (2026-10-26): frames with (almost) no draw to a widened target (logos, videos, menus) are 2D in the
// console's 1280 columns, at the left of the wider back buffer: the present shows those 1280 columns, 16:9 with bars.
// On the RP5 the logos make 3 such draws a frame (the scene's clears and passes), the movies (the prologue's cutscene)
// 0, the 3D title 63-106, combat 150-380.
// NoteWidenedDraw: a draw into a widened target (render/draw.cpp). TakeWidenedDraws: at the Swap, the frame's count,
// and clears it. SetFrame2D / Frame2D: the presented frame's state (render thread, FrontBufferImageLocked).
void NoteWidenedDraw();
uint32_t TakeWidenedDraws();
void SetFrame2D(bool frame_2d);
bool Frame2D();

// Zandatsu (renut/0046, 12/11): the menus over the scene (the save screen after Start, the pause, MISSION FAILED) copy
// the console's 1280 columns of the back buffer into a texture and draw their filtered background from it, laid out
// for those 1280 columns: past them the scene showed unfiltered ("an image repeated near A/B"). Combat and the main menu
// make no such copy. NoteScreenCapture: a resolve of those columns (render/draw.cpp); TakeScreenCaptures: the frame's
// count, for the 2D test at the Swap (d3d/hooks/device.cpp), and clears it.
void NoteScreenCapture();
uint32_t TakeScreenCaptures();

} // namespace renut::gpu
