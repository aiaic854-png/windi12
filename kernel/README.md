# The Windi kernel

An operating system kernel written from scratch, with its own boot loader. It is being
developed on the branch `windi-kernel`, next to the Windi 12 desktop, which runs on Linux.

It starts on PCs with BIOS or UEFI, manages memory, processes, threads and files itself, has
its own drivers, and runs Windi's existing programs (bash, coreutils, e2fsprogs ...) without
changing them, because it answers the same system calls as Linux.

See `docs/` for the design and for what does and doesn't work yet.

    make                                      # kernel and boot loader
    tools/build-system.sh PATH_TO_WINDI_ROOT  # the live system
    python3 tools/mkiso.py build build/initrd.img "" windi-kernel.iso
