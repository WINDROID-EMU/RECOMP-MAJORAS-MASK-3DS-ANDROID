# 3dsrecomp — Android `arm64-v8a` Port Skeleton (MM3D)

This directory contains the minimal Android Gradle + CMake skeleton prepared to link the prebuilt ARM64 gamecode archive (`build-android-arm64/libmm3d_gamecode_arm64.a`) compiled on the Moto G100.

## Already prepared
- `runtime/platform_posix.cpp`, `runtime/watch.cpp`, `runtime/core.cpp`, `runtime/main.cpp`: Android Bionic (`__ANDROID__`) portability, `logcat` logging, and `SDL_GetAndroid*StoragePath()`.
- `runtime/text_freetype.cpp`: Fontconfig-free Android font loading (`/system/fonts/Roboto-Regular.ttf` / `Roboto-Bold.ttf`).
- `runtime/cloud_none.cpp`: No-op cloud save stub (no `libcurl` / OpenSSL needed).
- `runtime/touch.cpp`, `runtime/settings.h`, `runtime/frontend.cpp`, `runtime/launcher.cpp`, `runtime/menu.cpp`: Mobile touch layout and background/foreground lifecycle enabled on `__ANDROID__`.
- `CMakeLists.txt` (`RECOMP_GAMECODE_PREBUILT`): Supports linking `build-android-arm64/libmm3d_gamecode_arm64.a` directly.

## Prerequisites to build the APK
1. Install **JDK 17**, **Android SDK** (`compileSdk 35`, `minSdk 30`), and **Android NDK r27** (`27.2.12479018`).
2. Add **SDL3** (`external/SDL`, plus its Java `org.libsdl.app` sources in Gradle `sourceSets`), **FreeType**, and **HarfBuzz**.
3. For **Turnip (Vulkan 1.3/1.4 on Adreno 650 / Moto G100)**:
   - Migrate `runtime/gpu/vulkan.cpp` from static `libvulkan` + `VMA_STATIC_VULKAN_FUNCTIONS 1` to `VK_NO_PROTOTYPES` + `VMA_DYNAMIC_VULKAN_FUNCTIONS 1` (`volk` + `adrenotools_open_libvulkan`).
   - Handle `queueCount == 1` on Adreno 6xx (`vulkan.cpp:2044`) by sharing the queue with a mutex or falling back to CPU readback presentation.
   - Link `libadrenotools` + `shaderc_combined` and add a disk SPIR-V cache in `compile_glsl()`.
4. Place extracted game data (`data/mm3d/*`: `exheader.bin`, `code.bin`, `info.json`, `romfs.bin`, `exefs/`) under:
   `/sdcard/Android/data/org.recomp3ds.mm3d/files/game/`
