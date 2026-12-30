# Windi kernel 0.1 (experimental)

**[Download windi-kernel-0.1.iso](https://github.com/aiaic854-png/windi12/raw/kernel-download/windi-kernel-0.1.iso)** (20 MB)

**An experiment for developers, not a new version of Windi 12.** For daily use, take [Windi 12 v0.3.0](https://github.com/aiaic854-png/windi12/releases/tag/v0.3.0).

This is the first version of Windi's own operating system kernel and boot loader, written from scratch. It doesn't use Linux or GRUB. Windi's existing command line programs run on it unchanged.

## What it does
- Starts on PCs with BIOS or UEFI, from CD, USB stick or disk, with a safe start and a recovery mode
- Own memory management, processes, threads, and support for several processors
- Files that stay on the disk, with a journal that protects them when the power fails
- Drivers for SATA, NVMe, USB, IDE and virtio disks, keyboard, mouse and screen
- An installer and sign-in with a password

## What it doesn't do yet
- No desktop: text and commands only
- No network, Wi-Fi, sound, Bluetooth or graphics acceleration
- US keyboard layout only, and Secure Boot has to be off

**It has only been tested in virtual machines, never on a real computer.** Don't install it on a computer with files you need: `windi-install` erases the whole disk you choose.

## Try it
Start the ISO in VirtualBox or QEMU (64-bit, 1 GB of memory):

    qemu-system-x86_64 -m 1024 -smp 2 -cdrom windi-kernel-0.1.iso

[What works and what doesn't](https://github.com/aiaic854-png/windi12/blob/windi-kernel/kernel/docs/STATUS.md) · [How it works](https://github.com/aiaic854-png/windi12/blob/windi-kernel/kernel/docs/DESIGN.md) · [Source code](https://github.com/aiaic854-png/windi12/tree/windi-kernel/kernel)

The programs on the ISO (bash, coreutils, e2fsprogs and others) are unmodified packages from Ubuntu 26.04.

![Installing, and signed in after starting from the disk](windi-kernel-screens.png)
