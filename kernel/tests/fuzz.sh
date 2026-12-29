#!/usr/bin/bash
# Only nonsense calls, for secs=N seconds: run=/tests/fuzz.sh
t=$(grep -o 'secs=[0-9]*' /proc/cmdline); t=${t#*=}
cd /tmp || exit 1
/tests/stress "${t:-40}" fuzz
echo "RESULT $?"
