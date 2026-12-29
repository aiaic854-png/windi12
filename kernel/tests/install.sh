#!/usr/bin/bash
# Installs on the first disk (everything on it is lost): run=/tests/install.sh
disk=$(head -1 /proc/disks | cut -f1)
WINDI_CMDLINE="console=ttyS0" windi-install --yes --disk "$disk" --user sam --password windi
echo "RESULT $?"
