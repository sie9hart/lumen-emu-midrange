# PS4 runtime host app (mid-range fork)

A minimal Android app that starts the PS4 runtime of the Lumen core
(`liblumen_android_gen4.so`, from `../lumen-emu-midrange`) on an arm64 phone. The public core
has no app shell, so this is the smallest shell its native contract needs: pick a game folder,
start the runtime, report how it ended. There is no dashboard and no touch controls (the native
runtime draws none; a gamepad is required).

- App id: `io.github.sie9hart.ps4midrange` (new; it replaces nothing on the phone).
- Java package: `it.gssoft.lumenemu.spike`, because the runtime's JNI names are fixed.
- minSdk 33, targetSdk 36, arm64-v8a only. Debug-key signed.
- License: GPL-2.0-or-later (same as the core it hosts).

## Pieces

| File | Purpose |
| --- | --- |
| `app/src/main/java/it/gssoft/lumenemu/spike/HostLauncherActivity.java` | Launcher. Asks for all-files access, picks the game folder (text field + a small folder browser), checks `eboot.bin` / `sce_sys/param.sfo`, picks the module policy, starts `RuntimeActivity`. Shows the last session failure. |
| `app/src/main/java/it/gssoft/lumenemu/spike/RuntimeActivity.java` | SDL3 activity in its own process (`:ps4`). Names the libraries and the entry point, builds argv, implements every callback the runtime looks up, declares the runtime's JNI methods it uses, and ends its process when the session ends. |
| `app/src/main/java/it/gssoft/lumenemu/spike/Gen4HttpsTrust.java` | Verbatim copy of the core's Android HTTPS trust helper (`lumen-emu-midrange/android/app/src/main/java/...`). |
| `app/src/main/AndroidManifest.xml` | Permissions (all-files access, internet, vibrate) and the two activities. |
| `app/build.gradle.kts` | AGP setup plus two tasks: `prepareSdlJava` (SDL3 Java glue, generated) and `stageNativeLibs` (prebuilt `.so` files as jniLibs). |
| `gradle.properties` | Paths of the native inputs (all overridable with `-P`). |
| `build-apk.sh` | Runs Gradle in WSL with the SDK/JDK used by the existing launcher, offline, 2 workers. |

The SDL3 Java classes are not stored here. `prepareSdlJava` copies them from the SDL3 checkout
the runtime is built against (`lumen.sdl3Dir`, pinned at `d5af35e3fbb5`) into
`app/build/generated/sdlgen4/java`, renaming `org.libsdl.app` to `org.libsdlgen4.app`. Same
source, so `SDLActivity`'s Java/C version check (`3.5.0`) always matches.

## Native contract

Line numbers are from `../lumen-emu-midrange` at `a7ea466` unless the path says otherwise.

### Libraries and load order

The PS4 runtime is a separate configure (`source/gen4`) driven by the parent Android build:

- `android/app/src/main/cpp/CMakeLists.txt:820-828`: target `lumen_android_gen4_build` runs
  `source/gen4/tools/build_runtime.py`, which builds `lumen_gen4_runtime` and copies it to
  `<build>/gen4-stage/arm64-v8a/liblumen_android_gen4.so` (`build_runtime.py:58-64`).
- `source/gen4/CMakeLists.txt:1113-1115, 1157`: on Android it is a shared library named
  `liblumen_android_gen4.so`; entry sources are `src/lumen/android_main.cpp` and
  `android_ui.cpp` (`build_runtime.py:52-53`).
- `source/gen4/externals/CMakeLists.txt:109`: SDL3 is linked **statically** (`SDL_SHARED OFF`),
  so there is no `libSDL3.so`.
- `source/gen4/CMakeLists.txt:1140-1150`: it links the parent's
  `liblumen_android_documents.so` (`android/app/src/main/cpp/CMakeLists.txt:486-490`).
- The parent build uses `ANDROID_STL=c++_shared` (cache of `~/lumen-build/android-arm64`), so
  `libc++_shared.so` from the NDK must ship (`liblumen_android_documents.so` lists it as NEEDED).
- FEX for the PS4 runtime is static (`source/gen4/cmake/direct_fex/CMakeLists.txt:138-187`,
  `Gen4ParentRuntime.cmake`); the Vulkan host shim is static too
  (`android/app/src/main/cpp/Ps5AdrenoTools.cmake`, `lumen_android_vulkan_driver_host`).

So the APK carries exactly three libraries, loaded in this order by `RuntimeActivity.getLibraries()`:

1. `libc++_shared.so`
2. `liblumen_android_documents.so`
3. `liblumen_android_gen4.so` (SDL3's `JNI_OnLoad` runs here and registers the SDL natives)

Not packaged: `liblumen_android_spike.so` (SDL2-based older runtime + dashboard JNI; it exports
the **same** `Java_it_gssoft_lumenemu_spike_RuntimeActivity_*` names as the PS4 runtime,
`android/app/src/main/cpp/AndroidRuntimeUi.cpp:383-531` vs `source/gen4/src/lumen/android_ui.cpp:355-528`,
so the two must never share a process), `liblumen_android_ps5.so`, and the adrenotools hook
libraries (custom drivers are not used).

### SDL3 activity contract

- JNI package rename: `source/gen4/externals/CMakeLists.txt:121-127` rewrites `org_libsdl_app` /
  `org/libsdl/app` to `org_libsdlgen4_app` / `org/libsdlgen4/app` in `SDL_android.c`,
  `hid.cpp` and `SDL_androidevents.c`. The Java glue must therefore live in
  `org.libsdlgen4.app`; SDL's `JNI_OnLoad` registers `SDLActivity`, `SDLInputConnection`,
  `SDLAudioManager`, `SDLControllerManager` and `HIDDeviceManager` there
  (`sdl3/src/core/android/SDL_android.c:578-596`).
- Vulkan loading inside SDL goes through `LumenGen4SDL_LoadObject/LoadFunction/UnloadObject`
  (`externals/CMakeLists.txt:128-139`, `src/lumen/android_main.cpp:136-142`).
- Entry point: SDL dlopens `getMainSharedObject()` (default
  `<nativeLibraryDir>/lib<last library>.so`) and calls `getMainFunction()`
  (`SDL_android.c:827-912`). We return `LumenAndroidGen4MainV1`
  (`src/lumen/android_main.cpp:70`). The libraries are extracted (`useLegacyPackaging`) so that
  path exists.
- `argv[0]` is always `"app_process"` (`SDL_android.c:856`); `getArguments()` supplies the rest.
- Surface: the renderer calls the static `getNativeSurface()` on the activity class
  (`src/video_core/renderer_vulkan/vk_platform.cpp:137`), inherited from `SDLActivity`.

### argv (`src/lumen/android_main.cpp:72-129`)

`argc` must be 10, 11 or 12. This host sends 11:

| # | Value sent | Rule |
| --- | --- | --- |
| 1 | game folder, canonical path | absolute, existing, not a symlink; holds `eboot.bin`, `sce_sys/param.sfo`, no `sce_sys/param.json` (`admission.cpp:230-247`) |
| 2 | `<filesDir>/ps4-data` | absolute existing directory outside argv[1] (`admission.cpp:264-269`); becomes the user/save root (`session.cpp:39`) |
| 3, 4 | `1280`, `720` (or `1920`, `1080`) | 320..7680 x 240..4320; 1280x720 also sets the internal resolution (`session.cpp:63-66`) |
| 5 | `0` / `1` | diagnostics; ignored when the runtime is built with `NDEBUG` (RelWithDebInfo does define it) (`android_main.cpp:96-102`) |
| 6 | `0` | must be `"0"` (`android_main.cpp:91-92`) |
| 7 | `known-system` / `eboot-only` | `known-system` needs `sce_module/libc.prx` or `libSceFios2.prx` (`admission.cpp:254-263`); the launcher picks it automatically when one exists |
| 8, 9 | `""`, `""` | custom driver dir/name; empty = system driver |
| 10 | `system` | loader mode (`AndroidVulkanDriver.cpp:201-220`): stock `libvulkan.so` (`:298-309`). Turnip/PanVK paths are never taken. |
| 11 | (not sent) | `succi-demo-v2` benchmark marker only |

### Java methods the native side calls (looked up on the activity's class)

| Method | Signature | Where |
| --- | --- | --- |
| `onNativeSessionFailure(byte[] message, boolean graphics, String gpu)` | `([BZLjava/lang/String;)V` | `android_main.cpp:45-55`, then `_Exit(1)` (`:66`) |
| `onNativeRuntimeInputReady(boolean)` | `(Z)V` | `android_ui.cpp:173` |
| `onNativeRuntimeProgress(int permille, String)` | `(ILjava/lang/String;)V` | `android_ui.cpp:199-200` |
| `onNativeControllerState(boolean connected, boolean notify)` | `(ZZ)V` | `android_ui.cpp:146` |
| `onNativeImeDialog(long, String, String, String, int, int, int, int, int)` | `(JLjava/lang/String;Ljava/lang/String;Ljava/lang/String;IIIII)V` | `android_ui.cpp:313-314` |
| static `verifyHttpsPeer(byte[] host, byte[][] certs)` | `([B[[B)Z` | `src/core/libraries/network/android_https_trust.h:29` |
| static `getNativeSurface()` | `()Landroid/view/Surface;` | `vk_platform.cpp:137` (from `SDLActivity`) |

The `onNative*` UI callbacks reach the activity only after `nativeAttachRuntimeUi()`
(`android_ui.cpp:355-385`); `RuntimeActivity.onCreate` calls it.

### JNI exported by `liblumen_android_gen4.so` for `RuntimeActivity`

`nativeAttachRuntimeUi`, `nativeDetachRuntimeUi`, `nativeImeDialogUpdate(JLjava/lang/String;I)Z`,
`nativeImeDialogAccept(JLjava/lang/String;I)Z`, `nativeImeDialogCancel(J)V`,
`nativeRequestExit()Z`, `nativeVirtualButton(IZ)V`, `nativeVirtualAxis(II)V`,
`nativeResetVirtualController()V`, `nativeGetPresentedFrameCount()J`,
`nativeGetGuestFlipCount()J`, `nativeGetSucciBenchmarkStatus()Ljava/lang/String;`,
`nativeCancelSucciBenchmark()V`, `nativeSetSucciDemoActive(Z)V`
(`android_ui.cpp:355-528`). This host declares the first six it uses (attach, detach,
IME accept/cancel, request exit). `liblumen_android_documents.so` also exports
`Java_it_gssoft_lumenemu_spike_AndroidDocumentFileSystem_*`
(`android/app/src/main/cpp/AndroidDocumentFileSystem.cpp:428-584`), an optional bridge for
document-provider storage. Unmounted, file access is plain POSIX, which is what all-files
access gives us, so no Java class is needed for it.

### Lifecycle

- One session per process: `LumenRuntimeLaunchV1` refuses a second launch
  (`session.cpp:207`) and failures end the process with `_Exit`
  (`android_main.cpp:64-66`). `RuntimeActivity` therefore runs in `:ps4`, and its `onDestroy`
  kills that process when the activity finishes.
- Back: `nativeRequestExit()` (cooperative; the runtime pushes `SDL_EVENT_QUIT`,
  `android_ui.cpp:444-458`, and `sdl_window.cpp:297` stops). A second back within 3 s, or
  8 s without a stop, kills the process.
- A failure is written to `<filesDir>/last-session-failure.txt` from
  `onNativeSessionFailure` (synchronously, as the process dies right after); the launcher
  shows it.

### Environment variables

Nothing is required. The launcher's "Extra environment" box sets variables through
`SDLActivity.nativeSetenv` (plain `setenv`, `SDL_android.c:1635-1644`) before the SDL thread
starts. Useful ones read by the PS4 runtime: `LUMEN_VK11` (`vk_device_profile.cpp:21`;
`0` = demand Vulkan 1.3), `LUMEN_MALI_GPU_OPT`, `LUMEN_FRAME_PIPELINE_TRACE`,
`LUMEN_HOST_CRASH_REGISTERS=1` (non-NDEBUG builds: redirects stdout/stderr to
`<data>/android-runtime-crash.log`, `android_main.cpp:109-124`).

### API level and pages

- API 33+: `android/app/src/main/cpp/CMakeLists.txt:14-17` (native ELF TLS for FEX).
- Pages: FEX accepts 4 KiB and 16 KiB (`AndroidFexCoreLabAdmission.cpp:41-61`,
  `source/gen4/src/core/fex/fex_guest_engine.cpp:225-226`), but the upstream README states the
  direct FEX runtime currently needs 4 KiB host pages. Libraries are linked with 16 KiB
  segment alignment, which also loads on 4 KiB kernels. The target phone uses 4 KiB pages.

## Build (WSL)

Prerequisites, all already in WSL for the existing launcher: `~/android-sdk` (platform
`android-37.0`, build-tools, NDK `29.0.14206865`), `~/opt/jdk-25`, Gradle 9.5.0 and AGP 9.3.3
in `~/.gradle`.

1. Build the native runtime (separately; see the core README, Android section), so that these
   exist:
   - `/home/mtantawi/lumen-build/android-arm64/gen4-stage/arm64-v8a/liblumen_android_gen4.so`
   - `/home/mtantawi/lumen-build/android-arm64/liblumen_android_documents.so`
   - `~/ndk/29.0.14206865/toolchains/llvm/prebuilt/linux-x86_64/sysroot/usr/lib/aarch64-linux-android/libc++_shared.so`
2. Build the APK:

   ```bash
   cd /mnt/c/Users/hp/Documents/ps4-midrange/host-app
   bash build-apk.sh                     # -> app/build/outputs/apk/debug/app-debug.apk
   ```

   On `/mnt/c` each Gradle run takes 5-10 minutes (slow file access). To speed it up, copy the
   folder to ext4 first (`rsync -a --exclude build --exclude .gradle ./ ~/ps4-host-app/`) and
   build there.

   Other paths: `-Plumen.buildDir=...`, or `-Plumen.nativeLibDir=/dir/with/all/the/.so`
   (every `*.so` in it is packaged; the three above are required). Keep native symbols with
   `-Plumen.keepDebugSymbols=true`. Java/manifest only, no libraries needed:
   `bash build-apk.sh compileDebugJavaWithJavac`.
3. Check the APK before installing:

   ```bash
   unzip -l app/build/outputs/apk/debug/app-debug.apk | grep lib/arm64-v8a
   ~/ndk/29.0.14206865/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-readelf -d \
       ~/lumen-build/android-arm64/gen4-stage/arm64-v8a/liblumen_android_gen4.so | grep NEEDED
   ```

   Every NEEDED entry must be one of the three packaged libraries or a system library
   (`libandroid`, `liblog`, `libm`, `libdl`, `libc`, ...).

On the phone: open the app, grant all-files access, pick the folder that holds `eboot.bin`,
connect a gamepad, press Start. Logs: `adb logcat -s LumenGen4 LumenAndroidRuntime LumenAndroidVulkan Ps4MidrangeRuntime SDL`.
Runtime data (debug build): `adb shell run-as io.github.sie9hart.ps4midrange ls files/ps4-data`.

## Open questions

1. **NEEDED closure not verified yet.** `liblumen_android_gen4.so` has not been built on this
   machine; the three-library set comes from the CMake files. Confirm with `llvm-readelf -d`
   (step 3) once it exists, and add anything unexpected to `getLibraries()`.
2. **Vulkan 1.1 gate.** With the system loader, the runtime still needs the fork's tier work
   (`LUMEN_VK11`, steps 1-4 in `../START-HERE.md`) to accept the PowerVR BXM-8-256. Until then the
   expected outcome is a graphics failure recorded by `onNativeSessionFailure`.
3. **SDL3 Java version lock.** The Java glue is generated from `lumen.sdl3Dir`. If the runtime is
   rebuilt against a different SDL3 checkout, rebuild the APK too, or `SDLActivity` reports a
   version mismatch.
4. **IME dialog fields.** `type`, `option` and `enterLabel` from `onNativeImeDialog` are ignored
   (plain text field). Password or numeric dialogs may need them.
5. **No virtual controller.** The runtime accepts `nativeVirtualButton/Axis`, but this host has
   no overlay; without a physical gamepad the game gets no input.
6. **Relaunch while a session lives.** Starting a second game while the `:ps4` process still runs
   is not guarded beyond SDL's own re-creation check; back out of the first session first.
7. **Data directory.** `filesDir/ps4-data` is shared by all games (saves, caches, logs). The
   official app's layout is not public; a per-game directory may turn out to be preferable.
8. **Network.** `INTERNET` is requested because the runtime has an HTTPS client and the
   `verifyHttpsPeer` contract; it can be dropped if offline-only is wanted.
