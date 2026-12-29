# How it works

About 21,000 lines of C and assembler, plus 1,400 for the boot loader. No code was copied from
other kernels. Formats and interfaces that others defined are used on purpose, because they
are what makes existing programs and disks work: the system calls of Linux on x86-64, ELF,
ext2 and ext3, GPT, and the interfaces of the hardware.

## Start

    BIOS  → boot/bios/mbr.S (disk, USB stick) or cdboot.S (CD) → stage2.S
    UEFI  → boot/uefi (BOOTX64.EFI)
             both → boot/common/loader.c → arch/entry.S → core/main.c → /usr/sbin/init

The two entry points differ only in how they read sectors, ask for the memory map and set the
screen. `loader.c` finds the file system (ISO 9660 or ext2/ext3), shows the menu if a key is
pressed, loads `/boot/windi.krn` and the start-up archive, builds the first page tables and
fills in `struct boot_info` (`include/bootinfo.h`).

## One lock

Programs run on all processors at the same time. Inside the kernel only one processor is at
work at a time: whoever enters it takes the *kernel lock*. A thread that sleeps gives it up. So
code between two points at which it can sleep is never disturbed, and that rule replaces
hundreds of small locks. The price: programs that do nothing but system calls don't get faster
with more processors. While the lock is held, interrupts are off, except in `kernel_breather()`,
which long loops call.

What must not change *across* a sleep is protected by a mutex or a count of users (inodes,
directories, block bitmaps). Small allocations never sleep; only `GFP_USER` may.

## Memory (`mm/`, `arch/paging.c`)

- `pmm.c`: physical pages in blocks of 2ⁿ (buddy system), small objects on top. Freed memory is
  marked, and a write to it is noticed.
- `vm.c`: areas of a process, pages on first use, copy on write after `fork`, shared mappings.
- `pagecache.c`: one cache for files and disks. Pages are found in a radix tree. Reading in
  order fetches more in advance; changed pages are written after a few seconds or when there are too many.
- When memory runs out, clean cache pages go first. If that's not enough, the program that
  uses the most is ended, never the kernel.
- The kernel's code is read-only, its data can't be executed, and it can't touch or run
  program memory by mistake (SMEP, SMAP, UMIP if the processor has them).

## Processes (`core/`)

- `sched.c`: each thread collects the time it ran, divided by its weight (`nice`). The one
  with the least runs next. Real-time priorities come first. Idle processors take work from busy ones.
- `proc.c`, `exec.c`: `clone` in all its forms, so also threads; ELF with a loader for shared
  libraries; `#!` scripts.
- `signal.c`, `futex.c`, `timers.c`: signals including the state of the vector registers,
  the building block of locks in programs, clocks and timers.
- `syscall.c`: more than 200 system calls.

## Files (`fs/`)

- `vfs.c` knows folders, links, rights and mounts. Below it: `ext2.c` (disks), `tmpfs.c`
  (memory, `/dev`), `procfs.c` (`/proc`), `event.c`, `pipe.c`, and `socket.c` for sockets between
  programs, which can also pass open files on.
- `journal.c` is the journal of ext3. A change like "rename" touches several blocks. They are
  collected, written to the journal together, and only then to their places. After a power cut
  the next start repeats what is complete in the journal and ignores the rest. The contents of
  new files are written before the structure that points to them. A block that was freed isn't used
  again before that is certain. Files deleted while open are on a list on the disk, so their space comes back too.
- If the structure of a file system is damaged, it's only read from then on.

## Devices (`drivers/`)

PCI with MSI-X, MSI or a shared line; if interrupts don't arrive, a watchdog notices and polls.
SATA (AHCI), NVMe, virtio, IDE; USB 3 controllers (xHCI) with hubs, keyboards, mice and sticks; PS/2; serial
line; text on the screen of UEFI or VBE with its own font; `/dev/fb0` and `/dev/input` for
graphical programs. `tty.c` edits lines and knows which program is in the foreground; `pty.c`
is a terminal with a program at the other end instead of a screen. Requests to a disk that fail are repeated; a disk that doesn't answer for
15 seconds is reset.

## When something goes wrong

A fault inside the kernel ends the program that caused it and prints what happened; the rest
goes on. Only if that's impossible does the system stop, with the reason on the screen
(`panic=reboot`: it starts again after five seconds). At the start, a key opens a menu with a safe start (one
processor, simplest drivers) and a recovery shell, which asks for the password.
