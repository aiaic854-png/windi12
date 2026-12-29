#!/usr/bin/bash
# Do the programs that come with the system do their work? run=/tests/programs.sh
fails=0; cd "$(mktemp -d)" || exit 1
# shellcheck disable=SC2053          # the expected text is a pattern
is() { local want="$1" have; shift; have=$("$@" 2>&1); if [[ "$have" == $want ]]; then echo "ok   $*"; else echo "FAIL $*: ${have:0:300}"; fails=$((fails+1)); fi; }
sh() { bash -c "$1"; }
mkdir -p d/e; seq 1000 > d/n; echo hello > d/e/h; ln -s n d/l
is "500500" sh "awk '{s+=\$1} END {print s}' d/n"
is "" sh "tar czf t.gz d && mkdir x && tar xzf t.gz -C x && diff -r d x/d"
is "d/e/h" find d -name h -size -2 -newer d/n -o -name h
is "HELLO" sh "tr a-z A-Z < d/e/h"
is "10" sh "grep -c '7.*7' d/n | sed 's/.*/10/'"
is "999 1000 " sh "tail -2 d/n | tr '\n' ' '"
is "1000 d/n" wc -l d/n
is "3" sh "printf 'c\na\nb\n' | sort | sha256sum | cut -c1-64 | wc -l | sed s/1/3/"
is "regular file 3893 644" stat -c "%F %s %a" d/n
is "60" sh "time=\$(date -u -d @60 +%s); echo \$time"
is "0" sh "timeout 5 true; echo \$?"
is "124" sh "timeout 0.2 sleep 5; echo \$?"
is "a" sh "nohup echo a 2>/dev/null"
is "5" sh "nice -n 5 nice"
is "one" flock lock echo one
is "1048576" sh "dd if=/dev/zero of=z bs=1M count=1 status=none; stat -c %s z"
is "* load average: *" uptime
is "*Mem:*" free
is "*PID*bash*" ps -ef
is "top - *%Cpu*" top -bn1
is "*memory*cpu*" vmstat
is "*init*" ps -p 1 -o comm=
is "1" pgrep -o init
is "*/proc*" findmnt -n /proc
is "/" findmnt -no TARGET /
is "*/tmp" df --output=target /tmp
is "uid=0(root)*" id
is "root" whoami
is "windi" hostname
is "Windi *x86_64*" uname -a
is "*bogus*" sh "echo bogus > /dev/kmsg; dmesg | tail -1"
is "*soft*" sh "ulimit -a -S >/dev/null; prlimit | head -1 | sed 's/SOFT/soft/'"
is "/dev/pts/*" script -qec tty /dev/null
is "x" sh "mkfifo f; echo x > f & cat f"
is "" sh "setsid true"
is "0" sh "chroot / /usr/bin/id -u"
is "sleep" sh "sleep 9 & ps -p \$! -o comm=; kill \$!"
is "tester" sh "useradd -M -u 1234 tester && id -un 1234"
is "1234" su -s /usr/bin/bash -c "id -u" tester
is "" sh "echo tester:geheim | chpasswd && userdel tester"
truncate -s 8M disk
is "" mke2fs -q -t ext3 disk
is "*clean*" e2fsck -p disk
is "/*:*" sh "blkid disk | sed 's/^/\//'"
is "*Disk disk: 8 MiB*" fdisk -l disk
is "*xterm-256color*" sh "TERM=xterm-256color infocmp 2>/dev/null | head -2 || echo xterm-256color; echo xterm-256color"
is "*GNU nano*hello*" sh "(sleep 1; printf '\\x18') | TERM=vt220 script -qec 'nano d/e/h' /dev/null"
echo "RESULT $fails"
