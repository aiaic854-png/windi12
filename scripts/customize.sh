#!/usr/bin/env bash
# Turns the plain base system in $ROOT into Windi. Called by build.sh.
set -euo pipefail
: "${HERE:?run this through build.sh}" "${ROOT:?run this through build.sh}"
# never touch the computer we are building on
[ "$(realpath "$ROOT")" != / ] && [ -e "${ROOT:?}/.windi-build-root" ] || { echo "error: $ROOT is not a Windi build folder" >&2; exit 1; }

source "$HERE/config/windi.conf"
A="$HERE/assets"; SHARE="${ROOT:?}/usr/share"
TMP="$(mktemp -d)"; trap 'rm -rf "${TMP:?}"' EXIT
c() { chroot "${ROOT:?}" /usr/bin/env -i HOME=/root PATH=/usr/sbin:/usr/bin:/sbin:/bin LANG=C.UTF-8 DEBIAN_FRONTEND=noninteractive "$@"; }
step() { echo "  - $*"; }

step "files from rootfs/"
cp -a --no-preserve=ownership "$HERE/rootfs/." "$ROOT/"

step "logo, wallpapers and themes"
jobs=()
install -Dm644 "$A/logo.svg" "$SHARE/icons/hicolor/scalable/apps/windi-logo.svg"
install -Dm644 "$A/taskview.svg" "$SHARE/icons/hicolor/scalable/apps/windi-taskview.svg"
python3 "$A/make-theme.py" "$SHARE"
python3 "$A/make-wallpapers.py" "$TMP"
mkdir -p "$SHARE/windi/preview"
picture() {  # picture NAME light|dark: the 4K original as a PNG
  if [ -e "$TMP/${1,,}-$2.svg" ]; then rsvg-convert -w 3840 "$TMP/${1,,}-$2.svg" -o "$TMP/$1-$2.png"
  else python3 "$A/make-silk.py" "$1" "$2" 3840 "$TMP/$1-$2.png"; fi
}
for name in Silk Ember Lagoon Blossom Graphite Aurora; do
  W="$SHARE/wallpapers/Windi$name"; mkdir -p "$W/contents/images" "$W/contents/images_dark"
  printf '{ "KPlugin": { "Authors": [{ "Name": "Windi project" }], "Id": "Windi%s", "License": "CC-BY-SA-4.0", "Name": "%s" } }\n' "$name" "$name" > "$W/metadata.json"
  for mode in light dark; do (
    picture "$name" "$mode"
    [ "$mode" = dark ] && d=images_dark || d=images
    # Plasma keeps the picture unpacked in memory, so give it one that fits the screen:
    # with only a 4K file, the desktop of a small laptop needs 60 to 100 MB more
    for size in 1920x1080 2560x1440 3840x2160; do
      cwebp -quiet -q 92 -m 5 -resize "${size%x*}" "${size#*x}" "$TMP/$name-$mode.png" -o "$W/contents/$d/$size.webp"
    done
    cwebp -quiet -q 90 -resize 480 270 "$TMP/$name-$mode.png" -o "$SHARE/windi/preview/Windi$name-$mode.webp"
    rm -f "${TMP:?}/$name-$mode.png"
  ) & jobs+=($!); done
  # each picture needs about 2 GB of memory while it is drawn
  for j in "${jobs[@]}"; do wait "$j"; done; jobs=()
  dwebp -quiet "$SHARE/windi/preview/Windi$name-light.webp" -o "$W/contents/screenshot.png"
done
# the sign-in and lock screens share one picture, which is dark on purpose: white text is always readable
ln -sf /usr/share/wallpapers/WindiSilk/contents/images_dark/1920x1080.webp "$SHARE/windi/login-background.webp"
P="$SHARE/plymouth/themes/windi"
rsvg-convert -w 256 "$A/logo.svg" -o "$P/logo.png"
echo '<svg xmlns="http://www.w3.org/2000/svg" width="6" height="6"><circle cx="3" cy="3" r="2.6" fill="#fff"/></svg>' | rsvg-convert -o "$P/dot.png"
rsvg-convert -w 256 "$A/logo.svg" -o "$ROOT/etc/calamares/branding/windi/logo.png"
rsvg-convert -w 320 "$A/logo.svg" -o "$ROOT/etc/calamares/branding/windi/welcome.png"

step "icons"
python3 "$A/make-icons.py" "$SHARE"
c gtk-update-icon-cache -q -f /usr/share/icons/Windi 2>/dev/null || true
python3 "$A/make-avatars.py" "$SHARE/plasma/avatars"

step "lock screen"
# Plasma's lock screen with our own face. The original stays next to it under another
# name, and updates of the package go there instead of overwriting this one.
lock=/usr/share/plasma/shells/org.kde.plasma.desktop/contents/lockscreen
[ -e "$ROOT$lock/LockScreenUi.qml" ] || { echo "error: Plasma's lock screen has moved" >&2; exit 1; }
c dpkg-divert --list "$lock/LockScreenUi.qml" | grep -q . || c dpkg-divert --local --rename --divert "$lock/LockScreenUi.stock" --add "$lock/LockScreenUi.qml" >/dev/null
install -m644 "$ROOT/usr/share/windi/lockscreen/LockScreenUi.qml" "$ROOT$lock/LockScreenUi.qml"
rm -rf "${ROOT:?}/usr/share/windi/lockscreen"

step "boot loader"
# keeps Windows' spare start-up file safe, also when GRUB gets updated
c dpkg-divert --list /usr/sbin/grub-install | grep -q . || c dpkg-divert --local --rename --divert /usr/sbin/grub-install.real --add /usr/sbin/grub-install >/dev/null
[ -x "$ROOT/usr/sbin/grub-install.real" ] || { echo "error: grub-install has moved" >&2; exit 1; }
ln -sfn /usr/lib/windi/grub-install "$ROOT/usr/sbin/grub-install"
c grub-install --version | grep -q GRUB || { echo "error: grub-install does not start" >&2; exit 1; }
c grub-install --help | grep -q no-extra-removable || { echo "error: grub-install lost its --no-extra-removable option" >&2; exit 1; }

step "plain app names"
python3 "$HERE/scripts/friendly-names.py" "$ROOT"

# "Install Windi" (USB stick only) starts the installer, so hide its own entry
printf '[Desktop Entry]\nType=Application\nName=Calamares\nExec=calamares\nIcon=windi-logo\nNoDisplay=true\n' > "$ROOT/usr/local/share/applications/calamares.desktop"

c /usr/lib/windi/task-names
grep -q 'Windi.plain' "$ROOT/usr/lib/x86_64-linux-gnu/qt6/qml/org/kde/kwin/private/effects/WindowHeapDelegate.qml" &&
  ! grep -q '^prefer ' "$ROOT/usr/lib/x86_64-linux-gnu/qt6/qml/org/kde/kwin/private/effects/qmldir" || { echo "error: Task View has changed, see /usr/lib/windi/task-names" >&2; exit 1; }
python3 "$HERE/scripts/overview-page.py" "$SHARE/plasma-systemmonitor/overview.page" "$SHARE/windi/overview-without-gpu.page"

step "name and version"
c dpkg-divert --list /usr/lib/os-release | grep -q . || c dpkg-divert --local --no-rename --divert /usr/lib/os-release.base --add /usr/lib/os-release >/dev/null
cat > "$ROOT/usr/lib/os-release" <<X
PRETTY_NAME="$OS_PRETTY"
NAME="$OS_NAME"
VERSION_ID="$OS_VERSION"
VERSION="$OS_VERSION ($OS_CODENAME)"
VERSION_CODENAME=$BASE_SUITE
ID=$OS_ID
ID_LIKE="ubuntu debian"
HOME_URL="$OS_HOME_URL"
UBUNTU_CODENAME=$BASE_SUITE
LOGO=windi-logo
BUILD_ID=$OS_BUILD
X
ln -sf ../usr/lib/os-release "$ROOT/etc/os-release"
# the "About this System" page of Settings
printf '[General]\nVariant=Version %s\n' "$OS_BUILD" > "$ROOT/etc/xdg/kcm-about-distrorc"
# DISTRIB_ID stays "Ubuntu" because add-apt-repository and driver tools look it up
printf 'DISTRIB_ID=Ubuntu\nDISTRIB_RELEASE=%s\nDISTRIB_CODENAME=%s\nDISTRIB_DESCRIPTION="%s"\n' "$BASE_VERSION" "$BASE_SUITE" "$OS_PRETTY" > "$ROOT/etc/lsb-release"
printf '\n%s is free software based on Ubuntu packages and comes with ABSOLUTELY NO\nWARRANTY. Licences: /usr/share/doc/*/copyright\n\n' "$OS_PRETTY" > "$ROOT/etc/legal"
printf '%s \\n \\l\n\n' "$OS_PRETTY" > "$ROOT/etc/issue"; echo "$OS_PRETTY" > "$ROOT/etc/issue.net"
echo "windi-pc" > "$ROOT/etc/hostname"
printf '127.0.0.1\tlocalhost\n127.0.1.1\twindi-pc\n::1\tlocalhost ip6-localhost ip6-loopback\n' > "$ROOT/etc/hosts"
mkdir -p "$ROOT/etc/default/grub.d"
# 0 = start Windi straight away. With Windows on the same PC, GRUB turns that into a menu
# that waits 10 seconds.
cat > "$ROOT/etc/default/grub.d/10-windi.cfg" <<X
GRUB_DISTRIBUTOR="$OS_NAME"
GRUB_CMDLINE_LINUX_DEFAULT="quiet splash systemd.show_status=false vt.global_cursor_default=0"
GRUB_TIMEOUT_STYLE=hidden
GRUB_TIMEOUT=0
GRUB_DISABLE_OS_PROBER=false
GRUB_THEME=/boot/grub/themes/windi/theme.txt
# without UEFI, "auto" often means 640x480, and "safe graphics" keeps that size for the desktop
[ -d /sys/firmware/efi ] || GRUB_GFXMODE=1024x768,800x600,auto
X
bash "$HERE/scripts/make-grub-theme.sh" "$ROOT/boot/grub/themes/windi" "$ROOT"
# no adverts in the terminal or the updater
rm -f "${ROOT:?}"/etc/update-motd.d/{10-help-text,50-motd-news,88-esm-announce,91-contract-ua-esm-status} "${ROOT:?}/etc/apt/apt.conf.d/20apt-esm-hook.conf"

step "live session"
cat > "$ROOT/etc/casper.conf" <<X
export USERNAME="$LIVE_USER"
export USERFULLNAME="Windi"
export HOST="windi-live"
export BUILD_SYSTEM="Ubuntu"
export FLAVOUR="$OS_NAME"
X
install -Dm755 "$HERE/scripts/casper-live-setup" "$SHARE/initramfs-tools/scripts/casper-bottom/62windi_live"

# Ubuntu's live scripts also look for driver discs, refresh package lists and make
# certificates before there is a network. Windi needs none of it, and it is slow.
for f in 22sslcert 31disable_update_notifier 33enable_apport_crashes 40install_driver_updates 41apt_build_cache_cdrom \
         45jackd2 52gnome_initial_setup 55disable_snap_refresh 57pollinate 58server_network 59disable_mozc_autosetup \
         60_create_intaller_logdir 61desktop_canary_tweaks; do
  rm -f "${SHARE:?}/initramfs-tools/scripts/casper-bottom/$f"
done

step "defaults for apps, network, language"
browser=org.kde.falkon.desktop; [ -e "$SHARE/applications/firefox.desktop" ] && browser=firefox.desktop
{ echo '[Default Applications]'
  for t in x-scheme-handler/http x-scheme-handler/https text/html application/xhtml+xml; do echo "$t=$browser"; done
  for t in image/png image/jpeg image/gif image/webp image/svg+xml image/bmp image/tiff; do echo "$t=org.kde.gwenview.desktop"; done
  for t in video/mp4 video/x-matroska video/webm video/quicktime video/x-msvideo; do echo "$t=org.kde.haruna.desktop"; done
  for t in audio/mpeg audio/flac audio/ogg audio/x-wav audio/mp4 audio/x-opus+ogg audio/aac; do echo "$t=org.kde.haruna.desktop"; done
  for t in application/x-ms-dos-executable application/x-msdos-program application/x-msdownload application/vnd.microsoft.portable-executable application/x-msi application/x-ms-installer; do echo "$t=windi-run-exe.desktop"; done
  # LibreOffice once it is there, and until then the helper that gets it
  l=org.libreoffice.LibreOffice
  for t in application/msword application/vnd.openxmlformats-officedocument.wordprocessingml.document application/vnd.oasis.opendocument.text application/rtf; do echo "$t=$l.writer.desktop;windi-office.desktop;"; done
  for t in application/vnd.ms-excel application/vnd.openxmlformats-officedocument.spreadsheetml.sheet application/vnd.oasis.opendocument.spreadsheet; do echo "$t=$l.calc.desktop;windi-office.desktop;"; done
  for t in application/vnd.ms-powerpoint application/vnd.openxmlformats-officedocument.presentationml.presentation application/vnd.oasis.opendocument.presentation; do echo "$t=$l.impress.desktop;windi-office.desktop;"; done
  echo "application/pdf=$browser"
  echo 'text/plain=org.kde.kwrite.desktop'
  echo 'inode/directory=org.kde.dolphin.desktop'
} > "$ROOT/etc/xdg/mimeapps.list"
sed -i "/^BrowserApplication=/d; s/^TerminalApplication=/BrowserApplication=$browser\nTerminalApplication=/" "$ROOT/etc/xdg/kdeglobals"
mkdir -p "$ROOT/etc/NetworkManager/conf.d" "$ROOT/etc/netplan"
: > "$ROOT/etc/NetworkManager/conf.d/10-globally-managed-devices.conf"
printf 'network:\n  version: 2\n  renderer: NetworkManager\n' > "$ROOT/etc/netplan/01-network-manager-all.yaml"
chmod 600 "$ROOT/etc/netplan/01-network-manager-all.yaml"
grep -q '^en_US.UTF-8' "$ROOT/etc/locale.gen" 2>/dev/null || echo 'en_US.UTF-8 UTF-8' >> "$ROOT/etc/locale.gen"
c locale-gen >/dev/null
echo 'LANG=en_US.UTF-8' > "$ROOT/etc/default/locale"

step "privacy"
# base-files' news timer contacts Ubuntu's servers with system details once a day
[ ! -e "$ROOT/etc/default/motd-news" ] || sed -i 's/^ENABLED=.*/ENABLED=0/' "$ROOT/etc/default/motd-news"
c systemctl mask motd-news.timer motd-news.service >/dev/null 2>&1

step "services"
c systemctl enable NetworkManager bluetooth ufw systemd-resolved systemd-timesyncd windi-flathub.timer avahi-daemon fstrim.timer >/dev/null 2>&1
c systemctl --global enable windi-update-check.timer >/dev/null 2>&1
# Phone Link needs these ports; without them the firewall hides the PC from the phone
c ufw allow KDEConnect >/dev/null || c ufw allow "KDE Connect" >/dev/null
grep -q 'tuple ### allow tcp 1714:1764' "$ROOT/etc/ufw/user.rules" || { echo "error: the firewall rule for Phone Link is missing" >&2; exit 1; }
c systemctl set-default graphical.target >/dev/null 2>&1
ln -sf /usr/lib/systemd/system/sddm.service "$ROOT/etc/systemd/system/display-manager.service"
echo /usr/bin/sddm > "$ROOT/etc/X11/default-display-manager"
sed -i 's/^ENABLED=.*/ENABLED=yes/' "$ROOT/etc/ufw/ufw.conf"
c systemctl disable NetworkManager-wait-online >/dev/null 2>&1 || true   # don't hold up every start
# these only wait around in memory (updates run from apt-daily-upgrade.timer, not from this service)
c systemctl disable cups.service unattended-upgrades.service e2scrub_reap.service >/dev/null 2>&1 || true
# Printing starts when something prints, a job is waiting or a printer is plugged in.
# This has to come after the line above, which turns all of it off.
c systemctl enable cups.socket cups.path >/dev/null 2>&1
c systemctl add-wants printer.target cups.service >/dev/null 2>&1
for u in NetworkManager.service bluetooth.service ufw.service systemd-resolved.service systemd-timesyncd.service avahi-daemon.service \
         cups.socket cups.path fstrim.timer apt-daily.timer apt-daily-upgrade.timer windi-flathub.timer; do
  c systemctl is-enabled --quiet "$u" || { echo "error: $u is not turned on" >&2; exit 1; }
done

step "background helpers"
# Replace a start-up entry without editing the package's own file (updates would ask about it)
replace_autostart() {
  local f="/etc/xdg/autostart/$1"
  [ -e "$ROOT$f" ] || return 0
  # not next to the new file: systemd starts everything in that folder, whatever it is called
  mkdir -p "$ROOT/usr/share/windi/stock"
  c dpkg-divert --local --rename --divert "/usr/share/windi/stock/$1" --add "$f" >/dev/null
  printf '[Desktop Entry]\nType=Application\nName=%s\n%s\n' "$2" "$3" > "$ROOT$f"
}
replace_autostart geoclue-demo-agent.desktop "Location helper for tests" "Exec=true
Hidden=true"
replace_autostart gmenudbusmenuproxy.desktop "Menu bar for GNOME apps" "Exec=true
Hidden=true"
# Phone Link only runs once a phone has been paired (opening the app starts it as well)
replace_autostart org.kde.kdeconnect.daemon.desktop "Phone Link" "Exec=/usr/lib/windi/phone-link-autostart
Icon=smartphone
NoDisplay=true
OnlyShowIn=KDE;"
replace_autostart kaccess.desktop "Accessibility" "Exec=/usr/lib/windi/accessibility-autostart
Icon=preferences-desktop-accessibility
NoDisplay=true
OnlyShowIn=KDE;"
# systemd starts these two for Plasma as well, next to the entries above
c systemctl --global mask plasma-gmenudbusmenuproxy.service plasma-kaccess.service >/dev/null 2>&1 || true

step "start-up screen and boot image"
mkdir -p "$ROOT/etc/plymouth"; printf '[Daemon]\nTheme=windi\nShowDelay=0\n' > "$ROOT/etc/plymouth/plymouthd.conf"
c update-alternatives --install /usr/share/plymouth/themes/default.plymouth default.plymouth /usr/share/plymouth/themes/windi/windi.plymouth 200 >/dev/null
c gtk-update-icon-cache -q /usr/share/icons/hicolor 2>/dev/null || true
c update-mime-database /usr/share/mime 2>/dev/null || true
c update-desktop-database -q 2>/dev/null || true
if [ "${SKIP_INITRAMFS:-0}" != 1 ]; then
  rm -f "${ROOT:?}"/boot/initrd.img*
  c update-initramfs -c -k all
  ls "$ROOT"/boot/initrd.img-* >/dev/null || { echo "error: the boot image was not created" >&2; exit 1; }
fi

step "app catalogue"
if curl -fsSL -m 30 https://dl.flathub.org/repo/flathub.flatpakrepo -o "$TMP/flathub" 2>/dev/null && grep -q '^GPGKey=' "$TMP/flathub"; then
  install -Dm644 "$TMP/flathub" "$ROOT/etc/flatpak/remotes.d/flathub.flatpakrepo"
else
  rm -f "$ROOT/etc/flatpak/remotes.d/flathub.flatpakrepo"
  echo "    note: flathub.org can't be reached from here; the installed system adds it by itself"
fi

step "clean up"
python3 "$HERE/scripts/slim-firmware.py" "$ROOT"
# a link to a firmware file we left out means a device that doesn't start
find "$ROOT/usr/lib/firmware" -xtype l -name 'notice*' -delete       # licence texts of chips we left out
broken="$(find "$ROOT/usr/lib/firmware" -xtype l)"
[ -z "$broken" ] || { printf 'error: firmware links that lead nowhere:\n%s\n' "$broken" >&2; exit 1; }
# every computer makes its own certificate at the first start; a private key that
# ships on a public ISO is no longer private
rm -f "${ROOT:?}/etc/ssl/private/ssl-cert-snakeoil.key" "${ROOT:?}/etc/ssl/certs/ssl-cert-snakeoil.pem"
c find /etc/ssl/certs -xtype l -delete
rm -f "${ROOT:?}/usr/sbin/policy-rc.d" "${ROOT:?}/etc/dpkg/dpkg.cfg.d/windi-build"
c apt-get clean
c find /var/lib/apt/lists /tmp /var/log -mindepth 1 -type f -delete
: > "$ROOT/etc/machine-id"; rm -f "${ROOT:?}/var/lib/dbus/machine-id"
ln -sf ../run/systemd/resolve/stub-resolv.conf "$ROOT/etc/resolv.conf"
# caches were just built, so the first start doesn't need to rebuild them
c ldconfig; c journalctl --update-catalog >/dev/null 2>&1 || true
touch "$ROOT/usr" ; sleep 1; touch "$ROOT/etc/.updated" "$ROOT/var/.updated"
