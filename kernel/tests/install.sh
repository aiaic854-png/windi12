#!/usr/bin/bash
# Installs on the first disk (everything on it is lost): run=/tests/install.sh
# With then=/tests/SCRIPT the installed system runs that script at every start.
disk=$(head -1 /proc/disks | cut -f1)
then=$(grep -o 'then=[^ ]*' /proc/cmdline); then=${then#*=}
WINDI_CMDLINE="console=ttyS0${then:+ run=$then panic=off}" windi-install --yes --disk "$disk" --user sam --password windi
echo "RESULT $?"
