// Host functions called from generated guest code via [[midasm_hook]] (fifadllzf_hooks.toml).
// Force-included into the fifadllzf module target (see CMakeLists.txt).
// Keep this header stable: changing it recompiles every generated file (~10 min).

#pragma once

#include <rex/ppc/context.h>

// Front-end worker sub_82A4F768 runs a few frames before the boot flow creates the session
// manager (app+100). Returning true jumps to the worker's epilogue, skipping that frame.
inline bool Fix_SkipWorkerWithoutManager(PPCRegister& r3) { return r3.u32 == 0; }

// WebOffer (online hub promo tile) Title/Text getters (sub_8294A6F0 / sub_8294A720) return null
// when no offer was downloaded; the front-end script then builds a string from null and crashes
// (sub_836DE2F0 -> ... -> sub_82ED58E8). The other getters already fall back to "" constants;
// do the same here (0x8238C41A is an empty string in .rdata).
inline void Fix_WebOfferNullString(PPCRegister& r3) {
  if (r3.u32 == 0) r3.u64 = 0x8238C41A;
}

// Online "Downloading squads": RosterManagerConcrete (sub_8297CDA8) gets OSDK_ROSTER's
// ROSTER_URL/ROSTER_VER from the Blaze config and asks the roster store whether that version is
// installed (virtual call, result in r3). If not, it downloads the roster update from EA's
// servers, which no longer exist, and the match never starts. Always answer "user has the
// latest roster": both players then use the squads from the disc, which are identical.
inline void Fix_RosterIsCurrent(PPCRegister& r3) { r3.u64 = 1; }

// Main menu "QUIT TO DESKTOP" (the demo's Quit Demo item, unhidden by the mod): its Yes callback
// is the script native ION_Notification.QuitDemo (sub_828A3028), which hands control back to the
// console. On PC: close the game. Defined in src/platform_stubs.cpp.
void Fix_QuitToDesktop(PPCRegister& r3);

// Generic diagnostic probes (implemented in src/probes.cpp, so they can change without a full
// rebuild). Each logs its three registers to probe_trace.log when the values change; a value
// that points at guest ASCII text is printed as a string. Hook with exactly three registers.
// Probes are only active when the environment variable FIFA10_PROBES=1 is set.
void Probe0(PPCRegister& a, PPCRegister& b, PPCRegister& c);
void Probe1(PPCRegister& a, PPCRegister& b, PPCRegister& c);
void Probe2(PPCRegister& a, PPCRegister& b, PPCRegister& c);
void Probe3(PPCRegister& a, PPCRegister& b, PPCRegister& c);
void Probe4(PPCRegister& a, PPCRegister& b, PPCRegister& c);
void Probe5(PPCRegister& a, PPCRegister& b, PPCRegister& c);
void Probe6(PPCRegister& a, PPCRegister& b, PPCRegister& c);
void Probe7(PPCRegister& a, PPCRegister& b, PPCRegister& c);
void Probe8(PPCRegister& a, PPCRegister& b, PPCRegister& c);
void Probe9(PPCRegister& a, PPCRegister& b, PPCRegister& c);
void Probe10(PPCRegister& a, PPCRegister& b, PPCRegister& c);
void Probe11(PPCRegister& a, PPCRegister& b, PPCRegister& c);
void Probe12(PPCRegister& a, PPCRegister& b, PPCRegister& c);
void Probe13(PPCRegister& a, PPCRegister& b, PPCRegister& c);
void Probe14(PPCRegister& a, PPCRegister& b, PPCRegister& c);
void Probe15(PPCRegister& a, PPCRegister& b, PPCRegister& c);
