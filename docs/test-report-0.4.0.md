# Test report: Windi 12 v0.4.0

31 December 2026. Everything here ran in a container or in a virtual machine. **Nothing was tested on a real computer.**

## How it was tested

| Where | What for |
|---|---|
| The built system in a container, at full speed, 1366 × 768 | The new parts, the shell, the scripts. Clicks and keys were sent to the real desktop, and the size of every window was read back from KWin |
| QEMU, BIOS, started from the ISO | Start to the desktop, and what needs a graphics driver: blur, window pictures, Task View |

The container has no graphics driver, so KWin drew there without blur, shadows and window pictures. The virtual machine had no hardware acceleration and ran 10 to 20 times slower than a PC.

## Bugs found and fixed

| # | What was wrong | Cause | Checked after the fix |
|---|---|---|---|
| 1 | "Pin to taskbar" in Start took the whole taskbar down | It handed KDE the wrong object. Also in 0.3.1 | Calculator pinned from search; the taskbar kept running. A check in `scripts/check.sh` keeps the old call out |
| 2 | An app found with search could be pinned to Start twice | Search and the pinned list write the same app differently | "Unpin from Start" shows for pinned apps |
| 3 | The arrow keys never reached "Search the web" | The line was not part of the list | Reached with the arrow keys, and shown as chosen |
| 4 | Touchpad: the volume jumped by 5 for every tiny movement, and scrolling sideways made it quieter | Every event counted as a full step | Three tiny steps and sideways: no change. One step: 5. Turning around works at once |
| 5 | Taskbar icons moved to the left and back were off the middle | KDE's spaces did not work out their size again | Left and middle, twice in a row |
| 6 | `Win+Down` put a full-size window away at once, and `Win+Left` followed by `Win+Up` did not go to the corner | KDE's own shortcuts | 13 steps, size read back after each |
| 7 | Office files opened in Zip Files | They are zip files inside, and nothing else claimed them | A `.docx` asks to get LibreOffice. The download itself was not tested |
| 8 | Task View and `Alt+Tab` said "Home — Dolphin" | KDE's names. For Task View KWin also used a second copy of the file inside its library | @TASKVIEW@ |
| 9 | Task Manager showed a red error without a graphics driver | Its Overview wants to measure a graphics chip | The page is made and valid; see the limits |
| 10 | The message about updates counted some that could not be installed yet | `apt list` also names updates that are handed out in stages | The new command runs without administrator rights |
| 11 | `windi-run-exe folder/setup.exe` did not find the file | The folder was changed first | Relative paths, spaces, `.exe` and `.MSI`, with a stand-in for Wine |

Found in the new parts while they were made, and fixed before release: with the Snap map open, a click on Maximize only closed the map; two windows that share a border kept a gap of 7 pixels after resizing.

## Tests and results

| Test | Result |
|---|---|
| Snap Layouts with `Win+Z`: arrow keys, numbers, `Esc`, a click next to it | Pass |
| Snap Layouts: mouse on Maximize, and Maximize still works with a click | Pass |
| Snap Layouts: drag to the top, drop, own size comes back when pulled out | Pass |
| Snap Layouts: other windows offered, one after the other in a layout of three; shared border | Pass |
| Snap Layouts with two screens that stand upright: dragged from one to the other, then `Win+Z` | Pass, with two virtual screens |
| Start: details, filters, own actions of an app, pin and unpin, drag to another place, letters, menu of recent items | Pass |
| Start: type and press `Enter` at once, four apps | 4 of 4 right |
| Widgets: `Win+W`, notes kept, photos, gauges, weather | Pass, also the message without internet. The weather ran against a stand-in server with the same answers, because open-meteo.com could not be reached from the test computer |
| Focus time: start, countdown in the taskbar, message at the end | Pass, with a shortened time |
| Accent from the wallpaper, back to blue, light and dark | Pass |
| Welcome: all pages, new wallpapers | Pass |
| Lock with a password, first letter typed at the sleeping screen | Pass |
| First sign-in of a new account on the built system | Pass |
| `scripts/check.sh` | Pass |

@VM@

## Known limits

- **No real hardware.** Wi-Fi, sound, sleep, touchpad, brightness, battery, Bluetooth and printing depend on the PC. Try the USB stick first.
- **Not repeated for this version:** installing on a disk, encryption, installing next to Windows, UEFI with Secure Boot, updates, sleep. Their code did not change since 0.3.1, where they were tested.
- **Weather:** the real service was not reached during the tests. If it doesn't answer, the card says so and tries again.
- **Sleep** in a virtual machine: see the [report for 0.3.1](test-report-0.3.1.md#known-limits).
- The weather in the pictures is an example, not a forecast.
- The text editor keeps its own shade of grey in dark mode.
- **There is no upgrade from 0.3.1.** Install from the ISO.
