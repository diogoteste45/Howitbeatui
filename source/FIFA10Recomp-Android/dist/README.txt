FIFA 10 PC (unofficial recompiled port)
=======================================

You need
--------
1. Your own copy of FIFA 10 for Xbox 360: the USA disc (English, French, Spanish) or one of the
   European discs (English/Polish/Russian, French/German/Italian, Spanish/Czech/Hungarian). Its
   ISO file (the launcher extracts it for you, once), or a folder with its extracted files
   (default.xex, data0.big ... data7.big). The game files are not included here. Players with any
   of these discs can play each other online.
2. A graphics card that supports DirectX 12.
(The Microsoft Visual C++ runtime the game needs comes with it.)

Install it with "FIFA10-PC-Setup.exe": it adds a FIFA 10 shortcut (uninstall it from Windows
Settings > Apps, like any program). The first time you start it, the launcher asks for your FIFA 10
ISO and unpacks it, then builds the PlayStation-style menus from your game files (about a minute,
once).

Updates: when a new version is out, the launcher shows "Update available" with an UPDATE button at
the top right. It downloads the new version from GitHub, checks it, installs it and restarts; your
settings, game files and saves are kept. Untick "Check for updates" there to turn this off.

Language: the launcher's "Language" list has your disc's three languages for the menus and text
("Automatic" picks Windows' language when the disc has it). The commentary language is set in the
game: GAME SETTINGS.

Optional: your FIFA 10 PS3 copy (USA or Europe) adds EA's own PS3 button icons and the PS3
version's tutorial videos. Choose it with "PS3 copy..." in the launcher: its disc image (.iso) or
its folder (the one with PS3_GAME). A disc image is copied out once (about 2.5 GB). The launcher
unlocks the USA and European discs' encryption itself, so no .dkey file is needed. The menus are
rebuilt with it the next time you press Play.

Start the game with the FIFA 10 shortcut or "FIFA 10 Launcher.exe" (not fifa10.exe): the
launcher loads the PlayStation-style menus, the PC settings and the online settings.

Playing online with a friend who is hosting
-------------------------------------------
1. Install with "FIFA10-PC-Setup.exe".
2. Open FIFA 10 (the shortcut, or "FIFA 10 Launcher.exe").
3. Game files (first start only): click "ISO file..." and choose your FIFA 10 ISO (or drag
   the ISO onto the launcher). It is extracted next to the launcher, about 6 GB, which takes a
   few minutes once.
   Already extracted it? Click "Folder..." and choose that folder instead.
4. Username: pick a name. It must be different from your friend's.
5. Choose "Join a server" and type the room code your friend sends you (like K7QM-4XZP).
   Or, with Discord, just click Join on their invite.
6. Press Play, then go to ONLINE GAME MODES and start a Quick Match. Your friend does the same.
   Keep the launcher open while you play: your connection to the host runs through it.

Nobody needs to open ports or change anything on their router for a room code.
If Windows asks whether to allow the game or the launcher on the network, click Allow.

Discord: with Discord open, your status shows FIFA 10. While you play online, friends
can click "Ask to Join", or you can invite them from a chat (+ > Invite to FIFA 10).
Accepting an invite starts the launcher and joins that game.

Hosting
-------
Choose "Host a server" and press Play. The launcher starts the server and shows a room code
(the "Copy code" button copies it). Send it to the other player, or invite them on Discord.
Only one of you needs to host, and it doesn't matter who: the game plays the same either way.

How room codes work: the two launchers meet through free public message servers (MQTT; what
they send is encrypted with the room code), find their internet addresses with a STUN server,
and then connect straight to each other (UDP hole punching), as Dolphin's room codes do.
Some routers can't be connected through this way (a strict NAT, or some providers that share
addresses: CGNAT). If joining says it can't reach the host, swap: the other player hosts.

Joining by internet address (the old way) still works: the joining player types the host's
internet address instead of a code. Then the host's router must let them in: the launcher opens
the ports automatically if UPnP is on; if not, forward TCP 42100, TCP 10041 and UDP 3658 to
the host's PC. On the same network, use the host's LAN address shown in the launcher.
When joining by address, the launcher first checks that the server answers and tells you if
it doesn't.

PC settings
-----------
In the game: MY FIFA 10 > GAME SETTINGS, then press R1 to the last three tabs:
- DISPLAY: Resolution, Display Mode, Aspect Ratio, Button Prompts, Restart Game.
- GRAPHICS: Renderer, Upscaler, Upscaler Quality, Restart Game.
- PERFORMANCE: Frame Rate, V-Sync, Anti-Aliasing, Anisotropic Filtering.
Changes are saved right away. Display Mode and everything on PERFORMANCE (and the Upscaler
options) apply immediately; Resolution, Aspect Ratio, Button Prompts and Renderer take effect
after a restart: set Restart Game to "Restart Now".
- Renderer: ReGPU (the default: faster, with DLSS and FSR 3 upscaling) or Classic (the original).
  The first start with ReGPU compiles all of the game's shaders behind a progress screen
  (about half a minute), so nothing stutters or flickers later; after that it starts at once.
- Upscaler (ReGPU only): Off, FSR 1, FSR 3 or DLSS. DLSS needs an NVIDIA RTX card;
  FSR works on any card. Upscaler Quality: Native (anti-aliasing only) to Ultra Performance.
- Resolution: 1280 x 720 (the console's), 1920 x 1080, 2560 x 1440, 3840 x 2160 or 5120 x 2880.
  ReGPU draws exactly that; Classic draws 1920 x 1080 at 2560 x 1440 and scales it down.
- Aspect Ratio: 16:9 or 4:3. In 4:3 the game lays out its picture and HUD for a 4:3 screen,
  as on a standard TV or CRT.

Button Prompts
--------------
PlayStation (default): PlayStation button icons, a DualShock controller picture and PlayStation
wording. With your PS3 copy (see above) the icons are EA's own PS3 ones and the Tutorial Videos
menu plays the PS3 version's videos with matching subtitles; without it the icons are drawn and the
videos are the Xbox 360 ones. The buttons sit where an Xbox pad's are: L1/R1 = LB/RB (menu tabs),
L2/R2 = LT/RT (R2 sprints).
Xbox: the game's original Xbox 360 buttons, pictures and tutorial videos.

Player names above heads (offline): GAME SETTINGS > HUD = Indicator, Indicator = Player Name.

If something goes wrong
-----------------------
Send run.log (in this folder) to whoever is hosting.

Licences for the included NVIDIA DLSS, AMD FidelityFX and ReGPU components are in the
licenses folder.
