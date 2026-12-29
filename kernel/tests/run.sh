#!/usr/bin/bash
# All tests, started by init with run=/tests/run.sh. With "testdisk" among the start options
# the first disk is formatted and used as well: everything on it is lost.
echo "TESTS on $(uname -r), $(nproc) processors"
fails=0
step() { if "$@"; then echo "ok   $*"; else echo "FAIL $* ($?)"; fails=$((fails+1)); fi; }
[ ! -e /etc/windi-installed ] || export TEST_DIR=/var/tmp       # started from the disk: test there, not in memory
/tests/basic || fails=$((fails+$?))
if grep -qw testdisk /proc/cmdline; then
  disk=$(awk 'NR>2 && $4 !~ /[0-9]$|p[0-9]+$/ || $4 ~ /n[0-9]+$/ {print $4; exit}' /proc/partitions)
  bs=$(grep -o 'testbs=[0-9]*' /proc/cmdline); bs=${bs#*=}
  fs=$(grep -o 'testfs=[a-z0-9]*' /proc/cmdline); fs=${fs#*=}; fs=${fs:-ext3}
  echo "disk: $disk, $fs, block size ${bs:-4096}"
  step mke2fs -q -F -t "$fs" -b "${bs:-4096}" -L TEST "/dev/$disk"
  step mount -t "$fs" "/dev/$disk" /mnt
  TEST_DIR=/mnt /tests/basic files names dirs big filemap locks pipes ids limits cow || fails=$((fails+$?))
  # leave something behind that can be compared later
  step cp -a /usr/bin /mnt/copy
  (cd / && find usr/bin -type f | sort | head -100 | xargs sha256sum) > /tmp/a
  (cd /mnt && find copy -type f | sort | head -100 | xargs sha256sum | sed 's#copy/#usr/bin/#') > /tmp/b
  step cmp /tmp/a /tmp/b
  df /mnt | tail -1
  step rm -r /mnt/copy
  echo "written by the Windi kernel" > /mnt/hello
  step umount /mnt
  step e2fsck -fn "/dev/$disk"
fi
echo "RESULT $fails"
