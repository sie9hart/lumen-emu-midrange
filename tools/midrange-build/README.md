# Building the PS4 core for arm64 Android (WSL Ubuntu 24.04)

Order, all from WSL with the fork cloned at `~/lumen-mr`:

1. `python3 tools/prepare_source_dependencies.py` and
   `python3 source/gen4/tools/prepare_dependencies.py --platform android` (deps in `~/lumen-deps`).
2. `ffmpeg.sh`: FFmpeg through Lumen's own recipe (`BuildAndroidFfmpeg.py`, pinned archive),
   installed to `~/lumen-ffmpeg-work/install`.
3. `configure.sh`: the parent build in `~/lumen-build/android-arm64`.
   - RelWithDebInfo is required for Android FEX.
   - `KYTY_GLSLANG_VALIDATOR` must point at a glslang binary: set `GLSLANG_VALIDATOR`, or have
     `glslangValidator` on `PATH`.
4. `build.sh`: builds FEX and the parent libraries.
   - Pass `-DANDROID_NDK=...`; without it `build_runtime.py` treats the build as Linux.
5. `build_gen4.sh`: configures and builds the PS4 runtime itself, then stages `liblumen_android_gen4.so`.
   - Needs a host build of dear_imgui's `binary_to_compressed_c` for `IMGUI_FONT_EMBED_EXECUTABLE`.
6. `build_changed.sh`: compiles only the `.cpp` files changed on the branch. This is a fast check.
7. The APK: `midrange-host/build-apk.sh` (copy `midrange-host` to ext4 first).

Memory: some translation units need 4–7 GB each, for example `core/libraries/system/userservice.cpp`.
Use 2 jobs, and give WSL at least 11 GB plus swap in `.wslconfig`.
