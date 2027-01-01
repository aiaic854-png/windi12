#!/usr/bin/env bash
# Quick checks that need neither root nor a full build (about 10 seconds).
set -euo pipefail
cd "$(dirname "$0")/.."
fail=0; bad() { echo "FAIL $*"; fail=1; }

for f in build.sh scripts/*.sh rootfs/usr/bin/* rootfs/usr/lib/windi/*; do bash -n "$f" || bad "$f"; done
sh -n scripts/casper-live-setup || bad casper-live-setup
if command -v shellcheck >/dev/null; then shellcheck -S error build.sh scripts/*.sh rootfs/usr/bin/* rootfs/usr/lib/windi/* || bad shellcheck; fi

while read -r f; do python3 -m json.tool "$f" >/dev/null || bad "$f is not valid JSON"; done < <(find rootfs -name '*.json')
python3 - <<'P' || bad "a YAML or XML file is broken"
import glob, sys, xml.dom.minidom
for f in glob.glob("rootfs/**/*.xml", recursive=True) + glob.glob("assets/*.svg"): xml.dom.minidom.parse(f)
try: import yaml
except ImportError: sys.exit(0)
for f in glob.glob("rootfs/etc/calamares/**/*.conf", recursive=True) + glob.glob("rootfs/etc/calamares/**/*.desc", recursive=True) + glob.glob(".github/workflows/*.yml"):
    list(yaml.safe_load_all(open(f)))
P

# a typing mistake in one of these files takes the Start menu, the clock or the sign-in screen away. The
# checker doesn't know KDE's parts and warns about all of them, so only look for what it can't even read.
qmllint="$(command -v qmllint || ls /usr/lib/qt6/bin/qmllint 2>/dev/null || true)"
if [ -n "$qmllint" ]; then
  # (it also ends with an error for a warning, so look at its text only)
  broken="$(find rootfs -name '*.qml' -print0 | xargs -0 "$qmllint" 2>&1 | grep -E ':[0-9]+: (Expected token|Unexpected token|Syntax error|Unclosed|Illegal)' || true)"
  [ -z "$broken" ] || { echo "$broken"; bad "a QML file can't be read"; }
else
  echo "note: qmllint (qt6-declarative-dev-tools) is missing, so the QML files were not checked"
fi

# every installer step that has its own settings file must find it
for conf in $(grep -oP '(?<=config: ).*' rootfs/etc/calamares/settings.conf); do
  [ -e "rootfs/etc/calamares/modules/$conf" ] || bad "installer refers to missing $conf"
done

# both looks must come with the same taskbar
laf=rootfs/usr/share/plasma/look-and-feel
cmp -s $laf/org.windi.{light,dark}.desktop/contents/layouts/org.kde.plasma.desktop-layout.js || bad "the light and dark taskbar layouts differ"

# everything the pictures, taskbar and start-up units point to must exist
for u in windi-flathub.service windi-flathub.timer; do [ -e "rootfs/etc/systemd/system/$u" ] || bad "missing $u"; done
for w in $(grep -rhoP '(?<=/usr/lib/windi/)[a-z-]+' rootfs scripts | sort -u); do [ -x "rootfs/usr/lib/windi/$w" ] || bad "missing or not executable: /usr/lib/windi/$w"; done
for w in $(grep -rhoP '(?<=/usr/share/wallpapers/Windi)[A-Za-z]+' rootfs | sort -u); do grep -qi "\b$w\b" assets/make-wallpapers.py assets/make-silk.py || bad "nothing makes the wallpaper Windi$w"; done

for w in $(grep -hoP '(?<=addWidget\(")org\.windi\.[a-z]+' $laf/org.windi.light.desktop/contents/layouts/*.js); do [ -e "rootfs/usr/share/plasma/plasmoids/$w/contents/ui/main.qml" ] || bad "the taskbar asks for $w, which does not exist"; done
# the frame, the script and the shortcut that show the Snap Layouts have to agree on one name
snap="Windi Snap Layouts at the button"
grep -qF "\"$snap\"" frame/frame.cpp && grep -qF "\"$snap\"" rootfs/usr/share/kwin-wayland/scripts/org.windi.snap/contents/ui/main.qml || bad "the Maximize button and Snap Layouts use different names"
# with Plasmoid instead of the applet itself, this call takes the whole taskbar down
grep -rn 'addLauncher(Plasmoid' rootfs && bad "addLauncher needs the applet, not Plasmoid"

# every line in exclude.list is a path, and licence files are always kept
grep -vE '^(#.*|\+?/[^ ]+)?$' config/exclude.list && bad "config/exclude.list has a line that is not a path"
grep -qxF '+/usr/share/doc/*/copyright' config/exclude.list || bad "config/exclude.list would leave out the licence files"

grep -q 'mountPoint: "/"$' rootfs/etc/calamares/modules/partition.conf || bad "the installer would not create a system partition"

# every command our own scripts call must come from a listed package
for need in pkexec:pkexec konsole:konsole kdialog:kdialog calamares:calamares qml:qml-qt6 xdg-open:xdg-utils flatpak:flatpak ubuntu-drivers:ubuntu-drivers-common lspci:pciutils; do
  if grep -rqw "${need%%:*}" rootfs/usr/bin rootfs/usr/lib/windi rootfs/usr/share/plasma/plasmoids && ! grep -qx "${need##*:}" config/packages.list; then bad "scripts use ${need%%:*} but package ${need##*:} is not listed"; fi
done

# the installer unpacks the system with these
for p in squashfs-tools rsync os-prober efibootmgr dosfstools; do grep -qx "$p" config/packages.list || bad "installer needs $p"; done

# the generated themes must be valid and must not use strokes in stretched frames
tmp="$(mktemp -d)"; trap 'rm -rf "${tmp:?}"' EXIT
python3 assets/make-theme.py "$tmp" && python3 assets/make-wallpapers.py "$tmp/w" && python3 assets/make-icons.py "$tmp" >/dev/null && python3 assets/make-avatars.py "$tmp/a" || bad "theme generator"
if python3 -c "import numpy, PIL" 2>/dev/null; then for n in Silk Ember Lagoon Blossom Graphite; do python3 assets/make-silk.py $n light 320 "$tmp/s.png" || bad "wallpaper $n"; done; fi
# every icon our own programs ask for must exist (in our theme or in Breeze, which we list here)
for i in $(grep -rhoP '(?<=icon: "|source: "|name: ")(windi|get|preferences|network|audio|battery|media|folder)-[a-z0-9-]+(?=")' rootfs/usr/share | sort -u); do
  ls "$tmp"/icons/Windi/*/"$i.svg" >/dev/null 2>&1 || [ "$i" = windi-logo ] || [ "$i" = windi-taskview ] || bad "no icon called $i"
done
if command -v grub-script-check >/dev/null; then grub-script-check assets/grub.cfg || bad "assets/grub.cfg"; fi
find "$tmp" -name '*.svg' -print0 | while IFS= read -r -d '' f; do rsvg-convert -w 64 "$f" >/dev/null || { echo "FAIL $f"; exit 1; }; done || fail=1
grep -L 'hint-stretch-borders' "$tmp"/plasma/desktoptheme/windi/*/*.svg | grep . && bad "frame without stretch hint"

if grep -v '^#' config/packages.list | grep . | sort | uniq -d | grep .; then bad "package listed twice"; fi
[ $fail = 0 ] && echo "all checks passed"
exit $fail
