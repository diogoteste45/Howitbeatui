# Adreno Tools integration — FIFA 10 Recomp Android

The Android build integrates upstream `libadrenotools` into the ReXGlue Vulkan loader. It does not flash or replace the phone's system driver. A custom driver is loaded only inside the FIFA 10 process, without root.

## In the app

1. Open **ADRENO TOOLS • DRIVER VULKAN** in the launcher.
2. Tap **IMPORTAR DRIVER VULKAN (.ZIP)** and choose an AdrenoTools/ADPKG driver ZIP.
3. Select the imported package in the list. The selection is saved and used the next time FIFA 10 starts.
4. To return to Qualcomm's system driver, select **Driver padrão do sistema (Qualcomm)**.
5. **REMOVER DRIVER IMPORTADO** deletes the selected package from app-private storage.

Packages must contain a root `meta.json` with `schemaVersion` and `libraryName`, the named ARM64 Vulkan driver `.so`, and any dependent `.so` files. ZIP extraction blocks path traversal and limits expanded size. The main library is checked for ELF64/AArch64 before installation, and every packaged `.so` is given app-owner read/execute permissions so Android can map it from private storage. Driver files are stored under the app's internal `files/adreno_drivers/` directory, never on shared storage.

The app probes a selected driver by creating a temporary Vulkan instance and enumerating physical devices. If loading or this basic probe fails, ReXGlue falls back to the system Vulkan loader. This probe cannot guarantee that every optional Vulkan extension used by the renderer is supported; use packages built for the phone's Adreno generation and keep the system-driver option available.

Custom drivers are executable native code. Import ZIPs only from sources you trust. A driver change requires restarting the game; it does not modify Android's global GPU driver. Shader/config file redirection is kept in the app's private `files/adrenotools_redirect/` directory.

## Build on Termux

Run from the project root:

```bash
tools/build_adrenotools_android.sh
```

The script fetches upstream `bylaws/libadrenotools` (including its `linkernsbypass` submodule) if absent, applies `tools/patch_rexglue_adrenotools.py` to the local ReXGlue SDK checkout, builds `librexbase` and the four hook libraries, rebuilds the Android native game library, and assembles the release APK. It verifies that the confirmed AAudio library hash is unchanged before packaging.
