# Test report: Windi 12 v0.4.1

1 January 2027. Everything here ran in a container or in a virtual machine. **Nothing was tested on a real computer.**

## How it was tested

| Where | What for |
|---|---|
| The built system in a container, at full speed, 1366 × 768 | The shell, file types, Welcome, wallpapers. Clicks and keys were sent to the real desktop |
| The same at 1920 × 1080 with 150 % scaling, in Spanish | What a laptop with an enlarged screen shows. Not tested before |
| The sign-in screen alone, at 3840 × 2160, 1440 × 2560, 1366 × 768 and 1024 × 768 | Its size, and several accounts |
| QEMU, UEFI with Secure Boot, started from the ISO | Start, a real network card, installing |

## Bugs found and fixed

| # | What was wrong | Cause | Checked after the fix |
|---|---|---|---|
| 1 | Start: a filter chosen after typing changed nothing | Plasma does not search twice for the same words | All four filters with "text"; with `Enter` right after the filter, the right program opened 4 of 4 times |
| 2 | Internet shortcuts from Windows (`.url`) opened as text | Nothing claimed them | Opens the browser with the full address. One that points to a program is refused |
| 3 | `.docm`, `.xlsm`, `.xlsb` and `.pptm` opened nothing, templates and `.ppsx` opened in Zip Files | Only the ten plain formats were listed | 30 endings asked one by one: all go to the LibreOffice helper |
| 4 | Sign-in screen tiny at 4K | It stopped growing at 1350 lines | Same proportions at 3840 × 2160 as at 1920 × 1080; 1024 × 768 unchanged |
| 5 | The pop-up of the clock covered the taskbar at 150 % with several notifications | A fixed height of 700 pixels | Six notifications: ends above the taskbar |
| 6 | Quick Settings said "Connected" on PCs without Wi-Fi, also without a cable | KDE's text for "no network" is the word "Disconnected", and any text counted as connected | In the virtual machine: "Connected" with a cable, "Not connected" after it was pulled out, and back again |
| 7 | The labels at the bottom of Start appeared in the middle of the menu | The layer for pop-ups was half a window too far to the left | Three labels, each above its button |
| 8 | All apps, recent files, filters and the power button in Start could not be reached without a mouse | They never took the focus | Reached with `Tab` and the arrow keys |
| 9 | Long app names were cut off in Start | One line only | Two lines, looked at in Spanish |
| 10 | "12:47 PM" ran over the edge of an upright taskbar | Fixed size | Two lines, inside the taskbar |
| 11 | The scroll bar covered half of the button that removes a notification | The cards were as wide as the list | The list of notifications, and a list of 14 lines in Quick Settings |
| 12 | "1 De Enero De 2027" | Capitals for every word | "1 de enero de 2027", "Febrero 2027" |
| 13 | Weather: "Is this PC online?" when the service refuses because too many people ask | Every failure counted as no internet | With a stand-in server that answers like the real one did that day |
| 14 | Weather: the city was forgotten when the service did not answer the first time | It was only kept after the first answer | City chosen while the stand-in server refused, taskbar restarted: still there |
| 15 | Welcome said "On the left" for icons in the middle, at the first sign-in | It asked before the taskbar was ready, and only once | Asks again when the page opens. Right at the first sign-in after a real installation, where Welcome was there before the taskbar |
| 16 | A Windi wallpaper appeared in its dark version on a light desktop | Plasma misses the change between light and dark while a picture of your own is shown | Four orders of light, dark, own picture and Windi wallpaper: 4 of 4 right |
| 17 | The small pictures in Welcome were empty with a wallpaper of your own | No stand-in | Shows Silk |
| 18 | Older `.AppImage` programs don't start | `libfuse2` was missing | The library is there. Files asks before it starts one; no older AppImage was tried |
| 19 | `.aiff` and `.pls` opened nothing | Not listed | Media Player is offered |
| 20 | With several accounts, the sign-in screen needed a mouse | No keys for it | Arrow keys, three accounts |
| 21 | The installer set up "Spanish (United States)" for people who chose Spain twice | It starts at New York, makes a valid language of that, and keeps it as if the user had chosen it | In the installer of the final ISO: "español de España (España)" |

`scripts/check.sh` now also finds typing mistakes in QML files. One was made on the way, and took the clock away.

## Tests and results

| Test | Result |
|---|---|
| Start: type and press `Enter` at once, without and with a filter | 11 of 11 right |
| Start with the keyboard only: All apps, pins, recent files, filters, the buttons at the bottom | Pass |
| Start: drag a pinned app to another place | Pass |
| Taskbar at the bottom, on the left and at the top, with every pop-up | Pass |
| Windows: `Win+Left`, `Win+Up`, `Win+Right`, `Win+Down` in a row; Snap Layouts at 150 % | Pass |
| About 110 file types: which program opens them | Pass, except types Windi has no program for, like `.torrent` and `.mid` |
| Widgets: weather, notes, photos, gauges, the next days | Pass. The city search of open-meteo.com was asked for real; the forecast had reached its limit for that day, so it came from a stand-in server with the same answers |
| Notifications with long text, links and special letters; remove one | Pass |
| Focus time with Do not disturb; dark mode | Pass |
| Lock after 15 minutes, wrong and right password | Pass |
| The 12 one-click apps in Welcome | All still in the store. None was installed this time |
| Start from the ISO on UEFI with Secure Boot | Pass: Secure Boot on, no failed system services. The picture shown while the desktop loads ran past its time limit, as in 0.4.0 |
| Install on an empty disk in Spanish (UEFI with Secure Boot), start from the disk, sign in | Pass: no errors in the installer's log, no failed system services. Done with the build before the final one |
| Sign out with Welcome open | Pass, 12 seconds in a machine that is 10 to 20 times slower than a PC |

## Final ISO

`windi-12-0.4.1-amd64.iso`, 1,309,595,648 bytes, built from commit `906db20`. Later commits change documents and the GitHub build only.

SHA-256: `063eb57e4a113a6d37a022e7b4cbf0ef22d6322f40cbd0c8ac2748525a8aeda8`

| Check | Result |
|---|---|
| Checksums of all 627 files in the ISO | Pass |
| Windi's own files in the ISO are the same as in the source | Pass. `kdeglobals` differs on purpose: the build adds to it |
| Starts on BIOS to the desktop and the installer | Pass, no failed system services |
| Starts on UEFI with Secure Boot to the desktop | Pass, with the build before it. Its source differs only in one line for the USB stick, which the BIOS test above ran |

A build made by GitHub from the same source has another checksum, because the build date and the newest Ubuntu packages are part of it.

## Known limits

- **No real hardware.** Wi-Fi, sound, sleep, touchpad, brightness, battery, Bluetooth and printing depend on the PC. Try the USB stick first.
- **Not repeated for this version:** encryption, installing next to Windows, updates, sleep, and getting apps from the store. Their code did not change.
- **Other languages:** the installer, KDE's programs and the app names are translated. Windi's own texts (Start, Quick Settings, Widgets, Welcome) and Firefox are in English, and the folders in the home folder have English names.
- **Changing the wallpaper in Settings** instead of Welcome can still show the wrong version after a picture of your own. Changing between light and dark once puts it right.
- **Files** with the ending `.torrent`, `.mid` or `.lnk` have no program. E-books (`.epub`) open in Zip Files. The App Store has programs for most of them.
- The desktop needed up to four minutes to start in the virtual machines without hardware acceleration.
- **There is no upgrade from 0.4.0.** Install from the ISO.
