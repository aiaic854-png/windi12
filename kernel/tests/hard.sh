#!/usr/bin/bash
# Load, nonsense and lack of memory, on the first disk (it is formatted): run=/tests/hard.sh
t=$(grep -o 'secs=[0-9]*' /proc/cmdline); t=${t#*=}; t=${t:-15}
disk=$(head -1 /proc/disks | cut -f1)
mke2fs -q -F "/dev/$disk" 2>/dev/null; mount -t ext2 "/dev/$disk" /mnt; cd /mnt || exit 1
/tests/stress "$t" files memory procs threads; a=$?
/tests/stress "$t" fuzz files; b=$?
/tests/stress 5 oom procs; c=$?
free -m | sed -n 2p; cd /; umount /mnt || echo "FAIL umount"; e2fsck -fn "/dev/$disk" | tail -1
echo "RESULT $((a+b+c))"
