<p align="center"><img src="assets/logo.svg" width="110" alt="Windi logo"></p>
<h1 align="center">Windi 12</h1>
<p align="center">A free, open-source desktop system that feels familiar if you come from Windows.<br>No ads, no account, no tracking.</p>

![Windi desktop](docs/images/desktop.png)

| Version | For whom | Download |
|---|---|---|
| **Windi 12 v0.4.1** | Everybody: the complete desktop | **[Download](https://github.com/aiaic854-png/windi12/releases/latest)** (1.31 GB) |
| **Windi kernel 0.1** (new, experimental) | Developers and the curious: Windi's own kernel and boot loader, text only | **[Download](https://github.com/aiaic854-png/windi12/raw/kernel-download/windi-kernel-0.1.iso)** (20 MB) |

> **Early version (0.4).** It has been installed and tested in virtual machines, not yet on a real computer. Try it from a USB stick first, and back up your files before you install.

| Snap Layouts | Search in Start | Dark mode and Widgets |
|---|---|---|
| ![Snap Layouts](docs/images/snap.png) | ![Search in the Start menu](docs/images/search.png) | ![Dark mode with Widgets](docs/images/dark.png) |

## All versions

Every version can still be downloaded. For normal use, take the newest.

| Version | Released | What it brought | ISO size |
|---|---|---|---|
| 6: **[v0.4.1](https://github.com/aiaic854-png/windi12/releases/tag/v0.4.1)** | newest | Repairs: 21 bugs fixed, and a check of small, large and enlarged screens | 1.31 GB |
| 5: [v0.4.0](https://github.com/aiaic854-png/windi12/releases/tag/v0.4.0) | 31 December 2026 | Snap Layouts, Widgets, a better Start menu, focus time | 1.31 GB |
| 4: [v0.3.1](https://github.com/aiaic854-png/windi12/releases/tag/v0.3.1) | 31 December 2026 | Reliability: tested app by app, with 19 bugs fixed | 1.31 GB |
| 3: [v0.3.0](https://github.com/aiaic854-png/windi12/releases/tag/v0.3.0) | 29 December 2026 | Own icons, silk wallpapers, round windows, new lock screen, Wi-Fi in two clicks | 1.31 GB |
| 2: [v0.2.0](https://github.com/aiaic854-png/windi12/releases/tag/v0.2.0) | 29 December 2026 | Quick Settings, floating taskbar, the Welcome app, new sign-in screen | 1.47 GB |
| 1: [v0.1.0](https://github.com/aiaic854-png/windi12/releases/tag/v0.1.0) | 27 December 2026 | The first test version | 1.75 GB |

## What you get

- Floating taskbar, round windows, own icons, six wallpapers in light and dark, and an accent colour that can follow the wallpaper
- A Start menu that finds apps, files and settings, and shows what you can do with them
- Snap Layouts (`Win+Z`, or drag a window to the top): give every window its place
- Widgets (`Win+W`): weather, photos, notes and how busy the PC is. The weather only starts once you look for a city
- Quick Settings (`Win+A`): pick a Wi-Fi network, connect headphones, choose a speaker, volume, brightness, dark mode, night light
- Click the clock for a calendar, your notifications and a focus timer
- A Welcome app that sets up your look and installs popular apps (Chrome, Spotify, Discord, Steam and more) with one click each
- Plain app names: Files, Photos, Calculator, Task Manager, App Store
- The shortcuts you know: `Win`, `Win+E`, `Win+I`, `Win+R`, `Win+V`, `Win+Shift+S`, `Win+Tab`, `Win+arrows`
- Open a Word, Excel or PowerPoint file and Windi offers to get LibreOffice
- Double-click an `.exe` and Windi offers to set up Wine, which runs many Windows programs
- Security updates from Ubuntu 26.04 LTS, installed by themselves
- Starts on UEFI computers with Secure Boot on
- Light: a 1.3 GB download, and 3.3 GB on disk with everything above

## What it can't do

Windi is Linux underneath, so be ready for this:

- **Some Windows programs won't run.** Examples: games with kernel anti-cheat, recent Adobe apps, the Microsoft 365 desktop apps. LibreOffice, OnlyOffice and Office on the web are the usual replacements.
- **Hardware needs a Linux driver.** Most PCs have one. Some fingerprint readers and very new laptops don't.

## Try it

1. Download the `.iso` file of Windi 12 from the table above, or build it (below).
2. Write it to a USB stick of 4 GB or more with [balenaEtcher](https://etcher.balena.io) or [Ventoy](https://www.ventoy.net). This erases the stick.
3. Restart the computer, open the boot menu (often F12, F9 or Esc) and choose the stick.
4. Look around. Nothing on the computer changes unless you open **Install Windi**.

## Windi's own kernel (experimental)

Windi 12 runs on Linux. Next to it, an operating system kernel and a boot loader are being written from scratch for Windi. Version 0.1 starts on its own, runs Windi's command line programs, and can be installed on a disk. There is no desktop and no network on it yet, and it has only been tested in virtual machines.

- Try it in VirtualBox or QEMU. Its installer erases the whole disk you choose, so don't use it on a computer with files you need.
- [What works and what doesn't](https://github.com/aiaic854-png/windi12/blob/windi-kernel/kernel/docs/STATUS.md) · [Source code](https://github.com/aiaic854-png/windi12/tree/windi-kernel/kernel)

## Build it

You need Ubuntu 24.04 or newer, about 15 GB of free disk space and an internet connection.

```bash
sudo apt install mmdebstrap squashfs-tools xorriso grub-common grub-pc-bin grub-efi-amd64-bin mtools dosfstools librsvg2-bin ubuntu-keyring webp curl gpg python3 python3-numpy python3-pil
```

```bash
sudo ./build.sh
```

The ISO appears in `out/`. On another system, let GitHub build it: when a new `OS_BUILD` in `config/windi.conf` reaches the `main` branch, GitHub builds the ISO and puts it under Releases.

## How it is made

Windi was made with **Claude**, the AI from Anthropic, on top of Ubuntu and KDE Plasma.

| Part | What it is |
|---|---|
| Base | Ubuntu 26.04 LTS packages, without snap |
| Desktop | KDE Plasma 6 |
| Start menu, Quick Settings, clock, Widgets, Snap Layouts, window frames, sign-in and lock screens, Welcome, icons, wallpapers | Windi, in this repository |
| Symbols on the icons | [Phosphor Icons](https://phosphoricons.com) (MIT). Anything we don't draw comes from KDE's Breeze icons |
| Font | [Inter](https://rsms.me/inter/) |
| Weather | [open-meteo.com](https://open-meteo.com) (CC BY 4.0) |
| Installer | [Calamares](https://calamares.io) |
| Browser | Firefox from Mozilla. It says "managed by your organization" because Windi turns off its usage reports and sponsored tiles |

Settings only shows the pages most people need. The hidden ones are listed at the end of `/etc/xdg/kdeglobals`; delete a line there to get a page back.

Want to help? Read [CONTRIBUTING.md](CONTRIBUTING.md). What comes next is in [docs/ROADMAP.md](docs/ROADMAP.md).

## Licence

Code: [GPL-3.0-or-later](LICENSE). Logo and wallpapers: [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/). The programs on the ISO keep their own licences.

Windi is an independent project. It is not approved or supported by Microsoft, Canonical, KDE or Anthropic. Windows is a trademark of Microsoft; Ubuntu is a trademark of Canonical.
