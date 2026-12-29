# The Windi kernel

An operating system kernel written from scratch, with its own boot loader. It is being
developed on the branch `windi-kernel`, next to the Windi 12 desktop, which runs on Linux.

It starts on PCs with BIOS or UEFI, manages memory, processes, threads and files itself, has
its own drivers, and runs Windi's existing programs (bash, coreutils, e2fsprogs, sign-in ...)
without changing them, because it answers the same system calls as Linux.

It's experimental: text only, no network, tested only in QEMU. Read
[what works and what doesn't](docs/STATUS.md) before you try it.

- [What the project was before, and what is real in it](docs/ANALYSIS.md)
- [How the kernel works](docs/DESIGN.md)

## Try it

    qemu-system-x86_64 -m 1024 -smp 2 -cdrom windi-kernel.iso

Or write the ISO to a USB stick with balenaEtcher. Secure Boot has to be off. It runs from
memory; `windi-install` puts it on a disk and erases that disk.

## Build it

On Ubuntu 24.04 or newer:

    sudo apt install gcc make clang lld xorriso mtools python3 e2fsprogs qemu-system-x86 ovmf squashfs-tools

The programs come from a finished Windi 12. The published ISO is enough:

    tools/get-windi.sh windi-12-0.3.0-amd64.iso ~/windi-root    # without the desktop, about 1.5 GB
    tools/build-system.sh ~/windi-root                          # kernel, boot loader, live system
    python3 tools/mkiso.py build build/initrd.img "" windi-kernel.iso

`make` alone builds the kernel and the boot loader.

## Test it

    python3 tools/test.py                 # everything, about 6 minutes
    python3 tools/test.py --list
    python3 tools/test.py sata hard-4cpu  # some of it

Options on the start line that help while looking for a fault: `console=ttyS0` (messages and a
shell on the serial line), `debug`, `nosmp`, `nomsi`, `safe`, `recovery`, `panic=off`,
`run=/path` (run one script, then switch off).

## Where things are

    boot/     boot loader for BIOS and UEFI
    arch/     what depends on the processor: entry, traps, paging, interrupts, clocks
    mm/       memory          core/   processes, signals, system calls
    fs/       file systems    drivers/   devices
    user/     init, installer, settings, list of the programs taken from Windi
    tests/    run inside the system      tools/   build, start and test it
