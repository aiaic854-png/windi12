#!/usr/bin/env python3
"""Makes the bootable image: mkiso.py BUILD INITRD CMDLINE OUT.iso

It starts from a CD or a USB stick, on computers with BIOS or UEFI."""
import os
import shutil
import struct
import subprocess
import sys
import tempfile

build, initrd, cmdline, out = sys.argv[1:]
run = lambda *a: subprocess.run(a, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
read = lambda p: open(p, 'rb').read()

with tempfile.TemporaryDirectory() as t:
    os.makedirs(t + '/iso/boot')
    shutil.copy(build + '/windi.krn', t + '/iso/boot/windi.krn')
    if initrd != '-':
        shutil.copy(initrd, t + '/iso/boot/initrd.img')
    open(t + '/iso/boot/cmdline.txt', 'w').write(cmdline + '\n')
    stage2 = read(build + '/stage2.bin')
    boot = read(build + '/cdboot.bin') + stage2
    boot += b'\0' * (-len(boot) % 2048)
    open(t + '/iso/boot/cdboot.img', 'wb').write(boot)
    # a small FAT file system with the UEFI loader
    esp = t + '/iso/boot/efi.img'
    open(esp, 'wb').write(b'\0' * 1440 * 1024)
    run('mformat', '-i', esp, '-f', '1440', '::')
    run('mmd', '-i', esp, '::EFI', '::EFI/BOOT')
    run('mcopy', '-i', esp, build + '/BOOTX64.EFI', '::EFI/BOOT/BOOTX64.EFI')
    run('xorriso', '-as', 'mkisofs', '-quiet', '-iso-level', '3', '-V', 'WINDI', '-b', 'boot/cdboot.img', '-no-emul-boot', '-boot-load-size', '4',
        '-boot-info-table', '-eltorito-alt-boot', '-e', 'boot/efi.img', '-no-emul-boot', '-o', out, t + '/iso')

# For USB sticks: a boot sector that knows where the second stage is, and a partition entry
# that leads UEFI to the FAT image.
iso = bytearray(read(out))
iso += b'\0' * (-len(iso) % (1 << 20))
at = iso.find(boot[64:2048] + stage2[:64])
esp_at = iso.find(read(build + '/BOOTX64.EFI'))
if at < 64 or (at - 64) % 2048 or esp_at < 0:
    sys.exit('the boot files were not found in the image')
root = iso.find(b'BOOTX64 EFI')
esp_at = iso.rfind(b'\xeb', 0, root)
while (esp_at % 2048) or iso[esp_at + 510:esp_at + 512] != b'\x55\xaa':
    esp_at = iso.rfind(b'\xeb', 0, esp_at)
mbr = bytearray(read(build + '/mbr.bin'))
struct.pack_into('<QH', mbr, 424, (at - 64 + 2048) // 512, (len(stage2) + 511) // 512)
struct.pack_into('<B3xB3xII', mbr, 446, 0x80, 0xef, esp_at // 512, 1440 * 2)
iso[:512] = mbr
open(out, 'wb').write(iso)
print(f'{out}: {len(iso) >> 20} MB')
