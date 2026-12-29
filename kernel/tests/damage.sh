#!/usr/bin/bash
# Damaged file systems and damaged programs must never bring the system down. Formats the
# first disk again and again: run=/tests/damage.sh [rounds=N] [seed=N]
opt() { local v; v=$(grep -o "$1=[0-9]*" /proc/cmdline); echo "${v#*=}"; }
rounds=$(opt rounds); rounds=${rounds:-60}; RANDOM=$(opt seed); disk=/dev/$(head -1 /proc/disks | cut -f1)
cd /tmp || exit 1
mke2fs -q -F -t ext3 -b 1024 -J size=1 "$disk" 12M 2>/dev/null && mount "$disk" /mnt || { echo "RESULT 1"; exit; }
mkdir -p /mnt/a/b/c /mnt/many; for i in {1..150}; do echo "$i" > /mnt/many/file-with-a-long-name-$i; done
head -c 700000 /dev/urandom > /mnt/a/big; ln -s /mnt/a/big /mnt/a/link; ln /mnt/a/big /mnt/a/b/c/hard
umount /mnt; dd if="$disk" of=good bs=1M count=12 status=none

mounted=0
for ((r = 0; r < rounds; r++)); do
  dd if=good of="$disk" bs=1M status=none
  /tests/flip "$disk" $((RANDOM % 60 + 1)) $RANDOM 4096 500000 3000000     # mostly where the structure is
  mount -t ext3 "$disk" /mnt 2>/dev/null || continue
  mounted=$((mounted+1))
  { ls -lR /mnt; cat /mnt/a/* /mnt/many/*; echo x > /mnt/new; mkdir /mnt/a/n; cp /mnt/a/big /mnt/a/n/; mv /mnt/many/*7 /mnt/a/n/
    rm -rf /mnt/many /mnt/a/b; truncate -s 5000 /mnt/a/big; echo y >> /mnt/a/big; df /mnt; sync; } > /dev/null 2>&1
  cd /tmp; umount /mnt || { echo "FAIL umount in round $r"; umount -l /mnt; }
done
echo "ok   $rounds damaged file systems, $mounted could be mounted"

bad=0
for ((r = 0; r < rounds * 5; r++)); do
  src=/usr/bin/bash; [ $((r % 2)) = 0 ] && src=/tests/basic
  head -c $((r % 4 ? 9999999 : RANDOM % 3000)) $src > prog
  /tests/flip prog $((RANDOM % 6)) $RANDOM 64 900
  chmod 755 prog; timeout -s KILL 0.5 ./prog -c : > /dev/null 2>&1 < /dev/null; [ $? = 0 ] || bad=$((bad+1))
done
echo "ok   $((rounds * 5)) damaged programs, $bad did not run"
free -m | sed -n 2p
echo "RESULT 0"
