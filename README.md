<h1 align="center">PS4 Mid-range</h1>

<p align="center"><strong>A PS4 emulator for mid-range Android phones, by Taurus silver.</strong></p>

<p align="center">
  <a href="#game-reports"><strong>Game reports</strong></a> ·
  <a href="#what-is-different"><strong>What is different</strong></a> ·
  <a href="#build"><strong>Build</strong></a> ·
  <a href="#credits-and-licence"><strong>Credits and licence</strong></a>
</p>

The Lumen Emu core requires a Vulkan 1.3 device, and its tested phones use Snapdragon/Adreno GPUs
or, experimentally, Mali through PanVK. PS4 Mid-range runs PS4 software on phones whose GPU only
offers **Vulkan 1.1**, starting with the **PowerVR BXM-8-256** in the MediaTek Dimensity 7020.

It is built on the open emulator core of [Lumen Emu](https://github.com/gs-soft-it/lumen-emu)
(GPL-2.0) and adds a Vulkan 1.1 rendering tier, PowerVR driver workarounds and its own Android
host app. It is an independent project, not affiliated with or endorsed by GS-Soft or the
projects listed under [credits](#credits-and-licence).

> **Status: early development.** On the target phone a PS4 homebrew boots to its menu and
> Rayman Legends plays at 35-60 fps with the render height set to 480 lines. Expect crashes,
> missing features and low speed.

## Game reports

Every title tested on a mid-range phone, with screenshots. Details for each game are in
[reports/](reports/README.md).

| Game | Platform | Game version | Title ID | Status | Test device | Build | Date |
| --- | --- | --- | --- | --- | --- | --- | --- |
| [Rayman Legends](reports/CUSA00069/README.md) | PS4 | `01.00` | `CUSA00069` | 🟡 Plays at 480 lines, 35-60 fps | Infinix Note 40 Pro+ (Dimensity 7020, PowerVR BXM-8-256) | host 0.5.0 | 2 Dec 2026 |
| [SUCCI (homebrew benchmark)](reports/SUCC00001/README.md) | PS4 | `1.00` | `SUCC00001` | 🟠 Boots, menu renders | Infinix Note 40 Pro+ (Dimensity 7020, PowerVR BXM-8-256) | host 0.2.0 | 2 Dec 2026 |

<p align="center">
  <img src="reports/SUCC00001/2026-12-02-menu-touch-controls.png" width="720"
       alt="SUCCI menu running on a PowerVR BXM-8-256, with the on-screen controller">
</p>

Status levels: 🟢 **Playable** (can be played through the tested part) · 🟡 **Almost playable**
(in-game, with problems that get in the way) · 🟠 **Boots** (reaches a menu or title screen) ·
🔴 **Does not boot**. Reports describe one device, one build and one game version; results can
change with any of them.

## Target hardware

| | Tested phone |
| --- | --- |
| Phone | Infinix Note 40 Pro+ 5G (X6851B) |
| SoC | MediaTek Dimensity 7020 (MT6855) |
| GPU | PowerVR BXM-8-256, Vulkan 1.1.170, driver 1.473.1398 |
| RAM | 12 GB |
| Android | 15 (API 35) |

The emulator needs an ARM64 phone with Android 13 (API 33) or later and 4 KiB memory pages
(the FEX CPU runtime does not run on 16 KiB-page kernels). Other Vulkan 1.1 GPUs (older Mali,
other PowerVR parts) are the next targets; reports from them are welcome.

## What is different

Compared with the Lumen Emu core it starts from:

- **Vulkan 1.1 tier.** Accepts devices below Vulkan 1.3 and takes the 1.2/1.3 features it still
  uses from extensions. Without dynamic rendering it draws through cached
  `VkRenderPass`/`VkFramebuffer` objects. Without extended dynamic state, that state (including
  vertex strides) is baked into the pipeline key. Shaders target SPIR-V 1.3 on Vulkan 1.1 devices
  and use `OpKill` where demote-to-helper is missing. Null descriptors are replaced by small null
  resources. Descriptor pools rotate when exhausted, and FSR is off on the tier.
- **Format fallbacks.** BC textures are decoded on the GPU when the device cannot sample them, and
  formats without linear filtering are point-sampled.
- **PowerVR workarounds.** Push descriptors off, and driver shader compiles serialised.
- **Own Android host** ([midrange-host/](midrange-host/)): landscape full-screen runtime,
  on-screen controller (D-pad, two sticks with L3/R3, face buttons, shoulders, triggers, Options,
  touchpad),
  folder picker, and an adb launch path for automated testing.
- **Phone builds without the profiler.** Tracy is off on Android: its initial-exec TLS made the
  runtime library fail to load.

## Build

The build runs in WSL (Ubuntu 24.04) with the Android NDK r29. The order and memory notes are in
[tools/midrange-build/README.md](tools/midrange-build/README.md); the APK is built with
`midrange-host/build-apk.sh`. Game reports are captured with
[tools/midrange-reports/capture.ps1](tools/midrange-reports/capture.ps1).

The emulator ships no firmware, keys, system modules or games. Use content you own, prepared
(extracted) from your own console or copies you bought.

## Legal notice

PS4 Mid-range runs only game dumps that you make yourself from games you own, on your own PS4.
It has no store, no download feature and no PlayStation Network sign-in, and it does not
decrypt or bypass the protection of store or subscription (PlayStation Plus) content.

This project does not provide, link to or support downloading games, firmware, keys or system
modules from any source. Downloading or sharing copyrighted games you do not own is illegal in
most countries, and is the sole responsibility of the person who does it. Issues or reports that
ask for, link to or use such content will be closed. The game reports in this repository were
made with the author's own dumps, and they publish only screenshots.

## Credits and licence

PS4 Mid-range is a derivative of [Lumen Emu](https://github.com/gs-soft-it/lumen-emu) by GS-Soft,
which builds on [shadPS4](https://github.com/shadps4-emu/shadPS4),
[shadps4-arm64](https://github.com/zenithblue-oss/shadps4-arm64),
[Kyty](https://github.com/InoriRus/Kyty), [KytyPS5](https://github.com/KytyPS5/KytyPS5) and
[FEX](https://github.com/FEX-Emu/FEX), among others listed in [LICENSES.md](LICENSES.md). Their copyrights, licences and notices still apply: see
[LICENSE](LICENSE), [LICENSES.md](LICENSES.md) and [NOTICE](NOTICE). The original project page
is kept as [UPSTREAM_README.md](UPSTREAM_README.md).

SUCCI is a homebrew benchmark by GS-Soft; only screenshots of it are included here.

PlayStation and PS4 are trademarks of Sony Interactive Entertainment. This project is not
affiliated with or endorsed by Sony. Other product names are trademarks of their respective
owners.

Distributed under the GNU General Public License version 2. Lumen's own code is GPL-2.0-only;
each file keeps the licence in its header, and bundled components keep the terms listed in
[LICENSES.md](LICENSES.md) and [NOTICE](NOTICE).
