# Helping with Windi

You don't need to be a programmer. The most useful things right now:

- **Try it on a real computer** from a USB stick and open an issue with the model, and what worked: Wi-Fi, sound, sleep, touchpad, brightness.
- **Try a Windows program** and report whether it runs.
- **Translate** app names in `scripts/friendly-names.py`.

## Changing the code

| I want to change | File |
|---|---|
| Name, version | `config/windi.conf` |
| Which apps are included | `config/packages.list` |
| Files left out to save space | `config/exclude.list` |
| Start menu | `rootfs/usr/share/plasma/plasmoids/org.windi.start/` |
| Quick Settings | `rootfs/usr/share/plasma/plasmoids/org.windi.quicksettings/` |
| Clock, calendar, notifications, focus time | `rootfs/usr/share/plasma/plasmoids/org.windi.clock/` |
| Widgets | `rootfs/usr/share/plasma/plasmoids/org.windi.widgets/` |
| Snap Layouts, Win+Up and Win+Down | `rootfs/usr/share/kwin-wayland/scripts/org.windi.snap/` |
| Welcome app | `rootfs/usr/share/windi/welcome/main.qml` |
| Boot menu | `scripts/make-grub-theme.sh`, `assets/grub.cfg` |
| Taskbar layout | `rootfs/usr/share/plasma/look-and-feel/org.windi.light.desktop/contents/layouts/` (keep the copy in `org.windi.dark.desktop` the same) |
| Colours, taskbar look | `assets/make-theme.py` |
| Window frames | `frame/frame.cpp` |
| Icons | `assets/make-icons.py`, `assets/icon-names.txt` |
| Wallpapers, logo | `assets/make-silk.py`, `assets/make-wallpapers.py`, `assets/logo.svg` |
| Sign-in and lock screens | `rootfs/usr/share/sddm/themes/windi/`, `rootfs/usr/share/windi/lockscreen/` |
| Which settings pages are hidden | the end of `rootfs/etc/xdg/kdeglobals` |
| Installer | `rootfs/etc/calamares/` |
| Default settings | `rootfs/etc/xdg/` |

Everything in `rootfs/` is copied onto the system at the same path.

Before you open a pull request, run this. With `qt6-declarative-dev-tools` installed it also finds typing mistakes in the QML files:

```bash
./scripts/check.sh
```

After the first full build, this rebuilds only the Windi parts and is much faster:

```bash
sudo SQUASH_LEVEL=3 ./build.sh customize image
```

## Making a new version

1. Raise `OS_BUILD` in `config/windi.conf`.
2. Write what changed in `docs/release-notes/VERSION.md`.
3. Build it, or let GitHub build and publish it. A version that is already released is never overwritten.

**Artwork must be your own or freely licensed.** Never add Microsoft logos, icons, wallpapers, sounds or the Segoe fonts. One copied file can get the whole project taken down.
