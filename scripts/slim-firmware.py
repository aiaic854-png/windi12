#!/usr/bin/env python3
"""Removes outdated copies of Intel Wi-Fi firmware.

The firmware package carries up to a dozen versions for the same chip, back to ones
only years-old kernels can use; Linux loads the newest it knows. Keep the two newest
of each (and every one of the new "-cNNN" generation) and drop the rest.

usage: slim-firmware.py ROOTFS
"""
import collections, pathlib, re, sys

root = pathlib.Path(sys.argv[1])
chips = collections.defaultdict(list)
for f in (root / "usr/lib/firmware").glob("**/iwlwifi-*.ucode*"):
    m = re.fullmatch(r"(iwlwifi-.+)-(\d+)\.ucode(\.zst|\.xz)?", f.name)
    if m: chips[f.parent, m[1]].append((int(m[2]), f))
saved = count = 0
for files in chips.values():
    for _, f in sorted(files, key=lambda x: x[0], reverse=True)[2:]:
        if not f.is_symlink(): saved += f.stat().st_size
        f.unlink(); count += 1
# a link whose target is gone helps nobody
for f in (root / "usr/lib/firmware").glob("**/iwlwifi-*"):
    if f.is_symlink() and not f.exists(): f.unlink()
print(f"    {count} old Wi-Fi firmware files removed, {saved / 1e6:.0f} MB")
