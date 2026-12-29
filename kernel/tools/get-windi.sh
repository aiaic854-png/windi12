#!/bin/bash
# Takes what tools/build-system.sh needs out of a published Windi ISO: get-windi.sh ISO OUT
set -euo pipefail
iso="$(realpath "${1:?the ISO file}")" out="${2:?where to put it}"
[ ! -e "$out" ] || { echo "$out is there already" >&2; exit 1; }
tmp="$(mktemp -d)"; trap 'rm -rf "$tmp"' EXIT
xorriso -osirrox on -indev "$iso" -extract /casper/filesystem.squashfs "$tmp/fs" 2>/dev/null
# without the desktop, drivers and firmware
cat > "$tmp/list" <<X
bin
sbin
lib
lib64
etc
usr/bin
usr/sbin
usr/lib64
usr/lib/cargo
usr/lib/x86_64-linux-gnu
usr/share/terminfo
usr/share/zoneinfo
usr/share/nano
X
unsquashfs -q -n -no-xattrs -ignore-errors -d "$out" -ef "$tmp/list" "$tmp/fs" || [ -e "$out/usr/bin/bash" ]
echo "$out: $(du -sh "$out" 2>/dev/null | cut -f1)"
