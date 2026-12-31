# Test report: Windi 12 v0.3.1

31 December 2026. Everything here ran in virtual machines or in a container. **Nothing was tested on a real computer.**

## How it was tested

| Where | What for |
|---|---|
| QEMU, UEFI with Secure Boot on | Start, install, first sign-in, updates, Wi-Fi, USB stick, restart |
| QEMU, BIOS | Start, "Safe graphics", "Check this USB stick", sleep |
| The same system in a container, at full speed | Every app, every Settings page, the shell, at 1366 × 768 and 1024 × 768 |

The virtual machines had no hardware acceleration, so they ran 10 to 20 times slower than a PC. The container used Windi's own files, with clicks and keys sent to the real desktop.

## Bugs found and fixed

| # | What was wrong | Cause | Checked after the fix |
|---|---|---|---|
| 1 | Closing Welcome closed every program opened from it, also installers at work | They were started as part of the window | Closed Welcome during a Wine set-up and during an installation: both went on |
| 2 | `Enter` never started a web search in the Start menu | Plasma never says a search has finished once a space was typed | Opens the browser, also after a search with two words |
| 3 | Fast typing and `Enter` opened the wrong app or nothing | Results of older letters were used | With a slow search service, the last letter typed 285 to 330 ms after the first ones: 46 of 46 right (34 of 46 with the first repair), and 16 of 16 with `Enter` at any moment. With a search that takes 6 seconds, `Enter` waits for it instead of opening the browser. Closing the menu cancels the wait |
| 4 | The Settings button in Start did nothing when Settings was already open | Same cause as 1 | Brings the window back |
| 5 | About 600 icons showed an unrelated picture | KDE shortens unknown names before asking the next theme | Names compared by script, and looked at in several apps |
| 6 | All folder colours in Files looked the same | They were never drawn | 11 colours |
| 7 | The accent colour was lost when light changed to dark | It was never saved | Survives light, dark and automatic |
| 8 | Welcome always showed blue as the accent, and "Show this window at sign-in" worked once | The state was never read, or was overwritten | Shows the colour in use; the window appears at every sign-in while ticked, and not when unticked. Also with a settings folder in another place |
| 9 | Bluetooth file transfer stopped as soon as it started | Its address book part needs a GNOME service | The service stays up. No transfer: there was no Bluetooth device |
| 10 | The Hotspot switch never worked | `dnsmasq` was missing | Hotspot on, code and password shown |
| 11 | The App Store was not told about updates; an error after every `apt` command | The pattern that leaves out `gdb` also left out `gdbus` | No error |
| 12 | Spell Check, Printers and Firewall pages in Settings: no dictionary, a constant warning, a needless password | Missing packages and a strict rule | All three open cleanly; a typo is underlined |
| 13 | Videos showed a black grid or nothing without a graphics driver | Mesa and mpv's best scaling, on a cold cache | 12 of 12 first plays fine; 2 of 4 failed before |
| 14 | Boot menu at 640 × 480 on BIOS PCs, texts overlapping, "Safe graphics" stuck at that size | GRUB's "auto" | 1024 × 768, full desktop |
| 15 | "Check this USB stick" never told the result | It waited for a service that never ends. After that was fixed, the message opened behind Welcome | Welcome shows it at the top, for a good and for a damaged copy |
| 16 | Lock screen lost letters after a wrong password, and the first letter when asleep | The box was switched off for 2.5 seconds | Unlocks at three typing speeds |
| 17 | Sign-in screen said "Type your password" after a wrong one | SDDM reports one failure twice | Says "The password is incorrect. Try again." |
| 18 | Ubuntu's empty Firefox package could be offered as an update | No rule against it | Not offered any more |
| 19 | With the taskbar on the left, Start opened in the middle | Fixed position | Opens at the left |

Small improvements: window titles and icons use Windi's app names ("Home — Files"), password windows say what they are for, Files opens in the home folder, arrow up returns to the search box.

## Tests and results

| Test | Result |
|---|---|
| Start from USB: UEFI with Secure Boot, BIOS, Safe graphics | Pass, no failed services |
| Install on an empty disk, restart, sign in | Pass |
| Power cut (hard reset), then start | Pass, no failed services |
| Shut down | Pass |
| System updates in the App Store, automatic security updates (dry run), boot loader update | Pass |
| Apps: Files, Firefox, App Store, Settings, Text Editor, Calculator, Screenshot, Photos, Media Player, Terminal, Task Manager, Phone Link, Zip Files, Emoji, Welcome | All open, work and close |
| All 39 pages in Settings | All open and show their contents |
| Files: new folder, copy, delete, undo, rename window, compress, extract, USB stick recognised | Pass |
| Windows: snap, full size, put away, `Alt+Tab`, Task View, show desktop | Pass |
| Start: search, pin and unpin, all apps, power menu, profile picture | Pass |
| Quick Settings: Wi-Fi (wrong and right password), hotspot, sound, dark mode, night light, do not disturb, media | Pass, with simulated Wi-Fi cards |
| Clock, calendar, notifications, clipboard history | Pass |
| One-click apps: GIMP installed; all 12 exist in the store | Pass |
| Windows programs: Wine set up, an `.exe` started with a double-click | Pass |
| Lock with `Win+L` and after 15 minutes, wrong and right password | Pass |

## Final ISO

`windi-12-0.3.1-amd64.iso`, 1,308,311,552 bytes, built from commit `4bcddc4`. Later commits only change documents and pictures.

SHA-256: `f1a2a150b243a79056156afe1aa2a7edc20fe9710c68bc3ebe657cefc752a175`

Done with this ISO:

| Check | Result |
|---|---|
| Checksum of the ISO, and of all 627 files in it | Pass |
| Every Windi file in the ISO is the same as in the source | Pass. `kdeglobals` differs on purpose: the build adds to it |
| Starts on BIOS to the desktop | Pass, no failed system services, no crashes |
| Starts on UEFI with Secure Boot to the desktop | Pass, Secure Boot on, no failed system services |
| "Check this USB stick" on the good ISO | "No errors found" at the top of Welcome |
| Start search with fast typing and `Enter`, first search after the start | Opens the right app on both machines: Terminal, Text Editor |

Done with the build before it. Its source differs only in the Start search and in one tick box in Welcome:

| Check | Result |
|---|---|
| "Check this USB stick" with one damaged byte | "This USB stick has errors", and it names the right file in its log |
| Files, Start, Task View, Settings, Quick Settings, dark mode, lock screen | Pass |
| Sleep and wake on BIOS | First time: pass, with picture and network. See "Known limits" for the second time |

The encrypted installation was done with an even earlier build of 0.3.1. Its source differs only in Welcome, the stick check and the Start search:
wrong and right disk password, wrong and right sign-in password, the desktop, the Mouse page in Settings and shutting down all passed.

A build made by GitHub from the same source has another checksum, because the build date and the newest Ubuntu packages are part of it.

## Known limits

- **No real hardware.** Wi-Fi, sound, sleep, touchpad, brightness, battery, Bluetooth and printing depend on the PC. Try the USB stick first.
- **Sleep:** on a virtual BIOS machine the first sleep worked. The second one in a row woke up at once, and with the system running from a USB stick it then hung while the kernel restarted the USB controller. Without USB hardware it carried on normally. With UEFI the virtual firmware itself hung. Windi changes no wake-up settings, but only a real PC can show whether this happens there: save your work before you let it sleep the first times.
- **Task View** still labels windows with KDE's names, like "KCalc" and "Home — Dolphin". Title bars and the taskbar use Windi's names.
- **Task Manager** crashed once at start in the slow virtual machine, inside Qt. It did not happen again in 5 more starts there and 22 counted starts at full speed, so the cause is unknown.
- **On very slow machines** the Overview page of Task Manager may never finish loading, and the shut-down question may not appear. Letters typed before the Start menu has drawn itself for the first time are lost. Two helpers ran past their time limits in the virtual machines: the picture shown while the desktop loads (40 seconds) and the file search in Start (5 seconds). The desktop and the app search worked without them, and at full speed the file search started normally.
- **Installing next to Windows** was not repeated for this version. Its code did not change.
- **NVIDIA driver helper:** not tested, there was no such card.
- **Office files** (`.docx`, `.odt`) open in Zip Files until LibreOffice is installed from Welcome.
- **There is no upgrade from 0.3.0.** Install from the ISO.
