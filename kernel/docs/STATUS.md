# What works, and what doesn't

Version 0.1. It's an experimental system for developers: text only, no network. Everything
here was tested in QEMU, on emulated Intel-like processors and on a real AMD processor of a
build server (KVM), but **nothing on a real computer** with real disks, screens and
keyboards. Don't install it on a computer with files you need.

## Works, with a test

| | How it's tested |
|---|---|
| Start with BIOS and UEFI, from CD, USB stick and disk | `cd-bios` `cd-uefi` `stick-bios` `stick-uefi` `install-*` |
| Memory, processes, threads, signals, timers, pipes, sockets, terminals, files, locks: 35 groups of checks, which give the same results on Linux | `tests/basic.c`, part of nearly every test |
| Windi's own programs do their work: shell, tar, awk, find, ps, top, nano, disk tools, user accounts ... | `programs` |
| SATA, NVMe, virtio, IDE and USB disks | `sata` `nvme-1k` `virtio-ext2` `ide` `ide-safe` `usb`, each followed by `e2fsck` on another system |
| A plain old processor with 256 MB of memory, 8 processors with 6 GB, disks with sectors of 4 KB | `old-processor` `large` `sectors-4k` |
| Heavy load, meaningless system calls from an ordinary user, no memory left | `hard-4cpu` `hard-2cpu` |
| Damaged file systems and damaged program files | `damage` |
| Installing, starting from the disk, sign-in with a password, rights, restarting, switching off | `install-bios` `install-uefi` `by-hand` |
| Power cuts while files are written: no damage, nothing lost that was reported as safe | `power-sata` `power-nvme-1k` (`tools/powercut.py`) |

Tried by hand: keyboard and mouse on PS/2 and USB, also behind a hub; plugging in and pulling
out a USB stick; the start menu with safe start and recovery; a fault inside the kernel.

## Doesn't work yet

- **No network**: no cable, no Wi-Fi, no TCP/IP. Sockets work only between programs of the
  same computer.
- **No desktop**: the picture is a plain framebuffer, without help from the graphics card.
  Windi's Plasma desktop doesn't run on this kernel.
- No sound, Bluetooth, printers, cameras; no sleep mode, no battery display.
- No `inotify`, no `sysfs`, no swap, no extended attributes, no containers.
- ext4 can only be read. FAT, NTFS and exFAT can't be read at all.
- Keyboard layout: US English only.
- No Secure Boot (it has to be off), no computers without x86-64, at most 32 processors.
- The kernel lock limits programs that mostly do system calls to the speed of one processor.

## Open questions

- Once, before version 0.1 was finished, the load test with 4 processors didn't end within
  110 seconds, while another machine was running at the same time. It never happened again
  in more than 20 repetitions. A possible cause was removed afterwards (small allocations could
  sleep in the middle of a list), but there is no proof that this was it. If it comes back: an NMI
  (`nmi` in the QEMU monitor) prints what every processor and every thread is doing.

## Next steps, in this order

1. Try it on real computers and collect what fails.
2. Network: drivers for common cards, TCP/IP.
3. `sysfs` and `inotify`, which larger programs expect.
4. Graphics: a program that draws windows on `/dev/fb0` or a small DRM driver, then Qt.
