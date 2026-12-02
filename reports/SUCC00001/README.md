# SUCCI (homebrew benchmark)

| | |
| --- | --- |
| Title ID | `SUCC00001` (Succi Benchmark, homebrew by GS-Soft) |
| Game version | `1.00` |
| Status | 🟠 Boots, menu renders |
| Test device | Infinix Note 40 Pro+ 5G (MediaTek Dimensity 7020, PowerVR BXM-8-256), Android 15 |
| GPU driver | PowerVR B-Series Vulkan Driver 1.473.1398, Vulkan 1.1.170 |
| Build | host app 0.2.0 (versionCode 8), runtime from branch `mid-range-devices` at `25f9cf5` (Tracy off) |
| Date | 2 December 2026 |
| Module policy | known-system (the homebrew's own `libc.prx` and `libSceFios2.prx`) |

## Result

The first PS4 software to run on the Vulkan 1.1 tier. The menu is ready about 4 s after launch:

- the runtime picks the mid-range tier on the BXM-8-256: a Vulkan 1.1 device whose 1.2/1.3
  features come from extensions, without dynamic rendering or extended dynamic state;
- SUCCI reports its GPU path ready (`SUCCI_SPACE_GPU_READY backend=guest-gnm`,
  `SUCCI_GPU_UI_READY`) and its audio ready (`SUCCI_AUDIO_READY`, 48 kHz stereo);
- the menu is drawn correctly at 1280x720 in landscape, centred at 16:9.

## Performance

Not measured yet: the Graphics Benchmark (level 8) and the Joypad Test have not been run.
The battery sensor read 29 °C during the menu test.

## Problems

- Logged at start, none of which stops the menu (among others; the full log is kept locally):
  libkernel HLE calls `Jahsnh4KKkg` and `FIs3-UQT9sg` return error 38 and `wW+k21cmbwQ`
  returns error 95; `scePadInit` is a stub.
- History: before Tracy was turned off on Android, the runtime library did not load at all
  (Tracy's initial-exec TLS); before host 0.1.x was fixed, the picture was a portrait strip when
  rotation was locked.

## Screenshots

![SUCCI main menu on the PowerVR BXM-8-256, host 0.2.0](2026-12-02-180430-menu.png)

![The same menu with the on-screen controller](2026-12-02-menu-touch-controls.png)
