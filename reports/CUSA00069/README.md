# Rayman Legends

| | |
| --- | --- |
| Title ID | `CUSA00069` |
| Game version | `01.00` (app `01.01`) |
| Status | 🟡 Almost playable: reaches levels, too slow to play well |
| Test device | Infinix Note 40 Pro+ 5G (MediaTek Dimensity 7020, PowerVR BXM-8-256), Android 15 |
| GPU driver | PowerVR B-Series Vulkan Driver 1.473.1398, Vulkan 1.1.170 |
| Build | host app 0.3.2 to 0.4.0 (versionCode 11-12), branch `mid-range-devices` |
| Date | 2 December 2026 |
| Module policy | known-system (the game's own `libc.prx` and `libSceFios2.prx`) |

## Result

- Boots through the publisher and UbiArt logos, the intro artwork and the level selection, and
  enters levels. Audio plays.
- Needed `libSceUlt`, a system library the game does not ship. Without it the game asked for two
  4 GiB work areas (an error code read as a size) and crashed. PS4 Mid-range now has its own
  implementation of the pools and mutexes the game uses.

## Performance

Measured with the on-screen counter (frames the game submits per second), debug logging off:

| Where | Frame rate |
| --- | --- |
| Opening logos | 60 fps |
| Level selection | 23-27 fps |
| Inside a level | 15-18 fps |

Memory while loading: about 3.0 GB PSS (2.4 GB peak RSS) for the emulator process.

In a level the two busiest threads (the game's main thread and the GPU command processor) are
no longer saturated, and pinning them to the fast cores did not change the frame rate, so the
limit is probably GPU time per frame or the CPU and GPU waiting on each other. Measuring that is
the next step.

## Problems

- Slow in levels (above).
- Online features (invitations, matchmaking, shared data) are not implemented; the game runs
  without them.

## Screenshots

![Intro artwork, host 0.3.0 (before the status-bar fix: a black band covers the top)](2026-12-02-182617-boot.png)
