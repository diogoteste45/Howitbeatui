// Host-side definitions for kernel exports the prebuilt SDK does not provide.
// Compiled into the fifadllzf module target (see CMakeLists.txt).

#include <rex/ppc/hook.h>

// The SDK leaves xboxkrnl_usbcam.cpp out of the build; FIFA 10 only probes for a
// camera, so "not connected" is the right answer.
REX_EXPORT_STUB_RETURN(__imp__XUsbcamGetState, 0)
REX_EXPORT_STUB_RETURN(__imp__XUsbcamSetConfig, 0)

// Main menu QUIT TO DESKTOP (see Fix_QuitToDesktop in src/game_hooks.h). The game has already
// saved anything it needed to by the time this menu is shown; end the process right away, like
// closing the window does.
#include <rex/ppc/context.h>
#include <cstdio>
#include <cstdlib>
#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

void Fix_QuitToDesktop(PPCRegister& /*r3*/) {
  std::fflush(nullptr);
#if defined(_WIN32)
  TerminateProcess(GetCurrentProcess(), 0);
#else
  std::exit(0);
#endif
}
