# Windi 12

A free, open-source desktop system that feels familiar if you come from Windows. No ads, no account, no tracking.

![Windi 12 desktop](screenshot.png)

| Version | For whom | Download |
|---|---|---|
| **Windi 12 v0.3.0** | Everybody: the complete desktop | **[Download](https://github.com/aiaic854-png/windi12/releases/latest)** (1.31 GB) |
| **Windi kernel 0.1** (new, experimental) | Developers and the curious: Windi's own kernel and boot loader, text only | **[Download](https://github.com/aiaic854-png/windi12/raw/kernel-download/windi-kernel-0.1.iso)** (20 MB) |

> Early version. It has been installed and tested in virtual machines, not yet on a real computer. Try it from a USB stick first, and back up your files before you install.

## Try it

1. Download the `.iso` file of Windi 12 from the link above.
2. Write it to a USB stick of 4 GB or more with [balenaEtcher](https://etcher.balena.io) or [Ventoy](https://www.ventoy.net). This erases the stick.
3. Restart the computer, open the boot menu (often F12, F9 or Esc) and choose the stick.
4. Look around. Nothing on the computer changes unless you open **Install Windi**.

## New: Windi's own kernel

Windi 12 runs on Linux. Next to it, an operating system kernel and a boot loader are being written from scratch for Windi. Version 0.1 starts on its own, runs Windi's command line programs, and can be installed on a disk. There is no desktop and no network on it yet, and it has only been tested in virtual machines.

- Try it in VirtualBox or QEMU. Its installer erases the whole disk you choose, so don't use it on a computer with files you need.
- [What works and what doesn't](https://github.com/aiaic854-png/windi12/blob/windi-kernel/kernel/docs/STATUS.md) · [Source code](https://github.com/aiaic854-png/windi12/tree/windi-kernel/kernel)

## Source code

Everything is in `windi12-source.tar.gz`. When a new one is uploaded, GitHub builds the ISO and puts it under Releases. The version number is `OS_BUILD` in `config/windi.conf`.

Windi is built from Ubuntu 26.04 LTS packages and KDE Plasma. The symbols on its icons come from [Phosphor Icons](https://phosphoricons.com) (MIT). It is an independent project, not made, approved or supported by Microsoft, Canonical or KDE.
