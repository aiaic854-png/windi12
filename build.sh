#!/usr/bin/env bash
# Builds the Windi live/installer ISO.
#
#   sudo ./build.sh                 build everything
#   sudo ./build.sh customize image re-run only some stages (much faster)
#
# Stages: bootstrap packages frame customize image
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
source "$HERE/config/windi.conf"

WORK="${WORK:-$HERE/work}"
OUT="${OUT:-$HERE/out}"
ROOT="$WORK/rootfs"
ISO="$OUT/${OS_ID}-${OS_VERSION}-${OS_BUILD}-amd64.iso"

say()  { printf '\n\033[1;34m==> %s\033[0m\n' "$*"; }
die()  { printf '\033[1;31merror:\033[0m %s\n' "$*" >&2; exit 1; }

[ "$(id -u)" = 0 ] || die "run this with sudo (it needs to create a root filesystem)"

need() {
  local missing=()
  for t in mmdebstrap mksquashfs xorriso grub-mkimage mformat mcopy rsvg-convert cwebp dwebp curl gpg python3; do
    command -v "$t" >/dev/null || missing+=("$t")
  done
  python3 -c 'import numpy, PIL' 2>/dev/null || missing+=(python3-numpy python3-pil)
  [ ${#missing[@]} -eq 0 ] || die "missing tools: ${missing[*]}
install them with:
  sudo apt install mmdebstrap squashfs-tools xorriso grub-common grub-pc-bin grub-efi-amd64-bin mtools dosfstools librsvg2-bin ubuntu-keyring webp curl gpg python3 python3-numpy python3-pil"
}

mount_root() {
  mountpoint -q "$ROOT/proc"    || mount -t proc  proc  "$ROOT/proc"
  mountpoint -q "$ROOT/sys"     || mount -t sysfs sysfs "$ROOT/sys"
  mountpoint -q "$ROOT/dev"     || mount --bind /dev "$ROOT/dev"
  mountpoint -q "$ROOT/dev/pts" || mount --bind /dev/pts "$ROOT/dev/pts"
  mountpoint -q "$ROOT/run"     || mount -t tmpfs tmpfs "$ROOT/run"
}
umount_root() {
  local m
  for m in run dev/pts dev sys proc; do
    mountpoint -q "$ROOT/$m" && umount "$ROOT/$m" || true
  done
}
trap umount_root EXIT

in_root() {
  chroot "$ROOT" /usr/bin/env -i HOME=/root PATH=/usr/sbin:/usr/bin:/sbin:/bin \
    ${https_proxy:+https_proxy="$https_proxy"} LANG=C.UTF-8 TERM=dumb DEBIAN_FRONTEND=noninteractive DEBCONF_NONINTERACTIVE_SEEN=true "$@"
}

# building behind a proxy that re-signs HTTPS: let apt trust the same CA file as the host
APT_NET=()
if [ -n "${SSL_CERT_FILE:-}" ]; then APT_NET=(-o Acquire::https::CAInfo=/run/build-ca.crt); fi

no_services() {  # stop packages from starting daemons inside the chroot
  printf '#!/bin/sh\nexit 101\n' > "$ROOT/usr/sbin/policy-rc.d"
  chmod +x "$ROOT/usr/sbin/policy-rc.d"
  cp -L /etc/resolv.conf "$ROOT/etc/resolv.conf.build"
  rm -f "$ROOT/etc/resolv.conf"; mv "$ROOT/etc/resolv.conf.build" "$ROOT/etc/resolv.conf"
  [ -z "${SSL_CERT_FILE:-}" ] || cp -L "$SSL_CERT_FILE" "$ROOT/run/build-ca.crt"
}

# Ubuntu ships Firefox only as a snap, so use Mozilla's own packages when we can.
mozilla_source() {  # where Firefox gets its updates; false when Mozilla's key can't be had
  local key="$ROOT/etc/apt/keyrings/packages.mozilla.org.asc" local_key="${WITH_FIREFOX%/*}/packages.mozilla.org.asc"
  local want=35BAA0B33E9EB396F59CA838C0BA5CE6DC6315A3
  mkdir -p "$ROOT/etc/apt/keyrings"
  if ! curl -fsSL -m 30 https://packages.mozilla.org/apt/repo-signing-key.gpg -o "$key" 2>/dev/null; then
    rm -f "$key"
    [ -f "$WITH_FIREFOX" ] && [ -f "$local_key" ] || return 1
    cp "$local_key" "$key"
  fi
  chmod 644 "$key"
  gpg --show-keys --with-colons "$key" 2>/dev/null | grep -q "^fpr:.*:$want:" || die "Mozilla's signing key does not match the published fingerprint"
  cat > "$ROOT/etc/apt/sources.list.d/mozilla.sources" <<X
Types: deb
URIs: https://packages.mozilla.org/apt
Suites: mozilla
Components: main
Signed-By: /etc/apt/keyrings/packages.mozilla.org.asc
X
  # never Ubuntu's own "firefox": that one is empty and only installs the snap
  printf 'Package: firefox*\nPin: origin packages.mozilla.org\nPin-Priority: 1000\n\nPackage: firefox*\nPin: release o=Ubuntu\nPin-Priority: -10\n' > "$ROOT/etc/apt/preferences.d/windi-firefox"
}

add_browser() {
  if [ "$WITH_FIREFOX" != no ] && mozilla_source; then
    if [ -f "$WITH_FIREFOX" ]; then
      mkdir -p "$ROOT/var/tmp/windi-repack"; cp "$WITH_FIREFOX" "$ROOT/var/tmp/windi-repack/firefox.deb"
      BROWSER=/var/tmp/windi-repack/firefox.deb
    else
      in_root apt-get update -q "${APT_NET[@]}"
      BROWSER=firefox
    fi
  elif [ -f "$WITH_FIREFOX" ]; then
    die "this Firefox would never get updates: packages.mozilla.org can't be reached and there is no packages.mozilla.org.asc next to $WITH_FIREFOX"
  elif [ "$WITH_FIREFOX" = yes ]; then
    die "WITH_FIREFOX=yes but packages.mozilla.org cannot be reached"
  else
    mkdir -p "$ROOT/usr/share/qt5"     # Falkon's install script fails without this folder
    BROWSER=falkon
  fi
  echo "browser: $BROWSER"
}

stage_bootstrap() {
  say "Base system ($BASE_SUITE)"
  umount_root
  # only ever delete a folder this script made itself
  if [ -d "$ROOT" ] && [ ! -e "$ROOT/.windi-build-root" ] && [ -n "$(ls -A "$ROOT")" ]; then die "$ROOT exists but was not made by this script"; fi
  mountpoint -q "$ROOT/dev" && die "$ROOT still has mounted folders; restart and try again"
  rm -rf "${ROOT:?}"; mkdir -p "$ROOT" "$OUT"
  mmdebstrap --mode=root --variant=minbase --architectures=amd64 \
    --components="main restricted universe multiverse" \
    --include=ca-certificates,apt-utils,systemd-sysv,dbus \
    "$BASE_SUITE" "$ROOT" \
    "deb $MIRROR $BASE_SUITE main restricted universe multiverse" \
    "deb $MIRROR $BASE_SUITE-updates main restricted universe multiverse" \
    "deb $SECURITY_MIRROR $BASE_SUITE-security main restricted universe multiverse"
  touch "$ROOT/.windi-build-root"
}

restore_initramfs_tool() {
  if in_root dpkg-divert --list /usr/sbin/update-initramfs | grep -q .; then
    in_root sh -c 'rm -f /usr/sbin/update-initramfs; dpkg-divert --local --rename --remove /usr/sbin/update-initramfs >/dev/null'
  fi
}

# slim_repack PACKAGE DEPENDENCY-PATTERN [FILE-PATTERN]
# Rebuilds one Ubuntu package without a huge dependency that only a corner of it
# needs. The version gets "+windi1" added, so the next Ubuntu update simply
# replaces it with the stock package and nothing can end up broken.
REPACKED=(); REPACKED_NAMES=()
slim_repack() {
  local pkg="$1" dep="$2" files="${3:-}"
  repack_open "$pkg"
  sed -i -E "/^(Pre-)?Depends:/{ s/(, *|: *)$dep( \([^)]*\))?/\1/g; s/(, *)+/, /g; s/: *, */: /; s/, *\$// }" "$REPACK/DEBIAN/control"
  if [ -n "$files" ]; then find "$REPACK" -name "$files" -not -path '*/DEBIAN/*' -delete; fi
  if grep -E '^(Pre-)?Depends:' "$REPACK/DEBIAN/control" | grep -qE "[ ,]$dep([ ,(]|\$)"; then die "could not slim $pkg"; fi
  repack_close "$pkg"
}
# slim_follow PACKAGE OTHER: PACKAGE insists on one exact version of OTHER, which was
# just slimmed, so make it accept that one
slim_follow() {
  repack_open "$1"
  sed -i -E "/^(Pre-)?Depends:/s/([ ,]$2 \(= [^)]*)\)/\1+windi1)/" "$REPACK/DEBIAN/control"
  grep -q "[ ,]$2 (= [^)]*+windi1)" "$REPACK/DEBIAN/control" || die "$1 does not depend on an exact version of $2 any more"
  repack_close "$1"
}
repack_open() {
  local d="$ROOT/var/tmp/windi-repack"
  mkdir -p "$d"; chmod 777 "$d"; REPACK="$d/$1"
  in_root sh -c "cd /var/tmp/windi-repack && apt-get download -q $1"
  dpkg-deb -R "$d/$1"_*.deb "$REPACK"; rm -f "$d/$1"_*.deb
}
repack_close() {
  local deb="/var/tmp/windi-repack/$1-windi.deb"
  sed -i -E 's/^(Version: .*)/\1+windi1/' "$REPACK/DEBIAN/control"
  dpkg-deb --root-owner-group -Zzstd -b "$REPACK" "$ROOT$deb" >/dev/null
  rm -rf "${REPACK:?}"
  REPACKED+=("$deb"); REPACKED_NAMES+=("$1")
}

stage_packages() {
  say "Desktop, apps and drivers"
  mount_root; no_services
  # keep the system light: no manuals, no recommended extras, no snap, and none of
  # the files listed in config/exclude.list (dpkg also honours it for later updates)
  { echo '# files Windi leaves out, see config/exclude.list in the source'
    sed 's/#.*//' "$HERE/config/exclude.list" | xargs -n1 | sed 's/^+/path-include=/; s/^\//path-exclude=\//'
  } > "$ROOT/etc/dpkg/dpkg.cfg.d/windi"
  echo 'force-unsafe-io' > "$ROOT/etc/dpkg/dpkg.cfg.d/windi-build"
  cat > "$ROOT/etc/apt/preferences.d/windi-no-snap" <<'X'
Package: snapd
Pin: release a=*
Pin-Priority: -10
X
  mkdir -p "$ROOT/etc/initramfs-tools"
  in_root apt-get update -q
  add_browser
  mapfile -t pkgs < <(sed 's/#.*//' "$HERE/config/packages.list" | xargs -n1)
  pkgs+=("$BROWSER")
  slim_repack plasma-nm 'libqt6webengine[a-z0-9-]*' '*openconnect*'   # 275 MB browser engine for one VPN type
  slim_repack plasma-discover qml6-module-qtwebview                    # the same engine, for paid Flatpak stores
  slim_follow plasma-discover-backend-flatpak plasma-discover
  slim_repack x11-xserver-utils cpp                                    # 40 MB C preprocessor nothing here calls
  # install the slimmed files instead of the packages with the same names
  mapfile -t pkgs < <(printf '%s\n' "${pkgs[@]}" | grep -vxF "$(printf '%s\n' "${REPACKED_NAMES[@]}")")
  # build the boot image once at the end instead of after every driver package
  in_root sh -c 'dpkg-divert --local --rename --add /usr/sbin/update-initramfs >/dev/null; ln -sf /bin/true /usr/sbin/update-initramfs'
  in_root apt-get install -y -q --no-install-recommends "${APT_NET[@]}" "${pkgs[@]}" "${REPACKED[@]}"
  rm -rf "${ROOT:?}/var/tmp/windi-repack"
  restore_initramfs_tool
  in_root apt-get clean
}

# The window frames are a small program of our own (see frame/). It is compiled in a
# throw-away layer on top of the new system, so the compiler never ends up in Windi.
stage_frame() {
  say "Window frames"
  mount_root; no_services
  local l="${WORK:?}/compile" so=/usr/lib/x86_64-linux-gnu/qt6/plugins/org.kde.kdecoration3/org.windi.frame.so m
  drop_layer() { for m in dev proc .; do mountpoint -q "$l/m/$m" && umount "$l/m/$m" || true; done; rm -rf --one-file-system "$l"; }
  drop_layer; mkdir -p "$l"/{up,work,m}
  mount -t overlay overlay -o "lowerdir=$ROOT,upperdir=$l/up,workdir=$l/work" "$l/m"
  mount -t proc proc "$l/m/proc"; mount --bind /dev "$l/m/dev"
  mkdir -p "$l/m/run" "$l/m/tmp/frame"; cp "$HERE"/frame/* "$l/m/tmp/frame/"
  [ -z "${SSL_CERT_FILE:-}" ] || cp -L "$SSL_CERT_FILE" "$l/m/run/build-ca.crt"
  ( ROOT="$l/m"
    in_root apt-get update -q "${APT_NET[@]}"
    in_root apt-get install -y -q --no-install-recommends "${APT_NET[@]}" g++ qt6-base-dev libkdecorations3-dev libkf6coreaddons-dev
    in_root sh /tmp/frame/build.sh /tmp/frame /tmp/frame/org.windi.frame.so ) || { drop_layer; die "the window frames could not be compiled"; }
  install -Dm644 "$l/m/tmp/frame/org.windi.frame.so" "$ROOT$so"
  drop_layer
}

stage_customize() {
  say "Windi look, apps and settings"
  mount_root; no_services; restore_initramfs_tool
  HERE="$HERE" ROOT="$ROOT" bash "$HERE/scripts/customize.sh"
}

stage_image() {
  say "ISO image"
  umount_root
  HERE="$HERE" ROOT="$ROOT" WORK="$WORK" ISO="$ISO" bash "$HERE/scripts/make-iso.sh"
}

need
stages=("$@"); [ ${#stages[@]} -gt 0 ] || stages=(bootstrap packages frame customize image)
for s in "${stages[@]}"; do
  declare -F "stage_$s" >/dev/null || die "unknown stage: $s"
  "stage_$s"
done
say "Done"
