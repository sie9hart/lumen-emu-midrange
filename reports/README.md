# Game reports

Every title run on PS4 Mid-range, one folder per title ID. Each folder holds a `README.md` with the
test details and the screenshots taken during the test. Only screenshots are published: no game
files, keys, firmware or system modules.

| Game | Platform | Game version | Title ID | Status | Test device | Build | Date |
| --- | --- | --- | --- | --- | --- | --- | --- |
| [Rayman Legends](CUSA00069/README.md) | PS4 | `01.00` | `CUSA00069` | 🟡 Plays at 480 lines, 35-60 fps | Infinix Note 40 Pro+ (Dimensity 7020, PowerVR BXM-8-256) | host 0.5.0 | 2 Dec 2026 |
| [SUCCI (homebrew benchmark)](SUCC00001/README.md) | PS4 | `1.00` | `SUCC00001` | 🟠 Boots, menu renders | Infinix Note 40 Pro+ (Dimensity 7020, PowerVR BXM-8-256) | host 0.2.0 | 2 Dec 2026 |

## Status levels

- 🟢 **Playable**: the tested part can be played through. Issues may remain.
- 🟡 **Almost playable**: in-game, with problems that get in the way (graphics, speed, crashes).
- 🟠 **Boots**: reaches a menu or title screen.
- 🔴 **Does not boot**: stops before anything is drawn.

## Adding a report

1. Run the game from the host app (or with the adb launch below) with these lines in the
   environment box: `LUMEN_LOG_FILTER=*:Info`, `LUMEN_LOG_SYNC=1`, `LUMEN_LOGCAT_LEVEL=info`.
2. At each moment worth recording, run
   `powershell -File tools/midrange-reports/capture.ps1 -TitleId CUSA00000 -Label title-screen`.
   It saves a screenshot to `reports/<title id>/` and prints the device, GPU, driver, temperature
   and the runtime's SUCCI and error lines for the report. Check each screenshot for
   notifications, the status bar or account names before committing it.
3. Copy `reports/TEMPLATE.md` to `reports/<title id>/README.md`, fill it in, and add a row to the
   tables here and in the main [README](../README.md).

Debug builds of the host app can start a game folder without touching the phone:

```
adb shell am start -S -n io.github.sie9hart.ps4midrange/it.gssoft.lumenemu.spike.HostLauncherActivity \
  --es io.github.sie9hart.ps4midrange.AUTOSTART_FOLDER /sdcard/ps4-midrange/<game folder> \
  --esa io.github.sie9hart.ps4midrange.AUTOSTART_ENV "LUMEN_LOG_FILTER=*:Info,LUMEN_LOG_SYNC=1,LUMEN_LOGCAT_LEVEL=info"
```
