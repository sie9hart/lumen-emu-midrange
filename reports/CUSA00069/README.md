# Rayman Legends

| | |
| --- | --- |
| Title ID | `CUSA00069` |
| Game version | `01.00` (app `01.01`) |
| Status | 🟡 Almost playable: plays at 480 lines, heavy levels still below full speed |
| Test device | Infinix Note 40 Pro+ 5G (MediaTek Dimensity 7020, PowerVR BXM-8-256), Android 15 |
| GPU driver | PowerVR B-Series Vulkan Driver 1.473.1398, Vulkan 1.1.170 |
| Build | host app 0.3.2 to 0.5.0 (versionCode 11-18), branch `mid-range-devices` |
| Date | 2 December 2026 |
| Module policy | known-system (the game's own `libc.prx` and `libSceFios2.prx`) |

## Result

- Boots through the publisher and UbiArt logos, the intro artwork and the level selection, and
  enters levels. Audio plays.
- Saving works: progress is kept after finishing the first level.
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

### With render height 480 (host 0.5.0)

Setting `LUMEN_RENDER_HEIGHT=480` draws every render target taller than 480 lines at 480 lines
(the game's 1080p layers become 853x480). The picture stays correct, a little softer.

| Where | 1080p (host 0.4.x) | 480 lines (host 0.5.0) |
| --- | --- | --- |
| Gallery hub | 23-27 fps | 53 fps |
| First jungle level | 15-18 fps | 35-42 fps |
| Castle level | - | 47-60 fps |
| Bonus stage | - | 60 fps |

The game ties its speed to the frame rate, so 60 fps is full speed. Going lower (360 lines) adds
only about 15%: the limit is now the GPU command processor thread (about 80% of a core), not
pixels.

## Problems

- Heavy levels run below full speed (above).
- Online features (invitations, matchmaking, shared data) are not implemented; the game runs
  without them.

## Screenshots

![Castle level at 480 lines, host 0.5.0](2026-12-02-200440-level-480.png)

![Intro artwork, host 0.3.0 (before the status-bar fix: a black band covers the top)](2026-12-02-182617-boot.png)
