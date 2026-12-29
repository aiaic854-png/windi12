#!/usr/bin/bash
# For the power cut test (tools/powercut.py): writes numbered files for ever and reports on
# the serial line which ones are safely on the disk. run=/tests/power.sh
mkdir -p /var/power; cd /var/power || exit 1
if ls | grep -q .; then                    # what was there before the power went out?
  bad=0; n=0
  for f in f*; do
    [ -e "$f" ] || continue
    n=$((n+1)); read -r want name < "$f.sum" 2>/dev/null || { echo "NOSUM $f"; continue; }
    have=$(md5sum < "$f"); [ "${have%% *}" = "$want" ] || { echo "BAD $f"; bad=$((bad+1)); }
  done
  echo "CHECKED $n files, $bad damaged; have: $(ls f*.done 2>/dev/null | tr -d 'a-z.' | tr '\n' ' ')"
  rm -rf /var/power/*
fi
i=0
( while :; do mkdir -p x/y/z; for k in 1 2 3 4 5 6 7 8; do echo "$k" > x/y/z/$k; mv x/y/z/$k x/$k; ln x/$k x/y/l$k; done; rm -rf x; done ) &
while :; do
  i=$((i+1)); head -c $((RANDOM * 12)) /dev/urandom > f$i
  md5sum < f$i > f$i.sum; sync; : > f$i.done; sync
  echo "SAFE $i"
  [ $i -gt 12 ] && rm -f f$((i-12)) f$((i-12)).sum f$((i-12)).done
done
