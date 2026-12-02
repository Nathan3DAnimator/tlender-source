# Tlender

**English** · [Português](README.pt.md)

**Tlender is a 3D app for modeling, animating and rendering characters and scenes**, written from scratch in C11 and
Vulkan to be fast. It is inspired by Blender: it uses the same shortcuts, menus and concepts, and it opens and saves
`.blend` files. Tlender is an independent project, not affiliated with or endorsed by the Blender Foundation.

This repository holds the **source code**. The ready-to-use program is on the
[releases page](https://github.com/NathanLourencoPeixoto/tlender-releases/releases/latest) (Windows) and on
[Tlender Mobile](https://github.com/NathanLourencoPeixoto/tlender-mobile-releases) (Android).

## Building on Windows

You need:
- **Visual Studio 2022** with "Desktop development with C++" (it brings CMake and Ninja);
- the **Vulkan SDK** 1.4 (LunarG), with `VULKAN_SDK` set (its installer does it);
- optionally [sccache](https://github.com/mozilla/sccache) on the `PATH` for faster rebuilds (or pass `-NoCache`).

```powershell
powershell -ExecutionPolicy Bypass -File tlender/tools/build.ps1
```

The program and the tests come out in `tlender/build-dev/Release` (`tlender.exe`, `tlender_tests.exe`).

### Optional parts (downloaded from their publishers, not kept here)

| Script | What it adds | Without it |
|---|---|---|
| `tlender/tools/fetch_dlss.ps1` | NVIDIA DLSS (the NGX SDK and its DLLs) | DLSS is reported as unavailable |
| `tlender/tools/fetch_sam2.ps1` | SAM 2.1 for the rotoscoping (ONNX Runtime + DirectML) | rotoscoping by AI is unavailable |
| `tlender/tools/fetch_mocap_models.ps1` | the models the video mocap tests use | the app downloads them on first use |
| `tlender/tools/fetch_arcore.ps1` | Google ARCore for Tlender Mobile's virtual camera | the phone camera uses rotation only |

Run the script, then build again. The video motion engine (`tlender/mocap_engine`) is installed from inside the app.

### Tests

`tlender_tests.exe` (run from `tlender/build-dev/Release`) runs the whole suite (tens of thousands of checks, it takes
a while); `tlender_tests.exe <mode>` runs one area (the modes are listed in `tlender/tests/test_core.c`).

### Tlender Mobile (Android)

`tlender/android/build_apk.ps1` builds the APK without Gradle (it needs the Android SDK and NDK, `ANDROID_HOME`).
It signs the APK with a key it creates in `%USERPROFILE%\.tlender-release` on the first run.

## Online services

Builds from this source talk to nothing by default: bug reports, crash reports, suggestions and the anonymous usage
count are off (`tlender/data/branding/endpoints.ini` has no relay). The update check still reads the official
releases. If you publish your own build, point `endpoints.ini` to your own services.

## License

Tlender is free software under the **GNU General Public License v3 or later** (`LICENSE`), with an additional
permission to link with the NVIDIA DLSS SDK, Microsoft DirectML and Google ARCore (`LICENSE-EXCEPTION.md`).

The third-party components keep their own licenses: see `THIRD_PARTY.md`. **Parts of the video motion engine
(`tlender/mocap_engine/third_party`) are licensed for non-commercial research use only.**

"Blender" is a trademark of the Blender Foundation.
