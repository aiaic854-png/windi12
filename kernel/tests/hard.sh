#!/usr/bin/bash
# Load, nonsense and lack of memory, on the first disk (it is formatted): run=/tests/hard.sh
t=$(grep -o 'secs=[0-9]*' /proc/cmdline); t=${t#*=}; t=${t:-15}
disk=$(head -1 /proc/disks | cut -f1)
if [ -e /etc/windi-installed ]; then       # started from the disk: use the system's own file system
  mkdir -p /var/hard; cd /var/hard || exit 1
else
  mke2fs -q -F -t ext3 "/dev/$disk" 2>/dev/null; mount -t ext3 "/dev/$disk" /mnt; cd /mnt || exit 1
fi
/tests/stress "$t" files memory procs threads ipc; a=$?
/tests/stress "$t" fuzz files ipc; b=$?
/tests/stress 5 oom procs; c=$?
free -m | sed -n 2p; cd /; rm -rf /var/hard
[ -e /etc/windi-installed ] || { umount /mnt || echo "FAIL umount"; e2fsck -fn "/dev/$disk" | tail -1; }
echo "RESULT $((a+b+c))"
