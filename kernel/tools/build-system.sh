#!/bin/bash
# Builds the file tree of the live system in build/root: programs from a finished Windi
# system, our init and settings, and the tests.
#   tools/build-system.sh WINDI_ROOT
set -euo pipefail
cd "$(dirname "$0")/.."
src="${1:?path of a finished Windi system}" root=build/root
rm -rf build/root
python3 tools/mkroot.py "$src" user/files.list $root
cp user/etc/* $root/etc/
gcc -static -Os -Wall -Wextra -Wno-unused-result -s -o $root/usr/sbin/init user/init.c
for n in poweroff reboot halt; do ln -f $root/usr/sbin/init $root/usr/sbin/$n; done
ln -sf /proc/mounts $root/etc/mtab
[ ! -e user/windi-install ] || install -m755 user/windi-install $root/usr/sbin/windi-install
# what the installer writes to a disk
make -s all
lib=$root/usr/lib/windi-kernel; mkdir -p $lib
cp build/windi.krn build/mbr.bin build/stage2.bin $lib/
truncate -s 0 build/esp.img; truncate -s 34M build/esp.img
mformat -i build/esp.img -F -v WINDI ::
mmd -i build/esp.img ::EFI ::EFI/BOOT; mcopy -i build/esp.img build/BOOTX64.EFI ::EFI/BOOT/BOOTX64.EFI
gzip -9nc build/esp.img > $lib/esp.img.gz
mkdir -p $root/tests
for t in tests/*.c; do [ ! -e "$t" ] || gcc -static -O1 -Wall -pthread -o "$root/tests/$(basename "$t" .c)" "$t" -lm; done
for t in tests/*.sh; do [ ! -e "$t" ] || install -m755 "$t" $root/tests/; done
# rights and owners that the archive tool can't see in a tree built by an ordinary user
# (which also loses the marks of programs that run as root for everybody)
{ echo "etc/shadow 640 0 42"; echo "root 700 0 0"; echo "tmp 1777 0 0"; echo "var/tmp 1777 0 0"; echo "usr/sbin/unix_chkpwd 2755 0 42"
  for f in su passwd mount umount; do echo "usr/bin/$f 4755 0 0"; done
} > build/root.spec
python3 tools/mkinitrd.py $root build/initrd.img build/root.spec
