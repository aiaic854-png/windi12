# What Windi 12 was before this kernel

This is the result of going through version 0.3.0: `windi12-source.tar.gz`, the published ISO
and the installed system.

## Is it a real operating system?

Yes, nothing in it is a drawing of a desktop. It starts on its own from a USB stick, installs
itself on a disk, and real programs run in it. But the part that makes a computer work was not
written by the project:

| Part | In Windi 0.3.0 | Whose work |
|---|---|---|
| Boot loader | GRUB 2 (with Shim for Secure Boot) | GNU, Red Hat |
| Kernel, drivers, file systems | Linux 7.0 as Ubuntu builds it | Linux |
| System services | systemd, NetworkManager, PipeWire ... | their projects |
| Programs | about 1300 packages from Ubuntu 26.04 | Ubuntu, Debian |
| Desktop | KDE Plasma, with Windi's own Start menu, taskbar, Quick Settings, window frames, icons, wallpapers, lock screen | KDE and Windi |
| Installer, live system, build scripts | own scripts around Ubuntu's tools | Windi |

So it is a *distribution*, in the same sense as Ubuntu or Fedora.

## What is simulated or broken?

- Nothing is simulated. Every switch in Quick Settings and every page in Settings changes the
  real thing.
- Not proven: it was tested in virtual machines, never on a real computer. Wi-Fi, sound, sleep
  and touchpads can't be checked there.
- Not there: updates for Windi's own parts (Ubuntu's parts are updated), languages other than
  English in Windi's own texts, a move-from-Windows helper. See `docs/ROADMAP.md` in the
  source archive.

## What this means for "an own operating system"

The boot loader and the kernel had to be written, and that is what this folder is. They could
not simply be put under the desktop: Plasma needs graphics drivers, sockets, D-Bus and several
hundred more functions of the kernel. That's why there are two lines of work:

- `main`: Windi 12, the desktop for daily use, on Linux.
- `windi-kernel`: the own kernel. It takes over the existing programs of Windi (shell, tools,
  file system tools, sign-in) unchanged, and can grow until the desktop runs on it.

Nothing of the existing project was removed or replaced.

## The name

The project stays **Windi 12**. "Windows" is a registered trademark of Microsoft. An operating
system published as "Windows 12" could be taken off GitHub at any time, and its author could
get into legal trouble.
