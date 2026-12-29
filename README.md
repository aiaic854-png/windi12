# Windi 12

A free, open-source desktop system that feels familiar if you come from Windows. No ads, no account, no tracking.

![Windi 12 desktop](screenshot.png)

**[Download the newest version](https://github.com/aiaic854-png/windi12/releases/latest)**

> Early version. It has been installed and tested in virtual machines, not yet on a real computer. Try it from a USB stick first, and back up your files before you install.

## Try it

1. Download the `.iso` file from the link above.
2. Write it to a USB stick of 4 GB or more with [balenaEtcher](https://etcher.balena.io) or [Ventoy](https://www.ventoy.net). This erases the stick.
3. Restart the computer, open the boot menu (often F12, F9 or Esc) and choose the stick.
4. Look around. Nothing on the computer changes unless you open **Install Windi**.

## Windi's own kernel (experimental)

Windi 12 runs on Linux. Next to it, the folder [`kernel`](kernel) holds an operating system kernel and a boot loader written from scratch for Windi. They start on their own, run Windi's existing command line programs and can be installed on a disk, but there is no desktop and no network on them yet. See [what works and what doesn't](kernel/docs/STATUS.md).

## Source code

Everything is in `windi12-source.tar.gz`. When a new one is uploaded, GitHub builds the ISO and puts it under Releases. The version number is `OS_BUILD` in `config/windi.conf`.

Windi is built from Ubuntu 26.04 LTS packages and KDE Plasma. The symbols on its icons come from [Phosphor Icons](https://phosphoricons.com) (MIT). It is an independent project, not made, approved or supported by Microsoft, Canonical or KDE.
