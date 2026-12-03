#!/data/data/com.termux/files/usr/bin/bash
set -euo pipefail
REPO="$(cd "$(dirname "$0")/.." && pwd)"
SDK="${REXGLUE_SDK_DIR:-$HOME/projects/fifa10-port-validation/rexglue-sdk}"
PKG="${REXGLUE_ANDROID_PACKAGE_DIR:-$HOME/projects/fifa10-port-validation/rexglue-android-package}"
SDK_BUILD="$SDK/out/termux-android-audio"
HOOK_OUT="$REPO/android/app/src/main/jniLibs/arm64-v8a"
if [ ! -f "$REPO/third_party/libadrenotools/CMakeLists.txt" ]; then
  mkdir -p "$REPO/third_party"
  git clone --depth 1 https://github.com/bylaws/libadrenotools.git "$REPO/third_party/libadrenotools"
  git -C "$REPO/third_party/libadrenotools" submodule update --init --recursive
fi
python "$REPO/tools/patch_rexglue_adrenotools.py" "$SDK"
cmake -S "$SDK" -B "$SDK_BUILD" \
  -DANDROID=ON -DCMAKE_ANDROID_ARCH_ABI=arm64-v8a \
  -DADRENOTOOLS_SOURCE_DIR="$REPO/third_party/libadrenotools" \
  -DADRENOTOOLS_HOOK_OUTPUT_DIR="$HOOK_OUT" \
  -DBUILD_EXTERNAL=OFF -DCMAKE_BUILD_TYPE=Release
cmake --build "$SDK_BUILD" --target rexbase adrenotools hook_impl main_hook file_redirect_hook gsl_alloc_hook -j2
# Rebuild the actual ReXGlue GPU provider modules; Vulkan compatibility settings live here.
cmake --build "$SDK_BUILD" --target rexgpu rexgpu-xenos-vulkan -j2
GPU_LIBS="librexgpu.so librexgpu-xenos-vulkan.so"
# Package Renut as an opt-in module only when this SDK build was configured with
# FIFA_RENUT_SOURCE_DIR/FIFA_RENUT_OUT_DIR. Vulkan remains the default driver.
if cmake --build "$SDK_BUILD" --target help 2>/dev/null | grep -q 'rexgpu-xenos-renut'; then
  cmake --build "$SDK_BUILD" --target rexgpu-xenos-renut -j2
  test -s "$SDK/out/android-arm64/librexgpu-xenos-renut.so"
  GPU_LIBS="$GPU_LIBS librexgpu-xenos-renut.so"
fi
for lib in $GPU_LIBS; do
  cp "$SDK/out/android-arm64/$lib" "$PKG/lib/$lib"
  cp "$SDK/out/android-arm64/$lib" "$HOOK_OUT/$lib"
done
cp "$SDK/out/android-arm64/librexbase.so" "$PKG/lib/librexbase.so"
cp "$SDK/out/android-arm64/librexbase.so" "$HOOK_OUT/librexbase.so"
# VdSwap_entry and the Xbox kernel PM4 path live in librexkernel; package
# the freshly rebuilt module rather than silently retaining the previous ABI.
cp "$SDK/out/android-arm64/librexkernel.so" "$PKG/lib/librexkernel.so"
cp "$SDK/out/android-arm64/librexkernel.so" "$HOOK_OUT/librexkernel.so"
cmake --build "$REPO/game/out/termux-android" --target fifa_rexglue -j2
cp "$REPO/game/out/termux-android/libfifa_rexglue.so" "$HOOK_OUT/libfifa_rexglue.so"
cp "$REPO/game/out/termux-android/libfifa_rexglue_fifadllzf.so" "$HOOK_OUT/libfifa_rexglue_fifadllzf.so"
AUDIO_HASH="$(sha256sum "$HOOK_OUT/librexapu-sdl3.so" | awk '{print $1}')"
EXPECTED_AUDIO_HASH="0ad0d62616708849c1acaf10d0387e50b803153f767faf4a1934835fd15d6bb0"
if [ "$AUDIO_HASH" != "$EXPECTED_AUDIO_HASH" ]; then
  echo "Audio library hash changed unexpectedly: $AUDIO_HASH" >&2
  exit 1
fi
export ANDROID_HOME="$HOME/android-sdk" ANDROID_SDK_ROOT="$HOME/android-sdk"
printf 'sdk.dir=%s\n' "$ANDROID_HOME" > "$REPO/android/local.properties"
(cd "$REPO/android" && gradle --no-daemon assembleRelease)
DEST="/storage/emulated/0/Download/FIFA10Recomp"
mkdir -p "$DEST"
cp "$REPO/android/app/build/outputs/apk/release/app-release.apk" "$DEST/FIFA10Recomp-AdrenoTools.apk"
sha256sum "$DEST/FIFA10Recomp-AdrenoTools.apk"
echo "APK: $DEST/FIFA10Recomp-AdrenoTools.apk"
